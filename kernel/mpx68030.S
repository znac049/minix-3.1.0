/*
 * mpx68030.S - kernel entry, traps, interrupts and process switching for
 * the 68030 (the SBC3). Plays the part of mpx386.s.
 *
 * Processes and the kernel:
 *   - User processes (servers, drivers, init, everything else) run in user
 *     mode, on their own stacks (USP), in their own address space: the MMU
 *     maps virtual address 0 to their memory (sbc3.c), using the root
 *     pointer kept in their process table entry (p_crp).
 *   - Kernel tasks (IDLE, CLOCK, SYSTEM) run in supervisor mode on their own
 *     stacks (in t_stack). Supervisor accesses are not translated (TT0), so
 *     the kernel and its tasks see physical memory.
 *   - The kernel proper runs on k_stack with interrupts masked (IPL 7), and
 *     is entered only through the vector table: exceptions (exc_entry),
 *     interrupts (irq_entry), and the IPC trap, TRAP #1 (ipc_entry).
 *
 * As in mpx386.s, k_reenter counts entries: -1 while a process runs. On
 * entry from a process (k_reenter becomes 0) the registers are saved in the
 * process table, the CPU's exception frame is dropped, and the kernel
 * continues on k_stack. restart() builds a format 0 frame for whichever
 * process runs next and returns to it with RTE. An exception inside the
 * kernel itself (k_reenter > 0) is fatal (kernel_fault).
 *
 * IPC trap: d0 = function (SEND, RECEIVE, ...), d1 = source/destination,
 * a0 = message pointer; result in d0.
 */
#include <minix/config.h>
#include "config.h"
#include "sbc3hw.h"
#include "sbc3boot.h"

#define SR_S_BIT	5		/* S bit (13) in the high byte of SR */

/*===========================================================================*
 *				kernel entry				     *
 *===========================================================================*/
	.section .text.head,"ax"
	.globl	_start
_start:
	bra.w	kernel_entry		/* 4 bytes: minixboot's header follows */
	.short	SBC3_CLICK_SHIFT
	.short	SBC3_KHDR_VERSION
	.long	SBC3_KMAGIC

/* minixboot: a0 = boot parameters, d0 = their size, a1 = a.out headers,
 * d1 = number of modules, SR = $2700, MMU and caches off.
 */
kernel_entry:
	move.w	#0x2700,%sr
	lea	k_stktop,%sp
	move.l	%a1,aout		/* glo.h: address of the a.out headers */
	move.l	%d0,-(%sp)		/* cstart(cs, ds, mds, parmoff, parmsize) */
	move.l	%a0,-(%sp)		/* parmoff: the absolute address, as */
	clr.l	-(%sp)			/* the segments (cs, ds, mds) are all 0 */
	clr.l	-(%sp)
	clr.l	-(%sp)
	jsr	cstart
	lea	20(%sp),%sp
	jmp	main			/* main() ends with restart() */

/*===========================================================================*
 *				save					     *
 *===========================================================================*/
/* Save the interrupted process's registers in its process table entry.
 * On entry SSP points at the CPU's exception frame and k_reenter has just
 * become 0. Leaves the frame's format/vector word in ex_fmtvec and
 * switches to the kernel stack.
 */
	.macro	SAVE
	move.l	%a0,-(%sp)
	move.l	proc_ptr,%a0
	movem.l	%d0-%d7,P_RETREG(%a0)
	movem.l	%a1-%a6,P_A0+4(%a0)
	move.l	(%sp)+,P_A0(%a0)
	move.w	(%sp),P_PSW(%a0)	/* SR */
	move.l	2(%sp),P_PC(%a0)	/* PC */
	move.w	6(%sp),%d0		/* format and vector offset */
	move.w	%d0,ex_fmtvec
	btst	#SR_S_BIT,(%sp)
	beq.s	1f
	/* A kernel task: its SP was above the frame, whose size depends on
	 * the format (the top 4 bits of the format/vector word).
	 */
	lsr.w	#8,%d0
	lsr.w	#4,%d0
	lea	frame_sizes,%a1
	move.b	(%a1,%d0.w),%d0
	ext.w	%d0
	lea	(%sp,%d0.w),%a1
	move.l	%a1,P_SP(%a0)
	bra.s	2f
