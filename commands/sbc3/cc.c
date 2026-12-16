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
 * Minix on the SBC3: from the Mega-Micros monitor's src/diskimages/src/cc
 * (commit 371a8bb), changed to run the tools with fork and exec, to find
 * them in /usr, and to make a Minix a.out with elf2aout after linking.
 */

/*
 * cc: compiles and links C programs on the board, as cc does on Unix, by
 * running vbccm68k, vasm, vlink and elf2aout in turn.
 *
 *   cc hello.c                  compile and link to a.out
 *   cc -o hello hello.c util.c  compile both, link to hello
 *   cc -c util.c                compile to util.o, don't link
 *   cc -S util.c                compile to util.s (assembler)
 *   cc -E util.c                preprocess, to the screen
 *   cc -o hello hello.o util.o  link objects
 *
 * Files ending .c are compiled, .s, .S and .asm assembled, and anything
 * else (.o, .a) passed to the linker, in the order given, with the -l
 * libraries.
 *
 * Options:
 *   -c -S -E           stop after compiling, after generating assembler,
 *                      or after preprocessing
 *   -o file            the output (a.out when linking)
 *   -O0 -O -O1 -O2 -O3 -Os  optimisation (vbcc's -O=0, 991, 991, 1023,
 *                      1023, 991 -size); -O=n passes n straight to vbcc.
 *                      Without any, vbcc's light default (-O=1)
 *   -Idir -Dname[=val] the preprocessor
 *   -Ldir -lname       the linker
 *   -s                 strip the program
 *   -stack n           stack and heap for the program, in bytes, or with
 *                      k or m (default 128k; chmem changes it afterwards)
 *   -nostdlib          no crtso.o, libc or libgcc
 *   -std=c89 (or c90, ansi) / -ansi   C89; anything else is C99
 *   -w                 no warnings; -Werror makes them errors
 *   -funsigned-char    plain char is unsigned
 *   -Wl,a,b -Wa,a,b -Wc,a,b  pass a and b to vlink, vasm or vbccm68k
 *   -k                 keep the intermediate files
 *   -v                 show each command before running it
 *   Ignored: -g, -pipe, -pedantic, -U, -lm (the maths functions are in
 *   libc), and other -W, -f and -m options; and, from Minix's Makefiles,
 *   ACK's -i, and -wa, -wo ... (taken as -w).
 *
 * The headers, the libraries and the tools are in /usr: /usr/include,
 * /usr/lib (crtso.o, libc.a, libgcc.a and the link script minix.ld) and
 * /usr/bin. -B dir uses dir/include, dir/lib and dir/bin instead.
 *
 * As Minix's own cc: __minix, and the _EM_ sizes and _MINIX_MACHINE that
 * the headers need, are defined, and _MINIX and _POSIX_SOURCE are left to
 * the program or its Makefile (-D_MINIX -D_POSIX_SOURCE). Variables
 * defined without a value in several files are one variable (vbcc's
 * -use-commons, as gcc's -fcommon), as Minix's programs expect.
 *
 * vlink makes an ELF executable, which elf2aout turns into a Minix a.out
 * with room for the stack and heap.
 *
 * Intermediate files go in the current directory, named cc<pid>_<n>.s and
 * cc<pid>_<n>.o, and are removed afterwards, also when cc is interrupted.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/wait.h>

#define PROG            "cc"
#define TOOL_ARGS       64

enum stage { STAGE_PREPROCESS, STAGE_ASSEMBLER, STAGE_OBJECT, STAGE_LINK };

static enum stage stop_at = STAGE_LINK;
static const char *output;
static int verbose;
static int keep_temps;
static int strip;
static int no_stdlib;
static unsigned long stack_size = 128UL * 1024;

static char root[256] = "/usr";

// What the Minix headers need to know, and vbcc options for Minix programs
static const char *predefs[] = {
    "-D__minix=1", "-D_MINIX_MACHINE=_MACHINE_SBC3",
    "-D_EM_WSIZE=4", "-D_EM_PSIZE=4", "-D_EM_LSIZE=4", "-use-commons", NULL
};

// Options for each tool, from the command line
static const char **cc_opts;        // vbccm68k: -D, -I, -O, ...
static int n_cc_opts;
static const char **as_opts;        // vasm
static int n_as_opts;
static const char **ld_opts;        // vlink: -L, -Wl
static int n_ld_opts;
static const char **ld_inputs;      // objects and -l, in order
static int n_ld_inputs;

// Files to remove at the end
static char **temps;
static int n_temps;
static int temp_seq;

static void *xmalloc(size_t n) {
    void *p = malloc(n);

    if (p == NULL) {
        fprintf(stderr, PROG ": out of memory\n");
        exit(1);
    }
    return p;
}

static char *xstrdup(const char *s) {
    char *p = xmalloc(strlen(s) + 1);

    strcpy(p, s);
    return p;
}

static char *concat(const char *a, const char *b) {
    char *p = xmalloc(strlen(a) + strlen(b) + 1);

    strcpy(p, a);
    strcat(p, b);
    return p;
}

static mode_t umask_now(void) {
    mode_t m = umask(0);

    umask(m);
    return m;
}

static int file_exists(const char *path) {
    struct stat sb;

    return (stat(path, &sb) == 0) && S_ISREG(sb.st_mode);
}

static void remove_temps(void) {
    if (keep_temps) {
        return;
    }
    for (int i = 0; i < n_temps; i++) {
        unlink(temps[i]);
    }
    n_temps = 0;
}

static void fail(void) {
    remove_temps();
    exit(1);
}

static void on_signal(int sig) {
    (void)sig;
    remove_temps();
    _exit(1);
}

static char *new_temp(const char *suffix) {
    char name[32];

    snprintf(name, sizeof(name), "cc%d_%d%s", (int)getpid(), temp_seq++, suffix);
    temps[n_temps++] = xstrdup(name);
    return temps[n_temps - 1];
}

// Check that the libraries are where they should be
static void check_root(void) {
    char check[300];

    snprintf(check, sizeof(check), "%s/lib/minix.ld", root);
    if (!file_exists(check)) {
        fprintf(stderr, PROG ": can't find %s; use -B\n", check);
        exit(1);
    }
}

// A tool's full name: in root's bin if it's there, otherwise searched for
static const char *tool_path(const char *name) {
    static char path[300];

    snprintf(path, sizeof(path), "%s/bin/%s", root, name);
    return file_exists(path) ? path : name;
}

// Run a tool, returning its exit status (or -1 if it couldn't be run)
static int run(const char *argv[]) {
    int status;
    pid_t pid;

    if (verbose) {
        for (int i = 0; argv[i] != NULL; i++) {
            printf("%s%s", (i == 0) ? "" : " ", argv[i]);
        }
        printf("\n");
    }

    fflush(stdout);
    pid = fork();
    if (pid < 0) {
        fprintf(stderr, PROG ": can't fork: %s\n", strerror(errno));
        return -1;
    }
    if (pid == 0) {
        // A full path from tool_path, or a bare name to look for in PATH
        execvp(argv[0], (char *const *)argv);
        fprintf(stderr, PROG ": can't run %s: %s\n", argv[0], strerror(errno));
        _exit(127);
    }
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            fprintf(stderr, PROG ": waitpid: %s\n", strerror(errno));
            return -1;
        }
    }
    if (WIFSIGNALED(status)) {
        fprintf(stderr, PROG ": %s died with signal %d\n", argv[0], WTERMSIG(status));
        return -1;
    }
    return WEXITSTATUS(status);
}

// The name of a file with its directory and suffix changed: "dir/x.c" -> "x.o"
static char *base_with(const char *src, const char *suffix) {
    const char *b = strrchr(src, '/');
    const char *dot;
    char *out;
    size_t len;

    b = (b != NULL) ? b + 1 : src;
    dot = strrchr(b, '.');
    len = (dot != NULL) ? (size_t)(dot - b) : strlen(b);
    out = xmalloc(len + strlen(suffix) + 1);
    memcpy(out, b, len);
    strcpy(out + len, suffix);
    return out;
}

static const char *suffix_of(const char *name) {
    const char *b = strrchr(name, '/');
    const char *dot;

    b = (b != NULL) ? b + 1 : name;
    dot = strrchr(b, '.');
    return (dot != NULL) ? dot : "";
}

static void add(const char ***list, int *n, const char *s) {
    (*list)[(*n)++] = s;
}

// Add each comma-separated part of s (after its "-Wx,")
static void add_commas(const char ***list, int *n, const char *s) {
    char *copy = xstrdup(s);
    char *p = copy;

    while (p != NULL) {
        char *comma = strchr(p, ',');

        if (comma != NULL) {
            *comma++ = '\0';
        }
        if (*p != '\0') {
            add(list, n, p);
        }
        p = comma;
    }
}

static void build_args(const char *args[], int *n, const char **opts, int n_opts) {
    for (int i = 0; i < n_opts; i++) {
        if (*n < TOOL_ARGS - 1) {
            args[(*n)++] = opts[i];
        }
    }
}

static int too_many(int n) {
    if (n >= TOOL_ARGS - 1) {
        fprintf(stderr, PROG ": too many options\n");
        return 1;
    }
    return 0;
}

/*
 * C to assembler, in the file named out (or, for -E, preprocessed C to
 * out, or to the screen)
 */
