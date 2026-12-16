/* This file contains a simple exception handler.  Exceptions in user
 * processes are converted to signals. Exceptions in a kernel task cause
 * a panic.
 */

#include "kernel.h"
#include <signal.h>
#include "proc.h"

#if (CHIP == INTEL)
/*===========================================================================*
 *				exception				     *
 *===========================================================================*/
PUBLIC void exception(vec_nr)
unsigned vec_nr;
{
/* An exception or unexpected interrupt has occurred. */

  struct ex_s {
	char *msg;
	int signum;
	int minprocessor;
  };
  static struct ex_s ex_data[] = {
	{ "Divide error", SIGFPE, 86 },
	{ "Debug exception", SIGTRAP, 86 },
	{ "Nonmaskable interrupt", SIGBUS, 86 },
	{ "Breakpoint", SIGEMT, 86 },
	{ "Overflow", SIGFPE, 86 },
	{ "Bounds check", SIGFPE, 186 },
	{ "Invalid opcode", SIGILL, 186 },
	{ "Coprocessor not available", SIGFPE, 186 },
	{ "Double fault", SIGBUS, 286 },
	{ "Copressor segment overrun", SIGSEGV, 286 },
	{ "Invalid TSS", SIGSEGV, 286 },
	{ "Segment not present", SIGSEGV, 286 },
	{ "Stack exception", SIGSEGV, 286 },	/* STACK_FAULT already used */
	{ "General protection", SIGSEGV, 286 },
	{ "Page fault", SIGSEGV, 386 },		/* not close */
	{ NIL_PTR, SIGILL, 0 },			/* probably software trap */
	{ "Coprocessor error", SIGFPE, 386 },
  };
  register struct ex_s *ep;
  struct proc *saved_proc;

  /* Save proc_ptr, because it may be changed by debug statements. */
  saved_proc = proc_ptr;	

  ep = &ex_data[vec_nr];

  if (vec_nr == 2) {		/* spurious NMI on some machines */
	kprintf("got spurious NMI\n");
	return;
  }

  /* If an exception occurs while running a process, the k_reenter variable 
   * will be zero. Exceptions in interrupt handlers or system traps will make 
   * k_reenter larger than zero.
   */
  if (k_reenter == 0 && ! iskernelp(saved_proc)) {
	cause_sig(proc_nr(saved_proc), ep->signum);
	return;
  }

  /* Exception in system code. This is not supposed to happen. */
  if (ep->msg == NIL_PTR || machine.processor < ep->minprocessor)
	kprintf("\nIntel-reserved exception %d\n", vec_nr);
  else
	kprintf("\n%s\n", ep->msg);
  kprintf("k_reenter = %d ", k_reenter);
  kprintf("process %d (%s), ", proc_nr(saved_proc), saved_proc->p_name);
  kprintf("pc = %u:0x%x", (unsigned) saved_proc->p_reg.cs,
  (unsigned) saved_proc->p_reg.pc);

  panic("exception in a kernel task", NO_NUM);
}
#endif /* (CHIP == INTEL) */

#if (CHIP == M68000)
/*===========================================================================*
 *				exception				     *
 *===========================================================================*/
PUBLIC void exception(vec_nr)
unsigned vec_nr;
{
/* An exception while a process was running (mpx68030.S has saved its
 * registers). In a user process it becomes a signal; in a kernel task it's
 * fatal. Exceptions in the kernel proper go to kernel_fault() instead.
 */
  static struct ex_s {
	unsigned char vec;
	unsigned char signum;
	char *msg;
  } ex_data[] = {
	{  2, SIGSEGV, "Bus error" },
	{  3, SIGBUS,  "Address error" },
	{  4, SIGILL,  "Illegal instruction" },
	{  5, SIGFPE,  "Divide by zero" },
	{  6, SIGFPE,  "CHK out of bounds" },
	{  7, SIGFPE,  "TRAPV/TRAPcc" },
	{  8, SIGILL,  "Privilege violation" },
	{  9, SIGTRAP, "Trace" },
	{ 10, SIGILL,  "Line 1010 emulator" },
	{ 11, SIGFPE,  "Line 1111 emulator (no FPU)" },
	{ 13, SIGFPE,  "Coprocessor protocol violation" },
	{ 14, SIGBUS,  "Format error" },
	{ 56, SIGBUS,  "MMU configuration error" },
	{  0, SIGILL,  "Unexpected trap or exception" },
  };
  struct ex_s *ep;
  struct proc *saved_proc = proc_ptr;
  extern u16_t ex_fmtvec;
  extern unsigned long ex_fault;
  int format = ex_fmtvec >> 12;

  for (ep = ex_data; ep->vec != 0 && ep->vec != vec_nr; ep++)
	;

  if (k_reenter == 0 && ! iskernelp(saved_proc)) {
	kprintf("%s in process %d (%s), PC 0x%x", ep->msg,
		proc_nr(saved_proc), saved_proc->p_name, saved_proc->p_reg.pc);
	if (format == 0xA || format == 0xB) kprintf(", address 0x%x", ex_fault);
	kprintf(": signal %d\n", ep->signum);
	cause_sig(proc_nr(saved_proc), ep->signum);
	return;
  }

  /* Exception in a kernel task. This is not supposed to happen. */
  kprintf("\n%s (vector %d)\n", ep->msg, vec_nr);
  kprintf("k_reenter = %d ", k_reenter);
  kprintf("process %d (%s), ", proc_nr(saved_proc), saved_proc->p_name);
  kprintf("pc = 0x%x, sr = 0x%x", (unsigned) saved_proc->p_reg.pc,
	(unsigned) saved_proc->p_reg.psw);
  if (format == 0xA || format == 0xB) kprintf(", address 0x%x", ex_fault);
  kprintf("\n");
  panic("exception in a kernel task", NO_NUM);
}
#endif /* (CHIP == M68000) */
