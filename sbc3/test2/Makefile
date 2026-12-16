# Stage 2 test image: the 68030 kernel with test programs in the slots of
# the boot processes (see test2.c).
#
#   make            test2.img
#   make info       where minixboot will load it
#
# Copy test2.img to the CF card and run "minixboot /cf1a/boot/test2.img".

CROSS	?= m68k-linux-gnu-
CC	= $(CROSS)gcc
LD	= $(CROSS)ld
TOP	= ../..
TOOLS	= ../tools
KERNEL	= $(TOP)/kernel/obj68030/kernel

DEFS	= -D_MINIX_MACHINE=_MACHINE_SBC3 -D_EM_WSIZE=4 -D_EM_PSIZE=4 -D_EM_LSIZE=4
INCS	= -nostdinc -I$(TOP)/include
CFLAGS	= -m68030 -msoft-float -ffreestanding -fno-builtin -std=gnu89 -O2 \
	  -Wall -Wno-parentheses -Wno-implicit-int -Wno-unused -MMD -MP $(DEFS) $(INCS)
ASFLAGS	= -m68030 -D__ASSEMBLER__ -MMD -MP $(DEFS) $(INCS)
LDFLAGS	= -nostdlib -z noexecstack --no-warn-rwx-segments -T ../stub/link.ld --defsym=BASE=0
LIBGCC	= $(shell $(CC) -m68030 -msoft-float -print-libgcc-file-name)

O	= obj
SYSLIB	= taskcall sys_in sys_out sys_vircopy sys_times sys_setalarm \
	  sys_getsig sys_endsig sys_exit sys_abort
LIBOBJS	= $(O)/crt0.o $(O)/_ipc.o $(addprefix $(O)/,$(addsuffix .o,$(SYSLIB)))

# The boot processes, in kernel/table.c's order, and the role each plays
MODULES	= pm fs rs tty memory log driver init
ROLE_pm		= TESTER
ROLE_fs		= ECHO_SRV
ROLE_rs		= FAULTER
ROLE_tty	= CONSOLE
ROLE_memory	= IDLE_SRV
ROLE_log	= IDLE_SRV
ROLE_driver	= IDLE_SRV
ROLE_init	= SPINNER

all: test2.img

test2.img: $(KERNEL) $(addprefix $(O)/,$(addsuffix .aout,$(MODULES))) $(TOOLS)/mkimage
	$(TOOLS)/mkimage $@ kernel=$(KERNEL) $(foreach m,$(MODULES),$(m)=$(O)/$(m).aout)

info: test2.img $(TOOLS)/imginfo
	$(TOOLS)/imginfo $< 800000 200000

$(KERNEL):
	$(MAKE) -C $(TOP)/kernel -f Makefile.sbc3

$(TOOLS)/%: $(TOOLS)/%.c $(TOOLS)/../include/sbc3boot.h $(TOOLS)/../include/sbc3layout.h
	$(MAKE) -C $(TOOLS) $*

$(O)/%.aout: $(O)/%.elf $(TOOLS)/elf2aout
	$(TOOLS)/elf2aout -b 0 -s 16384 $< $@

$(O)/%.elf: $(O)/test2-%.o $(LIBOBJS)
	$(LD) $(LDFLAGS) -o $@ $(O)/crt0.o $< $(filter-out $(O)/crt0.o,$(LIBOBJS)) $(LIBGCC)

$(O)/test2-%.o: test2.c | $(O)
	$(CC) $(CFLAGS) -DROLE=$(ROLE_$*) -c -o $@ $<

$(O)/crt0.o: crt0.S | $(O)
	$(CC) $(ASFLAGS) -c -o $@ $<
$(O)/_ipc.o: $(TOP)/lib/m68k/rts/_ipc.S | $(O)
	$(CC) $(ASFLAGS) -c -o $@ $<
$(O)/%.o: $(TOP)/lib/syslib/%.c | $(O)
	$(CC) $(CFLAGS) -D_MINIX -D_POSIX_SOURCE -c -o $@ $<

$(O):
	mkdir -p $(O)

clean:
	rm -rf $(O) test2.img

.PHONY: all info clean $(KERNEL)
.SECONDARY:

-include $(wildcard $(O)/*.d)
