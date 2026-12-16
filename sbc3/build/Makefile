# Minix 3.1.0 for the SBC3, built on a host with gcc.
#
#   make            minix.img:   the kernel, the servers and drivers of the
#                                boot image, and a 1 MB root file system
#                                (RAM disk) with a shell
#                   minixcf.img: the same without the root file system, for
#                                a root on the CF card
#                   cfroot.img:  a 64 MB root file system for that: write it
#                                to a partition of type 81 (Minix)
#   make info       where minixboot will load minix.img
#
# Copy minix.img to the CF card and run "minixboot /cf0a/boot/minix.img";
# or with cfroot.img written to, say, the second partition of the card in
# socket 0, "minixboot /cf0a/boot/minixcf.img rootdev=c0d0p1".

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
tty_SRCS = $(addprefix $(TOP)/drivers/tty/,tty.c sbc3cons.c pty.c)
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

# ---- commands on the root file system ----
SIMPLE	= cat chmod cp date env head kill ls mkdir mknod mount od printenv \
	  printf pwd rmdir sed sleep sort stty sync tail touch umount uname wc
COMMANDS = sh halt $(SIMPLE)

sh_SRCS	= $(wildcard $(TOP)/commands/sh/sh[1-6].c)
halt_SRCS = $(TOP)/commands/reboot/halt.c $(TOP)/commands/reboot/log.c
$(foreach c,$(SIMPLE),$(eval $(c)_SRCS = $(TOP)/commands/simple/$(c).c))

all: minix.img minixcf.img cfroot.img

# ---- linking a program ----
# obj/<prog>/<file>.o from each source; then link and convert to a.out
objs = $(addprefix $(O)/$(1)/,$(notdir $(patsubst %.c,%.o,$($(1)_SRCS))))

define PROGRAM
$(O)/$(1).elf: $(call objs,$(1)) $(LIBDIR)/crtso.o $(LIBDIR)/libc.a prog.ld
	$(LD) $(LDFLAGS) -o $$@ $(LIBDIR)/crtso.o $(call objs,$(1)) \
		-L$(LIBDIR) $($(1)_LIBS) -lc $(LIBGCC)
$(O)/$(1).aout: $(O)/$(1).elf $(TOOLS)/elf2aout
	$(TOOLS)/elf2aout -b 0 -s $(2) $$< $$@
$(foreach s,$($(1)_SRCS),$(eval $(O)/$(1)/$(notdir $(s:.c=.o)): $(s) ; @mkdir -p $(O)/$(1) && $(CC) $(CFLAGS) -I$(dir $(s)) -c -o $$@ $$<))
endef

$(foreach m,$(MODULES),$(eval $(call PROGRAM,$(m),$(STACK_SERVER))))
$(foreach c,$(COMMANDS),$(eval $(call PROGRAM,$(c),$(STACK_CMD))))

# ---- the root file system and the boot image ----
ROOTFILES = $(addprefix $(O)/,$(addsuffix .aout,$(COMMANDS))) root/rc root/ttytab \
	    $(TOOLS)/mkfs68
root.img: root.proto $(ROOTFILES)
	$(TOOLS)/mkfs68 root.img 1024 root.proto
cfroot.img: root.proto cfroot.proto $(ROOTFILES)
	cat root.proto cfroot.proto > $(O)/cfroot.proto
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
