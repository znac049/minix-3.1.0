/*
 * ppp - a PPP client for Minix's TCP/IP server, over a serial line
 *
 * Usage: ppp [-v] [-n] [-p] [-D] [-b baud] [-e secs] [-i psip-device] tty
 *
 * Connects inet's pseudo-IP interface (/dev/psip0: "psip0" in
 * /etc/inet.conf) to a PPP server on a serial line, as slip does for SLIP:
 *
 *   1. LCP: agrees how frames are sent (RFC 1661, framing as RFC 1662).
 *      The other end must not ask us to authenticate: there's no PAP or
 *      CHAP here.
 *   2. IPCP: asks the server for our address and its DNS servers (RFC
 *      1332, 1877), and learns its address.
 *   3. Sets the interface up: "ifconfig -h <ours> -n <netmask>" for the
 *      smallest subnet holding both addresses, "add_route -g <server>" as
 *      the default route, and tells nonamed (Minix's local name server,
 *      which answers from /etc/hosts first) the DNS servers, as Minix's
 *      dhcpd does: in /usr/adm/dhcp.cache. (Elsewhere: /etc/resolv.conf.)
 *   4. Carries IP packets until the link goes down: the server ends it,
 *      starts again, or stops answering LCP echo requests.
 *
 * Options:
 *   -v        say what is negotiated (-vv: every control packet too)
 *   -n        don't configure the interface, route or DNS servers
 *   -p        persist: start again 5 seconds after the link goes down
 *   -D        don't ask for DNS servers
 *   -b baud   set the line's speed (otherwise as it is: stty can set it)
 *   -e secs   send an LCP echo request after secs of silence (default
 *             10; 0 for none), and end the link after 3 go unanswered
 *   -i dev    the pseudo-IP device (default /dev/psip0)
 *
 * Minix can't wait for the serial line and the psip device at once (psip
 * has no select), so as slip does, ppp forks: the parent reads the serial
 * line (IP packets to psip, and PPP's own packets, which it answers), the
 * child reads psip (IP packets to the serial line). Both write to the line,
 * a whole frame at a time; TTY refuses a second writer while the first is
 * still writing (EIO), so each waits and tries again.
 *
 * Written for the Mega-Micros SBC3 (its PPP server is the WT32-ETH01
 * router's lwIP), but there's nothing here that's particular to it. It
 * builds on other POSIX systems too, for testing: there, "-i fd:N" uses an
 * open file descriptor (one end of a SOCK_SEQPACKET socketpair, say) as the
 * psip device, and -n is implied.
 */

#include <sys/types.h>
#include <sys/wait.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#ifdef __minix
#include <net/hton.h>
#include <net/gen/in.h>
#include <net/gen/dhcp.h>
#include <minix/paths.h>
#endif

#define MRU		1500		/* the biggest IP packet either way */
#define FRAME_MAX	(4 + MRU + 2)	/* address, control, protocol, FCS */

/* Protocols */
#define PPP_IP		0x0021
#define PPP_IPCP	0x8021
#define PPP_LCP		0xC021

/* LCP and IPCP codes */
#define CONF_REQ	1
#define CONF_ACK	2
#define CONF_NAK	3
#define CONF_REJ	4
#define TERM_REQ	5
#define TERM_ACK	6
#define CODE_REJ	7
#define PROTO_REJ	8		/* LCP only, from here on */
#define ECHO_REQ	9
#define ECHO_REP	10
#define DISCARD_REQ	11

/* LCP options */
#define LCP_MRU		1
#define LCP_ACCM	2
#define LCP_AUTH	3
#define LCP_MAGIC	5
#define LCP_PFC		7
#define LCP_ACFC	8

/* IPCP options */
#define IPCP_ADDRS	1
#define IPCP_COMP	2
#define IPCP_ADDR	3
#define IPCP_DNS1	129
#define IPCP_DNS2	131

#define RESTART_SECS	3		/* resend a configure request */
#define MAX_CONFIGURE	10		/* this many times */
#define ECHO_FAILS	3		/* unanswered echo requests: link down */
#define HOLDOFF_SECS	5		/* -p: wait before starting again */

typedef unsigned char u8;
typedef unsigned long u32;

static char *prog = "ppp";
static int verbose;
static int no_config;
static int persist;
static int want_dns = 1;
static int echo_secs = 10;
static long baud;
static char *psip_name = "/dev/psip0";
static char *tty_name;

static int tty_fd = -1;
static int psip_fd = -1;
static struct termios tty_saved;
static int tty_was_set;
static pid_t child_pid = -1;

/* One end of the link's state, for LCP or IPCP */
typedef struct {
  int ours_acked;		/* the other end acked our request */
  int theirs_acked;		/* we acked theirs */
  int id;			/* our request's identifier */
  int tries;			/* requests sent */
  time_t sent;			/* when the last one went */
} cp_t;

