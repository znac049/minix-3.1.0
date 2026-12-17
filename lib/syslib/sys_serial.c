#include "syslib.h"

/*===========================================================================*
 *                               sys_serial				     *
 *===========================================================================*/
PUBLIC int sys_serial(op, channel, buf, count)
int op;				/* SER_START, SER_READ ... */
int channel;			/* SER_START: 0 for channel A, 1 for B */
void *buf;			/* SER_READ: where to put the bytes */
long count;			/* SER_READ: how many at most */
{
/* The SBC3's serial line: the kernel's buffer of what it has received
 * (kernel/sbc3rx.c). Returns what SER_READ copied, SER_ERRORS's count of
 * overruns, or a (negative) error.
 */
  message m;
  int r;

  m.SER_OP = op;
  m.SER_CHANNEL = channel;
  m.SER_ADDR = (char *) buf;
  m.SER_COUNT = count;
  r = _taskcall(SYSTASK, SYS_SERIAL, &m);
  if (r != OK) return(r);
  return (int) m.SER_COUNT;
}
