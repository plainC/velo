/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file main_emit.c
 * @brief Executable: C emission, link libraries and include flags.
 *
 * --emit-c and its check, --link-libs, --include-flags, --emit-lib and
 * --emit-module.
 */

#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_MSC_VER)
#include <errno.h>
#include <fcntl.h>    /* _O_CREAT, _O_EXCL: the temp file */
#include <io.h>       /* _dup, _dup2: the compiler's stdout; _sopen_s */
#include <process.h>  /* _spawnvp: --check runs cl */
#include <share.h>    /* _SH_DENYNO */
#include <stdint.h>   /* intptr_t, _spawnvp's status */
#include <sys/stat.h> /* _S_IREAD, _S_IWRITE */
#elif !defined(_WIN32)
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "velo/cli.h"
#include "velo/config.h" /* VELO_CONFIG_SCHEDULER_STACK_BYTES (Windows row) */
#include "velo/file.h"   /* velo_file_stat: run_include_flags' header probe
                          — the platform-abstracted seam, NOT a bare
                          stat/S_ISDIR (the recorded MSVC class; the bare
                          spelling's <sys/stat.h> also sat in the
                          POSIX-only include block, which the win_build
                          gate caught within ONE SLICE of existing) */
#include "velo/core/dynlib.h" /* lib + include candidates per alias */
#include "velo/lang/codegen.h"
#include "velo/lang/diag.h"
#include "velo/lang/loader.h"
#include "velo/lang/meta.h"   /* velo_lang_meta_extern: a binding's lib= */
#include "velo/lang/native.h" /* a @native row's lib */
#include "velo/lang/prune.h"  /* velo_lang_prune_apply */
#include "velo/lang/string.h" /* velo_lang_string_unescape: the lib= literal */
#include "velo/lang/value.h"
#include "velo/text_out.h"
#include "velo/types.h" /* velo_task_status_t, velo_message_envelope_t */

#include "main_internal.h"

#if defined(_MSC_VER) || !defined(_WIN32)
/* Append the flags of file @p ff to @p argv (from *@p n; @p cap slots, the
 * last five kept for the caller's tail), the strings in @p flagbuf. One flag
 * per line, `#` comments, blanks, each line word-split, exactly as the
 * file's other readers do (parity.sh's `tr`+unquoted expansion,
 * run_tests.py's .split()): a reader that treated a two-flag line as one
 * argv entry would report a compiler usage error as "the emitted C does not
 * compile". Every degrade is LOUD: a dropped flag is a laxer check that reads
 * as green. */
static bool
check_read_flags(const char *ff, char **argv, int cap, int *n, char *flagbuf,
                 size_t bufcap)
{
    FILE *f = fopen(ff, "r");
    if (f == NULL) {
        velo_text_printf(stderr, "velo: --check: cannot open %s\n", ff);
        return false;
    }
    size_t off = 0;
    char line[256];
    while (fgets(line, sizeof line, f) != NULL) {
        char *hash = strchr(line, '#');
        if (hash != NULL) {
            *hash = '\0';
        }
        for (char *p = strtok(line, " \t\r\n"); p != NULL;
             p = strtok(NULL, " \t\r\n")) {
            size_t l = strlen(p);
            if (*n >= cap - 5) {
                fclose(f);
                velo_text_printf(
                    stderr, "velo: --check: too many flags in %s (max %d)\n",
                    ff, cap - 6);
                return false;
            }
            if (off + l + 1 > bufcap) {
                fclose(f);
                velo_text_printf(
                    stderr, "velo: --check: flags file too large: %s\n", ff);
                return false;
            }
            memcpy(flagbuf + off, p, l + 1);
            argv[(*n)++] = flagbuf + off;
            off += l + 1;
        }
    }
    fclose(f);
    return true;
}
#endif

#if defined(_MSC_VER) || !defined(_WIN32)
/* Run the C compiler @p argv[0] over @p argv (@p n entries, NULL-terminated)
 * with no shell, and wait. 0 when it exits 0; else 1, the reason on stderr as
 * `velo: <mode>: ...`: @p fail_what for a nonzero exit, @p hint after a
 * compiler that cannot be found. */
int
emit_cc_run(char **argv, int n, const char *mode, const char *fail_what,
            const char *hint)
{
#if defined(_MSC_VER)
    /* _spawnvp joins its vector with spaces: an argument with a space, a tab
     * or a quote is quoted, its quotes and the backslashes before them
     * escaped (the CRT's parsing rule). */
    size_t qcap = 0;
    for (int i = 0; i < n; i++) {
        qcap += 3 + 2 * strlen(argv[i]);
    }
    char *qbuf = malloc(qcap);
    char **qargv = malloc(((size_t)n + 1) * sizeof *qargv);
    if (qbuf == NULL || qargv == NULL) {
        free(qbuf);
        free(qargv);
        velo_text_printf(stderr, "velo: %s: out of memory\n", mode);
        return 1;
    }
    size_t qoff = 0;
    for (int i = 0; i < n; i++) {
        const char *a = argv[i];
        if (strpbrk(a, " \t\"") == NULL && a[0] != '\0') {
            qargv[i] = (char *)a;
            continue;
        }
        char *q = qbuf + qoff;
        size_t k = 0;
        q[k++] = '"';
        size_t bs = 0;
        for (const char *c = a; *c != '\0'; c++) {
            if (*c == '\\') {
                bs++;
            } else if (*c == '"') {
                for (size_t b = 0; b < bs + 1; b++) {
                    q[k++] = '\\';
                }
                bs = 0;
            } else {
                bs = 0;
            }
            q[k++] = *c;
        }
        for (size_t b = 0; b < bs; b++) {
            q[k++] = '\\';
        }
        q[k++] = '"';
        q[k++] = '\0';
        qargv[i] = q;
        qoff += k;
    }
    qargv[n] = NULL;
    /* cl writes its diagnostics to stdout, which may carry an emitted unit:
     * the child gets stderr in its place. */
    fflush(stdout);
    int saved = _dup(1);
    if (saved < 0 || _dup2(2, 1) != 0) {
        velo_text_printf(stderr, "velo: %s: cannot redirect stdout\n", mode);
        if (saved >= 0) {
            _close(saved);
        }
        free(qbuf);
        free(qargv);
        return 1;
    }
    // NOLINTNEXTLINE(clang-analyzer-optin.taint.GenericTaint)
    intptr_t code = _spawnvp(_P_WAIT, argv[0], (const char *const *)qargv);
    int spawn_errno = errno;
    free(qbuf);
    free(qargv);
    fflush(stdout);
    int restored = _dup2(saved, 1);
    _close(saved);
    if (restored != 0) {
        velo_text_printf(stderr, "velo: %s: cannot restore stdout\n", mode);
        return 1;
    }
    errno = spawn_errno;
    if (code == -1) {
        if (errno == ENOENT) {
            velo_text_printf(stderr,
                             "velo: %s: C compiler '%s' not found: %s\n", mode,
                             argv[0], hint);
        } else {
            velo_text_printf(stderr,
                             "velo: %s: cannot run the C compiler '%s'\n", mode,
                             argv[0]);
        }
        return 1;
    }
    if (code != 0) {
        velo_text_printf(stderr, "velo: %s: %s (compiler exit status %d)\n",
                         mode, fail_what, (int)code);
        return 1;
    }
    return 0;
#else
    (void)n;
    pid_t pid = fork();
    if (pid == 0) {
        /* argv[0] IS env-derived ($VELO_CC/$CC), and executing it is this
         * feature's purpose — the user picks their own compiler, the same
         * trust model as make. No shell parses anything (execvp takes the
         * vector verbatim), and the process runs as the user who set the
         * variable, so there is no privilege boundary for taint to cross. */
        // NOLINTNEXTLINE(clang-analyzer-optin.taint.GenericTaint)
        execvp(argv[0], argv);
        _exit(127); /* compiler not found */
    }
    if (pid < 0) {
        velo_text_printf(stderr, "velo: %s: fork failed\n", mode);
        return 1;
    }
    int st = 0;
    if (waitpid(pid, &st, 0) < 0) {
        velo_text_printf(stderr, "velo: %s: waitpid failed\n", mode);
        return 1;
    }
    if (st != 0) {
        if (WIFSIGNALED(st)) {
            velo_text_printf(stderr,
                             "velo: %s: the C compiler was killed by signal "
                             "%d\n",
                             mode, WTERMSIG(st));
            return 1;
        }
        int code = WIFEXITED(st) ? WEXITSTATUS(st) : st;
        if (code == 127) {
            velo_text_printf(stderr,
                             "velo: %s: C compiler '%s' not found (%s)\n", mode,
                             argv[0], hint);
        } else {
            velo_text_printf(stderr, "velo: %s: %s (compiler exit status %d)\n",
                             mode, fail_what, code);
        }
        return 1;
    }
    return 0;
#endif
}
#endif