static int compile(const char *src, const char *out) {
    const char *args[TOOL_ARGS];
    char inc[300];
    char oname[300];
    char *s_out = (char *)out;
    int n = 0;

    snprintf(inc, sizeof(inc), "-I%s/include", root);

    args[n++] = tool_path("vbccm68k");
    args[n++] = "-quiet";
    args[n++] = "-elf";
    args[n++] = "-cpu=68030";
    for (int i = 0; predefs[i] != NULL; i++) {
        args[n++] = predefs[i];
    }
    build_args(args, &n, cc_opts, n_cc_opts);
    args[n++] = inc;
    if (stop_at == STAGE_PREPROCESS) {
        args[n++] = "-E";
        s_out = new_temp(".s");
    }
    args[n++] = src;
    snprintf(oname, sizeof(oname), "-o=%s", s_out);
    args[n++] = oname;
    if (too_many(n)) {
        return 1;
    }
    args[n] = NULL;

    if (run(args) != 0) {
        return 1;
    }

    if (stop_at == STAGE_PREPROCESS) {
        // vbcc writes it next to the source, as x.i
        char *i_name;
        const char *dot = strrchr(src, '.');
        const char *slash = strrchr(src, '/');
        size_t len = ((dot != NULL) && ((slash == NULL) || (dot > slash))) ? (size_t)(dot - src) : strlen(src);
        FILE *f;
        int c;

        i_name = xmalloc(len + 3);
        memcpy(i_name, src, len);
        strcpy(i_name + len, ".i");

        if (out != NULL) {
            unlink(out);
            if (rename(i_name, out) != 0) {
                fprintf(stderr, PROG ": can't rename %s to %s\n", i_name, out);
                return 1;
            }
            return 0;
        }

        f = fopen(i_name, "r");
        if (f == NULL) {
            fprintf(stderr, PROG ": can't read %s\n", i_name);
            return 1;
        }
        while ((c = getc(f)) != EOF) {
            putchar(c);
        }
        fclose(f);
        unlink(i_name);
    }

    return 0;
}