static cp_t lcp, ipcp;

/* What LCP agreed */
static u32 send_accm;		/* control characters they want escaped */
static u32 recv_accm;		/* and we: discard these if unescaped */
static u32 our_magic;
static int lcp_want_accm, lcp_want_magic;	/* still in our request */
static int peer_mru;

/* What IPCP agreed */
static u32 our_addr, peer_addr, dns[2];
static int ipcp_want_dns[2];

static int lcp_open;		/* LCP opened */
static int link_up;		/* and IPCP: IP packets go */
static int link_down;		/* the link has ended */
static char *down_reason;
static time_t last_heard;	/* when the last frame came */
static int echoes_unanswered;
static int echo_id;

static unsigned short fcstab[256];

/* ------------------------------------------------------------------- */

static void restore_tty(void)
{
  if (tty_was_set) tcsetattr(tty_fd, TCSANOW, &tty_saved);
  tty_was_set = 0;
}

static void stop_child(void)
{
  int status;

  if (child_pid > 0) {
	kill(child_pid, SIGTERM);
	while (waitpid(child_pid, &status, 0) < 0 && errno == EINTR) { }
	child_pid = -1;
  }
}

static void fatal(const char *what, const char *why)
{
  fprintf(stderr, "%s: %s%s%s\n", prog, what, why ? ": " : "",
							why ? why : "");
  stop_child();
  restore_tty();
  exit(1);
}

static void on_signal(int sig)
{
  /* Interrupted: put the line back as it was. */
  stop_child();
  restore_tty();
  _exit(1);
}

static char *ipstr(u32 a)
{
  static char buf[4][16];
  static int n;

  n = (n + 1) & 3;
  sprintf(buf[n], "%lu.%lu.%lu.%lu", (a >> 24) & 0xFF, (a >> 16) & 0xFF,
	(a >> 8) & 0xFF, a & 0xFF);
  return buf[n];
}

static u32 get32(const u8 *p)
{
  return ((u32) p[0] << 24) | ((u32) p[1] << 16) | ((u32) p[2] << 8) | p[3];
}

static void put32(u8 *p, u32 v)
{
  p[0] = (v >> 24) & 0xFF; p[1] = (v >> 16) & 0xFF;
  p[2] = (v >> 8) & 0xFF; p[3] = v & 0xFF;
}

/* ---- framing (RFC 1662) ---------------------------------------------- */

static void fcs_init(void)
{
  unsigned b, v;
  int i;

  for (b = 0; b < 256; b++) {
	v = b;
	for (i = 0; i < 8; i++) v = (v & 1) ? (v >> 1) ^ 0x8408 : v >> 1;
	fcstab[b] = v & 0xFFFF;
  }
}

static unsigned fcs16(unsigned fcs, const u8 *p, int len)
{
  while (len-- > 0) fcs = ((fcs >> 8) ^ fcstab[(fcs ^ *p++) & 0xFF]) & 0xFFFF;
  return fcs;
}

static int write_all(int fd, const u8 *p, int len)
{
  /* Write a whole frame. TTY says EIO while another process (the other
   * half of ppp) is writing: wait and try again.
   */
  int r, tries = 0;

  while (len > 0) {
	r = write(fd, p, len);
	if (r < 0) {
		if ((errno == EIO || errno == EAGAIN || errno == EINTR)
							&& ++tries < 500) {
			usleep(10000);
			continue;
		}
		return -1;
	}
	p += r;
	len -= r;
  }
  return 0;
}

static int send_frame(int proto, const u8 *data, int len)
{
  /* Frame a packet and send it: address and control, the protocol, the
   * data, the FCS; then escape it as the other end asked. LCP always goes
   * with every control character escaped, as RFC 1662 says.
   */
  static u8 raw[FRAME_MAX + 8];
  static u8 out[2 * (FRAME_MAX + 8) + 2];
  u32 accm = (proto == PPP_LCP) ? 0xFFFFFFFFUL : send_accm;
  unsigned fcs;
  int n = 0, i, o = 0;
  u8 c;

  if (len > MRU + 4) return 0;			/* too big: drop it */
  raw[n++] = 0xFF;
  raw[n++] = 0x03;
  raw[n++] = (proto >> 8) & 0xFF;
  raw[n++] = proto & 0xFF;
  memcpy(raw + n, data, len);
  n += len;
  fcs = fcs16(0xFFFF, raw, n) ^ 0xFFFF;
  raw[n++] = fcs & 0xFF;
  raw[n++] = (fcs >> 8) & 0xFF;

  out[o++] = 0x7E;
  for (i = 0; i < n; i++) {
	c = raw[i];
	if (c == 0x7E || c == 0x7D || (c < 0x20 && (accm & (1UL << c)))) {
		out[o++] = 0x7D;
		c ^= 0x20;
	}
	out[o++] = c;
  }
  out[o++] = 0x7E;
  return write_all(tty_fd, out, o);
}

