/* This file contains the machine-dependent parts of the kernel for the
 * Mega-Micros SBC3 (68030). It plays the part of protect.c, and has the
 * board's clock, I/O and console routines.
 *
 * The entry points are:
 *   prot_init:		set up the vector table and the MMU
 *   alloc_segments:	build a process's page tables from its memory map
 *   free_segments:	release a process's page tables
 *   seg2phys:		segment to physical address (segments are always 0)
 *   enable_iop:	give a process I/O privilege (nothing to do)
 *   io_range_ok, io_read, io_write, phys_ins*, phys_outs*: device I/O
 *   sbc3_clock_*:	the PI/T timer that drives the clock
 *   sbc3_putc:		polled console output, for kernel messages
 *   sbc3_shutdown:	stop or restart the board
 *   kernel_fault:	report an exception in the kernel itself, and stop
 *
 * Memory management. The kernel and its tasks run in supervisor mode, and
 * transparent translation register TT0 passes every supervisor access
 * through untranslated: the kernel sees physical memory, as on the x86
 * where its segments start at 0. User processes run in user mode through
 * page tables that map their memory map (T, D and S) from virtual address
 * 0, which plays the part of the x86's segment bases. Pages are 4 KB, the
 * size of a click, so the memory map converts to page tables directly:
 *   level A: 4096 entries of 1 MB each (only the first MMU_ROOT_ENTRIES
 *            can be used, kept in mmu_root[] per process slot, and the
 *            root pointer's limit cuts the table off after the last one)
 *   level B: 256 page descriptors of 4 KB, from a pool (mmu_pool)
 * The gap between data and stack is mapped too, as on the x86, where data
 * and stack share one segment: the stack grows down into it without the
 * kernel or PM being told (a function with a big local array does it), and
 * PM only checks that brk() leaves room for it.
 */

#include "kernel.h"
#include <string.h>
#include "proc.h"
#include <minix/com.h>
#include <unistd.h>
#include <stddef.h>
#include <sys/sigcontext.h>
#include <sbc3boot.h>

#if (MACHINE == SBC3)

/* Translation control: 4 KB pages, 12 bits of level A index (1 MB each),
 * 8 bits of level B index. Supervisor accesses use the same root pointer,
 * but TT0 catches them all first.
 */
#define MMU_TC		0x80C0C800UL	/* E, PS=4K, IS=0, TIA=12, TIB=8 */
#define MMU_TT0_SUPER	0x00FF8143UL	/* all addresses, FC 4-7, R and W */

/* With the caches on, supervisor accesses are split between TT0 and TT1 by
 * function code: the kernel's instruction fetches (FC 6) may be cached, as
 * its code never changes; its data accesses (FC 5) may not. That keeps the
 * device registers (and the kernel's view of user memory, which it reads
 * and writes by physical address) out of the data cache.
 */
#define MMU_TT0_SDATA	0x00FF8550UL	/* all addresses, FC 5, R and W, CI */
#define MMU_TT1_SPROG	0x00FF8160UL	/* all addresses, FC 6, R and W */

/* Cache control register. Both caches are write-through and work on
 * logical addresses (and function codes), so every user process's lines
 * look alike: restart() clears the instruction cache when it loads another
 * process's page tables (or new ones: exec), and the data cache whenever
 * it returns to user mode, as the kernel may have written to the process's
 * memory behind it. Burst fills aren't used: the board doesn't answer them.
 */
#define CACR_EI		0x0001		/* enable instruction cache */
#define CACR_CI		0x0008		/* clear instruction cache */
#define CACR_ED		0x0100		/* enable data cache */
#define CACR_CD		0x0800		/* clear data cache */
#define CACR_WA		0x2000		/* write allocate */

#define MMU_DT_INVALID	0
#define MMU_DT_PAGE	1
#define MMU_DT_SHORT	2		/* next level: 4-byte descriptors */
#define MMU_USED	0x08		/* U: preset, so the MMU needn't */
#define MMU_MODIFIED	0x10		/* M: write it back */
#define MMU_WP		0x04		/* write protected */
#define MMU_CI		0x40		/* cache inhibited */

/* map_pages() flags */
#define MAP_WP		1		/* write protect */
#define MAP_CI		2		/* cache inhibit: device registers */

