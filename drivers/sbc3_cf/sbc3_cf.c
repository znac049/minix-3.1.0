/* This file contains the device dependent part of the driver for the
 * CompactFlash sockets of the Mega-Micros SBC3.
 *
 * The cards are wired as an IDE bus: the master in socket 0, the slave in
 * socket 1. The task register file is decoded by /CS0 at 0xAE0000, one
 * register every two bytes. /CS1 isn't connected on this board revision,
 * so there's no alternate status register and no device control register:
 * no software reset, and no way to turn the card's interrupt off with nIEN.
 * The card's interrupt isn't used either: the driver polls the status
 * register, which also clears any interrupt the card raises. The data
 * register is read and written 16 bits at a time, and the board's wiring
 * puts its bytes in memory in the order they're stored on the card, so
 * sectors go straight to and from the caller's buffer.
 *
 * A card plugged in while the board is running comes up as the slave,
 * whichever socket it's in (it powers up before its CSEL pin connects, and
 * stays that way until the board is reset: there's no software reset to
 * fix it). So a drive whose own position on the bus is empty looks at the
 * other one, as the board's monitor does, unless the other drive has it.
 *
 * Minor devices follow the AT driver: c0d0 is the whole of the card in
 * socket 0, c0d0p0-3 its partitions and c0d0p0s0-3 the subpartitions of a
 * Minix (type 0x81) partition; c0d1... are the card in socket 1. Partition
 * tables are the PC's (MBR), little-endian, as Linux's fdisk writes them.
 *
 * The file contains one entry point:
 *
 *   main:	main entry when the driver is started.
 */

#include "../drivers.h"
#include "../libdriver/driver.h"
#include "../libdriver/drvlib.h"
#include <minix/sysutil.h>
#include <ibm/partition.h>
#include <sys/ioc_disk.h>

/* Task register file. */
#define CF_BASE		0xAE0000L
#define REG_DATA	(CF_BASE + 0)	/* data, 16 bits */
#define REG_ERROR	(CF_BASE + 2)	/* error (read) */
#define REG_FEATURE	(CF_BASE + 2)	/* feature (write) */
#define REG_COUNT	(CF_BASE + 4)	/* sector count */
#define REG_LBA0	(CF_BASE + 6)	/* LBA bits 0-7 */
#define REG_LBA1	(CF_BASE + 8)	/* LBA bits 8-15 */
#define REG_LBA2	(CF_BASE + 10)	/* LBA bits 16-23 */
#define REG_LDH		(CF_BASE + 12)	/* LBA mode, device, LBA bits 24-27 */
#define REG_STATUS	(CF_BASE + 14)	/* status (read) */
#define REG_COMMAND	(CF_BASE + 14)	/* command (write) */

/* Status bits. */
#define ST_BSY		0x80	/* busy */
#define ST_RDY		0x40	/* ready for a command */
#define ST_DWF		0x20	/* write fault */
#define ST_DSC		0x10	/* seek complete */
#define ST_DRQ		0x08	/* data request */
#define ST_ERR		0x01	/* error: see REG_ERROR */

/* LDH: LBA mode, and which device on the bus. */
#define LDH_LBA		0xE0
#define LDH_DEV(d)	((d) ? 0x10 : 0x00)
#define LDH_SEL		(LDH_LBA | LDH_DEV(w_cf->busdev))	/* this drive */

/* Commands. */
#define CMD_READ	0x20	/* read sectors */
#define CMD_WRITE	0x30	/* write sectors */
#define CMD_IDENTIFY	0xEC	/* identify device */
#define CMD_FEATURES	0xEF	/* set features */
#define FEAT_16BIT	0x81	/* 16-bit transfers (not 8) */

/* Identify data, as word numbers. */
#define ID_HEADS	3
#define ID_SECTORS	6
#define ID_MODEL	27	/* 20 words */
#define ID_CAPAB	49
#define ID_CAPAB_LBA	0x0200
#define ID_LBA_SIZE	60	/* 2 words, low word first */

#define MAX_DRIVES	2
#define NR_MINORS	(MAX_DRIVES * DEV_PER_DRIVE)
#define SUB_PER_DRIVE	(NR_PARTITIONS * NR_PARTITIONS)
#define NR_SUBDEVS	(MAX_DRIVES * SUB_PER_DRIVE)

#define MAX_SECS	16	/* sectors per command, so 8 KB */
#define TIMEOUT		(5 * HZ)	/* longest wait on the card, in ticks */
#define POLLS_PER_TICK_CHECK 64	/* status polls between looks at the clock */