/* The receiver: bytes from the line, unescaped, into a frame */
static u8 rframe[FRAME_MAX + 16];
static int rlen;
static int rescape;
static int rbad;			/* overlong: drop it at the next flag */
static long bad_frames;
static u8 rraw[64];			/* the start of the frame as it came */
static int rrawlen;

static void handle_frame(u8 *p, int len);

/* -vvv: a bad frame's bytes, as they came off the line (flags not shown) */
static void dump_raw(void)
{
  int i;

  fprintf(stderr, "%s:  line:", prog);
  for (i = 0; i < rrawlen; i++) {
	if (i > 0 && i % 16 == 0) fprintf(stderr, "\n%s:       ", prog);
	fprintf(stderr, " %02x", rraw[i]);
  }
  fprintf(stderr, "%s\n", rrawlen == (int) sizeof(rraw) ? " ..." : "");
}

static void receive_bytes(const u8 *p, int n)
{
  u8 c;

  while (n-- > 0) {
	c = *p++;
	if (c == 0x7E) {
		if (rlen >= 4 && !rbad && !rescape) {
			if (fcs16(0xFFFF, rframe, rlen) == 0xF0B8) {
				handle_frame(rframe, rlen - 2);
			} else {
				bad_frames++;
				if (verbose >= 2) fprintf(stderr,
					"%s: bad FCS, %d bytes\n", prog, rlen);
				if (verbose >= 3) dump_raw();
			}
		} else if (rlen > 0) {
			bad_frames++;
		}
		rlen = 0;
		rescape = 0;
		rbad = 0;
		rrawlen = 0;
		continue;
	}
	if (rrawlen < (int) sizeof(rraw)) rraw[rrawlen++] = c;
	if (c < 0x20 && (recv_accm & (1UL << c))) continue;	/* noise */
	if (c == 0x7D) {
		rescape = 1;
		continue;
	}
	if (rescape) {
		c ^= 0x20;
		rescape = 0;
	}
	if (rlen < (int) sizeof(rframe)) rframe[rlen++] = c;
	else rbad = 1;
  }
}

/* ---- LCP and IPCP ---------------------------------------------------- */

static char *cp_name(int proto)
{
  return proto == PPP_LCP ? "LCP" : "IPCP";
}

static void send_cp(int proto, int code, int id, const u8 *data, int len)
{
  static u8 pkt[MRU + 8];

  if (len > MRU - 4) len = MRU - 4;
  pkt[0] = code;
  pkt[1] = id;
  pkt[2] = ((len + 4) >> 8) & 0xFF;
  pkt[3] = (len + 4) & 0xFF;
  memcpy(pkt + 4, data, len);
  if (verbose >= 2) fprintf(stderr, "%s: send %s code %d id %d, %d bytes\n",
				prog, cp_name(proto), code, id, len);
  if (send_frame(proto, pkt, len + 4) < 0) fatal(tty_name, strerror(errno));
}

static int put_opt32(u8 *p, int type, u32 v)
{
  p[0] = type;
  p[1] = 6;
  put32(p + 2, v);
  return 6;
}

static void send_lcp_request(void)
{
  u8 opt[32];
  int n = 0;

  if (lcp_want_accm) n += put_opt32(opt + n, LCP_ACCM, 0);
  if (lcp_want_magic) n += put_opt32(opt + n, LCP_MAGIC, our_magic);
  lcp.id = (lcp.id + 1) & 0xFF;
  lcp.tries++;
  lcp.sent = time(NULL);
  send_cp(PPP_LCP, CONF_REQ, lcp.id, opt, n);
}

static void send_ipcp_request(void)
{
  u8 opt[32];
  int n = 0;

  n += put_opt32(opt + n, IPCP_ADDR, our_addr);
  if (ipcp_want_dns[0]) n += put_opt32(opt + n, IPCP_DNS1, dns[0]);
  if (ipcp_want_dns[1]) n += put_opt32(opt + n, IPCP_DNS2, dns[1]);
  ipcp.id = (ipcp.id + 1) & 0xFF;
  ipcp.tries++;
  ipcp.sent = time(NULL);
  send_cp(PPP_IPCP, CONF_REQ, ipcp.id, opt, n);
}

static void new_magic(void)
{
  do {
	our_magic = ((u32) rand() << 16) ^ (u32) rand() ^ (u32) time(NULL)
					^ ((u32) getpid() << 8);
  } while (our_magic == 0);
}

static int options_ok(const u8 *p, int len)
{
  /* A configure packet's options: each at least type and length, none
   * running past the end.
   */
  while (len > 0) {
	if (len < 2 || p[1] < 2 || p[1] > len) return 0;
	len -= p[1];
	p += p[1];
  }
  return 1;
}

