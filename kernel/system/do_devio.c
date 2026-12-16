/* The kernel call implemented in this file:
 *   m_type:	SYS_DEVIO
 *
 * The parameters for this kernel call are:
 *   m2_i3:	DIO_REQUEST	(request input or output)	
 *   m2_i1:	DIO_TYPE	(flag indicating byte, word, or long)
 *   m2_l1:	DIO_PORT	(port to read/ write)	
 *   m2_l2:	DIO_VALUE	(value to write/ return value read)	
 */

#include "../system.h"
#include <minix/devio.h>

#if USE_DEVIO

/*===========================================================================*
 *			        do_devio                                     *
 *===========================================================================*/
PUBLIC int do_devio(m_ptr)
register message *m_ptr;	/* pointer to request message */
{
/* Process a single I/O request for byte, word, and long values. */
#if (CHIP == M68000)
    /* Devices are memory-mapped: the "port" is the register's address. */
    phys_bytes addr = (phys_bytes) m_ptr->DIO_PORT;
    int size = m_ptr->DIO_TYPE == DIO_LONG ? 4 : m_ptr->DIO_TYPE == DIO_WORD ? 2 : 1;

    if (m_ptr->DIO_TYPE != DIO_BYTE && m_ptr->DIO_TYPE != DIO_WORD &&
        m_ptr->DIO_TYPE != DIO_LONG) return(EINVAL);
    if (! io_range_ok(addr, (phys_bytes) size) || (size > 1 && (addr & 1)))
        return(EPERM);
    if (m_ptr->DIO_REQUEST == DIO_INPUT) {
        m_ptr->DIO_VALUE = io_read(addr, m_ptr->DIO_TYPE);
    } else if (addr == DUART_IMR && m_ptr->DIO_TYPE == DIO_BYTE) {
        duart_set_imr((unsigned) m_ptr->DIO_VALUE);	/* the kernel's to set */
    } else {
        io_write(addr, m_ptr->DIO_TYPE, (unsigned) m_ptr->DIO_VALUE);
#if SBC3_WATCHDOG
        sbc3_outputs++;
#endif
    }
    return(OK);
#else
    if (m_ptr->DIO_REQUEST == DIO_INPUT) { 
      switch (m_ptr->DIO_TYPE) {
        case DIO_BYTE: m_ptr->DIO_VALUE = inb(m_ptr->DIO_PORT); break; 
        case DIO_WORD: m_ptr->DIO_VALUE = inw(m_ptr->DIO_PORT); break; 
        case DIO_LONG: m_ptr->DIO_VALUE = inl(m_ptr->DIO_PORT); break; 
    	default: return(EINVAL);
      } 
    } else { 
      switch (m_ptr->DIO_TYPE) {
        case DIO_BYTE: outb(m_ptr->DIO_PORT, m_ptr->DIO_VALUE); break;  
        case DIO_WORD: outw(m_ptr->DIO_PORT, m_ptr->DIO_VALUE); break;  
        case DIO_LONG: outl(m_ptr->DIO_PORT, m_ptr->DIO_VALUE); break;  
    	default: return(EINVAL);
      } 
    }
    return(OK);
#endif /* CHIP == M68000 */
}

#endif /* USE_DEVIO */
