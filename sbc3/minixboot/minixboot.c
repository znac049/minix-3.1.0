/*
 * minixboot [<image>] [name=value ...]
 *
 * Boots Minix on the SBC3 from Mega-DOS. Plays the part of 3.1.0's boot
 * monitor (boot/bootimage.c): loads a boot image made by mkimage
 * (installboot -image format: the kernel, then the servers, drivers and
 * init), lays the modules out from SBC3_KERNEL_BASE up, gives the kernel
 * a copy of each module's a.out header with a_syms set to its load
 * address, and the boot parameters, then starts the kernel. sbc3boot.h has
 * the memory layout and the register contract; sbc3layout.h the placement
 * rules, shared with the host tool imginfo.
 *
 * Built on the same pattern as the NetBSD loader (src/diskimages/src/netbsd):
 * everything is staged in one block from the monitor's heap, and a
 * trampoline copied up there with its own stack turns the MMU, caches and
 * interrupts off, copies the block down to $800 and jumps to the kernel.
 *
 * Boot parameters: minixboot supplies
 *   memory=0:<bank 0 size>[,10000000:<bank 1 size>]
 *     (from 0: the kernel's tasks own everything below the end of the
 *     kernel, and PM takes the kernel and each module out of the first chunk)
 *   processor=68030  board=sbc3  image=<image path>
 *   cpuclock=<kHz>       (if the monitor can report it)
 *   boottime=<seconds since 1970>  (from the monitor's RTC, if it has one)
 *   ikbd=0|1   whether the monitor found the keyboard controller on SER2
 *              (BIOS_KEYS fails with ENODEV if it didn't)
 *   acrtc=0|1  whether it found the ACRTC-3 video card (it makes //con if
 *              it did)
 * and if the image ends with a root file system image (mkimage's img:),
 *   rootdev=260  ramimagedev=260  ramsize=0   (/dev/boot: major 1, minor 4)
 * and for FS, which maps the boot image's driver process (the CF driver)
 * to a controller,
 *   label=cf  controller=c0
 * Each name=value on the command line is added, or replaces the default of
 * the same name. rootdev can be given as a device name, as Minix's boot
 * monitor allows: c0d0p0 (or c0d0, c0d0p0s0; d0 is socket 0, d1 socket 1),
 * ram or boot. An image without a root file system needs one, e.g.
 *   minixboot /cf0a/boot/minixcf.img rootdev=c0d0p1
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <stddef.h>
#include <fcntl.h>
#include <unistd.h>

#include <bios.h>

#include "sbc3layout.h"

#define NUM_BANKS       2
#define BOOT_STACK      1024            // trampoline's stack
#define MAX_PARAMS      32
#define DEFAULT_IMAGE   "/cf0a/boot/minix.img"

#define ALIGN4(x)       (((x) + 3) & ~3UL)

typedef struct {
    char            name[SBC3_IM_NAME_MAX + 1];
    sbc3_exec_t     hdr;
    sbc3_place_t    place;
    off_t           text_offset;        // where the segments are in the file
    off_t           data_offset;
} module_t;

typedef struct {
    uint32_t base;
    uint32_t size;                      // 0 if missing (or failed its test)
} ram_bank_t;

typedef struct {
    const char *name;
    size_t      name_len;
    const char *value;                  // points into a "name=value" string
} param_t;


#define CF_REG(n)       (*(volatile uint8_t *)(0xAE0000 + 2 * (n)))
#define CF_FEATURE      CF_REG(1)
#define CF_DRIVE_HEAD   CF_REG(6)
#define CF_COMMAND      CF_REG(7)
#define CF_STATUS       CF_REG(7)
#define CF_ST_BUSY      0x80
#define CF_ST_ERROR     0x01
#define CF_CMD_SET_FEATURES     0xEF
#define CF_FEATURE_16BIT        0x81    /* disable 8-bit data transfers */


// From boot.asm - treated as bytes to copy, never called in place
extern const uint8_t boot_trampoline[];
extern const uint8_t boot_trampoline_end[];

// End of this program (from the link script)
extern uint8_t _bss_end[];

typedef void (*trampoline_t)(uint32_t len, uint32_t psize, uint32_t nmods, const void *src,
                             void *dest, void *entry, void *new_sp);

static module_t modules[SBC3_AOUT_MAX];
static param_t params[MAX_PARAMS];
static int num_params;


static int cf_wait_not_busy(void) {
    for (long i = 0; i < 1000000; i++) {
        if (!(CF_STATUS & CF_ST_BUSY)) {
            return OK;
        }
    }

    return NOT_OK;
}

/*
 * Minix's disk driver will read the data register 16 bits at a time, so
 * make sure the card is in 16-bit mode, whatever the monitor left it in.
 */
static void cf_restore_16bit(void) {
    CF_DRIVE_HEAD = 0xE0;               /* select the master */
    if (cf_wait_not_busy() != OK) {
        printf("CF: card busy, not switching back to 16-bit mode\n");
        return;
    }
    CF_FEATURE = CF_FEATURE_16BIT;
    CF_COMMAND = CF_CMD_SET_FEATURES;
    for (int i = 0; i < 5; i++) {       /* BSY can take 400 ns to appear */
        (void)CF_STATUS;
    }
    if (cf_wait_not_busy() != OK || (CF_STATUS & CF_ST_ERROR)) {
        printf("CF: couldn't switch the card back to 16-bit mode (status $%02x)\n",
            CF_STATUS);
    }
}

static int read_fully(int fd, uint8_t *dest, uint32_t num_bytes) {
    while (num_bytes > 0) {
        int got = read(fd, dest, num_bytes);

        if (got <= 0) {
            if (got == 0) {
                errno = EIO;            // file shorter than its headers say
            }

            return NOT_OK;
        }

        dest += got;
        num_bytes -= got;
    }

    return OK;
}

static int read_at(int fd, off_t offset, void *dest, uint32_t num_bytes) {
    if (lseek(fd, offset, SEEK_SET) != offset) {
        return NOT_OK;
    }

    return read_fully(fd, (uint8_t *)dest, num_bytes);
}

/*
 * Add a "name=value" parameter, replacing one of the same name. The string
 * isn't copied, so it must outlive the boot (argv's and literals do).
 */
static int set_param(const char *s) {
    const char *eq = strchr(s, '=');
    size_t len;

    if (eq == NULL || eq == s) {
        printf("Bad parameter '%s': expected name=value\n", s);
        return NOT_OK;
    }

    len = (size_t)(eq - s);

    for (int i = 0; i < num_params; i++) {
        if (params[i].name_len == len && strncmp(params[i].name, s, len) == 0) {
            params[i].value = eq + 1;
            return OK;
        }
    }

    if (num_params == MAX_PARAMS) {
        printf("Too many boot parameters\n");
        return NOT_OK;
    }

    params[num_params].name = s;
    params[num_params].name_len = len;
    params[num_params].value = eq + 1;
    num_params++;

    return OK;
}

/*
 * The index of a parameter, or -1 if it isn't set.
 */
static int find_param(const char *name) {
    size_t len = strlen(name);

    for (int i = 0; i < num_params; i++) {
        if (params[i].name_len == len && strncmp(params[i].name, name, len) == 0) {
            return i;
        }
    }

    return -1;
}

/*
 * A root device's number, from its name: ram, boot, or c0d<d>[p<p>[s<s>]]
 * (the CF driver's minor devices, numbered as the AT driver's are), or a
 * number. Returns -1 for a name it doesn't know.
 */
static int dev_number(const char *name) {
    int d, p, s;
    const char *c = name;

    if (*c >= '0' && *c <= '9') {
        return atoi(name);
    }
    if (strcmp(name, "ram") == 0) {
        return 0x100;                                   // major 1, minor 0
    }
    if (strcmp(name, "boot") == 0) {
        return 0x104;                                   // major 1, minor 4
    }
    if (strncmp(c, "c0d", 3) != 0 || c[3] < '0' || c[3] > '1') {
        return -1;
    }
    d = c[3] - '0';
    c += 4;
    if (*c == '\0') {
        return 0x300 | (d * 5);                         // the whole card
    }
    if (c[0] != 'p' || c[1] < '0' || c[1] > '3') {
        return -1;
    }
    p = c[1] - '0';
    c += 2;
    if (*c == '\0') {
        return 0x300 | (d * 5 + 1 + p);                 // a partition
    }
    if (c[0] != 's' || c[1] < '0' || c[1] > '3' || c[2] != '\0') {
        return -1;
    }
    s = c[1] - '0';
    return 0x300 | (128 + (d * 4 + p) * 4 + s);         // a subpartition
}

/*
 * Pack the parameters as the kernel wants them: "name=value\0" each, then
 * an empty string. Returns the size, or 0 if they don't fit.
 */