static void their_request(int proto, int id, const u8 *opts, int len)
{
  /* The other end's configure request: ack it, nak what we'd have
   * otherwise, or reject what we don't know.
   */
  u8 nak[256], rej[256];
  int nn = 0, nr = 0, l, left;
  const u8 *p;
  u32 accm = 0xFFFFFFFFUL, addr = 0;
  int mru = MRU;

  if (!options_ok(opts, len)) return;
  for (p = opts, left = len; left > 0; left -= l, p += l) {
	l = p[1];
	if (proto == PPP_LCP) {
		switch (p[0]) {
		case LCP_MRU:
			if (l != 4) break;
			mru = (p[2] << 8) | p[3];
			continue;
		case LCP_ACCM:
			if (l != 6) break;
			accm = get32(p + 2);
			continue;
		case LCP_MAGIC:
			if (l != 6) break;
			if (get32(p + 2) == our_magic) {
				/* Our own: is the line looped back? */
				new_magic();
				nn += put_opt32(nak + nn, LCP_MAGIC,
							our_magic ^ 0x5A5AA5A5UL);
			}
			continue;
		case LCP_PFC:
		case LCP_ACFC:
			/* We can take compressed headers (we don't send
			 * them): fine.
			 */
			if (l != 2) break;
			continue;
		case LCP_AUTH:
			if (verbose) fprintf(stderr,
				"%s: the server wants us to authenticate, which we can't\n",
				prog);
			break;
		}
	} else {
		switch (p[0]) {
		case IPCP_ADDR:
			if (l != 6) break;
			addr = get32(p + 2);
			continue;
		}
	}
	if (nr + l <= (int) sizeof(rej)) {		/* reject it */
		memcpy(rej + nr, p, l);
		nr += l;
	}
  }
  if (nr > 0) {
	send_cp(proto, CONF_REJ, id, rej, nr);
  } else if (nn > 0) {
	send_cp(proto, CONF_NAK, id, nak, nn);
  } else {
	/* Acked: what was asked for is now so. */
	send_cp(proto, CONF_ACK, id, opts, len);
	if (proto == PPP_LCP) {
		lcp.theirs_acked = 1;
		send_accm = accm;
		peer_mru = mru;
	} else {
		ipcp.theirs_acked = 1;
		peer_addr = addr;
	}
  }
}

static void our_request_answered(int proto, int code, const u8 *p, int len)
{
  /* A nak or reject of our configure request: change it, and ask again. */
  int l;
  u32 v;

  if (!options_ok(p, len)) return;
  for (; len > 0; len -= l, p += l) {
	l = p[1];
	v = (l == 6) ? get32(p + 2) : 0;
	if (proto == PPP_LCP) {
		switch (p[0]) {
		case LCP_ACCM:
			if (code == CONF_REJ) lcp_want_accm = 0;
			/* (A nak: their value is no use to us. Keep ours.) */
			break;
		case LCP_MAGIC:
			if (code == CONF_REJ) lcp_want_magic = 0;
			else new_magic();
			break;
		}
	} else {
		switch (p[0]) {
		case IPCP_ADDR:
			if (code == CONF_REJ)
				fatal("the server won't give us an address", NULL);
			our_addr = v;
			break;
		case IPCP_DNS1:
			if (code == CONF_REJ) ipcp_want_dns[0] = 0;
			else dns[0] = v;
			break;
		case IPCP_DNS2:
			if (code == CONF_REJ) ipcp_want_dns[1] = 0;
			else dns[1] = v;
			break;
		}
	}
  }
  if (proto == PPP_LCP) send_lcp_request(); else send_ipcp_request();
}

static void start_ipcp(void)
{
  memset(&ipcp, 0, sizeof(ipcp));
  ipcp.id = rand() & 0xFF;
  our_addr = 0;
  dns[0] = dns[1] = 0;
  ipcp_want_dns[0] = ipcp_want_dns[1] = want_dns;
  send_ipcp_request();
}

static void check_open(void)
{
  /* Both ends of LCP, or of IPCP, agreed: on to the next step at once
   * (the server's IPCP request may be in the same read as LCP's ack).
   */
  if (!lcp_open && lcp.ours_acked && lcp.theirs_acked) {
	lcp_open = 1;
	recv_accm = lcp_want_accm ? 0 : 0xFFFFFFFFUL;
	if (verbose) fprintf(stderr, "%s: LCP up (ACCM %08lx, MRU %d)\n",
					prog, send_accm, peer_mru);
	start_ipcp();
  }
  if (lcp_open && !link_up && ipcp.ours_acked && ipcp.theirs_acked) {
	link_up = 1;
	if (verbose) fprintf(stderr, "%s: IPCP up\n", prog);
  }
}

static void set_link_down(char *why)
{
  if (!link_down) {
	link_down = 1;
	down_reason = why;
  }
}

