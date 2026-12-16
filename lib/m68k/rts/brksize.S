/*
 * brksize.S - the initial break: the end of the program's bss (the
 * counterpart of lib/i386/rts/brksize.s). 'end' comes from the link script.
 */
	.data
	.globl	_brksize
	.balign	4
_brksize:
	.long	end
