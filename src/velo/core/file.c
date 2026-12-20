/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file file.c
 * @brief Cooperative file reading (see file.h).
 *
 * POSIX: a small read-all coroutine over the IO-multiplexing layer — open
 * non-blocking, read what's available, park via VELO_TASK_IO_WAIT on EAGAIN,
 * resume and read more, until EOF. velo_file_read_all drives it on a private
 * single-core engine. Windows: VELO_TASK_IO_WAIT is unavailable (io.c is a stub
 * there), so velo_file_read_all falls back to a blocking read — behaviourally
 * identical for regular files, which never park.
 */

#include "velo/file.h"

#include <errno.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "velo/core/file_internal.h"
#include "velo/text_out.h"

/* The growing read buffer's floor, used by BOTH platform arms — a
 * non-seekable source reports no size, so the buffer starts here and
 * doubles. Defined above the split; it lived inside the POSIX arm while the
 * Windows one had no reader to size. */
#define VELO_FILE_BUF_MIN 64

/* stdlib/fs.velo's error_kind spells these numbers. */
_Static_assert(VELO_ERROR_FILE_NOT_FOUND == 1403 &&
                   VELO_ERROR_FILE_NO_SPACE == 1409 &&
                   VELO_ERROR_FILE_NOT_SEEKABLE == 1410 &&
                   VELO_ERROR_FILE_WRITE == 1411 &&
                   VELO_ERROR_FILE_SIMULATED == 1412,
               "the IoError codes are part of the language");

/* The code an open, or the path lookup before it, answers for @p err: the
 * kinds of docs/file-api-design.md section 4.5, VELO_ERROR_FILE_OPEN for
 * every other failure. Both arms: the Windows CRT sets the same errno names.
 */
velo_error_code_t
velo_file_open_error(int err)
{
    switch (err) {
    case ENOENT:
        return VELO_ERROR_FILE_NOT_FOUND;
    case EACCES:
    case EPERM:
#ifdef EROFS
    case EROFS:
#endif
        return VELO_ERROR_FILE_PERMISSION;
    case EEXIST:
        return VELO_ERROR_FILE_EXISTS;
    case ENOTDIR:
        return VELO_ERROR_FILE_NOT_DIR;
    case EISDIR:
        return VELO_ERROR_FILE_IS_DIR;
    case ENOTEMPTY:
        return VELO_ERROR_FILE_NOT_EMPTY;
    case ENOSPC:
#ifdef EDQUOT
    case EDQUOT:
#endif
        return VELO_ERROR_FILE_NO_SPACE;
    default:
        return VELO_ERROR_FILE_OPEN;
    }
}

velo_error_code_t
velo_file_errno_code(int err)
{
    return velo_file_open_error(err);
}

/* Shared by both platform arms' velo_file_readdir_rooted (backlog #80 slice
 * 80-3) — the listing shape and its teardown are identical on both, only how
 * it gets FILLED differs. */
void
velo_file_dir_listing_free(velo_dir_listing_t *listing)
{
    if (listing == NULL) {
        return;
    }
    for (size_t i = 0; i < listing->count; i++) {
        free(listing->entries[i].name);
    }
    free(listing->entries);
    listing->entries = NULL;
    listing->count = 0;
}

/* True for a device the runtime owns on every platform: a file root is about
 * files, and these hold none, so it does not fence them. The spelling is exact,
 * so `../dev/null` and a symlink to one stay the root's to judge. */
bool
velo_file_is_device(const char *path)
{
    return strcmp(path, "/dev/null") == 0 || strcmp(path, "/dev/zero") == 0 ||
           strcmp(path, "/dev/urandom") == 0 ||
           strcmp(path, "/dev/random") == 0;
}

/* The device a path segment names, when its stem (the part before the first
 * '.' or ':', trailing spaces dropped) is one: Windows opens "NUL.txt" and
 * "con .x" as the device, whatever the directory. */
static bool
dos_device_stem(const char *seg, size_t len, char *out, size_t cap)
{
    size_t n = 0;
    while (n < len && seg[n] != '.' && seg[n] != ':') {
        n++;
    }
    while (n > 0 && seg[n - 1] == ' ') {
        n--;
    }
    if (n < 3 || n > 7 || n >= cap) {
        return false;
    }
    char up[8];
    for (size_t i = 0; i < n; i++) {
        char c = seg[i];
        if (c >= 'a' && c <= 'z') {
            c = (char)(c - 'a' + 'A');
        }
        up[i] = c;
    }
    up[n] = '\0';
    bool hit = false;
    if (n == 3) {
        hit = strcmp(up, "CON") == 0 || strcmp(up, "PRN") == 0 ||
              strcmp(up, "AUX") == 0 || strcmp(up, "NUL") == 0;
    } else if (n == 4) {
        hit = (strncmp(up, "COM", 3) == 0 || strncmp(up, "LPT", 3) == 0) &&
              up[3] >= '1' && up[3] <= '9';
    } else if (n == 5 &&
               ((strncmp(up, "COM", 3) == 0 || strncmp(up, "LPT", 3) == 0) &&
                (unsigned char)up[3] == 0xC2 &&
                ((unsigned char)up[4] == 0xB9 || (unsigned char)up[4] == 0xB2 ||
                 (unsigned char)up[4] == 0xB3))) {
        hit = true;
    } else if (n == 6) {
        hit = strcmp(up, "CONIN$") == 0;
    } else if (n == 7) {
        hit = strcmp(up, "CONOUT$") == 0;
    }
    if (hit) {
        memcpy(out, up, n + 1);
    }
    return hit;
}

bool
velo_file_dos_device_name(const char *path, char *out, size_t cap)
{
    const char *seg = path;
    for (;;) {
        size_t len = 0;
        while (seg[len] != '\0' && seg[len] != '/' && seg[len] != '\\') {
            len++;
        }
        if (dos_device_stem(seg, len, out, cap)) {
            return true;
        }
        if (seg[len] == '\0') {
            return false;
        }
        seg += len + 1;
    }
}

#ifndef _WIN32

#include <assert.h>
#include <dirent.h> /* opendir/fdopendir/readdir/closedir (backlog #80 80-3) */
#include <errno.h>
#include <fcntl.h>
#include <libgen.h> /* dirname (the write-root-check's parent-dir arm) */
#include <stdatomic.h>
#include <stdio.h>  /* snprintf (root-relative path join) */
#include <string.h> /* strlen/strncmp/memcpy (root prefix check) */
#include <sys/stat.h>
#include <unistd.h>

#include "velo/engine.h"
#include "velo/io.h"
#include "velo/macros.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h" /* velo_worker_attach */
#include "velo/task_stdio.h"    /* velo_stdio_cancelled */
#include "velo/utils/log.h"     /* the active-mechanism log line */

#ifdef __linux__
#include <linux/openat2.h> /* struct open_how, RESOLVE_BENEATH */
#include <sys/syscall.h>   /* SYS_openat2 */
/* glibc spells O_PATH only under _GNU_SOURCE, which this file keeps out
 * (file_nowait.c); its own name for the flag is always there. */
#if !defined(O_PATH) && defined(__O_PATH)
#define O_PATH __O_PATH
#endif
#endif

/* ---------------------------------------------------------------------
 * The file-root sandbox (backlog #80 slice 80-1). See velo_file_set_root's
 * doc comment (file.h) for the contract; this is the mechanism behind it.
 *
 * Linux gets the KERNEL-ENFORCED arm: the root is held open as a directory
 * fd and every checked open resolves BENEATH it via openat2(2)'s
 * RESOLVE_BENEATH, so '..' and an escaping symlink are refused by path
 * resolution itself inside the kernel — the check IS the open, so there is
 * no window between "checked" and "opened" to race. openat2 is invoked
 * through a raw syscall(2) rather than glibc's own wrapper: glibc did not
 * wrap it until relatively recently, so a raw syscall keeps this working on
 * an older glibc where the symbol is simply absent. ENOSYS (a pre-5.6
 * kernel, or a seccomp filter that blocks the syscall number) downgrades
 * this process to the fallback below and logs the downgrade once — it is
 * detected once, at root-configure time, by a cheap self-probe, so the
 * common case never pays a runtime ENOSYS check per open.
 *
 * Every other POSIX platform, and Linux after an ENOSYS downgrade, gets the
 * FALLBACK: canonicalize (realpath) then prefix-compare against the root's
 * own canonical form. THE CAVEAT, stated once here rather than at every call
 * site: between the realpath() and the open() a path component could be
 * replaced by something else (a classic TOCTOU) — there is no portable
 * primitive on these platforms that closes that window the way openat2
 * does. This is DOCUMENTED, not silently accepted: the set-time log line
 * below says which arm is live, and velo_file_root_is_kernel_enforced()
 * lets a caller ask.
 *
 * VELO_FILE_ROOT_FORCE_FALLBACK (read once, at configure time; no --help
 * entry — a diagnostic/test escape hatch, the VELO_BITOPS_FORCE_SOFTWARE
 * precedent) forces this arm even where openat2 works, so the escape-test
 * pins can exercise BOTH mechanisms on a single box regardless of its
 * kernel version.
 */
enum {
    VELO_FILE_ROOT_UNCONFIGURED = 0,
    VELO_FILE_ROOT_CONFIGURING = 1,
    VELO_FILE_ROOT_CONFIGURED = 2
};
/* Only the lazy VELO_FILE_ROOT env path (reachable from many threads at
 * once, in a generated program that spawns work immediately) needs the CAS
 * below; velo_file_set_root itself runs single-threaded from main() before
 * velo_init(), so it drives this straight to CONFIGURED. */
static atomic_int g_file_root_cfg_state = VELO_FILE_ROOT_UNCONFIGURED;
static bool g_file_root_active = false;
static bool g_file_root_kernel = false; /* which mechanism is actually live */
#ifdef __linux__
static int g_file_root_dirfd = -1; /* the held root dirfd (kernel arm) */
#endif
static char *g_file_root_canon = NULL; /* canonical root (fallback arm) */
static atomic_int g_file_root_forced_races = 0; /* the test seam's count */

#ifdef __linux__
/* openat2 answers EAGAIN when a rename or mount anywhere on the system
 * raced a `..` of the walk and it cannot prove the walk stayed beneath the
 * root; the walk is retried, at most this many times. */
#define VELO_FILE_ROOT_RACE_RETRIES 64

/* Take one of the test seam's forced races, if any is left. */
static bool
velo_file_root_take_forced_race(void)
{
    /* A count with no ordering duty: relaxed throughout. */
    int n =
        atomic_load_explicit(&g_file_root_forced_races, memory_order_relaxed);
    while (n > 0) {
        if (atomic_compare_exchange_weak_explicit(&g_file_root_forced_races, &n,
                                                  n - 1, memory_order_relaxed,
                                                  memory_order_relaxed)) {
            return true;
        }
    }
    return false;
}