static void handle_cp(int proto, u8 *p, int len)
{
  /* An LCP or IPCP packet. */
  int code, id, plen;
  u8 rep[MRU];

  if (len < 4) return;
  code = p[0];
  id = p[1];
  plen = (p[2] << 8) | p[3];
  if (plen < 4 || plen > len) return;
  len = plen - 4;
  p += 4;
  if (verbose >= 2) fprintf(stderr, "%s: got %s code %d id %d, %d bytes\n",
					prog, cp_name(proto), code, id, len);

  if (proto == PPP_IPCP && !lcp_open) return;	/* not yet */

  switch (code) {
  case CONF_REQ:
	if (proto == PPP_LCP && lcp_open) {
		/* It's starting again: so must we. */
		set_link_down("the server restarted the link");
		return;
	}
	if (proto == PPP_IPCP && link_up) {
		set_link_down("the server restarted IPCP");
		return;
	}
	their_request(proto, id, p, len);
	check_open();
	break;
  case CONF_ACK:
	if (proto == PPP_LCP) {
		if (id == lcp.id) lcp.ours_acked = 1;
	} else {
		if (id == ipcp.id) ipcp.ours_acked = 1;
	}
	check_open();
	break;
  case CONF_NAK:
  case CONF_REJ:
	if (proto == PPP_LCP ? id == lcp.id : id == ipcp.id)
		our_request_answered(proto, code, p, len);
	break;
  case TERM_REQ:
	send_cp(proto, TERM_ACK, id, NULL, 0);
	set_link_down("the server ended the link");
	break;
  case TERM_ACK:
	/* Unasked for, with the link up: the server has started again and
	 * is waiting for us (RFC 1661's answer to an echo request then).
	 */
	if (link_up) set_link_down("the server has restarted");
	break;
  case CODE_REJ:
	if (verbose) fprintf(stderr, "%s: %s code reject\n", prog,
							cp_name(proto));
	break;
  case PROTO_REJ:
	if (proto == PPP_LCP && len >= 2 && ((p[0] << 8) | p[1]) == PPP_IPCP)
		fatal("the server doesn't do IP (it rejected IPCP)", NULL);
	break;
  case ECHO_REQ:
	if (proto == PPP_LCP && lcp_open && len >= 4) {
		/* Answer with our magic number in place of theirs. */
		memcpy(rep, p, len > MRU - 8 ? MRU - 8 : len);
		put32(rep, lcp_want_magic ? our_magic : 0);
		send_cp(PPP_LCP, ECHO_REP, id, rep, len > MRU - 8 ? MRU - 8 : len);
	}
	break;
  case ECHO_REP:
	echoes_unanswered = 0;
	break;
  case DISCARD_REQ:
	break;
  default:
	/* Something we don't know: reject it. */
	rep[0] = code; rep[1] = id; rep[2] = ((len + 4) >> 8) & 0xFF;
	rep[3] = (len + 4) & 0xFF;
	memcpy(rep + 4, p, len > MRU - 16 ? MRU - 16 : len);
	send_cp(proto, CODE_REJ, ++echo_id & 0xFF, rep,
				(len > MRU - 16 ? MRU - 16 : len) + 4);
	break;
  }
}

/* -vvv: an IP packet, one line: which way, addresses (and ports), protocol,
 * length, TTL, an ICMP packet's type, and whether the IP header's checksum,
 * and a UDP or TCP packet's (with its pseudo-header), are right.
 */
static unsigned sum16(unsigned sum, const u8 *p, int len)
{
  int i;

  for (i = 0; i + 1 < len; i += 2) sum += (p[i] << 8) | p[i + 1];
  if (len & 1) sum += p[len - 1] << 8;
  while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
  return sum;
}

