/* sbc3ser.c - the serial line /dev/tty00 of the Mega-Micros SBC3: channel B
 * of the 68681 DUART (SER2), or channel A (SER1) when the keyboard and screen
 * are the console (sbc3cons.c). It takes the place of rs232.c on the PC,
 * providing the same entry points to tty.c.
 *
 * Input and output are interrupt driven. The DUART has one interrupt line
 * for both channels, which sbc3cons.c takes: its kbd_interrupt() calls
 * rs_service() here. The interrupt mask is kept by sbc3cons.c too
 * (duart_imr_bits()): we ask for receive interrupts always, and transmit
 * interrupts while there's something to send.
 *
 * Speeds. The monitor has set the line up (8N1, its default speed). Which
 * speeds the DUART can make depends on whether it's the Exar XR68C681 (a
 * jumper on input port IP2 says), whose extended mode adds some, and on
 * whether its clock is doubled (7.3728 MHz, not 3.6864). The monitor finds
 * the clock by timing the DUART's counter, and so do we. Each speed is in
 * one of four tables: the auxiliary control register's bit 7 picks one of
 * two, and on the XR68C681 each channel's extended mode picks one of two
 * more. ACR bit 7 is shared with channel A, the console, so only speeds in
 * a table with the same ACR bit 7 as the console's can be used here: the
 * console's speed never changes. Other speeds are refused (the line stays
 * as it was). Character size, parity and stop bits can be changed freely.
 *
 * Receiving is the kernel's (kernel/sbc3rx.c): it takes each byte from the
 * DUART at interrupt time into a 4 KB buffer, which we collect from with
 * sys_serial(), as the monitor does; TTY, a process, might come too late
 * for the DUART's three-byte FIFO. The kernel drives RTS (OP0 for channel
 * A, OP1 for B) as the monitor does too: off when its buffer is 3/4 full,
 * on again at 1/4, with the DUART's own RTS control off. When our buffer
 * is full we just stop collecting. Nothing watches CTS, and there is no
 * carrier detect, so the line acts as if CLOCAL were always set.
 *
 * Unless SER2 is the keyboard controller (sbc3kbd.c; see sbc3cons.c): then
 * it runs at 9600 baud, what it receives goes to the keyboard decoder, and
 * tty00 is SER1 or the keyboard and screen, which sbc3cons.c drives.
 */

#include "../drivers.h"
#include <termios.h>
#include <signal.h>
#include <sys/select.h>
#include "../../kernel/const.h"	/* SBC3 hardware */
#include "tty.h"

#if (MACHINE == SBC3) && NR_RS_LINES > 0

/* Mode register 1 and 2 bits */
#define MR1_NO_PARITY	0x10
#define MR1_ODD_PARITY	0x04
#define MR1_BITS(n)	((n) - 5)	/* 5 to 8 bits per character */
#define MR2_1_STOP	0x07
#define MR2_2_STOP	0x0F

/* Command register */
#define CR_RESET_MR_PTR	0x10
#define CR_RESET_ERROR	0x40
#define CR_START_BREAK	0x60
#define CR_STOP_BREAK	0x70
#define CR_SET_EXT_RX	0x80
#define CR_CLEAR_EXT_RX	0x90
#define CR_SET_EXT_TX	0xA0
#define CR_CLEAR_EXT_TX	0xB0

#define OP_RTSA		0x01		/* output port bits: RTS, channel A */
#define OP_RTSB		0x02		/* and B */
#define IP_XR68C681	0x04		/* input port jumper (low when fitted) */

#define RS_IBUFSIZE	1024		/* input buffer */
#define RS_OBUFSIZE	1024		/* output buffer */

/* The DUART's speeds, as the monitor knows them (mega-dos/devices/duart.c):
 * four tables of the 13 clock select codes 0 to 12, at a 3.6864 MHz clock.
 * Table 0: ACR bit 7 = 0; 1: ACR bit 7 = 1; 2 and 3 the same in extended
 * mode (XR68C681 only). A doubled clock doubles them all.
 */
PRIVATE long baud_table[4][13] = {
  { 50, 110, 134, 200, 300,  600,   1200,  1050,  2400,   4800, 7200, 9600, 38400 },
  { 75, 110, 134, 150, 300,  600,   1200,  2000,  2400,   4800, 1800, 9600, 19200 },
  { 75, 110, 134, 150, 3600, 14400, 28800, 57600, 115200, 4800, 1800, 9600, 19200 },
  { 50, 110, 134, 200, 3600, 14400, 28800, 57600, 115200, 4800, 7200, 9600, 38400 },
};

