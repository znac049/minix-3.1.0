/*
MIT License

Copyright (c) 2026 Bob Green

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/

/*
 * ar: makes, changes and reads archives of files, usually object files
 * making a library for vlink (cc ... -L. -lmine reads libmine.a).
 *
 *   ar -r[cuv] archive file...  add files, replacing members of the same
 *                               name (with u, only by newer files)
 *   ar -q[cv] archive file...   add files to the end, even if they're there
 *   ar -d[v] archive file...    delete members
 *   ar -t[v] archive [file...]  list members (v: with mode, size and time)
 *   ar -x[v] archive [file...]  extract members (all, if none are named)
 *   ar -p[v] archive [file...]  write members to the screen
 *
 * The '-' is optional (ar rv lib.a x.o), as is usual. c stops the message
 * when a new archive is made. s, which asks other ars for a symbol index,
 * is accepted, but no index is made: vlink doesn't need one (GNU ld does:
 * run ranlib on the archive there).
 *
 * The archives are the usual Unix ones, as GNU ar makes: names over 15
 * characters go in a "//" member. GNU and BSD archives can be read too.
 * Members are named after the files, without their directories.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <sys/stat.h>

#define PROG        "ar"
#define ARMAG       "!<arch>\n"
#define SARMAG      8
#define ARFMAG      "`\n"
#define HDR_SIZE    60
#define SHORT_NAME  15          // longest name kept in the header itself

typedef struct member {
    char *name;
    unsigned char *data;
    unsigned long size;
    unsigned long mtime;
    unsigned int uid;
    unsigned int gid;
    unsigned int mode;
} member_t;

static member_t *members;
static int n_members;
static int room;

static int verbose;
static int quiet_create;
static int only_newer;

static void *xmalloc(size_t n) {
    void *p = malloc((n == 0) ? 1 : n);

    if (p == NULL) {
        fprintf(stderr, PROG ": out of memory\n");
        exit(1);
    }
    return p;
}

static char *xstrndup(const char *s, size_t n) {
    char *p = xmalloc(n + 1);

    memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

// The last part of a path, which is what a member is called
static const char *base_name(const char *path) {
    const char *s = strrchr(path, '/');

    return (s != NULL) ? s + 1 : path;
}

static member_t *add_member(void) {
    if (n_members == room) {
        member_t *bigger;

        room = (room == 0) ? 16 : room * 2;
        bigger = xmalloc(room * sizeof(member_t));
        if (n_members > 0) {
            memcpy(bigger, members, n_members * sizeof(member_t));
            free(members);
        }
        members = bigger;
    }
    memset(&members[n_members], 0, sizeof(member_t));
    return &members[n_members++];
}

static int find_member(const char *name) {
    for (int i = 0; i < n_members; i++) {
        if (strcmp(members[i].name, name) == 0) {
            return i;
        }
    }
    return -1;
}

// Read a whole file into memory: NULL (errno set) if it can't be
static unsigned char *read_file(const char *path, unsigned long *size, struct stat *sb) {
    unsigned char *buf;
    unsigned long got = 0;
    int fd = open(path, O_RDONLY);

    if (fd < 0) {
        return NULL;
    }
    if ((fstat(fd, sb) != 0) || S_ISDIR(sb->st_mode)) {
        if (S_ISDIR(sb->st_mode)) {
            errno = EISDIR;
        }
        close(fd);
        return NULL;
    }

    buf = xmalloc((size_t)sb->st_size);
    while (got < (unsigned long)sb->st_size) {
        int n = read(fd, buf + got, (size_t)(sb->st_size - got));

        if (n <= 0) {
            free(buf);
            close(fd);
            errno = (n == 0) ? EIO : errno;
            return NULL;
        }
        got += n;
    }
    close(fd);

    *size = got;
    return buf;
}

// A header field: its number, from up to len characters
static unsigned long field(const char *s, int len, int base) {
    char tmp[16];

    memcpy(tmp, s, len);
    tmp[len] = '\0';
    return strtoul(tmp, NULL, base);
}

/*
 * Read the archive's members. Returns 1 if it was read, 0 if it isn't
 * there, and stops if it isn't an archive.
 */
static int read_archive(const char *path) {
    struct stat sb;
    unsigned long size;
    unsigned char *buf = read_file(path, &size, &sb);
    unsigned long pos = SARMAG;
    const char *long_names = NULL;
    unsigned long long_len = 0;

    if (buf == NULL) {
        if (errno == ENOENT) {
            return 0;
        }
        fprintf(stderr, PROG ": %s: %s\n", path, strerror(errno));
        exit(1);
    }

    if ((size < SARMAG) || (memcmp(buf, ARMAG, SARMAG) != 0)) {
        fprintf(stderr, PROG ": %s: not an archive\n", path);
        exit(1);
    }

    while (pos + HDR_SIZE <= size) {
        const char *h = (const char *)buf + pos;
        unsigned long msize = field(h + 48, 10, 10);
        unsigned char *data = buf + pos + HDR_SIZE;
        member_t *m;
        char *name;

        if (memcmp(h + 58, ARFMAG, 2) != 0) {
            fprintf(stderr, PROG ": %s: damaged at offset %lu\n", path, pos);
            exit(1);
        }
        if (pos + HDR_SIZE + msize > size) {
            fprintf(stderr, PROG ": %s: a member runs past its end\n", path);
            exit(1);
        }
        pos += HDR_SIZE + msize + (msize & 1);

        // Symbol indexes (GNU, BSD): dropped, as nothing here keeps them up to date
        if ((memcmp(h, "/ ", 2) == 0) || (memcmp(h, "__.SYMDEF", 9) == 0) ||
            (memcmp(h, "/SYM64/ ", 8) == 0)) {
            continue;
        }

        // GNU's long names
        if (memcmp(h, "// ", 3) == 0) {
            long_names = (const char *)data;
            long_len = msize;
            continue;
        }

        if ((h[0] == '/') && (h[1] >= '0') && (h[1] <= '9')) {
            unsigned long off = field(h + 1, 15, 10);
            unsigned long end = off;

            if ((long_names == NULL) || (off >= long_len)) {
                fprintf(stderr, PROG ": %s: a long name is missing\n", path);
                exit(1);
            }
            while ((end < long_len) && (long_names[end] != '/') && (long_names[end] != '\n')) {
                end++;
            }
            name = xstrndup(long_names + off, end - off);
        }
        else if (memcmp(h, "#1/", 3) == 0) {
            // BSD: the name is the start of the data
            unsigned long len = field(h + 3, 13, 10);

            if (len > msize) {
                fprintf(stderr, PROG ": %s: damaged name\n", path);
                exit(1);
            }
            name = xstrndup((const char *)data, len);
            data += len;
            msize -= len;
        }
        else {
            int len = 16;

            while ((len > 0) && (h[len - 1] == ' ')) {
                len--;
            }
            if ((len > 0) && (h[len - 1] == '/')) {
                len--;                          // GNU ends names with '/'
            }
            name = xstrndup(h, len);
        }

        m = add_member();
        m->name = name;
        m->data = data;
        m->size = msize;
        m->mtime = field(h + 16, 12, 10);
        m->uid = (unsigned int)field(h + 28, 6, 10);
        m->gid = (unsigned int)field(h + 34, 6, 10);
        m->mode = (unsigned int)field(h + 40, 8, 8);
    }

    return 1;
}

static int write_all(int fd, const void *buf, unsigned long n) {
    const unsigned char *p = buf;

    while (n > 0) {
        int done = write(fd, (void *)p, n);   // (libmega's write() isn't const)

        if (done <= 0) {
            return -1;
        }
        p += done;
        n -= done;
    }
    return 0;
}

static int write_header(int fd, const char *name, unsigned long mtime, unsigned int uid,
                        unsigned int gid, unsigned int mode, unsigned long size) {
    char h[HDR_SIZE + 1];

    snprintf(h, sizeof(h), "%-16s%-12lu%-6u%-6u%-8o%-10lu" ARFMAG,
             name, mtime, uid % 1000000, gid % 1000000, mode & 07777777, size);
    return write_all(fd, h, HDR_SIZE);
}

// Write the members to the archive, by way of a new file that replaces it
static void write_archive(const char *path) {
    char *tmp = xmalloc(strlen(path) + 2);
    unsigned long long_len = 0;
    char *long_names;
    unsigned long *name_off = xmalloc(sizeof(unsigned long) * (n_members + 1));
    int fd;
    int ok;

    // Names too long for the header go in the "//" member, each ending "/\n"
    for (int i = 0; i < n_members; i++) {
        size_t len = strlen(members[i].name);

        if (len > SHORT_NAME) {
            long_len += len + 2;
        }
    }
    long_names = xmalloc(long_len + 1);
    long_len = 0;
    for (int i = 0; i < n_members; i++) {
        size_t len = strlen(members[i].name);

        if (len > SHORT_NAME) {
            name_off[i] = long_len;
            memcpy(long_names + long_len, members[i].name, len);
            long_names[long_len + len] = '/';
            long_names[long_len + len + 1] = '\n';
            long_len += len + 2;
        }
    }

    strcpy(tmp, path);
    strcat(tmp, "~");
    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        fprintf(stderr, PROG ": %s: %s\n", tmp, strerror(errno));
        exit(1);
    }

    ok = (write_all(fd, ARMAG, SARMAG) == 0);
    if (ok && (long_len > 0)) {
        ok = (write_header(fd, "//", 0, 0, 0, 0, long_len) == 0) &&
             (write_all(fd, long_names, long_len) == 0) &&
             (((long_len & 1) == 0) || (write_all(fd, "\n", 1) == 0));
    }

    for (int i = 0; ok && (i < n_members); i++) {
        member_t *m = &members[i];
        char name[20];

        if (strlen(m->name) > SHORT_NAME) {
            snprintf(name, sizeof(name), "/%lu", name_off[i]);
        }
        else {
            snprintf(name, sizeof(name), "%s/", m->name);
        }

        ok = (write_header(fd, name, m->mtime, m->uid, m->gid, m->mode, m->size) == 0) &&
             (write_all(fd, m->data, m->size) == 0) &&
             (((m->size & 1) == 0) || (write_all(fd, "\n", 1) == 0));
    }

    if ((close(fd) != 0) || !ok) {
        fprintf(stderr, PROG ": %s: can't write it (%s)\n", tmp, strerror(errno));
        unlink(tmp);
        exit(1);
    }

    if (rename(tmp, path) != 0) {
        fprintf(stderr, PROG ": can't replace %s (%s)\n", path, strerror(errno));
        unlink(tmp);
        exit(1);
    }
}

static void mode_string(unsigned int mode, char *out) {
    const char *rwx = "rwxrwxrwx";

    for (int i = 0; i < 9; i++) {
        out[i] = (mode & (0400 >> i)) ? rwx[i] : '-';
    }
    out[9] = '\0';
}

static void list_member(const member_t *m) {
    if (verbose) {
        char mode[10];
        char when[32];
        time_t t = (time_t)m->mtime;
        struct tm *tm = localtime(&t);

        mode_string(m->mode, mode);
        if ((tm == NULL) || (strftime(when, sizeof(when), "%b %e %H:%M %Y", tm) == 0)) {
            strcpy(when, "?");
        }
        printf("%s %u/%u %8lu %s %s\n", mode, m->uid, m->gid, m->size, when, m->name);
    }
    else {
        printf("%s\n", m->name);
    }
}

static int extract_member(const member_t *m) {
    int fd = open(m->name, O_WRONLY | O_CREAT | O_TRUNC, 0644);

    if (verbose) {
        printf("x - %s\n", m->name);
    }
    if (fd < 0) {
        fprintf(stderr, PROG ": %s: %s\n", m->name, strerror(errno));
        return 1;
    }
    if (write_all(fd, m->data, m->size) != 0) {
        fprintf(stderr, PROG ": %s: can't write it\n", m->name);
        close(fd);
        return 1;
    }
    close(fd);

    // Not every filesystem keeps them (FAT doesn't): no matter if not
    if (m->mode & 0777) {
        chmod(m->name, m->mode & 0777);
    }
    return 0;
}

static int print_member(const member_t *m) {
    if (verbose) {
        printf("\n<%s>\n\n", m->name);
    }
    fflush(stdout);
    for (unsigned long i = 0; i < m->size; i++) {
        putchar(m->data[i]);
    }
    fflush(stdout);
    return 0;
}

