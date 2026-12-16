/*
 * crtso.S - C run-time start-off for the 68000 family (the SBC3): the
 * counterpart of lib/i386/rts/crtso.s.
 *
 * PM's exec leaves the stack as: argc, argv[0..argc-1], 0, envp[...], 0,
 * then the strings; SP points at argc. (The boot processes are started by
 * the kernel with SP at the top of their memory and argc 0.)
 *
 * environ: if the program defines its own initialized 'environ', use it;
 * if not, the library's (other/environ.c) holds the magic 0x53535353 and
 * _penviron is pointed at it. *_penviron is then set to envp.
 */
	.section .text.head,"ax"
	.globl	_start, crtso, __main
_start:
crtso:
	suba.l	%fp,%fp			/* end of the frame chain */
	move.l	(%sp),%d0		/* argc */
	lea	4(%sp),%a0		/* argv */
	lea	8(%sp,%d0.l*4),%a1	/* envp */
	lea	environ,%a2
	cmpi.l	#0x53535353,(%a2)	/* the library's environ? */
	bne.s	1f
	move.l	%a2,_penviron		/* _penviron = &environ */
1:	movea.l	_penviron,%a2
	move.l	%a1,(%a2)		/* *_penviron = envp */
	move.l	%a1,-(%sp)		/* main(argc, argv, envp) */
	move.l	%a0,-(%sp)
	move.l	%d0,-(%sp)
	jsr	main
	move.l	%d0,-(%sp)
	jsr	exit
	illegal				/* exit() doesn't return */

__main:					/* for gcc */
	rts

	.data
	.globl	_penviron
	.balign	4
_penviron:
	.long	_penvp			/* &environ, or the hidden vector */

	.bss
	.globl	_penvp, _fpu_present
	.balign	4
_penvp:	.space	4
_fpu_present: .space 4			/* always 0: no FPU */