static void log_ip(const char *dir, const u8 *p, int len)
{
  int hl, tlen, plen, proto;
  unsigned sum;
  const u8 *q;

  if (len < 20 || (p[0] >> 4) != 4) {
	fprintf(stderr, "%s: %s: not IPv4, %d bytes\n", prog, dir, len);
	return;
  }
  hl = (p[0] & 0x0F) * 4;
  tlen = (p[2] << 8) | p[3];
  proto = p[9];
  q = p + hl;
  plen = (tlen < len ? tlen : len) - hl;
  fprintf(stderr, "%s: %s %d.%d.%d.%d", prog, dir, p[12], p[13], p[14], p[15]);
  if ((proto == 6 || proto == 17) && plen >= 4)
	fprintf(stderr, ":%d", (q[0] << 8) | q[1]);
  fprintf(stderr, " > %d.%d.%d.%d", p[16], p[17], p[18], p[19]);
  if ((proto == 6 || proto == 17) && plen >= 4)
	fprintf(stderr, ":%d", (q[2] << 8) | q[3]);
  fprintf(stderr, " proto %d len %d ttl %d", proto, tlen, p[8]);
  if (proto == 1 && plen > 0) fprintf(stderr, " icmp %d", q[0]);
  if (proto == 1 && plen >= 8 && (q[0] == 3 || q[0] == 11 || q[0] == 5))
	fprintf(stderr, " code %d", q[1]);
  if (proto == 1 && plen >= 8 + 24 && (q[0] == 3 || q[0] == 11)) {
	/* The error quotes the packet it's about: say what that was. */
	const u8 *o = q + 8;
	int ohl = (o[0] & 0x0F) * 4;

	fprintf(stderr, " (about proto %d to %d.%d.%d.%d", o[9],
					o[16], o[17], o[18], o[19]);
	if ((o[9] == 6 || o[9] == 17) && plen >= 8 + ohl + 4)
		fprintf(stderr, ":%d", (o[ohl + 2] << 8) | o[ohl + 3]);
	fprintf(stderr, ")");
  }
  if (sum16(0, p, hl) != 0xFFFF) fprintf(stderr, " BAD IP CHECKSUM");

  /* UDP and TCP: the sum over a pseudo-header (addresses, protocol,
   * length) and the segment is all ones. (UDP's 0 means "none".)
   */
  if ((proto == 17 && plen >= 8 && (q[6] | q[7]) != 0)
					|| (proto == 6 && plen >= 20)) {
	sum = sum16(0, p + 12, 8);
	sum = sum16(sum + proto + plen, q, plen);
	if (sum != 0xFFFF) fprintf(stderr, " BAD %s CHECKSUM",
						proto == 17 ? "UDP" : "TCP");
  }
  if (proto == 17 && plen >= 8 && (q[6] | q[7]) == 0)
	fprintf(stderr, " (no UDP checksum)");
  fprintf(stderr, "\n");
}

static void handle_frame(u8 *p, int len)
{
  /* A good frame: address and control (unless compressed), protocol
   * (one byte if compressed), the packet.
   */
  int proto;
  u8 rej[MRU];

  if (len >= 2 && p[0] == 0xFF && p[1] == 0x03) {
	p += 2;
	len -= 2;
  }
  if (len < 1) return;
  if (p[0] & 1) {
	proto = p[0];
	p++;
	len--;
  } else {
	if (len < 2) return;
	proto = (p[0] << 8) | p[1];
	p += 2;
	len -= 2;
  }
  last_heard = time(NULL);

  switch (proto) {
  case PPP_IP:
	if (verbose >= 3) log_ip("in ", p, len);
	if (link_up && len > 0) {
		if (write(psip_fd, p, len) < 0 && verbose)
			fprintf(stderr, "%s: %s: %s\n", prog, psip_name,
							strerror(errno));
	}
	break;
  case PPP_LCP:
  case PPP_IPCP:
	handle_cp(proto, p, len);
	break;
  default:
	/* A protocol we don't do (IPv6, compression ...): say so. */
	if (!lcp_open) break;
	if (verbose) fprintf(stderr, "%s: rejecting protocol 0x%04x\n",
								prog, proto);
	rej[0] = (proto >> 8) & 0xFF;
	rej[1] = proto & 0xFF;
	if (len > MRU - 16) len = MRU - 16;
	memcpy(rej + 2, p, len);
	send_cp(PPP_LCP, PROTO_REJ, ++echo_id & 0xFF, rej, len + 2);
	break;
  }
}

/* ---- the serial line -------------------------------------------------- */

static struct {
  long baud;
  speed_t code;
} speeds[] = {
  { 1200, B1200 }, { 2400, B2400 }, { 4800, B4800 }, { 9600, B9600 },
  { 19200, B19200 }, { 38400, B38400 },
#ifdef B57600
  { 57600, B57600 },
#endif
#ifdef B115200
  { 115200, B115200 },
#endif
#ifdef B230400
  { 230400, B230400 },
#endif
};

static void open_tty(void)
{
  /* The line, raw: 8 bits, no processing. Reads wait up to a second. */
  struct termios t;
  int i;

  /* Not as a controlling terminal: then the line has no process group for
   * TTY to signal. (Until it's raw, a ^C or ^\ from the server would
   * otherwise interrupt our process group, which without job control is
   * the shell's too.)
   */
  if ((tty_fd = open(tty_name, O_RDWR | O_NOCTTY)) < 0)
	fatal(tty_name, strerror(errno));
  if (tcgetattr(tty_fd, &tty_saved) < 0) fatal(tty_name, strerror(errno));
  t = tty_saved;
  t.c_iflag = 0;
  t.c_oflag = 0;
  t.c_lflag = 0;
  t.c_cflag = (t.c_cflag & ~(CSIZE | PARENB | CSTOPB)) | CS8 | CREAD | CLOCAL;
  t.c_cc[VMIN] = 0;
  t.c_cc[VTIME] = 10;
  if (baud != 0) {
	for (i = 0; i < (int) (sizeof(speeds) / sizeof(speeds[0])); i++) {
		if (speeds[i].baud == baud) break;
	}
	if (i == (int) (sizeof(speeds) / sizeof(speeds[0])))
		fatal("that speed isn't one we know", NULL);
	cfsetispeed(&t, speeds[i].code);
	cfsetospeed(&t, speeds[i].code);
  }
  if (tcsetattr(tty_fd, TCSANOW, &t) < 0) fatal(tty_name, strerror(errno));
  tty_was_set = 1;
  tcflush(tty_fd, TCIOFLUSH);
}