#if defined(_MSC_VER)
/* --emit-c --check on an MSVC-built velo: the POSIX check's contract (below)
 * through cl. The compiler is $VELO_CC, else $CC, else `cl` from PATH, so a
 * Developer prompt (or either variable) supplies it and its environment; the
 * flags are tools/codegen_parity_msvc.cflags, `/Zs` syntax-only. No shell:
 * _spawnvp takes the vector, each argument quoted the way the CRT's own
 * command-line parser splits it back. */
static int
emit_c_check(const char *cpath)
{
    const char *env_ff = getenv("VELO_CHECK_CFLAGS_FILE");
    const char *env_inc = getenv("VELO_CHECK_INCLUDE");
    const char *ff = (env_ff != NULL && env_ff[0] != '\0')
                         ? env_ff
                         : VELO_CHECK_CFLAGS_FILE_DEFAULT;
    const char *inc = (env_inc != NULL && env_inc[0] != '\0')
                          ? env_inc
                          : VELO_CHECK_INCLUDE_DEFAULT;
    velo_file_info_t info;
    if (velo_file_stat(ff, &info) != VELO_SUCCESS || !info.is_file) {
        velo_text_printf(stderr,
                         "velo: --check: cannot read the flags file %s "
                         "(set VELO_CHECK_CFLAGS_FILE)\n",
                         ff);
        return 1;
    }
    if (velo_file_stat(inc, &info) != VELO_SUCCESS || !info.is_dir) {
        velo_text_printf(stderr,
                         "velo: --check: cannot read the include dir %s "
                         "(set VELO_CHECK_INCLUDE)\n",
                         inc);
        return 1;
    }
    char flagbuf[4096];
    char *argv[80];
    int n = 0;
    const char *cc = getenv("VELO_CC");
    if (cc == NULL || cc[0] == '\0') {
        cc = getenv("CC");
    }
    argv[n++] = (char *)((cc != NULL && cc[0] != '\0') ? cc : "cl");
    argv[n++] = (char *)"/nologo";
    if (!check_read_flags(ff, argv, (int)(sizeof argv / sizeof argv[0]), &n,
                          flagbuf, sizeof flagbuf)) {
        return 1;
    }
    argv[n++] = (char *)"/Zs";
    argv[n++] = (char *)"/I";
    argv[n++] = (char *)inc;
    argv[n++] = (char *)cpath;
    argv[n] = NULL;
    return emit_cc_run(argv, n, "--check", "the emitted C does not compile",
                       "run from a Developer prompt, or set VELO_CC or CC");
}
#elif !defined(_WIN32)
/* --emit-c --check: compile the C at @p cpath, syntax-only, with the SAME
 * flags file the parity suite uses — so the check can be neither laxer nor
 * stricter than the gates (tools/codegen_parity.cflags' own rule). This
 * exists because `--emit-c` alone EXITS 0 ON C THAT DOES NOT COMPILE — an
 * emission-only check cannot see that class by construction, and it has
 * enabled four recorded defect classes (this check's own origin, the
 * depth-64 reachability ceiling, the apps gate's reason, a mangle miss).
 *
 * A missing cflags file or include dir FAILS, never degrades to a laxer
 * check — a silently-weakened gate reads as green (the scratch-root
 * lesson). Both paths are dev-tree defaults baked in at build time and
 * overridable ($VELO_CHECK_CFLAGS_FILE / $VELO_CHECK_INCLUDE). */
static int
emit_c_check(const char *cpath)
{
    const char *env_ff = getenv("VELO_CHECK_CFLAGS_FILE");
    const char *env_inc = getenv("VELO_CHECK_INCLUDE");
    const char *ff = (env_ff != NULL && env_ff[0] != '\0')
                         ? env_ff
                         : VELO_CHECK_CFLAGS_FILE_DEFAULT;
    const char *inc = (env_inc != NULL && env_inc[0] != '\0')
                          ? env_inc
                          : VELO_CHECK_INCLUDE_DEFAULT;
    if (access(ff, R_OK) != 0) {
        velo_text_printf(stderr,
                         "velo: --check: cannot read the flags file %s "
                         "(set VELO_CHECK_CFLAGS_FILE)\n",
                         ff);
        return 1;
    }
    if (access(inc, R_OK | X_OK) != 0) {
        velo_text_printf(stderr,
                         "velo: --check: cannot read the include dir %s "
                         "(set VELO_CHECK_INCLUDE)\n",
                         inc);
        return 1;
    }
    /* NO SHELL, deliberately: the flags file and include dir are
     * env-overridable paths, so a caller-influenced byte never rides a
     * command string — use an argv vector instead of quoting (this comment is
     * the invariant's only home). $CC is exec'd directly, exactly as make
     * would. */
    char flagbuf[4096];
    char *argv[80];
    int n = 0;
    const char *cc = getenv("CC");
    argv[n++] = (char *)((cc != NULL && cc[0] != '\0') ? cc : "cc");
    if (!check_read_flags(ff, argv, (int)(sizeof argv / sizeof argv[0]), &n,
                          flagbuf, sizeof flagbuf)) {
        return 1;
    }
    argv[n++] = (char *)"-fsyntax-only";
    argv[n++] = (char *)"-I";
    argv[n++] = (char *)inc;
    argv[n++] = (char *)cpath;
    argv[n] = NULL;
    return emit_cc_run(argv, n, "--check", "the emitted C does not compile",
                       "set CC");
}
#endif

