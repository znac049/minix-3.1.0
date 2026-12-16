/*
 * __sigreturn.S - where a signal handler returns to (the counterpart of
 * lib/i386/rts/__sigreturn.s). The kernel built a struct sigframe on the
 * stack (<sys/sigcontext.h>); after the handler's rts the stack holds
 * signo, code, scp, fp, retadr2, scpcopy. Drop the first four, leaving
 * retadr2 as the return address and scpcopy as the argument of
 * _sigreturn(scp).
 */
	.text
	.globl	__sigreturn
__sigreturn:
	lea	16(%sp),%sp
	jmp	_sigreturn
