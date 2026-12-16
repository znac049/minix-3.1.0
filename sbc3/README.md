# Minix 3.1.0 on the Mega-Micros SBC3 (68030)

Work in progress: a port of Minix 3.1.0 to the SBC3. This directory holds
everything SBC3-specific; the rest of the tree is Minix 3.1.0 as imported
(first commit), to be changed as the port goes on.

## Stage 1: booting (this stage)

| Directory | What it is |
|---|---|
| `include/sbc3boot.h` | The contract between the loader and the kernel: memory layout, entry registers, kernel header, a.out format |
| `include/sbc3layout.h` | Where each boot module goes. Shared by `minixboot` and `imginfo`, so they can't disagree |
| `tools/` | Host tools: `elf2aout` (m68k ELF → Minix a.out), `mkimage` (a.out files → boot image, in `installboot -image` format), `imginfo` (shows where `minixboot` will load an image) |
| `minixboot/` | A Mega-DOS program that loads a boot image from CF and starts the kernel. Replaces 3.1.0's x86 boot monitor |
| `stub/` | A stand-in kernel that prints and checks what `minixboot` handed it, and dummy modules for a test image |

### Building

You need `gcc-m68k-linux-gnu`, `vasmm68k_mot` and the Mega-DOS libraries
built (`make lib` at the top of mega-micros-sbc3).

```
make -C sbc3/tools                          # host tools
make -C sbc3/stub                           # stub-image.img
make -C sbc3/stub info                      # where minixboot will put it
MEGA_MICROS_DIR=... make -C sbc3/minixboot  # obj/minixboot
```

### Trying it on the board

1. Copy `sbc3/minixboot/obj/minixboot` and `sbc3/stub/stub-image.img` to the CF card,
   e.g. `/cf0a/bin/minixboot` and `/cf0a/boot/stub.img`.
2. At the Mega-DOS prompt: `minixboot /cf0a/boot/stub.img rootdev=test`
3. `minixboot` lists the modules and parameters, then says "Starting Minix...".
   The stub then prints its entry registers, the boot parameters, the module
   table, and a list of checks, which should all say `ok`.
4. Press a key: the stub resets the board back into the monitor.

If it hangs after "Starting Minix...", the stub isn't printing: check the DUART
addresses in `stub/stub.c` first.

## How the handoff works

`minixboot` does what 3.1.0's `boot/bootimage.c` does, for this board:

- Reads the image: one 512-byte header sector per module (name + a.out
  header), then the module's text and data padded to sectors.
- Places the kernel at `$1000` and each following module at the next 4 KB
  click, reserving `a_total` (text+data+bss+stack) for each. These are the
  rules the kernel's `main()` uses to rebuild each process's memory map, and
  PM's `patch_mem_chunks()` expects the modules packed from the start of
  the first memory chunk.
- Writes a copy of every a.out header to `$800`, with `a_syms` set to the
  module's load address (as the x86 monitor does), and the boot parameters to `$C00`.
- Stages everything in one block from the monitor's heap. A trampoline
  copied above it turns off interrupts, the caches, the MMU and transparent
  translation, copies the block down to `$800` and jumps to the kernel with
  `a0` = parameters, `d0` = their size, `a1` = headers, `d1` = module count.

Boot parameters it supplies (any can be overridden on the command line as
`name=value`; extra ones are passed on):

```
memory=1000:7ff000,10000000:200000     (from the RAM the monitor found)
processor=68030  board=sbc3  cpuclock=<kHz>  image=<path>
```

## Conventions for the port

- **Clicks are 4 KB** (`CLICK_SHIFT` 12), the 68030's page size.
- **Programs** (servers, drivers, init, commands) are linked at virtual 0 as
  one image, text then data (`stub/link.ld`), and converted with
  `elf2aout -b 0 -s <stack>`. Each process gets its own 68030 page table
  mapping virtual 0 to its physical memory, which plays the part of x86
  segment bases, so nothing needs relocating.
- **The kernel** is linked at `$1000` (physical, run with the MMU off for
  supervisor accesses) and converted with `elf2aout -b 0x1000 -s 0`. Its
  text must start with the header in `stub/head.S`.
- Both use common I&D for now (no `A_SEP`).

## Next stages

2. Kernel machine layer: `mpx68030.S` (traps, exceptions, context switch),
   the vector table, PI/T clock, vectored interrupts from the 68681 and the PI/T,
   the per-process MMU, `phys_copy`. Gets PM and FS running as processes.
3. 68681 tty, memory driver, init, a RAM-disk root, then a shell.
4. `at_wini` for the CF interface (IC15 gives /CS1 and INTRQ), libc and
   the commands built with gcc, a DS1307 driver for `readclock`.