#if defined(_MSC_VER) || !defined(_WIN32)
/* A temp file for --check and --emit-exe (@p mode names the flag in a
 * message): a fresh `.c` path in @p path (the suffix is what makes
 * the compiler treat it as C), opened for write and read-back, or NULL with
 * the reason said. POSIX: $TMPDIR (a sandbox may grant only it), else /tmp,
 * through mkstemps (BSD/glibc, for the suffix); an emitted program is small
 * text (61 KB at the corpus max), inside the tmpfs exemption. MSVC: %TEMP%,
 * a pid-and-counter name opened exclusively through _sopen_s (O_EXCL), so a
 * race loses loudly and a taken name retries. */
FILE *
emit_tmpfile(char *path, size_t cap, const char *mode)
{
#if defined(_MSC_VER)
    const char *tdir = getenv("TEMP");
    if (tdir == NULL || tdir[0] == '\0') {
        tdir = ".";
    }
    /* The name is the pid and a per-process counter: _mktemp_s checks a name
     * WITHOUT the `.c`, so two calls would be handed one name and the second
     * would find the first's file. O_EXCL decides; a collision tries the next
     * counter. */
    static unsigned seq;
    FILE *f = NULL;
    for (int attempt = 0; attempt < 64 && f == NULL; attempt++) {
        int n = snprintf(path, cap, "%s\\velo_emit_%d_%u.c", tdir, _getpid(),
                         seq++);
        if (n <= 0 || (size_t)n >= cap) {
            break;
        }
        int fd = -1;
        errno_t rc =
            _sopen_s(&fd, path, _O_CREAT | _O_EXCL | _O_RDWR | _O_BINARY,
                     _SH_DENYNO, _S_IREAD | _S_IWRITE);
        if (rc == 0) {
            f = _fdopen(fd, "w+b");
            if (f == NULL) {
                _close(fd);
                (void)remove(path);
            }
            break;
        }
        if (rc != EEXIST) {
            break;
        }
    }
    if (f == NULL) {
        velo_text_printf(stderr, "velo: %s: cannot create a temp file\n", mode);
    }
    return f;
#else
    const char *tdir = getenv("TMPDIR");
    if (tdir == NULL || tdir[0] == '\0') {
        tdir = "/tmp";
    }
    if (snprintf(path, cap, "%s/velo_emit_XXXXXX.c", tdir) >= (int)cap) {
        velo_text_printf(stderr, "velo: %s: temp path too long\n", mode);
        return NULL;
    }
    int fd = mkstemps(path, 2);
    if (fd < 0) {
        velo_text_printf(stderr, "velo: %s: cannot create a temp file\n", mode);
        return NULL;
    }
    FILE *f = fdopen(fd, "w+");
    if (f == NULL) {
        velo_text_printf(stderr, "velo: %s: cannot open the temp file\n", mode);
        close(fd);
        (void)unlink(path);
    }
    return f;
#endif
}
#endif

/* Load + type-check a .velo program and emit C for it to stdout (--emit-c),
 * without running it. */
/* Does this program bind anything from the runtime header @p header (a
 * HOST-symbol `@extern` row: velo/tls.h, velo/metal.h)?
 *
 * THE SECOND RUNTIME ROW, and it is the CBLAS row's argument in a different
 * shape. The `tls` module's `@extern` rows are HOST-symbol
 * rows — `velo_tls_*` live in `libvelo_lib`, which every emitted program links
 * — so they carry no `lib=` and the alias walk below can never see them. But
 * `libvelo_lib`'s TLS arm calls OpenSSL, so a program that reaches it needs
 * `-lssl -lcrypto` on its link line, and without a row here the emitted C
 * compiles perfectly and dies at the link on an undefined `SSL_new` with no
 * tool able to say why — exactly the failure DEC-T6-5(a) describes for
 * `cblas_saxpy`.
 *
 * PROGRAM-DERIVED, not build-derived: the test is whether THIS program binds
 * the header, so a program with no TLS in it gets no row (the --link-libs
 * refinement's rule). The header SPELLING
 * is the key because that is what the emitted C actually `#include`s, and it
 * is the same string the binding author writes — a symbol-prefix test
 * (`velo_tls_`) would be a second, looser spelling of the same fact.
 * `ext.header` is a quote-INCLUDED slice, so it is unescaped through the
 * same function the `lib=` walk below uses, for the same reason: one parse,
 * one authority.
 *
 * Two rows rather than one because OpenSSL ships two libraries and the shim
 * calls into both (`SSL_*` from libssl, `ERR_*`/`X509_*` from libcrypto). */
static bool
program_binds_header(const velo_ast_node_t *prog, const char *header)
{
    for (size_t i = 0; i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (d->kind != VELO_AST_TASK_DECL || d->b != NULL) {
            continue;
        }
        velo_lang_meta_extern_t ext;
        if (velo_lang_meta_extern(d, &ext, NULL) != VELO_SUCCESS ||
            ext.header == NULL) {
            continue;
        }
        char *hdr = NULL;
        size_t n = 0;
        if (!velo_lang_string_unescape(ext.header, ext.header_len, &hdr, &n)) {
            continue;
        }
        bool hit = strcmp(hdr, header) == 0;
        free(hdr);
        if (hit) {
            return true;
        }
    }
    return false;
}

/* THE LINK-LINE DIALECT. An MSVC-built velo links MSVC-built runtime
 * libraries, which only link.exe consumes, so its rows are link.exe
 * arguments (a caller puts them after cl's `/link`) and its include rows cl's
 * `/I`; every other build speaks the GNU driver's. Every row is printed
 * through these four, so no row spells its own dialect. */
static void
link_row_lib(FILE *out, const char *name)
{
#if defined(_MSC_VER)
    const char *base = velo_dynlib_import_lib(name);
    if (base != NULL) {
        fprintf(out, "%s.lib\n", base); /* text-eol: data */
    }
#else
    fprintf(out, "-l%s\n", name); /* text-eol: data */
#endif
}

static void
link_row_libdir(FILE *out, const char *dir)
{
#if defined(_MSC_VER)
    fprintf(out, "/LIBPATH:%s\n", dir); /* text-eol: data */
#else
    fprintf(out, "-L%s\n", dir); /* text-eol: data */
#endif
}

#if defined(_WIN32)
static void
link_row_stack(FILE *out, unsigned bytes)
{
#if defined(_MSC_VER)
    fprintf(out, "/STACK:%u\n", bytes); /* text-eol: data */
#else
    fprintf(out, "-Wl,--stack,%u\n", bytes); /* text-eol: data */
#endif
}
#endif

static void
include_row(FILE *out, const char *dir)
{
#if defined(_MSC_VER)
    fprintf(out, "/I%s\n", dir); /* text-eol: data */
#else
    fprintf(out, "-isystem%s\n", dir); /* text-eol: data */
#endif
}

/* True when <dir>/lib<spec><suffix> is a regular file: the library the
 * linker would open for -l<spec>. */
static bool
libdir_has(const char *dir, const char *spec, const char *suffix)
{
    char lib[VELO_FILE_PATH_MAX];
    velo_file_info_t info;
    return snprintf(lib, sizeof lib, "%s/lib%s%s", dir, spec, suffix) <
               (int)sizeof lib &&
           velo_file_stat(lib, &info) == VELO_SUCCESS && info.is_file;
}

