/*
 * test2.c - stage 2 test programs: stand-ins for the boot processes, to
 * exercise the 68030 kernel before the real servers are ported.
 *
 * One source, built once per role (-DROLE=...), each in its boot process's
 * slot, so each has that process's privileges (kernel/table.c):
 *
 *   tty      CONSOLE  prints for the others: copies their text with
 *                     sys_vircopy and writes it to the DUART with
 *                     sys_inb/sys_outb (memory-mapped I/O kernel calls)
 *   pm       TESTER   runs the tests and reports
 *   fs       ECHO     answers T_ECHO and T_PEEK requests
 *   rs       FAULTER  writes to an unmapped address when told to
 *   init     SPINNER  user mode: counts in a loop, reporting to pm
 *   memory, log, driver: IDLE, waiting for messages
 *
 * What the tests cover: user mode and per-process address spaces, the IPC
 * trap (send, receive, sendrec, notify, echo), kernel calls, the clock
 * interrupt and alarms, preemption of a user process, an MMU fault turned
 * into a signal for PM, and shutdown.
 */
#define _MINIX		1
#define _POSIX_SOURCE	1
#define _SYSTEM		1

#include <minix/config.h>
#include <ansi.h>
#include <sys/types.h>
#include <minix/const.h>
#include <minix/type.h>
#include <minix/ipc.h>
#include <minix/com.h>
#include <minix/syslib.h>
#include <signal.h>
#include <stdarg.h>
#include <unistd.h>
#include <errno.h>

#define CONSOLE	1
#define TESTER	2
#define ECHO_SRV 3
#define FAULTER	4
#define SPINNER	5
#define IDLE_SRV 6

/* Message types between the test programs (no NOTIFY_MESSAGE bit) */
#define T_PRINT	0x2001		/* m1_p1: text, m1_i1: length */
#define T_ECHO	0x2002		/* m1_i1: number, returned + 1 */
#define T_PEEK	0x2003		/* m1_i1: address; reply m1_i2: the long there */
#define T_GO	0x2004		/* fault now */
#define T_COUNT	0x2005		/* m1_i1: spinner's count, m1_i2: its checks */

/* DUART channel A, for the console */
#define DUART_SRA	0xAD0003
#define DUART_TBA	0xAD0007
#define SR_TXRDY	0x04

/* At virtual address 4 in every test program (crt0.S) */
extern unsigned long cookie;
#define COOKIE		0x434F4F4BUL

/*===========================================================================*
 *				formatting				     *
 *===========================================================================*/
PRIVATE int strlen_(const char *s)
{
  int n = 0;
  while (*s++) n++;
  return n;
}

/* A small vsprintf: %d %u %x %s %c */
PRIVATE int vfmt(char *buf, int size, const char *fmt, va_list ap)
{
  char *p = buf, *end = buf + size - 1, tmp[12], *s;
  unsigned long u;
  int base, neg;

  while (*fmt && p < end) {
	if (*fmt != '%') { *p++ = *fmt++; continue; }
	fmt++;
	neg = 0;
	switch (*fmt++) {
	case 'c': *p++ = (char) va_arg(ap, int); continue;
	case 's': s = va_arg(ap, char *);
		  while (*s && p < end) *p++ = *s++;
		  continue;
	case 'd': { long v = va_arg(ap, int);
		    if (v < 0) { neg = 1; v = -v; }
		    u = v; base = 10; break; }
	case 'u': u = va_arg(ap, unsigned); base = 10; break;
	case 'x': u = va_arg(ap, unsigned); base = 16; break;
	default:  *p++ = '%'; continue;
	}
	s = tmp + sizeof(tmp);
	*--s = 0;
	do { *--s = "0123456789abcdef"[u % base]; u /= base; } while (u);
	if (neg) *--s = '-';
	while (*s && p < end) *p++ = *s++;
  }
  *p = 0;
  return p - buf;
}

/*===========================================================================*
 *				say					     *
 *===========================================================================*/
