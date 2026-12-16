/*
 * klib68030.S - small 68030 helpers for the kernel. Plays the part of
 * klib386.s. All take their arguments on the stack (gcc's convention) and
 * may change d0, d1, a0 and a1 only.
 */

/*===========================================================================*
 *			intr_disable, intr_enable			     *
 *===========================================================================*/
	.text
	.globl	intr_disable, intr_enable, intr_save, intr_restore
intr_disable:
	ori.w	#0x0700,%sr
	rts

intr_enable:
	andi.w	#0xF8FF,%sr
	rts

/* unsigned intr_save(void): disable interrupts, returning the old SR */
intr_save:
	moveq	#0,%d0
	move.w	%sr,%d0
	ori.w	#0x0700,%sr
	rts

/* void intr_restore(unsigned sr): put back the interrupt mask intr_save()
 * returned (only the mask: the condition codes are the caller's own).
 */
intr_restore:
	move.w	%sr,%d0
	andi.w	#0xF8FF,%d0
	move.l	4(%sp),%d1
	andi.w	#0x0700,%d1
	or.w	%d1,%d0
	move.w	%d0,%sr
	rts

/*===========================================================================*
 *				phys_copy				     *
 *===========================================================================*/
/* void phys_copy(phys_bytes source, phys_bytes dest, phys_bytes count)
 * The kernel sees physical memory (supervisor accesses aren't translated),
 * so this is a plain memory copy: in longs when both addresses are even
 * (the 68030 copes with longs at any even address), else in bytes.
 */
	.globl	phys_copy
phys_copy:
	move.l	4(%sp),%a0		/* source */
	move.l	8(%sp),%a1		/* destination */
	move.l	12(%sp),%d0		/* count */
	beq.s	pc_done
	move.l	%a0,%d1
	btst	#0,%d1
	bne.s	pc_bytes		/* an odd address: bytes all the way */
	move.l	%a1,%d1
	btst	#0,%d1
	bne.s	pc_bytes
	move.l	%d0,%d1
	lsr.l	#4,%d1			/* 16-byte blocks */
	beq.s	pc_longs
pc_block:
	move.l	(%a0)+,(%a1)+
	move.l	(%a0)+,(%a1)+
	move.l	(%a0)+,(%a1)+
	move.l	(%a0)+,(%a1)+
	subq.l	#1,%d1
	bne.s	pc_block
pc_longs:
	moveq	#15,%d1
	and.l	%d1,%d0			/* what's left: 0-15 bytes */
	beq.s	pc_done
pc_bytes:
	move.b	(%a0)+,(%a1)+
	subq.l	#1,%d0
	bne.s	pc_bytes
pc_done:
	rts

/*===========================================================================*
 *				phys_memset				     *
 *===========================================================================*/
/* void phys_memset(phys_bytes dest, unsigned long pattern, phys_bytes count)
 * Fill count bytes with the 32-bit pattern, repeated from the start.
 */
	.globl	phys_memset
phys_memset:
	move.l	4(%sp),%a0		/* destination */
	move.l	8(%sp),%d1		/* pattern */
	move.l	12(%sp),%d0		/* count */
	beq.s	pm_done
	btst	#0,7(%sp)		/* odd destination: bytes only */
	bne.s	pm_bytes
pm_longs:
	cmpi.l	#4,%d0
	blo.s	pm_bytes
	move.l	%d1,(%a0)+
	subq.l	#4,%d0
	bne.s	pm_longs
	rts
pm_bytes:
	rol.l	#8,%d1			/* next byte of the pattern, high first */
	move.b	%d1,(%a0)+
	subq.l	#1,%d0
	bne.s	pm_bytes
pm_done:
	rts

/*===========================================================================*
 *				idle_task				     *
 *===========================================================================*/
/* The IDLE task: wait for an interrupt, in supervisor mode with every
 * level enabled. Never returns.
 */
	.globl	idle_task
idle_task:
1:	stop	#0x2000
	bra.s	1b

/*===========================================================================*
 *				level0					     *
 *===========================================================================*/
/* void level0(void (*func)(void))
 * Kernel tasks already run in supervisor mode, so just call it.
 */
	.globl	level0
level0:
	move.l	4(%sp),%a0
	jmp	(%a0)

/*===========================================================================*
 *				read_cpu_flags				     *
 *===========================================================================*/
	.globl	read_cpu_flags
read_cpu_flags:
	moveq	#0,%d0
	move.w	%sr,%d0
	rts

/*===========================================================================*
 *			    MMU and cache control			     *
 *===========================================================================*/
	.globl	set_vbr, mmu_set_tc, mmu_set_tt0, mmu_set_tt1, mmu_set_crp, cache_set
set_vbr:
	move.l	4(%sp),%d0
	movec	%d0,%vbr
	rts

mmu_set_tc:
	pmove	4(%sp),%tc		/* also flushes the ATC */
	rts

mmu_set_tt0:
	pmove	4(%sp),%tt0
	rts

mmu_set_tt1:
	pmove	4(%sp),%tt1
	rts

mmu_set_crp:				/* void mmu_set_crp(unsigned long crp[2]) */
	move.l	4(%sp),%a0
	pmove	(%a0),%crp		/* also flushes the ATC */
	rts

cache_set:
	move.l	4(%sp),%d0
	movec	%d0,%cacr
	rts

/*===========================================================================*
 *				board_reset				     *
 *===========================================================================*/
/* Restart the board as the reset switch does: reset the peripherals, then
 * take the initial SSP and PC from the ROM. The reset overlay is over, so
 * they're read from the ROM's own address ($C00000), not from 0.
 */
	.globl	board_reset
board_reset:
	move.w	#0x2700,%sr
	clr.l	-(%sp)			/* MMU off */
	pmove	(%sp),%tc
	pmove	(%sp),%tt0
	pmove	(%sp),%tt1
	clr.l	%d0
	movec	%d0,%cacr
	movec	%d0,%vbr
	reset
	movea.l	0xC00000,%sp
	movea.l	0xC00004,%a0
	jmp	(%a0)
