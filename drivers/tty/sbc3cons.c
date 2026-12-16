/* sbc3cons.c - the console of the Mega-Micros SBC3: channel A of the 68681
 * DUART, a serial terminal. It takes the place of console.c and keyboard.c
 * on the PC, providing the same entry points to tty.c.
 *
 * Output is polled: each character waits for the transmitter, through the
 * device I/O kernel calls (sys_inb/sys_outb take the register's address).
 * Input is interrupt driven. The DUART interrupts on IRQ 1 (KEYBOARD_IRQ)
 * when a character arrives; the kernel masks the line until we have read
 * the receive FIFO, and we unmask it with sys_irqenable(). The kernel owns
 * the DUART's interrupt mask register: what we write to it is the mask we
 * want when the line is enabled (see kernel/intr68030.c).
 *
 * The monitor has already set the line up (speed, 8N1); we leave that.
 *
 * The DUART's one interrupt line also serves channel B, /dev/tty00
 * (sbc3ser.c): kbd_interrupt() calls rs_service() for it, and the mask both
 * channels want is kept here (duart_imr_bits).
 */

#include "../drivers.h"
#include <termios.h>
#include <sys/ioc_tty.h>
#include <signal.h>
#include <minix/callnr.h>
#include <sys/select.h>
#include "../../kernel/const.h"	/* SBC3 hardware, KMESS_BUF_SIZE */
#include "../../kernel/type.h"	/* struct kmessages */
#include "tty.h"

#if (MACHINE == SBC3)

/* DUART registers (kernel/sbc3hw.h, through kernel/const.h) */
#define SR_RXRDY	DUART_SR_RXRDY
#define SR_TXRDY	DUART_SR_TXRDY
#define DUART_VECTOR	(IRQ_VECTOR_BASE + DUART_IRQ)

#define KB_IN_BYTES	64		/* size of the input buffer */
#define OUT_CHUNK	64		/* bytes copied from a writer at a time */

PUBLIC int irq_hook_id = -1;		/* id of the DUART's interrupt hook */
PRIVATE unsigned duart_imr;		/* the interrupt mask we want */

PRIVATE char ibuf[KB_IN_BYTES];		/* characters received */
PRIVATE char *ihead = ibuf;		/* next free spot */
PRIVATE char *itail = ibuf;		/* next to give to TTY */
PRIVATE int icount;			/* # characters in ibuf */

FORWARD _PROTOTYPE( void putk, (int c)					);
FORWARD _PROTOTYPE( void duart_putc, (int c)				);
FORWARD _PROTOTYPE( int cons_write, (tty_t *tp, int try)		);
FORWARD _PROTOTYPE( void cons_echo, (tty_t *tp, int c)			);
FORWARD _PROTOTYPE( int kb_read, (tty_t *tp, int try)			);
FORWARD _PROTOTYPE( void out_char, (tty_t *tp, int c)			);

/*===========================================================================*
 *				duart_putc				     *
 *===========================================================================*/
PRIVATE void duart_putc(c)
int c;
{
/* Send a character, waiting until the transmitter has room. */
  unsigned long sr;

  do {
	if (sys_inb(DUART_SRA, &sr) != OK) return;
  } while (! (sr & SR_TXRDY));
  sys_outb(DUART_TBA, c);
}

/*===========================================================================*
 *				out_char				     *
 *===========================================================================*/
PRIVATE void out_char(tp, c)
tty_t *tp;
int c;
{
/* Output a character, doing the output processing a terminal expects:
 * newline to CR-LF, tabs to spaces, and track the column for tty.c's echo
 * and erase handling.
 */
  tcflag_t oflag = tp->tty_termios.c_oflag;

  if (oflag & OPOST) {
	if (c == '\n' && (oflag & ONLCR)) {
		duart_putc('\r');
		tp->tty_position = 0;
	} else if (c == '\t' && (oflag & XTABS)) {
		do {
			duart_putc(' ');
			tp->tty_position++;
		} while (tp->tty_position & TAB_MASK);
		return;
	}
  }
  duart_putc(c);
  switch (c) {
  case '\r':
  case '\n': tp->tty_position = 0; break;
  case '\b': if (tp->tty_position > 0) tp->tty_position--; break;
  case '\t': tp->tty_position = (tp->tty_position + TAB_SIZE) & ~TAB_MASK; break;
  default:   if ((unsigned char) c >= ' ') tp->tty_position++;
  }
}

/*===========================================================================*
 *				cons_write				     *
 *===========================================================================*/