/* --link-libs: the linker flags the EMITTED C needs, one per line.
 *
 * The emitted C `#include`s each `@extern`'s header and calls the symbol
 * directly, leaving the library to the linker — so something has to tell the
 * linker. That something is the program's own `lib=` values, which is why this
 * is derived here rather than listed in a harness: a second list drifts.
 *
 * ALIASES only, and that is the whole rule rather than a limitation. An alias
 * (`lib="m"`, `lib="sqlite3"`) exists precisely because it names a system
 * library the way a linker flag does, with no portable filename to write; a
 * `lib=` PATH is a dlopen target for the VM and has no `-l` form, so it stays
 * the user's own linker problem. velo_dynlib_lib_candidates is asked which is
 * which, so the ONE alias table decides — there is no second list to disagree
 * with it.
 *
 * `c` is skipped: every C program links its runtime already, and emitting
 * `-lc` ahead of the implicit one is at best noise.
 *
 * **NOT PURELY PROGRAM-DERIVED SINCE T6-2 (DEC-T6-5(a)).** The paragraph above
 * was the whole rule until velo grew an optional dependency of its OWN that
 * the emitted C has to link: the tensor kernels' CBLAS delegate lives in
 * `src/velo/lang/tensoraccel.c`, i.e. inside `libvelo_lang_rt`, which every
 * emitted program links — and no program's `@extern` names it, so the walk
 * below could never see it. Without a row here the emitted C compiles
 * perfectly and fails at the link with an undefined `cblas_saxpy` and no tool
 * able to say why. So the flag now answers a slightly wider question — *what
 * must this program's link line carry* — of which the program's own `@extern`
 * aliases are one half and the runtime's build-time dependencies the other.
 * The four harnesses that ask (tools/parity.sh, tools/parity-asan.sh,
 * tools/perf_smoke_run.sh, tests/system/run_tests.py) pick the new row up
 * through the mechanism they already had, including parity.sh's
 * missing-library SKIP probe. Two more link generated units WITHOUT asking —
 * tools/cmake_lib_gate.sh and tools/emit_link_gate.sh take a CMake-built list
 * — and those carry the row in that list instead, beside the `m`/`pthread`/
 * `dl` they already hardcode for the same reason.
 *
 * **PROGRAM-DERIVED AGAIN, AS OF THE --LINK-LIBS REFINEMENT.** DEC-T6-5(a)
 * shipped the row UNCONDITIONALLY on an ON build — every program, tensor or
 * not, was told to `-lopenblas` (measured at DEC-T6-4-2: `velo --link-libs`
 * printed it for a program with no tensor in it at all). That is honest about
 * what `libvelo_lang_rt` links but not about what THIS program's emitted C
 * calls, and it cost a tensor-free program the delegate's startup tax
 * (T6-4-2's pinned pool) for a symbol it will never touch. So the row is
 * conditioned on the same fact the emitted C itself is: whether it actually
 * contains a call that can reach the delegate — cgarray.h's
 * `velo_cgtensor_binop` or `velo_cgtensor_matmul` ONLY, since those are the
 * sole two tensorkern.h kernels that ever call a `velo_tensor_accel_*` entry
 * point (`velo_cgtensor_relu` and `_sum_f`/`_sum_i` call none, so a
 * relu-only or sum-only program must NOT get this row — it never reaches
 * the delegate, and the archive never even extracts `tensoraccel.o` for it).
 * That fact lives nowhere but the emitter, so this runs a throwaway
 * `--emit-c` (the text is discarded into a `tmpfile()`, the sink
 * `test_lang_codegen.c` already uses for exactly this "only the side effect
 * matters" shape) and reads back `velo_lang_codegen_used_tensor_kernel()` —
 * ONE bit the emitter sets at its own kernel-call emission sites, not a
 * second AST walk that could drift from what it actually emitted.
 *
 * A program the backend DECLINES gets no row either, and that is not a
 * special case: the row answers "what does the emitted C need", and a
 * declined program has no emitted C, so it has no needs — silently folding
 * "codegen failed" into "no kernel call" is the honest reading of that rule,
 * not a shortcut. The `@extern`-alias walk below is unaffected either way —
 * it always was independent of whether the program natively compiles.
 *
 * The runtime rows come FIRST, before the program's, purely so that the output
 * is stable under a program edit; nothing about a link line depends on the
 * order of `-l` flags here (the archives are grouped by the harnesses). */
int
run_link_libs(const CliConfig *cli)
{
    velo_lang_loaded_t loaded;
    if (!lang_front_end(cli, &loaded)) {
        return 1;
    }
    /* THE SAME REACHABLE SET THE EMITTED C IS BUILT FROM. This flag answers
     * "what must this program's link line carry", and the answer is a property
     * of the C the backend emits — so it must be read off the same declaration
     * set, or an import's unreached
     * `@extern` row would keep putting a `-l` on the line for a symbol the
     * emitted C never names. ONE authority for both: velo_lang_prune_apply
     * (the codegen path calls it inside codegen_emit; `--link-libs` also walks
     * declarations itself, so it calls it here). Safe to run now: the front
     * end has already checked, which is what expands the tree the walk reads.
     *
     * A failure to prune is reported as a failure of the flag rather than
     * quietly falling back to the whole merged program: the fallback would
     * print a LARGER, wrong-but-plausible link line, which is the one answer
     * nothing downstream could detect.
     *
     * The throwaway emit below runs on this same program while the
     * list is narrowed, which prunes again — harmless, and not an accident:
     * a reachable set is closed under reachability, so the nested apply finds
     * nothing more to drop and swaps nothing. */
    velo_lang_prune_t prune = {0};
    if (velo_lang_prune_apply(loaded.merged, &prune) != VELO_SUCCESS) {
        velo_text_printf(stderr, "velo: --link-libs: out of memory\n");
        velo_lang_loaded_free(&loaded);
        return 1;
    }
    const velo_ast_node_t *unit = loaded.merged;
    /* The runtime rows conditional on the emitted C itself read the emitter's
     * own bits, see the doc comment above. A tmpfile() sink: the text is
     * thrown away. With no sink those rows are unknown, which is said on
     * stderr, and the `@extern`-derived rows below are unaffected. */
    bool emitted = false;
#if (defined(VELO_LANG_HAVE_CBLAS) && VELO_LANG_HAVE_CBLAS) ||                 \
    (defined(VELO_LIB_HAVE_TLS) && VELO_LIB_HAVE_TLS)
    FILE *cg_sink = tmpfile();
    if (cg_sink != NULL) {
        emitted =
            velo_lang_codegen_c(loaded.merged, cg_sink, NULL) == VELO_SUCCESS;
        fclose(cg_sink);
    } else {
        velo_text_printf(stderr, "velo: --link-libs: no temporary file, so the "
                                 "runtime's own rows are missing\n");
    }
#endif
    emit_link_rows(stdout, unit, emitted);
    velo_lang_prune_restore(loaded.merged, &prune);
    velo_lang_loaded_free(&loaded);
    return 0;
}