#define MMU_ROOT_ENTRIES 16		/* 16 MB of virtual space per process */
#define MMU_PTAB_ENTRIES 256		/* pages per level B table (1 MB) */
#define MMU_POOL_TABLES	 256		/* level B tables for all processes */

PRIVATE unsigned long mmu_root[NR_TASKS + NR_PROCS][MMU_ROOT_ENTRIES]
				__attribute__((aligned(16)));
PRIVATE unsigned long mmu_pool[MMU_POOL_TABLES][MMU_PTAB_ENTRIES]
				__attribute__((aligned(16)));
PRIVATE unsigned char mmu_pool_used[MMU_POOL_TABLES];
PRIVATE unsigned long mmu_empty_root[4] __attribute__((aligned(16)));
PRIVATE unsigned long mmu_empty_crp[2];

/* The vector table: VBR points here */
PRIVATE void (*vectors[256])(void) __attribute__((aligned(4)));

/* From mpx68030.S */
extern u16_t ex_fmtvec, ex_sr;
extern unsigned long ex_fault, ex_pc, ex_regs[16];
extern struct proc *mmu_proc;
extern unsigned long cacr_switch, cacr_return;
PUBLIC char *sbc3_cache_mode = "off";

/* Compile-time checks of the offsets mpx68030.S uses (sbc3hw.h), and of
 * the agreement with minixboot (sbc3boot.h). A failed check makes an
 * array size negative.
 */
#define CHECK(name, cond)	extern int name[(cond) ? 1 : -1]
#define OFFSET(t, f)	__builtin_offsetof(t, f)
CHECK(chk_retreg, OFFSET(struct proc, p_reg.retreg) == P_RETREG);
CHECK(chk_d1, OFFSET(struct proc, p_reg.d1) == P_D1);
CHECK(chk_a0, OFFSET(struct proc, p_reg.a0) == P_A0);
CHECK(chk_sp, OFFSET(struct proc, p_reg.sp) == P_SP);
CHECK(chk_pc, OFFSET(struct proc, p_reg.pc) == P_PC);
CHECK(chk_psw, OFFSET(struct proc, p_reg.psw) == P_PSW);
CHECK(chk_crp, OFFSET(struct proc, p_crp) == P_CRP);
CHECK(chk_nr, OFFSET(struct proc, p_nr) == P_NR);
CHECK(chk_click, CLICK_SHIFT == SBC3_CLICK_SHIFT);
CHECK(chk_frame, sizeof(struct stackframe_s) == sizeof(struct sigregs));

/*===========================================================================*
 *				prot_init				     *
 *===========================================================================*/
PUBLIC void prot_init()
{
/* Called by cstart() before anything else: install the kernel's vector
 * table and turn the MMU on, with supervisor accesses untranslated.
 */
  int v;

  for (v = 0; v < 256; v++) vectors[v] = exc_entry;
  vectors[SPURIOUS_VECTOR] = spurious_entry;
  for (v = 1; v <= 7; v++) vectors[AUTOVEC_VECTOR(v)] = irq_entry;
  for (v = 0; v < 8; v++) vectors[IRQ_VECTOR_BASE + v] = irq_entry;
  vectors[IPC_VECTOR] = ipc_entry;
  set_vbr(vectors);

  /* The caches stay off until cstart() has read the 'cache' parameter. */
  cache_set(CACR_CI | CACR_CD);

  /* An empty address space until the first user process runs */
  mmu_empty_crp[0] = MMU_DT_SHORT;	/* limit 0: only entry 0, invalid */
  mmu_empty_crp[1] = (unsigned long) mmu_empty_root;
  mmu_set_crp(mmu_empty_crp);
  mmu_set_tt0(MMU_TT0_SUPER);
  mmu_set_tt1(0);
  mmu_set_tc(MMU_TC);
  mmu_proc = NIL_PROC;
}

/*===========================================================================*
 *				sbc3_cache_init				     *
 *===========================================================================*/
PUBLIC void sbc3_cache_init(value)
char *value;			/* boot parameter 'cache': NULL, 0, i or 1 */
{
/* Turn the caches on: both by default, cache=i for the instruction cache
 * only, cache=0 for neither (as before stage 5).
 */
  unsigned long on;

  if (value != NIL_PTR && strcmp(value, "0") == 0) {
	on = 0;
	sbc3_cache_mode = "off";
  } else if (value != NIL_PTR && strcmp(value, "i") == 0) {
	on = CACR_EI;
	sbc3_cache_mode = "instruction cache on";
  } else {
	on = CACR_EI | CACR_ED | CACR_WA;
	sbc3_cache_mode = "caches on";
  }

  if (on != 0) {
	/* TT1 first: while TT0 still covers all supervisor accesses, the
	 * kernel's code is covered by both. The other way round, the next
	 * instruction fetch after TT0 changed would go through the MMU's
	 * (empty) tables, and fault.
	 */
	mmu_set_tt1(MMU_TT1_SPROG);
	mmu_set_tt0(MMU_TT0_SDATA);
  }
  /* What restart() writes to the CACR, on a switch of address space and on
   * any other return to user mode. (With the caches off, both are 0.)
   */
  cacr_switch = on == 0 ? 0 : on | CACR_CI | CACR_CD;
  cacr_return = on == 0 ? 0 : on | CACR_CD;
  cache_set(on | CACR_CI | CACR_CD);
}

/*===========================================================================*
 *				seg2phys				     *
 *===========================================================================*/
PUBLIC phys_bytes seg2phys(seg)
U16_t seg;
{
/* There are no segments: the kernel's "segments" all start at 0. */
  return((phys_bytes) seg << 4);
}

/*===========================================================================*
 *				enable_iop				     *
 *===========================================================================*/
PUBLIC void enable_iop(pp)
struct proc *pp;
{
/* Processes reach devices through kernel calls (SYS_DEVIO etc.), never
 * directly, so there's nothing to enable.
 */
}

/*===========================================================================*
 *				free_segments				     *
 *===========================================================================*/
PUBLIC void free_segments(rp)
register struct proc *rp;
{
/* Give a process's level B tables back to the pool. */
  unsigned long *root = mmu_root[rp - proc];
  int a;

  for (a = 0; a < MMU_ROOT_ENTRIES; a++) {
	if ((root[a] & 3) != MMU_DT_INVALID) {
		unsigned long *tab = (unsigned long *) (root[a] & ~0xFUL);
		mmu_pool_used[(tab - &mmu_pool[0][0]) / MMU_PTAB_ENTRIES] = 0;
		root[a] = MMU_DT_INVALID;
	}
  }
  if (mmu_proc == rp) mmu_proc = NIL_PROC;	/* reload on next restart */
}

/*===========================================================================*
 *				map_pages				     *
 *===========================================================================*/
PRIVATE int map_pages(rp, vir, phys, len, wp, top)
struct proc *rp;
vir_clicks vir;			/* first virtual page */
phys_clicks phys;		/* first physical page */
vir_clicks len;			/* number of pages (may be 0) */
int wp;				/* MAP_WP (or TRUE), MAP_CI */
int *top;			/* highest level A index used so far */
{
/* Map 'len' pages from 'vir' to 'phys' in the process's tables, allocating
 * level B tables as needed. Returns OK, or ENOMEM if the process doesn't
 * fit in MMU_ROOT_ENTRIES MB or the pool of tables has run out.
 */
  unsigned long *root = mmu_root[rp - proc];
  unsigned long *tab;
  int a, b, t;

  for (; len > 0; len--, vir++, phys++) {
	a = vir / MMU_PTAB_ENTRIES;
	b = vir % MMU_PTAB_ENTRIES;
	if (a >= MMU_ROOT_ENTRIES) return(ENOMEM);

	if ((root[a] & 3) == MMU_DT_INVALID) {
		for (t = 0; t < MMU_POOL_TABLES && mmu_pool_used[t]; t++)
			;
		if (t == MMU_POOL_TABLES) return(ENOMEM);
		mmu_pool_used[t] = 1;
		phys_memset(vir2phys(mmu_pool[t]), 0, sizeof(mmu_pool[t]));
		root[a] = (unsigned long) mmu_pool[t] | MMU_USED | MMU_DT_SHORT;
	}
	tab = (unsigned long *) (root[a] & ~0xFUL);
	tab[b] = ((phys_bytes) phys << CLICK_SHIFT) | MMU_USED | MMU_MODIFIED
		| ((wp & MAP_WP) ? MMU_WP : 0) | ((wp & MAP_CI) ? MMU_CI : 0)
		| MMU_DT_PAGE;
	if (a > *top) *top = a;
  }
  return(OK);
}