PRIVATE int cons_write(tp, try)
register tty_t *tp;
int try;
{
/* Copy the writer's data and send it. Like the PC console, output always
 * finishes here, so there's never a need to come back later.
 */
  int count, i, result = OK;
  char buf[OUT_CHUNK];

  if (try) return 1;
  if ((count = tp->tty_outleft) == 0 || tp->tty_inhibited) return 0;

  do {
	if (count > sizeof(buf)) count = sizeof(buf);
	if ((result = sys_vircopy(tp->tty_outproc, D, tp->tty_out_vir,
			SELF, D, (vir_bytes) buf, (vir_bytes) count)) != OK)
		break;
	tp->tty_out_vir += count;
	tp->tty_outcum += count;
	tp->tty_outleft -= count;
	for (i = 0; i < count; i++) out_char(tp, buf[i]);
  } while ((count = tp->tty_outleft) != 0 && !tp->tty_inhibited);

  if (tp->tty_outleft == 0 || result != OK) {
	tty_reply(tp->tty_outrepcode, tp->tty_outcaller, tp->tty_outproc,
							tp->tty_outcum);
	tp->tty_outcum = 0;
  }
  return 0;
}

/*===========================================================================*
 *				cons_echo				     *
 *===========================================================================*/
PRIVATE void cons_echo(tp, c)
tty_t *tp;
int c;
{
  out_char(tp, c);
}

/*===========================================================================*
 *				scr_init				     *
 *===========================================================================*/
PUBLIC void scr_init(tp)
tty_t *tp;
{
/* Initialize the console. Only one: the DUART's channel A. */
  if (tp != &tty_table[0]) return;
  tp->tty_devwrite = cons_write;
  tp->tty_echo = cons_echo;
  kb_init(tp);
}

/*===========================================================================*
 *				kputc					     *
 *===========================================================================*/
PUBLIC void kputc(c)
int c;
{
/* TTY's own printf() comes here. */
  putk(c);
}

PRIVATE void putk(c)
int c;
{
  if (c == 0) return;			/* end of a message: nothing to flush */
  out_char(&tty_table[0], c);
}

/*===========================================================================*
 *				do_new_kmess				     *
 *===========================================================================*/
PUBLIC void do_new_kmess(m)
message *m;
{
/* Print the new part of the kernel's message buffer. Until TTY first asks
 * for it, the kernel copies its messages to the console itself
 * (SBC3_KMESS_SERIAL), so the first time skip what's there: it has been
 * printed already. (Asking for the buffer stops the kernel's copying.)
 */
  struct kmessages kmess;
  static int prev_next = -1;
  int bytes, r;

  sys_getkmessages(&kmess);
  if (prev_next < 0) {
	prev_next = kmess.km_next;
	return;
  }
  if (kmess.km_size > 0) {
	bytes = ((kmess.km_next + KMESS_BUF_SIZE) - prev_next) % KMESS_BUF_SIZE;
	for (r = prev_next; bytes > 0; bytes--, r++)
		putk(kmess.km_buf[r % KMESS_BUF_SIZE]);
  }
  prev_next = kmess.km_next;
}

/*===========================================================================*
 *				do_diagnostics				     *
 *===========================================================================*/
PUBLIC void do_diagnostics(m_ptr)
message *m_ptr;
{
/* Print a string for a server (its printf() comes here). */
  char buf[OUT_CHUNK];
  vir_bytes src;
  int count, n, i;
  int result = OK;
  int proc_nr = m_ptr->DIAG_PROC_NR;
  if (proc_nr == SELF) proc_nr = m_ptr->m_source;

  src = (vir_bytes) m_ptr->DIAG_PRINT_BUF;
  for (count = m_ptr->DIAG_BUF_COUNT; count > 0; count -= n, src += n) {
	n = count > sizeof(buf) ? sizeof(buf) : count;
	if (sys_vircopy(proc_nr, D, src, SELF, D, (vir_bytes) buf, n) != OK) {
		result = EFAULT;
		break;
	}
	for (i = 0; i < n; i++) putk(buf[i]);
  }
  m_ptr->m_type = result;
  send(m_ptr->m_source, m_ptr);
}

/*===========================================================================*
 *			cons_stop, toggle_scroll, select_console	     *
 *===========================================================================*/
PUBLIC void cons_stop()			{ }	/* one console: nothing */
PUBLIC void toggle_scroll()		{ }
PUBLIC void select_console(int cons_line) { }

PUBLIC int con_loadfont(m)
message *m;
{
  return(ENOTTY);
}

/*===========================================================================*
 *				kbd_interrupt				     *
 *===========================================================================*/