static int assemble(const char *src, const char *out) {
    const char *args[TOOL_ARGS];
    int n = 0;

    args[n++] = tool_path("vasm");
    args[n++] = "-quiet";
    args[n++] = "-Felf";
    args[n++] = "-elfregs";
    args[n++] = "-nolocpfx";
    args[n++] = "-nowarn=62";
    // C names such as add, link, SO, DB are labels named as instructions
    // or directives: fine, as vasm takes them as labels
    args[n++] = "-nowarn=40";
    args[n++] = "-nowarn=41";
    args[n++] = "-m68030";
    build_args(args, &n, as_opts, n_as_opts);
    args[n++] = "-o";
    args[n++] = out;
    args[n++] = src;
    if (too_many(n)) {
        return 1;
    }
    args[n] = NULL;

    if (run(args) != 0) {
        unlink(out);
        return 1;
    }
    return 0;
}

static int link_program(void) {
    const char **args = xmalloc(sizeof(char *) * (n_ld_opts + n_ld_inputs + 16));
    const char *conv[8];
    char script[300];
    char libdir[300];
    char crt0[300];
    char stack[20];
    const char *out = (output != NULL) ? output : "a.out";
    const char *elf = new_temp(".elf");
    int n = 0;

    snprintf(script, sizeof(script), "-T%s/lib/minix.ld", root);
    snprintf(libdir, sizeof(libdir), "-L%s/lib", root);
    snprintf(crt0, sizeof(crt0), "%s/lib/crtso.o", root);

    args[n++] = tool_path("vlink");
    args[n++] = "-b";
    args[n++] = "elf32m68k";
    if (strip) {
        args[n++] = "-s";
    }
    args[n++] = script;
    for (int i = 0; i < n_ld_opts; i++) {
        args[n++] = ld_opts[i];
    }
    args[n++] = libdir;
    args[n++] = "-o";
    args[n++] = elf;
    if (!no_stdlib) {
        args[n++] = crt0;
    }
    for (int i = 0; i < n_ld_inputs; i++) {
        args[n++] = ld_inputs[i];
    }
    if (!no_stdlib) {
        args[n++] = "-lc";
        args[n++] = "-lgcc";
    }
    args[n] = NULL;

    if (run(args) != 0) {
        return 1;
    }

    // The ELF executable to a Minix a.out, with room for the stack
    snprintf(stack, sizeof(stack), "%lu", stack_size);
    n = 0;
    conv[n++] = tool_path("elf2aout");
    conv[n++] = "-s";
    conv[n++] = stack;
    conv[n++] = elf;
    conv[n++] = out;
    conv[n] = NULL;
    if (run(conv) != 0) {
        unlink(out);
        return 1;
    }
    if (chmod(out, 0777 & ~umask_now()) != 0) {
        fprintf(stderr, PROG ": can't make %s executable\n", out);
        return 1;
    }
    return 0;
}

