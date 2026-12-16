/*
 * imginfo - show where minixboot will load each module of a boot image,
 * and the "memory" parameter it will pass, using the same rules
 * (sbc3layout.h).
 *
 *   imginfo image [bank0-size [bank1-size]]     (sizes in hex, e.g. 800000)
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#include "../include/sbc3layout.h"

static uint32_t be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

int main(int argc, char *argv[]) {
    uint32_t bank0 = 0x800000, bank1 = 0, addr = SBC3_KERNEL_BASE;
    uint8_t sector[SBC3_SECTOR_SIZE];
    FILE *f;
    long sec = 0;
    int n = 0;

    if (argc < 2 || argc > 4) {
        fprintf(stderr, "usage: imginfo image [bank0-size [bank1-size]]\n");
        return 1;
    }
    if (argc > 2) bank0 = strtoul(argv[2], NULL, 16);
    if (argc > 3) bank1 = strtoul(argv[3], NULL, 16);

    f = fopen(argv[1], "rb");
    if (f == NULL) {
        perror(argv[1]);
        return 1;
    }

    printf("  name        load      text      data       bss     total      zero       end  entry\n");

    while (fseek(f, sec * SBC3_SECTOR_SIZE, SEEK_SET) == 0 &&
           fread(sector, 1, sizeof(sector), f) == sizeof(sector)) {
        const uint8_t *h = sector + SBC3_IM_NAME_MAX + 1;
        sbc3_place_t p;
        const char *why;

        if (h[0] != SBC3_A_MAGIC0 || h[1] != SBC3_A_MAGIC1) {
            fprintf(stderr, "imginfo: bad header at sector %ld\n", sec);
            return 1;
        }

        why = sbc3_place(h[2], be32(h + 8), be32(h + 12), be32(h + 16), be32(h + 24), addr, &p);
        if (why != NULL) {
            fprintf(stderr, "imginfo: %.*s: %s\n", SBC3_IM_NAME_MAX, (char *)sector, why);
            return 1;
        }

        printf("  %-8.8s %08x  %8u  %8u  %8u  %8u  %08x  %08x  %08x\n",
               (char *)sector, addr, be32(h + 8), be32(h + 12), be32(h + 16), be32(h + 24),
               p.zero_addr, p.end, be32(h + 20));

        addr = p.end;
        sec += 1 + p.file_sectors;
        n++;
    }

    fclose(f);

    if (n == 0) {
        fprintf(stderr, "imginfo: no modules\n");
        return 1;
    }

    if (addr > SBC3_BANK0_BASE + bank0) {
        printf("Does not fit in bank 0 ($%x bytes)\n", bank0);
        return 1;
    }

    printf("%d modules, $%x-$%x (%u KB)\n", n, SBC3_KERNEL_BASE, addr,
           (addr - SBC3_KERNEL_BASE) / 1024);
    printf("memory=%x:%x", SBC3_KERNEL_BASE, bank0 - SBC3_KERNEL_BASE);
    if (bank1) printf(",%x:%x", SBC3_BANK1_BASE, bank1);
    printf("\n");

    return 0;
}