void
emit_link_rows(FILE *out, const velo_ast_node_t *unit, bool emitted)
{
    (void)emitted; /* a build with neither optional dependency reads no bit */
#if defined(VELO_LANG_HAVE_CBLAS) && VELO_LANG_HAVE_CBLAS
    /* The NAME is handed down from CMake's find_library rather than spelled
     * here: which of `openblas` / `cblas` / `blas` matched is a property of
     * the machine velo was built on, and a literal here would be a second
     * list. */
    if (emitted && velo_lang_codegen_used_tensor_kernel()) {
        link_row_lib(out, VELO_CBLAS_NAME);
    }
#endif
#if defined(_WIN32)
    /* WINSOCK: the runtime row a Windows link line always
     * needs. UNCONDITIONAL, not program-derived like the rows above, and the
     * reason is structural rather than a shortcut: every scheduler's IO wakeup
     * is a loopback socket pair (io.c's WSAPoll backend, velo_ipc_pair), so
     * velo_scheduler_create alone reaches Winsock -- any emitted program that
     * boots an engine needs -lws2_32 whether or not it ever names a socket.
     * The program-derived refinement ("does this program reach ipc.h/io.h")
     * would answer yes for every such program, so it is not spelled. CMake
     * consumers get it from velo_core's PUBLIC link instead. */
    link_row_lib(out, "ws2_32");
    /* THE MAIN THREAD'S STACK, also unconditional: core 0 runs on it, and an
     * emitted program gives it the stack every core the runtime starts has
     * (VELO_CONFIG_SCHEDULER_STACK_BYTES), where Windows' default is 1 MiB
     * (MSVC) or 2 MiB (MinGW). The rows are a GNU linker's, as -lws2_32 is;
     * an MSVC-built velo prints `/STACK:<bytes>` (link_row_stack). */
    link_row_stack(out, (unsigned)VELO_CONFIG_SCHEDULER_STACK_BYTES);
#endif
#if defined(VELO_LIB_HAVE_TLS) && VELO_LIB_HAVE_TLS
    /* See program_binds_header above, which also answers for a program the
     * backend declines; the emitter's bit adds the parking natives, which leave
     * no `@extern` to walk. Unconditional aliases (never a path), so they need
     * no velo_dynlib_lib_candidates test the way a `lib=` value does. */
    if (program_binds_header(unit, "velo/tls.h") ||
        (emitted && velo_lang_codegen_used_tls())) {
#if defined(VELO_TLS_LIB_DIR)
        /* An OpenSSL the compiler does not search for by itself. */
        link_row_libdir(out, VELO_TLS_LIB_DIR);
#endif
        link_row_lib(out, "ssl");
        link_row_lib(out, "crypto");
#if defined(_WIN32)
        /* A STATIC libcrypto's own system dependencies (its
         * pkg-config Libs.private, src/CMakeLists.txt's OpenSSL::Crypto note),
         * AFTER -lcrypto because GNU ld resolves left to right: the
         * -lws2_32 row above came BEFORE libcrypto.a and satisfies none of
         * its references (gai_strerrorA, measured), so ws2_32 is spelled
         * again here rather than de-duplicated. crypt32 is the CAPI store's
         * (CertOpenSystemStoreW & co.). Exactly the two a measured MinGW link
         * of tls_echo.velo's emitted C needed; pkg-config's -lgdi32 was not
         * (CMake still carries it, harmlessly, for the velo targets). */
        link_row_lib(out, "ws2_32");
        link_row_lib(out, "crypt32");
#endif
    }
#endif
#if defined(__APPLE__)
    /* THE METAL SHIM (velo/metal.h, src/velo/lib/metal.m) is Objective-C over
     * two system frameworks, the TLS row's shape: host-symbol rows, so no
     * `lib=` alias names them. One argv token per line, hence `-Wl,`. Off
     * macOS the shim is a stub with no dependency and prints nothing. */
    if (program_binds_header(unit, "velo/metal.h")) {
        fprintf(out, "-Wl,-framework,Metal\n");      /* text-eol: data */
        fprintf(out, "-Wl,-framework,Foundation\n"); /* text-eol: data */
    }
#endif
    const char *seen[32];
    char store[32][64];
    size_t nseen = 0;
    const velo_ast_node_t *prog = unit;
    for (size_t i = 0; i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (d->kind != VELO_AST_TASK_DECL || d->b != NULL) {
            continue;
        }
        /* A `@native` row whose C function lives in a system library (libm
         * for `math`) names its alias in the row: no `@extern` to walk. */
        int nat_row = velo_lang_meta_native_index(d);
        const char *nat_lib =
            nat_row >= 0 ? velo_lang_native_at(nat_row)->lib : NULL;
        char *spec = NULL;
        size_t n = 0;
        if (nat_lib != NULL) {
            n = strlen(nat_lib);
            spec = malloc(n + 1);
            if (spec == NULL) {
                continue;
            }
            memcpy(spec, nat_lib, n + 1);
        } else {
            velo_lang_meta_extern_t ext;
            if (velo_lang_meta_extern(d, &ext, NULL) != VELO_SUCCESS ||
                ext.lib == NULL) {
                continue;
            }
            /* Unescaped through the SAME function the VM's descriptor
             * builder uses on this field (compiler.c). A hand-rolled
             * quote-strip here was a second parse with different rules: it
             * ignored backslash escapes, so `lib="\\m"` — which unescapes to
             * `m`, an alias, for the VM — was not one to this, and the VM
             * would bind while the native link failed. The comment above
             * claims one authority; that has to be true of the PARSE as well
             * as the table. */
            if (!velo_lang_string_unescape(ext.lib, ext.lib_len, &spec, &n)) {
                continue;
            }
        }
        if (velo_dynlib_lib_candidates(spec) == NULL) {
            free(spec);
            continue; /* a path, not an alias — see above */
        }
        if (strcmp(spec, "c") == 0) {
            free(spec);
            continue;
        }
        bool dup = false;
        for (size_t k = 0; k < nseen; k++) {
            if (strcmp(seen[k], spec) == 0) {
                dup = true;
                break;
            }
        }
        if (dup || nseen >= sizeof seen / sizeof seen[0] ||
            n >= sizeof store[0]) {
            free(spec);
            continue;
        }
        /* A library off the LINKER's path (the CUDA toolkit's
         * libnvrtc) gets its -L first, when this box has it there: the
         * probe is the file the linker would open. */
        const char *const *ldirs = velo_dynlib_libdir_candidates(spec);
        for (size_t d = 0; ldirs != NULL && ldirs[d] != NULL; d++) {
            if (libdir_has(ldirs[d], spec, ".so") ||
                libdir_has(ldirs[d], spec, ".dylib")) {
                link_row_libdir(out, ldirs[d]);
                break;
            }
        }
        link_row_lib(out, spec);
        /* The dedup set needs its OWN storage — `spec` is freed each
         * iteration. Indexed BEFORE the bump, not after. */
        size_t slot = nseen++;
        memcpy(store[slot], spec, n + 1);
        seen[slot] = store[slot];
        free(spec);
    }
}

/* True when <dir>/<header> is a regular file on this box. THE probe the
 * whole flag is built on — see run_include_flags's comment for why it
 * asks about a HEADER rather than the directory. */
static bool
include_dir_has(const char *dir, const char *header)
{
    char probe[VELO_FILE_PATH_MAX];
    velo_file_info_t info;
    if (snprintf(probe, sizeof probe, "%s/%s", dir, header) >=
        (int)sizeof probe) {
        return false;
    }
    return velo_file_stat(probe, &info) == VELO_SUCCESS && info.is_file;
}