static void read_line(void)
{
  /* Whatever has come in on the line (or nothing, after a second). */
  u8 buf[512];
  int n;

  n = read(tty_fd, buf, sizeof(buf));
  if (n < 0) {
	if (errno == EINTR) return;
	fatal(tty_name, strerror(errno));
  }
  receive_bytes(buf, n);
}

/* ---- setting the interface up ----------------------------------------- */

static u32 netmask_for(u32 a, u32 b)
{
  /* The smallest subnet holding both addresses, so the server is a
   * gateway on it: a /30 for 10.42.0.1 and .2.
   */
  u32 mask = 0xFFFFFFFCUL;

  while (mask != 0 && (a & mask) != (b & mask)) mask <<= 1;
  return mask;
}

static void run(char *cmd)
{
  int r;

  if (verbose) fprintf(stderr, "%s: %s\n", prog, cmd);
  r = system(cmd);
  if (r != 0 && verbose) fprintf(stderr, "%s: that failed (%d)\n", prog, r);
}

static void configure(void)
{
  char cmd[200], ipdev[32];
  char *d;
  FILE *f;

  if (no_config) return;

  /* The psip device's IP device: /dev/psipN is /dev/ipN. */
  for (d = psip_name; *d != 0 && (*d < '0' || *d > '9'); d++) { }
  sprintf(ipdev, "/dev/ip%.8s", d);

  sprintf(cmd, "ifconfig -I %s -h %s -n %s", ipdev, ipstr(our_addr),
				ipstr(netmask_for(our_addr, peer_addr)));
  run(cmd);
  sprintf(cmd, "add_route -I %s -g %s", ipdev, ipstr(peer_addr));
  run(cmd);

  if (want_dns && (dns[0] != 0 || dns[1] != 0)) {
#ifdef __minix
	/* For nonamed: a DHCP cache entry for our address, with the DNS
	 * servers, as dhcpd would leave. nonamed rereads it when it changes.
	 */
	dhcp_t d;
	u8_t servers[8];
	int n = 0, fd;

	dhcp_init(&d);
	d.yiaddr = htonl(our_addr);
	if (dns[0] != 0) put32(servers + 4 * n++, dns[0]);
	if (dns[1] != 0 && dns[1] != dns[0]) put32(servers + 4 * n++, dns[1]);
	dhcp_settag(&d, DHCP_TAG_DNS, servers, 4 * n);
	if ((fd = open(_PATH_DHCPCACHE, O_WRONLY | O_CREAT | O_TRUNC, 0644)) < 0
		|| write(fd, &d, sizeof(d)) != sizeof(d)) {
		fprintf(stderr, "%s: %s: %s\n", prog, _PATH_DHCPCACHE,
							strerror(errno));
	}
	if (fd >= 0) close(fd);
	if (verbose) fprintf(stderr, "%s: DNS servers for nonamed in %s\n",
						prog, _PATH_DHCPCACHE);
	return;
#endif
	if ((f = fopen("/etc/resolv.conf", "w")) == NULL) {
		fprintf(stderr, "%s: /etc/resolv.conf: %s\n", prog,
							strerror(errno));
		return;
	}
	fprintf(f, "# Written by ppp, from what the PPP server said\n");
	if (dns[0] != 0) fprintf(f, "nameserver %s\n", ipstr(dns[0]));
	if (dns[1] != 0 && dns[1] != dns[0])
		fprintf(f, "nameserver %s\n", ipstr(dns[1]));
	fclose(f);
  }
}

/* ---- the link ---------------------------------------------------------- */

static void psip_to_line(void)
{
  /* The child: IP packets from inet, framed onto the line. */
  static u8 buf[MRU + 16];
  int n;

  /* The parent stops us (SIGTERM) when it goes, however it goes. */
  signal(SIGINT, SIG_IGN);
  signal(SIGHUP, SIG_IGN);
  signal(SIGTERM, SIG_DFL);
  for (;;) {
	n = read(psip_fd, buf, sizeof(buf));
	if (n < 0) {
		if (errno == EINTR) continue;
		fprintf(stderr, "%s: %s: %s\n", prog, psip_name, strerror(errno));
		_exit(1);
	}
	if (n == 0) _exit(0);
	if (n > MRU) continue;			/* can't send it */
	if (verbose >= 3) log_ip("out", buf, n);
	if (send_frame(PPP_IP, buf, n) < 0) {
		fprintf(stderr, "%s: %s: %s\n", prog, tty_name, strerror(errno));
		_exit(1);
	}
  }
}

