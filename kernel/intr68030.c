/* This file contains routines for handling interrupts on the SBC3 (68030).
 * It plays the part of i8259.c and the interrupt parts of klib386.s.
 *
 * The SBC3 has no interrupt controller with mask bits: each device drives
 * an IPL level until it is serviced, and supplies its own vector during
 * the acknowledge cycle (sbc3hw.h lists them). So an interrupt line can only
 * be masked at the device itself, by the mask function registered for its
 * IRQ (irq_mask[]). A line still active after its handlers have run (a
 * user-space driver hasn't serviced it yet) must be masked, or the device
 * would interrupt again at once.
 *
 * The entry points are:
 *   intr_init:		initialize the interrupt lines
 *   irq_dispatch:	called from mpx68030.S for each interrupt
 *   duart_poll:	called from mpx68030.S on each return to a process
 *   put_irq_handler:	register an interrupt handler
 *   rm_irq_handler:	deregister an interrupt handler
 *   intr_handle:	handle a hardware interrupt
 *   enable_irq:	enable an interrupt line
 *   disable_irq:	disable an interrupt line
 */

#include "kernel.h"
#include "proc.h"

#if (CHIP == M68000)

FORWARD _PROTOTYPE( void clock_mask, (int masked) );
FORWARD _PROTOTYPE( void duart_mask, (int masked) );
FORWARD _PROTOTYPE( void mask_irq, (int irq, int masked) );

/* Mask functions, by IRQ. NULL for lines that can't be masked (yet). */
PRIVATE void (*irq_mask[NR_IRQ_VECTORS])(int masked) = {
  clock_mask,				/* CLOCK_IRQ: PI/T timer */
  duart_mask,				/* DUART_IRQ: 68681 */
};

/* The 68681's interrupt mask register, as its driver last set it. The
 * register itself holds this while the IRQ is enabled, and 0 while it is
 * masked. (Its driver writes it with sys_outb(); see do_devio.) Except the
 * serial line's receive interrupt, while the kernel receives for it
 * (sbc3rx.c): that's on whenever sbc3rx_imr() says, masked or not.
 */
PRIVATE unsigned duart_imr;

PRIVATE unsigned irq_masked;		/* bit per IRQ: masked at the device */
PRIVATE unsigned unmaskable_warned;	/* warned about lines we can't mask */

/*===========================================================================*
 *				intr_init				     *
 *===========================================================================*/
PUBLIC void intr_init(mine)
int mine;
{
/* Mask every interrupt source we know about. The handlers are installed in
 * the vector table by prot_init(). 'mine' is ignored: there's no other
 * owner to hand the interrupts back to.
 */
  int irq;

  for (irq = 0; irq < NR_IRQ_VECTORS; irq++) mask_irq(irq, TRUE);
}

/*===========================================================================*
 *				irq_dispatch				     *
 *===========================================================================*/
PUBLIC void irq_dispatch(vec_nr)
unsigned vec_nr;
{
/* An interrupt arrived through vector 'vec_nr'. Call its handlers, and mask
 * the line if any of them hasn't finished with it.
 */
  int irq;

  if (vec_nr >= IRQ_VECTOR_BASE && vec_nr < IRQ_VECTOR_BASE + 8) {
	irq = vec_nr - IRQ_VECTOR_BASE;
  } else if (vec_nr > AUTOVEC_VECTOR(0) && vec_nr <= AUTOVEC_VECTOR(7)) {
	irq = AUTOVEC_IRQ(vec_nr - AUTOVEC_VECTOR(0));
  } else {
	kprintf("interrupt through unexpected vector %d\n", vec_nr);
	return;
  }

  if (irq == DUART_IRQ && sbc3rx_owned()) {
	/* The serial line's received bytes are ours (sbc3rx.c). Wake TTY
	 * for them, or for anything else it asked for; not while it has
	 * the IRQ masked (it collects again when it enables it), or before
	 * it has a handler.
	 */
	int took = sbc3rx_service();

	if ((irq_masked & (1 << DUART_IRQ)) || irq_handlers[irq] == NULL)
		return;
	if (!took && !(io_read(DUART_ISR, DIO_BYTE) & duart_imr
						& ~sbc3rx_owned())) return;
  }

  if (irq_handlers[irq] == NULL) {
	kprintf("unexpected interrupt, IRQ %d: masking it\n", irq);
	mask_irq(irq, TRUE);
	return;
  }

  intr_handle(irq_handlers[irq]);
  if (irq_actids[irq] != 0) mask_irq(irq, TRUE);

  /* Waking a driver is the long part (the notification, scheduling): on
   * the serial line's first byte, about as long as the DUART's FIFO lasts
   * at 230400. Empty it again now, before restart does once more.
   */
  if (irq == DUART_IRQ) (void) sbc3rx_service();
}

/*===========================================================================*
 *				duart_poll				     *
 *===========================================================================*/
PUBLIC void duart_poll()
{
/* The kernel is about to return to a process: take what the serial line
 * has received since the kernel was entered, as its interrupt couldn't be
 * taken meanwhile. If that was something, and TTY is waiting for the DUART
 * (the IRQ isn't masked), wake it as the interrupt would have; otherwise
 * TTY collects it when it enables the IRQ again.
 */
  if (!sbc3rx_owned() || !sbc3rx_service()) return;
  if ((irq_masked & (1 << DUART_IRQ)) || irq_handlers[DUART_IRQ] == NULL)
	return;
  intr_handle(irq_handlers[DUART_IRQ]);
  if (irq_actids[DUART_IRQ] != 0) mask_irq(DUART_IRQ, TRUE);
}

