/*
 * mkfs68 - make a Minix V3 file system image for the SBC3, on the build
 * host, from a list of what goes in it.
 *
 *   mkfs68 [-b block-size] [-i inodes] image size-kb protofile
 *
 * 3.1.0's FS reads V3 file systems only in the CPU's own byte order, so
 * for the 68030 everything is written big-endian, whatever the host.
 * The layout is mkfs's: boot block, super block at byte 1024, inode bit
 * map from block 2, zone bit map, inodes, then data; one block per zone.
 *
 * The protofile has one entry per line (# starts a comment):
 *   d <path> <mode>                      directory
 *   f <path> <mode> <host file>          regular file
 *   c <path> <mode> <major> <minor>      character special
 *   b <path> <mode> <major> <minor>      block special
 *   l <path> <existing path>             hard link
 * Modes are octal permission bits; owner and group are 0. Parent
 * directories must come first. The root directory is made automatically.
 *
 * -L writes the same file system little-endian instead, for checking it
 * on a PC host with fsck.minix (util-linux); the SBC3 can't use it.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define SUPER_V3	0x4D5A
#define SUPER_OFFSET	1024
#define START_BLOCK	2
#define ROOT_INODE	1
#define INODE_SIZE	64		/* V2 disk inode */
#define NR_DZONES	7		/* direct zones in an inode */
#define NR_TZONES	10
#define DIRENT_SIZE	64		/* V3: 4-byte inode, 60-byte name */
#define NAME_MAX_V3	60

#define I_REGULAR	0100000
#define I_DIRECTORY	0040000
#define I_CHAR		0020000
#define I_BLOCK		0060000

typedef struct {
	uint16_t mode, nlinks;
	uint32_t size;
	uint32_t zone[NR_TZONES];
	int used;
} inode_t;

static uint8_t *disk;
static uint32_t block_size = 4096, nblocks, ninodes, imap_blocks, zmap_blocks;
static uint32_t inode_blocks, first_data, next_zone;
static inode_t *inodes;
static uint32_t next_inode = ROOT_INODE;
static time_t now;

static void die(const char *msg, const char *arg) {
	fprintf(stderr, "mkfs68: %s%s%s\n", msg, arg ? ": " : "", arg ? arg : "");
	exit(1);
}

static int little;			/* -L: little-endian, for testing only */

