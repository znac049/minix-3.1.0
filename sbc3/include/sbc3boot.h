/*
 * sbc3boot.h - the contract between minixboot and the Minix kernel on the
 * Mega-Micros SBC3 (68030).
 *
 * Shared by the host tools (elf2aout, mkimage, imginfo), by minixboot
 * (built with the Mega-DOS libraries) and by the kernel. Only #defines
 * outside the C section, so assembler files can include it too.
 *
 * Physical memory as minixboot leaves it:
 *
 *   $00000000-$000007FF  unused (the monitor's vector table used to be here;
 *                        the kernel installs its own and points VBR at it)
 *   $00000800-$00000BFF  a.out headers, one per boot module (SBC3_AOUT_ADDR),
 *                        with a_syms holding the module's load address
 *   $00000C00-$00000FFF  boot parameters (SBC3_PARAMS_ADDR): "name=value\0"
 *                        strings, ended by an empty string
 *   $00001000-...        the kernel, then each boot module, click aligned
 *   ...-end of bank 0    free
 * The "memory" parameter gives PM each bank whole, from 0: the kernel's
 * tasks have a memory map from 0 to the end of the kernel (their addresses
 * are physical), and PM takes that and each module out of the first chunk.
 *   $10000000-...        bank 1, if fitted: free
 *
 * Registers at the kernel's entry point:
 *   a0 = boot parameters, d0 = their size in bytes, a1 = a.out headers,
 *   d1 = number of modules, interrupts off (SR = $2700), caches and MMU off.
 *   The stack pointer is in memory the kernel will overwrite: the kernel
 *   must set its own before using it.
 */
#ifndef SBC3BOOT_H
#define SBC3BOOT_H

#define SBC3_CLICK_SHIFT    12                  /* 4 KB clicks = 68030 pages */
#define SBC3_CLICK_SIZE     (1 << SBC3_CLICK_SHIFT)

#define SBC3_LOAD_LOW       0x00000800          /* lowest byte minixboot writes */
#define SBC3_AOUT_ADDR      0x00000800
#define SBC3_AOUT_MAX       32                  /* 32 * 32 bytes = 1 KB */
#define SBC3_PARAMS_ADDR    0x00000C00
#define SBC3_PARAMS_MAX     1024
#define SBC3_KERNEL_BASE    0x00001000

#define SBC3_BANK0_BASE     0x00000000
#define SBC3_BANK1_BASE     0x10000000

/*
 * The kernel's text starts with a small header (after a 4-byte bra.w), so
 * minixboot can check it really is an SBC3 Minix kernel before starting it.
 */
#define SBC3_KHDR_OFFSET    4
#define SBC3_KMAGIC         0x4D58334BUL        /* "MX3K" */
#define SBC3_KHDR_VERSION   1

/* Minix a.out (include/a.out.h), as the SBC3 uses it: big-endian fields */
#define SBC3_A_MINHDR       32
#define SBC3_A_MAGIC0       0x01
#define SBC3_A_MAGIC1       0x03
#define SBC3_A_SEP          0x20
#define SBC3_A_IMG          0x08		/* an image (the root FS), not a program */
#define SBC3_A_EXEC         0x10
#define SBC3_A_M68K         0x0B

/* installboot -image format: a 512-byte sector per module for its header */
#define SBC3_SECTOR_SIZE    512
#define SBC3_IM_NAME_MAX    63

#ifndef __ASSEMBLER__
#include <stdint.h>

/* The kernel header, at SBC3_KHDR_OFFSET in the kernel's text */
typedef struct {
    uint16_t click_shift;       /* must be SBC3_CLICK_SHIFT */
    uint16_t version;           /* SBC3_KHDR_VERSION */
    uint32_t magic;             /* SBC3_KMAGIC */
} sbc3_khdr_t;

/* A Minix a.out header (32 bytes, big-endian on the SBC3) */
typedef struct {
    uint8_t  a_magic[2];
    uint8_t  a_flags;
    uint8_t  a_cpu;
    uint8_t  a_hdrlen;
    uint8_t  a_unused;
    uint16_t a_version;
    int32_t  a_text;
    int32_t  a_data;
    int32_t  a_bss;
    int32_t  a_entry;
    int32_t  a_total;
    int32_t  a_syms;            /* in the copies passed to the kernel: load address */
} sbc3_exec_t;

/* One module's header sector in the boot image */
typedef struct {
    char        name[SBC3_IM_NAME_MAX + 1];
    sbc3_exec_t process;
} sbc3_image_header_t;

#endif /* __ASSEMBLER__ */
#endif /* SBC3BOOT_H */