/* @p path opened by openat2 beneath the root's descriptor with @p how,
 * retried while the kernel answers EAGAIN: the descriptor, or -1 with
 * errno set (EAGAIN once the retries ran out). */
static long
velo_file_root_openat2(const char *path, struct open_how *how)
{
    for (int i = 0;; i++) {
        long fd = -1;
        if (velo_file_root_take_forced_race()) {
            errno = EAGAIN;
        } else {
            fd =
                syscall(SYS_openat2, g_file_root_dirfd, path, how, sizeof *how);
        }
        if (fd >= 0 || errno != EAGAIN || i >= VELO_FILE_ROOT_RACE_RETRIES) {
            return fd;
        }
    }
}
#endif

/* Release whatever the sandbox currently holds and return to "no root". */
static void
velo_file_root_clear(void)
{
#ifdef __linux__
    if (g_file_root_dirfd >= 0) {
        close(g_file_root_dirfd);
        g_file_root_dirfd = -1;
    }
#endif
    free(g_file_root_canon);
    g_file_root_canon = NULL;
    g_file_root_active = false;
    g_file_root_kernel = false;
}

/* Open and validate `path` as the new root; VELO_SUCCESS or
 * VELO_ERROR_FILE_OPEN (the root itself is left cleared on failure — never
 * half-configured, so a bad --file-root argument cannot leave some opens
 * checked and others not). */
static velo_error_code_t
velo_file_root_configure(const char *path)
{
    velo_file_root_clear();

    char *canon = realpath(path, NULL); /* POSIX.1-2008: mallocs the buffer */
    if (canon == NULL) {
        return VELO_ERROR_FILE_OPEN;
    }
    struct stat st;
    if (stat(canon, &st) != 0 || !S_ISDIR(st.st_mode)) {
        free(canon);
        return VELO_ERROR_FILE_OPEN;
    }

    bool kernel = false;
#ifdef __linux__
    int fd = open(canon, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) {
        free(canon);
        return VELO_ERROR_FILE_OPEN;
    }
    g_file_root_dirfd = fd;
    if (getenv("VELO_FILE_ROOT_FORCE_FALLBACK") == NULL) {
        /* Self-probe: resolve "." beneath the just-opened dirfd. Anything
         * but ENOSYS is treated as "the mechanism works" (a transient probe
         * error is not evidence the real opens will fail the same way, and
         * refusing the whole root over it would be worse than trusting the
         * real opens' own error handling from here on). */
        struct open_how how = {0};
        how.flags = O_RDONLY | O_DIRECTORY;
        how.resolve = RESOLVE_BENEATH;
        long probe = syscall(SYS_openat2, fd, ".", &how, sizeof(how));
        if (probe >= 0) {
            close((int)probe);
            kernel = true;
        } else if (errno != ENOSYS) {
            kernel = true;
        } else {
            VELO_WARNING("file root %s: openat2 unavailable (ENOSYS); "
                         "falling back to the path-checked mechanism (see "
                         "docs/file-root.md)",
                         canon);
        }
    }
#endif
    g_file_root_canon = canon;
    g_file_root_kernel = kernel;
    g_file_root_active = true;
    VELO_INFO("file root %s (%s)", canon,
              kernel ? "kernel-enforced"
                     : "path-checked; see the seam's caveat");
    return VELO_SUCCESS;
}

velo_error_code_t
velo_file_set_root(const char *path)
{
    velo_error_code_t rc = path == NULL ? (velo_file_root_clear(), VELO_SUCCESS)
                                        : velo_file_root_configure(path);
    atomic_store_explicit(&g_file_root_cfg_state, VELO_FILE_ROOT_CONFIGURED,
                          memory_order_release);
    return rc;
}

bool
velo_file_root_active(void)
{
    return g_file_root_active;
}

bool
velo_file_root_is_kernel_enforced(void)
{
    return g_file_root_active && g_file_root_kernel;
}

void
velo_file_root_set_resolve_races(int count)
{
    atomic_store(&g_file_root_forced_races, count > 0 ? count : 0);
}

/* The lazy VELO_FILE_ROOT env path (DEC-80-5): consulted by the two checked
 * opens below, exactly once, unless velo_file_set_root already ran (an
 * explicit call — including an explicit NULL — always wins over the
 * environment, and this CAS then simply loses immediately). */
void
velo_file_root_ensure_configured(void)
{
    int expected = VELO_FILE_ROOT_UNCONFIGURED;
    if (!atomic_compare_exchange_strong_explicit(
            &g_file_root_cfg_state, &expected, VELO_FILE_ROOT_CONFIGURING,
            memory_order_acq_rel, memory_order_acquire)) {
        /* Already configured, or another thread is configuring RIGHT NOW —
         * spin for the second case. The window is one getenv plus (at most)
         * one open+stat+probe: microseconds, and this runs once per
         * process, on the first checked open, never per byte. */
        while (atomic_load_explicit(&g_file_root_cfg_state,
                                    memory_order_acquire) ==
               VELO_FILE_ROOT_CONFIGURING) {
            /* deliberately busy */
        }
        return;
    }
    const char *env_root = getenv("VELO_FILE_ROOT");
    if (env_root != NULL) {
        /* An EXPLICITLY SET VELO_FILE_ROOT that fails to activate — empty,
         * nonexistent, or not a directory — is a MISCONFIGURATION, not a
         * silent "unset": DEC-80-5's whole purpose is sandboxing a
         * generated native binary, which has no CLI and therefore no other
         * channel to report through. VELO_WARNING may be a no-op here — an
         * --emit-lib library's host may never call
         * velo_log_set_destination, so g_velo_log_stream is NULL and
         * VELO_LOG discards the message outright — so this writes directly
         * to stderr with a bare fprintf, mirroring what main.c already does
         * for the CLI flag's own failure, rather than depending on
         * log-stream state a host may never configure. An empty value is
         * reported the same way, rather than silently treated as equivalent to
         * unset. */
        if (env_root[0] == '\0') {
            velo_text_printf(stderr, "velo: VELO_FILE_ROOT is set but empty; "
                                     "running UNRESTRICTED\n");
        } else if (velo_file_root_configure(env_root) != VELO_SUCCESS) {
            velo_text_printf(stderr,
                             "velo: VELO_FILE_ROOT=%s could not be opened as a "
                             "directory; running UNRESTRICTED\n",
                             env_root);
            velo_file_root_clear();
        }
    }
    atomic_store_explicit(&g_file_root_cfg_state, VELO_FILE_ROOT_CONFIGURED,
                          memory_order_release);
}

/* True when `resolved` (a realpath result) is the active root or below it. */
static bool
velo_file_root_contains(const char *resolved)
{
    size_t root_len = strlen(g_file_root_canon);
    return strncmp(resolved, g_file_root_canon, root_len) == 0 &&
           (resolved[root_len] == '/' || resolved[root_len] == '\0');
}

/* The answer for a joined path realpath could not resolve (`err` is its
 * errno). The refusal must not depend on whether the target exists, or a
 * sandboxed program probes the host by comparing "not found" with
 * "sandbox": the longest prefix that DOES resolve decides. Outside the root
 * is a refusal whatever is missing below it; only a path whose existing
 * part lies inside the root reports the open error. */
static velo_error_code_t
velo_file_root_missing_answer(const char *joined, int err)
{
    char scratch[VELO_FILE_PATH_MAX];
    size_t n = strlen(joined);
    if (n >= sizeof scratch) {
        return velo_file_open_error(err);
    }
    memcpy(scratch, joined, n + 1);
    char resolved[VELO_FILE_PATH_MAX];
    while (n > 1) {
        char *sep = strrchr(scratch, '/');
        if (sep == NULL) {
            break;
        }
        *sep = '\0';
        n = (size_t)(sep - scratch);
        const char *anc = n == 0 ? "/" : scratch;
        if (realpath(anc, resolved) != NULL) {
            if (!velo_file_root_contains(resolved)) {
                return VELO_ERROR_FILE_DENIED;
            }
            /* The next component exists but did not resolve: a dangling
             * symlink, whose target may lie outside. Refuse it, so the
             * answer never depends on that target. */
            size_t clen = strcspn(joined + n + 1, "/");
            char comp[VELO_FILE_PATH_MAX];
            struct stat lst;
            if (n + 1 + clen < sizeof comp) {
                memcpy(comp, joined, n + 1 + clen);
                comp[n + 1 + clen] = '\0';
                if (lstat(comp, &lst) == 0 && S_ISLNK(lst.st_mode)) {
                    return VELO_ERROR_FILE_DENIED;
                }
            }
            return velo_file_open_error(err);
        }
        if (n == 0) {
            break;
        }
    }
    return velo_file_open_error(err);
}

/* Resolve an already ROOT-JOINED path and prefix-check it against the
 * active root's canonical form — the realpath-then-prefix core shared by
 * the fallback arm below, @ref velo_file_stat_rooted, and (backlog #80
 * slice 80-2) @ref velo_file_root_resolve_path, so this logic has exactly
 * ONE copy rather than a third inline copy per caller.
 *
 * `for_create` is velo_file_root_open's own contract, verbatim: false
 * resolves the WHOLE joined leaf and requires it to already exist (a read);
 * true tolerates an ABSENT leaf (checking its PARENT directory instead — an
 * ordinary create) but, if something IS already there, resolves the FULL
 * leaf and denies outright when that resolve fails — a dangling symlink
 * planted at the create target (B1's fix) — rather than silently letting
 * the caller's own open()/bind() follow it.
 *
 * `resolved` is populated with whatever was actually resolved (the
 * parent's realpath in the "absent leaf" branch, the leaf's otherwise); a
 * caller that needs the RESOLVED path (velo_file_stat_rooted) reads it
 * back, while a caller that only needs pass/fail (velo_file_root_open,
 * velo_file_root_resolve_path) keeps using its own JOINED string instead —
 * so a fresh create lands exactly where the caller intended, never wherever
 * a symlink chain resolved to. */
