# minixboot: boots Minix from Mega-DOS. Built like the other disk-image
# programs (needs MEGA_MICROS_DIR, the libraries built, vasm on the PATH).
#
# Put it on whichever disk you like with DISKS=..., or just copy
# obj/minixboot to the CF card.

DISKS = romdisk

ifndef MEGA_MICROS_DIR
$(error ERROR: MEGA_MICROS_DIR not set)
endif

-include $(MEGA_MICROS_DIR)/src/diskimages/stdenv.mk

FLAGS += -I$(CURDIR)/../include
MAP = obj/minixboot.map