// The size for -stack: bytes, or with k or m
static unsigned long parse_size(const char *s) {
    char *end;
    unsigned long v = strtoul(s, &end, 0);

    if ((*end == 'k') || (*end == 'K')) {
        v *= 1024;
        end++;
    }
    else if ((*end == 'm') || (*end == 'M')) {
        v *= 1024UL * 1024;
        end++;
    }
    if ((end == s) || (*end != '\0') || (v == 0)) {
        fprintf(stderr, PROG ": bad stack size %s\n", s);
        exit(1);
    }
    return v;
}

// How many of the files are -l libraries
static int n_libs(const char **files, int n) {
    int libs = 0;

    for (int i = 0; i < n; i++) {
        if (strncmp(files[i], "-l", 2) == 0) {
            libs++;
        }
    }
    return libs;
}

static void usage(void) {
    fprintf(stderr,
        "usage: " PROG " [-c|-S|-E] [-o file] [-O[n]] [-Idir] [-Dname[=val]]\n"
        "          [-Ldir] [-lname] [-s] [-stack n] [-v] [-k] [-Wl,opts] file...\n");
    exit(1);
}

// The argument of an option, either joined (-Idir) or next (-I dir)
static const char *opt_arg(int argc, char *argv[], int *i, int skip) {
    if (argv[*i][skip] != '\0') {
        return &argv[*i][skip];
    }
    if (*i + 1 >= argc) {
        fprintf(stderr, PROG ": %s needs an argument\n", argv[*i]);
        exit(1);
    }
    return argv[++(*i)];
}