static uint32_t pack_params(char *dest, uint32_t max) {
    uint32_t used = 0;

    for (int i = 0; i < num_params; i++) {
        uint32_t vlen = strlen(params[i].value);
        uint32_t need = params[i].name_len + 1 + vlen + 1;

        if (used + need + 1 > max) {
            return 0;
        }

        memcpy(dest + used, params[i].name, params[i].name_len);
        used += params[i].name_len;
        dest[used++] = '=';
        memcpy(dest + used, params[i].value, vlen + 1);
        used += vlen + 1;
    }

    dest[used++] = '\0';

    return used;
}

/*
 * Read the image's headers and work out where everything goes. Returns the
 * number of modules, or 0 on error.
 */
static int scan_image(int fd, const char *path, uint32_t *hi) {
    static uint8_t sector[SBC3_SECTOR_SIZE];
    uint32_t addr = SBC3_KERNEL_BASE;
    off_t pos = 0;
    off_t file_size = lseek(fd, 0, SEEK_END);
    int n;

    if (file_size <= 0) {
        printf("Couldn't find the size of '%s'\n", path);
        return 0;
    }

    for (n = 0; pos < file_size; n++) {
        module_t *m = &modules[n];
        const char *why;

        if (n == SBC3_AOUT_MAX) {
            printf("More than %d modules in '%s'\n", SBC3_AOUT_MAX, path);
            return 0;
        }

        if (read_at(fd, pos, sector, sizeof(sector)) != OK) {
            printf("Couldn't read the header of module %d (errno=%d)\n", n, errno);
            return 0;
        }

        // Big-endian, like the 68030, so the header can be used as it is
        memcpy(m->name, sector, SBC3_IM_NAME_MAX);
        m->name[SBC3_IM_NAME_MAX] = '\0';
        memcpy(&m->hdr, sector + SBC3_IM_NAME_MAX + 1, sizeof(m->hdr));

        if (m->hdr.a_magic[0] != SBC3_A_MAGIC0 || m->hdr.a_magic[1] != SBC3_A_MAGIC1) {
            printf("Module %d of '%s' has no a.out header: not a boot image?\n", n, path);
            return 0;
        }

        if (m->hdr.a_cpu != SBC3_A_M68K) {
            printf("Module %d (%s) isn't for the 68000 family\n", n, m->name);
            return 0;
        }

        why = sbc3_place(m->hdr.a_flags, m->hdr.a_text, m->hdr.a_data, m->hdr.a_bss,
                         m->hdr.a_total, addr, &m->place);
        if (why != NULL) {
            printf("Module %d (%s): %s\n", n, m->name, why);
            return 0;
        }

        m->text_offset = pos + SBC3_SECTOR_SIZE;
        if (m->hdr.a_flags & SBC3_A_SEP) {
            m->data_offset = m->text_offset + SBC3_ALIGN(m->hdr.a_text, SBC3_SECTOR_SIZE);
        }
        else {
            m->data_offset = m->text_offset;
        }

        pos += (off_t)(1 + m->place.file_sectors) * SBC3_SECTOR_SIZE;
        addr = m->place.end;
    }

    if (pos > file_size + SBC3_SECTOR_SIZE) {
        printf("'%s' is shorter than its headers say\n", path);
        return 0;
    }

    *hi = addr;
    return n;
}

static void usage(void) {
    printf("usage: minixboot [<image>] [name=value ...]\n"
           "       (default image %s)\n", DEFAULT_IMAGE);
}

