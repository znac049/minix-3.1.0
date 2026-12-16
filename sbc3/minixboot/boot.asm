; boot.asm - minixboot's trampoline.
;
; Copied up to the top of the staging block and called there as
;   tramp(len, psize, nmods, src, dest, entry, new_sp)
; It never returns. It switches to its own stack, turns off interrupts,
; the caches, the MMU and transparent translation (the monitor's MMU map
; is the identity, so the code carries on at the same addresses), copies
; the staged image down to SBC3_LOAD_LOW, and jumps to the kernel with the
; registers sbc3boot.h describes:
;   a0 = boot parameters, d0 = their size, a1 = a.out headers,
;   d1 = number of modules

SBC3_PARAMS_ADDR    equ     $00000C00
SBC3_AOUT_ADDR      equ     $00000800

                section .text,code

boot_trampoline::
                move.w  #$2700,sr               ; no interrupts from here on

                ; movem fills d0-d7 then a0-a7 from consecutive longs:
                ; d0=len, d1=psize, d2=nmods, a0=src, a1=dest, a2=entry, a3=new_sp
                movem.l 4(sp),d0-d2/a0-a3
                move.l  a3,sp

                move.l  #$0808,d3               ; clear both caches, leave them off
                movec   d3,cacr

                clr.l   -(sp)                   ; MMU and transparent translation off
                pmove   (sp),tc
                pmove   (sp),tt0
                pmove   (sp),tt1
                addq.l  #4,sp

                lsr.l   #2,d0                   ; len is a multiple of 4 (of a click,
                beq.s   .go                     ; less $800, in fact)

.copy           move.l  (a0)+,(a1)+             ; dest is below src, so a forward
                subq.l  #1,d0                   ; copy is safe even if they overlap
                bne.s   .copy

.go             move.l  d1,d0                   ; size of the parameters
                move.l  d2,d1                   ; number of modules
                lea     SBC3_PARAMS_ADDR,a0
                lea     SBC3_AOUT_ADDR,a1
                jmp     (a2)

boot_trampoline_end::
