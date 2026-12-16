/*
 * elf2aout - convert a static m68k ELF executable into a Minix a.out for
 * the SBC3.
 *
 *   elf2aout [-b base] [-s stack] [-v] input.elf output
 *
 * The program must be linked as one image starting at the base address
 * (0 for servers and user programs, SBC3_KERNEL_BASE for the kernel), with
 * the executable segment first. The result is a common I&D a.out:
 *   a_text  = from the base to the end of the last executable segment
 *   a_data  = from there to the end of the file-backed data
 *   a_bss   = the rest of the memory image
 *   a_total = text + data + bss + stack   (stack from -s, default 32 KB)
 * Gaps between segments are filled with zeros. Header fields are written
 * big-endian, as the 68030 reads them.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>

#include "../include/sbc3boot.h"

#define PT_LOAD     1
#define PF_X        1
#define EM_68K      4
#define ET_EXEC     2

static const char *prog = "elf2aout";

static void die(const char *fmt, const char *arg) {
    fprintf(stderr, "%s: ", prog);
    fprintf(stderr, fmt, arg);
    fputc('\n', stderr);
    exit(1);
}

static uint32_t be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static uint16_t be16(const uint8_t *p) {
    return (uint16_t)((p[0] << 8) | p[1]);
}

static void put32(uint8_t *p, uint32_t v) {
    p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v;
}

static uint8_t *read_file(const char *path, long *size) {
    FILE *f = fopen(path, "rb");
    uint8_t *buf;

    if (f == NULL) die("can't open %s", path);
    if (fseek(f, 0, SEEK_END) != 0 || (*size = ftell(f)) < 0) die("can't size %s", path);
    rewind(f);
    buf = malloc(*size ? *size : 1);
    if (buf == NULL) die("out of memory reading %s", path);
    if (fread(buf, 1, *size, f) != (size_t)*size) die("can't read %s", path);
    fclose(f);
    return buf;
}

int main(int argc, char *argv[]) {
    uint32_t base = 0, stack = 32 * 1024;
    int verbose = 0, c;
    long fsize;
    uint8_t *elf, hdr[SBC3_A_MINHDR];
    uint32_t phoff, entry, text_end = 0, file_end = 0, mem_end = 0;
    uint16_t phnum, phentsize;
    uint8_t *image;
    FILE *out;

    while ((c = getopt(argc, argv, "b:s:v")) != -1) {
        switch (c) {
            case 'b': base = strtoul(optarg, NULL, 0); break;
            case 's': stack = strtoul(optarg, NULL, 0); break;
            case 'v': verbose = 1; break;
            default:
                fprintf(stderr, "usage: %s [-b base] [-s stack] [-v] input.elf output\n", prog);
                return 1;
        }
    }

    if (argc - optind != 2) {
        fprintf(stderr, "usage: %s [-b base] [-s stack] [-v] input.elf output\n", prog);
        return 1;
    }

    elf = read_file(argv[optind], &fsize);

    if (fsize < 52 || memcmp(elf, "\177ELF", 4) != 0 || elf[4] != 1 || elf[5] != 2) {
        die("%s is not a 32-bit big-endian ELF file", argv[optind]);
    }

    if (be16(elf + 16) != ET_EXEC || be16(elf + 18) != EM_68K) {
        die("%s is not an m68k executable", argv[optind]);
    }

    entry = be32(elf + 24);
    phoff = be32(elf + 28);
    phentsize = be16(elf + 42);
    phnum = be16(elf + 44);

    if (phentsize != 32 || phoff + (uint32_t)phnum * 32 > (uint32_t)fsize) {
        die("%s has bad program headers", argv[optind]);
    }

    /* First pass: the extent of the memory image */
    for (int i = 0; i < phnum; i++) {
        const uint8_t *ph = elf + phoff + i * 32;
        uint32_t vaddr = be32(ph + 8), filesz = be32(ph + 16), memsz = be32(ph + 20);

        if (be32(ph) != PT_LOAD || memsz == 0) continue;

        if (vaddr < base) die("%s has a segment below the base address", argv[optind]);
        if (filesz > memsz) die("%s has a segment bigger in the file than in memory", argv[optind]);

        if (be32(ph + 24) & PF_X) {
            if (vaddr - base + memsz > text_end) text_end = vaddr - base + memsz;
        }
        if (filesz && vaddr - base + filesz > file_end) file_end = vaddr - base + filesz;
        if (vaddr - base + memsz > mem_end) mem_end = vaddr - base + memsz;
    }

    if (mem_end == 0) die("%s has no loadable segments", argv[optind]);
    if (text_end == 0) die("%s has no executable segment", argv[optind]);
    if (entry < base || entry - base >= text_end) die("%s: entry point is outside the text", argv[optind]);
    if (file_end < text_end) file_end = text_end;   /* text is always file-backed */

    /* Second pass: copy the file-backed parts into a zeroed image */
    image = calloc(1, file_end);
    if (image == NULL) die("out of memory (%s)", argv[optind]);

    for (int i = 0; i < phnum; i++) {
        const uint8_t *ph = elf + phoff + i * 32;
        uint32_t offset = be32(ph + 4), vaddr = be32(ph + 8), filesz = be32(ph + 16);

        if (be32(ph) != PT_LOAD || filesz == 0) continue;
        if (offset + filesz > (uint32_t)fsize) die("%s is truncated", argv[optind]);
        memcpy(image + (vaddr - base), elf + offset, filesz);
    }

    memset(hdr, 0, sizeof(hdr));
    hdr[0] = SBC3_A_MAGIC0;
    hdr[1] = SBC3_A_MAGIC1;
    hdr[2] = SBC3_A_EXEC;
    hdr[3] = SBC3_A_M68K;
    hdr[4] = SBC3_A_MINHDR;
    put32(hdr + 8, text_end);                       /* a_text */
    put32(hdr + 12, file_end - text_end);           /* a_data */
    put32(hdr + 16, mem_end - file_end);            /* a_bss */
    put32(hdr + 20, entry);                         /* a_entry */
    put32(hdr + 24, mem_end + stack);               /* a_total */
    put32(hdr + 28, 0);                             /* a_syms */

    out = fopen(argv[optind + 1], "wb");
    if (out == NULL) die("can't create %s", argv[optind + 1]);
    if (fwrite(hdr, 1, sizeof(hdr), out) != sizeof(hdr) ||
        fwrite(image, 1, file_end, out) != file_end ||
        fclose(out) != 0) {
        die("can't write %s", argv[optind + 1]);
    }

    if (verbose) {
        printf("%s: text %u, data %u, bss %u, stack %u, total %u, entry $%08x\n",
               argv[optind + 1], text_end, file_end - text_end, mem_end - file_end,
               stack, mem_end + stack, entry);
    }

    return 0;
}
