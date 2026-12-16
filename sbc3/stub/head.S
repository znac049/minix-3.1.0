/*
 * head.S - entry point of the SBC3 bring-up kernel stub.
 *
 * The first 12 bytes of the kernel's text are fixed (sbc3boot.h): a bra.w
 * over the header, then the click shift, header version and magic number
 * that minixboot checks before starting the kernel. The real kernel's
 * mpx68030.S will start the same way.
 *
 * minixboot enters here with a0 = boot parameters, d0 = their size,
 * a1 = a.out headers, d1 = number of modules, SR = $2700, MMU and caches
 * off. The stack pointer it leaves is in memory we're about to reuse, so
 * set our own first.
 */
#include "sbc3boot.h"

        .section .text.head,"ax"
        .globl  _start
_start:
        bra.w   entry                   /* 4 bytes: header follows */
        .short  SBC3_CLICK_SHIFT
        .short  SBC3_KHDR_VERSION
        .long   SBC3_KMAGIC

entry:
        move.w  #0x2700,%sr
        lea     stack_top,%sp
        move.l  %d1,-(%sp)              /* number of modules */
        move.l  %a1,-(%sp)              /* a.out headers */
        move.l  %d0,-(%sp)              /* size of boot parameters */
        move.l  %a0,-(%sp)              /* boot parameters */
        jsr     stub_main
        lea     16(%sp),%sp
        jmp     sbc3_reboot

/*
 * Restart the board as the reset switch would: reset the peripherals,
 * then take the initial SSP and PC from the ROM. The reset overlay is
 * over, so they're read from the ROM's own address ($C00000), not 0.
 */
        .text
        .globl  sbc3_reboot
sbc3_reboot:
        move.w  #0x2700,%sr
        clr.l   %d0
        movec   %d0,%vbr
        reset
        movea.l 0xC00000,%sp
        movea.l 0xC00004,%a0
        jmp     (%a0)

        .bss
        .balign 4
        .space  8192
stack_top:
