/* sbc3scr.c - a text terminal on the SBC3's ACRTC-3 video card: 80 x 30
 * characters of 8 x 16 (the MegaMono font, from IBM Plex Mono) in the 16 CGA
 * colours, understanding the usual ANSI/VT100 escape sequences.
 *
 * Ported from the board's monitor (mega-dos/acrtc_term.c, by Bob Green),
 * which has set the card up (640 x 480, 16 colours) before Minix starts.
 *
 * The kernel maps the ACRTC's two registers and the RAMDAC into TTY's
 * address space, cache inhibited (kernel/sbc3.c: SBC3_TTY_ACRTC and
 * SBC3_TTY_RAMDAC), so they're written directly: a character is about 20
 * words through the ACRTC's FIFO, and a kernel call for each would be slow.
 *
 * Characters are drawn by the ACRTC itself: the glyph goes into its pattern
 * RAM (WPTN, 8 words: one per column, the top row in bit 0), and a PTN
 * command paints it at the current position, in CL1 where the pattern has
 * a 1 and CL0 where it has a 0.
 *
 * Scrolling moves the screen's start address down a text row in video
 * memory, rather than copying the picture: the new bottom row is cleared
 * with one CLR command, and the drawing origin moves with the screen. When
 * the start address reaches the end of video memory, the screen goes back
 * to the start of it and is redrawn from the copy of the text kept here.
 *
 * The cursor is a block (the character under it in reverse), drawn when
 * TTY has finished writing and taken away before anything else is.
 *
 * ESC [ ? 1049 h keeps the text and gives a program a clear screen at the
 * start of video memory to draw on; ESC [ ? 1049 l brings the text back.
 */

#include "../drivers.h"
#include <termios.h>
#include <string.h>
#include "../../kernel/const.h"	/* SBC3 hardware */
#include "tty.h"

#if (MACHINE == SBC3)

#include "sbc3font.h"

typedef int bool_t;
#define YES	1
#define NO	0

/* The ACRTC and RAMDAC, where the kernel maps them for us */
#define acrtc_status	((volatile u16_t *) SBC3_TTY_ACRTC)
#define acrtc_address	((volatile u16_t *) SBC3_TTY_ACRTC)
#define acrtc_data	((volatile u16_t *) (SBC3_TTY_ACRTC + 2))
#define ramdac_reg(r)	((volatile u16_t *) (SBC3_TTY_RAMDAC + 2 * (r)))

/* Status register */
#define SR_CED		0x20	/* command end */
#define SR_WFR		0x02	/* write FIFO ready (not full) */
#define SR_WFE		0x01	/* write FIFO empty */

/* The screen, in characters, pixels and video memory words */
#define CELL_W		8
#define CELL_H		16
#define LINE_WORDS	160			/* a raster: 640 pixels, 4 bits each */
#define CELL_WORDS	(CELL_W / 4)		/* 2 */
#define ROW_WORDS	(LINE_WORDS * CELL_H)	/* a text row */
#define SCREEN_WORDS	(ROW_WORDS * SCR_ROWS)
#define VRAM_WORDS	0x40000UL		/* 512KB */

#define DEFAULT_FG	7	/* light grey on black */
#define DEFAULT_BG	0

/* The ACRTC's direct registers, commands and drawing parameter registers */
#define AR_FIFO		0x00
#define AR_CCR		0x02
#define AR_SARH1	0xcc
#define AR_SARL1	0xce
#define CCR_ABT		0x8000
#define CCR_GBM_4BPP	(2<<8)

#define CMD_ORG		0x0400
#define CMD_WPR		0x0800
#define CMD_WPTN	0x1800
#define CMD_CLR		0x5800
#define CMD_AMOVE	0x8000
#define CMD_PTN		0xd600	/* the scan direction Steve Crompton's monitor uses */
#define PTN_SIZE	0x070f	/* with it: 8 wide, 16 high */

#define PR_CL0		0x00
#define PR_CL1		0x01
#define PR_PATTERN_PTR	0x05
#define PR_PATTERN_START 0x06
#define PR_PATTERN_END	0x07
#define PR_RWPH		0x0c
#define PR_RWPL		0x0d

#define PATTERN_END	0x70f0
#define PR_INK		PR_CL1
#define PR_PAPER	PR_CL0

#define POLL_LIMIT	200000L

/* RAMDAC registers */
#define DAC_WRITE_ADDR	0
#define DAC_PALETTE	1
#define DAC_PIXEL_MASK	2

typedef struct {
  u8_t ch;
  u8_t attr;		/* foreground in the low nibble, background high */
} cell_t;

PRIVATE cell_t cells[SCR_ROWS][SCR_COLS];
PRIVATE u16_t glyphs[256][CELL_W];	/* each character's 8 columns, top row in bit 0 */

PRIVATE bool_t active;		/* the terminal is in use */
PRIVATE unsigned long base;	/* video memory word address of the top row */

PRIVATE int cx, cy;		/* the cursor */
PRIVATE bool_t wrap_pending;	/* at the right margin: wrap before the next */
PRIVATE bool_t cursor_enabled = YES;
PRIVATE bool_t cursor_drawn;

PRIVATE u8_t fg = DEFAULT_FG, bg = DEFAULT_BG;
PRIVATE bool_t bold, reverse;
PRIVATE u8_t attr;		/* the effective attribute for new characters */

PRIVATE int saved_x, saved_y;
PRIVATE u8_t saved_fg, saved_bg;
PRIVATE bool_t saved_bold, saved_reverse;

/* The main screen, while a program has the alternate one (?1049) */
PRIVATE bool_t alternate;
PRIVATE cell_t main_cells[SCR_ROWS][SCR_COLS];
PRIVATE int main_x, main_y;
PRIVATE u8_t main_fg, main_bg;
PRIVATE bool_t main_bold, main_reverse, main_cursor_enabled;

/* What's in the ACRTC for drawing characters (-1 / NO: not known) */
PRIVATE int cur_ink = -1, cur_paper = -1;
PRIVATE int loaded_glyph = -1;
PRIVATE bool_t pattern_set;

/* Escape sequences */
#define ST_NORMAL	0
#define ST_ESC		1
#define ST_CSI		2
#define MAX_PARAMS	8
PRIVATE int state = ST_NORMAL;
PRIVATE int params[MAX_PARAMS];
PRIVATE int num_params;
PRIVATE bool_t private_seq;		/* CSI ? ... */

/* The CGA colours, as the monitor loads them (8-bit values) */
PRIVATE u8_t cga_palette[16][3] = {
  { 0x00, 0x00, 0x00 }, { 0x00, 0x00, 0xaa }, { 0x00, 0xaa, 0x00 }, { 0x00, 0xaa, 0xaa },
  { 0xaa, 0x00, 0x00 }, { 0xaa, 0x00, 0xaa }, { 0xaa, 0x55, 0x00 }, { 0xaa, 0xaa, 0xaa },
  { 0x55, 0x55, 0x55 }, { 0x55, 0x55, 0xff }, { 0x55, 0xff, 0x55 }, { 0x55, 0xff, 0xff },
  { 0xff, 0x55, 0x55 }, { 0xff, 0x55, 0xff }, { 0xff, 0xff, 0x55 }, { 0xff, 0xff, 0xff },
};

/*===========================================================================*
 *				Talking to the ACRTC			     *
 *===========================================================================*/
PRIVATE u8_t status()
{
  return *acrtc_status & 0xff;
}

PRIVATE bool_t wait_status(mask)
unsigned mask;
{
  long n;

  for (n = 0; n < POLL_LIMIT; n++) {
	if ((status() & mask) == mask) return YES;
  }
  return NO;
}

PRIVATE void fail()
{
  active = NO;
  printf("\nACRTC-3: the video card stopped responding: screen output off\n");
}

/* One word into the write FIFO. Once one fails, the rest do nothing. */
PRIVATE void put(w)
unsigned w;
{
  if (!active) return;
  if (!wait_status(SR_WFR)) {
	fail();
	return;
  }
  *acrtc_data = w;
}

PRIVATE void reg_write(r, v)
unsigned r, v;
{
  *acrtc_address = r;
  *acrtc_data = v;
  *acrtc_address = AR_FIFO;
}

PRIVATE void wpr(reg, val)
unsigned reg, val;
{
  put(CMD_WPR | reg);
  put(val);
}

/* An address in the ACRTC's pointer format, for the base screen */
PRIVATE unsigned ptr_hi(addr)
unsigned long addr;
{
  return (1 << 14) | ((addr >> 12) & 0xff);
}

PRIVATE unsigned ptr_lo(addr)
unsigned long addr;
{
  return (addr & 0xfff) << 4;
}

PRIVATE void set_rwp(addr)
unsigned long addr;
{
  wpr(PR_RWPH, ptr_hi(addr));
  wpr(PR_RWPL, ptr_lo(addr));
}

PRIVATE void set_origin(addr)
unsigned long addr;
{
  put(CMD_ORG);
  put(ptr_hi(addr));
  put(ptr_lo(addr));
}

PRIVATE void set_start_address(addr)
unsigned long addr;
{
  reg_write(AR_SARH1, (addr >> 16) & 0x0f);
  reg_write(AR_SARL1, addr & 0xffff);
}

PRIVATE unsigned solid(colour)
unsigned colour;
{
  return (colour & 0x0f) * 0x1111;
}

/* Fill whole text rows with a colour */
PRIVATE void clear_rows(row, n, colour)
int row, n;
unsigned colour;
{
  set_rwp(base + (unsigned long) row * ROW_WORDS);
  put(CMD_CLR);
  put(solid(colour));
  put(LINE_WORDS - 1);
  put((u16_t) -(n * CELL_H - 1));
}

/* Fill part of a text row, columns from..to-1 */
PRIVATE void clear_span(row, from, to, colour)
int row, from, to;
unsigned colour;
{
  if (to <= from) return;
  set_rwp(base + (unsigned long) row * ROW_WORDS + from * CELL_WORDS);
  put(CMD_CLR);
  put(solid(colour));
  put((to - from) * CELL_WORDS - 1);
  put((u16_t) -(CELL_H - 1));
}

PRIVATE void forget_card_state()
{
  cur_ink = cur_paper = -1;
  loaded_glyph = -1;
  pattern_set = NO;
}

/* The console's palette back (after a program has loaded its own) */
PRIVATE void palette_reset()
{
  int i, c;
  volatile int d;

  *ramdac_reg(DAC_PIXEL_MASK) = 0x0f;
  *ramdac_reg(DAC_WRITE_ADDR) = 0;
  for (i = 0; i < 16; i++) {
	for (c = 0; c < 3; c++) {
		*ramdac_reg(DAC_PALETTE) = cga_palette[i][c] >> 2;
		for (d = 0; d < 4; d++) { }	/* a few dot clocks */
	}
  }
}

/*===========================================================================*
 *				Drawing					     *
 *===========================================================================*/
/* Draw one character cell from the copy of the screen. */
PRIVATE void draw_cell(row, col, inverse)
int row, col;
bool_t inverse;
{
  cell_t *c = &cells[row][col];
  unsigned ink = c->attr & 0x0f;
  unsigned paper = c->attr >> 4;
  u16_t *g = glyphs[c->ch];
  int i;

  if (inverse) {
	unsigned t = ink;
	ink = paper;
	paper = t;
  }

  if (c->ch == ' ') {
	clear_span(row, col, col + 1, paper);
	return;
  }

  if (ink != cur_ink) {
	wpr(PR_INK, solid(ink));
	cur_ink = ink;
  }
  if (paper != cur_paper) {
	wpr(PR_PAPER, solid(paper));
	cur_paper = paper;
  }

  put(CMD_AMOVE);
  put(col * CELL_W);
  put((u16_t) -(row * CELL_H));

  wpr(PR_PATTERN_PTR, 0);
  if (!pattern_set) {
	wpr(PR_PATTERN_START, 0);
	wpr(PR_PATTERN_END, PATTERN_END);
	pattern_set = YES;
  }

  if (loaded_glyph != c->ch) {
	put(CMD_WPTN);
	put(CELL_W);
	for (i = 0; i < CELL_W; i++) put(g[i]);
	loaded_glyph = c->ch;
  }

  put(CMD_PTN);
  put(PTN_SIZE);
}

/* A row's cells from..end-1; runs of spaces as one fill, except in skip_bg */
PRIVATE void draw_span(row, from, end, skip_bg)
int row, from, end, skip_bg;
{
  int col = from, run_end;
  unsigned run_bg;

  while (col < end) {
	if (cells[row][col].ch == ' ') {
		run_bg = cells[row][col].attr >> 4;
		run_end = col + 1;
		while (run_end < end && cells[row][run_end].ch == ' ' &&
				(cells[row][run_end].attr >> 4) == run_bg) {
			run_end++;
		}
		if (run_bg != skip_bg) clear_span(row, col, run_end, run_bg);
		col = run_end;
	} else {
		draw_cell(row, col, NO);
		col++;
	}
  }
}

/* Redraw a row from column 'from' on */
PRIVATE void redraw_row(row, from)
int row, from;
{
  unsigned row_bg = cells[row][SCR_COLS - 1].attr >> 4;
  int end = SCR_COLS;

  while (end > from && cells[row][end - 1].ch == ' ' &&
				(cells[row][end - 1].attr >> 4) == row_bg) {
	end--;
  }
  draw_span(row, from, end, -1);
  clear_span(row, end, SCR_COLS, row_bg);
}

PRIVATE void redraw_all()
{
  int row;

  clear_rows(0, SCR_ROWS, DEFAULT_BG);
  for (row = 0; row < SCR_ROWS; row++) draw_span(row, 0, SCR_COLS, DEFAULT_BG);
}

/*===========================================================================*
 *				The text				     *
 *===========================================================================*/
PRIVATE void hide_cursor()
{
  if (cursor_drawn) {
	cursor_drawn = NO;
	draw_cell(cy, cx, NO);
  }
}

PRIVATE void update_attr()
{
  unsigned f = fg | (bold ? 8 : 0);
  unsigned b = bg, t;

  if (reverse) {
	t = f;
	f = b;
	b = t;
  }
  attr = (b << 4) | f;
}

PRIVATE void blank_cells(row, from, to)
int row, from, to;
{
  int col;

  for (col = from; col < to; col++) {
	cells[row][col].ch = ' ';
	cells[row][col].attr = attr;
  }
}

/* Move the whole screen up a row */
PRIVATE void scroll_up()
{
  memmove(&cells[0], &cells[1], sizeof(cells[0]) * (SCR_ROWS - 1));
  blank_cells(SCR_ROWS - 1, 0, SCR_COLS);

  if (base + ROW_WORDS + SCREEN_WORDS > VRAM_WORDS) {
	/* The end of video memory: redraw at the start, then show it. */
	base = 0;
	set_origin(base);
	redraw_all();
	if (active && !wait_status(SR_WFE | SR_CED)) {
		fail();
		return;
	}
	set_start_address(base);
	return;
  }

  /* Clear the row about to appear, below the screen, then move down. */
  clear_rows(SCR_ROWS, 1, attr >> 4);
  base += ROW_WORDS;
  set_origin(base);
  if (active && !wait_status(SR_WFE | SR_CED)) {
	fail();
	return;
  }
  set_start_address(base);
}

PRIVATE void line_feed()
{
  if (cy == SCR_ROWS - 1) scroll_up();
  else cy++;
}

PRIVATE void reverse_line_feed()
{
  if (cy > 0) {
	cy--;
	return;
  }
  memmove(&cells[1], &cells[0], sizeof(cells[0]) * (SCR_ROWS - 1));
  blank_cells(0, 0, SCR_COLS);
  redraw_all();
}

PRIVATE void put_char(ch)
unsigned ch;
{
  if (wrap_pending) {
	wrap_pending = NO;
	cx = 0;
	line_feed();
  }
  if (cells[cy][cx].ch != ch || cells[cy][cx].attr != attr) {
	cells[cy][cx].ch = ch;
	cells[cy][cx].attr = attr;
	draw_cell(cy, cx, NO);
  }
  if (cx == SCR_COLS - 1) wrap_pending = YES;
  else cx++;
}

PRIVATE void clear_screen()
{
  int row;

  for (row = 0; row < SCR_ROWS; row++) blank_cells(row, 0, SCR_COLS);
  clear_rows(0, SCR_ROWS, attr >> 4);
}

PRIVATE void insert_delete_lines(count, insert)
int count;
bool_t insert;
{
  int n = SCR_ROWS - cy, r;

  if (count > n) count = n;
  if (insert) {
	memmove(&cells[cy + count], &cells[cy], sizeof(cells[0]) * (n - count));
	for (r = cy; r < cy + count; r++) blank_cells(r, 0, SCR_COLS);
  } else {
	memmove(&cells[cy], &cells[cy + count], sizeof(cells[0]) * (n - count));
	for (r = SCR_ROWS - count; r < SCR_ROWS; r++) blank_cells(r, 0, SCR_COLS);
  }
  for (r = cy; r < SCR_ROWS; r++) redraw_row(r, 0);
}

PRIVATE void insert_delete_chars(count, insert)
int count;
bool_t insert;
{
  int n = SCR_COLS - cx;

  if (count > n) count = n;
  if (insert) {
	memmove(&cells[cy][cx + count], &cells[cy][cx], sizeof(cell_t) * (n - count));
	blank_cells(cy, cx, cx + count);
  } else {
	memmove(&cells[cy][cx], &cells[cy][cx + count], sizeof(cell_t) * (n - count));
	blank_cells(cy, SCR_COLS - count, SCR_COLS);
  }
  redraw_row(cy, cx);
}

PRIVATE int clamp(v, lo, hi)
int v, lo, hi;
{
  return v < lo ? lo : v > hi ? hi : v;
}

PRIVATE void move_to(row, col)
int row, col;
{
  cy = clamp(row, 0, SCR_ROWS - 1);
  cx = clamp(col, 0, SCR_COLS - 1);
  wrap_pending = NO;
}

/* ANSI colour numbers (black, red, green, yellow, ...) as CGA ones */
PRIVATE u8_t ansi_to_cga[8] = { 0, 4, 2, 6, 1, 5, 3, 7 };

PRIVATE void select_graphic_rendition()
{
  int i, p;

  if (num_params == 0) {
	params[0] = 0;
	num_params = 1;
  }
  for (i = 0; i < num_params; i++) {
	p = params[i];
	if (p == 0) {
		fg = DEFAULT_FG;
		bg = DEFAULT_BG;
		bold = reverse = NO;
	}
	else if (p == 1) bold = YES;
	else if (p == 2 || p == 22) bold = NO;
	else if (p == 7) reverse = YES;
	else if (p == 27) reverse = NO;
	else if (p >= 30 && p <= 37) fg = ansi_to_cga[p - 30];
	else if (p == 39) fg = DEFAULT_FG;
	else if (p >= 40 && p <= 47) bg = ansi_to_cga[p - 40];
	else if (p == 49) bg = DEFAULT_BG;
	else if (p >= 90 && p <= 97) fg = ansi_to_cga[p - 90] | 8;
	else if (p >= 100 && p <= 107) bg = ansi_to_cga[p - 100] | 8;
  }
  update_attr();
}

PRIVATE void enter_alternate()
{
  if (alternate) return;
  memcpy(main_cells, cells, sizeof(cells));
  main_x = cx;
  main_y = cy;
  main_fg = fg;
  main_bg = bg;
  main_bold = bold;
  main_reverse = reverse;
  main_cursor_enabled = cursor_enabled;
  alternate = YES;

  base = 0;
  set_origin(base);
  set_start_address(base);
  clear_screen();
  move_to(0, 0);
}

PRIVATE void leave_alternate()
{
  if (!alternate) return;
  alternate = NO;

  palette_reset();
  memcpy(cells, main_cells, sizeof(cells));
  fg = main_fg;
  bg = main_bg;
  bold = main_bold;
  reverse = main_reverse;
  cursor_enabled = main_cursor_enabled;
  update_attr();
  forget_card_state();		/* a program may have drawn on the card */

  reg_write(AR_FIFO, 0);
  base = 0;
  set_origin(base);
  set_start_address(base);
  redraw_all();
  move_to(main_y, main_x);
}

PRIVATE int param(i, def)
int i, def;
{
  return (i < num_params && params[i] != 0) ? params[i] : def;
}

PRIVATE void control_sequence(final)
int final;
{
  int n = param(0, 1), r, from, to;

  if (private_seq) {
	if (params[0] == 25 && (final == 'h' || final == 'l')) {
		cursor_enabled = (final == 'h');
	} else if (params[0] == 1049 || params[0] == 1047 || params[0] == 47) {
		if (final == 'h') enter_alternate();
		else if (final == 'l') leave_alternate();
	}
	return;
  }

  switch (final) {
  case 'A': move_to(cy - n, cx); break;
  case 'B': move_to(cy + n, cx); break;
  case 'C': move_to(cy, cx + n); break;
  case 'D': move_to(cy, cx - n); break;
  case 'E': move_to(cy + n, 0); break;
  case 'F': move_to(cy - n, 0); break;
  case 'G': move_to(cy, n - 1); break;
  case 'd': move_to(n - 1, cx); break;
  case 'H':
  case 'f': move_to(param(0, 1) - 1, param(1, 1) - 1); break;

  case 'J':
	switch (num_params > 0 ? params[0] : 0) {
	case 0:				/* to the end of the screen */
		blank_cells(cy, cx, SCR_COLS);
		clear_span(cy, cx, SCR_COLS, attr >> 4);
		for (r = cy + 1; r < SCR_ROWS; r++) blank_cells(r, 0, SCR_COLS);
		if (cy + 1 < SCR_ROWS)
			clear_rows(cy + 1, SCR_ROWS - cy - 1, attr >> 4);
		break;
	case 1:				/* from the start of the screen */
		for (r = 0; r < cy; r++) blank_cells(r, 0, SCR_COLS);
		if (cy > 0) clear_rows(0, cy, attr >> 4);
		blank_cells(cy, 0, cx + 1);
		clear_span(cy, 0, cx + 1, attr >> 4);
		break;
	default:			/* all of it */
		clear_screen();
		break;
	}
	break;

  case 'K':
	from = 0;
	to = SCR_COLS;
	switch (num_params > 0 ? params[0] : 0) {
	case 0: from = cx; break;
	case 1: to = cx + 1; break;
	default: break;
	}
	blank_cells(cy, from, to);
	clear_span(cy, from, to, attr >> 4);
	break;

  case 'L': insert_delete_lines(n, YES); break;
  case 'M': insert_delete_lines(n, NO); break;
  case '@': insert_delete_chars(n, YES); break;
  case 'P': insert_delete_chars(n, NO); break;

  case 'X':
	to = clamp(cx + n, 0, SCR_COLS);
	blank_cells(cy, cx, to);
	clear_span(cy, cx, to, attr >> 4);
	break;

  case 'm': select_graphic_rendition(); break;
  case 's': saved_x = cx; saved_y = cy; break;
  case 'u': move_to(saved_y, saved_x); break;
  default: break;			/* reports, regions, ...: ignored */
  }
}

PRIVATE void save_state()
{
  saved_x = cx;
  saved_y = cy;
  saved_fg = fg;
  saved_bg = bg;
  saved_bold = bold;
  saved_reverse = reverse;
}

PRIVATE void restore_state()
{
  move_to(saved_y, saved_x);
  fg = saved_fg;
  bg = saved_bg;
  bold = saved_bold;
  reverse = saved_reverse;
  update_attr();
}

PRIVATE void reset()
{
  fg = DEFAULT_FG;
  bg = DEFAULT_BG;
  bold = reverse = NO;
  cursor_enabled = YES;
  update_attr();
  clear_screen();
  move_to(0, 0);
}

PRIVATE void output(ch)
unsigned ch;
{
  switch (state) {
  case ST_ESC:
	state = ST_NORMAL;
	switch (ch) {
	case '[':
		state = ST_CSI;
		num_params = 0;
		params[0] = 0;
		private_seq = NO;
		break;
	case '7': save_state(); break;
	case '8': restore_state(); break;
	case 'D': line_feed(); break;
	case 'E': cx = 0; line_feed(); break;
	case 'M': reverse_line_feed(); break;
	case 'c': reset(); break;
	default: break;
	}
	return;

  case ST_CSI:
	if (ch >= '0' && ch <= '9') {
		if (num_params == 0) num_params = 1;
		if (params[num_params - 1] < 10000)
			params[num_params - 1] = params[num_params - 1] * 10 + (ch - '0');
	} else if (ch == ';') {
		if (num_params == 0) num_params = 1;
		if (num_params < MAX_PARAMS) params[num_params++] = 0;
	} else if (ch == '?' && num_params == 0) {
		private_seq = YES;
	} else if (ch >= 0x40 && ch <= 0x7e) {
		state = ST_NORMAL;
		control_sequence(ch);
	} else if (ch == 0x1b) {
		state = ST_ESC;
	}
	return;
  }

  switch (ch) {
  case 0x1b: state = ST_ESC; break;
  case '\r': cx = 0; wrap_pending = NO; break;
  case '\n':
  case 0x0b:
  case 0x0c: line_feed(); break;
  case '\b':
	if (cx > 0) cx--;
	wrap_pending = NO;
	break;
  case '\t': move_to(cy, (cx | 7) + 1); break;
  case 0x07: break;				/* bell: nothing to ring */
  default:
	if (ch >= 0x20 && ch != 0x7f) put_char(ch);
	break;
  }
}

/*===========================================================================*
 *				For TTY					     *
 *===========================================================================*/
/* Turn the font's rows into columns, for the pattern RAM */
PRIVATE void build_glyphs()
{
  int ch, x, y;
  const u8_t *rows;

  memset(glyphs, 0, sizeof(glyphs));
  for (ch = SBC3_FONT_FIRST; ch <= SBC3_FONT_LAST; ch++) {
	rows = &sbc3_font[(ch - SBC3_FONT_FIRST) * SBC3_FONT_HEIGHT];
	for (y = 0; y < SBC3_FONT_HEIGHT && y < CELL_H; y++) {
		for (x = 0; x < CELL_W; x++) {
			if (rows[y] & (0x80 >> x)) glyphs[ch][x] |= 1 << y;
		}
	}
  }
}

PUBLIC void scr_start()
{
/* Take the screen over: the monitor has set the card up. Stop anything it
 * was drawing, put the console's colours back, and start with a clear
 * screen at the start of video memory.
 */
  int row, col;

  build_glyphs();
  update_attr();
  for (row = 0; row < SCR_ROWS; row++) {
	for (col = 0; col < SCR_COLS; col++) {
		cells[row][col].ch = ' ';
		cells[row][col].attr = attr;
	}
  }

  reg_write(AR_CCR, CCR_ABT | CCR_GBM_4BPP);	/* stop, empty the FIFOs */
  reg_write(AR_CCR, CCR_GBM_4BPP);
  active = YES;
  if (!wait_status(SR_CED)) {
	fail();
	return;
  }
  palette_reset();

  state = ST_NORMAL;
  cursor_drawn = NO;
  forget_card_state();
  base = 0;
  reg_write(AR_FIFO, 0);
  set_origin(base);
  set_start_address(base);
  redraw_all();
  move_to(0, 0);
}

PUBLIC void scr_putc(c)
int c;
{
/* A character for the screen. */
  if (!active) return;
  hide_cursor();
  output(c & 0xff);
}

PUBLIC void scr_idle()
{
/* TTY has finished writing: show the cursor. */
  if (!active || cursor_drawn || !cursor_enabled) return;
  cursor_drawn = YES;
  draw_cell(cy, cx, YES);
}

#endif /* MACHINE == SBC3 */