/*===========================================================================*
 *				alloc_segments				     *
 *===========================================================================*/
PUBLIC void alloc_segments(rp)
register struct proc *rp;
{
/* Build the page tables for a user process from its memory map. Called
 * whenever the map changes (at boot, by sys_newmap after fork and exec).
 * Kernel tasks run in supervisor mode and need none.
 */
  struct mem_map *map = rp->p_memmap;
  int top = 0;
  vir_clicks gap_vir;

  if (iskernelp(rp)) return;

  free_segments(rp);

  /* Data, the gap and the stack as one, if the gap is in memory between
   * them, as PM allocates it. (If it isn't, map them separately.)
   */
  gap_vir = map[S].mem_vir - map[D].mem_vir;
  if (map[S].mem_len != 0 && map[S].mem_vir >= map[D].mem_vir &&
	map[S].mem_phys - map[D].mem_phys == gap_vir) {
	if (map_pages(rp, map[T].mem_vir, map[T].mem_phys, map[T].mem_len,
							TRUE, &top) != OK ||
	    map_pages(rp, map[D].mem_vir, map[D].mem_phys,
		gap_vir + map[S].mem_len, FALSE, &top) != OK) top = -1;
  } else
  if (map_pages(rp, map[T].mem_vir, map[T].mem_phys, map[T].mem_len,
							TRUE, &top) != OK ||
      map_pages(rp, map[D].mem_vir, map[D].mem_phys, map[D].mem_len,
							FALSE, &top) != OK ||
      map_pages(rp, map[S].mem_vir, map[S].mem_phys, map[S].mem_len,
							FALSE, &top) != OK) {
	top = -1;
  }
  /* TTY drives the ACRTC-3's screen directly: its registers and the
   * RAMDAC's, cache inhibited (a page each, at the same place whether or not
   * the card is there: TTY only touches them if minixboot found it).
   */
  if (top >= 0 && proc_nr(rp) == TTY_PROC_NR &&
      (map_pages(rp, (vir_clicks) (SBC3_TTY_ACRTC >> CLICK_SHIFT),
		(phys_clicks) (ACRTC_PHYS >> CLICK_SHIFT), 1, MAP_CI, &top) != OK ||
       map_pages(rp, (vir_clicks) (SBC3_TTY_RAMDAC >> CLICK_SHIFT),
		(phys_clicks) (RAMDAC_PHYS >> CLICK_SHIFT), 1, MAP_CI, &top) != OK))
	top = -1;

  if (top < 0) {
	kprintf("alloc_segments: no room to map process %d (%s)\n",
		proc_nr(rp), rp->p_name);
	free_segments(rp);		/* it will fault at once */
	top = 0;
  }

  rp->p_crp[0] = ((unsigned long) top << 16) | MMU_DT_SHORT;
  rp->p_crp[1] = (unsigned long) mmu_root[rp - proc];
  if (mmu_proc == rp) mmu_proc = NIL_PROC;	/* reload on next restart */
}

/*===========================================================================*
 *				io_range_ok				     *
 *===========================================================================*/
PUBLIC int io_range_ok(addr, len)
phys_bytes addr;
phys_bytes len;
{
/* Is [addr, addr+len) all in the I/O space? */
  return(addr >= IO_BASE && addr < IO_END && len <= IO_END - addr);
}

/*===========================================================================*
 *				io_read					     *
 *===========================================================================*/
PUBLIC unsigned io_read(addr, type)
phys_bytes addr;
int type;			/* DIO_BYTE, DIO_WORD or DIO_LONG */
{
  switch (type) {
  case DIO_WORD: return(* (volatile u16_t *) addr);
  case DIO_LONG: return(* (volatile u32_t *) addr);
  default:       return(* (volatile u8_t *) addr);
  }
}

/*===========================================================================*
 *				io_write				     *
 *===========================================================================*/
PUBLIC void io_write(addr, type, value)
phys_bytes addr;
int type;			/* DIO_BYTE, DIO_WORD or DIO_LONG */
unsigned value;
{
  switch (type) {
  case DIO_WORD: * (volatile u16_t *) addr = value; break;
  case DIO_LONG: * (volatile u32_t *) addr = value; break;
  default:       * (volatile u8_t *) addr = value; break;
  }
}

