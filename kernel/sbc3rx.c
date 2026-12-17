/* sbc3rx.c - the kernel's half of the SBC3's serial line: receiving.
 *
 * TTY (drivers/tty/sbc3ser.c) drives the serial line, /dev/tty00: DUART
 * channel A (SER1) or B (SER2). But TTY is a process, and the DUART keeps
 * only three received bytes: at 230400 baud that's 130 us, and TTY may not
 * run that soon. So, as the board's monitor does at its interrupt level,
 * the kernel takes what the channel receives straight from the DUART's
 * interrupt, into a buffer here, and TTY collects it (sys_serial).
 *
 * Flow control, also as the monitor does it: the DUART's automatic RTS is
 * off (TTY leaves MR1's RxRTS clear), and RTS is driven from here: dropped
 * when the buffer is 3/4 full, raised again when TTY has taken it down to
 * 1/4. The quarter left over takes what a sender sends after RTS drops
 * (USB serial adapters send a burst at a time). If the buffer does fill,
 * the rest waits in the DUART, with its receive interrupt off, until TTY
 * makes room.
 *
 * The receive interrupt is the kernel's while this is on: intr68030.c
 * keeps it enabled even while the DUART's IRQ is masked for TTY, and
 * doesn't wake TTY for it then (TTY collects again after enabling it).
 *
 * The entry points are:
 *   sbc3rx_service:	from the DUART's interrupt: take what's received
 *   sbc3rx_imr:	the interrupt mask bits that are ours
 *   sbc3rx_owned:	and the one we own, whether it's on or not
 *   do_serial:		the SYS_SERIAL kernel call (TTY's sys_serial)
 */

#include "kernel.h"
#include "proc.h"
#include "system.h"
#include <minix/com.h>

#if (CHIP == M68000)

#define RX_SIZE		4096		/* the buffer */
#define RX_HIGH		(RX_SIZE * 3 / 4)	/* RTS off */
#define RX_LOW		(RX_SIZE / 4)		/* RTS on again */

#define CR_RESET_ERROR	0x40

PRIVATE struct {
  int on;			/* we're receiving for TTY */
  phys_bytes sr, rb, cr;	/* the channel's status, receive, command */
  unsigned imr_bit;		/* its receive interrupt mask bit */
  unsigned rts_bit;		/* its RTS output port bit */
  int rts_on;			/* RTS asserted */
  int stopped;			/* buffer full: receive interrupt off */
  unsigned head, tail, count;
  unsigned long overruns;	/* the DUART lost bytes (too late) */
  unsigned long lost;		/* (not used: bytes wait in the DUART) */
  unsigned char buf[RX_SIZE];
} rx;

/*===========================================================================*
 *				sbc3rx_imr, sbc3rx_owned		     *
 *===========================================================================*/
PUBLIC unsigned sbc3rx_imr()
{
/* The DUART interrupt mask bits we need on, whatever TTY wants. */
  return (rx.on && !rx.stopped) ? rx.imr_bit : 0;
}

PUBLIC unsigned sbc3rx_owned()
{
/* The receive interrupt bit that's ours, on or off: TTY's mask can't turn
 * it on.
 */
  return rx.on ? rx.imr_bit : 0;
}

/*===========================================================================*
 *				rts					     *
 *===========================================================================*/
PRIVATE void rts(on)
int on;
{
/* Raise or drop RTS. (The output port's pins are the inverse of its
 * register's bits: setting the bit asserts RTS.)
 */
  io_write(on ? DUART_OPR_SET : DUART_OPR_RESET, DIO_BYTE, rx.rts_bit);
  rx.rts_on = on;
}

/*===========================================================================*
 *				sbc3rx_service				     *
 *===========================================================================*/