/* The printed-directory set. Dedup is per DIRECTORY, on top of the
 * per-ALIAS dedup the walk already does: two DIFFERENT aliases can want
 * the same dir (GIR5 — `girepository-1.0` and `glib-2.0` share glib's
 * two, since <girepository.h> pulls <glib-object.h>), and a repeated
 * -isystem is noise a build log has to explain. Not gate-pinned (the pairing
 * needs the gobject-introspection dev headers, absent on this dev box),
 * but VERIFIED BY HAND with a stubbed GI prefix: three lines out, the
 * GI primary then glib's two, the later alias contributing nothing
 * (the GIR5 review's own probe). */
typedef struct {
    const char *dirs[32];
    char store[32][128];
    size_t count;
} IncludeDirSet;

/* Print the flag for @p dir unless it has been printed already. Overflow
 * PRINTS and forgets rather than dropping: a repeated flag is harmless,
 * a missing one is a compile failure. Unreachable in practice — the
 * dirs come from dynlib's own static table.
 *
 * `-isystem`, NOT `-I`, and the difference is load-bearing rather than
 * cosmetic. Every directory this flag can name belongs to a THIRD-PARTY
 * dependency, and the project compiles emitted C under
 * `-pedantic-errors -Wall -Wextra -Werror` (tools/codegen_parity.cflags)
 * on the stated principle that "a warning in the emitted C is a message
 * about the EMITTER". A diagnostic raised inside somebody else's header
 * is not such a message and there is nothing here to fix in response to
 * it — GTK 4.22's own <gtk/gtkaccessiblehypertext.h> ends a
 * G_DECLARE_FINAL_TYPE with a stray `;`, which is a hard error under
 * -pedantic-errors and made the GTK4 demo's C uncompilable through no
 * fault of the emitter (MEASURED — the whole GTK4-NATIVE leg turned on
 * this one character). Marking these dirs as system headers is the
 * standard mechanism for exactly that. Two costs, both accepted with
 * eyes open:
 *
 * - Search ORDER is unchanged only for prefixes that are not already
 *   standard system dirs — which is all of them EXCEPT pq's bare
 *   /usr/local/include candidate (dynlib.c). `-I` on a standard dir is
 *   ignored by design; `-isystem` is not, and MEASURED on this box it
 *   hoists /usr/local/include ahead of GCC's own include dir (the
 *   stddef.h/#include_next chain). Unreachable here (pq's Debian
 *   candidate wins first) and moot on the BSDs the row exists for
 *   (base clang does NOT search /usr/local/include by default, so
 *   there is no order to disturb — which is also why the row must
 *   stay). A box where that hoist bites would be Linux/GCC with
 *   libpq-fe.h source-installed into /usr/local/include AND a
 *   conflicting libc header planted beside it.
 * - Warnings arising from MACRO EXPANSIONS of those headers into the
 *   emitted C go quiet too (a GTK macro expanding to a questionable
 *   construct in velo-generated code). That is the wanted trade — the
 *   construct is still the third party's, only spliced — but it is a
 *   cost, not nothing.
 *
 * The JOINED spelling (`-isystem<dir>`, no space) is deliberate too:
 * the contract of this flag is ONE ARGV TOKEN PER LINE, and callers
 * that build an argv list from the lines (tests/system/run_tests.py)
 * would hand a separated `-isystem /dir` to the compiler as a single
 * mangled argument. gcc and clang both take the joined form. */
static void
include_dir_emit(FILE *out, IncludeDirSet *set, const char *dir)
{
    for (size_t i = 0; i < set->count; i++) {
        if (strcmp(set->dirs[i], dir) == 0) {
            return;
        }
    }
    include_row(out, dir);
    size_t n = strlen(dir);
    if (set->count >= sizeof set->dirs / sizeof set->dirs[0] ||
        n >= sizeof set->store[0]) {
        return;
    }
    size_t slot = set->count++;
    memcpy(set->store[slot], dir, n + 1);
    set->dirs[slot] = set->store[slot];
}

/* --include-flags: the -isystem sibling of --link-libs (T-INCLUDE — the gap
 * bit twice in one week: GI headers under
 * /usr/include/gobject-introspection-1.0, libpq-fe.h under
 * /usr/include/postgresql, and emitted C for both failed to compile out
 * of the box with no tool to ask). Same walk, same one-authority
 * unescape; the table knows candidate DIRS per alias and THIS function
 * stats <dir>/<header> and prints the first directory that actually
 * CONTAINS the declaration's own header (review: a dir-exists probe
 * printed -I/usr/local/include on any box where that empty dir exists —
 * a confidently wrong flag injecting a prefix ahead of the system
 * headers; the header name was already in ext.header, so asking the
 * right question costs no new table column, and it is what makes the
 * BSD /usr/local/include candidate safe to KEEP).
 *
 * An alias can need MORE THAN ONE dir (GIR5): GLib's <glib.h> sits
 * under a fixed prefix while the glibconfig.h it includes is generated
 * into an arch libdir, and neither flag alone compiles anything. Once
 * the declaration's own header is found, each of the alias's COMPANION
 * groups is probed the same way — first candidate holding that group's
 * MARKER header wins — so the multi-dir answer keeps the single-dir
 * safety argument exactly: a wrong-arch candidate costs a stat, never a
 * confidently wrong -isystem. This is what opened the automated native gate
 * for GI programs. */
int
run_include_flags(const CliConfig *cli)
{
    velo_lang_loaded_t loaded;
    if (!lang_front_end(cli, &loaded)) {
        return 1;
    }
    /* The reachable set, for --link-libs's reason in the -isystem half: an
     * include directory is needed only for a header the emitted C actually
     * includes, and that is the pruned declaration set.
     * Same one authority (velo_lang_prune_apply), same refusal rather
     * than a silently wider fallback. */
    velo_lang_prune_t prune = {0};
    if (velo_lang_prune_apply(loaded.merged, &prune) != VELO_SUCCESS) {
        velo_text_printf(stderr, "velo: --include-flags: out of memory\n");
        velo_lang_loaded_free(&loaded);
        return 1;
    }
    emit_include_rows(stdout, loaded.merged);
    velo_lang_prune_restore(loaded.merged, &prune);
    velo_lang_loaded_free(&loaded);
    return 0;
}