/* Per-drive state. */
PRIVATE struct cf {
  int state;			/* see below */
  int open_ct;			/* in-use count */
  int shown;			/* its partitions have been reported */
  int busdev;			/* position on the bus: 0 master, 1 slave */
  unsigned long sectors;	/* size of the card */
  unsigned heads, secspt;	/* its nominal geometry, for DIOCGETP */
  char model[41];		/* what it says it is */
  struct device part[DEV_PER_DRIVE];	/* disk and its partitions */
  struct device subpart[SUB_PER_DRIVE];	/* subpartitions */
} cf[MAX_DRIVES];

#define ST_UNKNOWN	0	/* not looked at yet */
#define ST_PRESENT	1	/* found and identified */
#define ST_ABSENT	2	/* no card, or it didn't answer */

PRIVATE int cf_drive;		/* selected drive */
PRIVATE struct cf *w_cf;	/* and its state */
PRIVATE struct device *w_dv;	/* the device's base and size */
PRIVATE char cf_name_buf[] = "c0d0";

FORWARD _PROTOTYPE( char *cf_name, (void) );
FORWARD _PROTOTYPE( int cf_do_open, (struct driver *dp, message *m_ptr) );
FORWARD _PROTOTYPE( int cf_do_close, (struct driver *dp, message *m_ptr) );
FORWARD _PROTOTYPE( struct device *cf_prepare, (int device) );
FORWARD _PROTOTYPE( int cf_transfer, (int proc_nr, int opcode,
		off_t position, iovec_t *iov, unsigned nr_req) );
FORWARD _PROTOTYPE( void cf_geometry, (struct partition *entry) );
FORWARD _PROTOTYPE( int cf_identify, (void) );
FORWARD _PROTOTYPE( void cf_show_parts, (void) );
FORWARD _PROTOTYPE( int cf_probe, (int busdev) );
FORWARD _PROTOTYPE( int cf_wait, (unsigned mask, unsigned value,
							unsigned *status) );
FORWARD _PROTOTYPE( int cf_command, (unsigned long sector, unsigned count,
							int cmd) );
FORWARD _PROTOTYPE( int cf_rw, (int proc_nr, int opcode,
		unsigned long sector, vir_bytes addr, unsigned count) );
FORWARD _PROTOTYPE( unsigned cf_inb, (long port) );
FORWARD _PROTOTYPE( void cf_outb, (long port, unsigned value) );

/* Entry points to this driver. */
PRIVATE struct driver cf_dtab = {
  cf_name,		/* current device's name */
  cf_do_open,		/* open or mount request, initialize device */
  cf_do_close,		/* release device */
  do_diocntl,		/* get or set a partition's geometry */
  cf_prepare,		/* prepare for I/O on a given minor device */
  cf_transfer,		/* do the I/O */
  nop_cleanup,		/* nothing to clean up */
  cf_geometry,		/* tell the geometry of the disk */
  nop_signal,		/* no cleanup needed on shutdown */
  nop_alarm,		/* ignore leftover alarms */
  nop_cancel,		/* ignore CANCELs */
  nop_select,		/* ignore selects */
  NULL,			/* no other requests */
  NULL			/* no interrupts */
};

/*===========================================================================*
 *				main					     *
 *===========================================================================*/
PUBLIC int main()
{
  driver_task(&cf_dtab);
  return(OK);
}

/*===========================================================================*
 *				cf_name					     *
 *===========================================================================*/
PRIVATE char *cf_name()
{
  cf_name_buf[3] = '0' + cf_drive;
  return cf_name_buf;
}

/*===========================================================================*
 *				cf_prepare				     *
 *===========================================================================*/
PRIVATE struct device *cf_prepare(device)
int device;
{
/* Select the drive and partition a minor device refers to. */
  if (device < NR_MINORS) {			/* d0, d0p[0-3], d1, ... */
	cf_drive = device / DEV_PER_DRIVE;
	w_cf = &cf[cf_drive];
	w_dv = &w_cf->part[device % DEV_PER_DRIVE];
  } else
  if ((unsigned) (device -= MINOR_d0p0s0) < NR_SUBDEVS) {/* d[0-1]p[0-3]s[0-3] */
	cf_drive = device / SUB_PER_DRIVE;
	w_cf = &cf[cf_drive];
	w_dv = &w_cf->subpart[device % SUB_PER_DRIVE];
  } else {
	return(NIL_DEV);
  }
  return(w_dv);
}

/*===========================================================================*
 *				cf_do_open				     *
 *===========================================================================*/