/* termios speeds and what they are */
PRIVATE struct speed {
  speed_t code;
  long baud;
} speeds[] = {
  { B50, 50 }, { B75, 75 }, { B110, 110 }, { B134, 134 }, { B150, 150 },
  { B200, 200 }, { B300, 300 }, { B600, 600 }, { B1200, 1200 },
  { B1800, 1800 }, { B2400, 2400 }, { B4800, 4800 }, { B9600, 9600 },
  { B19200, 19200 }, { B38400, 38400 }, { B57600, 57600 },
  { B115200, 115200 }, { B230400, 230400 },
};
#define NR_SPEEDS	(sizeof(speeds) / sizeof(speeds[0]))

PRIVATE struct {
  tty_t *tty;
  char *name;			/* "SER1" or "SER2" */
  long sr, rb, tb, cr, mr, csr;	/* the channel's registers */
  unsigned imr_rx, imr_tx;	/* its interrupt mask bits */
  unsigned op_rts;		/* its RTS output port bit */
  int xr;			/* an XR68C681 */
  int doubled;			/* clock doubled */
  int acr7;			/* the console's ACR bit 7, which we keep */
  speed_t speed;		/* speed the line is set to */
  int drain;			/* reconfigure when the output has drained */

  long overruns;		/* the kernel's count, last reported */
  char ibuf[RS_IBUFSIZE];	/* input, from the interrupt handler */
  int ihead, itail, icount;

  char obuf[RS_OBUFSIZE];	/* output, for the interrupt handler */
  int ohead, otail, ocount;
  int txirq;			/* transmit interrupts on */
} rs;

FORWARD _PROTOTYPE( int rs_write, (tty_t *tp, int try)			);
FORWARD _PROTOTYPE( void rs_echo, (tty_t *tp, int c)			);
FORWARD _PROTOTYPE( int rs_ioctl, (tty_t *tp, int try)			);
FORWARD _PROTOTYPE( void rs_config, (tty_t *tp)				);
FORWARD _PROTOTYPE( int rs_icancel, (tty_t *tp, int try)		);
FORWARD _PROTOTYPE( int rs_ocancel, (tty_t *tp, int try)		);
FORWARD _PROTOTYPE( int rs_read, (tty_t *tp, int try)			);
FORWARD _PROTOTYPE( int rs_break, (tty_t *tp, int try)			);
FORWARD _PROTOTYPE( int rs_close, (tty_t *tp, int try)			);
FORWARD _PROTOTYPE( void rs_ostart, (void)				);
FORWARD _PROTOTYPE( void rs_rx, (void)					);
FORWARD _PROTOTYPE( int find_speed, (long baud, int *table, int *code)	);
FORWARD _PROTOTYPE( int clock_doubled, (void)				);
FORWARD _PROTOTYPE( unsigned inb, (long port)				);

/*===========================================================================*
 *				inb					     *
 *===========================================================================*/
PRIVATE unsigned inb(port)
long port;
{
  unsigned long v;

  if (sys_inb(port, &v) != OK) return 0;
  return v & 0xFF;
}

/*===========================================================================*
 *				find_speed				     *
 *===========================================================================*/
PRIVATE int find_speed(baud, table, code)
long baud;			/* speed wanted */
int *table;			/* in: -1 for any; out: the table */
int *code;			/* out: clock select code */
{
/* Look a speed up as the monitor does: tables 0 and 1, then (on the
 * XR68C681) 2 and 3. With *table == -2, only tables whose ACR bit 7 is the
 * console's. Returns TRUE if found.
 */
  int t, c, want_acr7 = (*table == -2);

  if (rs.doubled) baud >>= 1;
  for (t = 0; t < (rs.xr ? 4 : 2); t++) {
	if (want_acr7 && (t & 1) != rs.acr7) continue;
	for (c = 0; c < 13; c++) {
		if (baud_table[t][c] == baud) {
			*table = t;
			*code = c;
			return TRUE;
		}
	}
  }
  return FALSE;
}

/*===========================================================================*
 *				clock_doubled				     *
 *===========================================================================*/