static velo_error_code_t
velo_file_root_check_joined(const char *joined, bool for_create, char *resolved,
                            size_t resolved_cap)
{
    /* realpath's contract is a PATH_MAX-sized buffer; every caller sizes
     * `resolved` as VELO_FILE_PATH_MAX. This is a security chokepoint, so a
     * future caller with a smaller buffer is a footgun realpath cannot be
     * told about -- assert the invariant rather than trust the comment
     * (the review's nit; the Windows twin already threads its cap through
     * real bounds checks). */
    assert(resolved_cap >= VELO_FILE_PATH_MAX);
    (void)resolved_cap;
    if (for_create) {
        struct stat leaf_st;
        if (lstat(joined, &leaf_st) != 0) {
            /* Nothing at the leaf yet (lstat NEVER follows, so this is a
             * genuine "does not exist", not a dangling symlink — that case
             * is the `else if` below): the ordinary "create a new file"
             * case, where resolving the not-yet-real leaf is impossible —
             * check its PARENT directory instead. */
            char scratch[VELO_FILE_PATH_MAX];
            size_t jn = strlen(joined);
            if (jn >= sizeof scratch) {
                return VELO_ERROR_FILE_OPEN;
            }
            /* dirname() may return a pointer INTO its argument; the copy
             * above is what makes that safe to do after `joined` is still
             * needed by the caller. */
            memcpy(scratch, joined, jn + 1);
            const char *parent = dirname(scratch);
            if (realpath(parent, resolved) == NULL) {
                return velo_file_root_missing_answer(parent, errno);
            }
        } else if (realpath(joined, resolved) == NULL) {
            /* SOMETHING is already at the leaf (lstat found it) but
             * realpath cannot resolve it: a DANGLING SYMLINK planted at the
             * create target — backlog #80 slice 80-1's review (B1). An
             * unresolvable leaf that lstat proves EXISTS is never an
             * ordinary "create failed" (that already took the branch
             * above), so this is a DENIAL, not VELO_ERROR_FILE_OPEN. */
            return VELO_ERROR_FILE_DENIED;
        }
        /* else: the leaf exists and realpath resolved it (a real file, or
         * a symlink pointing at one) — fall through to the SAME prefix
         * check the read branch uses below, so overwriting a real file
         * INSIDE the root keeps working (B1's "keeps today's overwrite
         * case working" requirement) while a symlink resolving OUTSIDE it
         * is refused there, exactly like reading one is. */
    } else if (realpath(joined, resolved) == NULL) {
        /* missing target: nothing to read or escape with */
        return velo_file_root_missing_answer(joined, errno);
    }
    return velo_file_root_contains(resolved) ? VELO_SUCCESS
                                             : VELO_ERROR_FILE_DENIED;
}

/* The one policy chokepoint velo_file_reader_open and velo_file_writer_open
 * both call. `for_create` distinguishes the writer's O_CREAT arm — its
 * target may not exist yet, so the CHECK is made against the target's
 * PARENT directory instead of the (not yet real) target itself. */
velo_error_code_t
velo_file_root_open(const char *path, int flags, mode_t mode, bool for_create,
                    int *out_fd)
{
    return velo_file_root_open_at(AT_FDCWD, path, flags, mode, for_create,
                                  out_fd);
}

velo_error_code_t
velo_file_root_open_at(int dirfd, const char *path, int flags, mode_t mode,
                       bool for_create, int *out_fd)
{
    velo_file_root_ensure_configured();
    if (velo_file_is_device(path)) {
        int fd = open(path, flags & ~O_CREAT, 0);
        if (fd < 0) {
            return velo_file_open_error(errno);
        }
        *out_fd = fd;
        return VELO_SUCCESS;
    }
    if (!g_file_root_active) {
        int fd = openat(dirfd, path, flags, mode);
        if (fd < 0) {
            return velo_file_open_error(errno);
        }
        *out_fd = fd;
        return VELO_SUCCESS;
    }
    if (path[0] == '/') {
        return VELO_ERROR_FILE_DENIED; /* DEC-80-4: no root-relative rebase */
    }
#ifdef __linux__
    if (g_file_root_kernel) {
        struct open_how how = {0};
        how.flags = (uint64_t)flags;
        how.mode = (uint64_t)mode; /* must be 0 unless O_CREAT/O_TMPFILE */
        how.resolve = RESOLVE_BENEATH;
        long rc = velo_file_root_openat2(path, &how);
        if (rc >= 0) {
            *out_fd = (int)rc;
            return VELO_SUCCESS;
        }
        if (errno == EXDEV) {
            return VELO_ERROR_FILE_DENIED; /* '..'/symlink escaped the root */
        }
        if (errno != ENOSYS) {
            return velo_file_open_error(errno); /* an ordinary open failure */
        }
        VELO_WARNING("file root: openat2 stopped answering (ENOSYS); "
                     "falling back to the path-checked mechanism for the "
                     "rest of this process");
        g_file_root_kernel = false; /* fall through to the fallback below */
    }
#endif
    char joined[VELO_FILE_PATH_MAX];
    int jn = snprintf(joined, sizeof joined, "%s/%s", g_file_root_canon, path);
    if (jn < 0 || (size_t)jn >= sizeof joined) {
        return VELO_ERROR_FILE_OPEN; /* absurd length: refuse cleanly */
    }
    char resolved[VELO_FILE_PATH_MAX];
    velo_error_code_t check_rc = velo_file_root_check_joined(
        joined, for_create, resolved, sizeof resolved);
    if (check_rc != VELO_SUCCESS) {
        return check_rc;
    }
    int fd = open(joined, flags, mode);
    if (fd < 0) {
        return velo_file_open_error(errno);
    }
    *out_fd = fd;
    return VELO_SUCCESS;
}

/* Size the buffer from an ALREADY-OPEN fd's length (regular files); a pipe
 * reports 0, so fall back to a small buffer that grows as we read. The +1
 * always leaves room for the terminating NUL. Shared by the sandboxed entry
 * point below and velo_file_read_all's UNSANDBOXED task (see its own comment
 * for why that one bypasses the root check entirely). */