static int negotiate(void)
{
  /* LCP, then IPCP. Returns TRUE when IP can go. */
  time_t now, start = time(NULL);

  memset(&lcp, 0, sizeof(lcp));
  lcp.id = rand() & 0xFF;
  lcp_want_accm = lcp_want_magic = 1;
  new_magic();
  send_accm = recv_accm = 0xFFFFFFFFUL;
  peer_mru = MRU;
  lcp_open = link_up = link_down = 0;
  rlen = rescape = rbad = 0;

  if (verbose) fprintf(stderr, "%s: connecting on %s\n", prog, tty_name);
  send_lcp_request();

  while (!link_up) {
	read_line();
	if (link_down) return 0;
	now = time(NULL);
	if (now - start >= RESTART_SECS * MAX_CONFIGURE) {
		set_link_down(lcp_open ? "IPCP didn't finish"
					: "no answer from the server (LCP)");
		return 0;
	}

	/* Resend our request if it hasn't been answered. */
	if (!lcp_open) {
		if (!lcp.ours_acked && now - lcp.sent >= RESTART_SECS)
			send_lcp_request();
	} else if (!link_up) {
		if (!ipcp.ours_acked && now - ipcp.sent >= RESTART_SECS)
			send_ipcp_request();
	}
  }
  return 1;
}

static void carry(void)
{
  /* The link is up: fork the psip reader, and read the line ourselves
   * until the link goes down.
   */
  time_t now;

  last_heard = time(NULL);
  echoes_unanswered = 0;

  fflush(stdout);
  fflush(stderr);
  switch (child_pid = fork()) {
  case -1:
	fatal("can't fork", strerror(errno));
  case 0:
	psip_to_line();			/* never returns */
  }

  while (!link_down) {
	read_line();
	if (echo_secs == 0) continue;
	now = time(NULL);
	if (now - last_heard >= echo_secs) {
		/* Quiet for a while: is the server still there? */
		u8 data[4];

		if (echoes_unanswered >= ECHO_FAILS) {
			set_link_down("the server stopped answering");
			break;
		}
		put32(data, lcp_want_magic ? our_magic : 0);
		echoes_unanswered++;
		last_heard = now;		/* the next one in echo_secs */
		send_cp(PPP_LCP, ECHO_REQ, ++echo_id & 0xFF, data, 4);
	}
  }
  stop_child();
}

static void usage(void)
{
  fprintf(stderr,
"Usage: %s [-v] [-n] [-p] [-D] [-b baud] [-e secs] [-i psip-device] tty\n",
	prog);
  exit(1);
}

int main(int argc, char **argv)
{
  int c;

  while ((c = getopt(argc, argv, "vnpDb:e:i:")) != -1) {
	switch (c) {
	case 'v': verbose++; break;
	case 'n': no_config = 1; break;
	case 'p': persist = 1; break;
	case 'D': want_dns = 0; break;
	case 'b': baud = atol(optarg); break;
	case 'e': echo_secs = atoi(optarg); break;
	case 'i': psip_name = optarg; break;
	default: usage();
	}
  }
  if (optind != argc - 1) usage();
  tty_name = argv[optind];

  srand((unsigned) time(NULL) ^ ((unsigned) getpid() << 4));
  fcs_init();

  if (strncmp(psip_name, "fd:", 3) == 0) {
	psip_fd = atoi(psip_name + 3);		/* testing elsewhere */
	no_config = 1;
  } else if ((psip_fd = open(psip_name, O_RDWR)) < 0) {
	fatal(psip_name, strerror(errno));
  }
  open_tty();

  /* Catch ^C and hangups only if they aren't being ignored: a shell
   * without job control starts a background job (ppp ... &) with them
   * ignored, as a ^C typed for another command reaches the whole process
   * group, ppp too.
   */
  if (signal(SIGINT, SIG_IGN) != SIG_IGN) signal(SIGINT, on_signal);
  if (signal(SIGHUP, SIG_IGN) != SIG_IGN) signal(SIGHUP, on_signal);
  signal(SIGTERM, on_signal);

  for (;;) {
	if (negotiate()) {
		printf("%s: connected: we're %s, the server %s", prog,
					ipstr(our_addr), ipstr(peer_addr));
		if (dns[0] != 0) printf(", DNS %s", ipstr(dns[0]));
		printf("\n");
		fflush(stdout);
		configure();
		carry();
	}
	fprintf(stderr, "%s: link down: %s\n", prog,
				down_reason ? down_reason : "?");
	if (!persist) break;
	sleep(HOLDOFF_SECS);
	tcflush(tty_fd, TCIOFLUSH);
  }
  restore_tty();
  return 1;
}
