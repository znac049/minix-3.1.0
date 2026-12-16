/*
 * module.S - a dummy boot module for testing minixboot with the stub.
 * Its text starts with a bra.w then the marker "MOD!", which the stub
 * checks; it has some initialised data and some bss.
 */
        .section .text.head,"ax"
        .globl  _start
_start:
        bra.w   _start
        .long   0x4D4F4421              /* "MOD!" */

        .data
        .asciz  MODULE_NAME
        .balign 4
        .long   0x12345678

        .bss
        .space  MODULE_BSS