void
emit_include_rows(FILE *out, const velo_ast_node_t *prog)
{
    const char *seen[32];
    char store[32][64];
    size_t nseen = 0;
    IncludeDirSet printed = {{NULL}, {{0}}, 0};
    for (size_t i = 0; i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (d->kind != VELO_AST_TASK_DECL || d->b != NULL) {
            continue;
        }
        velo_lang_meta_extern_t ext;
        if (velo_lang_meta_extern(d, &ext, NULL) != VELO_SUCCESS ||
            ext.lib == NULL) {
            continue;
        }
        char *spec = NULL;
        size_t n = 0;
        if (!velo_lang_string_unescape(ext.lib, ext.lib_len, &spec, &n)) {
            continue;
        }
        const char *const *dirs = velo_dynlib_include_candidates(spec);
        if (dirs == NULL) {
            free(spec);
            continue; /* default-path alias, or a path lib= */
        }
        bool dup = false;
        for (size_t k = 0; k < nseen; k++) {
            if (strcmp(seen[k], spec) == 0) {
                dup = true;
                break;
            }
        }
        if (dup || nseen >= sizeof seen / sizeof seen[0] ||
            n >= sizeof store[0]) {
            free(spec);
            continue;
        }
        char *hdr = NULL;
        size_t hn = 0;
        if (ext.header != NULL &&
            velo_lang_string_unescape(ext.header, ext.header_len, &hdr, &hn)) {
            /* Strip the <...> / "..." the attribute spells. */
            const char *hname = hdr;
            if (hn >= 2 && ((hdr[0] == '<' && hdr[hn - 1] == '>') ||
                            (hdr[0] == '"' && hdr[hn - 1] == '"'))) {
                hdr[hn - 1] = '\0';
                hname++;
            }
            for (size_t c = 0; dirs[c] != NULL; c++) {
                if (!include_dir_has(dirs[c], hname)) {
                    continue;
                }
                include_dir_emit(out, &printed, dirs[c]);
                /* ... and the alias's companion dirs, each by its own
                 * marker header. Only reached once the decl's header
                 * was FOUND: an alias whose primary dir is absent has
                 * no business injecting glib's. A group whose marker
                 * matches NOWHERE prints nothing, silently — a partial
                 * answer (primary only) is DELIBERATE: one -isystem beats
                 * zero, and the downstream signal is the C compiler's
                 * own "glibconfig.h: No such file" naming the exact
                 * missing piece (review-checked). */
                const velo_dynlib_include_companion_t *comp =
                    velo_dynlib_include_companions(spec);
                for (size_t g = 0; comp != NULL && comp[g].marker != NULL;
                     g++) {
                    for (size_t k = 0; comp[g].dirs[k] != NULL; k++) {
                        if (include_dir_has(comp[g].dirs[k], comp[g].marker)) {
                            include_dir_emit(out, &printed, comp[g].dirs[k]);
                            break;
                        }
                    }
                }
                break; /* first candidate that HAS the header wins */
            }
        }
        free(hdr);
        size_t slot = nseen++;
        memcpy(store[slot], spec, n + 1);
        seen[slot] = store[slot];
        free(spec);
    }
}

/* The C symbol prefix (and header guard stem) `--emit-lib` derives from a
 * source path: the basename without its extension. It has to be a valid C
 * identifier, because it becomes one — `mathx.velo` gives `mathx_add`. A path
 * that cannot be one is refused BY NAME rather than sanitized into something
 * the author did not write and cannot predict.
 *
 * Writes at most @p cap-1 bytes; returns false when the stem does not fit or
 * is not an identifier. */
bool
lib_prefix_from_path(const char *path, char *out, size_t cap)
{
    const char *base = path;
    for (const char *p = path; *p != '\0'; p++) {
        if (*p == '/' || *p == '\\') {
            base = p + 1;
        }
    }
    const char *dot = strrchr(base, '.');
    size_t len = dot != NULL ? (size_t)(dot - base) : strlen(base);
    if (len == 0 || len >= cap) {
        return false;
    }
    if (!isalpha((unsigned char)base[0]) && base[0] != '_') {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        if (!isalnum((unsigned char)base[i]) && base[i] != '_') {
            return false;
        }
    }
    memcpy(out, base, len);
    out[len] = '\0';
    return true;
}

/* The basename of @p path — the spelling the emitted unit `#include`s. It is
 * the HEADER PATH's basename, not `<prefix>.h`, so `--emit-lib-header` may
 * both relocate AND rename the header: a unit that included a name nobody
 * wrote is a "No such file or directory" in the HOST's build, pointing at
 * generated code (review-measured with `--emit-lib-header renamed.h`, which
 * exited 0 and emitted `#include "mathkit.h"`). */
static const char *
path_basename(const char *path)
{
    const char *base = path;
    for (const char *p = path; *p != '\0'; p++) {
        if (*p == '/' || *p == '\\') {
            base = p + 1;
        }
    }
    return base;
}

/* True when everything written to stdout so far reached its sink: a buffered
 * write error surfaces only at flush, and a unit that failed to land must
 * never be reported as emitted. */
static bool
stdout_unit_flushed(void)
{
    return fflush(stdout) == 0 && ferror(stdout) == 0;
}

/* `--emit-lib`: the C unit to stdout, the generated header to
 * `--emit-lib-header` or `<stem>.h` beside the source. */
int
run_emit_lib(const CliConfig *cli)
{
    char prefix[VELO_LANG_CODEGEN_LIB_PREFIX_MAX];
    if (!lib_prefix_from_path(cli->script_path, prefix, sizeof prefix)) {
        velo_text_printf(
            stderr,
            "velo: --emit-lib: '%s' does not name a C identifier, and the "
            "file's stem becomes one (its exported functions are "
            "'<stem>_<task>'); rename the file\n",
            cli->script_path);
        return 1;
    }
    /* Default the header beside the source, which is where a build that has
     * not been told otherwise will look for the `#include` the emitted unit
     * carries. */
    char hpath[1024];
    if (cli->emit_lib_header != NULL) {
        if (snprintf(hpath, sizeof hpath, "%s", cli->emit_lib_header) >=
            (int)sizeof hpath) {
            velo_text_printf(stderr,
                             "velo: --emit-lib-header path is too long\n");
            return 1;
        }
        /* The header is WRITTEN, so a path naming the program would destroy
         * the source. Refused by name rather than by the write policy below,
         * which protects an unrelated file but cannot tell this one apart. */
        if (strcmp(hpath, cli->script_path) == 0) {
            velo_text_printf(
                stderr,
                "velo: --emit-lib-header names the source file '%s'; the "
                "header would overwrite it\n",
                cli->script_path);
            return 1;
        }
    } else {
        const char *dot = strrchr(cli->script_path, '.');
        int stem_len = dot != NULL ? (int)(dot - cli->script_path)
                                   : (int)strlen(cli->script_path);
        if (snprintf(hpath, sizeof hpath, "%.*s.h", stem_len,
                     cli->script_path) >= (int)sizeof hpath) {
            velo_text_printf(stderr,
                             "velo: --emit-lib: header path is too long\n");
            return 1;
        }
    }
    /* WRITE-THEN-RENAME, and it is not tidiness. `fopen(hpath, "w")` truncates
     * BEFORE the backend has decided anything, and every codegen-gate refusal
     * (a `main`, no `@export`, an async export) comes after that point — so a
     * failing compile destroyed a hand-written header sitting at the default
     * `<stem>.h` path, and deleting it afterwards made the destruction total.
     * Measured in review. A temp file beside the target means a refusal leaves
     * whatever was there untouched, and it matches the emitter's own posture:
     * the unit and the header are ONE artifact, committed together. */
    char tpath[1024 + 8];
    if (snprintf(tpath, sizeof tpath, "%s.velotmp", hpath) >=
        (int)sizeof tpath) {
        velo_text_printf(stderr, "velo: --emit-lib: header path is too long\n");
        return 1;
    }
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    if (!lang_front_end(cli, &loaded)) {
        return 1;
    }
    velo_lang_codegen_trace_declines(cli->why_not_native);
    if (!open_decline_report_if_requested(cli)) {
        velo_lang_loaded_free(&loaded);
        return 1;
    }
    FILE *hf = fopen(tpath, "w");
    if (hf == NULL) {
        velo_text_printf(stderr, "velo: --emit-lib: cannot write header '%s'\n",
                         hpath);
        velo_lang_codegen_decline_report_close();
        velo_lang_loaded_free(&loaded);
        return 1;
    }
    velo_error_code_t rc = velo_lang_codegen_lib(
        loaded.merged, stdout, hf, prefix, path_basename(hpath), &diag);
    velo_lang_codegen_decline_report_close();
    /* A buffered write error surfaces only at flush/close: a header that
     * failed either is truncated and must never be installed. */
    bool hf_ok = fflush(hf) == 0 && ferror(hf) == 0;
    if (fclose(hf) != 0) {
        hf_ok = false;
    }
    velo_lang_loaded_free(&loaded);
    bool unit_ok = rc != VELO_SUCCESS || stdout_unit_flushed();
    if (rc != VELO_SUCCESS) {
        velo_lang_diag_print(stderr, cli->script_path, VELO_LANG_SEVERITY_ERROR,
                             diag.line, diag.col, diag.msg);
        (void)remove(tpath); /* our own temp, never the caller's file */
        return 1;
    }
    if (!hf_ok) {
        velo_text_printf(
            stderr, "velo: --emit-lib: error writing header '%s'\n", hpath);
        (void)remove(tpath);
        return 1;
    }
    if (!unit_ok) {
        velo_text_printf(stderr,
                         "velo: --emit-lib: error writing the C unit to "
                         "stdout; header '%s' not installed\n",
                         hpath);
        (void)remove(tpath);
        return 1;
    }
    if (rename(tpath, hpath) != 0) {
        velo_text_printf(stderr, "velo: --emit-lib: cannot write header '%s'\n",
                         hpath);
        (void)remove(tpath);
        return 1;
    }
    return 0;
}