PRIVATE int cf_do_open(dp, m_ptr)
struct driver *dp;
message *m_ptr;
{
/* Device open: look at the card the first time, and read its partition
 * table when nothing on it is in use.
 */
  if (cf_prepare(m_ptr->DEVICE) == NIL_DEV) return(ENXIO);

  if (w_cf->state != ST_PRESENT) {
	if (cf_identify() != OK) {
		w_cf->state = ST_ABSENT;
		return(ENXIO);
	}
	w_cf->state = ST_PRESENT;
  }

  if (w_cf->open_ct++ == 0) {
	partition(&cf_dtab, cf_drive * DEV_PER_DRIVE, P_PRIMARY, 0);
	if (!w_cf->shown) {
		w_cf->shown = 1;
		cf_show_parts();
	}
  }
  return(OK);
}

/*===========================================================================*
 *				cf_show_parts				     *
 *===========================================================================*/
PRIVATE void cf_show_parts()
{
/* Say what partitions are on the card, the first time it's opened: Minix
 * numbers them in order of where they start, which can differ from their
 * order in the table (Linux's numbering).
 */
  static u8_t mbr[SECTOR_SIZE];
  struct device *dv;
  unsigned long base, size, lowsec;
  u8_t *pe;
  int p, i, type, found = 0;

  if (cf_rw(SELF, DEV_GATHER, 0L, (vir_bytes) mbr, 1) != OK) return;
  if (mbr[510] != 0x55 || mbr[511] != 0xAA) {
	printf("%s: no partition table\n", cf_name());
	return;
  }
  for (p = 0; p < NR_PARTITIONS; p++) {
	dv = &w_cf->part[1 + p];
	if (cmp64u(dv->dv_size, 0) == 0) continue;
	base = div64u(dv->dv_base, SECTOR_SIZE);
	size = div64u(dv->dv_size, SECTOR_SIZE);

	/* Its type, from the table entry that starts there. */
	type = 0;
	for (i = 0; i < NR_PARTITIONS; i++) {
		pe = &mbr[PART_TABLE_OFF + i * 16];
		lowsec = pe[8] | (pe[9] << 8) | ((unsigned long) pe[10] << 16)
					| ((unsigned long) pe[11] << 24);
		if (pe[4] != NO_PART && lowsec == base) type = pe[4];
	}
	printf("%sp%d: type %02x, sectors %lu-%lu (%lu MB)\n", cf_name(), p,
		type, base, base + size - 1, size / 2048);
	if (type == 0xEE) {
		printf("%s: the card has a GPT partition table: Minix can only "
			"use an MBR one\n", cf_name());
	}
	found = 1;
  }
  if (!found) printf("%s: no partitions\n", cf_name());
}

/*===========================================================================*
 *				cf_do_close				     *
 *===========================================================================*/
PRIVATE int cf_do_close(dp, m_ptr)
struct driver *dp;
message *m_ptr;
{
  if (cf_prepare(m_ptr->DEVICE) == NIL_DEV) return(ENXIO);
  if (w_cf->open_ct > 0) w_cf->open_ct--;
  return(OK);
}

/*===========================================================================*
 *				cf_identify				     *
 *===========================================================================*/