int main(int argc, char *argv[]) {
    const char **sources;
    int n_sources = 0;
    size_t cap = argc * 2 + 8;
    const char *root_opt = NULL;
    const char *optimise = "-O=1";

    // Enough room in each list for every option, even split at commas
    for (int i = 1; i < argc; i++) {
        cap += strlen(argv[i]);
    }
    sources = xmalloc(sizeof(char *) * (argc + 1));
    cc_opts = xmalloc(sizeof(char *) * cap);
    as_opts = xmalloc(sizeof(char *) * cap);
    ld_opts = xmalloc(sizeof(char *) * cap);
    ld_inputs = xmalloc(sizeof(char *) * cap);
    temps = xmalloc(sizeof(char *) * cap);

    for (int i = 1; i < argc; i++) {
        char *a = argv[i];

        if ((a[0] != '-') || (a[1] == '\0')) {
            sources[n_sources++] = a;
            continue;
        }

        if (strcmp(a, "-c") == 0) {
            stop_at = STAGE_OBJECT;
        }
        else if (strcmp(a, "-S") == 0) {
            stop_at = STAGE_ASSEMBLER;
        }
        else if (strcmp(a, "-E") == 0) {
            stop_at = STAGE_PREPROCESS;
        }
        else if (strncmp(a, "-o", 2) == 0) {
            output = opt_arg(argc, argv, &i, 2);
        }
        else if (strcmp(a, "-v") == 0) {
            verbose = 1;
        }
        else if ((strcmp(a, "-k") == 0) || (strcmp(a, "-save-temps") == 0)) {
            keep_temps = 1;
        }
        else if (strcmp(a, "-s") == 0) {
            strip = 1;
        }
        else if (strcmp(a, "-stack") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, PROG ": -stack needs an argument\n");
                exit(1);
            }
            stack_size = parse_size(argv[++i]);
        }
        else if (strcmp(a, "-nostdlib") == 0) {
            no_stdlib = 1;
        }
        else if (strncmp(a, "-B", 2) == 0) {
            root_opt = opt_arg(argc, argv, &i, 2);
        }
        else if (strncmp(a, "-O=", 3) == 0) {
            optimise = a;
        }
        else if (a[1] == 'O') {
            if (strcmp(a, "-O0") == 0) {
                optimise = "-O=0";
            }
            else if ((strcmp(a, "-O") == 0) || (strcmp(a, "-O1") == 0)) {
                optimise = "-O=991";
            }
            else if (strcmp(a, "-Os") == 0) {
                optimise = "-O=991";
                add(&cc_opts, &n_cc_opts, "-size");
            }
            else {
                optimise = "-O=1023";
            }
        }
        else if ((a[1] == 'I') || (a[1] == 'D')) {
            const char *v = opt_arg(argc, argv, &i, 2);
            char *opt = xmalloc(strlen(v) + 3);

            opt[0] = '-';
            opt[1] = a[1];
            strcpy(opt + 2, v);
            add(&cc_opts, &n_cc_opts, opt);
            if (a[1] == 'I') {
                // vasm can include from the same places
                add(&as_opts, &n_as_opts, opt);
            }
        }
        else if (a[1] == 'U') {
            (void)opt_arg(argc, argv, &i, 2);
            fprintf(stderr, PROG ": warning: -U isn't supported, ignored\n");
        }
        else if (a[1] == 'L') {
            add(&ld_opts, &n_ld_opts, concat("-L", opt_arg(argc, argv, &i, 2)));
        }
        else if (a[1] == 'l') {
            const char *lib = opt_arg(argc, argv, &i, 2);

            // The maths functions are in libc
            if (strcmp(lib, "m") == 0) {
                continue;
            }
            // Kept in its place among the files: the order matters to vlink
            sources[n_sources++] = concat("-l", lib);
        }
        else if (strncmp(a, "-Wl,", 4) == 0) {
            add_commas(&ld_opts, &n_ld_opts, a + 4);
        }
        else if (strncmp(a, "-Wa,", 4) == 0) {
            add_commas(&as_opts, &n_as_opts, a + 4);
        }
        else if (strncmp(a, "-Wc,", 4) == 0) {
            add_commas(&cc_opts, &n_cc_opts, a + 4);
        }
        else if (strncmp(a, "-w", 2) == 0) {
            // (also ACK's -wa, -wo ... in Minix's Makefiles)
            add(&cc_opts, &n_cc_opts, "-dontwarn=-1");
        }
        else if (strcmp(a, "-i") == 0) {
            // ACK's separate instruction and data: programs here are one
        }
        else if (strcmp(a, "-Werror") == 0) {
            add(&cc_opts, &n_cc_opts, "-warnings-as-errors");
        }
        else if ((strcmp(a, "-ansi") == 0) || (strcmp(a, "-std=c89") == 0) ||
                 (strcmp(a, "-std=c90") == 0) || (strcmp(a, "-std=gnu89") == 0) ||
                 (strcmp(a, "-std=gnu90") == 0)) {
            add(&cc_opts, &n_cc_opts, "-c89");
        }
        else if (strcmp(a, "-funsigned-char") == 0) {
            add(&cc_opts, &n_cc_opts, "-unsigned-char");
        }
        else if ((strncmp(a, "-std=", 5) == 0) || (strcmp(a, "-g") == 0) ||
                 (strncmp(a, "-g", 2) == 0) || (strcmp(a, "-pipe") == 0) ||
                 (strncmp(a, "-pedantic", 9) == 0) ||
                 (a[1] == 'W') || (a[1] == 'f') || (a[1] == 'm')) {
            // Accepted, for Makefiles written for gcc, but they do nothing
        }
        else {
            fprintf(stderr, PROG ": unknown option %s\n", a);
            usage();
        }
    }

    if (n_sources == n_libs(sources, n_sources)) {
        fprintf(stderr, PROG ": no input files\n");
        usage();
    }
    add(&cc_opts, &n_cc_opts, optimise);

    if ((output != NULL) && (stop_at != STAGE_LINK)) {
        int n_to_build = 0;

        for (int i = 0; i < n_sources; i++) {
            const char *sfx = suffix_of(sources[i]);

            if ((strcmp(sfx, ".c") == 0) || ((stop_at == STAGE_OBJECT) &&
                ((strcmp(sfx, ".s") == 0) || (strcmp(sfx, ".S") == 0) || (strcmp(sfx, ".asm") == 0)))) {
                n_to_build++;
            }
        }
        if (n_to_build > 1) {
            fprintf(stderr, PROG ": -o can't be used with -c, -S or -E and more than one file\n");
            exit(1);
        }
    }

    if (root_opt != NULL) {
        snprintf(root, sizeof(root), "%s", root_opt);
    }
    check_root();

    // Remove the temporary files if stopped (unless run with these ignored, in the background)
    if (signal(SIGINT, SIG_IGN) != SIG_IGN) {
        signal(SIGINT, on_signal);
    }
    if (signal(SIGHUP, SIG_IGN) != SIG_IGN) {
        signal(SIGHUP, on_signal);
    }
    signal(SIGTERM, on_signal);

    for (int i = 0; i < n_sources; i++) {
        const char *src = sources[i];
        const char *sfx = suffix_of(src);
        int is_c = (strcmp(sfx, ".c") == 0);
        int is_asm = (strcmp(sfx, ".s") == 0) || (strcmp(sfx, ".S") == 0) || (strcmp(sfx, ".asm") == 0);
        const char *s_file;
        const char *o_file;

        if (strncmp(src, "-l", 2) == 0) {
            if (stop_at == STAGE_LINK) {
                add(&ld_inputs, &n_ld_inputs, src);
            }
            continue;
        }

        if (!is_c && !is_asm) {
            // An object or library, for the linker
            if (stop_at == STAGE_LINK) {
                if (!file_exists(src)) {
                    fprintf(stderr, PROG ": %s: no such file\n", src);
                    fail();
                }
                add(&ld_inputs, &n_ld_inputs, src);
            }
            continue;
        }

        if (!file_exists(src)) {
            fprintf(stderr, PROG ": %s: no such file\n", src);
            fail();
        }

        if (is_c) {
            if (stop_at == STAGE_PREPROCESS) {
                if (compile(src, output) != 0) {
                    fail();
                }
                remove_temps();
                continue;
            }

            if (stop_at == STAGE_ASSEMBLER) {
                s_file = (output != NULL) ? output : base_with(src, ".s");
            }
            else {
                s_file = new_temp(".s");
            }
            if (compile(src, s_file) != 0) {
                if (stop_at == STAGE_ASSEMBLER) {
                    unlink(s_file);
                }
                fail();
            }
            if (stop_at == STAGE_ASSEMBLER) {
                continue;
            }
        }
        else {
            if (stop_at < STAGE_OBJECT) {
                // Nothing to do to an assembler file before assembling
                continue;
            }
            s_file = src;
        }

        if (stop_at == STAGE_OBJECT) {
            o_file = (output != NULL) ? output : base_with(src, ".o");
        }
        else {
            o_file = new_temp(".o");
        }
        if (assemble(s_file, o_file) != 0) {
            fail();
        }
        add(&ld_inputs, &n_ld_inputs, o_file);
    }

    if (stop_at == STAGE_LINK) {
        if (link_program() != 0) {
            fail();
        }
    }

    remove_temps();
    return 0;
}
