# Builds the bring-up kernel stub and a test boot image with dummy modules.
#
#   make            stub-image.img (kernel stub + 7 dummy modules)
#   make info       show where minixboot will load them
#
# Copy stub-image.img to the CF card (e.g. as /cf0a/boot/stub.img) and run
#   minixboot /cf0a/boot/stub.img

CROSS   ?= m68k-linux-gnu-
CC      = $(CROSS)gcc
LD      = $(CROSS)ld
TOOLS   = ../tools
INC     = -I../include
CFLAGS  = -mcpu=68030 -msoft-float -ffreestanding -fno-builtin -nostdinc \
          -isystem $(shell $(CC) -print-file-name=include) \
          -O2 -Wall -Wextra -std=c11 $(INC)
ASFLAGS = -mcpu=68030 $(INC)
LDFLAGS = -nostdlib -z noexecstack --no-warn-rwx-segments -T link.ld
LIBGCC  = $(shell $(CC) -mcpu=68030 -msoft-float -print-libgcc-file-name)

# Dummy modules standing in for the 3.1.0 boot processes
MODULES = pm fs rs tty memory log init

all: stub-image.img

$(TOOLS)/%: $(TOOLS)/%.c $(TOOLS)/../include/sbc3boot.h $(TOOLS)/../include/sbc3layout.h
	$(MAKE) -C $(TOOLS) $*

kernel.elf: head.o stub.o link.ld
	$(LD) $(LDFLAGS) --defsym=BASE=0x1000 -o $@ head.o stub.o $(LIBGCC)

kernel.aout: kernel.elf $(TOOLS)/elf2aout
	$(TOOLS)/elf2aout -b 0x1000 -s 0 -v $< $@

mod-%.o: module.S
	$(CC) $(ASFLAGS) -c -DMODULE_NAME='"$*"' -DMODULE_BSS=3000 -o $@ $<

mod-%.elf: mod-%.o link.ld
	$(LD) $(LDFLAGS) --defsym=BASE=0 -o $@ $<

mod-%.aout: mod-%.elf $(TOOLS)/elf2aout
	$(TOOLS)/elf2aout -b 0 -s 8192 -v $< $@

stub-image.img: kernel.aout $(addprefix mod-,$(addsuffix .aout,$(MODULES))) $(TOOLS)/mkimage
	$(TOOLS)/mkimage $@ kernel=kernel.aout $(foreach m,$(MODULES),$(m)=mod-$(m).aout)

info: stub-image.img $(TOOLS)/imginfo
	$(TOOLS)/imginfo $< 800000 200000

%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

%.o: %.S
	$(CC) $(ASFLAGS) -c -o $@ $<

clean:
	rm -f *.o *.elf *.aout *.img

.PHONY: all info clean
.SECONDARY:
