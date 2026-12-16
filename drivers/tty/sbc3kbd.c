/* sbc3kbd.c - the SBC3's keyboard controller, on DUART channel B (SER2):
 * an ATmega328 running KEMOJO's firmware, which makes a PS/2 keyboard look
 * like an Atari ST's (an IKBD). Ported from the board's monitor
 * (mega-dos/devices/ikbd.c, by Bob Green).
 *
 * The controller sends, at 9600 baud:
 *   $01-$7F    a key went down (its scan code)
 *   $81-$FF    a key came up: its scan code + $80
 *   $F1        the answer to a reset ($80 $01)
 * Mouse, joystick and clock reports would overlap the key-up codes, so the
 * mouse ($12) and joysticks ($1A) are turned off, and turned off again
 * whenever it says it has reset ($F1).
 *
 * Scan codes are positions on the keyboard, so turning them into characters
 * needs a layout: UK (the default) or US (boot parameter keyboard=us). The
 * characters are what a VT100 terminal would send: ASCII, Return as CR,
 * Backspace as BS, and escape sequences for the cursor keys, Home, End,
 * Page Up and Down, Insert, Delete and F1-F12. Shift, Ctrl, Caps Lock and
 * Alt (an ESC in front) work as usual. Ctrl-Alt-Delete asks init to reboot,
 * as on the PC.
 */

#include "../drivers.h"
#include <termios.h>
#include <signal.h>
#include "../../kernel/const.h"	/* SBC3 hardware */
#include "tty.h"

#if (MACHINE == SBC3)

#define IKBD_MOUSE_OFF	0x12
#define IKBD_JOY_OFF	0x1a
#define IKBD_VERSION	0xf1		/* its answer to a reset */

/* Scan codes for the keys that aren't characters */
#define SC_ESC		0x01
#define SC_BACKSPACE	0x0e
#define SC_RETURN	0x1c
#define SC_CTRL		0x1d
#define SC_LSHIFT	0x2a
#define SC_RSHIFT	0x36
#define SC_ALT		0x38
#define SC_CAPS		0x3a
#define SC_F1		0x3b
#define SC_F10		0x44
#define SC_HOME		0x47
#define SC_UP		0x48
#define SC_PGUP		0x49
#define SC_LEFT		0x4b
#define SC_RIGHT	0x4d
#define SC_END		0x4f
#define SC_DOWN		0x50
#define SC_PGDN		0x51
#define SC_INSERT	0x52
#define SC_DELETE	0x53
#define SC_BREAK	0x46		/* Pause/Break (KEMOJO) */
#define SC_UNDO		0x61		/* F12 on a PS/2 keyboard */
#define SC_HELP		0x62		/* F11 */
#define SC_LAST		0x72

#define NUM_CODES	(SC_LAST + 1)

PRIVATE int uk_layout = 1;
PRIVATE int shift_l, shift_r, ctrl, alt, caps;

/* The characters, unshifted and shifted, for a US keyboard (0: none) */
PRIVATE u8_t us_keys[NUM_CODES][2];

PRIVATE struct { u8_t code, plain, shifted; } us_table[] = {
  { 0x01, 0x1b, 0x1b },
  { 0x02, '1', '!' }, { 0x03, '2', '@' }, { 0x04, '3', '#' },
  { 0x05, '4', '$' }, { 0x06, '5', '%' }, { 0x07, '6', '^' },
  { 0x08, '7', '&' }, { 0x09, '8', '*' }, { 0x0a, '9', '(' },
  { 0x0b, '0', ')' }, { 0x0c, '-', '_' }, { 0x0d, '=', '+' },
  { 0x0e, 0x08, 0x08 },
  { 0x0f, '\t', '\t' },
  { 0x10, 'q', 'Q' }, { 0x11, 'w', 'W' }, { 0x12, 'e', 'E' },
  { 0x13, 'r', 'R' }, { 0x14, 't', 'T' }, { 0x15, 'y', 'Y' },
  { 0x16, 'u', 'U' }, { 0x17, 'i', 'I' }, { 0x18, 'o', 'O' },
  { 0x19, 'p', 'P' }, { 0x1a, '[', '{' }, { 0x1b, ']', '}' },
  { 0x1c, '\r', '\r' },
  { 0x1e, 'a', 'A' }, { 0x1f, 's', 'S' }, { 0x20, 'd', 'D' },
  { 0x21, 'f', 'F' }, { 0x22, 'g', 'G' }, { 0x23, 'h', 'H' },
  { 0x24, 'j', 'J' }, { 0x25, 'k', 'K' }, { 0x26, 'l', 'L' },
  { 0x27, ';', ':' }, { 0x28, '\'', '"' }, { 0x29, '`', '~' },
  { 0x2b, '\\', '|' },
  { 0x2c, 'z', 'Z' }, { 0x2d, 'x', 'X' }, { 0x2e, 'c', 'C' },
  { 0x2f, 'v', 'V' }, { 0x30, 'b', 'B' }, { 0x31, 'n', 'N' },
  { 0x32, 'm', 'M' }, { 0x33, ',', '<' }, { 0x34, '.', '>' },
  { 0x35, '/', '?' },
  { 0x39, ' ', ' ' },
  { 0x4a, '-', '-' }, { 0x4e, '+', '+' },		/* keypad */
  { 0x60, '\\', '|' },					/* the ISO key */
  { 0x63, '(', '(' }, { 0x64, ')', ')' },		/* keypad */
  { 0x65, '/', '/' }, { 0x66, '*', '*' },
  { 0x67, '7', '7' }, { 0x68, '8', '8' }, { 0x69, '9', '9' },
  { 0x6a, '4', '4' }, { 0x6b, '5', '5' }, { 0x6c, '6', '6' },
  { 0x6d, '1', '1' }, { 0x6e, '2', '2' }, { 0x6f, '3', '3' },
  { 0x70, '0', '0' }, { 0x71, '.', '.' }, { 0x72, '\r', '\r' },
};

