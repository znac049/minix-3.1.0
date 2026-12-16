/* nodriver.c - fills the boot image's "driver" slot (DRVR_PROC_NR), where
 * the PC has its disk driver, until the SBC3 has a CF driver. Answers
 * every request with ENXIO.
 */
#define _MINIX		1
#define _POSIX_SOURCE	1
#define _SYSTEM		1	/* OK and the negative error codes */
#include <minix/config.h>
#include <ansi.h>
#include <sys/types.h>
#include <minix/const.h>
#include <minix/type.h>
#include <minix/ipc.h>
#include <minix/com.h>
#include <minix/callnr.h>
#include <errno.h>

int main(void)
{
  message m;

  for (;;) {
	if (receive(ANY, &m) != OK) continue;
	if (m.m_type & NOTIFY_MESSAGE) continue;
	m.REP_PROC_NR = m.PROC_NR;
	m.REP_STATUS = ENXIO;
	m.m_type = TASK_REPLY;
	send(m.m_source, &m);
  }
}
