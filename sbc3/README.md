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
memory=0:800000,10000000:200000        (from the RAM the monitor found)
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

## Stage 2: the kernel

The 3.1.0 kernel now builds for the SBC3 with gcc (`kernel/Makefile.sbc3`)
alongside the PC one. The 68030 parts:

| File | What it is |
|---|---|
| `kernel/mpx68030.S` | Entry point (with minixboot's header), saving and restoring processes, the exception, interrupt and IPC trap entries |
| `kernel/klib68030.S` | `phys_copy`, `phys_memset`, interrupt masking, the IDLE task, MMU and cache control, board reset |
| `kernel/sbc3.c` | Vector table and MMU setup, per-process page tables, memory-mapped I/O, the PI/T clock, console output, shutdown |
| `kernel/intr68030.c` | Interrupt hooks and dispatch (in place of `i8259.c`) |
| `kernel/klibc68030.c` | The few C library functions the kernel needs |
| `kernel/sbc3hw.h` | Board addresses, vectors and IRQs, offsets for the assembler |
| `lib/m68k/rts/_ipc.S` | `send`, `receive`, `sendrec`, `notify`, `echo` (the IPC trap) |
| `sbc3/test2/` | Test programs in the boot processes' slots, and the test image |

The other kernel files have `CHIP == M68000` or `MACHINE == SBC3` sections
added; the PC code is unchanged.

### How it works

- **Kernel tasks** (IDLE, CLOCK, SYSTEM) run in supervisor mode on their own
  stacks. Supervisor accesses aren't translated (transparent translation
  register TT0), so the kernel and its tasks see physical memory.
- **Every other process** runs in user mode, through page tables built from
  its memory map (`alloc_segments`): virtual 0 maps to its memory, just as
  an x86 segment base does. 4 KB pages, the same as a click. The gap between
  data and stack is unmapped, so a stray access there is a bus error, which
  the process gets as SIGSEGV.
- **The kernel** is entered only through the vector table, with interrupts
  masked. Registers are saved in the process table and the CPU's exception
  frame is dropped; `restart` builds a new frame for whichever process runs
  next.
- **IPC** is `TRAP #1`: d0 = function, d1 = source/destination, a0 =
  message; result in d0.
- **Interrupts**: the PI/T timer is the clock (IRQ 0, vector 64, 60 Hz). The
  68681 will be IRQ 1 (vector 65). Devices are masked at the device itself
  (`intr68030.c`), as there's no interrupt controller.
- **Device I/O kernel calls** (`sys_inb`, `sys_outb`, `sys_insw`...) take
  memory-mapped addresses as the "port", and only in `$800000-$BFFFFF`.
  `sys_vinb` and friends (16-bit ports) and `sys_segctl` aren't available.
- **Kernel messages** also go straight to the console (DUART channel A) until
  there's a TTY driver (`SBC3_KMESS_SERIAL` in `kernel/config.h`).
- **Shutdown** stops at "Press a key to restart the board" (halt, panic) or
  restarts the board at once (reboot).
- Caches are off for now.

`minixboot` now passes `memory=0:...`: the kernel tasks' memory map runs
from 0 to the end of the kernel (their addresses are physical), and PM
takes that and each module out of the first chunk.

### Building and testing

```
make -C kernel -f Makefile.sbc3      # kernel/obj68030/kernel
make -C sbc3/test2                   # sbc3/test2/test2.img (builds the kernel too)
```

Copy `test2.img` and the new `minixboot` to the CF card and run
`minixboot /cf1a/boot/test2.img`. The test programs (see `test2/test2.c`)
take the slots of pm, fs, rs, tty and init, so they have those processes'
privileges. pm runs the tests and prints `ok` or `FAIL` for each, then
shuts Minix down. Two kernel messages are expected along the way: init's
refused send to tty (`sys_call: ipc mask denied`), and rs's bus error.

## Stage 3: Minix itself

The real servers and drivers, the C library, and a root file system with
a shell, built with gcc into one boot image.

| Where | What |
|---|---|
| `lib/Makefile.sbc3` | libc, libsys, libsysutil, libtimers and crtso.o, in `lib/obj68030` |
| `lib/m68k/rts/` | `crtso.S` (start-off), `setjmp.S`, `__sigreturn.S`, `brksize.S`, `_ipc.S` |
| `lib/m68k/int64.c` | the 64-bit `u64_t` helpers, in C |
| `drivers/tty/sbc3cons.c` | the console: DUART channel A, interrupt-driven input, polled output |
| `sbc3/tools/mkfs68.c` | makes a big-endian V3 file system from a list of files (`-L`: little-endian, to check with `fsck.minix`) |
| `sbc3/build/` | builds everything into `minix.img` |

### Building

```
make -C sbc3/build            # sbc3/build/minix.img (kernel and libraries too)
make -C sbc3/build info       # where minixboot will load it
```

Copy `minix.img` and the new `minixboot` to the CF card and run
`minixboot /cf0a/boot/minix.img`. You should get the Minix banner, PM's
process table and memory size, then a `#` prompt from the shell on the
console. `halt` stops it.

### How it fits together

- **Boot image**: kernel, pm, fs, rs, tty, memory, log, driver, init (the
  order of `kernel/table.c`), then the root file system as one more module
  with the A_IMG flag (`mkimage ... boot=img:root.img`). The kernel makes it
  `/dev/boot` (`ENABLE_BOOTDEV`, now on for the SBC3), and minixboot passes
  `rootdev=260` (major 1, minor 4), so FS mounts it as the root directly.
  It's writable, but changes are lost at the next boot.
- **Root file system** (`sbc3/build/root.proto`): `/bin` with the old Minix
  shell (`commands/sh`; ash needs generator programs run on the build host,
  which can come later) and two dozen commands, `/dev`, `/etc/rc` and
  `/etc/ttytab` (init runs `sh` on the console). 4 KB blocks.
- **Console**: tty's console is DUART channel A. The kernel owns the DUART's
  interrupt mask register (tty's writes to it are remembered and applied
  when the IRQ is enabled), so it can mask the line until tty has read the
  receive FIFO. The kernel stops copying its messages to the console once
  tty first fetches them.
- **Memory driver**: copies physically (`sys_physcopy`) instead of through
  x86 segments.
- **Programs** are linked at virtual 0 with `sbc3/build/prog.ld`, and given
  64 KB (servers) or 128 KB (commands) of stack and heap.

## Next stages

4. `at_wini` for the CF interface (IC15 gives /CS1 and INTRQ) and a root on
   the card; ash; more commands; a DS1307 driver for `readclock`. Caches on.