static velo_error_code_t
velo_file_reader_bind(velo_file_reader_t *reader, int fd)
{
    struct stat st;
    size_t cap = VELO_FILE_BUF_MIN;
    if (fstat(fd, &st) == 0 && st.st_size > 0) {
        cap = (size_t)st.st_size + 1;
    }
    char *buf = malloc(cap);
    if (buf == NULL) {
        close(fd);
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    reader->fd = fd;
    reader->buf = buf;
    reader->cap = cap;
    return VELO_SUCCESS;
}

velo_error_code_t
velo_file_reader_open_in(velo_file_reader_t *reader, int dirfd,
                         const char *path)
{
    if (reader == NULL || path == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    reader->fd = -1;
    reader->buf = NULL;
    reader->len = 0;
    reader->cap = 0;

    int fd = -1;
    velo_error_code_t open_rc = velo_file_root_open_at(
        dirfd, path, O_RDONLY | O_NONBLOCK | O_CLOEXEC, 0, false, &fd);
    if (open_rc != VELO_SUCCESS) {
        return open_rc;
    }
    assert(fd >= 0); /* velo_file_root_open's success sets it */
    struct stat st;
    if (fstat(fd, &st) == 0 && S_ISDIR(st.st_mode)) {
        close(fd); /* POSIX opens a directory; its first read would fail */
        return VELO_ERROR_FILE_IS_DIR;
    }
    return velo_file_reader_bind(reader, fd);
}

velo_file_step_t
velo_file_read_step(velo_file_reader_t *reader)
{
    /* Closed-reader guard BEFORE the grow, mirroring the Windows arm (which
     * needs it for a harder reason — _read on fd -1 terminates the process).
     * POSIX would only get EBADF from read(), but by then the grow below has
     * re-allocated a buffer into a reader nobody will close again — the
     * 64 B leak the ASan runtime tier measured on the read-after-close
     * test. Refuse before allocating, exactly as the sibling does. */
    if (reader->fd < 0) {
        return VELO_FILE_ERROR;
    }
    for (;;) {
        if (velo_stdio_cancelled()) {
            return VELO_FILE_ERROR;
        }
        if (reader->len + 1 >= reader->cap) { /* keep room for a byte + NUL */
            size_t newcap =
                reader->cap > 0 ? reader->cap * 2 : VELO_FILE_BUF_MIN;
            char *grown = realloc(reader->buf, newcap);
            if (grown == NULL) {
                return VELO_FILE_ERROR;
            }
            reader->buf = grown;
            reader->cap = newcap;
        }
        ssize_t n = read(reader->fd, reader->buf + reader->len,
                         reader->cap - 1 - reader->len);
        if (n > 0) {
            reader->len += (size_t)n;
            continue;
        }
        if (n == 0) {
            reader->buf[reader->len] = '\0';
            return VELO_FILE_DONE;
        }
        if (errno == EINTR) {
            continue;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return VELO_FILE_WOULDBLOCK;
        }
        return VELO_FILE_ERROR;
    }
}

velo_file_step_t
velo_file_read_some(velo_file_reader_t *reader, size_t max, size_t *got)
{
    *got = 0;
    if (reader->fd < 0 || max == 0) {
        return VELO_FILE_ERROR;
    }
    if (max > SIZE_MAX - reader->len - 1) {
        return VELO_FILE_ERROR;
    }
    size_t need = reader->len + max + 1; /* the chunk plus a NUL */
    if (need > reader->cap) {
        size_t newcap = reader->cap > 0 ? reader->cap : VELO_FILE_BUF_MIN;
        while (newcap < need) {
            newcap *= 2;
        }
        char *grown = realloc(reader->buf, newcap);
        if (grown == NULL) {
            return VELO_FILE_ERROR;
        }
        reader->buf = grown;
        reader->cap = newcap;
    }
    for (;;) {
        if (velo_stdio_cancelled()) {
            return VELO_FILE_ERROR;
        }
        ssize_t n = read(reader->fd, reader->buf + reader->len, max);
        if (n > 0) {
            reader->len += (size_t)n;
            *got = (size_t)n;
            reader->buf[reader->len] = '\0';
            return VELO_FILE_DONE;
        }
        if (n == 0) {
            reader->buf[reader->len] = '\0';
            return VELO_FILE_DONE;
        }
        if (errno == EINTR) {
            continue;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return VELO_FILE_WOULDBLOCK;
        }
        return VELO_FILE_ERROR;
    }
}

void
velo_file_reader_close(velo_file_reader_t *reader)
{
    if (reader == NULL) {
        return;
    }
    if (reader->fd >= 0) {
        close(reader->fd);
        reader->fd = -1;
    }
    free(reader->buf);
    reader->buf = NULL;
    reader->len = 0;
    reader->cap = 0;
}

velo_error_code_t
velo_file_writer_open(velo_file_writer_t *writer, const char *path, bool append)
{
    return velo_file_writer_open_mode(
        writer, path,
        append ? VELO_FILE_WRITE_APPEND : VELO_FILE_WRITE_TRUNCATE, 0644);
}

velo_error_code_t
velo_file_writer_open_mode_in(velo_file_writer_t *writer, int dirfd,
                              const char *path, velo_file_write_mode_t mode,
                              int perm)
{
    if (writer == NULL || path == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    writer->fd = -1;
    writer->buf = NULL;
    writer->len = 0;
    writer->sent = 0;
    writer->cap = 0;
    if (mode == VELO_FILE_WRITE_EXCLUSIVE && velo_file_is_device(path)) {
        return VELO_ERROR_FILE_EXISTS; /* a device always exists */
    }
    int flags = O_WRONLY | O_CREAT | O_NONBLOCK | O_CLOEXEC;
    flags |= mode == VELO_FILE_WRITE_APPEND      ? O_APPEND
             : mode == VELO_FILE_WRITE_EXCLUSIVE ? O_EXCL
                                                 : O_TRUNC;
    int fd = -1;
    velo_error_code_t open_rc = velo_file_root_open_at(
        dirfd, path, flags, (mode_t)(perm & 0777), true, &fd);
    if (open_rc != VELO_SUCCESS) {
        return open_rc;
    }
    writer->fd = fd;
    return VELO_SUCCESS;
}

velo_file_step_t
velo_file_write_step(velo_file_writer_t *writer)
{
    while (writer->sent < writer->len) {
        if (velo_stdio_cancelled()) {
            return VELO_FILE_ERROR;
        }
        ssize_t n = write(writer->fd, writer->buf + writer->sent,
                          writer->len - writer->sent);
        if (n > 0) {
            writer->sent += (size_t)n;
            continue;
        }
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return VELO_FILE_WOULDBLOCK;
        }
        return VELO_FILE_ERROR;
    }
    return VELO_FILE_DONE;
}

void
velo_file_writer_close(velo_file_writer_t *writer)
{
    if (writer == NULL) {
        return;
    }
    if (writer->fd >= 0) {
        close(writer->fd);
        writer->fd = -1;
    }
    free(writer->buf);
    writer->buf = NULL;
    writer->len = 0;
    writer->sent = 0;
    writer->cap = 0;
}

velo_error_code_t
velo_file_open_read_write_in(int dirfd, const char *path, bool create,
                             velo_file_write_mode_t mode, int perm, int *out_fd)
{
    if (path == NULL || out_fd == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    *out_fd = -1;
    if (create && mode == VELO_FILE_WRITE_EXCLUSIVE &&
        velo_file_is_device(path)) {
        return VELO_ERROR_FILE_EXISTS; /* a device always exists */
    }
    int flags = O_RDWR | O_NONBLOCK | O_CLOEXEC;
    if (create) {
        flags |= O_CREAT | (mode == VELO_FILE_WRITE_APPEND      ? O_APPEND
                            : mode == VELO_FILE_WRITE_EXCLUSIVE ? O_EXCL
                                                                : O_TRUNC);
    }
    return velo_file_root_open_at(dirfd, path, flags, (mode_t)(perm & 0777),
                                  create, out_fd);
}

long
velo_file_fd_read_at(int fd, int64_t pos, void *buf, size_t n)
{
    if ((int64_t)(off_t)pos != pos) {
        errno = EINVAL;
        return -1;
    }
    for (;;) {
        ssize_t got = pread(fd, buf, n, (off_t)pos);
        if (got >= 0 || errno != EINTR) {
            return (long)got;
        }
    }
}

int
velo_file_fd_write_at(int fd, int64_t pos, const void *buf, size_t n)
{
    const char *p = buf;
    while (n > 0) {
        if ((int64_t)(off_t)pos != pos) {
            errno = EINVAL;
            return -1;
        }
        ssize_t put = pwrite(fd, p, n, (off_t)pos);
        if (put < 0 && errno == EINTR) {
            continue;
        }
        if (put <= 0) {
            if (put == 0) {
                errno = EIO; /* no progress: never loop on it */
            }
            return -1;
        }
        p += put;
        pos += put;
        n -= (size_t)put;
    }
    return 0;
}

velo_error_code_t
velo_file_fd_seek(int fd, int64_t pos)
{
    if ((int64_t)(off_t)pos != pos) {
        return VELO_ERROR_FILE_OPEN; /* past what this off_t can hold */
    }
    if (lseek(fd, (off_t)pos, SEEK_SET) >= 0) {
        return VELO_SUCCESS;
    }
    return errno == ESPIPE ? VELO_ERROR_FILE_NOT_SEEKABLE
                           : VELO_ERROR_FILE_OPEN;
}

int64_t
velo_file_fd_tell(int fd)
{
    off_t off = lseek(fd, 0, SEEK_CUR);
    return off >= 0 ? (int64_t)off : -1;
}

bool
velo_file_fd_is_regular(int fd)
{
    struct stat st;
    return fstat(fd, &st) == 0 && S_ISREG(st.st_mode);
}

int
velo_file_fd_dup(int fd)
{
    return fcntl(fd, F_DUPFD_CLOEXEC, 0);
}

void
velo_file_fd_close(int fd)
{
    if (fd >= 0) {
        (void)close(fd);
    }
}

velo_error_code_t
velo_file_fd_close_checked(int fd)
{
    if (fd < 0 || close(fd) == 0 || errno == EINTR) {
        return VELO_SUCCESS; /* EINTR: Linux closed it all the same */
    }
    return velo_file_open_error(errno);
}

long
velo_file_fd_read(int fd, void *buf, size_t n)
{
    for (;;) {
        ssize_t got = read(fd, buf, n);
        if (got >= 0 || errno != EINTR) {
            return (long)got;
        }
    }
}

int
velo_file_fd_write_all(int fd, const void *buf, size_t n)
{
    const char *p = buf;
    while (n > 0) {
        ssize_t put = write(fd, p, n);
        if (put < 0 && errno == EINTR) {
            continue;
        }
        if (put <= 0) {
            if (put == 0) {
                errno = EIO; /* no progress: never loop on it */
            }
            return -1;
        }
        p += put;
        n -= (size_t)put;
    }
    return 0;
}

bool
velo_file_fd_reread(int fd)
{
    return velo_file_fd_is_regular(fd);
}

/* The cooperative read task: drive the reader, parking on the fd whenever a
 * read would block. Reports the outcome in `status`; the driver reads the
 * buffer out of `reader` after the engine drains. */
typedef struct {
    velo_task_header_t header;
    velo_file_reader_t reader;
    velo_error_code_t status;
} velo_file_read_task_t;

static velo_task_status_t
velo_file_read_run(velo_task_header_t *self)
{
    static const velo_task_io_t file_io[] = {{"file", VELO_IO_READ}};
    VELO_TASK_INFO(
        0, 1, 0, "velo-file-read", "cooperative read of a whole file",
        .flags = VELO_TASK_FLAG_IO_WAITER | VELO_TASK_FLAG_BLOCKING_IO,
        .io = file_io, .io_count = 1);
    VELO_TASK_ENTRY_1(self, READY);

READY: {
    velo_file_read_task_t *t =
        VELO_CONTAINER_OF(self, velo_file_read_task_t, header);
    velo_file_step_t step = velo_file_read_step(&t->reader);
    if (step == VELO_FILE_WOULDBLOCK) {
        /* Park until the fd is readable; the engine re-queues us at READY. */
        return VELO_TASK_IO_WAIT(self, t->reader.fd, VELO_IO_READ);
    }
    t->status = step == VELO_FILE_ERROR ? VELO_ERROR_FILE_READ : VELO_SUCCESS;
    VELO_TASK_SUCCEED(self);
}

terminate:
    /* The driver closes the reader after the engine drains. */
    VELO_TASK_SUCCEED(self);
}

velo_error_code_t
velo_file_read_all(const char *path, char **out_buf, size_t *out_len)
{
    if (out_buf == NULL || out_len == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    *out_buf = NULL;
    *out_len = 0;

    velo_file_read_task_t *t = calloc(1, sizeof(*t));
    if (t == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    /* UNSANDBOXED ON PURPOSE (backlog #80 slice 80-1, DEC-80-1): this is
     * velo's own io — the loader uses it to read a `.velo` MODULE's source,
     * and the debug REPL's `run`/`target` verbs use it to load a program to
     * execute, neither of which is the language's `open()` builtin. The
     * sandbox governs what a velo PROGRAM can reach, never whether velo can
     * read the program it was asked to compile — routing this through
     * velo_file_reader_open (as it did before this slice) would make
     * `--file-root` refuse the CLI's OWN absolute script path, which is
     * exactly the invariant DEC-80-1 exists to keep intact. Do not "fix"
     * this by calling the sandboxed entry point. */
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        free(t);
        return VELO_ERROR_FILE_OPEN;
    }
    t->reader.fd = -1;
    t->reader.buf = NULL;
    t->reader.len = 0;
    t->reader.cap = 0;
    velo_error_code_t rc = velo_file_reader_bind(&t->reader, fd);
    if (rc != VELO_SUCCESS) {
        free(t);
        return rc;
    }
    velo_task_header_init(&t->header, 'f', velo_file_read_run);
    t->header.sched_state = VELO_TASK_STATUS_READY;

    /* Drive on an engine (the timer/IO tick loop is what wakes a parked read);
     * single core, same template as velo_lang_vm_run. */
    /* NO SYNC PAIR. velo_scheduler_queue_task's own comment states the rule --
     * "sync configured == multicore ... single-core enqueue needs neither" --
     * and this engine is single core by construction. Configuring one made
     * every enqueue take a mutex, broadcast to a cond nobody can be waiting on
     * (both waiters in engine.c are gated on num_schedulers > 1), unlock, and
     * then write() to the self-pipe to break an IO poll no other thread can be
     * parked in. The tier-mode boots also run their main scheduler pairless,
     * but for a DIFFERENT reason -- they are multicore, so "single core needs
     * neither" cannot apply there: core 0's idle drain-exit IS the run's
     * termination (a pair would make it park instead), and
     * velo_scheduler_wake_all's precondition wants the tier's pair to be the
     * only live group. */
    /*
     * THE CALLER'S OWN BINDING IS SAVED AND PUT BACK, and the bug that says so
     * is measured. The boot below ATTACHES its private scheduler to THIS
     * THREAD, and `velo_scheduler_destroy` at the end DETACHES it — which
     * clears `tl_velo_this_thread_scheduler_id` outright. On a thread that was
     * already running a scheduler that is not a restore, it is a THEFT: the
     * caller comes back UNBOUND, `velo_scheduler_self()` answers NULL for the
     * rest of that thread's life, and the next thing it does fails in a place
     * with no connection to here. MEASURED (D2 slice 6): a `dbg run` that
     * loaded a program from inside a shell command left the shell's core-0
     * thread unbound, and its next dispatch raised
     * `velo__io_wait: no running scheduler` and then tripped
     * `velo_scheduler_dispatch_inbound`'s own-thread assert.
     *
     * WHAT THIS DOES NOT MAKE SAFE, stated so the restore is not read as a
     * blessing: running a nested ENGINE inside an outer engine's task dispatch
     * is still re-entrant into the scheduler machinery, and nothing here
     * argues that it is sound. The rule remains "call this off a scheduler
     * thread"; the restore only removes the silent corruption that follows
     * when someone does not.
     */
    velo_scheduler_t *caller_sched = velo_scheduler_self();
    velo_scheduler_t *sched = velo_scheduler_create();
    velo_engine_t *engine = NULL;
    rc = VELO_ERROR_OUT_OF_MEMORY;
    if (sched != NULL) {
        velo_worker_attach(sched);
        engine = velo_engine_create(sched, 1, 0);
        /* single core -- AND THE PAIRLESS BOOT ABOVE DEPENDS ON THIS 1.
         * Widening this to N cores without restoring a sync pair is a silent
         * LOST WAKEUP: enqueue would stop broadcasting to cores that can now
         * actually be waiting. The two decisions are ~20 lines apart, so they
         * are cross-referenced rather than left to be noticed. */
    }
    if (engine != NULL) {
        velo_scheduler_queue_task(sched, &t->header); /* +1 ref */
        velo_engine_run(engine);
        rc = t->status;
        if (rc == VELO_SUCCESS) {
            *out_buf = t->reader.buf; /* transfer ownership to the caller */
            *out_len = t->reader.len;
            t->reader.buf = NULL;
        }
    }

    velo_file_reader_close(&t->reader); /* closes fd; frees buf iff not taken */
    velo_task_destroy(&t->header);
    velo_engine_destroy(engine);
    velo_scheduler_destroy(sched);
    /* AFTER the destroy, which is the detach that did the damage. Re-attaching
     * is the public spelling of "bind this thread to that scheduler" and is
     * idempotent on the registry slot (it already holds it). */
    if (caller_sched != NULL) {
        velo_worker_attach(caller_sched);
    }
    return rc;
}

/* The POSIX arm of the stat seam. A MISSING path is an ANSWER (exists=false),
 * not an error: the caller asked what the path names, and "nothing" is a valid
 * reply. Only a query that could not be MADE returns non-SUCCESS — and even
 * then the out-struct is zeroed first, so a caller that ignores the code reads
 * "does not exist" rather than uninitialised memory. */
velo_error_code_t
velo_file_stat(const char *path, velo_file_info_t *out)
{
    if (path == NULL || out == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    out->exists = false;
    out->is_dir = false;
    out->is_file = false;
    out->size = 0;
    struct stat st;
    if (stat(path, &st) != 0) {
        return VELO_SUCCESS; /* absent, or unreachable: not an error here */
    }
    out->exists = true;
    out->is_dir = S_ISDIR(st.st_mode) ? true : false;
    out->is_file = S_ISREG(st.st_mode) ? true : false;
    if (out->is_file) {
        out->size = (int64_t)st.st_size;
    }
    return VELO_SUCCESS;
}

/* backlog #80 slice 80-1's S1 follow-up: velo_file_stat has NO caller-side
 * root check, and the `path` module's exists/is_file/is_dir/size family
 * (velo_pathlang_stat, both backends) called it DIRECTLY — a THIRD,
 * unguarded filesystem entry point the design's original "the chokepoint is
 * tight" census missed entirely (a review finding). This is the sibling
 * velo_pathlang_stat now calls instead.
 *
 * With no root active this is exactly velo_file_stat. With a root active, an
 * absolute path or a relative one that resolves OUTSIDE the root answers
 * EXACTLY as an absent path would (every field zeroed, VELO_SUCCESS) —
 * matching the family's OWN existing contract rather than inventing a new
 * fallible surface: velo_pathlang_stat's callers already discard
 * velo_file_stat's return code today (`(void)velo_file_stat(...)`), so a
 * stat failure was already invisible to the language before this slice ever
 * existed. Refusing loudly here would be a bigger, out-of-scope change (the
 * four `path.*` functions are plain bool/int, never `! IoError`).
 *
 * Deliberately uses the PORTABLE resolve-then-prefix-check on every
 * platform, kernel-enforced OPEN mechanism or not: this is a METADATA query
 * (existence/type/size), never a content read or write, so the TOCTOU
 * window an actual open() must close does not apply the same way here —
 * the worst a race can leak is a transient, already-momentary fact, not
 * file content. */
velo_error_code_t
velo_file_stat_rooted_in(int dirfd, const char *path, velo_file_info_t *out)
{
    if (path == NULL || out == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    velo_file_root_ensure_configured();
    if (!g_file_root_active && dirfd == AT_FDCWD) {
        return velo_file_stat(path, out);
    }
    if (!g_file_root_active) {
        memset(out, 0, sizeof *out);
        struct stat st;
        if (fstatat(dirfd, path, &st, 0) == 0) {
            out->exists = true;
            out->is_dir = S_ISDIR(st.st_mode) ? true : false;
            out->is_file = S_ISREG(st.st_mode) ? true : false;
            out->size = out->is_file ? (int64_t)st.st_size : 0;
        }
        return VELO_SUCCESS;
    }
    out->exists = false;
    out->is_dir = false;
    out->is_file = false;
    out->size = 0;
    if (path[0] == '/') {
        return VELO_SUCCESS; /* DEC-80-4-style refusal: reads as "absent" */
    }
    char joined[VELO_FILE_PATH_MAX];
    int jn = snprintf(joined, sizeof joined, "%s/%s", g_file_root_canon, path);
    if (jn < 0 || (size_t)jn >= sizeof joined) {
        return VELO_SUCCESS; /* absurd length: reads as "absent" */
    }
    char resolved[VELO_FILE_PATH_MAX];
    if (velo_file_root_check_joined(joined, false, resolved, sizeof resolved) !=
        VELO_SUCCESS) {
        return VELO_SUCCESS; /* absent, escaping, or unreachable: reads as
                                 "absent" either way, never leaks which */
    }
    return velo_file_stat(resolved, out);
}

/* lstat, never stat: the question is about the entry itself. Under a root,
 * a path velo_file_stat_rooted answers as absent is absent here too. */
bool
velo_file_is_symlink_rooted_in(int dirfd, const char *path)
{
    if (path == NULL) {
        return false;
    }
    velo_file_root_ensure_configured();
    const char *leaf = path;
    char joined[VELO_FILE_PATH_MAX];
    if (g_file_root_active) {
        velo_file_info_t info;
        (void)velo_file_stat_rooted_in(dirfd, path, &info);
        if (!info.exists) {
            return false;
        }
        int jn =
            snprintf(joined, sizeof joined, "%s/%s", g_file_root_canon, path);
        if (jn < 0 || (size_t)jn >= sizeof joined) {
            return false;
        }
        leaf = joined;
    }
    struct stat st;
    return fstatat(g_file_root_active ? AT_FDCWD : dirfd, leaf, &st,
                   AT_SYMLINK_NOFOLLOW) == 0 &&
           S_ISLNK(st.st_mode);
}

/* One `struct stat` as a velo_file_meta_t. */
static void
velo_file_meta_of(const struct stat *st, velo_file_meta_t *out)
{
    out->type = S_ISREG(st->st_mode)   ? VELO_FILE_TYPE_FILE
                : S_ISDIR(st->st_mode) ? VELO_FILE_TYPE_DIR
                : S_ISLNK(st->st_mode) ? VELO_FILE_TYPE_SYMLINK
                                       : VELO_FILE_TYPE_OTHER;
    out->size = (int64_t)st->st_size;
#if defined(__APPLE__)
    struct timespec ts = st->st_mtimespec;
#else
    struct timespec ts = st->st_mtim;
#endif
    out->modified_ns = (int64_t)ts.tv_sec * 1000000000 + (int64_t)ts.tv_nsec;
    out->perm = (int)(st->st_mode & 07777);
}

/* stat or lstat of @p path itself, no sandbox: 0 or the IoError code. */
static velo_error_code_t
velo_file_meta_plain(int dirfd, const char *path, bool follow,
                     velo_file_meta_t *out)
{
    struct stat st;
    if (fstatat(dirfd, path, &st, follow ? 0 : AT_SYMLINK_NOFOLLOW) != 0) {
        return velo_file_open_error(errno);
    }
    velo_file_meta_of(&st, out);
    return VELO_SUCCESS;
}

/* The path-checked arm of velo_file_meta_rooted: @p joined is the root's
 * canonical form, '/', and the caller's relative path. Without @p follow
 * only the PARENT is resolved and checked, so the leaf's own link is what
 * lstat reports, never its target. */
static velo_error_code_t
velo_file_meta_checked(const char *joined, bool follow, velo_file_meta_t *out)
{
    char resolved[VELO_FILE_PATH_MAX];
    const char *sep = strrchr(joined, '/');
    const char *leaf = sep + 1; /* joined always holds the root's '/' */
    if (follow || *leaf == '\0' || strcmp(leaf, ".") == 0 ||
        strcmp(leaf, "..") == 0) {
        velo_error_code_t rc = velo_file_root_check_joined(
            joined, false, resolved, sizeof resolved);
        return rc != VELO_SUCCESS
                   ? rc
                   : velo_file_meta_plain(AT_FDCWD, resolved, true, out);
    }
    char parent[VELO_FILE_PATH_MAX];
    size_t pn = (size_t)(sep - joined);
    memcpy(parent, joined, pn);
    parent[pn] = '\0';
    if (realpath(parent, resolved) == NULL) {
        return velo_file_root_missing_answer(parent, errno);
    }
    if (!velo_file_root_contains(resolved)) {
        return VELO_ERROR_FILE_DENIED;
    }
    char target[VELO_FILE_PATH_MAX];
    int tn = snprintf(target, sizeof target, "%s/%s", resolved, leaf);
    if (tn < 0 || (size_t)tn >= sizeof target) {
        return VELO_ERROR_FILE_OPEN;
    }
    return velo_file_meta_plain(AT_FDCWD, target, false, out);
}

velo_error_code_t
velo_file_meta_rooted_in(int dirfd, const char *path, bool follow,
                         velo_file_meta_t *out)
{
    if (path == NULL || out == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    memset(out, 0, sizeof *out);
    velo_file_root_ensure_configured();
    velo_error_code_t rc = VELO_SUCCESS;
    if (path[0] == '\0') {
        rc = VELO_ERROR_FILE_NOT_FOUND; /* a root would answer for itself */
    } else if (!g_file_root_active || velo_file_is_device(path)) {
        rc = velo_file_meta_plain(dirfd, path, follow, out);
    } else if (path[0] == '/') {
        rc = VELO_ERROR_FILE_DENIED; /* DEC-80-4: no root-relative rebase */
    } else {
        bool answered = false;
#ifdef __linux__
        if (g_file_root_kernel) {
            struct open_how how = {0};
            how.flags =
                (uint64_t)(O_PATH | O_CLOEXEC | (follow ? 0 : O_NOFOLLOW));
            how.resolve = RESOLVE_BENEATH;
            long fd = velo_file_root_openat2(path, &how);
            answered = fd >= 0 || errno != ENOSYS;
            if (fd >= 0) {
                rc = velo_file_fd_meta((int)fd, out);
                close((int)fd);
            } else if (errno == EXDEV) {
                rc = VELO_ERROR_FILE_DENIED; /* escaped the root */
            } else if (errno != ENOSYS) {
                rc = velo_file_open_error(errno);
            } else {
                VELO_WARNING("file root: openat2 stopped answering (ENOSYS); "
                             "falling back to the path-checked mechanism for "
                             "the rest of this process");
                g_file_root_kernel = false;
            }
        }
#endif
        if (!answered) {
            char joined[VELO_FILE_PATH_MAX];
            int jn = snprintf(joined, sizeof joined, "%s/%s", g_file_root_canon,
                              path);
            rc = jn < 0 || (size_t)jn >= sizeof joined
                     ? VELO_ERROR_FILE_OPEN
                     : velo_file_meta_checked(joined, follow, out);
        }
    }
    if (rc != VELO_SUCCESS) {
        memset(out, 0, sizeof *out);
    }
    return rc;
}

velo_error_code_t
velo_file_fd_meta(int fd, velo_file_meta_t *out)
{
    memset(out, 0, sizeof *out);
    struct stat st;
    if (fstat(fd, &st) != 0) {
        return velo_file_open_error(errno);
    }
    velo_file_meta_of(&st, out);
    return VELO_SUCCESS;
}

/* backlog #80 slice 80-2: velo_ipc_listen/velo_ipc_connect need the
 * validated PATH STRING, not an fd — see this function's own doc comment
 * (file.h) for why the kernel-enforced open mechanism cannot be reused for
 * a socket bind/connect, and why this is therefore resolve-then-use on
 * every platform rather than a degraded fallback. Reuses the SAME
 * resolve+prefix core as velo_file_root_open's fallback arm and
 * velo_file_stat_rooted above, via velo_file_root_check_joined. */
velo_error_code_t
velo_file_root_resolve_path_in(const char *path, bool for_create, char *out,
                               size_t out_cap)
{
    if (path == NULL || out == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    velo_file_root_ensure_configured();
    if (!g_file_root_active) {
        size_t n = strlen(path);
        if (n >= out_cap) {
            return VELO_ERROR_INVALID_ARGUMENT;
        }
        memcpy(out, path, n + 1);
        return VELO_SUCCESS;
    }
    if (path[0] == '/') {
        return VELO_ERROR_FILE_DENIED; /* DEC-80-4: no root-relative rebase */
    }
    char joined[VELO_FILE_PATH_MAX];
    int jn = snprintf(joined, sizeof joined, "%s/%s", g_file_root_canon, path);
    if (jn < 0 || (size_t)jn >= sizeof joined) {
        return VELO_ERROR_FILE_OPEN; /* absurd length: refuse cleanly */
    }
    char resolved[VELO_FILE_PATH_MAX];
    velo_error_code_t check_rc = velo_file_root_check_joined(
        joined, for_create, resolved, sizeof resolved);
    if (check_rc != VELO_SUCCESS) {
        return check_rc;
    }
    size_t jl = (size_t)jn;
    if (jl >= out_cap) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    memcpy(out, joined, jl + 1);
    return VELO_SUCCESS;
}

velo_error_code_t
velo_file_root_realpath_in(const char *path, char *out, size_t out_cap)
{
    velo_file_root_ensure_configured();
    if (!g_file_root_active || g_file_root_canon == NULL || out_cap == 0) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    if (path[0] == '/') {
        return VELO_ERROR_FILE_DENIED;
    }
    char resolved[VELO_FILE_PATH_MAX];
    bool named = false;
#ifdef __linux__
    if (g_file_root_kernel) {
        /* Resolved beneath the root's descriptor, so the name read back is
         * where the open went, never a later swap's. */
        int fd = -1;
        velo_error_code_t rc =
            velo_file_root_open(path, O_PATH | O_CLOEXEC, 0, false, &fd);
        if (rc != VELO_SUCCESS) {
            return rc;
        }
        char link[40];
        snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
        ssize_t n = readlink(link, resolved, sizeof resolved - 1);
        (void)close(fd);
        if (n > 0 && resolved[0] == '/') {
            resolved[n] = '\0';
            named = true;
        }
    }
#endif
    if (g_file_root_canon == NULL) {
        return VELO_ERROR_FILE_DENIED; /* the root went away meanwhile */
    }
    if (!named) {
        char joined[VELO_FILE_PATH_MAX];
        int jn =
            snprintf(joined, sizeof joined, "%s/%s", g_file_root_canon, path);
        if (jn < 0 || (size_t)jn >= sizeof joined) {
            return VELO_ERROR_FILE_OPEN;
        }
        velo_error_code_t rc = velo_file_root_check_joined(
            joined, false, resolved, sizeof resolved);
        if (rc != VELO_SUCCESS) {
            return rc;
        }
    }
    if (!velo_file_root_contains(resolved)) {
        return VELO_ERROR_FILE_DENIED;
    }
    /* The root's own text is never told: "/" stands for it. A root at "/"
     * leaves the whole name. */
    size_t rn = strlen(g_file_root_canon);
    const char *rest = rn > 1 ? resolved + rn : resolved;
    if (rest[0] == '\0') {
        rest = "/";
    }
    size_t n = strlen(rest);
    if (n >= out_cap) {
        return VELO_ERROR_FILE_OPEN;
    }
    memcpy(out, rest, n + 1);
    return VELO_SUCCESS;
}

/* The type of @p de itself: its d_type, or where the filesystem reports none
 * an lstat of the name beneath @p dp's descriptor (no link is followed). */
static velo_file_type_t
velo_file_dirent_type(DIR *dp, const struct dirent *de)
{
#ifdef DT_DIR
    switch (de->d_type) {
    case DT_REG:
        return VELO_FILE_TYPE_FILE;
    case DT_DIR:
        return VELO_FILE_TYPE_DIR;
    case DT_LNK:
        return VELO_FILE_TYPE_SYMLINK;
    case DT_UNKNOWN:
        break;
    default:
        return VELO_FILE_TYPE_OTHER;
    }
#endif
    int dfd = dirfd(dp);
    struct stat st;
    if (dfd < 0 || fstatat(dfd, de->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
        return VELO_FILE_TYPE_OTHER;
    }
    velo_file_meta_t m;
    velo_file_meta_of(&st, &m);
    return m.type;
}

/* backlog #80 slice 80-3: velo_file_readdir_rooted's POSIX arm. Reuses
 * velo_file_root_open UNCHANGED rather than re-deriving the policy check —
 * see the doc comment (file.h) for why this gets the SAME tiered enforcement
 * a file open does (kernel-enforced openat2/RESOLVE_BENEATH via a plain
 * O_DIRECTORY open, no TOCTOU window before fdopendir, unlike the AF_UNIX
 * seam which has no beneath-root primitive to reuse at all). `for_create` is
 * false: the "connect()-style" arm, which resolves and prefix-checks the
 * FULL LEAF (a symlink followed, then checked) rather than tolerating an
 * absent target the way a create would — exactly what listing an EXISTING
 * directory needs. */
velo_error_code_t
velo_file_readdir_rooted_in(int dirfd, const char *path,
                            velo_dir_listing_t *out)
{
    if (path == NULL || out == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    out->entries = NULL;
    out->count = 0;

    int fd = -1;
    velo_error_code_t rc = velo_file_root_open_at(
        dirfd, path, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0, false, &fd);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    assert(fd >= 0); /* velo_file_root_open's success sets it */
    return velo_file_readdir_fd(fd, out);
}

velo_error_code_t
velo_file_readdir_fd(int fd, velo_dir_listing_t *out)
{
    out->entries = NULL;
    out->count = 0;
    DIR *dp = fdopendir(fd);
    if (dp == NULL) {
        close(fd); /* fdopendir does NOT take ownership on failure */
        return VELO_ERROR_FILE_OPEN;
    }

    size_t cap = 0;
    size_t n = 0;
    velo_dir_entry_t *entries = NULL;
    errno = 0;
    struct dirent *de;
    while ((de = readdir(dp)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) {
            errno = 0;
            continue;
        }
        if (n == cap) {
            size_t newcap = cap == 0 ? 16 : cap * 2;
            velo_dir_entry_t *grown =
                realloc(entries, newcap * sizeof *entries);
            if (grown == NULL) {
                velo_dir_listing_t partial = {.entries = entries, .count = n};
                velo_file_dir_listing_free(&partial);
                closedir(dp);
                return VELO_ERROR_OUT_OF_MEMORY;
            }
            entries = grown;
            cap = newcap;
        }
        size_t namelen = strlen(de->d_name);
        char *name = malloc(namelen + 1);
        if (name == NULL) {
            velo_dir_listing_t partial = {.entries = entries, .count = n};
            velo_file_dir_listing_free(&partial);
            closedir(dp);
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        memcpy(name, de->d_name, namelen + 1);
        entries[n].name = name;
        /* TYPE, NEVER RESOLVED THROUGH A SYMLINK — see file.h's doc comment
         * on this function for why a DT_UNKNOWN entry (and a symlink, DT_LNK)
         * answers false rather than falling back to a stat() that would
         * resolve it. */
#ifdef DT_DIR
        entries[n].is_dir = de->d_type == DT_DIR;
#else
        entries[n].is_dir = false; /* this libc's dirent carries no d_type */
#endif
        entries[n].type = velo_file_dirent_type(dp, de);
        n++;
        errno = 0;
    }
    if (errno != 0) { /* readdir failed partway through */
        velo_dir_listing_t partial = {.entries = entries, .count = n};
        velo_file_dir_listing_free(&partial);
        closedir(dp);
        return VELO_ERROR_FILE_READ;
    }
    closedir(dp); /* also closes fd */
    out->entries = entries;
    out->count = n;
    return VELO_SUCCESS;
}

#else /* _WIN32 */

/* The Windows half of the same primitives (backlog #54). The descriptors come
 * from the CRT's low-level IO (<io.h>: _open / _read / _write / _close), the
 * _-prefixed spellings because MSVC deprecates the bare POSIX names (the same
 * rule tests/test_helpers.h follows). Three properties differ from the POSIX
 * arm, and each is load-bearing:
 *
 * - _O_BINARY IS MANDATORY. Windows opens in TEXT mode by default, which
 *   translates CRLF on the way through: byte counts would stop matching file
 *   sizes, a written "\n" would come back as two bytes, and every round-trip
 *   test would disagree with POSIX. Velo files are byte streams on both
 *   platforms.
 * - THE DESCRIPTORS ARE BLOCKING. There is no O_NONBLOCK for a CRT fd, and
 *   WSAPoll takes sockets alone, so nothing can park on one. That is exactly
 *   the POSIX behaviour for a REGULAR file (a regular-fd read never returns
 *   EAGAIN), which is what file.h has always documented. The one descriptor
 *   here that answers VELO_FILE_WOULDBLOCK is a pipe end, which is a socket
 *   (velo_ipc_pipe).
 * - _read / _write COUNT AN unsigned int, NOT A size_t. On LLP64 that is 32
 *   bits against a 64-bit size_t, so every request is clamped to INT_MAX;
 *   the callers already loop, so a >2GB file simply takes more passes.
 */

#include <fcntl.h>  /* _O_RDONLY / _O_BINARY / _O_CREAT / _O_TRUNC ... */
#include <io.h>     /* _open / _close / _chsize_s / _filelengthi64 ... */
#include <limits.h> /* INT_MAX — the _read/_write count clamp */
/* fopen/fread/fclose — velo_file_read_all keeps an INDEPENDENT blocking
 * slurp rather than driving the reader above, because there is no engine to
 * park on here. Two growth loops for one behaviour: change both or neither. */
#include <stdio.h>
#include <string.h>   /* strlen / memcpy (velo_file_stat's path buffer) —
                        MSVC's <stdio.h>/<io.h> do NOT declare them, so this is
                        the "compiles on MinGW, breaks Visual Studio" class */
#include <sys/stat.h> /* _S_IREAD / _S_IWRITE (the _O_CREAT mode), and
                         _stat64 / struct _stat64 / _S_IFMT (velo_file_stat) */

#include "velo/ipc.h"
#include "velo/task_stdio.h"

#include "platform.h" /* WIN32_LEAN_AND_MEAN + <windows.h> */

/* The largest count one _read/_write call may be given (see the header note
 * above): a size_t request is clamped to this. */
static unsigned int
velo_file_win_chunk(size_t want)
{
    return want > (size_t)INT_MAX ? (unsigned int)INT_MAX : (unsigned int)want;
}

/* One read of a CRT descriptor or a pipe end, the one kind that can say
 * WOULDBLOCK: _read cannot, so a failed one never lands on EAGAIN here. */
static int
velo_file_win_read(int fd, void *buf, size_t want)
{
    if (velo_stdio_cancelled()) {
        errno = EIO;
        return -1;
    }
    unsigned int count = velo_file_win_chunk(want);
    return velo_ipc_fd_is_pipe(fd) ? (int)velo_ipc_pipe_read(fd, buf, count)
                                   : _read(fd, buf, count);
}

/* EPIPE on both kinds, the one spelling the callers read. */
static int
velo_file_win_write(int fd, const void *buf, size_t want)
{
    if (velo_stdio_cancelled()) {
        errno = EIO;
        return -1;
    }
    unsigned int count = velo_file_win_chunk(want);
    if (velo_ipc_fd_is_pipe(fd)) {
        return (int)velo_ipc_pipe_write(fd, buf, count);
    }
    velo_stdio_write_begin();
    int n = _write(fd, buf, count);
    if (n < 0 && velo_stdio_write_broke(errno)) {
        errno = EPIPE;
    }
    return n;
}

static velo_file_step_t
velo_file_win_failed(int fd)
{
    return velo_ipc_fd_is_pipe(fd) && errno == EAGAIN ? VELO_FILE_WOULDBLOCK
                                                      : VELO_FILE_ERROR;
}

velo_error_code_t
velo_file_reader_open_in(velo_file_reader_t *reader, int dirfd,
                         const char *path)
{
    (void)dirfd;
    if (reader == NULL || path == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    reader->fd = -1;
    reader->buf = NULL;
    reader->len = 0;
    reader->cap = 0;

    int fd = -1;
    velo_error_code_t open_rc = velo_file_root_open(
        path, _O_RDONLY | _O_BINARY | _O_NOINHERIT, 0, false, &fd);
    if (open_rc != VELO_SUCCESS) {
        return open_rc;
    }
    /* Size the buffer from the file length when known, mirroring the POSIX
     * fstat path; a non-seekable handle reports <= 0 and falls back to the
     * small growing buffer. The +1 always leaves room for the NUL. */
    size_t cap = VELO_FILE_BUF_MIN;
    long long sz = velo_ipc_fd_is_pipe(fd) ? 0 : _filelengthi64(fd);
    if (sz > 0) {
        cap = (size_t)sz + 1;
    }
    char *buf = malloc(cap);
    if (buf == NULL) {
        velo_ipc_fd_close(fd);
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    reader->fd = fd;
    reader->buf = buf;
    reader->cap = cap;
    return VELO_SUCCESS;
}

velo_file_step_t
velo_file_read_step(velo_file_reader_t *reader)
{
    /* A CLOSED (or never-opened) descriptor must fail cleanly. POSIX hands
     * back EBADF for free; the UCRT instead validates the fd and calls the
     * INVALID PARAMETER HANDLER, whose default terminates the process (a
     * debug CRT pops an assertion dialog). User-reachable from the language:
     * `f = open(p) !` then `close(f)` then `read(f)`. Not a theoretical
     * difference — and the MinGW cross-build cannot show it, because old
     * msvcrt merely sets EBADF, so neither the compile nor a wine run
     * catches it. Review Blocker. */
    if (reader->fd < 0) {
        return VELO_FILE_ERROR;
    }
    for (;;) {
        if (reader->len + 1 >= reader->cap) { /* keep room for a byte + NUL */
            size_t newcap =
                reader->cap > 0 ? reader->cap * 2 : VELO_FILE_BUF_MIN;
            char *grown = realloc(reader->buf, newcap);
            if (grown == NULL) {
                return VELO_FILE_ERROR;
            }
            reader->buf = grown;
            reader->cap = newcap;
        }
        int n = velo_file_win_read(reader->fd, reader->buf + reader->len,
                                   reader->cap - 1 - reader->len);
        if (n > 0) {
            reader->len += (size_t)n;
            continue;
        }
        if (n == 0) { /* EOF */
            reader->buf[reader->len] = '\0';
            return VELO_FILE_DONE;
        }
        return velo_file_win_failed(reader->fd);
    }
}

velo_file_step_t
velo_file_read_some(velo_file_reader_t *reader, size_t max, size_t *got)
{
    *got = 0;
    if (reader->fd < 0 || max == 0) {
        return VELO_FILE_ERROR;
    }
    if (max > SIZE_MAX - reader->len - 1) {
        return VELO_FILE_ERROR;
    }
    size_t need = reader->len + max + 1; /* the chunk plus a NUL */
    if (need > reader->cap) {
        size_t newcap = reader->cap > 0 ? reader->cap : VELO_FILE_BUF_MIN;
        while (newcap < need) {
            newcap *= 2;
        }
        char *grown = realloc(reader->buf, newcap);
        if (grown == NULL) {
            return VELO_FILE_ERROR;
        }
        reader->buf = grown;
        reader->cap = newcap;
    }
    for (;;) {
        int n = velo_file_win_read(reader->fd, reader->buf + reader->len, max);
        if (n > 0) {
            reader->len += (size_t)n;
            *got = (size_t)n;
            reader->buf[reader->len] = '\0';
            return VELO_FILE_DONE;
        }
        if (n == 0) {
            reader->buf[reader->len] = '\0';
            return VELO_FILE_DONE;
        }
        return velo_file_win_failed(reader->fd);
    }
}

void
velo_file_reader_close(velo_file_reader_t *reader)
{
    if (reader == NULL) {
        return;
    }
    if (reader->fd >= 0) {
        velo_ipc_fd_close(reader->fd);
        reader->fd = -1;
    }
    free(reader->buf);
    reader->buf = NULL;
    reader->len = 0;
    reader->cap = 0;
}

velo_error_code_t
velo_file_writer_open(velo_file_writer_t *writer, const char *path, bool append)
{
    return velo_file_writer_open_mode(
        writer, path,
        append ? VELO_FILE_WRITE_APPEND : VELO_FILE_WRITE_TRUNCATE, 0644);
}

velo_error_code_t
velo_file_writer_open_mode_in(velo_file_writer_t *writer, int dirfd,
                              const char *path, velo_file_write_mode_t mode,
                              int perm)
{
    (void)dirfd;
    if (writer == NULL || path == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    writer->fd = -1;
    writer->buf = NULL;
    writer->len = 0;
    writer->sent = 0;
    writer->cap = 0;
    if (mode == VELO_FILE_WRITE_EXCLUSIVE && velo_file_is_device(path)) {
        return VELO_ERROR_FILE_EXISTS; /* a device always exists */
    }
    bool append = mode == VELO_FILE_WRITE_APPEND;
    int flags = _O_WRONLY | _O_CREAT | _O_BINARY | _O_NOINHERIT;
    flags |= append                              ? _O_APPEND
             : mode == VELO_FILE_WRITE_EXCLUSIVE ? _O_EXCL
                                                 : _O_TRUNC;
    /* Consulted only when _O_CREAT creates the file. Windows has no group or
     * other bits: the owner-write bit alone decides read-only or not. */
    int pmode = (perm & 0200) != 0 ? (_S_IREAD | _S_IWRITE) : _S_IREAD;
    int fd = -1;
    velo_error_code_t open_rc =
        velo_file_root_open(path, flags, pmode, true, &fd);
    if (open_rc != VELO_SUCCESS) {
        return open_rc;
    }
    /* _O_APPEND is the CRT's alone, at each _write: the handle a subprocess
     * inherits has only this offset. A device has none. */
    if (append && GetFileType((HANDLE)_get_osfhandle(fd)) == FILE_TYPE_DISK &&
        _lseeki64(fd, 0, SEEK_END) < 0) {
        _close(fd);
        return VELO_ERROR_FILE_OPEN;
    }
    writer->fd = fd;
    return VELO_SUCCESS;
}

velo_file_step_t
velo_file_write_step(velo_file_writer_t *writer)
{
    /* Same UCRT invalid-parameter trap as the read step above: a closed fd
     * must be an ERROR, not a process kill. Reachable as `close(f)` then
     * `write(f, …)` — velo_lang_file_close clears the fd but leaves
     * write_mode set, so the flush path still calls in here. */
    if (writer->fd < 0) {
        return writer->sent < writer->len ? VELO_FILE_ERROR : VELO_FILE_DONE;
    }
    while (writer->sent < writer->len) {
        int n = velo_file_win_write(writer->fd, writer->buf + writer->sent,
                                    writer->len - writer->sent);
        if (n > 0) {
            writer->sent += (size_t)n;
            continue;
        }
        /* 0 written with bytes still pending is a stuck write, so treat it as
         * an error rather than spinning forever. */
        return n < 0 ? velo_file_win_failed(writer->fd) : VELO_FILE_ERROR;
    }
    return VELO_FILE_DONE;
}

void
velo_file_writer_close(velo_file_writer_t *writer)
{
    if (writer == NULL) {
        return;
    }
    if (writer->fd >= 0) {
        velo_ipc_fd_close(writer->fd);
        writer->fd = -1;
    }
    free(writer->buf);
    writer->buf = NULL;
    writer->len = 0;
    writer->sent = 0;
    writer->cap = 0;
}

/* Only a disk file has a position: _lseeki64 on a pipe or a console answers
 * an undefined value rather than failing, so the type is asked first. */
static bool
velo_file_win_seekable(int fd)
{
    if (fd < 0 || velo_ipc_fd_is_pipe(fd)) {
        return false;
    }
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    return h != INVALID_HANDLE_VALUE && GetFileType(h) == FILE_TYPE_DISK;
}

velo_error_code_t
velo_file_open_read_write_in(int dirfd, const char *path, bool create,
                             velo_file_write_mode_t mode, int perm, int *out_fd)
{
    (void)dirfd;
    if (path == NULL || out_fd == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    *out_fd = -1;
    if (create && mode == VELO_FILE_WRITE_EXCLUSIVE &&
        velo_file_is_device(path)) {
        return VELO_ERROR_FILE_EXISTS; /* a device always exists */
    }
    int flags = _O_RDWR | _O_BINARY | _O_NOINHERIT;
    if (create) {
        flags |= _O_CREAT | (mode == VELO_FILE_WRITE_APPEND      ? _O_APPEND
                             : mode == VELO_FILE_WRITE_EXCLUSIVE ? _O_EXCL
                                                                 : _O_TRUNC);
    }
    /* As velo_file_writer_open_mode: only the owner-write bit counts. */
    int pmode = (perm & 0200) != 0 ? (_S_IREAD | _S_IWRITE) : _S_IREAD;
    return velo_file_root_open(path, flags, pmode, create, out_fd);
}

/* Windows has no pread/pwrite on a CRT descriptor: move the offset, do the
 * I/O, and put the offset back. A File belongs to one task, so nothing sees
 * the moment between. */
long
velo_file_fd_read_at(int fd, int64_t pos, void *buf, size_t n)
{
    if (!velo_file_win_seekable(fd)) {
        errno = ESPIPE;
        return -1;
    }
    __int64 saved = _telli64(fd);
    if (saved < 0 || _lseeki64(fd, (__int64)pos, SEEK_SET) < 0) {
        return -1;
    }
    int got = _read(fd, buf, velo_file_win_chunk(n));
    int err = errno;
    (void)_lseeki64(fd, saved, SEEK_SET);
    errno = err;
    return (long)got;
}

int
velo_file_fd_write_at(int fd, int64_t pos, const void *buf, size_t n)
{
    if (!velo_file_win_seekable(fd)) {
        errno = ESPIPE;
        return -1;
    }
    __int64 saved = _telli64(fd);
    if (saved < 0 || _lseeki64(fd, (__int64)pos, SEEK_SET) < 0) {
        return -1;
    }
    const char *p = buf;
    int rc = 0;
    while (n > 0) {
        int put = _write(fd, p, velo_file_win_chunk(n));
        if (put < 0) {
            rc = -1;
            break;
        }
        p += put;
        n -= (size_t)put;
    }
    int err = errno;
    (void)_lseeki64(fd, saved, SEEK_SET);
    errno = err;
    return rc;
}

velo_error_code_t
velo_file_fd_seek(int fd, int64_t pos)
{
    if (!velo_file_win_seekable(fd)) {
        return VELO_ERROR_FILE_NOT_SEEKABLE;
    }
    return _lseeki64(fd, (__int64)pos, SEEK_SET) >= 0 ? VELO_SUCCESS
                                                      : VELO_ERROR_FILE_OPEN;
}

int64_t
velo_file_fd_tell(int fd)
{
    if (!velo_file_win_seekable(fd)) {
        return -1;
    }
    __int64 off = _telli64(fd);
    return off >= 0 ? (int64_t)off : -1;
}

bool
velo_file_fd_is_regular(int fd)
{
    struct _stat64 st;
    return velo_file_win_seekable(fd) && _fstat64(fd, &st) == 0 &&
           (st.st_mode & _S_IFMT) == _S_IFREG;
}

int
velo_file_fd_dup(int fd)
{
    if (velo_ipc_fd_is_pipe(fd)) {
        /* A pipe end (pipe(), a device's feed) is a socket here, no CRT
         * descriptor: the caller works on @p fd itself. */
        errno = EBADF;
        return -1;
    }
    return _dup(fd);
}

void
velo_file_fd_close(int fd)
{
    if (fd >= 0) {
        (void)_close(fd);
    }
}

velo_error_code_t
velo_file_fd_close_checked(int fd)
{
    if (fd < 0 || _close(fd) == 0) {
        return VELO_SUCCESS;
    }
    return velo_file_open_error(errno);
}

long
velo_file_fd_read(int fd, void *buf, size_t n)
{
    return (long)_read(fd, buf, velo_file_win_chunk(n));
}

int
velo_file_fd_write_all(int fd, const void *buf, size_t n)
{
    const char *p = buf;
    while (n > 0) {
        int put = _write(fd, p, velo_file_win_chunk(n));
        if (put <= 0) {
            if (put == 0) {
                errno = EIO; /* no progress: never loop on it */
            }
            return -1;
        }
        p += put;
        n -= (size_t)put;
    }
    return 0;
}

bool
velo_file_fd_reread(int fd)
{
    /* A seek to where the descriptor is clears the CRT's end-of-input mark,
     * which would otherwise answer every later _read with 0 at once. */
    return velo_file_fd_is_regular(fd) && _lseeki64(fd, 0, SEEK_CUR) >= 0;
}

velo_error_code_t
velo_file_read_all(const char *path, char **out_buf, size_t *out_len)
{
    if (out_buf == NULL || out_len == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    *out_buf = NULL;
    *out_len = 0;

    FILE *fp = fopen(path, "rb");
    if (fp == NULL) {
        return VELO_ERROR_FILE_OPEN;
    }
    size_t cap = 4096;
    size_t len = 0;
    char *buf = malloc(cap);
    if (buf == NULL) {
        fclose(fp);
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    for (;;) {
        if (len + 1 >= cap) {
            size_t newcap = cap * 2;
            char *grown = realloc(buf, newcap);
            if (grown == NULL) {
                free(buf);
                fclose(fp);
                return VELO_ERROR_OUT_OF_MEMORY;
            }
            buf = grown;
            cap = newcap;
        }
        size_t n = fread(buf + len, 1, cap - 1 - len, fp);
        len += n;
        if (n == 0) {
            break;
        }
    }
    int err = ferror(fp);
    fclose(fp);
    if (err) {
        free(buf);
        return VELO_ERROR_FILE_READ;
    }
    buf[len] = '\0';
    *out_buf = buf;
    *out_len = len;
    return VELO_SUCCESS;
}

/* The Windows arm. `_stat64` rather than `_stat`, so a file over 2 GB reports
 * its real size instead of a truncated one — the same 64-bit care the reader's
 * _filelengthi64 takes. A TRAILING SEPARATOR is stripped first: `_stat64`
 * rejects "C:\\dir\\" with EINVAL where POSIX's stat accepts "dir/", and
 * without this a directory would report exists=false purely because the caller
 * wrote a separator the other platform tolerates. */
velo_error_code_t
velo_file_stat(const char *path, velo_file_info_t *out)
{
    if (path == NULL || out == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    out->exists = false;
    out->is_dir = false;
    out->is_file = false;
    out->size = 0;

    char trimmed[VELO_FILE_PATH_MAX];
    size_t n = strlen(path);
    if (n >= sizeof trimmed) {
        /* Same answer as the POSIX arm gives an over-long path (stat's
         * ENAMETOOLONG -> exists = false): one public API must not return two
         * different codes for one input depending on the platform. */
        return VELO_SUCCESS;
    }
    memcpy(trimmed, path, n + 1);
    /* Keep a ROOT's separator ("C:\\", "\\"): stripping it would ask about a
     * drive-relative name instead of the root itself. A UNC share root
     * ("\\\\server\\share\\") is not exempted here — it strips to the share,
     * which _stat64 answers for. */
    bool had_sep = false;
    while (n > 1 && (trimmed[n - 1] == '\\' || trimmed[n - 1] == '/') &&
           !(n == 3 && trimmed[1] == ':')) {
        trimmed[n - 1] = '\0';
        n--;
        had_sep = true;
    }

    struct _stat64 st;
    if (_stat64(trimmed, &st) != 0) {
        return VELO_SUCCESS;
    }
    /* A TRAILING SEPARATOR ASSERTS "directory", and POSIX enforces that:
     * stat("file/") is ENOTDIR, so the POSIX arm answers exists = false. The
     * strip above would otherwise make Windows answer for the FILE — the same
     * path reporting a 10-byte regular file here and nothing there, with no
     * diagnostic on either side. Reachable from velo through the verbatim
     * `Path(...)` constructor, which does not normalize. */
    if (had_sep && (st.st_mode & _S_IFMT) != _S_IFDIR) {
        return VELO_SUCCESS;
    }
    out->exists = true;
    /* `& _S_IFMT` rather than a bare bit test: the file-type field is an
     * enumeration in those bits, not independent flags (POSIX spells the same
     * thing S_ISDIR). */
    out->is_dir = (st.st_mode & _S_IFMT) == _S_IFDIR;
    out->is_file = (st.st_mode & _S_IFMT) == _S_IFREG;
    if (out->is_file) {
        out->size = (int64_t)st.st_size;
    }
    return VELO_SUCCESS;
}

#endif /* _WIN32 */

void
velo_file_root_resolve(void)
{
    velo_file_root_ensure_configured();
}
