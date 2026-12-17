/* sbc3hw.h - Mega-Micros SBC3 (68030) hardware, as the kernel uses it.
 *
 * Board addresses are from the Mega-DOS monitor (machine_defs.inc) and the
 * glue logic (firmware/cpld/sbc3_glue.v). Peripherals are on the 16-bit
 * backplane bus, at odd byte addresses for the 8-bit parts.
 */
#ifndef SBC3HW_H
#define SBC3HW_H

/* 68681 DUART: register n at DUART_BASE + 2n */
#define DUART_BASE	0xAD0001L
#define DUART_REG(n)	(DUART_BASE + 2 * (n))
#define DUART_MRA	DUART_REG(0)	/* mode registers 1 and 2, channel A */
#define DUART_SRA	DUART_REG(1)	/* status, channel A (read) */
#define DUART_CSRA	DUART_REG(1)	/* clock select, channel A (write) */
#define DUART_CRA	DUART_REG(2)	/* command, channel A (write) */
#define DUART_TBA	DUART_REG(3)	/* transmit, channel A (write) */
#define DUART_RBA	DUART_REG(3)	/* receive, channel A (read) */
#define DUART_IMR	DUART_REG(5)	/* interrupt mask (write) */
#define DUART_ISR	DUART_REG(5)	/* interrupt status (read) */
#define DUART_IVR	DUART_REG(12)	/* interrupt vector */
#define DUART_CUR	DUART_REG(6)	/* counter, high byte (read) */
#define DUART_CTUR	DUART_REG(6)	/* counter preset, high byte (write) */
#define DUART_CLR	DUART_REG(7)	/* counter, low byte (read) */
#define DUART_CTLR	DUART_REG(7)	/* counter preset, low byte (write) */
#define DUART_MRB	DUART_REG(8)	/* mode registers 1 and 2, channel B */
#define DUART_SRB	DUART_REG(9)	/* status, channel B (read) */
#define DUART_CSRB	DUART_REG(9)	/* clock select, channel B (write) */
#define DUART_CRB	DUART_REG(10)	/* command, channel B (write) */
#define DUART_RBB	DUART_REG(11)	/* receive, channel B (read) */
#define DUART_TBB	DUART_REG(11)	/* transmit, channel B (write) */
#define DUART_IP	DUART_REG(13)	/* input port (read): jumpers */
#define DUART_START_CC	DUART_REG(14)	/* start the counter (read) */
#define DUART_OPR_SET	DUART_REG(14)	/* set output port bits (write) */
#define DUART_STOP_CC	DUART_REG(15)	/* stop the counter (read) */
#define DUART_OPR_RESET	DUART_REG(15)	/* reset output port bits (write) */
#define DUART_SR_RXRDY	0x01
#define DUART_SR_TXRDY	0x04
#define DUART_SR_ERRORS	0xF0		/* break, framing, parity, overrun */
#define DUART_SR_OVERRUN 0x10
#define DUART_IMR_TXRDYA 0x01		/* interrupt mask bits */
#define DUART_IMR_RXRDYA 0x02
#define DUART_IMR_TXRDYB 0x10
#define DUART_IMR_RXRDYB 0x20
#define DUART_IP_ACRTC_MODE 0x20	/* IP5: low when the jumper is fitted */

/* The ACRTC-3 video card. The kernel maps its two pages into TTY, cache
 * inhibited, at SBC3_TTY_ACRTC and SBC3_TTY_RAMDAC (sbc3.c), so TTY can
 * drive the screen directly.
 */
#define ACRTC_PHYS	0xAA0000L	/* HD63484: address/status, data */
#define RAMDAC_PHYS	0xA90000L	/* KDA0476 palette */
#define SBC3_TTY_ACRTC	0x00E00000L
#define SBC3_TTY_RAMDAC	0x00E01000L

/* 68230 PI/T timer, clocked at 10 MHz, counting at 10 MHz / 32 */
#define PIT_BASE	0xAF0001L
#define PIT_TCR		(PIT_BASE + 32)	/* timer control */
#define PIT_TIVR	(PIT_BASE + 34)	/* timer interrupt vector */
#define PIT_CPRH	(PIT_BASE + 38)	/* counter preload, high byte */
#define PIT_CPRM	(PIT_BASE + 40)
#define PIT_CPRL	(PIT_BASE + 42)
#define PIT_CNTRH	(PIT_BASE + 46)	/* counter, high byte */
#define PIT_CNTRM	(PIT_BASE + 48)
#define PIT_CNTRL	(PIT_BASE + 50)
#define PIT_TSR		(PIT_BASE + 52)	/* timer status: write 1 to ack */
#define PIT_TCR_RUN	0xA1	/* vectored interrupt on TOUT, PC7 = TIACK,
				 * reload on zero, clock / 32, enabled */
#define PIT_TCR_STOP	0xA0	/* the same, timer disabled */
#define PIT_FREQ	312500L	/* counting rate: 10 MHz / 32 */
#define PIT_COUNT	((unsigned) (PIT_FREQ / HZ))	/* per clock tick */

/* Memory-mapped I/O space: kernel calls that read or write devices
 * (SYS_DEVIO, SYS_SDEVIO) refuse addresses outside it.
 */
#define IO_BASE		0x00800000L
#define IO_END		0x00C00000L

/* Interrupt vectors. The PI/T and the DUART supply their own vectors; there
 * are no autovectors on the SBC3 as built (the CPLD doesn't drive /AVEC),
 * but levels 1-7 are accepted anyway, for boards modified to use them.
 *   vectors 64-71   ->  IRQ 0-7 (devices that supply a vector)
 *   autovector 1-7  ->  IRQ 9-15 (level n is IRQ 8+n)
 */
#define IRQ_VECTOR_BASE	64
#define NR_IRQ_VECTORS	16
#define CLOCK_IRQ	0	/* PI/T timer, vector 64 */
#define DUART_IRQ	1	/* 68681, vector 65 */
#define AUTOVEC_IRQ(level)	(8 + (level))

/* Vectors used by the kernel */
#define BUS_ERROR_VECTOR	2
#define SPURIOUS_VECTOR		24
#define AUTOVEC_VECTOR(level)	(24 + (level))
#define IPC_TRAP		1		/* trap #1 is the IPC trap */
#define IPC_VECTOR		(32 + IPC_TRAP)

/* Offsets in struct proc, for mpx68030.S (checked in sbc3.c) */
#define P_STACKBASE	0
#define P_RETREG	0
#define P_D1		4
#define P_A0		32
#define P_SP		60
#define P_PC		64
#define P_PSW		68
#define P_CRP		72
#define P_NR		80


#endif /* SBC3HW_H */