1:	move.l	%usp,%a1		/* a user process: SP is its USP */
	move.l	%a1,P_SP(%a0)
2:	lea	k_stktop,%sp
	.endm

/* Exception frame sizes by format (68030 User's Manual, section 8.4) */
	.section .rodata
frame_sizes:
	.byte	8, 8, 12, 12, 8, 8, 8, 8, 58, 20, 32, 92, 8, 8, 8, 8
	.text

/*===========================================================================*
 *				exc_entry				     *
 *===========================================================================*/
/* Every exception that isn't an interrupt or the IPC trap. */
	.globl	exc_entry
exc_entry:
	ori.w	#0x0700,%sr
	move.l	0x10(%sp),ex_fault	/* fault address, if a long bus fault frame */
	addq.b	#1,k_reenter
	bne	in_kernel
	SAVE
#if SBC3_LATENCY
	jsr	km_enter
#endif
	move.w	ex_fmtvec,%d0
	andi.l	#0x0FFF,%d0
	lsr.l	#2,%d0
	move.l	%d0,-(%sp)
	jsr	exception		/* exception(vec_nr) */
	addq.l	#4,%sp
	bra	restart

/*===========================================================================*
 *				irq_entry				     *
 *===========================================================================*/
/* Interrupts: vectors 64-79 (supplied by the devices) and autovectors. */
	.globl	irq_entry
irq_entry:
	/* The CPU takes an interrupt before the first instruction of a
	 * handler, or between its instructions, if the interrupt's level is
	 * higher than the handler's mask. If we interrupted an entry point
	 * before it masked interrupts (the first instruction of exc_entry or
	 * ipc_entry, anywhere up to irq_masked here, or spurious_entry),
	 * return to it at once, but with interrupts masked: returning with
	 * the mask it had would only take this interrupt again before its
	 * first instruction, for ever. The device is still asserting it, so
	 * it's taken when the kernel lowers the mask again.
	 */
	btst	#SR_S_BIT,(%sp)
	beq.s	1f
	cmpi.l	#exc_entry,2(%sp)
	beq.s	2f
	cmpi.l	#ipc_entry,2(%sp)
	beq.s	2f
	cmpi.l	#irq_entry,2(%sp)
	blo.s	3f
	cmpi.l	#irq_masked,2(%sp)
	bls.s	2f
3:	cmpi.l	#spurious_entry,2(%sp)
	blo.s	1f
	cmpi.l	#spurious_end,2(%sp)
	bhi.s	1f
2:	ori.w	#0x0700,(%sp)		/* the SR it returns with */
	rte
1:
irq_masked:
	ori.w	#0x0700,%sr
	addq.b	#1,k_reenter
	bne.s	irq_nested
	SAVE
#if SBC3_LATENCY
	jsr	km_enter
#endif
	move.w	ex_fmtvec,%d0
	andi.l	#0x0FFF,%d0
	lsr.l	#2,%d0
	move.l	%d0,-(%sp)
	jsr	irq_dispatch		/* irq_dispatch(vec_nr) */
	addq.l	#4,%sp
	bra	restart

/* An interrupt while the kernel was running. It runs with interrupts masked,
 * so this shouldn't happen, but it's harmless: handle it on the current
 * stack and go straight back (as restart1 does in mpx386.s). If it made
 * another process ready, the switch happens at the kernel's own restart.
 */
irq_nested:
	movem.l	%d0-%d1/%a0-%a1,-(%sp)	/* the registers C may change */
	move.w	16+6(%sp),%d0		/* format/vector word of the frame */
	andi.l	#0x0FFF,%d0
	lsr.l	#2,%d0
	move.l	%d0,-(%sp)
	jsr	irq_dispatch
	addq.l	#4,%sp
	movem.l	(%sp)+,%d0-%d1/%a0-%a1
	subq.b	#1,k_reenter
	rte

/* Spurious interrupt (vector 24): nobody answered the acknowledge. Count it
 * and carry on; nothing is saved.
 */
	.globl	spurious_entry
spurious_entry:
	addq.l	#1,spurious_count
spurious_end:
	rte