/* Where a UK keyboard differs (the font has Latin-1's pound and not signs) */
PRIVATE struct { u8_t code, plain, shifted; } uk_changes[] = {
  { 0x03, '2', '"' },
  { 0x04, '3', 0xa3 },			/* pound */
  { 0x28, '\'', '@' },
  { 0x29, '`', 0xac },			/* not */
  { 0x2b, '#', '~' },
};

/* VT100/xterm sequences, as a terminal on SER1 would send them */
PRIVATE char *f_keys[10] = {
  "\033OP", "\033OQ", "\033OR", "\033OS", "\033[15~",
  "\033[17~", "\033[18~", "\033[19~", "\033[20~", "\033[21~",
};

/*===========================================================================*
 *				kbd_layout_init				     *
 *===========================================================================*/
PUBLIC void kbd_layout_init()
{
/* Build the tables; the layout is the boot parameter 'keyboard': uk or us. */
  char value[8];
  int i;

  for (i = 0; i < sizeof(us_table) / sizeof(us_table[0]); i++) {
	us_keys[us_table[i].code][0] = us_table[i].plain;
	us_keys[us_table[i].code][1] = us_table[i].shifted;
  }
  if (env_get_param("keyboard", value, sizeof(value)) == OK &&
					value[0] == 'u' && value[1] == 's') {
	uk_layout = 0;
  }
  shift_l = shift_r = ctrl = alt = caps = 0;
}

PRIVATE int key_char(code, shifted)
int code, shifted;
{
  int i;

  if (uk_layout) {
	for (i = 0; i < sizeof(uk_changes) / sizeof(uk_changes[0]); i++) {
		if (uk_changes[i].code == code)
			return shifted ? uk_changes[i].shifted : uk_changes[i].plain;
	}
  }
  return us_keys[code][shifted ? 1 : 0];
}

PRIVATE void put_str(s)
char *s;
{
  while (*s) kbd_put(*s++);
}

/*===========================================================================*
 *				ikbd_key				     *
 *===========================================================================*/
PRIVATE void ikbd_key(code)
int code;
{
/* A key went down. */
  int c;

  switch (code) {
  case SC_LSHIFT: shift_l = 1; return;
  case SC_RSHIFT: shift_r = 1; return;
  case SC_CTRL:   ctrl = 1; return;
  case SC_ALT:    alt = 1; return;
  case SC_CAPS:   caps = !caps; return;

  case SC_UP:     put_str("\033[A"); return;
  case SC_DOWN:   put_str("\033[B"); return;
  case SC_RIGHT:  put_str("\033[C"); return;
  case SC_LEFT:   put_str("\033[D"); return;
  case SC_HOME:   put_str("\033[H"); return;
  case SC_END:    put_str("\033[F"); return;
  case SC_PGUP:   put_str("\033[5~"); return;
  case SC_PGDN:   put_str("\033[6~"); return;
  case SC_INSERT: put_str("\033[2~"); return;
  case SC_HELP:   put_str("\033[23~"); return;	/* F11 */
  case SC_UNDO:   put_str("\033[24~"); return;	/* F12 */
  case SC_BREAK:  return;

  case SC_DELETE:
	if (ctrl && alt) {
		sys_kill(INIT_PROC_NR, SIGABRT);	/* reboot, as on the PC */
	} else {
		put_str("\033[3~");
	}
	return;
  }

  if (code >= SC_F1 && code <= SC_F10) {
	put_str(f_keys[code - SC_F1]);
	return;
  }
  if (code > SC_LAST) return;

  c = key_char(code, shift_l || shift_r);
  if (c == 0) return;

  /* Caps Lock: letters only, and Shift undoes it */
  if (caps && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) c ^= 0x20;

  if (ctrl) {
	if (c >= '@' && c <= 0x7e) c &= 0x1f;
	else if (c == '2' || c == ' ') c = 0x00;
	else if (c == '6') c = 0x1e;
	else if (c == '-' || c == '/') c = 0x1f;
	else if (c == 0x08) c = 0x7f;
  }

  if (alt) kbd_put(0x1b);		/* Alt (Meta): ESC in front */
  kbd_put(c);
}

/*===========================================================================*
 *				ikbd_quieten				     *
 *===========================================================================*/
PUBLIC void ikbd_quieten()
{
/* No mouse or joystick reports. */
  rs_putc_raw(IKBD_MOUSE_OFF);
  rs_putc_raw(IKBD_JOY_OFF);
}

/*===========================================================================*
 *				ikbd_rx					     *
 *===========================================================================*/
PUBLIC void ikbd_rx(b)
int b;
{
/* A byte from the keyboard controller. */
  b &= 0xff;
  if (b == IKBD_VERSION) ikbd_quieten();	/* it has reset itself */

  if (b & 0x80) {
	switch (b & 0x7f) {			/* a key came up */
	case SC_LSHIFT: shift_l = 0; break;
	case SC_RSHIFT: shift_r = 0; break;
	case SC_CTRL:   ctrl = 0; break;
	case SC_ALT:    alt = 0; break;
	}
  } else if (b != 0) {
	ikbd_key(b);
  }
}

#endif /* MACHINE == SBC3 */
