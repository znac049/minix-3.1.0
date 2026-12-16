/*
 * stub.c - SBC3 bring-up kernel stub.
 *
 * Stands in for the Minix kernel to check minixboot's handoff on real
 * hardware: it prints the registers it was started with, the boot
 * parameters and the a.out header of every module, and checks what it
 * can (the kernel header, that each module's text starts with the marker
 * the dummy modules carry, that every bss and stack area was zeroed).
 * Then it waits for a key and restarts the monitor.
 *
 * Console: 68681 channel A, polled, at whatever speed the monitor set.
 */
#include <stdint.h>
#include "sbc3boot.h"

#define DUART_BASE      0xAD0001UL
#define DUART_SRA       (*(volatile uint8_t *)(DUART_BASE + 2))
#define DUART_RBA       (*(volatile uint8_t *)(DUART_BASE + 6))
#define DUART_TBA       (*(volatile uint8_t *)(DUART_BASE + 6))
#define DUART_IMR       (*(volatile uint8_t *)(DUART_BASE + 10))
#define SR_RXRDY        0x01
#define SR_TXRDY        0x04

#define MODULE_MARKER   0x4D4F4421UL    /* "MOD!" after the dummy modules' bra */

extern void sbc3_reboot(void);
extern char _start[], _etext[], __bss_start[], __bss_end[], _end[];

static void putc_raw(char c) {
    while (!(DUART_SRA & SR_TXRDY))
        ;
    DUART_TBA = (uint8_t)c;
}

static void put(char c) {
    if (c == '\n') putc_raw('\r');
    putc_raw(c);
}

static void puts_(const char *s) {
    while (*s) put(*s++);
}

static void puthex(uint32_t v, int digits) {
    for (int i = digits - 1; i >= 0; i--) {
        put("0123456789ABCDEF"[(v >> (4 * i)) & 0xF]);
    }
}

static void putdec(uint32_t v) {
    char buf[12];
    int i = 0;

    do {
        buf[i++] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    while (i) put(buf[--i]);
}

static char getc_raw(void) {
    while (!(DUART_SRA & SR_RXRDY))
        ;
    return (char)DUART_RBA;
}

/* Number of non-zero bytes in [start, start+len) */
static uint32_t nonzero(const uint8_t *start, uint32_t len) {
    uint32_t n = 0;

    while (len--) {
        if (*start++) n++;
    }
    return n;
}

static int failures;

static void check(int ok, const char *what) {
    puts_(ok ? "  ok    " : "  FAIL  ");
    puts_(what);
    put('\n');
    if (!ok) failures++;
}

void stub_main(const char *params, uint32_t psize, const sbc3_exec_t *aout, uint32_t nmods) {
    const sbc3_khdr_t *kh = (const sbc3_khdr_t *)(_start + SBC3_KHDR_OFFSET);
    uint32_t i;

    DUART_IMR = 0;                      /* the monitor's interrupts stay off */

    puts_("\n\nSBC3 Minix kernel stub\n\n");
    puts_("Entry: params $"); puthex((uint32_t)params, 8);
    puts_(" ("); putdec(psize); puts_(" bytes), aout $"); puthex((uint32_t)aout, 8);
    puts_(", "); putdec(nmods); puts_(" modules\n");
    puts_("Kernel: text $"); puthex((uint32_t)_start, 8);
    puts_("-$"); puthex((uint32_t)_etext, 8);
    puts_(", bss $"); puthex((uint32_t)__bss_start, 8);
    puts_("-$"); puthex((uint32_t)__bss_end, 8); put('\n');

    puts_("\nBoot parameters:\n");
    for (const char *p = params; p < params + psize && *p; ) {
        puts_("  ");
        while (*p) put(*p++);
        put('\n');
        p++;
    }

    puts_("\nModules:\n   #      load      text      data       bss     total  entry     first\n");
    for (i = 0; i < nmods; i++) {
        const sbc3_exec_t *h = &aout[i];
        const uint32_t *text = (const uint32_t *)h->a_syms;

        puts_("  "); putdec(i); puts_(i < 10 ? "  " : " ");
        puts_("$"); puthex((uint32_t)h->a_syms, 8);
        puts_(" "); puthex((uint32_t)h->a_text, 8);
        puts_("  "); puthex((uint32_t)h->a_data, 8);
        puts_("  "); puthex((uint32_t)h->a_bss, 8);
        puts_("  "); puthex((uint32_t)h->a_total, 8);
        puts_("  "); puthex((uint32_t)h->a_entry, 8);
        puts_("  "); puthex(text[0], 8); puthex(text[1], 8);
        put('\n');
    }

    puts_("\nChecks:\n");
    check(SBC3_KERNEL_BASE == (uint32_t)_start, "kernel linked at SBC3_KERNEL_BASE");
    check(kh->magic == SBC3_KMAGIC && kh->click_shift == SBC3_CLICK_SHIFT, "kernel header");
    check(params == (const char *)SBC3_PARAMS_ADDR && aout == (const sbc3_exec_t *)SBC3_AOUT_ADDR,
          "parameter and header addresses");
    check(nmods >= 1 && nmods <= SBC3_AOUT_MAX, "module count");
    check(aout[0].a_syms == SBC3_KERNEL_BASE, "kernel is module 0");

    for (i = 0; i < nmods && i < SBC3_AOUT_MAX; i++) {
        const sbc3_exec_t *h = &aout[i];
        uint32_t load = (uint32_t)h->a_syms;
        uint32_t file = (uint32_t)(h->a_text + h->a_data);      /* common I&D */
        uint32_t end = load + ((h->a_total + SBC3_CLICK_SIZE - 1) & ~(SBC3_CLICK_SIZE - 1UL));
        uint32_t bad;

        puts_("  module "); putdec(i); put('\n');
        check(!(load & (SBC3_CLICK_SIZE - 1)), "    click aligned");
        check(i == 0 || load >= (uint32_t)aout[i - 1].a_syms + (uint32_t)aout[i - 1].a_total,
              "    after the previous module");
        if (i > 0) {
            check(((const uint32_t *)load)[1] == MODULE_MARKER, "    text starts with the marker");
            bad = nonzero((const uint8_t *)(load + file), end - (load + file));
            check(bad == 0, "    bss and stack zeroed");
        }
    }

    puts_(failures ? "\nSome checks FAILED.\n" : "\nAll checks passed.\n");
    puts_("Press a key to restart the monitor.\n");
    (void)getc_raw();
}