int main(int argc, char *argv[]) {
    static char memory_param[64], clock_param[32], image_param[96];
    static char time_param[32], rootdev_param[32], ramimage_param[40];
    uint32_t tramp_size = boot_trampoline_end - boot_trampoline;
    uint32_t lo = SBC3_LOAD_LOW, hi = 0, size, image, tramp, stack_top, psize;
    ram_bank_t banks[NUM_BANKS];
    const char *path = DEFAULT_IMAGE;
    sbc3_khdr_t khdr;
    int fd, nmods, argi = 1;

    if (argc > 1 && strchr(argv[1], '=') == NULL) {
        if (argv[1][0] == '-') {
            usage();
            return 1;
        }
        path = argv[1];
        argi = 2;
    }

    // What RAM did the monitor find?
    for (int b = 0; b < NUM_BANKS; b++) {
        if (syscall(BIOS_RAM_BANK, b, (int)&banks[b].base, (int)&banks[b].size) != OK) {
            printf("The monitor can't report its RAM: is it out of date?\n");
            return 2;
        }
    }

    if (banks[0].base != SBC3_BANK0_BASE || banks[0].size < SBC3_KERNEL_BASE * 2) {
        printf("Unexpected RAM bank 0 ($%08x, %u bytes)\n", banks[0].base, banks[0].size);
        return 2;
    }

    // The default parameters, then the ones given
    if (banks[1].size != 0) {
        sprintf(memory_param, "memory=%x:%x,%x:%x", banks[0].base, banks[0].size,
                banks[1].base, banks[1].size);
    }
    else {
        sprintf(memory_param, "memory=%x:%x", banks[0].base, banks[0].size);
    }
    snprintf(image_param, sizeof(image_param), "image=%s", path);

    set_param(memory_param);
    set_param("processor=68030");
    set_param("board=sbc3");

    // Older monitors don't have BIOS_CPU_CLOCK: then leave cpuclock out
    {
        int khz = syscall(BIOS_CPU_CLOCK, 0, 0, 0);

        if (khz > 0) {
            sprintf(clock_param, "cpuclock=%d", khz);
            set_param(clock_param);
        }
    }
    set_param(image_param);

    // The keyboard controller and the video card, as the monitor found them
    if (syscall(BIOS_KEYS, 1, 0, 0) == 0) {        // KEYS_ON: only with the controller
        syscall(BIOS_KEYS, 0, 0, 0);                // KEYS_OFF
        set_param("ikbd=1");
    }
    else {
        set_param("ikbd=0");
    }
    {
        int con = open("//con", O_WRONLY);

        if (con >= 0) {
            close(con);
            set_param("acrtc=1");
        }
        else {
            set_param("acrtc=0");
        }
    }

    // The time of day, if the monitor has an RTC with a sensible time in it
    {
        int now = syscall(BIOS_TIME, 0, 0, 0);

        if (now > 0) {
            sprintf(time_param, "boottime=%d", now);
            set_param(time_param);
        }
    }

    for (; argi < argc; argi++) {
        if (set_param(argv[argi]) != OK) {
            usage();
            return 1;
        }
    }

    printf("Loading '%s'...\n", path);
    fd = open(path, O_RDONLY);
    if (fd < 0) {
        printf("Couldn't open '%s' (errno=%d)\n", path, errno);
        return 3;
    }

    nmods = scan_image(fd, path, &hi);
    if (nmods == 0) {
        close(fd);
        return 3;
    }

    // Is module 0 an SBC3 Minix kernel?
    if (read_at(fd, modules[0].text_offset + SBC3_KHDR_OFFSET, &khdr, sizeof(khdr)) != OK ||
        khdr.magic != SBC3_KMAGIC) {
        printf("Module 0 (%s) isn't an SBC3 Minix kernel (no magic number)\n", modules[0].name);
        close(fd);
        return 3;
    }

    if (khdr.click_shift != SBC3_CLICK_SHIFT || khdr.version != SBC3_KHDR_VERSION) {
        printf("The kernel wants click shift %u, header version %u; this minixboot\n"
               "does click shift %u, version %u\n", khdr.click_shift, khdr.version,
               SBC3_CLICK_SHIFT, SBC3_KHDR_VERSION);
        close(fd);
        return 3;
    }

    if (hi > banks[0].base + banks[0].size) {
        printf("The image needs $%x-$%x, more than bank 0 has\n", SBC3_KERNEL_BASE, hi);
        close(fd);
        return 4;
    }

    // A root file system image at the end: FS mounts it as /dev/boot
    if (modules[nmods - 1].hdr.a_flags & SBC3_A_IMG) {
        if (find_param("rootdev") < 0) {
            set_param("rootdev=260");
            set_param("ramimagedev=260");
            set_param("ramsize=0");
        }
    }
    else if (find_param("rootdev") < 0) {
        printf("The image has no root file system: say where it is, e.g. rootdev=c0d0p1\n");
        close(fd);
        return 1;
    }

    // rootdev, as a number
    {
        int i = find_param("rootdev");
        int dev = dev_number(params[i].value);

        if (dev < 0) {
            printf("Unknown root device '%s': use c0d<0-1>[p<0-3>[s<0-3>]], ram or boot\n",
                params[i].value);
            close(fd);
            return 1;
        }
        sprintf(rootdev_param, "rootdev=%d", dev);
        set_param(rootdev_param);

        // FS asks for these whatever the root is
        if (find_param("ramimagedev") < 0) {
            sprintf(ramimage_param, "ramimagedev=%d", dev);
            set_param(ramimage_param);
        }
        if (find_param("ramsize") < 0) {
            set_param("ramsize=0");
        }
    }

    // FS maps the boot image's "driver" process onto a controller
    {
        int i, have_label = 0, have_ctrl = 0;

        for (i = 0; i < num_params; i++) {
            if (params[i].name_len == 5 && strncmp(params[i].name, "label", 5) == 0) have_label = 1;
            if (params[i].name_len == 10 && strncmp(params[i].name, "controller", 10) == 0) have_ctrl = 1;
        }
        if (!have_label) set_param("label=cf");
        if (!have_ctrl) set_param("controller=c0");
    }

    printf("   load      text      data       bss     total  name\n");
    for (int i = 0; i < nmods; i++) {
        const module_t *m = &modules[i];

        printf("%07x  %8d  %8d  %8d  %8d  %s\n", (unsigned)m->place.text_addr, (int)m->hdr.a_text, (int)m->hdr.a_data,
               (int)m->hdr.a_bss, (int)m->hdr.a_total, m->name);
    }

    /*
     * One block for the image, the trampoline and its stack, taken from the
     * monitor's heap, which hands out memory from the top of bank 0 down.
     * It isn't freed: if we get as far as using it we never come back, and
     * if we don't, the monitor frees it when this program exits.
     */
    size = hi - lo;
    {
        uint32_t want = 8 + ALIGN4(size) + ALIGN4(tramp_size) + BOOT_STACK;
        uint8_t *block = malloc(want);

        if (block == NULL) {
            printf("Not enough free memory to stage the image (%u bytes needed)\n", want);
            close(fd);
            return 4;
        }

        image = ((uint32_t)block + 7) & ~7UL;
        tramp = image + ALIGN4(size);
        stack_top = (tramp + ALIGN4(tramp_size) + BOOT_STACK) & ~3UL;
    }

    // It must clear both this program and where the image will be copied to
    if ((image < (uint32_t)_bss_end) || (image < hi)) {
        printf("The staging area ($%08x) overlaps this program or the image's\n"
               "destination ($%08x-$%08x): not enough free memory\n", image, lo, hi);
        close(fd);
        return 4;
    }

    // Zero everything first: that covers every bss, stack and gap
    memset((void *)image, 0, size);

    for (int i = 0; i < nmods; i++) {
        module_t *m = &modules[i];
        sbc3_exec_t *copy = (sbc3_exec_t *)(image + (SBC3_AOUT_ADDR - lo)) + i;

        if (m->place.text_len != 0 &&
            read_at(fd, m->text_offset, (void *)(image + (m->place.text_addr - lo)),
                    m->place.text_len) != OK) {
            printf("Failed to read the text of %s (errno=%d)\n", m->name, errno);
            close(fd);
            return 5;
        }

        if (m->place.data_len != 0 &&
            read_at(fd, m->data_offset, (void *)(image + (m->place.data_addr - lo)),
                    m->place.data_len) != OK) {
            printf("Failed to read the data of %s (errno=%d)\n", m->name, errno);
            close(fd);
            return 5;
        }

        // The kernel's copy of the header, with a_syms "misused" as the load address
        *copy = m->hdr;
        copy->a_syms = (int32_t)m->place.text_addr;
    }

    close(fd);

    psize = pack_params((char *)(image + (SBC3_PARAMS_ADDR - lo)), SBC3_PARAMS_MAX);
    if (psize == 0) {
        printf("The boot parameters don't fit in %d bytes\n", SBC3_PARAMS_MAX);
        return 6;
    }

    printf("Parameters:");
    for (int i = 0; i < num_params; i++) {
        printf(" %.*s=%s", (int)params[i].name_len, params[i].name, params[i].value);
    }
    printf("\n");

    cf_restore_16bit();

    memcpy((void *)tramp, boot_trampoline, tramp_size);

    printf("Starting Minix...\n");

    // Console output is sent under interrupts, which the trampoline turns
    // off: make sure it has all gone before the monitor is overwritten
    fflush(NULL);

    // The trampoline was just written through the data cache; make sure the
    // instruction cache holds nothing stale for those addresses (CACR CI and
    // CD clear the caches without turning them off)
    __asm__ volatile ("movec %%cacr,%%d0\n\t"
                      "or.l #0x0808,%%d0\n\t"
                      "movec %%d0,%%cacr" : : : "d0", "memory");

    // There's no coming back from here
    ((trampoline_t)tramp)(size, psize, (uint32_t)nmods, (void *)image, (void *)lo,
                          (void *)modules[0].hdr.a_entry, (void *)stack_top);

    return 0;                           // not reached
}