PRIVATE int clock_doubled()
{
/* Time the DUART's counter (the monitor left it counting the clock / 16)
 * for 6 clock ticks, 100 ms: 23040 counts at 3.6864 MHz, twice that if
 * the clock is doubled.
 */
  unsigned hi, lo, count;

  (void) inb(DUART_STOP_CC);
  sys_outb(DUART_CTUR, 0);
  sys_outb(DUART_CTLR, 0);
  (void) inb(DUART_START_CC);
  tickdelay(HZ / 10);
  (void) inb(DUART_STOP_CC);
  hi = inb(DUART_CUR);
  lo = inb(DUART_CLR);
  count = 0xFFFF - ((hi << 8) | lo);
  return count > 34560;			/* halfway */
}

/*===========================================================================*
 *				rs_init					     *
 *===========================================================================*/
PUBLIC void rs_init(tp)
tty_t *tp;
{
/* Set channel B, or A, up as /dev/tty00. */
  long console_baud, line_baud;
  int t, c, i;
  unsigned long ch;

  if (tp != &tty_table[NR_CONS]) return;	/* only one line */

  /* What the monitor did: its chip, its clock, the speeds it set. Both
   * channels start at the same speed; the console's decides ACR bit 7.
   */
  rs.xr = !(inb(DUART_IP) & IP_XR68C681);
  rs.doubled = clock_doubled();
  if (rs.xr) console_baud = rs.doubled ? 230400L : 115200L;
  else console_baud = 38400L;
  t = -1;
  if (!find_speed(console_baud, &t, &c)) t = 0;
  rs.acr7 = t & 1;
  line_baud = console_baud;

  if (sbc3_ikbd) {
	/* The keyboard controller: SER2 at 9600 (code 11 in every table,
	 * or 4800's, 9, if the clock is doubled), no mouse or joysticks.
	 */
	t = -2;
	if (find_speed(9600L, &t, &c)) sys_outb(DUART_CSRB, (c << 4) | c);
	tickdelay(HZ / 10);			/* let the line settle */
	while (inb(DUART_SRB) & DUART_SR_RXRDY) sys_inb(DUART_RBB, &ch);
	sys_outb(DUART_CRB, CR_RESET_ERROR);
	kbd_layout_init();
	ikbd_quieten();
	duart_imr_bits(DUART_IMR_RXRDYB, 0);	/* receive interrupts */
  }

  switch (sbc3_tty00_dev) {
  case SBC3_DEV_SER1:
	/* The keyboard and screen are the console (sbc3cons.c, which
	 * leaves channel A to us): SER1 is a serial line.
	 */
	printf("Console: keyboard and screen; tty00: SER1\n");
	rs.name = "SER1";
	rs.sr = DUART_SRA; rs.rb = DUART_RBA; rs.tb = DUART_TBA;
	rs.cr = DUART_CRA; rs.mr = DUART_MRA; rs.csr = DUART_CSRA;
	rs.imr_rx = DUART_IMR_RXRDYA; rs.imr_tx = DUART_IMR_TXRDYA;
	rs.op_rts = OP_RTSA;
	break;
  case SBC3_DEV_SCREEN:
	printf("Console: SER1; tty00: keyboard and screen\n");
	sbc3_attach(tp, SBC3_DEV_SCREEN);
	return;
  case SBC3_DEV_NONE:
	printf("tty00: SER2 is the keyboard, but there's no screen for it\n");
	return;
  default:
	rs.name = "SER2";		/* SER2, a serial line */
	rs.sr = DUART_SRB; rs.rb = DUART_RBB; rs.tb = DUART_TBB;
	rs.cr = DUART_CRB; rs.mr = DUART_MRB; rs.csr = DUART_CSRB;
	rs.imr_rx = DUART_IMR_RXRDYB; rs.imr_tx = DUART_IMR_TXRDYB;
	rs.op_rts = OP_RTSB;
	break;
  }
  rs.tty = tp;

  /* Tell TTY what the line is: the nearest termios speed. */
  rs.speed = B9600;
  for (i = 0; i < NR_SPEEDS; i++) {
	if (speeds[i].baud <= line_baud) rs.speed = speeds[i].code;
  }
  tp->tty_termios.c_ispeed = tp->tty_termios.c_ospeed = rs.speed;
  tp->tty_termios.c_cflag |= CLOCAL;		/* there's no carrier */

  /* Throw away anything already received, and hand receiving (and RTS)
   * to the kernel.
   */
  while (inb(rs.sr) & DUART_SR_RXRDY) sys_inb(rs.rb, &ch);
  sys_outb(rs.cr, CR_RESET_ERROR);
  rs_config(tp);
  rs.overruns = 0;
  if ((i = sys_serial(SER_START, rs.op_rts == OP_RTSA ? 0 : 1, NULL, 0)) < 0)
	panic("TTY", "the kernel won't receive for tty00", i);

  tp->tty_devread = rs_read;
  tp->tty_devwrite = rs_write;
  tp->tty_echo = rs_echo;
  tp->tty_icancel = rs_icancel;
  tp->tty_ocancel = rs_ocancel;
  tp->tty_ioctl = rs_ioctl;
  tp->tty_break = rs_break;
  tp->tty_close = rs_close;

  printf("tty00: %s, DUART channel %c, %s at %s MHz, %ld baud\n", rs.name,
	rs.op_rts == OP_RTSA ? 'A' : 'B', rs.xr ? "XR68C681" : "68681",
	rs.doubled ? "7.3728" : "3.6864", line_baud);
}