PRIVATE int cf_identify()
{
/* Find out whether there's a card in the selected drive's socket, and if
 * so how big it is. Leaves w_cf->part[0] covering the whole card.
 */
  u16_t id[256];
  unsigned status;
  int i, other = 1 - cf_drive;

  /* The drive's own position on the bus, or else the other one, if the
   * other drive isn't using it (see above).
   */
  if (!(cf[other].state == ST_PRESENT && cf[other].busdev == cf_drive)
						&& cf_probe(cf_drive)) {
	w_cf->busdev = cf_drive;
  } else
  if (!(cf[other].state == ST_PRESENT && cf[other].busdev == other)
						&& cf_probe(other)) {
	w_cf->busdev = other;
	printf("%s: card is on the bus as the %s (plugged in while running?)\n",
		cf_name(), other ? "slave" : "master");
  } else {
	printf("%s: no card\n", cf_name());
	return(ENXIO);
  }

  /* Wait for it to be ready, then ask for 16-bit transfers: the board's
   * monitor will have done this, but a card plugged in since hasn't.
   */
  if (cf_wait(ST_BSY | ST_RDY, ST_RDY, &status) != OK) return(EIO);
  cf_outb(REG_FEATURE, FEAT_16BIT);
  cf_outb(REG_COMMAND, CMD_FEATURES);
  (void) cf_wait(ST_BSY, 0, &status);	/* an error here doesn't matter */

  cf_outb(REG_COMMAND, CMD_IDENTIFY);
  if (cf_wait(ST_BSY | ST_DRQ, ST_DRQ, &status) != OK) return(EIO);
  if (sys_insw(REG_DATA, SELF, (void *) id, sizeof(id)) != OK) return(EIO);

  /* The words arrive in the card's byte order: little-endian. */
  for (i = 0; i < 256; i++) id[i] = (id[i] >> 8) | (id[i] << 8);

  if (!(id[ID_CAPAB] & ID_CAPAB_LBA)) {
	printf("%s: card doesn't support LBA addressing\n", cf_name());
	return(ENXIO);
  }
  w_cf->sectors = id[ID_LBA_SIZE] | ((unsigned long) id[ID_LBA_SIZE+1] << 16);
  w_cf->heads = id[ID_HEADS];
  w_cf->secspt = id[ID_SECTORS];
  if (w_cf->heads == 0 || w_cf->secspt == 0) {
	w_cf->heads = 16;
	w_cf->secspt = 63;
  }

  /* Model name: two characters a word, the first in the high byte. */
  for (i = 0; i < 20; i++) {
	w_cf->model[2*i] = id[ID_MODEL+i] >> 8;
	w_cf->model[2*i+1] = id[ID_MODEL+i] & 0xFF;
  }
  for (i = 40; i > 0 && (w_cf->model[i-1] == ' ' || w_cf->model[i-1] == 0); i--)
	;
  w_cf->model[i] = 0;

  w_cf->part[0].dv_base = cvu64(0);
  w_cf->part[0].dv_size = mul64u(w_cf->sectors, SECTOR_SIZE);

  printf("%s: %s, %lu sectors (%lu MB)\n", cf_name(), w_cf->model,
	w_cf->sectors, w_cf->sectors / 2048);
  return(OK);
}

/*===========================================================================*
 *				cf_probe				     *
 *===========================================================================*/
PRIVATE int cf_probe(busdev)
int busdev;
{
/* Is there a card at a position on the bus? With no card, nothing drives
 * the bus and the status register gives back whatever was last on it, so
 * put zero there first (in the feature register, which nothing reads
 * back): no card then reads 0x00 or 0xFF.
 */
  unsigned status;

  cf_outb(REG_LDH, LDH_LBA | LDH_DEV(busdev));
  cf_outb(REG_FEATURE, 0);
  status = cf_inb(REG_STATUS);
  return(status != 0x00 && status != 0xFF);
}

/*===========================================================================*
 *				cf_transfer				     *
 *===========================================================================*/
PRIVATE int cf_transfer(proc_nr, opcode, position, iov, nr_req)
int proc_nr;			/* process doing the request */
int opcode;			/* DEV_GATHER or DEV_SCATTER */
off_t position;			/* offset on device to read or write */
iovec_t *iov;			/* pointer to read or write request vector */
unsigned nr_req;		/* length of request vector */
{
  unsigned long sector, dv_sectors;
  unsigned count, n;
  vir_bytes addr;
  int r;

  if (w_cf->state != ST_PRESENT) return(EIO);

  /* Sectors only. */
  if (position & SECTOR_MASK) return(EINVAL);

  sector = (div64u(w_dv->dv_base, SECTOR_SIZE)) + (position >> SECTOR_SHIFT);
  dv_sectors = div64u(w_dv->dv_size, SECTOR_SIZE);
  if ((unsigned long) (position >> SECTOR_SHIFT) >= dv_sectors) return(OK);	/* EOF */
  dv_sectors -= position >> SECTOR_SHIFT;	/* sectors left on the device */

  for ( ; nr_req > 0; nr_req--, iov++) {
	if (iov->iov_size & SECTOR_MASK) return(EINVAL);
	addr = iov->iov_addr;
	count = iov->iov_size >> SECTOR_SHIFT;

	while (count > 0 && dv_sectors > 0) {
		n = count < MAX_SECS ? count : MAX_SECS;
		if (n > dv_sectors) n = dv_sectors;

		if ((r = cf_rw(proc_nr, opcode, sector, addr, n)) != OK) {
			printf("%s: %s of sector %lu failed\n", cf_name(),
				opcode == DEV_SCATTER ? "write" : "read",
				sector);
			return(r);
		}
		sector += n;
		dv_sectors -= n;
		addr += n << SECTOR_SHIFT;
		count -= n;
		iov->iov_addr += n << SECTOR_SHIFT;
		iov->iov_size -= n << SECTOR_SHIFT;
	}
	if (dv_sectors == 0) break;
  }
  return(OK);
}