/*===========================================================================*
 *			phys_insb, phys_insw, phys_outsb, phys_outsw	     *
 *===========================================================================*/
/* Block transfers between a device register and memory, 'count' bytes. A
 * word read from a 16-bit register on D16-D31 gives its bytes in the order
 * they're stored in memory (high byte first), so no swapping is needed.
 */
PUBLIC void phys_insb(port, buf, count)
phys_bytes port, buf;
size_t count;
{
  volatile u8_t *reg = (volatile u8_t *) port;
  u8_t *p = (u8_t *) buf;
  while (count-- > 0) *p++ = *reg;
}

PUBLIC void phys_insw(port, buf, count)
phys_bytes port, buf;
size_t count;
{
  volatile u16_t *reg = (volatile u16_t *) port;
  u16_t *p = (u16_t *) buf;
  for (count /= 2; count > 0; count--) *p++ = *reg;
}

PUBLIC void phys_outsb(port, buf, count)
phys_bytes port, buf;
size_t count;
{
  volatile u8_t *reg = (volatile u8_t *) port;
  u8_t *p = (u8_t *) buf;
  while (count-- > 0) *reg = *p++;
}

PUBLIC void phys_outsw(port, buf, count)
phys_bytes port, buf;
size_t count;
{
  volatile u16_t *reg = (volatile u16_t *) port;
  u16_t *p = (u16_t *) buf;
  for (count /= 2; count > 0; count--) *reg = *p++;
}

/*===========================================================================*
 *				sbc3_clock_init				     *
 *===========================================================================*/
PUBLIC void sbc3_clock_init()
{
/* Program the PI/T timer for HZ interrupts a second, through vector
 * IRQ_VECTOR_BASE + CLOCK_IRQ. It's started by enable_irq().
 */
  io_write(PIT_TCR, DIO_BYTE, PIT_TCR_STOP);
  io_write(PIT_CPRH, DIO_BYTE, (PIT_COUNT >> 16) & 0xFF);
  io_write(PIT_CPRM, DIO_BYTE, (PIT_COUNT >> 8) & 0xFF);
  io_write(PIT_CPRL, DIO_BYTE, PIT_COUNT & 0xFF);
  io_write(PIT_TIVR, DIO_BYTE, IRQ_VECTOR_BASE + CLOCK_IRQ);
  io_write(PIT_TSR, DIO_BYTE, 1);
}

PUBLIC void sbc3_clock_ack()
{
/* Clear the timer's zero-detect status, which releases its interrupt. */
  io_write(PIT_TSR, DIO_BYTE, 1);
}

PUBLIC void sbc3_clock_stop()
{
  io_write(PIT_TCR, DIO_BYTE, PIT_TCR_STOP);
  io_write(PIT_TSR, DIO_BYTE, 1);
}

PUBLIC unsigned long sbc3_read_clock()
{
/* The timer's count, which runs down from PIT_COUNT to 0 each tick. */
  unsigned long h, m, l;

  h = io_read(PIT_CNTRH, DIO_BYTE);
  m = io_read(PIT_CNTRM, DIO_BYTE);
  l = io_read(PIT_CNTRL, DIO_BYTE);
  return((h << 16) | (m << 8) | l);
}

/*===========================================================================*
 *				sbc3_putc				     *
 *===========================================================================*/
PUBLIC void sbc3_putc(c)
int c;
{
/* Send a character to the console (DUART channel A), waiting for room.
 * Used for kernel messages until there's a TTY driver to show them.
 */
  int tries;

  if (c == '\n') sbc3_putc('\r');
  for (tries = 0; tries < 100000; tries++) {
	if (io_read(DUART_SRA, DIO_BYTE) & DUART_SR_TXRDY) break;
  }
  io_write(DUART_TBA, DIO_BYTE, c);
}

/*===========================================================================*
 *				sbc3_shutdown				     *
 *===========================================================================*/