/*===========================================================================*
 *				put_irq_handler				     *
 *===========================================================================*/
PUBLIC void put_irq_handler(hook, irq, handler)
irq_hook_t *hook;
int irq;
irq_handler_t handler;
{
/* Register an interrupt handler. */
  int id;
  irq_hook_t **line;

  if (irq < 0 || irq >= NR_IRQ_VECTORS)
      panic("invalid call to put_irq_handler", irq);

  line = &irq_handlers[irq];
  id = 1;
  while (*line != NULL) {
      if (hook == *line) return;	/* extra initialization */
      line = &(*line)->next;
      id <<= 1;
  }
  if (id == 0) panic("Too many handlers for irq", irq);

  hook->next = NULL;
  hook->handler = handler;
  hook->irq = irq;
  hook->id = id;
  *line = hook;

  irq_use |= 1 << irq;
}

/*===========================================================================*
 *				rm_irq_handler				     *
 *===========================================================================*/
PUBLIC void rm_irq_handler(hook)
irq_hook_t *hook;
{
/* Unregister an interrupt handler. */
  int irq = hook->irq;
  int id = hook->id;
  irq_hook_t **line;

  if (irq < 0 || irq >= NR_IRQ_VECTORS)
      panic("invalid call to rm_irq_handler", irq);

  line = &irq_handlers[irq];
  while (*line != NULL) {
      if ((*line)->id == id) {
          (*line) = (*line)->next;
          if (! irq_handlers[irq]) irq_use &= ~(1 << irq);
          return;
      }
      line = &(*line)->next;
  }
  /* When the handler is not found, normally return here. */
}

/*===========================================================================*
 *				intr_handle				     *
 *===========================================================================*/
PUBLIC void intr_handle(hook)
irq_hook_t *hook;
{
/* Call the interrupt handlers for an interrupt with the given hook list. */

  while (hook != NULL) {
      /* For each handler in the list, mark it active by setting its ID bit,
       * call the function, and unmark it if the function returns true.
       */
      irq_actids[hook->irq] |= hook->id;
      if ((*hook->handler)(hook)) irq_actids[hook->irq] &= ~hook->id;
      hook = hook->next;
  }
}

/*===========================================================================*
 *				enable_irq				     *
 *===========================================================================*/
PUBLIC void enable_irq(hook)
irq_hook_t *hook;
{
/* Enable an interrupt line once no handler is still busy with it. */
  unsigned sr = intr_save();

  if ((irq_actids[hook->irq] &= ~hook->id) == 0) mask_irq(hook->irq, FALSE);
  intr_restore(sr);
}

/*===========================================================================*
 *				disable_irq				     *
 *===========================================================================*/
PUBLIC int disable_irq(hook)
irq_hook_t *hook;
{
/* Disable an interrupt line. Returns true iff it wasn't already disabled. */
  unsigned sr = intr_save();
  int was_enabled;

  irq_actids[hook->irq] |= hook->id;
  was_enabled = ! (irq_masked & (1 << hook->irq));
  if (was_enabled) mask_irq(hook->irq, TRUE);
  intr_restore(sr);
  return(was_enabled);
}

/*===========================================================================*
 *				mask_irq				     *
 *===========================================================================*/
PRIVATE void mask_irq(irq, masked)
int irq;
int masked;
{
  if (masked) irq_masked |= 1 << irq;
  else irq_masked &= ~(1 << irq);

  if (irq_mask[irq] != NULL) {
	(*irq_mask[irq])(masked);
  } else if (masked && irq_handlers[irq] != NULL &&
		! (unmaskable_warned & (1 << irq))) {
	unmaskable_warned |= 1 << irq;
	kprintf("IRQ %d has no mask function: it can't be disabled\n", irq);
  }
}

/*===========================================================================*
 *				duart_mask, duart_set_imr		     *
 *===========================================================================*/
PRIVATE void duart_mask(masked)
int masked;
{
/* The DUART: its interrupt mask register enables or disables everything,
 * but the kernel's own receive interrupt (sbc3rx.c).
 */
  unsigned imr = sbc3rx_imr();

  if (!masked) imr |= duart_imr & ~sbc3rx_owned();
  io_write(DUART_IMR, DIO_BYTE, imr);
}

PUBLIC void duart_set_imr(value)
unsigned value;
{
/* The DUART's driver has written its interrupt mask register: remember the
 * value, and only let it through if the IRQ is enabled.
 */
  unsigned sr = intr_save();

  duart_imr = value & 0xFF;
  duart_mask((irq_masked & (1 << DUART_IRQ)) != 0);
  intr_restore(sr);
}

PUBLIC void duart_update_imr()
{
/* sbc3rx.c's interrupt bit has changed: write the mask again. */
  unsigned sr = intr_save();

  duart_mask((irq_masked & (1 << DUART_IRQ)) != 0);
  intr_restore(sr);
}

/*===========================================================================*
 *				clock_mask				     *
 *===========================================================================*/
PRIVATE void clock_mask(masked)
int masked;
{
/* The clock: stop or start the PI/T timer. */
  if (masked) sbc3_clock_stop();
  else io_write(PIT_TCR, DIO_BYTE, PIT_TCR_RUN);
}

#endif /* (CHIP == M68000) */