/*===========================================================================*
 *				cf_rw					     *
 *===========================================================================*/
PRIVATE int cf_rw(proc_nr, opcode, sector, addr, count)
int proc_nr, opcode;
unsigned long sector;
vir_bytes addr;
unsigned count;
{
/* Read or write 'count' sectors (at most 256) at 'addr' in proc_nr. */
  unsigned status;
  int r;

  if ((r = cf_command(sector, count,
			opcode == DEV_SCATTER ? CMD_WRITE : CMD_READ)) != OK)
	return(r);

  while (count > 0) {
	/* The card raises DRQ once for each sector. */
	if ((r = cf_wait(ST_BSY | ST_DRQ, ST_DRQ, &status)) != OK) return(r);

	if (opcode == DEV_SCATTER) {
		r = sys_outsw(REG_DATA, proc_nr, (void *) addr, SECTOR_SIZE);
	} else {
		r = sys_insw(REG_DATA, proc_nr, (void *) addr, SECTOR_SIZE);
	}
	if (r != OK) return(r);
	addr += SECTOR_SIZE;
	count--;
  }

  /* A write isn't done until the card has stored the last sector. */
  if (opcode == DEV_SCATTER) {
	if ((r = cf_wait(ST_BSY, 0, &status)) != OK) return(r);
	if (status & (ST_ERR | ST_DWF)) return(EIO);
  }
  return(OK);
}

/*===========================================================================*
 *				cf_command				     *
 *===========================================================================*/
PRIVATE int cf_command(sector, count, cmd)
unsigned long sector;
unsigned count;
int cmd;
{
/* Send a read or write command for 'count' sectors from 'sector'. */
  unsigned status;
  int r;

  if (sector >= w_cf->sectors || count > w_cf->sectors - sector) return(EIO);

  cf_outb(REG_LDH, LDH_SEL | ((sector >> 24) & 0x0F));
  if ((r = cf_wait(ST_BSY | ST_RDY, ST_RDY, &status)) != OK) return(r);

  cf_outb(REG_COUNT, count & 0xFF);		/* 0 means 256 */
  cf_outb(REG_LBA0, sector & 0xFF);
  cf_outb(REG_LBA1, (sector >> 8) & 0xFF);
  cf_outb(REG_LBA2, (sector >> 16) & 0xFF);
  cf_outb(REG_COMMAND, cmd);
  return(OK);
}

/*===========================================================================*
 *				cf_wait					     *
 *===========================================================================*/
PRIVATE int cf_wait(mask, value, status)
unsigned mask;			/* status bits to look at */
unsigned value;			/* what they must be */
unsigned *status;		/* the status register when done */
{
/* Wait until (status & mask) == value, or the card reports an error, or it
 * takes too long. The card can take 400 ns to show busy after a command,
 * but each status read here is a kernel call, which takes longer than that.
 */
  clock_t start, now;
  unsigned st;
  int n = 0;

  getuptime(&start);
  for (;;) {
	st = cf_inb(REG_STATUS);
	if (!(st & ST_BSY)) {
		if (st & (ST_ERR | ST_DWF)) {
			*status = st;
			printf("%s: status 0x%02x, error 0x%02x\n", cf_name(),
				st, cf_inb(REG_ERROR));
			return(EIO);
		}
		if ((st & mask) == value) {
			*status = st;
			return(OK);
		}
	}
	if (++n == POLLS_PER_TICK_CHECK) {
		n = 0;
		getuptime(&now);
		if (now - start > TIMEOUT) {
			*status = st;
			printf("%s: timeout, status 0x%02x\n", cf_name(), st);
			return(EIO);
		}
	}
  }
}

/*===========================================================================*
 *				cf_geometry				     *
 *===========================================================================*/
PRIVATE void cf_geometry(entry)
struct partition *entry;
{
  entry->cylinders = w_cf->sectors / (w_cf->heads * w_cf->secspt);
  entry->heads = w_cf->heads;
  entry->sectors = w_cf->secspt;
}

/*===========================================================================*
 *				cf_inb, cf_outb				     *
 *===========================================================================*/
PRIVATE unsigned cf_inb(port)
long port;
{
  unsigned long value;
  int s;

  if ((s = sys_inb(port, &value)) != OK) panic(cf_name(), "sys_inb failed", s);
  return(value & 0xFF);
}

PRIVATE void cf_outb(port, value)
long port;
unsigned value;
{
  int s;

  if ((s = sys_outb(port, value)) != OK) panic(cf_name(), "sys_outb failed", s);
}
