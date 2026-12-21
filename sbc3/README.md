# Minix 3.1.0 on the Mega-Micros SBC3 (68030)

Work in progress: a port of Minix 3.1.0 to the SBC3. This directory holds
everything SBC3-specific; the rest of the tree is Minix 3.1.0 as imported
(first commit), to be changed as the port goes on.

## Stage 1: booting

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
  data and stack is mapped too (from stage 6): on the x86 data and stack
  share a segment, and the stack grows down into the gap unannounced.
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

## Stage 4: the CF card, ash and more commands

### Boot images and root file systems

`make -C sbc3/build` makes two boot images and a root file system. The boot
images are files: copy them to the monitor's FAT partition (`/cf0a/boot`)
and start one with `minixboot`. They have the same kernel, servers and
drivers, and differ only in where the root file system comes from.

| File | What it is | How to use it |
|---|---|---|
| `minix.img` | boot image with a 1.5 MB root file system that runs from RAM (`/dev/boot`): changes are lost at halt. Handy for testing, or for repairing the CF root | `minixboot /cf0a/boot/minix.img` |
| `minixcf.img` | the same boot image without a root file system | `minixboot /cf0a/boot/minixcf.img rootdev=c0d0p1` |
| `cfroot.img` | a 64 MB root file system (4 KB blocks, 8192 inodes): `/bin` as in the RAM root, plus `/usr/bin`, `/home`, `/usr/src` | write it to a partition of type 81 with `dd` (below) |

To make a CF root, on a Linux PC with the card in a reader (here `/dev/sdb`):

```
fdisk /dev/sdb          # n: a new primary partition, +64M; t: type 81; w
dd if=sbc3/build/cfroot.img of=/dev/sdb2 bs=1M
sync
```

`rootdev` takes a device number, or a name as Minix's boot monitor allows:
`c0d0` (the card in socket 0), `c0d0p0`-`c0d0p3` (its partitions),
`c0d0p0s0` (subpartitions of a Minix partition), `c0d1...` (socket 1),
`ram` or `boot`. Minix numbers partitions in the order they start on the
card, from 0: usually the table's order, so Linux's `sdb2` is `c0d0p1`.

### The CF driver (`drivers/sbc3_cf/sbc3_cf.c`)

The boot image's `driver` process (FS maps it to controller `c0`, as
`label=cf controller=c0`, which minixboot passes). The cards are an IDE bus
at `$AE0000` (/CS0): socket 0 the master, socket 1 the slave.

- /CS1 isn't connected on this board revision: no alternate status or
  device control register, so no software reset and no nIEN. The driver
  polls the status register (which also clears the card's interrupt
  request) with a 5 s timeout, and doesn't use interrupts.
- Sectors move 16 bits at a time with `sys_insw`/`sys_outsw`, straight to
  and from the caller's buffer: the board's wiring puts the bytes in memory
  in the card's order. Up to 16 sectors per command, LBA28.
- A card plugged in while the board runs comes up as the slave, whichever
  socket it's in, until the board is reset. A drive whose own position on
  the bus is empty uses the other one, if the other drive doesn't have it,
  as the monitor does.
- On first open it prints the card's model and size, and its partitions.
- Partition tables are the PC's (MBR, little-endian, as Linux's `fdisk`
  writes them): `drivers/libdriver/drvlib.c` byte-swaps the entries on the
  68030. GPT isn't supported.

### Other changes

- **Time of day**: minixboot passes `boottime=` (seconds since 1970) from
  the monitor's RTC (`BIOS_TIME`), and PM and FS start their clocks from it.
  If the monitor reports 0 it's left out, and Minix starts at 1970.
- **Shell**: ash (`commands/ash`), with line editing and history
  (`lib/editline`), is `/bin/sh`. Its generated sources are made in
  `sbc3/build/obj/ash-src` by its scripts and host-built tools;
  `mksignames` is compiled against Minix's signal numbers.
- **Commands**: `/bin` has about 35 (both roots), `/usr/bin` about 70 more
  from `commands/simple` (CF root). `grep`, `cgrep` and `calendar` needed
  `const` in `regerror()` for gcc. Not yet: `mkfs` (it needs the PC's
  partition headers; use `mkfs68` on the host), networking, and `tty` (its
  name clashes with the driver in `sbc3/build/obj`).
- **/etc**: `rc` (writes `/etc/mtab`, says where the root is, starts
  `update` to sync every 30 s; with `down`, from halt, syncs), `ttytab`,
  `passwd` (root has no password), `group`, `profile`.

## Stage 5: caches

