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
then reads the ACRTC MODE jumper (input port IP5):

| Keyboard controller | ACRTC-3 | ACRTC MODE | Console | tty00 |
|---|---|---|---|---|
| no | either | either | SER1 | SER2, a serial line |
| yes | yes | fitted | keyboard and screen | SER1 |
| yes | yes | open | SER1 | keyboard and screen |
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