PUBLIC int sbc3rx_service()
{
/* The DUART has interrupted (or there's room again): take what the channel
 * has received. Called with interrupts off. Returns TRUE if it took any.
 */
  unsigned sr, c;
  int took = FALSE;

  if (!rx.on) return FALSE;

  while ((sr = io_read(rx.sr, DIO_BYTE)) & DUART_SR_RXRDY) {
	if (rx.count >= RX_SIZE) {
		/* Full, even with RTS down: leave the rest in the DUART,
		 * and don't let it interrupt until there's room.
		 */
		if (!rx.stopped) {
			rx.stopped = TRUE;
			duart_update_imr();
		}
		break;
	}
	c = io_read(rx.rb, DIO_BYTE);
	if (sr & DUART_SR_ERRORS) {
		if (sr & DUART_SR_OVERRUN) rx.overruns++;
		io_write(rx.cr, DIO_BYTE, CR_RESET_ERROR);
	}
	rx.buf[rx.head] = c;
	rx.head = (rx.head + 1) % RX_SIZE;
	rx.count++;
	took = TRUE;
	if (rx.count >= RX_HIGH && rx.rts_on) rts(FALSE);
  }
  return took;
}

/*===========================================================================*
 *				do_serial				     *
 *===========================================================================*/
PUBLIC int do_serial(m_ptr)
message *m_ptr;
{
/* TTY's requests: take a channel's receiving over, give it back, collect
 * what it's received, or throw that away.
 */
  unsigned sr;
  long want, n, done;
  phys_bytes dst;
  vir_bytes addr;

  switch (m_ptr->SER_OP) {
  case SER_START:
	sr = intr_save();
	if (m_ptr->SER_CHANNEL == 0) {
		rx.sr = DUART_SRA; rx.rb = DUART_RBA; rx.cr = DUART_CRA;
		rx.imr_bit = DUART_IMR_RXRDYA; rx.rts_bit = 0x01;
	} else {
		rx.sr = DUART_SRB; rx.rb = DUART_RBB; rx.cr = DUART_CRB;
		rx.imr_bit = DUART_IMR_RXRDYB; rx.rts_bit = 0x02;
	}
	rx.head = rx.tail = rx.count = 0;
	rx.stopped = FALSE;
	rx.overruns = rx.lost = 0;
	io_write(rx.cr, DIO_BYTE, CR_RESET_ERROR);
	rx.on = TRUE;
	rts(TRUE);
	duart_update_imr();
	(void) sbc3rx_service();
	intr_restore(sr);
	return(OK);

  case SER_STOP:
	sr = intr_save();
	rx.on = FALSE;
	duart_update_imr();
	intr_restore(sr);
	return(OK);

  case SER_READ:
	if (!rx.on) return(EINVAL);
	want = m_ptr->SER_COUNT;
	addr = (vir_bytes) m_ptr->SER_ADDR;
	done = 0;

	/* Copy what's there (the interrupt only adds to it), at most two
	 * pieces, either side of the buffer's end.
	 */
	while (done < want && done < rx.count) {
		n = rx.count - done;
		if (n > want - done) n = want - done;
		if (n > RX_SIZE - (long) ((rx.tail + done) % RX_SIZE))
			n = RX_SIZE - (long) ((rx.tail + done) % RX_SIZE);
		if ((dst = numap_local(m_ptr->m_source, addr + done, n)) == 0)
			return(EFAULT);
		phys_copy(vir2phys(&rx.buf[(rx.tail + done) % RX_SIZE]), dst,
							(phys_bytes) n);
		done += n;
	}

	/* Take it out of the buffer; raise RTS, or start receiving again,
	 * if there's room now.
	 */
	sr = intr_save();
	rx.tail = (rx.tail + done) % RX_SIZE;
	rx.count -= done;
	if (rx.count <= RX_LOW && !rx.rts_on) rts(TRUE);
	if (rx.stopped && rx.count < RX_SIZE) {
		rx.stopped = FALSE;
		duart_update_imr();
		(void) sbc3rx_service();
	}
	intr_restore(sr);
	m_ptr->SER_COUNT = done;
	return(OK);

  case SER_FLUSH:
	sr = intr_save();
	rx.head = rx.tail = rx.count = 0;
	if (rx.on && !rx.rts_on) rts(TRUE);
	if (rx.stopped) {
		rx.stopped = FALSE;
		duart_update_imr();
	}
	intr_restore(sr);
	return(OK);

  case SER_ERRORS:
	m_ptr->SER_COUNT = rx.overruns;
	return(OK);
  }
  return(EINVAL);
}

#endif /* CHIP == M68000 */
