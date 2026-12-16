# Minix 3.1.0 for the SBC3, built on a host with gcc.
#
#   make            minix.img:   a boot image: the kernel, the servers and
#                                drivers, and a 1.5 MB root file system that
#                                runs from RAM (changes are lost at halt)
#                   minixcf.img: a boot image without a root file system, for
#                                a root on the CF card (rootdev=...)
#                   cfroot.img:  a 64 MB root file system for that: write it
#                                with dd to a partition of type 81 (Minix)
#   make info       where minixboot will load minix.img
#
# The boot images are files: copy them to the monitor's FAT partition, and
# run "minixboot /cf0a/boot/minix.img"; or with cfroot.img written to, say,
# the second partition of the card in socket 0,
# "minixboot /cf0a/boot/minixcf.img rootdev=c0d0p1".

# (tty, the command, would clash with the tty driver's files in obj/)
.DEFAULT_GOAL := all

CROSS	?= m68k-linux-gnu-
CC	= $(CROSS)gcc
LD	= $(CROSS)ld
TOP	= ../..
TOOLS	= ../tools
LIBDIR	= $(TOP)/lib/obj68030
KERNEL	= $(TOP)/kernel/obj68030/kernel

DEFS	= -D_MINIX_MACHINE=_MACHINE_SBC3 -D_EM_WSIZE=4 -D_EM_PSIZE=4 -D_EM_LSIZE=4 \
	  -D_MINIX -D_POSIX_SOURCE -D__minix=1
CFLAGS	= -m68030 -msoft-float -ffreestanding -fno-builtin -fno-strict-aliasing \
	  -std=gnu89 -O2 -w -MMD -MP -nostdinc -I$(TOP)/include $(DEFS)
LDFLAGS	= -nostdlib -z noexecstack --no-warn-rwx-segments -T prog.ld
LIBGCC	= $(shell $(CC) -m68030 -msoft-float -print-libgcc-file-name)
O	= obj

# Stack (and heap) space given to each program, as chmem would
STACK_SERVER	= 65536
STACK_CMD	= 131072

# ---- the boot image: kernel/table.c's order, then the root file system ----
MODULES = pm fs rs tty memory log driver init

pm_SRCS	= $(addprefix $(TOP)/servers/pm/,main.c forkexit.c break.c exec.c \
	  time.c timers.c signal.c alloc.c utility.c table.c trace.c getset.c misc.c)
pm_LIBS	= -lsys -lsysutil -ltimers
fs_SRCS	= $(addprefix $(TOP)/servers/fs/,main.c open.c read.c write.c pipe.c \
	  dmap.c device.c path.c mount.c link.c super.c inode.c cache.c cache2.c \
	  filedes.c stadir.c protect.c time.c lock.c misc.c utility.c select.c \
	  timers.c table.c cdprobe.c)
fs_LIBS	= -lsys -lsysutil -ltimers
rs_SRCS	= $(addprefix $(TOP)/servers/rs/,rs.c manager.c)
rs_LIBS	= -lsys -lsysutil
tty_SRCS = $(addprefix $(TOP)/drivers/tty/,tty.c sbc3cons.c sbc3ser.c sbc3kbd.c \
	   sbc3scr.c sbc3font.c pty.c)
tty_LIBS = -lsys -lsysutil -ltimers
memory_SRCS = $(TOP)/drivers/memory/memory.c $(TOP)/drivers/libdriver/driver.c
memory_LIBS = -lsys -lsysutil
log_SRCS = $(addprefix $(TOP)/drivers/log/,log.c diag.c kputc.c) \
	   $(TOP)/drivers/libdriver/driver.c
log_LIBS = -lsys -lsysutil
driver_SRCS = $(TOP)/drivers/sbc3_cf/sbc3_cf.c $(TOP)/drivers/libdriver/driver.c \
	      $(TOP)/drivers/libdriver/drvlib.c
driver_LIBS = -lsys -lsysutil
init_SRCS = $(TOP)/servers/init/init.c

# ---- commands ----
# /bin, on both root file systems: the shell (ash) and the basics
BIN_SIMPLE = cat chmod cp date df env fsck getty grep head intr kill login ls \
	  mkdir mkfs mknod mount od passwd printenv printf printroot pwd readall \
	  rmdir sed sleep sort stty su sync tail touch umount uname update wc
BIN_IBM	= part partition repartition	# from commands/ibm: partition tables
BIN	= sh halt $(BIN_SIMPLE) $(BIN_IBM)
BIN_LINKS = reboot:halt ln:cp mv:cp rm:cp
# and on both: getty runs /usr/bin/login, and crypt() runs /usr/lib/pwdauth
LIB_SIMPLE = pwdauth

