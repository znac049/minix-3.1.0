/*
 * sbc3layout.h - where minixboot puts each boot module in memory.
 *
 * Header-only, so the same rules are compiled into minixboot (on the SBC3)
 * and imginfo (on the build host): what imginfo prints is what minixboot
 * will do.
 *
 * The rules match the kernel's main(), which rebuilds each boot process's
 * memory map from its a.out header:
 *   text clicks = a_text rounded up to a click,  if A_SEP, else 0
 *   data clicks = a_total rounded up to a click  (stack is inside data)
 *   text at the load address, data straight after the text clicks
 * So a module occupies text clicks + data clicks, and a_total must cover
 * text (common I&D only) + data + bss, or the kernel's map would be too
 * small for what was loaded.
 *
 * In the boot image (installboot -image format), a module is one header
 * sector, then for A_SEP the text padded to a sector and the data padded to
 * a sector, otherwise text and data together padded to a sector.
 */
#ifndef SBC3LAYOUT_H
#define SBC3LAYOUT_H

#include "sbc3boot.h"

#define SBC3_ALIGN(x, n)    (((uint32_t)(x) + ((uint32_t)(n) - 1)) & ~((uint32_t)(n) - 1))

typedef struct {
    uint32_t text_addr;         /* where the text goes (A_SEP only) */
    uint32_t text_len;          /* bytes of text to read there (0 if common I&D) */
    uint32_t data_addr;         /* where the data (common I&D: text+data) goes */
    uint32_t data_len;          /* bytes to read there */
    uint32_t zero_addr;         /* bss and stack: zeroed */
    uint32_t zero_len;
    uint32_t end;               /* first click after the module */
    uint32_t file_sectors;      /* sectors the module's segments take in the image */
} sbc3_place_t;

/*
 * Place a module at addr (click aligned). Returns 0, or a short reason the
 * header can't be used.
 */
static inline const char *sbc3_place(uint8_t flags, uint32_t a_text, uint32_t a_data,
                                     uint32_t a_bss, uint32_t a_total, uint32_t addr,
                                     sbc3_place_t *p) {
    uint32_t used, data_start;

    if (addr & (SBC3_CLICK_SIZE - 1)) {
        return "load address not click aligned";
    }

    if (flags & SBC3_A_SEP) {
        p->text_addr = addr;
        p->text_len = a_text;
        data_start = addr + SBC3_ALIGN(a_text, SBC3_CLICK_SIZE);
        p->data_len = a_data;
        used = a_data + a_bss;
        p->file_sectors = SBC3_ALIGN(a_text, SBC3_SECTOR_SIZE) / SBC3_SECTOR_SIZE +
                          SBC3_ALIGN(a_data, SBC3_SECTOR_SIZE) / SBC3_SECTOR_SIZE;
    }
    else {
        p->text_addr = addr;
        p->text_len = 0;
        data_start = addr;
        p->data_len = a_text + a_data;
        used = a_text + a_data + a_bss;
        p->file_sectors = SBC3_ALIGN(a_text + a_data, SBC3_SECTOR_SIZE) / SBC3_SECTOR_SIZE;
    }

    if (a_total < used) {
        return "a_total is smaller than text+data+bss";
    }

    p->data_addr = data_start;
    p->zero_addr = data_start + p->data_len;
    p->end = data_start + SBC3_ALIGN(a_total, SBC3_CLICK_SIZE);
    p->zero_len = p->end - p->zero_addr;

    return 0;
}

#endif /* SBC3LAYOUT_H */