PUBLIC void sbc3_shutdown(how)
int how;
{
/* Stop. There's no monitor to return to, as Minix has overwritten it, so
 * either wait for a key and then restart the board, or restart it at once.
 */
  intr_disable();
  if (how == RBT_HALT || how == RBT_PANIC) {
	kprintf("\nMINIX has stopped. Press a key to restart the board.\n");
	while (! (io_read(DUART_SRA, DIO_BYTE) & DUART_SR_RXRDY))
		;
	(void) io_read(DUART_RBA, DIO_BYTE);
  }
  board_reset();
}

/*===========================================================================*
 *				sbc3_debug_poll				     *
 *===========================================================================*/
PUBLIC void sbc3_debug_poll()
{
/* Called on every clock tick (SBC3_DEBUG_DUMP): if a key has been pressed on
 * the console, print the state of the scheduler and every process.
 */
  register struct proc *rp;
  int q;
  extern unsigned long spurious_count;
#if SBC3_WATCHDOG
  static unsigned long last_outputs;
  static int quiet_ticks;

  if (sbc3_outputs != last_outputs) {
	last_outputs = sbc3_outputs;
	quiet_ticks = 0;
	return;
  }
  if (++quiet_ticks != 5 * HZ) return;
  kprintf("\n--- watchdog: no device output for 5 seconds\n");
  kprintf("DUART channel A: SR %x, input port %x\n",
	io_read(DUART_SRA, DIO_BYTE), io_read(DUART_REG(13), DIO_BYTE));
#else
  if (! (io_read(DUART_SRA, DIO_BYTE) & DUART_SR_RXRDY)) return;
  (void) io_read(DUART_RBA, DIO_BYTE);
#endif

  kprintf("\n--- uptime %d ticks, k_reenter %d, spurious %d, clock actids %x\n",
	get_uptime(), k_reenter, spurious_count, irq_actids[CLOCK_IRQ]);
  kprintf("proc_ptr %s, next_ptr %s, bill_ptr %s, prev_ptr %s\n",
	proc_ptr ? proc_ptr->p_name : "-", next_ptr ? next_ptr->p_name : "-",
	bill_ptr ? bill_ptr->p_name : "-", prev_ptr ? prev_ptr->p_name : "-");
  kprintf("ready:");
  for (q = 0; q < NR_SCHED_QUEUES; q++) {
	if (rdy_head[q] == NIL_PROC) continue;
	kprintf(" [%d]", q);
	for (rp = rdy_head[q]; rp != NIL_PROC; rp = rp->p_nextready)
		kprintf(" %s", rp->p_name);
  }
  kprintf("\n  nr name     flags prio max ticks     pc       sp     sr  to   from\n");
  for (rp = BEG_PROC_ADDR; rp < END_PROC_ADDR; rp++) {
	if (isemptyp(rp)) continue;
	kprintf("%d %s  %x %d %d %d  %x %x %x  %d %d\n", proc_nr(rp), rp->p_name,
		rp->p_rts_flags, rp->p_priority, rp->p_max_priority,
		rp->p_ticks_left, rp->p_reg.pc, rp->p_reg.sp, rp->p_reg.psw,
		rp->p_sendto, rp->p_getfrom);
  }
  kprintf("---\n");
}

/*===========================================================================*
 *				kernel_fault				     *
 *===========================================================================*/
PUBLIC void kernel_fault()
{
/* An exception in the kernel itself (mpx68030.S, in_kernel). Report it and
 * stop: the kernel's state can't be trusted.
 */
  int i;
  unsigned vec = (ex_fmtvec & 0x0FFF) >> 2;

  kprintf("\nKernel fault: vector %d, format %x, PC 0x%x, SR 0x%x",
	vec, ex_fmtvec >> 12, ex_pc, ex_sr);
  if ((ex_fmtvec >> 12) == 0xA || (ex_fmtvec >> 12) == 0xB)
	kprintf(", fault address 0x%x", ex_fault);
  kprintf("\nk_reenter %d, process %d (%s)\n", k_reenter,
	proc_nr(proc_ptr), proc_ptr->p_name);
  for (i = 0; i < 16; i++) {
	kprintf("%s%d 0x%x%s", i < 8 ? "d" : "a", i % 8, ex_regs[i],
		(i % 4) == 3 ? "\n" : "   ");
  }
  sbc3_shutdown(RBT_PANIC);
}

#endif /* (MACHINE == SBC3) */
