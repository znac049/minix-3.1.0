/* Description of entry in partition table.  */
#ifndef _PARTITION_H
#define _PARTITION_H

struct part_entry {
  unsigned char bootind;	/* boot indicator 0/ACTIVE_FLAG	 */
  unsigned char start_head;	/* head value for first sector	 */
  unsigned char start_sec;	/* sector value + cyl bits for first sector */
  unsigned char start_cyl;	/* track value for first sector	 */
  unsigned char sysind;		/* system indicator		 */
  unsigned char last_head;	/* head value for last sector	 */
  unsigned char last_sec;	/* sector value + cyl bits for last sector */
  unsigned char last_cyl;	/* track value for last sector	 */
  unsigned long lowsec;		/* logical first sector		 */
  unsigned long size;		/* size of partition in sectors	 */
};

#define ACTIVE_FLAG	0x80	/* value for active in bootind field (hd0) */
#define NR_PARTITIONS	4	/* number of entries in partition table */
#define	PART_TABLE_OFF	0x1BE	/* offset of partition table in boot sector */

/* Partition tables are the PC's, so their sector numbers are stored
 * little-endian. On a big-endian machine (the SBC3's 68030), swap the two
 * numbers of each entry after reading a table, and before writing one.
 */
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define PART_LE16(v)	((unsigned short) ((((v) >> 8) & 0xFF) | (((v) & 0xFF) << 8)))
#define PART_LE32(v)	((((v) >> 24) & 0xFFUL) | (((v) >> 8) & 0xFF00UL) | \
			 (((v) << 8) & 0xFF0000UL) | (((v) << 24) & 0xFF000000UL))
#define part_byteswap(t, n) \
	do { int i_; for (i_ = 0; i_ < (n); i_++) { \
		(t)[i_].lowsec = PART_LE32((t)[i_].lowsec); \
		(t)[i_].size = PART_LE32((t)[i_].size); } } while (0)
#else
#define PART_LE16(v)	(v)
#define PART_LE32(v)	(v)
#define part_byteswap(t, n)	((void) 0)
#endif

/* Partition types. */
#define NO_PART		0x00	/* unused entry */
#define MINIX_PART	0x81	/* Minix partition type */

#endif /* _PARTITION_H */