#if ROLE != CONSOLE && ROLE != SPINNER
PRIVATE void say(const char *fmt, ...)
{
/* Print through the console process. */
  static char buf[160];
  message m;
  va_list ap;

  va_start(ap, fmt);
  m.m1_i1 = vfmt(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  m.m_type = T_PRINT;
  m.m1_p1 = buf;
  sendrec(TTY_PROC_NR, &m);
}
#endif

/*===========================================================================*
 *				CONSOLE					     *
 *===========================================================================*/
#if ROLE == CONSOLE
PRIVATE void dputc(int c)
{
  unsigned long sr;

  if (c == '\n') dputc('\r');
  do {
	if (sys_inb(DUART_SRA, &sr) != OK) return;
  } while (! (sr & SR_TXRDY));
  sys_outb(DUART_TBA, c);
}

PRIVATE void dputs(const char *s)
{
  while (*s) dputc(*s++);
}

PUBLIC int main(void)
{
  static char buf[256];
  message m;
  int n, r;

  dputs("tty: console running in user mode, printing with sys_outb\n");
  for (;;) {
	if (receive(ANY, &m) != OK) continue;
	if (m.m_type & NOTIFY_MESSAGE) continue;	/* kernel signals etc. */

	switch (m.m_type) {
	case T_PRINT:
		n = m.m1_i1;
		if (n < 0) n = 0;
		if (n > (int) sizeof(buf) - 1) n = sizeof(buf) - 1;
		r = sys_vircopy(m.m_source, D, (vir_bytes) m.m1_p1,
			SELF, D, (vir_bytes) buf, (phys_bytes) n);
		if (r == OK) {
			buf[n] = 0;
			dputs(buf);
		} else {
			dputs("tty: sys_vircopy failed\n");
		}
		m.m_type = r;
		send(m.m_source, &m);
		break;
	case PANIC_DUMPS:
		dputs("tty: the kernel panicked\n");
		sys_abort(RBT_HALT);
		break;
	default:
		m.m_type = EINVAL;
		send(m.m_source, &m);
	}
  }
}
#endif

/*===========================================================================*
 *				ECHO_SRV				     *
 *===========================================================================*/
#if ROLE == ECHO_SRV
PUBLIC int main(void)
{
  message m;

  say("fs: echo server running, cookie at 0x%x is 0x%x\n",
	(unsigned) &cookie, (unsigned) cookie);
  for (;;) {
	if (receive(ANY, &m) != OK) continue;
	switch (m.m_type) {
	case T_ECHO:
		m.m1_i1 += 1;
		break;
	case T_PEEK:
		m.m1_i2 = * (unsigned long *) m.m1_i1;
		break;
	default:
		continue;		/* notifications */
	}
	send(m.m_source, &m);
  }
}
#endif

/*===========================================================================*
 *				FAULTER					     *
 *===========================================================================*/
#if ROLE == FAULTER
PUBLIC int main(void)
{
  message m;

  do {
	receive(PM_PROC_NR, &m);
  } while (m.m_type != T_GO);

  say("rs: writing to 0xF00000, which isn't in my address space\n");
  m.m_type = OK;
  send(PM_PROC_NR, &m);

  * (volatile unsigned long *) 0xF00000 = 1;

  say("rs: FAILED: that write didn't fault\n");
  return 0;
}
#endif

/*===========================================================================*
 *				SPINNER					     *
 *===========================================================================*/
#if ROLE == SPINNER
PUBLIC int main(void)
{
/* A user process: no kernel calls, and it may only send to PM, FS and RS. */
  message m;
  unsigned long count = 0;
  int checks = 0;

  /* ECHO: the kernel copies the message back */
  m.m1_i1 = 0x5A5A;
  if (echo(&m) == OK && m.m1_i1 == 0x5A5A) checks |= 1;

  /* SENDREC to FS */
  m.m_type = T_ECHO;
  m.m1_i1 = 41;
  if (sendrec(FS_PROC_NR, &m) == OK && m.m1_i1 == 42) checks |= 2;

  /* A send to TTY isn't allowed for a user process */
  m.m_type = T_PRINT;
  if (sendrec(TTY_PROC_NR, &m) != OK) checks |= 4;

  for (;;) {
	count++;
	if ((count & 0x3FFFF) == 0) {
		m.m_type = T_COUNT;
		m.m1_i1 = count;
		m.m1_i2 = checks;
		sendrec(PM_PROC_NR, &m);
	}
  }
}
#endif

/*===========================================================================*
 *				IDLE_SRV				     *
 *===========================================================================*/
#if ROLE == IDLE_SRV
PUBLIC int main(void)
{
  return 0;			/* crt0 waits for messages */
}
#endif

/*===========================================================================*
 *				TESTER					     *
 *===========================================================================*/
#if ROLE == TESTER
PRIVATE int passed, failed;

PRIVATE void result(int ok, const char *what)
{
  if (ok) passed++; else failed++;
  say("pm:   %s  %s\n", ok ? "ok  " : "FAIL", what);
}

PRIVATE clock_t uptime(void)
{
  clock_t t[5];

  if (sys_times(SELF, t) != OK) return 0;
  return t[4];
}

PUBLIC int main(void)
{
  message m;
  clock_t t0, t1;
  int i, r, proc_nr, ok, spinner_checks = -1;
  unsigned long last_count = 0, first_count = 0;
  sigset_t sigs;

  say("\npm: Minix 3.1.0 on the SBC3, stage 2 kernel tests\n");
  say("pm: running in user mode; cookie at 0x%x is 0x%x\n",
	(unsigned) &cookie, (unsigned) cookie);
  result(cookie == COOKIE, "my own memory at virtual address 4");

  /* ECHO */
  m.m1_i1 = 0x1234;
  r = echo(&m);
  result(r == OK && m.m1_i1 == 0x1234, "echo trap");

  /* Kernel call: uptime */
  t0 = uptime();
  say("pm: sys_times: %d ticks since boot\n", (int) t0);
  result(t0 > 0, "sys_times");

  /* IPC round trips */
  ok = 1;
  t0 = uptime();
  for (i = 0; i < 1000; i++) {
	m.m_type = T_ECHO;
	m.m1_i1 = i;
	if (sendrec(FS_PROC_NR, &m) != OK || m.m1_i1 != i + 1) { ok = 0; break; }
  }
  t1 = uptime();
  say("pm: 1000 sendrec round trips to fs in %d ticks (%d Hz clock)\n",
	(int) (t1 - t0), HZ);
  result(ok, "sendrec to fs and back, 1000 times");

  /* Address spaces: the same virtual address in FS is FS's own memory */
  cookie = 0x11111111;
  m.m_type = T_PEEK;
  m.m1_i1 = (int) &cookie;
  r = sendrec(FS_PROC_NR, &m);
  say("pm: my cookie is now 0x%x, fs's (same address) is 0x%x\n",
	(unsigned) cookie, (unsigned) m.m1_i2);
  result(r == OK && (unsigned long) m.m1_i2 == COOKIE, "separate address spaces");
  cookie = COOKIE;

  /* Clock interrupts and alarms */
  t0 = uptime();
  r = sys_setalarm(HZ, 0);
  if (r == OK) r = receive(CLOCK, &m);
  t1 = uptime();
  say("pm: one-second alarm came after %d ticks\n", (int) (t1 - t0));
  result(r == OK && m.m_type == SYN_ALARM && t1 - t0 >= HZ - 2 && t1 - t0 <= HZ + 5,
	"sys_setalarm and the clock");

  /* An MMU fault in RS becomes a signal that PM collects */
  m.m_type = T_GO;
  r = sendrec(RS_PROC_NR, &m);
  if (r == OK) r = receive(SYSTEM, &m);
  ok = r == OK && m.m_type == SYS_SIG;
  if (ok) {
	r = sys_getksig(&proc_nr, &sigs);
	say("pm: kernel signal for process %d, signals 0x%x\n", proc_nr,
		(unsigned) sigs);
	ok = r == OK && proc_nr == RS_PROC_NR && (sigs & (1L << SIGSEGV));
	if (ok) ok = sys_exit(proc_nr) == OK;	/* as PM would, for SIGSEGV */
  }
  result(ok, "bus error in rs -> SIGSEGV for pm -> sys_exit(rs)");

  /* Preemption: init spins in user mode at the lowest user priority. Each
   * alarm wakes PM, which takes the CPU from it; in between, init should
   * keep counting.
   */
  say("pm: watching init (user mode, in a loop) for 5 seconds\n");
  sys_setalarm(HZ, 0);
  for (i = 0; i < 5; ) {
	if (receive(ANY, &m) != OK) continue;
	if (m.m_type == SYN_ALARM) {
		say("pm: second %d: init has counted to %u\n", i + 1, last_count);
		if (i == 0) first_count = last_count;
		i++;
		sys_setalarm(HZ, 0);
	} else if (m.m_type == T_COUNT && m.m_source == INIT_PROC_NR) {
		last_count = m.m1_i1;
		spinner_checks = m.m1_i2;
		send(m.m_source, &m);
	}
  }
  result(last_count > first_count, "user process runs and is preempted");
  result(spinner_checks == 7, "init: echo, sendrec to fs, send to tty refused");

  say("pm: %d passed, %d failed\n", passed, failed);
  say("pm: shutting down with sys_abort(RBT_HALT)\n");
  sys_abort(RBT_HALT);
  return 0;
}
#endif