/* `--emit-module` (EMB3): the C unit to stdout, and nothing else. The module's
 * NAME is the file's stem, derived by the same function `--emit-lib` uses for
 * its symbol prefix — one copy of "a source path's stem, as a C identifier",
 * because both modes turn that stem into C symbols and a second spelling would
 * accept a filename one mode rejects.
 *
 * There is no header half and so no temp-file/rename dance: the manifest IS
 * the ABI, and a host reaches it either through the CMake-generated static
 * registration unit or through the loader's fixed `velo_module_entry`. */
int
run_emit_module(const CliConfig *cli)
{
    char name[VELO_LANG_CODEGEN_LIB_PREFIX_MAX];
    if (!lib_prefix_from_path(cli->script_path, name, sizeof name)) {
        velo_text_printf(
            stderr,
            "velo: --emit-module: '%s' does not name a C identifier, and "
            "the file's stem becomes the module's name and its manifest "
            "symbol ('velo_module_<stem>'); rename the file\n",
            cli->script_path);
        return 1;
    }
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    if (!lang_front_end(cli, &loaded)) {
        return 1;
    }
    velo_lang_codegen_trace_declines(cli->why_not_native);
    if (!open_decline_report_if_requested(cli)) {
        velo_lang_loaded_free(&loaded);
        return 1;
    }
    velo_error_code_t rc =
        velo_lang_codegen_module(loaded.merged, stdout, name, &diag);
    velo_lang_codegen_decline_report_close();
    velo_lang_loaded_free(&loaded);
    if (rc != VELO_SUCCESS) {
        velo_lang_diag_print(stderr, cli->script_path, VELO_LANG_SEVERITY_ERROR,
                             diag.line, diag.col, diag.msg);
        return 1;
    }
    if (!stdout_unit_flushed()) {
        velo_text_printf(
            stderr,
            "velo: --emit-module: error writing the C unit to stdout\n");
        return 1;
    }
    return 0;
}

int
run_emit_c(const CliConfig *cli)
{
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    if (!lang_front_end(cli, &loaded)) {
        return 1;
    }
    /* --why-not-native: have the gates SAY why they refuse. Set before the
     * compile, and only here — the driver owns the policy, exactly as it does
     * for logging and the diagnostic-severity promotions. */
    velo_lang_codegen_trace_declines(cli->why_not_native);
    if (!open_decline_report_if_requested(cli)) {
        velo_lang_loaded_free(&loaded);
        return 1;
    }
    if (cli->check) {
#if defined(_WIN32) && !defined(_MSC_VER)
        velo_text_printf(stderr,
                         "velo: --check needs a POSIX or an MSVC build of "
                         "velo; compile the emitted C with your own "
                         "toolchain instead\n");
        velo_lang_codegen_decline_report_close();
        velo_lang_loaded_free(&loaded);
        return 1;
#else
        /* Emit into a temp file so the compiler has a path, then stream it
         * to stdout — --emit-c's contract is unchanged whether the check
         * passes or fails; the check only decides the exit status. */
        char cpath[VELO_FILE_PATH_MAX];
        FILE *cf = emit_tmpfile(cpath, sizeof cpath, "--check");
        if (cf == NULL) {
            velo_lang_codegen_decline_report_close();
            velo_lang_loaded_free(&loaded);
            return 1;
        }
        velo_error_code_t rc = velo_lang_codegen_c(loaded.merged, cf, &diag);
        velo_lang_codegen_decline_report_close();
        fflush(cf);
        int out = 0;
        if (rc != VELO_SUCCESS) {
            velo_lang_diag_print(stderr, cli->script_path,
                                 VELO_LANG_SEVERITY_ERROR, diag.line, diag.col,
                                 diag.msg);
            out = 1;
        } else if (fseek(cf, 0L, SEEK_SET) != 0) {
            velo_text_printf(stderr,
                             "velo: --check: cannot rewind the temp file\n");
            out = 1;
        } else {
            char buf[4096];
            size_t nr;
            while ((nr = fread(buf, 1, sizeof buf, cf)) > 0) {
                fwrite(buf, 1, nr, stdout);
            }
            if (!stdout_unit_flushed()) {
                velo_text_printf(
                    stderr,
                    "velo: --emit-c: error writing the C unit to stdout\n");
                out = 1;
            } else {
                out = -1; /* compiled below, once the file is closed */
            }
        }
        fclose(cf);
        if (out == -1) {
            out = emit_c_check(cpath);
        }
        (void)remove(cpath);
        velo_lang_loaded_free(&loaded);
        return out;
#endif
    }
    velo_error_code_t rc = velo_lang_codegen_c(loaded.merged, stdout, &diag);
    velo_lang_codegen_decline_report_close();
    if (rc != VELO_SUCCESS) {
        /* A construct the C backend does not lower yet (the checker accepted
         * it). */
        velo_lang_diag_print(stderr, cli->script_path, VELO_LANG_SEVERITY_ERROR,
                             diag.line, diag.col, diag.msg);
        velo_lang_loaded_free(&loaded);
        return 1;
    }
    velo_lang_loaded_free(&loaded);
    if (!stdout_unit_flushed()) {
        velo_text_printf(
            stderr, "velo: --emit-c: error writing the C unit to stdout\n");
        return 1;
    }
    return 0;
}