/*===========================================================================*
 *				rs_interrupt				     *
 *===========================================================================*/
PUBLIC void rs_interrupt(m)
message *m;
{
/* Not used: sbc3cons.c gets the DUART's interrupts, and calls rs_service().
 * (rs_irq_set stays empty.)
 */
}

/*===========================================================================*
 *				rs_service				     *
 *===========================================================================*/
PUBLIC void rs_service()
{
/* The DUART has interrupted: give the keyboard controller's bytes to the
 * decoder, take what the serial line received, and give it more to send.
 * Called with the DUART's interrupt masked.
 */
  unsigned long sr, c;

  if (sbc3_ikbd) {
	/* The keyboard controller, on SER2. */
	while (sys_inb(DUART_SRB, &sr) == OK && (sr & DUART_SR_RXRDY)) {
		sys_inb(DUART_RBB, &c);
		if (sr & DUART_SR_ERRORS) sys_outb(DUART_CRB, CR_RESET_ERROR);
		else ikbd_rx(c);
	}
  }
  if (rs.tty == NULL) return;		/* no serial line */

  rs_rx();
  if (rs.txirq) rs_ostart();
}

/*===========================================================================*
 *				rs_collect				     *
 *===========================================================================*/
PUBLIC void rs_collect()
{
/* The DUART's interrupt has just been enabled again: collect what the
 * kernel received while it was masked (it doesn't wake us for that).
 */
  if (rs.tty != NULL) rs_rx();
}

/*===========================================================================*
 *				rs_rx					     *
 *===========================================================================*/
PRIVATE void rs_rx()
{
/* Collect what the kernel has received, while there's room for it. (When
 * there isn't, it waits in the kernel, whose RTS stops the sender.)
 */
  tty_t *tp = rs.tty;
  int n, room, got = 0;
  long overruns;

  while ((room = RS_IBUFSIZE - rs.icount) > 0) {
	n = RS_IBUFSIZE - rs.ihead;		/* without wrapping */
	if (n > room) n = room;
	n = sys_serial(SER_READ, 0, &rs.ibuf[rs.ihead], (long) n);
	if (n <= 0) break;
	rs.ihead = (rs.ihead + n) % RS_IBUFSIZE;
	rs.icount += n;
	tp->tty_events = 1;
	got = 1;
  }
  if (rs.icount > 0 && (tp->tty_select_ops & SEL_RD)) select_retry(tp);

  /* Say when the DUART has lost bytes (the kernel didn't empty its FIFO
   * in time): for finding out why a link loses them.
   */
  if (got && (overruns = sys_serial(SER_ERRORS, 0, NULL, 0)) > rs.overruns) {
	printf("tty00: %ld receive overrun%s so far\n", overruns,
						overruns == 1 ? "" : "s");
	rs.overruns = overruns;
  }
}

/*===========================================================================*
 *				rs_putc_raw				     *
 *===========================================================================*/
PUBLIC void rs_putc_raw(c)
int c;
{
/* Send a byte on SER2 straight away (to the keyboard controller). */
  int n;

  for (n = 0; n < 10000 && !(inb(DUART_SRB) & DUART_SR_TXRDY); n++) { }
  sys_outb(DUART_TBB, c);
}

