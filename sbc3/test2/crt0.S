/*
 * crt0.S - start-up for the stage 2 test programs.
 *
 * The kernel starts a boot process at virtual address 0 (its entry point)
 * with the stack pointer at the top of its memory. The word at virtual
 * address 4, "cookie", is in every test program: the isolation test writes
 * PM's and reads FS's, which are at the same virtual address.
 *
 * If main() returns, the process waits for messages for ever, so that it
 * neither burns the CPU nor disappears.
 */
	.section .text.head,"ax"
	.globl	_start, cookie
_start:
	bra.w	start1
cookie:
	.long	0x434F4F4B		/* "COOK" */
start1:
	jsr	main
1:	pea	idle_msg
	move.l	#0x7ACE,-(%sp)		/* ANY */
	jsr	_receive
	addq.l	#8,%sp
	bra.s	1b

	.bss
	.balign	4
idle_msg:
	.space	64			/* more than sizeof(message) */
