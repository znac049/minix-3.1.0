/*
 * mkimage - collect Minix a.out files into a boot image, in the format
 * installboot -image makes (boot/installboot.c), for minixboot to load.
 *
 *   mkimage output.img [name=]file ... [name=img:file]
 *
 * The first file must be the kernel. A file given as img:file is a raw
 * image (the root file system) rather than a program: it gets an a.out
 * header with the A_IMG flag and its size as the data size, and must come
 * last; the kernel makes it /dev/boot. Each module becomes a 512-byte header
 * sector (its name, NUL padded to 64 bytes, then its 32-byte a.out header),
 * followed by its text and data padded to sectors: separately for separate
 * I&D, together otherwise. The name defaults to the file's base name.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#include "../include/sbc3boot.h"

static uint32_t be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void pad(FILE *f, long n) {
    while (n-- > 0) fputc(0, f);
}

static int copy(FILE *in, FILE *out, uint32_t n) {
    char buf[4096];

    while (n > 0) {
        size_t chunk = n < sizeof(buf) ? n : sizeof(buf);

        if (fread(buf, 1, chunk, in) != chunk) return -1;
        if (fwrite(buf, 1, chunk, out) != chunk) return -1;
        n -= chunk;
    }
    return 0;
}

int main(int argc, char *argv[]) {
    FILE *out;

    if (argc < 3) {
        fprintf(stderr, "usage: mkimage output.img [name=]kernel [name=]module ...\n");
        return 1;
    }

    if (argc - 2 > SBC3_AOUT_MAX) {
        fprintf(stderr, "mkimage: at most %d modules\n", SBC3_AOUT_MAX);
        return 1;
    }

    out = fopen(argv[1], "wb");
    if (out == NULL) {
        perror(argv[1]);
        return 1;
    }

    for (int i = 2; i < argc; i++) {
        char name[SBC3_IM_NAME_MAX + 1];
        const char *path = argv[i], *eq = strchr(argv[i], '='), *slash;
        uint8_t hdr[SBC3_A_MINHDR];
        uint32_t text, data;
        FILE *in;

        memset(name, 0, sizeof(name));
        if (eq != NULL) {
            size_t len = (size_t)(eq - argv[i]);

            if (len > SBC3_IM_NAME_MAX) len = SBC3_IM_NAME_MAX;
            memcpy(name, argv[i], len);
            path = eq + 1;
        }
        else {
            slash = strrchr(path, '/');
            strncpy(name, slash ? slash + 1 : path, SBC3_IM_NAME_MAX);
        }

        if (strncmp(path, "img:", 4) == 0) {
            long size;

            path += 4;
            in = fopen(path, "rb");
            if (in == NULL || fseek(in, 0, SEEK_END) != 0 || (size = ftell(in)) < 0) {
                perror(path);
                return 1;
            }
            rewind(in);
            if (i != argc - 1) {
                fprintf(stderr, "mkimage: the image (%s) must come last\n", path);
                return 1;
            }
            memset(hdr, 0, sizeof(hdr));
            hdr[0] = SBC3_A_MAGIC0;
            hdr[1] = SBC3_A_MAGIC1;
            hdr[2] = SBC3_A_IMG;
            hdr[3] = SBC3_A_M68K;
            hdr[4] = SBC3_A_MINHDR;
            hdr[12] = size >> 24; hdr[13] = size >> 16; hdr[14] = size >> 8; hdr[15] = size;
            hdr[24] = size >> 24; hdr[25] = size >> 16; hdr[26] = size >> 8; hdr[27] = size;
            fwrite(name, 1, sizeof(name), out);
            fwrite(hdr, 1, sizeof(hdr), out);
            pad(out, SBC3_SECTOR_SIZE - sizeof(name) - sizeof(hdr));
            if (copy(in, out, (uint32_t) size) != 0) goto short_file;
            pad(out, (SBC3_SECTOR_SIZE - size % SBC3_SECTOR_SIZE) % SBC3_SECTOR_SIZE);
            fclose(in);
            continue;
        }

        in = fopen(path, "rb");
        if (in == NULL) {
            perror(path);
            return 1;
        }

        if (fread(hdr, 1, sizeof(hdr), in) != sizeof(hdr) ||
            hdr[0] != SBC3_A_MAGIC0 || hdr[1] != SBC3_A_MAGIC1) {
            fprintf(stderr, "mkimage: %s is not a Minix a.out file\n", path);
            return 1;
        }

        if (hdr[3] != SBC3_A_M68K) {
            fprintf(stderr, "mkimage: %s is not for the 68000 family (cpu $%02x)\n", path, hdr[3]);
            return 1;
        }

        if (hdr[4] != SBC3_A_MINHDR) {
            /* a longer header: skip the rest of it */
            if (fseek(in, hdr[4], SEEK_SET) != 0) {
                fprintf(stderr, "mkimage: %s: bad header length\n", path);
                return 1;
            }
            hdr[4] = SBC3_A_MINHDR;
        }

        text = be32(hdr + 8);
        data = be32(hdr + 12);

        fwrite(name, 1, sizeof(name), out);
        fwrite(hdr, 1, sizeof(hdr), out);
        pad(out, SBC3_SECTOR_SIZE - sizeof(name) - sizeof(hdr));

        if (hdr[2] & SBC3_A_SEP) {
            if (copy(in, out, text) != 0) goto short_file;
            pad(out, (SBC3_SECTOR_SIZE - text % SBC3_SECTOR_SIZE) % SBC3_SECTOR_SIZE);
            if (copy(in, out, data) != 0) goto short_file;
            pad(out, (SBC3_SECTOR_SIZE - data % SBC3_SECTOR_SIZE) % SBC3_SECTOR_SIZE);
        }
        else {
            if (copy(in, out, text + data) != 0) goto short_file;
            pad(out, (SBC3_SECTOR_SIZE - (text + data) % SBC3_SECTOR_SIZE) % SBC3_SECTOR_SIZE);
        }

        fclose(in);
        continue;

    short_file:
        fprintf(stderr, "mkimage: %s is shorter than its header says\n", path);
        return 1;
    }

    if (fclose(out) != 0) {
        perror(argv[1]);
        return 1;
    }

    return 0;
}