The 68030's instruction and data caches are on (`kernel/sbc3.c`,
`restart` in `kernel/mpx68030.S`). Both caches work on logical addresses
and function codes, and are write-through:

- **Kernel**: TT0 now catches supervisor data accesses (FC 5) only, cache
  inhibited, so device registers, the vector table and the kernel's view of
  user memory (by physical address) are never cached. TT1 catches
  supervisor instruction fetches (FC 6), which are cached: the kernel's
  code never changes. The board has no /CIIN, so this is how the I/O space
  stays uncached.
- **User processes**: all their pages are cacheable. Every user process
  uses the same logical addresses, so `restart` clears the instruction
  cache when it loads another process's page tables (or new ones, after
  exec), and the data cache on every return to user mode, since the kernel
  may have written to the process's memory (messages, exec, signal frames).
- No burst fills (the glue logic doesn't answer /CBREQ).

The boot parameter `cache` chooses: `cache=0` off (as before), `cache=i`
the instruction cache only, anything else (or nothing) both. The kernel's
banner says which: `Mega-Micros SBC3, 68030, caches on`. For example,
`minixboot /cf0a/boot/minixcf.img rootdev=c0d0p1 cache=0`.


## Stage 6: file system and partition tools on the board

In `/bin` on both root file systems, so the RAM root (`minix.img`) can
repair or rebuild the CF root:

| Command | What it does |
|---|---|
| `mkfs /dev/c0d0p2` | make a V3 file system (big-endian, as FS wants it on the SBC3) |
| `fsck /dev/c0d0p2` | check and repair one (unmount it first) |
| `part` | the full-screen partition table editor (VT100) |
| `partition`, `repartition` | write a partition table from the command line; tell the driver about a new one |
| `readall /dev/c0d0p1` | read every block, to find bad ones |

- `commands/simple/mkfs.c` was only built for the PC: it now includes the
  partition headers for the SBC3 too, to size the device with `DIOCGETP`.
- Partition tables are little-endian on the card. `include/ibm/partition.h`
  has `PART_LE16`, `PART_LE32` and `part_byteswap()`, which do nothing on
  little-endian machines, and `part`, `partition` and `repartition` use them
  where they read and write a table. The driver's own reader
  (`drivers/libdriver/drvlib.c`) swaps as before.
- `part` looks for `/usr/mdec/masterboot` only to make a new boot block
  for a card with none, and goes on without it: the SBC3 doesn't boot from
  the MBR.
- The driver reads a card's partition table when nothing on the card is
  open, so with the root on the card a new table is seen at the next boot
  (or straight away with `repartition`).
- `fsck`, `mkfs` and `part` get more stack and heap than other commands
  (`<prog>_STACK` in `sbc3/build/Makefile`).
- The host name is `sbc3` (`/etc/hostname.file`, read by `uname`).

## Stage 7: a second terminal on DUART channel B

Channel B is `/dev/tty00` (`drivers/tty/sbc3ser.c`), with a login prompt
from `/etc/ttytab`. If the WT32 network bridge is on channel B, comment its
line out of `/etc/ttytab`.

- **Interrupts**: the DUART has one interrupt line, which the console's
  driver (`sbc3cons.c`) takes; its handler also calls `rs_service()` for
  channel B. Both channels' bits are in one interrupt mask, kept by
  `duart_imr_bits()`. Channel B's input and output are interrupt driven
  (transmit interrupts only while there's something to send), so a slow
  line doesn't hold up the console, whose output is still polled.
- **Speed**: the monitor starts both channels at the same speed: 230400
  baud on an XR68C681 with a doubled (7.3728 MHz) clock, 115200 on an
  XR68C681 without, 38400 on a 68681. At startup the driver reads the
  XR68C681 jumper (input port IP2) and times the DUART's counter against
  the clock to find out which, as the monitor does, and says so:
  `tty00: DUART channel B, XR68C681 at 7.3728 MHz, 230400 baud`.
- **stty**: speeds come from the monitor's four tables. The auxiliary
  control register's bit 7, which picks between two of them, is shared
  with the console, so channel B only uses speeds that don't change it
  (the console's speed is never touched); others are refused with a
  message. Character size, parity and stop bits can be set. `B230400` is
  new in `include/termios.h` (stty already knew it).
- **Modem lines**: RTS (OP1) stays asserted; there's no carrier detect, so
  the line always acts as `CLOCAL`.

### The keyboard and the screen

With the keyboard controller on SER2 (an ATmega328 running KEMOJO's IKBD
firmware) and an ACRTC-3 video card, the board is a computer in its own
right, as in the monitor. minixboot passes what the monitor found:
`ikbd=1` (its `BIOS_KEYS` call works) and `acrtc=1` (it made `//con`). TTY
then reads the ACRTC MODE jumper (input port IP5), the same way round as
the monitor (open is "console supported", fitted "graphics only"):

| Keyboard controller | ACRTC-3 | ACRTC MODE | Console | tty00 |
|---|---|---|---|---|
| no | either | either | SER1 | SER2, a serial line |
| yes | yes | open | keyboard and screen | SER1 |
| yes | yes | fitted | SER1 | keyboard and screen |
| yes | no | either | SER1 | (none) |

- **Keyboard** (`drivers/tty/sbc3kbd.c`, from the monitor's `ikbd.c`):
  SER2 at 9600 baud, mouse and joysticks off. Scan codes become what a
  VT100 sends: ASCII, cursor keys, Home/End, Page Up/Down, Insert/Delete,
  F1-F12. UK layout, or US with the boot parameter `keyboard=us`.
  Ctrl-Alt-Delete asks init to reboot, as on the PC.
- **Screen** (`drivers/tty/sbc3scr.c`, from the monitor's `acrtc_term.c`):
  80 x 30 in the MegaMono 8 x 16 font (`sbc3font.c`, SIL Open Font
  License in `sbc3font-OFL.txt`), 16 colours, ANSI/VT100 escape sequences,
  scrolling by moving the start address. The window size is set to
  80 x 30. Minix uses the card as the monitor left it.
- **The registers** are written directly: the kernel maps the ACRTC's and
  the RAMDAC's pages into TTY, cache inhibited, at `SBC3_TTY_ACRTC` and
  `SBC3_TTY_RAMDAC` (`kernel/sbc3hw.h`); a kernel call per FIFO word would
  be too slow. `map_pages()` takes `MAP_CI` for that.
- Kernel messages before TTY starts, and during shutdown, still go to SER1.

## Stage 8: more commands

In `/usr/bin` on the CF root, each built from its own directory in
`commands/` with the options its own Makefile gives it:

| Command | What it is |
|---|---|
| `elvis` (`vi`, `ex`, `view`) | the vi clone |
| `mined` | Minix's own simple editor |
| `make`, `awk`, `m4`, `bc`, `patch` | |
| `yap` (`more`) | the pager |
| `rz`, `sz` | ZMODEM file transfer over a serial line |
| `gzip` (`gunzip`), `bzip2` (`bunzip2`, `bzcat`) | |
| `cron`, `crontab`, `ps`, `tty` | |

- `bc` reads its maths library (`bc -l`) from `/usr/lib/libmath.b`.
- The `tty` command is built as `tty_cmd` (its files would clash with the
  tty driver's in `sbc3/build/obj`) and installed as `/usr/bin/tty`.
- `-fcommon` for everything: a variable defined (without `extern`) in more
  than one file is one variable, as with the compilers Minix's programs
  were written for.
- Changes for gcc: `awk` had functions declared without `static` and
  defined with it (the `static` is now a comment) and the address of a
  `register` array; `yap` declared `lseek()` in one function and used it in
  others; `bc` declares `getopt()` as Minix's `<unistd.h>` does.
- `lib/m68k/float.c`: `frexp()` and `modf()` in C (on the PC they're in
  assembler), which `awk` needs (and the maths library).
- The CF root also has `/usr/preserve` (elvis) and `/usr/spool/crontabs`.
- On the screen (`TERM=vt100`), the VT100 termcap entry says it has
  scrolling regions, which the screen ignores, and arrow keys that send
  `ESC O A`, where the keyboard sends `ESC [ A`.
- **Software floating point** (`lib/m68k/softfp`): the cross compiler's
  libgcc is built for a 68881, so its floating point functions (which
  `-msoft-float` code calls for every `double` operation) use FPU
  instructions and return their results in the FPU's registers, and the
  first one used traps (line 1111) on the SBC3. libc now has the board's
  own library's soft floating point (`softfp.c` and `arith.c` from
  mega-micros-sbc3's `src/lib/softfp`, unchanged, without the SBC-4's FPU
  path), which comes before libgcc on the link line. No program or the
  kernel has an FPU instruction left.
- **long double**: gcc's m68k `long double` is 96 bits, which that doesn't
  do, so where libc's printf and scanf code uses it (`stdio/loc_incl.h`,
  `stdio/ecvt.c`, `stdio/doscan.c`, `fphook/fphook.c`) it's `LDOUBLE`,
  which is `double` on the m68k, as with Minix's own compilers. Linking a
  program fails if it would need libgcc's 96-bit functions.
- **printf's %f, %e, %g and strtod()**: Minix's libc has stubs for these
  ("cannot print floating point"), and programs that want the real ones
  are linked with `cc -f`. On the SBC3 libc has the real ones
  (`lib/fphook/fphook.c`) instead of the stubs.

## Stage 9: a C compiler on the board

The CF root has a C compiler: `cc` runs vbcc, vasm and vlink, as the
monitor's `cc` does, then `elf2aout`, so

```
cc -o hello hello.c
./hello
```

works on the board, as do Minix's Makefiles (`make`'s rules use `cc`).

### What's installed

| File | What it is |
|---|---|
| `/usr/bin/cc` | the front end: the monitor's `cc`, changed for Minix (`commands/sbc3/cc.c`) |
| `/usr/bin/vbccm68k`, `vasm`, `vlink` | the compiler, assembler and linker, from the monitor's sources |
| `/usr/bin/elf2aout` | `sbc3/tools/elf2aout`: vlink's ELF executable to a Minix a.out |
| `/usr/bin/ar` | the monitor's `ar` (`commands/sbc3/ar.c`): Unix archives, as vlink reads. Minix's own `aal` makes ACK archives, which vlink can't |
| `/usr/include` | the headers libc was built with |
| `/usr/lib/crtso.o`, `libc.a`, `libgcc.a` | the C start-off and libraries, as the build uses them (without gcc's notes and unwind tables) |
| `/usr/lib/minix.ld` | vlink's link script (`sbc3/lib/minix.ld`): as `prog.ld`, which vlink can't read, with vbcc's section names |

vbcc's code uses the same libc as everything else, which gcc built on the
host: vbcc passes arguments and returns results as gcc does, `vbccrt.c` in
libc (from the monitor's `src/lib/vbcc`) gives vbcc's helper functions for
`long long` and `double` (on top of the soft floating point), and the
headers know vbcc (`__VBCC__`).

### Building

vbcc, vasm and vlink are built from the monitor's sources, which aren't
copied into this repository: `MEGA_MICROS_DIR` (as for the monitor's own
build), or `../mega-micros-sbc3` beside this repository. Without them
`cfroot.img` is made with `cc`, `ar` and `elf2aout` only, and the build
says so.

```
MEGA_MICROS_DIR=~/src/mega-micros-sbc3 make
```

They're built with the options the monitor's Makefiles give them, with
Minix's libc, plus `-DATARI` for vlink's `pmatch.c` (the portable pattern
matcher: Minix has no `fnmatch()`).

### cc

The options are the monitor's `cc`'s (`-c -S -E -o -O -I -D -L -l -s -v
-k -Wl,` ...; see the top of `commands/sbc3/cc.c`). For Minix:

- The tools, headers and libraries are in `/usr` (`-B dir` for others).
- Defined, as Minix's own `cc` does: `__minix`, `_EM_WSIZE`, `_EM_PSIZE`,
  `_EM_LSIZE` and `_MINIX_MACHINE` (which the headers need). `_MINIX` and
  `_POSIX_SOURCE` are left to the program or its Makefile, as on Minix:
  most Minix Makefiles say `-D_MINIX -D_POSIX_SOURCE`.
- vbcc's `-use-commons`: a variable defined without a value in several
  files is one variable, as `-fcommon` for gcc.
- After linking, `elf2aout` makes the a.out, with 128 KB for the stack
  and heap; `-stack n` (bytes, or with `k` or `m`) for more, or `chmem`
  afterwards.
- `-lm` is accepted and ignored (the maths functions are in libc); so are
  ACK's `-i`, and `-wa`, `-wo` ... (taken as `-w`), which Minix's
  Makefiles use.
- The tools are run with `fork` and `exec` (the monitor's `cc` uses
  `spawnv`), and the intermediate files (`cc<pid>_<n>.s`, `.o`, `.elf`, in
  the current directory) are removed also when `cc` is interrupted.
- vasm's warnings about C names that are also instructions or directives
  (`add`, `link`, `SO`, `DB` ...) are switched off: they're fine.

### Memory

Each tool's a.out has room for its heap, and they have to fit beside
`make`, `sh` and `cc` in the 8 MB bank: vbcc 3 MB, vasm 3 MB, vlink
3.5 MB. That's enough for vbcc's default optimisation of Minix's biggest
files (bzip2's `decompress.c` takes about 2 MB). `-O` (vbcc's `-O=991`)
and `-O2` are fine for ordinary code, but on very big functions vbcc
needs far more (over 60 MB for that `decompress.c`): if it runs out of
memory, compile that file without `-O`, or give vbcc more with
`chmem =<bytes> /usr/bin/vbccm68k` if there's room.

### Fixes to vbcc and vasm

Two bugs in the monitor's toolchain stopped Minix's commands building, and
they're in the monitor's `cc` too. The build applies the fixes to copies,
in `sbc3/build/obj/`, and the monitor's sources are left alone:

- `vbcc-m68k.patch` (`vbcc/machines/m68k/machine.c`):
  - with `-elf` vbcc's local labels are `.l<n>`, but the jump tables for a
    `switch` were written with `l<n>`, which nothing defines ("Reference
    to undefined symbol l87");
  - `-use-commons` only made common symbols in `-gas` output. Now it makes
    vasm's `comm` too.
- `vasm-elfregs.patch` (`vasm/cpus/m68k/cpu.c`): with `-elfregs` register
  names have to start with `%`, as vasm's manual says, but `d0`, `sr`,
  `pc` ... without it were still taken as registers, so a C variable
  called `SR` (elvis) or `PC` (the termcap variables) was assembled as the
  register.

The same fixes, for the monitor repository, are
`mega-micros-vbcc-vasm-fixes.patch`. If they're applied there, this build
sees that and leaves them out. vbcc and vasm are Volker Barthelmann's
(vasm's 68k module with Frank Wille), and their licence allows passing
them on only unmodified. That's why the fixes here are patches, but a
`cfroot.img` built with them has modified binaries in it. It would be
worth sending the fixes to the authors too.

### Changes to the headers for vbcc

- `minix/sys_config.h`: `_WORD_SIZE` and `_PTR_SIZE` for vbcc, as for ACK
  and gcc.
- `setjmp.h`: vbcc uses gcc's `jmp_buf` (it saves the same registers),
  where any other compiler was taken to be ACK. Its `__mask` field is
  `__sigmask` for vbcc, where `__mask` is a keyword. The layout is the same.
- `assert.h`: `__str(x)` is defined as vbcc predefines it (`#x`, not
  `# x`). vbcc takes a macro defined again with different spelling as an
  error.
- `stdarg.h`: vbcc's `va_list` (`char *` and `__va_start()`, as the
  monitor's `stdarg.h`); `stdio.h` already declares `vprintf()` and the
  others with `char *` for compilers other than gcc.
- `stdint.h`: `int64_t`, `uint64_t` and their limits, as `long long`, for
  gcc and vbcc. vasm and vlink need them; `intmax_t` stays `long`.

### Tested

On the build host: vbcc (as an m68k Linux program, under qemu), vasm and
vlink built for the PC, and `cc` itself, with `-B` pointing at them.
- Every command in the build (the simple commands, the disk tools,
  `elvis`, `make`, `awk`, `bc`, `m4`, `patch`, `bzip2`, `gzip`, `yap`,
  `cron`, `ps`, `mined`, `rz`, `sz`, and `cc`, `ar` and `elf2aout`) was
  compiled and linked by `cc`: 128 programs.
- In a Linux test harness under qemu, linked with Minix's libc:
  - vbcc's code calling libc: `printf` and `strtod` with doubles,
    structures returned by value, `long long` and `setjmp`;
  - bzip2's compression library, built by vbcc and by gcc, gives the same
    compressed bytes, and each decompresses it.

Not yet on the board: a first test would be

```
cat > hello.c
#include <stdio.h>
int main(void) { printf("hello, %g\n", 22.0 / 7); return 0; }
^D
cc -v -o hello hello.c
./hello
```

### Not done

- Minix's own assembler files (`lib/m68k`, the kernel's `.S`) are in gas's
  syntax, and vasm reads Motorola's: rebuilding libc or the kernel on the
  board would need them converted. That's the next stage, for building
  Minix on itself.
- `-w` can't switch off vbcc's warnings about ANSI C, such as functions
  used without a declaration or returning without a value. Older Minix
  code gets a lot of them, but compiles.
- A file with `#line` directives (yacc's output, such as `bc.c`) makes
  vbcc look for `"..."` headers beside the file named by `#line`, not
  beside the file itself: `-I` the directory.

## Stage 10: networking, over PPP

The CF root has Minix's TCP/IP server, `inet`, with one interface, `psip0`
(a "pseudo-IP" interface: a program carries its packets). `ppp` carries
them over a serial line to a PPP server: the WT32-ETH01 router
(`src/wt32-ppp-router` in the monitor's repository), which gives us an
address, a DNS server, and the way out through its Ethernet port.

### Connecting

The router goes on `/dev/tty00`: SER1 when the keyboard and screen are
the console (the ACRTC MODE jumper open), or SER2 with a serial console on
SER1. The line starts at the console's speed, 230400 with the doubled
clock, but use 115200 for now (`ppp -b 115200`, and the router's
`PPP_BAUD`, which is 115200 by default): at 230400 the DUART still loses
the odd byte, and with it a frame (see "On the board", below). Then:

1. tty00 has no login prompt (`/etc/ttytab` has `#tty00`): getty on the
   line would echo everything back to the router and reset the line to
   9600 baud under `ppp`. If you've given it one, put the `#` back and
   run `kill -1 1`.
2. `ppp -v -b 115200 /dev/tty00 &`, or with `-p` to keep it up (it
   starts again after the router resets). To start it at boot, put that
   line in `/etc/rc.net`, which `/etc/rc` runs once inet and `nonamed`
   are up.
3. `ping router`, `host www.example.com`, `ping bbc.co.uk`, `telnet`,
   `ftp`, `urlget http://...`.

```
# ppp -v -b 115200 /dev/tty00 &
ppp: connecting on /dev/tty00
ppp: LCP up (ACCM 00000000, MRU 1500)
ppp: rejecting protocol 0x8057
ppp: IPCP up
ppp: connected: we're 10.42.0.2, the server 10.42.0.1, DNS 1.1.1.1
ppp: ifconfig -I /dev/ip0 -h 10.42.0.2 -n 255.255.255.252
ppp: add_route -I /dev/ip0 -g 10.42.0.1
ppp: DNS servers for nonamed in /usr/adm/dhcp.cache
```

The router NATs everything from the link out of its Ethernet port. It
also maps its own UDP port 53 to ours: lwIP's NAT won't start a mapping
for UDP from a port below 1024 (it answers "port unreachable"), and
`nonamed` asks its DNS servers from port 53. It hands out both DNS
servers its DHCP gave it.

(0x8057 is IPv6's control protocol: the router offers it, and there's no
IPv6 here.) `/etc/hosts` names the router `router` and us `sbc3`.

### Flow control: SER1's RTS to the router

At 230400 baud (the console's speed, with the DUART's doubled clock) a
byte arrives every 43 µs, and the 68681 holds three. TTY is a process: it
can't promise to be there in time, and a lost byte loses the whole frame
it was in. So receiving on the serial line is done by the kernel, as the
monitor does it at its interrupt level (`kernel/sbc3rx.c`):

- The DUART's interrupt takes each byte straight into a 4 KB buffer in
  the kernel, even while TTY has the interrupt masked; TTY collects from
  it a block at a time (`sys_serial`, a new kernel call), not a kernel
  call or two per byte.
- RTS is driven by software, as in the monitor: dropped when the buffer is
  3/4 full, raised again when TTY has taken it down to 1/4. The DUART's
  own RTS control (MR1's RxRTS) is off: it would drop RTS only with the
  FIFO already full, too late for a sender that sends a burst at a time.
- If the buffer does fill, the rest waits in the DUART, its receive
  interrupt off, until TTY makes room.
- The kernel runs with interrupts off, and the 68681's FIFO lasts only
  about 170 us at 230400 (three bytes, and one arriving). Waking TTY for
  a burst's first byte takes about that long on its own, which cost one
  byte a burst, so the kernel empties the FIFO again after waking it, and
  on every return to a process (`duart_poll()` in `kernel/intr68030.c`).
- If the DUART does lose bytes, TTY says so on the console:
  `tty00: 3 receive overruns so far`.

For that the router has to obey CTS: wire SER1's RTS (the 68681's OP0) to
the WT32-ETH01's IO15, **at 3.3V** (OP0 is a 5V output: a divider or a
level shifter), and set `PPP_FLOW` to `PPP_FLOW_CTS` in its `main.c`
(`wt32-ppp-router-cts.patch` adds that setting: CTS only, as SER1 has no
CTS input for the router's RTS). Without it, nothing stops the router, but
with the kernel taking each byte at interrupt time, bytes are only lost if
the 4 KB buffer overflows: if TTY and ppp fall behind for longer than that
holds (about 180 ms at 230400).

### What's new

- **inet** (`servers/inet`), in `/usr/sbin`, started by `/etc/rc` with
  `service up` (the reincarnation server: `service` is in `/bin`). It makes
  its own `/dev/ip`, `/dev/tcp`, `/dev/udp` and `/dev/psip0` from
  `/etc/inet.conf` (`psip0 { default; };`). Changes for the 68030:
  - `sha2.c`, which makes TCP's initial sequence numbers, was little-endian
    only: the byte order is the chip's now, and the bit count is stored
    the right way round for a big-endian `u64_t` (tested against SHA-256's
    test vectors).
  - `stacktrace()` (for panics) walks Intel stack frames: here it says
    there's no trace.
  - Everything else was already careful about byte order.
- **The network library** (`lib/ip`) is in libc: sockets, `gethostbyname()`,
  the resolver, `/etc/hosts`,
  `/etc/services`, `/etc/protocols`.
- **Commands**, in `/usr/bin`: `ifconfig`, `add_route`, `pr_routes`,
  `ping`, `host`, `hostaddr`, `nonamed`, `finger`, `rdate`, `rget`, `rsh`,
  `rcp`, `rlogin`, `telnet`, `ftp`, `urlget` (and `httpget`, `ftpget`), and
  `tcpd` with the servers it runs: `in.telnetd`, `in.ftpd`, `in.rlogind`,
  `in.rshd`, `in.fingerd`.
- **ppp** (`commands/sbc3/ppp.c`, new): see below.
- **The serial line** (`drivers/tty/sbc3ser.c`): it drives channel A as
  tty00 too (when the keyboard and screen are the console; before, SER1
  was written a byte at a time, synchronously, as the console is), with
  1 KB buffers each way. `sbc3cons.c` leaves channel A to it then.
  Receiving, on channel A or B, is the kernel's (above):
  - `kernel/sbc3rx.c` (new): the buffer, the interrupt's receiving, RTS,
    and `SYS_SERIAL` (`SER_START`, `SER_READ`, `SER_FLUSH`, `SER_STOP`,
    `SER_ERRORS`), for TTY only (drivers' calls);
  - `kernel/intr68030.c`: the DUART's interrupt runs it first, keeps its
    receive interrupt on while the IRQ is masked for TTY, and only wakes
    TTY for it when TTY isn't busy (TTY collects again after enabling it);
  - `lib/syslib/sys_serial.c` (new), and the call in `<minix/com.h>`.

### ppp

```
ppp [-v] [-n] [-p] [-D] [-b baud] [-e secs] [-i psip-device] tty
```

| | |
|---|---|
| `-v` | say what's negotiated; `-vv` every control packet too; `-vvv` every IP packet as well (addresses, ports, protocol, ICMP type and code, and whether the IP, UDP and TCP checksums are right), and a damaged frame's bytes in hex |
| `-n` | don't set the interface, route or DNS servers up |
| `-p` | persist: connect again 5 seconds after the link goes down |
| `-D` | don't ask for DNS servers |
| `-b baud` | set the line's speed (otherwise as it is) |
| `-e secs` | an LCP echo request after `secs` of silence (default 10, 0 for none); 3 unanswered end the link |
| `-i dev` | the pseudo-IP device (default `/dev/psip0`; `/dev/psipN`'s IP device is `/dev/ipN`) |

PPP as RFC 1661 and 1662 (framing), with IPCP (RFC 1332) and its DNS
options (RFC 1877). It asks the server for our address and DNS servers, and
takes its address; it can receive compressed headers but doesn't send
them; it rejects authentication (the router asks none), VJ compression,
and other protocols (IPv6). When the link is up it sets the interface up
with the smallest subnet holding both addresses (`ifconfig`), the server as
the default route (`add_route`), and gives the DNS servers to `nonamed`.

Names: as on Minix generally, programs ask `nonamed`, the local name
server, which `/etc/rc` starts with inet (there's no `/etc/resolv.conf`:
the resolver's default is this machine). It answers from `/etc/hosts`
(`localhost`, `router`, `sbc3`), and asks the DNS servers for the rest:
`ppp` puts those where Minix's DHCP client would, in
`/usr/adm/dhcp.cache`, which `nonamed` rereads when it changes.

In the background (`ppp ... &`), a ^C typed for another command doesn't
stop it: without job control a ^C reaches every process started from the
shell, so `ppp` only catches it if it isn't already being ignored. It
opens the line `O_NOCTTY`, so the line has no process group for TTY to
signal either.

The link goes down when the server ends it, restarts (it sends a new
configure request, or answers an echo request with a terminate-ack, as the
router does after a reset), or stops answering echo requests. With `-p`,
`ppp` starts again; otherwise it ends.

Minix can't wait on the serial line and psip together (inet has no
`select` for psip), so `ppp` forks, as `slip` does: the parent reads the
line, the child reads psip. Both write to the line, a frame at a time; TTY
turns a second writer away with `EIO` while the first is busy, so each
waits and tries again.

### On the board

What it took, beyond the code above, to get from LCP coming up to web
pages:

- **getty on tty00** answered the router: it echoed every byte back, and
  reset the line to 9600 baud and cooked mode under `ppp`. `/etc/ttytab`
  has `#tty00` now.
- **One byte lost in every burst from the router.** Waking TTY for a
  burst's first byte kept interrupts off for about 185 us, longer than the
  FIFO lasts at 230400. The kernel now empties the FIFO again partway
  through, and on every return to a process (above). The odd overrun is
  still left at 230400, hence 115200 for now.
- **The shell logged out** a second or so after `ppp &`: a Minix 3.1.0
  bug in TTY. Each line's read-timeout timer (VTIME, which `ppp` uses)
  never said which line it was for, so it always ended the console's read
  instead, and the shell took the empty read for end-of-file.
  (`tty_init()` now sets the timer's line.)
- **`ping` through NAT**: Minix's `ping` sent every echo request with
  identifier 0. NAT tells pings apart by their identifier, as it does TCP
  and UDP by port, and couldn't map the replies back. It sends its process
  ID now, and the attempt as the sequence number.
- **DNS through NAT**: see the router's port 53 mapping, above.

`ppp -vvv` found most of these: every packet in and out, with its
checksums, and what an ICMP error was about.

### Tested

On the board, with the router at 115200 (`ppp` started from
`/etc/rc.net`, and by hand in the background):
- `ping router`, `ping 1.1.1.1`, `ping bbc.co.uk` (name lookup through
  `nonamed` and 1.1.1.1, then out through the router's NAT);
- `host bbc.co.uk`;
- `urlget http://wiki.dostuff.zone/`: a web page, over TCP;
- `telnet localhost` (TCP over loopback, a pseudo-terminal, `login`);
- no overruns at 115200.

On the build host, `ppp`, built for Linux and for
m68k Linux (big-endian, under qemu), against lwIP 2.2's PPP server,
configured as the router is (ESP-IDF's defaults: IPv6 and VJ compression
on, no authentication), over a pseudo-terminal, with a socket pair in
place of psip:
- LCP and IPCP come up; IPv6's control protocol and VJ compression are
  rejected; the address 10.42.0.2 and the DNS server come from the server;
- 48 pings and UDP echoes to the server, 0 to 1472 bytes, including
  payloads of nothing but the bytes PPP escapes, all come back intact;
- idle, the echo requests are answered; when the server ends the link,
  `ppp` says so and stops;
- junk on the line and a frame with a bad FCS are skipped; with `-p`,
  after the server restarts, `ppp` connects again and packets go.

### Not done

- 230400 without the odd overrun: the kernel's remaining long stretches
  with interrupts off.
- `nonamed` asking its DNS servers from a high port, so a NAT needs no
  mapping for it.
- `psip_select()` in inet (so `ppp` could be one process).
- PAP and CHAP: the router doesn't ask, and nothing else does yet.
- Ethernet: when there's an adapter, inet's `eth` side and a driver.

## Stage 11: FAT file systems (mtools)

Minix can't mount a FAT file system, but mtools (`commands/i386/mtools-3.9.7`,
in Minix's sources) reads and writes one from user space: FAT12, 16 and 32,
with long names. It's on the CF root, in `/usr/bin`: `mtools` and its
commands, links to it (`mdir`, `mcopy`, `mdel`, `mmd`, `mrd`, `mren`,
`mtype`, `mattrib`, `minfo`, `mformat`, `mlabel` ...).

The drives: `C:` is the monitor's FAT partition on the card in socket 0
(`/dev/dosC`, a link to `/dev/c0d0p0`), `D:` the card in socket 1
(`/dev/dosD`, `/dev/c0d1p0`). Any other device works by name (`c0d0p2:`
is `/dev/c0d0p2`), or link it to `/dev/dosX` for a drive letter `X:`
(upper case):

```
mdir C:/boot
mcopy C:/boot/minix.img /tmp
mcopy notes.txt "C:/A long name.txt"
mcopy -t C:/readme.txt .          (-t: DOS text, CR-LF, to Unix's LF)
mdel C:/old.img
```

Built as Minix's own Makefile builds it (`-DOS_Minix -DNO_CONFIG`: no
`/etc/mtools.conf`, the drives are the `/dev/dosX` links), with 2 MB for
its stack and heap: it keeps the FAT in memory, a few hundred KB for a big
FAT32 partition (`chmem` for more). Minix's `lseek()` reaches 4 GB, so
that's the largest partition it can use.

Tested on the build host, built the same way for m68k Linux (big-endian,
under qemu), on FAT12, FAT16 and FAT32 images made by Linux's `mkfs.vfat`
and filled by its mtools: it lists them (long names too), reads every file
back exactly (3 MB included), and what it writes (files, directories, long
names) Linux's mtools reads back exactly, and `fsck.vfat` finds nothing
wrong.
