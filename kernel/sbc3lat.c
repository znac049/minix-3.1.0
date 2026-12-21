/* sbc3lat.c - how long the kernel keeps interrupts off (a diagnostic)
 *
 * The kernel runs with every interrupt masked, from a trap or interrupt
 * until it returns to a process. At 230400 baud the DUART's receive FIFO
 * holds about 170 us of input, so any longer stretch loses a byte. This
 * times each stretch with the PI/T timer (3.2 us a count) and, every
 * LAT_PERIOD seconds, reports the period's longest if it was over
 * LAT_REPORT_US: how long, what it was (the exception vector: IPC_VECTOR
 * for a message trap, 64 and up for interrupts), the process it
 * interrupted, the one it went back to, and how many stretches in the
 * period were over LAT_LIMIT_US (long enough to lose a byte at 230400).
 *
 *   km_enter:	called by mpx68030.S just after SAVE
 *   km_leave:	called by mpx68030.S at restart
 */
#include "kernel.h"
#include "proc.h"

#if SBC3_LATENCY

#define LAT_PERIOD	2		/* seconds between reports */
#define LAT_REPORT_US	100L		/* report a period's longest over this */
#define LAT_LIMIT_US	170L		/* count those over this */
#define US(counts)	((counts) * 16L / 5L)	/* 312.5 kHz: 3.2 us a count */

extern u16_t ex_fmtvec;

PRIVATE int active;			/* between km_enter and km_leave */
PRIVATE unsigned long start;		/* the timer's count at entry */
PRIVATE unsigned vec;			/* the exception vector */
PRIVATE struct proc *from;		/* the process interrupted */
PRIVATE reg_t func, dst;		/* an IPC trap's function and target */
PRIVATE unsigned long longest;		/* this period's, in timer counts */
PRIVATE unsigned long over;		/* stretches over LAT_LIMIT_US */
PRIVATE unsigned l_vec;			/* the longest's details */
PRIVATE struct proc *l_from, *l_to;
PRIVATE reg_t l_func, l_dst;
PRIVATE clock_t period_start;

FORWARD _PROTOTYPE( unsigned long timer_count, (void)			);

/*===========================================================================*
 *				timer_count				     *
 *===========================================================================*/
PRIVATE unsigned long timer_count()
{
/* The PI/T's counter, which runs down from PIT_COUNT to 0 each tick. It
 * isn't latched, so read it until the high bytes stay put.
 */
  unsigned h, m, l;

  do {
	h = io_read(PIT_CNTRH, DIO_BYTE);
	m = io_read(PIT_CNTRM, DIO_BYTE);
	l = io_read(PIT_CNTRL, DIO_BYTE);
  } while (io_read(PIT_CNTRM, DIO_BYTE) != m
				|| io_read(PIT_CNTRH, DIO_BYTE) != h);
  return ((unsigned long) h << 16) | (m << 8) | l;
}

/*===========================================================================*
 *				km_enter				     *
 *===========================================================================*/
PUBLIC void km_enter()
{
  start = timer_count();
  vec = (ex_fmtvec & 0x0FFF) >> 2;
  from = proc_ptr;
  func = proc_ptr->p_reg.retreg;
  dst = proc_ptr->p_reg.d1;
  active = TRUE;
}

/*===========================================================================*
 *				km_leave				     *
 *===========================================================================*/
PUBLIC void km_leave()
{
  unsigned long now, took;

  if (!active) return;
  active = FALSE;
  now = timer_count();
  took = (start >= now) ? start - now : start + PIT_COUNT - now;
  if (US(took) > LAT_LIMIT_US) over++;
  if (took > longest) {
	longest = took;
	l_vec = vec;
	l_from = from;
	l_to = (next_ptr != NIL_PROC) ? next_ptr : proc_ptr;
	l_func = func;
	l_dst = dst;
  }

  if (get_uptime() - period_start < LAT_PERIOD * HZ) return;
  period_start = get_uptime();
  if (US(longest) >= LAT_REPORT_US) {
	if (l_vec == IPC_VECTOR) {
		kprintf("kernel: longest %u us (%u over %u): IPC %d to %d, %s -> %s\n",
			US(longest), over, LAT_LIMIT_US, (int) l_func,
			(int) l_dst, l_from->p_name, l_to->p_name);
	} else {
		kprintf("kernel: longest %u us (%u over %u): vector %d, %s -> %s\n",
			US(longest), over, LAT_LIMIT_US, (int) l_vec,
			l_from->p_name, l_to->p_name);
	}
  }
  longest = over = 0;
}

#endif /* SBC3_LATENCY */