/*===========================================================================*
 *				rs_ostart				     *
 *===========================================================================*/
PRIVATE void rs_ostart()
{
/* Send what the transmitter will take, and ask for an interrupt when it
 * will take more, if there is more.
 */
  unsigned long sr;
  tty_t *tp = rs.tty;

  while (rs.ocount > 0 && sys_inb(rs.sr, &sr) == OK
						&& (sr & DUART_SR_TXRDY)) {
	sys_outb(rs.tb, rs.obuf[rs.otail]);
	rs.otail = (rs.otail + 1) % RS_OBUFSIZE;
	rs.ocount--;
  }

  if (rs.ocount > 0) {
	if (!rs.txirq) duart_imr_bits(rs.imr_tx, 0);
	rs.txirq = TRUE;
  } else {
	if (rs.txirq) duart_imr_bits(0, rs.imr_tx);
	rs.txirq = FALSE;
	tp->tty_events = 1;		/* room for more, or drained */
	if (tp->tty_select_ops & SEL_WR) select_retry(tp);
  }
}

/*===========================================================================*
 *				rs_write				     *
 *===========================================================================*/
PRIVATE int rs_write(tp, try)
tty_t *tp;
int try;
{
/* Copy what a process is writing into the output buffer, a piece at a
 * time (with output processing), and start sending it.
 */
  int count, ocount;

  if (rs.drain) {
	/* Wait for the line to drain, then reconfigure. */
	if (rs.ocount > 0) return 0;
	rs.drain = FALSE;
	rs_config(tp);
  }

  for (;;) {
	ocount = RS_OBUFSIZE - rs.ocount;	/* room in the buffer */
	count = RS_OBUFSIZE - rs.ohead;		/* without wrapping */
	if (count > ocount) count = ocount;
	if (count > tp->tty_outleft) count = tp->tty_outleft;
	if (count == 0 || tp->tty_inhibited) {
		if (try) return 0;
		break;
	}
	if (try) return 1;

	sys_vircopy(tp->tty_outproc, D, (vir_bytes) tp->tty_out_vir,
		SELF, D, (vir_bytes) &rs.obuf[rs.ohead], (phys_bytes) count);

	/* Output processing: ONLCR, XTABS, ... (may make it longer) */
	out_process(tp, rs.obuf, &rs.obuf[rs.ohead], &rs.obuf[RS_OBUFSIZE],
							&count, &ocount);
	if (count == 0) break;

	tp->tty_reprint = TRUE;		/* echoing is messed up */

	rs.ocount += ocount;
	rs.ohead = (rs.ohead + ocount) % RS_OBUFSIZE;
	rs_ostart();

	tp->tty_out_vir += count;
	tp->tty_outcum += count;
	if ((tp->tty_outleft -= count) == 0) {
		/* Output is finished, reply to the writer. */
		tty_reply(tp->tty_outrepcode, tp->tty_outcaller,
					tp->tty_outproc, tp->tty_outcum);
		tp->tty_outcum = 0;
	}
  }
  return 1;
}

/*===========================================================================*
 *				rs_echo					     *
 *===========================================================================*/
PRIVATE void rs_echo(tp, c)
tty_t *tp;
int c;
{
/* Echo a character: like rs_write, one character, if there's room. */
  int count, ocount;

  ocount = RS_OBUFSIZE - rs.ocount;
  if (ocount == 0) return;
  count = 1;
  rs.obuf[rs.ohead] = c;
  out_process(tp, rs.obuf, &rs.obuf[rs.ohead], &rs.obuf[RS_OBUFSIZE],
							&count, &ocount);
  if (count == 0) return;

  rs.ocount += ocount;
  rs.ohead = (rs.ohead + ocount) % RS_OBUFSIZE;
  rs_ostart();
}

/*===========================================================================*
 *				rs_ioctl				     *
 *===========================================================================*/
PRIVATE int rs_ioctl(tp, try)
tty_t *tp;
int try;
{
/* The termios settings have changed: apply them when the output drains. */
  rs.drain = TRUE;
  rs_write(tp, 0);			/* now, if it already has */
  return 0;
}

/*===========================================================================*
 *				rs_config				     *
 *===========================================================================*/
