/*
 * _ipc.S - Minix IPC for the 68000 family (the SBC3): the counterpart of
 * lib/i386/rts/_ipc.s. Used by the kernel's tasks and by every process.
 *
 * The IPC trap is TRAP #1, with d0 = function, d1 = source/destination,
 * a0 = message pointer; the result comes back in d0. (gcc lets a called
 * function change d0, d1, a0 and a1, so nothing needs saving.)
 *
 *   int _send(int dest, message *m_ptr)
 *   int _nb_send(int dest, message *m_ptr)
 *   int _receive(int src, message *m_ptr)
 *   int _nb_receive(int src, message *m_ptr)
 *   int _sendrec(int src_dest, message *m_ptr)
 *   int _notify(int dest)
 *   int _echo(message *m_ptr)
 */
#define SEND		1
#define RECEIVE		2
#define SENDREC		3
#define NOTIFY		4
#define ECHO		8
#define NB_SEND		(SEND + 16)	/* flag 0x10: don't block */
#define NB_RECEIVE	(RECEIVE + 16)
#define IPC_TRAP	1

	.text
	.globl	_send, _nb_send, _receive, _nb_receive, _sendrec, _notify, _echo

_send:
	moveq	#SEND,%d0
	bra.s	ipc
_nb_send:
	moveq	#NB_SEND,%d0
	bra.s	ipc
_receive:
	moveq	#RECEIVE,%d0
	bra.s	ipc
_nb_receive:
	moveq	#NB_RECEIVE,%d0
	bra.s	ipc
_sendrec:
	moveq	#SENDREC,%d0
ipc:
	move.l	4(%sp),%d1		/* source/destination */
	move.l	8(%sp),%a0		/* message pointer */
	trap	#IPC_TRAP
	rts

_notify:
	moveq	#NOTIFY,%d0
	move.l	4(%sp),%d1		/* destination */
	trap	#IPC_TRAP
	rts

_echo:
	moveq	#ECHO,%d0
	move.l	4(%sp),%a0		/* message pointer */
	trap	#IPC_TRAP
	rts