/*===========================================================================*
 *				ipc_entry				     *
 *===========================================================================*/
	.globl	ipc_entry
ipc_entry:
	ori.w	#0x0700,%sr
	addq.b	#1,k_reenter
	bne	in_kernel
	SAVE
#if SBC3_LATENCY
	jsr	km_enter
#endif
	move.l	proc_ptr,%a2		/* the caller (a2 survives the call) */
	move.l	P_A0(%a2),-(%sp)	/* message pointer */
	move.l	P_D1(%a2),-(%sp)	/* source/destination */
	move.l	P_RETREG(%a2),-(%sp)	/* function */
	jsr	sys_call		/* sys_call(function, src_dest, m_ptr) */
	lea	12(%sp),%sp
	move.l	%d0,P_RETREG(%a2)	/* result in the caller's d0 */
	/* fall through to restart */

/*===========================================================================*
 *				restart					     *
 *===========================================================================*/
	.globl	restart
restart:
	jsr	duart_poll		/* what the serial line got meanwhile */
#if SBC3_LATENCY
	jsr	km_leave
#endif
	tst.l	next_ptr		/* is another process scheduled? */
	beq.s	1f
	move.l	next_ptr,proc_ptr
	clr.l	next_ptr
1:	move.l	proc_ptr,%a0
	subq.b	#1,k_reenter
	btst	#SR_S_BIT,P_PSW(%a0)
	bne.s	restart_task

	/* A user process: its address space, then RTE through a format 0
	 * frame built at the top of the kernel stack (where the next trap or
	 * interrupt will put its frame).
	 */
	cmpa.l	mmu_proc,%a0
	beq.s	2f			/* its tables are loaded already */
	move.l	%a0,mmu_proc
	pmove	P_CRP(%a0),%crp		/* (also flushes the ATC) */
	move.l	cacr_switch,%d0		/* and both caches (sbc3.c) */
	bra.s	3f
2:	move.l	cacr_return,%d0		/* the data cache */
3:	movec	%d0,%cacr
	lea	k_stktop,%sp
	clr.w	-(%sp)			/* format 0, vector 0 */
	move.l	P_PC(%a0),-(%sp)
	move.w	P_PSW(%a0),-(%sp)
	move.l	P_SP(%a0),%a1
	move.l	%a1,%usp
	movem.l	(%a0),%d0-%d7/%a0-%a6	/* a0 last: it's loaded from memory */
	rte

	/* A kernel task: RTE through a frame on its own stack */
restart_task:
	move.l	P_SP(%a0),%sp
	clr.w	-(%sp)
	move.l	P_PC(%a0),-(%sp)
	move.w	P_PSW(%a0),-(%sp)
	movem.l	(%a0),%d0-%d7/%a0-%a6
	rte

/*===========================================================================*
 *				in_kernel				     *
 *===========================================================================*/
/* An exception while the kernel itself was running: a kernel bug. Save what
 * we can and stop (kernel_fault doesn't return).
 */
in_kernel:
	move.w	(%sp),ex_sr
	move.l	2(%sp),ex_pc
	move.w	6(%sp),ex_fmtvec
	movem.l	%d0-%d7/%a0-%a7,ex_regs
	lea	k_stktop,%sp
	jsr	kernel_fault

/*===========================================================================*
 *				data					     *
 *===========================================================================*/
	.bss
	.balign	4
	.globl	k_stack, k_stktop
k_stack:
	.space	K_STACK_BYTES
k_stktop:

	.globl	ex_fmtvec, ex_fault, ex_pc, ex_sr, ex_regs, mmu_proc, spurious_count
	.globl	cacr_switch, cacr_return
	.balign	4
ex_fault:	.space	4		/* fault address from a bus error frame */
ex_pc:		.space	4		/* PC, for faults in the kernel */
ex_regs:	.space	64		/* d0-d7/a0-a7, for faults in the kernel */
mmu_proc:	.space	4		/* process whose tables the MMU has */
cacr_switch:	.space	4		/* CACR on a switch of address space */
cacr_return:	.space	4		/* CACR on other returns to user mode */
spurious_count:	.space	4
ex_fmtvec:	.space	2		/* format/vector word of the last frame */
ex_sr:		.space	2
