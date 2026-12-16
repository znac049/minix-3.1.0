/*
 * setjmp.S - setjmp and longjmp for gcc on the 68000 family.
 *
 * <setjmp.h> (for gcc, _SETJMP_SAVES_REGS = 1): a jmp_buf is
 *   int __flags      nonzero if the signal mask was saved
 *   long __mask      the signal mask
 *   void *__regs[16] here: d2-d7, a2-a6, then SP and PC
 * Only the registers a C function must preserve are saved.
 *
 *   int __setjmp(jmp_buf env, int savemask)   (setjmp, _setjmp, sigsetjmp)
 *   void longjmp(jmp_buf env, int val)         (also _longjmp)
 */
#define SIG_SETMASK	2
#define J_FLAGS		0
#define J_MASK		4
#define J_REGS		8		/* d2-d7/a2-a6: 11 longs */
#define J_SP		52
#define J_PC		56

	.text
	.globl	__setjmp, longjmp, _longjmp

__setjmp:
	move.l	4(%sp),%a0		/* env */
	move.l	8(%sp),J_FLAGS(%a0)	/* savemask */
	clr.l	J_MASK(%a0)
	movem.l	%d2-%d7/%a2-%a6,J_REGS(%a0)
	lea	4(%sp),%a1		/* the caller's SP after we return */
	move.l	%a1,J_SP(%a0)
	move.l	(%sp),J_PC(%a0)		/* where we return to */
	tst.l	J_FLAGS(%a0)
	beq.s	1f
	pea	J_MASK(%a0)		/* sigprocmask(SIG_BLOCK, NULL, &mask) */
	clr.l	-(%sp)			/* reads the mask without changing it */
	clr.l	-(%sp)
	jsr	sigprocmask
	lea	12(%sp),%sp
1:	moveq	#0,%d0
	rts

longjmp:
_longjmp:
	move.l	4(%sp),%a0		/* env */
	move.l	8(%sp),%d0		/* val */
	tst.l	J_FLAGS(%a0)
	beq.s	2f
	move.l	%d0,-(%sp)
	move.l	%a0,-(%sp)
	clr.l	-(%sp)			/* sigprocmask(SIG_SETMASK, &mask, NULL) */
	pea	J_MASK(%a0)
	move.l	#SIG_SETMASK,-(%sp)
	jsr	sigprocmask
	lea	12(%sp),%sp
	move.l	(%sp)+,%a0
	move.l	(%sp)+,%d0
2:	tst.l	%d0
	bne.s	3f
	moveq	#1,%d0			/* longjmp(env, 0) returns 1 */
3:	movem.l	J_REGS(%a0),%d2-%d7/%a2-%a6
	movea.l	J_SP(%a0),%sp
	movea.l	J_PC(%a0),%a1
	jmp	(%a1)