PRIVATE void rs_config(tp)
tty_t *tp;
{
/* Set the line up as its termios settings say. */
  struct termios *tc = &tp->tty_termios;
  int i, t, c, bits;
  long baud = 0;
  unsigned mr1, mr2;

  /* The speed, if it's one we can make: otherwise keep the old one. */
  if (tc->c_ospeed != rs.speed) {
	for (i = 0; i < NR_SPEEDS; i++)
		if (speeds[i].code == tc->c_ospeed) baud = speeds[i].baud;
	t = -2;
	if (baud != 0 && find_speed(baud, &t, &c)) {
		if (t >= 2) {
			sys_outb(rs.cr, CR_SET_EXT_RX);
			sys_outb(rs.cr, CR_SET_EXT_TX);
		} else if (rs.xr) {
			sys_outb(rs.cr, CR_CLEAR_EXT_RX);
			sys_outb(rs.cr, CR_CLEAR_EXT_TX);
		}
		sys_outb(rs.csr, (c << 4) | c);
		rs.speed = tc->c_ospeed;
	} else {
		printf("tty00: %s can't do %ld baud with the console's speed\n",
			rs.name, baud);
	}
	tc->c_ispeed = tc->c_ospeed = rs.speed;
  }

  /* Character size, parity, stop bits. */
  switch (tc->c_cflag & CSIZE) {
  case CS5: bits = 5; break;
  case CS6: bits = 6; break;
  case CS7: bits = 7; break;
  default:  bits = 8; break;
  }
  mr1 = MR1_BITS(bits);		/* (RTS is the kernel's: no RxRTS) */
  if (!(tc->c_cflag & PARENB)) mr1 |= MR1_NO_PARITY;
  else if (tc->c_cflag & PARODD) mr1 |= MR1_ODD_PARITY;
  mr2 = (tc->c_cflag & CSTOPB) ? MR2_2_STOP : MR2_1_STOP;
  sys_outb(rs.cr, CR_RESET_MR_PTR);
  sys_outb(rs.mr, mr1);
  sys_outb(rs.mr, mr2);

  tc->c_cflag |= CLOCAL;		/* still no carrier */
}

/*===========================================================================*
 *				rs_icancel				     *
 *===========================================================================*/
PRIVATE int rs_icancel(tp, try)
tty_t *tp;
int try;
{
  rs.icount = 0;
  rs.itail = rs.ihead;
  (void) sys_serial(SER_FLUSH, 0, NULL, 0);
  return 0;
}

/*===========================================================================*
 *				rs_ocancel				     *
 *===========================================================================*/
PRIVATE int rs_ocancel(tp, try)
tty_t *tp;
int try;
{
  rs.ocount = 0;
  rs.otail = rs.ohead;
  if (rs.txirq) duart_imr_bits(0, rs.imr_tx);
  rs.txirq = FALSE;
  return 0;
}

/*===========================================================================*
 *				rs_read					     *
 *===========================================================================*/
PRIVATE int rs_read(tp, try)
tty_t *tp;
int try;
{
/* Give TTY what has been received. */
  int count;

  if (try) return rs.icount > 0;

  while (rs.icount > 0) {
	count = RS_IBUFSIZE - rs.itail;		/* without wrapping */
	if (count > rs.icount) count = rs.icount;
	if ((count = in_process(tp, &rs.ibuf[rs.itail], count)) == 0) break;
	rs.itail = (rs.itail + count) % RS_IBUFSIZE;
	rs.icount -= count;
  }

  rs_rx();			/* there's room: collect more */
  return 1;
}

/*===========================================================================*
 *				rs_break				     *
 *===========================================================================*/
PRIVATE int rs_break(tp, try)
tty_t *tp;
int try;
{
/* Send a break: 0.4 seconds of it. */
  sys_outb(rs.cr, CR_START_BREAK);
  tickdelay(HZ * 4 / 10);
  sys_outb(rs.cr, CR_STOP_BREAK);
  return 0;
}

/*===========================================================================*
 *				rs_close				     *
 *===========================================================================*/
PRIVATE int rs_close(tp, try)
tty_t *tp;
int try;
{
/* Nothing to hang up: there are no modem lines but RTS, which stays on. */
  return 0;
}

#endif /* MACHINE == SBC3 && NR_RS_LINES > 0 */