static void put16(uint8_t *p, uint32_t v) {
	if (little) { p[0] = v; p[1] = v >> 8; } else { p[0] = v >> 8; p[1] = v; }
}
static void put32(uint8_t *p, uint32_t v) {
	if (little) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
	else { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
}
static uint32_t get16(const uint8_t *p) {
	return little ? p[0] | (p[1] << 8) : (p[0] << 8) | p[1];
}
static uint32_t get32(const uint8_t *p) {
	return little ? p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24)
		      : ((uint32_t)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}

static uint8_t *block(uint32_t b) {
	if (b >= nblocks) die("block out of range", NULL);
	return disk + (size_t)b * block_size;
}

/* Bit maps are arrays of big-endian 16-bit words; bit n is (1 << n%16) in
 * word n/16. */
static void set_bit(uint32_t start, uint32_t n) {
	uint8_t *w = block(start + n / (block_size * 8)) + ((n % (block_size * 8)) / 16) * 2;
	put16(w, get16(w) | (1 << (n % 16)));
}

static uint32_t alloc_zone(void) {
	uint32_t z;

	if (next_zone >= nblocks) die("file system full", NULL);
	z = next_zone++;
	set_bit(START_BLOCK + imap_blocks, z - (first_data - 1));
	memset(block(z), 0, block_size);
	return z;
}

static uint32_t alloc_inode(uint16_t mode) {
	uint32_t i;

	if (next_inode > ninodes) die("out of inodes", NULL);
	i = next_inode++;
	set_bit(START_BLOCK, i);
	inodes[i].mode = mode;
	inodes[i].nlinks = 0;
	inodes[i].used = 1;
	return i;
}

/* The block holding byte 'pos' of inode i's data, allocated if need be. */
static uint8_t *file_block(uint32_t i, uint32_t pos) {
	uint32_t n = pos / block_size, per = block_size / 4;
	inode_t *ip = &inodes[i];
	uint8_t *ind;

	if (n < NR_DZONES) {
		if (ip->zone[n] == 0) ip->zone[n] = alloc_zone();
		return block(ip->zone[n]);
	}
	n -= NR_DZONES;
	if (n < per) {
		if (ip->zone[NR_DZONES] == 0) ip->zone[NR_DZONES] = alloc_zone();
		ind = block(ip->zone[NR_DZONES]) + n * 4;
	} else {
		uint8_t *dbl;
		n -= per;
		if (n >= per * per) die("file too big", NULL);
		if (ip->zone[NR_DZONES + 1] == 0) ip->zone[NR_DZONES + 1] = alloc_zone();
		dbl = block(ip->zone[NR_DZONES + 1]) + (n / per) * 4;
		if (get32(dbl) == 0) put32(dbl, alloc_zone());
		ind = block(get32(dbl)) + (n % per) * 4;
	}
	if (get32(ind) == 0) put32(ind, alloc_zone());
	return block(get32(ind));
}

static void append(uint32_t i, const void *data, uint32_t len) {
	const uint8_t *p = data;

	while (len > 0) {
		uint32_t off = inodes[i].size % block_size;
		uint32_t n = block_size - off;

		if (n > len) n = len;
		memcpy(file_block(i, inodes[i].size) + off, p, n);
		inodes[i].size += n;
		p += n;
		len -= n;
	}
}

static void add_entry(uint32_t dir, const char *name, uint32_t ino) {
	uint8_t ent[DIRENT_SIZE];

	if (strlen(name) > NAME_MAX_V3) die("name too long", name);
	memset(ent, 0, sizeof(ent));
	put32(ent, ino);
	memcpy(ent + 4, name, strlen(name));
	append(dir, ent, sizeof(ent));
	inodes[ino].nlinks++;
}

/* Find 'name' in directory 'dir'; 0 if absent. */
static uint32_t lookup(uint32_t dir, const char *name) {
	uint32_t pos;

	for (pos = 0; pos < inodes[dir].size; pos += DIRENT_SIZE) {
		uint8_t *e = file_block(dir, pos) + pos % block_size;
		if (get32(e) != 0 && strncmp((char *)e + 4, name, NAME_MAX_V3) == 0)
			return get32(e);
	}
	return 0;
}

/* Resolve the parent of 'path'; *base gets the last component. */
static uint32_t parent(char *path, char **base) {
	uint32_t dir = ROOT_INODE;
	char *p = path, *slash;

	if (*p != '/') die("paths must be absolute", path);
	for (;;) {
		while (*p == '/') p++;
		slash = strchr(p, '/');
		if (slash == NULL) { *base = p; return dir; }
		*slash = 0;
		dir = lookup(dir, p);
		*slash = '/';
		if (dir == 0 || (inodes[dir].mode & 0170000) != I_DIRECTORY)
			die("no such directory for", path);
		p = slash + 1;
	}
}

static uint32_t make_dir(uint32_t par, uint16_t perm) {
	uint32_t d = alloc_inode(I_DIRECTORY | perm);

	add_entry(d, ".", d);
	add_entry(d, "..", par);
	return d;
}

static void write_inodes(void) {
	uint32_t i, per = block_size / INODE_SIZE;

	for (i = 1; i <= ninodes; i++) {
		inode_t *ip = &inodes[i];
		uint8_t *p;
		int z;

		if (!ip->used) continue;
		p = block(START_BLOCK + imap_blocks + zmap_blocks + (i - 1) / per)
		    + ((i - 1) % per) * INODE_SIZE;
		put16(p + 0, ip->mode);
		put16(p + 2, ip->nlinks);
		put16(p + 4, 0);		/* uid */
		put16(p + 6, 0);		/* gid */
		put32(p + 8, ip->size);
		put32(p + 12, now);		/* atime */
		put32(p + 16, now);		/* mtime */
		put32(p + 20, now);		/* ctime */
		for (z = 0; z < NR_TZONES; z++) put32(p + 24 + 4 * z, ip->zone[z]);
	}
}

int main(int argc, char *argv[]) {
	uint32_t size_kb, i, per_block_bits;
	FILE *proto, *out;
	char line[1024];
	int c, lineno = 0;

	now = time(NULL);
	ninodes = 0;
	while ((c = getopt(argc, argv, "b:i:L")) != -1) {
		switch (c) {
		case 'L': little = 1; break;
		case 'b': block_size = strtoul(optarg, NULL, 0); break;
		case 'i': ninodes = strtoul(optarg, NULL, 0); break;
		default: goto usage;
		}
	}
	if (argc - optind != 3) {
	usage:
		fprintf(stderr, "usage: mkfs68 [-b block-size] [-i inodes] image size-kb protofile\n");
		return 1;
	}
	if (block_size < 1024 || block_size % 1024 || block_size > 32768)
		die("block size must be a multiple of 1024", NULL);

	size_kb = strtoul(argv[optind + 1], NULL, 0);
	nblocks = (size_kb * 1024) / block_size;
	if (ninodes == 0) ninodes = (size_kb / 4 + 7) & ~7U;
	per_block_bits = block_size * 8;
	imap_blocks = (ninodes + 1 + per_block_bits - 1) / per_block_bits;
	inode_blocks = (ninodes * INODE_SIZE + block_size - 1) / block_size;
	/* The zone map covers the zones after it; one more block than needed
	 * is harmless */
	zmap_blocks = (nblocks + per_block_bits - 1) / per_block_bits;
	first_data = START_BLOCK + imap_blocks + zmap_blocks + inode_blocks;
	if (first_data >= nblocks) die("image too small", NULL);
	next_zone = first_data;

	disk = calloc(nblocks, block_size);
	inodes = calloc(ninodes + 1, sizeof(inode_t));
	if (!disk || !inodes) die("out of memory", NULL);

	/* Bit 0 of each map is reserved; so are the bits past the end */
	set_bit(START_BLOCK, 0);
	set_bit(START_BLOCK + imap_blocks, 0);
	for (i = ninodes + 1; i < imap_blocks * per_block_bits; i++) set_bit(START_BLOCK, i);
	for (i = nblocks - (first_data - 1); i < zmap_blocks * per_block_bits; i++)
		set_bit(START_BLOCK + imap_blocks, i);

	/* The root directory */
	make_dir(ROOT_INODE, 0755);	/* "." and ".." both: 2 links */

	proto = fopen(argv[optind + 2], "r");
	if (!proto) die("can't open", argv[optind + 2]);
	while (fgets(line, sizeof(line), proto)) {
		char type[8], path[512], arg1[512], arg2[512], arg3[64], *base;
		unsigned mode, major, minor;
		uint32_t dir, ino;
		int n;

		lineno++;
		if (line[0] == '#' || strspn(line, " \t\r\n") == strlen(line)) continue;
		n = sscanf(line, "%7s %511s %511s %511s %63s", type, path, arg1, arg2, arg3);
		if (n < 3) { fprintf(stderr, "line %d: ", lineno); die("bad entry", line); }
		dir = parent(path, &base);
		if (lookup(dir, base)) { fprintf(stderr, "line %d: ", lineno); die("exists already", path); }

		switch (type[0]) {
		case 'd':
			sscanf(arg1, "%o", &mode);
			ino = make_dir(dir, mode & 07777);
			add_entry(dir, base, ino);	/* (make_dir counted "..") */
			break;
		case 'f': {
			FILE *in;
			char buf[8192];
			size_t got;

			if (n < 4) die("no host file for", path);
			sscanf(arg1, "%o", &mode);
			ino = alloc_inode(I_REGULAR | (mode & 07777));
			in = fopen(arg2, "rb");
			if (!in) die("can't open", arg2);
			while ((got = fread(buf, 1, sizeof(buf), in)) > 0) append(ino, buf, got);
			fclose(in);
			add_entry(dir, base, ino);
			break;
		}
		case 'c':
		case 'b':
			if (n < 5) die("no device numbers for", path);
			sscanf(arg1, "%o", &mode);
			major = strtoul(arg2, NULL, 0);
			minor = strtoul(arg3, NULL, 0);
			ino = alloc_inode((type[0] == 'c' ? I_CHAR : I_BLOCK) | (mode & 07777));
			inodes[ino].zone[0] = (major << 8) | minor;
			add_entry(dir, base, ino);
			break;
		case 'l': {
			char *tbase;
			uint32_t tdir = parent(arg1, &tbase);

			ino = lookup(tdir, tbase);
			if (ino == 0) die("link target not found", arg1);
			add_entry(dir, base, ino);
			break;
		}
		default:
			fprintf(stderr, "line %d: ", lineno);
			die("unknown entry type", type);
		}
	}
	fclose(proto);

	write_inodes();

	/* The super block */
	{
		uint8_t *sb = disk + SUPER_OFFSET;
		put32(sb + 0, ninodes);
		put16(sb + 4, 0);			/* s_nzones: V1 only */
		put16(sb + 6, imap_blocks);
		put16(sb + 8, zmap_blocks);
		put16(sb + 10, first_data);
		put16(sb + 12, 0);			/* log2 blocks/zone */
		put16(sb + 14, 0);
		put32(sb + 16, 0x7FFFFFFF);		/* max file size */
		put32(sb + 20, nblocks);		/* s_zones */
		put16(sb + 24, SUPER_V3);
		put16(sb + 26, 0);
		put16(sb + 28, block_size);
		sb[30] = 0;				/* disk version */
	}

	out = fopen(argv[optind], "wb");
	if (!out || fwrite(disk, block_size, nblocks, out) != nblocks || fclose(out))
		die("can't write", argv[optind]);

	printf("%s: %u blocks of %u, %u inodes (%u used), %u data blocks used of %u\n",
	       argv[optind], nblocks, block_size, ninodes, next_inode - 1,
	       next_zone - first_data, nblocks - first_data);
	return 0;
}