PUBLIC void kbd_interrupt(m_ptr)
message *m_ptr;
{
/* The DUART has received something: empty its receive FIFO into ibuf, then
 * let it interrupt again.
 */
  unsigned long sr, c;
  tty_t *tp = &tty_table[0];

  while (sys_inb(DUART_SRA, &sr) == OK && (sr & SR_RXRDY)) {
	sys_inb(DUART_RBA, &c);
	if (icount < KB_IN_BYTES) {
		*ihead++ = c;
		if (ihead == ibuf + KB_IN_BYTES) ihead = ibuf;
		icount++;
	}
  }
  if (icount > 0) {
	tp->tty_events = 1;
	if (tp->tty_select_ops & SEL_RD) select_retry(tp);
  }
#if NR_RS_LINES > 0
  rs_service();				/* and channel B */
#endif
  sys_irqenable(&irq_hook_id);
}

/*===========================================================================*
 *				duart_imr_bits				     *
 *===========================================================================*/
PUBLIC void duart_imr_bits(set, clear)
unsigned set;			/* interrupt mask bits to turn on */
unsigned clear;			/* and off */
{
/* Change the DUART's interrupt mask: both channels' interrupts are in it.
 * (The kernel keeps it, and holds it at 0 while the IRQ is masked.)
 */
  unsigned imr = (duart_imr | set) & ~clear;

  if (imr != duart_imr) {
	duart_imr = imr;
	sys_outb(DUART_IMR, duart_imr);
  }
}

/*===========================================================================*
 *				kb_read					     *
 *===========================================================================*/
PRIVATE int kb_read(tp, try)
tty_t *tp;
int try;
{
/* Give TTY the characters received. */
  char c;

  if (try) return icount > 0;

  while (icount > 0) {
	c = *itail++;
	if (itail == ibuf + KB_IN_BYTES) itail = ibuf;
	icount--;
	(void) in_process(tp, &c, 1);
  }
  return 1;
}

/*===========================================================================*
 *				kb_init, kb_init_once			     *
 *===========================================================================*/
PUBLIC void kb_init(tp)
tty_t *tp;
{
  tp->tty_devread = kb_read;
}

PUBLIC void kb_init_once(void)
{
/* Take over the DUART's interrupts for channel A's receiver. The kernel
 * masks the line after each interrupt (policy 0, no automatic reenable):
 * the DUART keeps interrupting until its FIFO is read, which we do in
 * kbd_interrupt() before enabling it again.
 */
  int s;
  unsigned long c, sr;

  while (sys_inb(DUART_SRA, &sr) == OK && (sr & SR_RXRDY))
	sys_inb(DUART_RBA, &c);			/* discard anything typed */

  irq_hook_id = KEYBOARD_IRQ;
  if ((s = sys_irqsetpolicy(KEYBOARD_IRQ, 0, &irq_hook_id)) != OK)
	panic("TTY", "Couldn't set DUART IRQ policy", s);
  sys_outb(DUART_IVR, DUART_VECTOR);
  duart_imr_bits(DUART_IMR_RXRDYA, 0);		/* the mask when enabled */
  if ((s = sys_irqenable(&irq_hook_id)) != OK)
	panic("TTY", "Couldn't enable DUART IRQ", s);
  kbd_irq_set |= (1 << KEYBOARD_IRQ);
}

/*===========================================================================*
 *				kbd_loadmap, do_fkey_ctl		     *
 *===========================================================================*/
PUBLIC int kbd_loadmap(m)
message *m;
{
  return(ENOTTY);			/* a terminal has no keymap */
}

PUBLIC void do_fkey_ctl(m_ptr)
message *m_ptr;
{
/* There are no function keys; accept observers, which never hear. */
  m_ptr->m_type = OK;
  send(m_ptr->m_source, m_ptr);
}

/*===========================================================================*
 *				do_panic_dumps				     *
 *===========================================================================*/
PUBLIC void do_panic_dumps(m)
message *m;
{
/* The kernel panicked. Keep printing what servers and the kernel have to
 * say until a key is pressed: ESC restarts the board, anything else halts.
 */
  unsigned long sr, c;

  printf("\nPress ESC to restart, any other key to halt\n");
  for (;;) {
	while (nb_receive(ANY, m) == OK) {
		switch(m->m_type) {
		case FKEY_CONTROL: do_fkey_ctl(m);      break;
		case SYS_SIG:	   do_new_kmess(m);	break;
		case DIAGNOSTICS:  do_diagnostics(m);	break;
		default:	;
		}
	}
	if (sys_inb(DUART_SRA, &sr) == OK && (sr & SR_RXRDY)) {
		sys_inb(DUART_RBA, &c);
		sys_abort((c & 0xFF) == ESC ? RBT_REBOOT : RBT_HALT);
		return;
	}
  }
}

#endif /* (MACHINE == SBC3) */