# /usr/bin, on the CF root file system only
USR_SIMPLE = banner basename cal calendar cdiff cgrep chmem chown chroot ci \
	  cksum cmp co comm compress crc cut dd dev2name devsize dhrystone diff \
	  dirname du ed expand factor fgrep file find fold id ifdef install \
	  join last look mkfifo nice nm paste pr rev shar size split stat \
	  strings strip sum sysenv tar tee termcap time tr treecmp tsort ttt \
	  uniq unexpand uud uue which who whoami write xargs yes
USR_LINKS = uncompress:compress zcat:compress

COMMANDS = $(BIN) $(LIB_SIMPLE) $(USR_SIMPLE)

halt_SRCS = $(TOP)/commands/reboot/halt.c $(TOP)/commands/reboot/log.c
$(foreach c,$(BIN_SIMPLE) $(LIB_SIMPLE) $(USR_SIMPLE),$(eval $(c)_SRCS = $(TOP)/commands/simple/$(c).c))
$(foreach c,$(BIN_IBM),$(eval $(c)_SRCS = $(TOP)/commands/ibm/$(c).c))
df_CFLAGS = -I$(TOP)
# More stack and heap for the disk tools, for big file systems
fsck_STACK = 1048576
mkfs_STACK = 524288
part_STACK = 262144

# ash, from commands/ash: some of its sources are generated, by scripts and
# by programs built for the host (mksignames with Minix's signal numbers)
HOSTCC	= gcc
ASH	= $(O)/ash-src
ASH_SRCS = builtins.c cd.c dirent.c error.c eval.c exec.c expand.c input.c \
	  jobs.c mail.c main.c memalloc.c miscbltin.c mystring.c nodes.c \
	  options.c parser.c redir.c show.c signames.c syntax.c trap.c \
	  output.c var.c init.c
ASH_GEN	= $(addprefix $(ASH)/,$(ASH_SRCS)) \
	  $(addprefix $(ASH)/bltin/,echo.c expr.c operators.c regexp.c)
EDITLINE = $(addprefix $(TOP)/lib/editline/,editline.c complete.c sysunix.c)
sh_SRCS	= $(ASH_GEN) $(EDITLINE)
sh_CFLAGS = -DSHELL -I$(ASH) -I$(TOP)/lib/editline -fcommon \
	  -DANSI_ARROWS -DHAVE_STDLIB -DHAVE_TCGETATTR -DHIDE -DUSE_DIRENT \
	  -DHIST_SIZE=100 -DUSE_TERMCAP -DSYS_UNIX

