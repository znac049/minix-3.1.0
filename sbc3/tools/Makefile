# Host tools for building SBC3 boot images
HOSTCC  ?= cc
CFLAGS  ?= -O2 -Wall -Wextra -std=c99 -D_POSIX_C_SOURCE=200809L

TOOLS = elf2aout mkimage imginfo mkfs68

all: $(TOOLS)

%: %.c ../include/sbc3boot.h ../include/sbc3layout.h
	$(HOSTCC) $(CFLAGS) -o $@ $<

clean:
	rm -f $(TOOLS)

.PHONY: all clean