// Add (or replace) a member from a file
static int add_file(const char *path, int replace) {
    struct stat sb;
    unsigned long size;
    unsigned char *data = read_file(path, &size, &sb);
    const char *name = base_name(path);
    int i = replace ? find_member(name) : -1;
    member_t *m;

    if (data == NULL) {
        fprintf(stderr, PROG ": %s: %s\n", path, strerror(errno));
        return 1;
    }

    if (i >= 0) {
        if (only_newer && ((unsigned long)sb.st_mtime <= members[i].mtime)) {
            free(data);
            return 0;
        }
        m = &members[i];
        if (verbose) {
            printf("r - %s\n", name);
        }
    }
    else {
        m = add_member();
        m->name = xstrndup(name, strlen(name));
        if (verbose) {
            printf("a - %s\n", name);
        }
    }

    m->data = data;
    m->size = size;
    m->mtime = (unsigned long)sb.st_mtime;
    m->uid = 0;
    m->gid = 0;
    m->mode = (S_ISREG(sb.st_mode) ? 0100000 : 0) | (sb.st_mode & 0777);
    return 0;
}

static void usage(void) {
    fprintf(stderr,
        "usage: " PROG " -r[cuv] <archive> <file> ...\n"
        "       " PROG " -q[cv] <archive> <file> ...\n"
        "       " PROG " -d[v] <archive> <file> ...\n"
        "       " PROG " -t[v] | -x[v] | -p[v] <archive> [<file> ...]\n");
    exit(1);
}

int main(int argc, char *argv[]) {
    const char *keys;
    const char *archive;
    char op = 0;
    int status = 0;
    int existed;
    char **files;
    int n_files;
    char *done;

    if (argc < 3) {
        usage();
    }

    keys = argv[1];
    if (*keys == '-') {
        keys++;
    }
    for (const char *k = keys; *k != '\0'; k++) {
        switch (*k) {
            case 'd': case 'p': case 'q': case 'r': case 't': case 'x':
                if (op != 0) {
                    fprintf(stderr, PROG ": only one of d, p, q, r, t and x\n");
                    usage();
                }
                op = *k;
                break;
            case 'c':
                quiet_create = 1;
                break;
            case 'u':
                only_newer = 1;
                break;
            case 'v':
                verbose = 1;
                break;
            case 's':
                break;                  // no index: see the top
            default:
                fprintf(stderr, PROG ": unknown key '%c'\n", *k);
                usage();
        }
    }
    if (op == 0) {
        usage();
    }

    archive = argv[2];
    files = &argv[3];
    n_files = argc - 3;
    done = xmalloc(n_files + 1);
    memset(done, 0, n_files + 1);

    existed = read_archive(archive);

    switch (op) {
        case 'r':
        case 'q':
            if (n_files == 0) {
                usage();
            }
            if (!existed && !quiet_create) {
                fprintf(stderr, PROG ": creating %s\n", archive);
            }
            for (int i = 0; i < n_files; i++) {
                status |= add_file(files[i], op == 'r');
            }
            write_archive(archive);
            break;

        case 'd':
            if (!existed) {
                fprintf(stderr, PROG ": %s: no such archive\n", archive);
                return 1;
            }
            for (int i = 0; i < n_files; i++) {
                int at = find_member(base_name(files[i]));

                if (at < 0) {
                    fprintf(stderr, PROG ": %s: not in the archive\n", files[i]);
                    status = 1;
                    continue;
                }
                if (verbose) {
                    printf("d - %s\n", members[at].name);
                }
                memmove(&members[at], &members[at + 1], (n_members - at - 1) * sizeof(member_t));
                n_members--;
            }
            write_archive(archive);
            break;

        case 't':
        case 'x':
        case 'p':
            if (!existed) {
                fprintf(stderr, PROG ": %s: no such archive\n", archive);
                return 1;
            }
            for (int i = 0; i < n_members; i++) {
                member_t *m = &members[i];
                int wanted = (n_files == 0);

                for (int j = 0; j < n_files; j++) {
                    if (!done[j] && (strcmp(base_name(files[j]), m->name) == 0)) {
                        done[j] = 1;
                        wanted = 1;
                        break;
                    }
                }
                if (!wanted) {
                    continue;
                }

                if (op == 't') {
                    list_member(m);
                }
                else if (op == 'x') {
                    status |= extract_member(m);
                }
                else {
                    status |= print_member(m);
                }
            }
            for (int j = 0; j < n_files; j++) {
                if (!done[j]) {
                    fprintf(stderr, PROG ": %s: not in the archive\n", files[j]);
                    status = 1;
                }
            }
            break;
    }

    return status;
}