$(ASH_GEN): $(O)/ash.stamp ;
$(O)/ash.stamp: $(wildcard $(TOP)/commands/ash/* $(TOP)/commands/ash/bltin/*) $(TOP)/include/signal.h
	rm -rf $(ASH) && mkdir -p $(O) && cp -r $(TOP)/commands/ash $(ASH)
	cd $(ASH) && sh mktokens && sh mkbuiltins shell.h builtins.table
	cd $(ASH) && sed 's/^FILE \*infp = stdin;/FILE *infp;/' mknodes.c > host-mknodes.c && \
		$(HOSTCC) -w -std=gnu89 -o mknodes host-mknodes.c && ./mknodes nodetypes nodes.c.pat
	cd $(ASH) && $(HOSTCC) -w -std=gnu89 -o mksyntax mksyntax.c && ./mksyntax
	$(CC) -E -dM -nostdinc -I$(TOP)/include $(DEFS) $(TOP)/include/signal.h | \
		grep -E '^#define SIG[A-Z0-9]+ +[0-9]+' > $(ASH)/minixsig.h
	cd $(ASH) && sed 's|#include <signal.h>|#include "minixsig.h"|' mksignames.c > host-mksignames.c && \
		$(HOSTCC) -w -std=gnu89 -o mksignames host-mksignames.c && ./mksignames
	cd $(ASH)/bltin && sh mkexpr
	cd $(ASH) && $(HOSTCC) -w -std=gnu89 -o mkinit mkinit.c && ./mkinit true $(filter-out init.c,$(ASH_SRCS))
	touch $@

all: minix.img minixcf.img cfroot.img

# ---- linking a program ----
# obj/<prog>/<file>.o from each source; then link and convert to a.out
objs = $(addprefix $(O)/$(1)/,$(notdir $(patsubst %.c,%.o,$($(1)_SRCS))))

define PROGRAM
$(O)/$(1).elf: $(call objs,$(1)) $(LIBDIR)/crtso.o $(LIBDIR)/libc.a prog.ld
	$(LD) $(LDFLAGS) -o $$@ $(LIBDIR)/crtso.o $(call objs,$(1)) \
		-L$(LIBDIR) $($(1)_LIBS) -lc $(LIBGCC)
$(O)/$(1).aout: $(O)/$(1).elf $(TOOLS)/elf2aout
	$(TOOLS)/elf2aout -b 0 -s $(or $($(1)_STACK),$(2)) $$< $$@
$(foreach s,$($(1)_SRCS),$(eval $(O)/$(1)/$(notdir $(s:.c=.o)): $(s) ; @mkdir -p $(O)/$(1) && $(CC) $(CFLAGS) $($(1)_CFLAGS) -I$(dir $(s)) -c -o $$@ $$<))
endef

$(foreach m,$(MODULES),$(eval $(call PROGRAM,$(m),$(STACK_SERVER))))
$(foreach c,$(COMMANDS),$(eval $(call PROGRAM,$(c),$(STACK_CMD))))

# ---- the root file system and the boot image ----
# The prototypes: root.proto (directories, devices, /etc), then the
# commands, listed here; the CF root adds cfroot.proto and /usr/bin.
ROOT_KB	= 1536
ETCFILES = $(wildcard root/*)
proto_files = $(foreach c,$(2),echo "f $(1)/$(c) 755 $(O)/$(c).aout";)
proto_links = $(foreach l,$(2),echo "l $(1)/$(word 1,$(subst :, ,$(l))) $(1)/$(word 2,$(subst :, ,$(l)))";)

$(O)/bin.proto: Makefile
	@mkdir -p $(O)
	( $(call proto_files,/bin,$(BIN)) $(call proto_links,/bin,$(BIN_LINKS)) \
	  $(call proto_files,/usr/lib,$(LIB_SIMPLE)) echo "l /usr/bin/login /bin/login" ) > $@
$(O)/usrbin.proto: Makefile
	@mkdir -p $(O)
	( $(call proto_files,/usr/bin,$(USR_SIMPLE)) $(call proto_links,/usr/bin,$(USR_LINKS)) ) > $@

root.img: root.proto $(O)/bin.proto $(addprefix $(O)/,$(addsuffix .aout,$(BIN) $(LIB_SIMPLE))) $(ETCFILES) $(TOOLS)/mkfs68
	cat root.proto $(O)/bin.proto > $(O)/root.proto
	$(TOOLS)/mkfs68 root.img $(ROOT_KB) $(O)/root.proto
cfroot.img: root.proto cfroot.proto $(O)/bin.proto $(O)/usrbin.proto \
	    $(addprefix $(O)/,$(addsuffix .aout,$(COMMANDS))) $(ETCFILES) $(TOOLS)/mkfs68
	cat root.proto $(O)/bin.proto cfroot.proto $(O)/usrbin.proto > $(O)/cfroot.proto
	$(TOOLS)/mkfs68 -i 8192 cfroot.img 65536 $(O)/cfroot.proto

minix.img: $(KERNEL) $(addprefix $(O)/,$(addsuffix .aout,$(MODULES))) root.img $(TOOLS)/mkimage
	$(TOOLS)/mkimage $@ kernel=$(KERNEL) $(foreach m,$(MODULES),$(m)=$(O)/$(m).aout) \
		boot=img:root.img

minixcf.img: $(KERNEL) $(addprefix $(O)/,$(addsuffix .aout,$(MODULES))) $(TOOLS)/mkimage
	$(TOOLS)/mkimage $@ kernel=$(KERNEL) $(foreach m,$(MODULES),$(m)=$(O)/$(m).aout)

info: minix.img $(TOOLS)/imginfo
	$(TOOLS)/imginfo $< 800000 200000

$(KERNEL): FORCE
	$(MAKE) -C $(TOP)/kernel -f Makefile.sbc3
$(LIBDIR)/crtso.o $(LIBDIR)/libc.a: FORCE
	$(MAKE) -C $(TOP)/lib -f Makefile.sbc3
$(TOOLS)/%: $(TOOLS)/%.c $(TOOLS)/../include/sbc3boot.h $(TOOLS)/../include/sbc3layout.h
	$(MAKE) -C $(TOOLS) $*

clean:
	rm -rf $(O) minix.img minixcf.img root.img cfroot.img

.PHONY: all info clean FORCE
.SECONDARY:

-include $(shell find $(O) -name '*.d' 2>/dev/null)
