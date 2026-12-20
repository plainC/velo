/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file file_win_root.c
 * @brief The Windows --file-root sandbox: the root's state and configuration,
 *        the path checks that resolve every junction and link, the checked
 *        open and the rooted stat, meta, resolve and listing entry points.
 *        Built on Windows only; the POSIX arm lives in file.c.
 */

#if defined(_WIN32)

#if !defined(_CRT_RAND_S)
#define _CRT_RAND_S /* rand_s, for the random devices: before <stdlib.h>. */
#endif

#include <errno.h>
#include <fcntl.h> /* _O_RDONLY / _O_BINARY / _O_CREAT / _O_TRUNC ... */
#include <io.h>    /* _open / _close / _chsize_s / _get_osfhandle */
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/core/file_internal.h"
#include "velo/core/thread.h" /* the device feed */
#include "velo/file.h"
#include "velo/ipc.h"
#include "velo/text_out.h"
#include "velo/utils/log.h" /* the active-mechanism log line */

#include "platform.h" /* WIN32_LEAN_AND_MEAN + <windows.h> (GetFullPathNameA) */

/* ---------------------------------------------------------------------
 * The file-root sandbox, Windows half. There is no
 * openat2 equivalent here, so this platform ALWAYS runs the path-checked
 * fallback the POSIX arm falls back to on ENOSYS: canonicalize
 * (GetFullPathNameA) then prefix-compare against the root's own canonical
 * form. THE SAME TOCTOU CAVEAT applies (see the POSIX arm's comment) — and
 * it is WEAKER here still: GetFullPathNameA is a purely lexical
 * normalisation (drive letter, backslashes, '..'/'.' collapsed) and does
 * NOT resolve reparse points/symlinks the way POSIX realpath does, so the
 * lexical check alone misses a symlink or junction planted inside the root
 * that points outside it; the final-path checks below (every reparse point
 * resolved) catch it. The check stays path-based, not kernel-enforced: see
 * velo_file_root_is_kernel_enforced (always false here) and
 * docs/file-root.md.
 */
enum {
    VELO_FILE_ROOT_UNCONFIGURED = 0,
    VELO_FILE_ROOT_CONFIGURING = 1,
    VELO_FILE_ROOT_CONFIGURED = 2
};
static atomic_int g_file_root_cfg_state = VELO_FILE_ROOT_UNCONFIGURED;
static bool g_file_root_active = false;
static char g_file_root_canon[VELO_FILE_PATH_MAX];
static size_t g_file_root_canon_len = 0;
/* The root as a directory to OPEN: the canonical form plus its separator.
 * "C:" alone names the current directory of drive C, and a UNC share root
 * needs its separator too, so a drive or share root keeps it here. */
static char g_file_root_dir[VELO_FILE_PATH_MAX];

static void
velo_file_root_clear(void)
{
    g_file_root_active = false;
    g_file_root_canon[0] = '\0';
    g_file_root_canon_len = 0;
    g_file_root_dir[0] = '\0';
}

/* A path cut from "<root>\\name" down to exactly the root is the root itself:
 * give it the separator form, which names the root and not the drive's
 * current directory (or, for a share root, a name no call accepts). */
static void
velo_file_win_root_form(char *path)
{
    if (strcmp(path, g_file_root_canon) == 0) {
        memcpy(path, g_file_root_dir, g_file_root_canon_len + 2);
    }
}

static velo_error_code_t
velo_file_root_configure(const char *path)
{
    velo_file_root_clear();
    char canon[VELO_FILE_PATH_MAX];
    DWORD n = GetFullPathNameA(path, sizeof canon, canon, NULL);
    if (n == 0 || n >= sizeof canon) {
        return VELO_ERROR_FILE_OPEN;
    }
    DWORD attrs = GetFileAttributesA(canon);
    if (attrs == INVALID_FILE_ATTRIBUTES ||
        !(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        return VELO_ERROR_FILE_OPEN;
    }
    memcpy(g_file_root_canon, canon, (size_t)n + 1);
    g_file_root_canon_len = (size_t)n;
    /* Strip a trailing separator (GetFullPathName can hand one back for a
     * root like "C:\\") so the prefix check below has one shape to compare
     * against, matching the POSIX arm's realpath (which never trails one). */
    if (g_file_root_canon_len > 0 &&
        g_file_root_canon[g_file_root_canon_len - 1] == '\\') {
        g_file_root_canon[--g_file_root_canon_len] = '\0';
    }
    int dn = snprintf(g_file_root_dir, sizeof g_file_root_dir, "%s\\",
                      g_file_root_canon);
    if (dn < 0 || (size_t)dn >= sizeof g_file_root_dir) {
        velo_file_root_clear();
        return VELO_ERROR_FILE_OPEN;
    }
    g_file_root_active = true;
    VELO_INFO("file root %s (path-checked; see the seam's caveat)",
              g_file_root_canon);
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
    return false; /* no openat2 equivalent on this platform */
}

void
velo_file_root_set_resolve_races(int count)
{
    (void)count; /* only the Linux kernel arm has a walk to race */
}

void
velo_file_root_ensure_configured(void)
{
    int expected = VELO_FILE_ROOT_UNCONFIGURED;
    if (!atomic_compare_exchange_strong_explicit(
            &g_file_root_cfg_state, &expected, VELO_FILE_ROOT_CONFIGURING,
            memory_order_acq_rel, memory_order_acquire)) {
        while (atomic_load_explicit(&g_file_root_cfg_state,
                                    memory_order_acquire) ==
               VELO_FILE_ROOT_CONFIGURING) {
            /* deliberately busy: see the POSIX arm's identical comment */
        }
        return;
    }
    const char *env_root = getenv("VELO_FILE_ROOT");
    if (env_root != NULL) {
        /* See the POSIX arm's identical comment: an --emit-lib library's
         * host may configure no log stream, so VELO_WARNING may be a silent
         * no-op here — this writes directly to stderr instead. */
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

/* True for a leading drive letter ("C:\\" / "C:/"), a UNC/rooted backslash
 * ("\\\\server\\share", "\\x"), or a rooted forward slash ("/x") — Windows'
 * several spellings of "absolute", all refused the same way POSIX refuses a
 * leading '/' (DEC-80-4: no root-relative rebasing). */
static bool
velo_file_root_win_is_absolute(const char *path)
{
    if (path[0] == '\\' || path[0] == '/') {
        return true;
    }
    return ((path[0] >= 'A' && path[0] <= 'Z') ||
            (path[0] >= 'a' && path[0] <= 'z')) &&
           path[1] == ':';
}

/* DENIED, naming the device on the log, when @p rel (a path below the root)
 * has a DOS device name for a segment: Windows opens CON, NUL, COM1 ... under
 * any directory, with or without an extension, so the name would resolve to
 * the device and not to a file beneath the root. */
static velo_error_code_t
velo_file_win_refuse_device(const char *rel)
{
    char dev[16];
    if (!velo_file_dos_device_name(rel, dev, sizeof dev)) {
        return VELO_SUCCESS;
    }
    VELO_WARNING("--file-root: '%s' names the DOS device %s, which no file "
                 "beneath the root can have; refused",
                 rel, dev);
    return VELO_ERROR_FILE_DENIED;
}

/* Resolve an already ROOT-JOINED path and prefix-check it against the
 * active root's canonical form — the resolve-then-prefix core shared by the
 * chokepoint below, @ref velo_file_stat_rooted, and
 * @ref velo_file_root_resolve_path, so this logic has exactly ONE
 * copy rather than a third inline copy per caller. Mirrors the POSIX arm's
 * identically-named helper; see its comment for the full for_create
 * rationale (this is the same contract, GetFullPathNameA/GetFileAttributesA
 * in place of realpath/lstat).
 *
 * `for_create` false ALSO requires the resolved target to actually exist
 * (GetFullPathNameA is purely lexical and, unlike POSIX realpath, never
 * fails just because nothing is there) — which velo_file_stat_rooted below
 * reuses unchanged: it collapses every non-SUCCESS reason to the same
 * all-fields-zeroed "absent" answer, which is exactly what calling
 * @ref velo_file_stat on a target that turned out missing would have
 * reported anyway, so folding the existence check in here changes nothing
 * observable for that caller either. */
static velo_error_code_t
velo_file_root_check_joined(const char *joined, bool for_create,
                            char *check_target, size_t check_target_cap)
{
    if (strncmp(joined, g_file_root_canon, g_file_root_canon_len) == 0 &&
        joined[g_file_root_canon_len] == '\\') {
        velo_error_code_t drc =
            velo_file_win_refuse_device(joined + g_file_root_canon_len + 1);
        if (drc != VELO_SUCCESS) {
            return drc;
        }
    }
    if (for_create) {
        DWORD leaf_attrs = GetFileAttributesA(joined);
        if (leaf_attrs == INVALID_FILE_ATTRIBUTES) {
            /* Nothing at the leaf yet: the ordinary "create a new file"
             * case — check its PARENT directory instead. */
            char scratch[VELO_FILE_PATH_MAX];
            size_t jn = strlen(joined);
            if (jn >= sizeof scratch) {
                return VELO_ERROR_FILE_OPEN;
            }
            memcpy(scratch, joined, jn + 1);
            char *sep1 = strrchr(scratch, '\\');
            char *sep2 = strrchr(scratch, '/');
            char *sep = sep1 > sep2 ? sep1 : sep2;
            if (sep == NULL) {
                return VELO_ERROR_FILE_OPEN; /* no parent segment at all */
            }
            *sep = '\0';
            velo_file_win_root_form(scratch);
            DWORD n = GetFullPathNameA(scratch, (DWORD)check_target_cap,
                                       check_target, NULL);
            if (n == 0 || n >= check_target_cap) {
                return VELO_ERROR_FILE_OPEN; /* the name does not resolve */
            }
        } else if (leaf_attrs & FILE_ATTRIBUTE_REPARSE_POINT) {
            /* SOMETHING is already at the leaf and it is a reparse point
             * (a symlink or a junction) —
             * unlike POSIX's realpath, GetFullPathNameA is LEXICAL
             * ONLY (see the seam's caveat) and cannot safely resolve where
             * a reparse point actually leads, dangling or not — so an
             * EXISTING reparse point at a create target is refused
             * outright, unconditionally. This is the one case in the whole
             * seam where the fallback is STRICTER than "resolve and
             * prefix-check" would be: there is nothing safe to resolve. */
            return VELO_ERROR_FILE_DENIED;
        } else {
            /* An ordinary existing file or directory (no reparse point):
             * resolve and prefix-check the FULL LEAF exactly like the read
             * branch below, so overwriting a real file INSIDE the root
             * keeps working. */
            DWORD n = GetFullPathNameA(joined, (DWORD)check_target_cap,
                                       check_target, NULL);
            if (n == 0 || n >= check_target_cap) {
                return VELO_ERROR_FILE_OPEN;
            }
        }
    } else {
        DWORD n = GetFullPathNameA(joined, (DWORD)check_target_cap,
                                   check_target, NULL);
        if (n == 0 || n >= check_target_cap) {
            return VELO_ERROR_FILE_OPEN; /* the name does not resolve */
        }
    }
    bool under_root =
        strncmp(check_target, g_file_root_canon, g_file_root_canon_len) == 0 &&
        (check_target[g_file_root_canon_len] == '\\' ||
         check_target[g_file_root_canon_len] == '\0');
    if (!under_root) {
        return VELO_ERROR_FILE_DENIED; /* before any existence check */
    }
    if (!for_create &&
        GetFileAttributesA(check_target) == INVALID_FILE_ATTRIBUTES) {
        return VELO_ERROR_FILE_NOT_FOUND; /* missing, inside the root */
    }
    return VELO_SUCCESS;
}

/* The final path of the existing @p path, every reparse point resolved,
 * into @p out: false when it cannot be opened or named. */
static bool
velo_file_win_final(const char *path, char *out, size_t cap)
{
    HANDLE h =
        CreateFileA(path, FILE_READ_ATTRIBUTES,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD n =
        GetFinalPathNameByHandleA(h, out, (DWORD)cap, FILE_NAME_NORMALIZED);
    DWORD err = n == 0 ? GetLastError() : ERROR_FILENAME_EXCED_RANGE;
    CloseHandle(h);
    if (n == 0 || n >= cap) {
        SetLastError(err); /* a missing path is answered from CreateFileA */
        return false;
    }
    return true;
}

/* Is @p final_path, a final path (every reparse point resolved), the active
 * root's or beneath it? The root's own final path is resolved here. */
static bool
velo_file_win_final_in_root(const char *final_path)
{
    char final_root[VELO_FILE_PATH_MAX];
    if (!velo_file_win_final(g_file_root_dir, final_root, sizeof final_root)) {
        return false;
    }
    size_t rn = strlen(final_root);
    while (rn > 0 && final_root[rn - 1] == '\\') {
        final_root[--rn] = '\0';
    }
    return _strnicmp(final_path, final_root, rn) == 0 &&
           (final_path[rn] == '\\' || final_path[rn] == '\0');
}

/* Does the file open on @p fd lie beneath the root once every junction and
 * link is resolved? The open follows one in the leaf, which the lexical
 * check before it cannot see. */
static bool
velo_file_win_fd_in_root(int fd)
{
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    char final_path[VELO_FILE_PATH_MAX];
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD n = GetFinalPathNameByHandleA(h, final_path, (DWORD)sizeof final_path,
                                        FILE_NAME_NORMALIZED);
    return n > 0 && n < sizeof final_path &&
           velo_file_win_final_in_root(final_path);
}

velo_error_code_t
velo_file_win_root_view(const char *final_path, char *out, size_t out_cap)
{
    char final_root[VELO_FILE_PATH_MAX];
    if (out_cap == 0 ||
        !velo_file_win_final(g_file_root_dir, final_root, sizeof final_root)) {
        return VELO_ERROR_FILE_DENIED;
    }
    size_t rn = strlen(final_root);
    while (rn > 0 && final_root[rn - 1] == '\\') {
        final_root[--rn] = '\0';
    }
    if (_strnicmp(final_path, final_root, rn) != 0 ||
        (final_path[rn] != '\\' && final_path[rn] != '\0')) {
        return VELO_ERROR_FILE_DENIED;
    }
    /* The root's own text is never told: "/" stands for it. */
    const char *rest = final_path + rn;
    size_t n = strlen(rest);
    if (n + 2 > out_cap) {
        return VELO_ERROR_FILE_OPEN;
    }
    if (n == 0) {
        memcpy(out, "/", 2);
        return VELO_SUCCESS;
    }
    for (size_t i = 0; i <= n; i++) {
        out[i] = rest[i] == '\\' ? '/' : rest[i];
    }
    return VELO_SUCCESS;
}

/* Cut @p path at its last separator, in place: false when it has none. */
static bool
velo_file_win_cut_leaf(char *path)
{
    char *sep1 = strrchr(path, '\\');
    char *sep2 = strrchr(path, '/');
    char *sep = sep1 > sep2 ? sep1 : sep2;
    if (sep == NULL) {
        return false;
    }
    *sep = '\0';
    return true;
}

/* Does the parent of the root-joined @p joined lie beneath the root once
 * every junction and link is resolved? A create or truncate acts before the
 * opened handle can be checked, so it asks this first. NOT_FOUND only when
 * the nearest existing ancestor resolves beneath the root: the refusal must
 * not depend on whether something outside it exists, or a sandboxed program
 * probes the host through a junction (velo_file_root_missing_answer's rule,
 * for the POSIX fallback). */
static velo_error_code_t
velo_file_win_parent_in_root(const char *joined)
{
    char parent[VELO_FILE_PATH_MAX];
    size_t n = strlen(joined);
    if (n >= sizeof parent) {
        return VELO_ERROR_FILE_OPEN;
    }
    memcpy(parent, joined, n + 1);
    (void)velo_file_win_cut_leaf(parent); /* joined holds the root's '\\' */
    velo_file_win_root_form(parent);
    char final_path[VELO_FILE_PATH_MAX];
    if (velo_file_win_final(parent, final_path, sizeof final_path)) {
        return velo_file_win_final_in_root(final_path) ? VELO_SUCCESS
                                                       : VELO_ERROR_FILE_DENIED;
    }
    /* The parent did not resolve. The nearest ancestor that exists as a node
     * must, and beneath the root: a dangling junction or one leading out is
     * DENIED whatever lies past it, and a parent node that exists but does
     * not resolve is DENIED by the same test. */
    while (GetFileAttributesA(parent) == INVALID_FILE_ATTRIBUTES) {
        if (strlen(parent) <= g_file_root_canon_len ||
            !velo_file_win_cut_leaf(parent)) {
            return VELO_ERROR_FILE_DENIED;
        }
        velo_file_win_root_form(parent);
    }
    return velo_file_win_final(parent, final_path, sizeof final_path) &&
                   velo_file_win_final_in_root(final_path)
               ? VELO_ERROR_FILE_NOT_FOUND
               : VELO_ERROR_FILE_DENIED;
}

velo_error_code_t
velo_file_win_target(const velo_file_base_t *base, const char *path, char *out,
                     size_t cap)
{
    velo_file_root_ensure_configured();
    bool relative = !velo_file_root_win_is_absolute(path);
    int n;
    if (!g_file_root_active) {
        n = relative && base != NULL && base->dir != NULL
                ? snprintf(out, cap, "%s\\%s", base->dir, path)
                : snprintf(out, cap, "%s", path);
        return n < 0 || (size_t)n >= cap ? VELO_ERROR_FILE_OPEN : VELO_SUCCESS;
    }
    if (base != NULL) {
        return VELO_ERROR_INVALID_ARGUMENT; /* sessions define it (file.h) */
    }
    if (!relative) {
        return VELO_ERROR_FILE_DENIED;
    }
    velo_error_code_t drc = velo_file_win_refuse_device(path);
    if (drc != VELO_SUCCESS) {
        return drc;
    }
    n = snprintf(out, cap, "%s\\%s", g_file_root_canon, path);
    if (n < 0 || (size_t)n >= cap) {
        return VELO_ERROR_FILE_OPEN;
    }
    /* The parent is what must lie beneath the root; the leaf is acted on
     * itself, a reparse point never followed. */
    char parent[VELO_FILE_PATH_MAX];
    memcpy(parent, out, (size_t)n + 1);
    (void)velo_file_win_cut_leaf(parent); /* out holds the root's '\\' */
    velo_file_win_root_form(parent);
    char resolved[VELO_FILE_PATH_MAX];
    velo_error_code_t rc =
        velo_file_root_check_joined(parent, false, resolved, sizeof resolved);
    /* The check above is lexical: a junction or a link in the parent can
     * still lead outside, and a missing parent is NOT_FOUND only once the
     * path to it is proved to stay beneath the root. */
    return rc == VELO_SUCCESS || rc == VELO_ERROR_FILE_NOT_FOUND
               ? velo_file_win_parent_in_root(out)
               : rc;
}

/* The one policy chokepoint velo_file_reader_open and velo_file_writer_open
 * both call. `for_create` distinguishes the writer's _O_CREAT arm — its
 * target may not exist yet, so the check runs against the target's PARENT
 * directory instead. */
#define VELO_FILE_DEVICE_CHUNK 4096

/* What feeds a read end of /dev/zero or a random device. */
typedef struct {
    int fd;
    bool random;
} velo_file_device_feed_t;

/* Windows has no such device, so a thread writes one into a pipe end
 * (velo_ipc_pipe), which reads, waits and parks as any task's pipe does. The
 * reader's close is the feed's end, as EPIPE at its next write. */
static void *
velo_file_device_feed(void *arg)
{
    velo_file_device_feed_t feed = *(velo_file_device_feed_t *)arg;
    free(arg);
    unsigned int chunk[VELO_FILE_DEVICE_CHUNK / sizeof(unsigned int)];
    memset(chunk, 0, sizeof chunk);
    for (;;) {
        for (size_t i = 0; feed.random && i < sizeof chunk / sizeof *chunk;
             i++) {
            if (rand_s(&chunk[i]) != 0) {
                velo_ipc_fd_close(feed.fd);
                return NULL;
            }
        }
        if (velo_ipc_pipe_write_all(feed.fd, chunk, sizeof chunk) != 0) {
            velo_ipc_fd_close(feed.fd);
            return NULL;
        }
    }
}

/* Opens a device of velo_file_is_device. Writes to any of them are discarded,
 * and /dev/null reads as an EOF: the NUL device does both. */
static int
velo_file_device_open(const char *path, int flags)
{
    if (strcmp(path, "/dev/null") == 0 ||
        (flags & (_O_WRONLY | _O_RDWR)) != 0) {
        return _open("NUL", flags & ~(_O_CREAT | _O_TRUNC | _O_APPEND), 0);
    }
    int ends[2];
    if (velo_ipc_pipe(ends) != 0) {
        return -1;
    }
    velo_file_device_feed_t *feed = malloc(sizeof(*feed));
    velo_thread_t thread;
    if (feed != NULL) {
        feed->fd = ends[1];
        feed->random = strcmp(path, "/dev/zero") != 0;
    }
    if (feed == NULL ||
        velo_thread_spawn(&thread, velo_file_device_feed, feed) != 0) {
        free(feed);
        velo_ipc_fd_close(ends[0]);
        velo_ipc_fd_close(ends[1]);
        return -1;
    }
    (void)velo_thread_detach(&thread);
    return ends[0];
}

/* A failed _open of @p path: the CRT answers EACCES for a directory, which
 * is IS_DIR as on POSIX. Not for a rooted open: see
 * velo_file_win_rooted_open_error. */
static velo_error_code_t
velo_file_win_open_error(const char *path, int err)
{
    DWORD attrs = GetFileAttributesA(path);
    if (err == EACCES && attrs != INVALID_FILE_ATTRIBUTES &&
        (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return VELO_ERROR_FILE_IS_DIR;
    }
    return velo_file_open_error(err);
}

/* DENIED unless the parent of the root-joined @p joined, and @p joined itself
 * when it is a reparse point, lie beneath the root once every junction and
 * link is resolved (a dangling one is DENIED). SUCCESS or NOT_FOUND (the
 * parent's way stays inside, parent_in_root's answer) mean the node's own
 * answer may be given: the stat, listing and resolve entry points use it. */
static velo_error_code_t
velo_file_win_joined_in_root(const char *joined)
{
    velo_error_code_t prc = velo_file_win_parent_in_root(joined);
    if (prc != VELO_SUCCESS && prc != VELO_ERROR_FILE_NOT_FOUND) {
        return prc;
    }
    DWORD attrs = GetFileAttributesA(joined);
    char final_path[VELO_FILE_PATH_MAX];
    if (attrs != INVALID_FILE_ATTRIBUTES &&
        (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0 &&
        !(velo_file_win_final(joined, final_path, sizeof final_path) &&
          velo_file_win_final_in_root(final_path))) {
        return VELO_ERROR_FILE_DENIED;
    }
    return prc;
}

/* The answer for a failed rooted _open of @p joined. The open followed any
 * junction or link in the path, so the error says what lies at its end: it
 * is given only once the parent and a reparse leaf are proved beneath the
 * root, else DENIED, so a sandboxed program cannot probe what exists outside
 * (NOT_FOUND, PERMISSION and IS_DIR differ by the outside file). */
static velo_error_code_t
velo_file_win_rooted_open_error(const char *joined)
{
    int err = errno;
    velo_error_code_t prc = velo_file_win_joined_in_root(joined);
    if (prc != VELO_SUCCESS && prc != VELO_ERROR_FILE_NOT_FOUND) {
        return prc;
    }
    return velo_file_win_open_error(joined, err);
}

velo_error_code_t
velo_file_root_open(const char *path, int flags, int mode, bool for_create,
                    int *out_fd)
{
    velo_file_root_ensure_configured();
    if (velo_file_is_device(path)) {
        int fd = velo_file_device_open(path, flags);
        if (fd < 0) {
            return VELO_ERROR_FILE_OPEN; /* its pipe or feed thread failed */
        }
        *out_fd = fd;
        return VELO_SUCCESS;
    }
    if (!g_file_root_active) {
        int fd = _open(path, flags, mode);
        if (fd < 0) {
            return velo_file_win_open_error(path, errno);
        }
        *out_fd = fd;
        return VELO_SUCCESS;
    }
    if (velo_file_root_win_is_absolute(path)) {
        return VELO_ERROR_FILE_DENIED;
    }
    char joined[VELO_FILE_PATH_MAX];
    int jn = snprintf(joined, sizeof joined, "%s\\%s", g_file_root_canon, path);
    if (jn < 0 || (size_t)jn >= sizeof joined) {
        return VELO_ERROR_FILE_OPEN;
    }
    char check_target[VELO_FILE_PATH_MAX];
    velo_error_code_t check_rc = velo_file_root_check_joined(
        joined, for_create, check_target, sizeof check_target);
    if (check_rc == VELO_ERROR_FILE_NOT_FOUND) {
        /* The lexical check followed a junction out of the root to learn the
         * target is missing: NOT_FOUND only if the way there stays inside. */
        velo_error_code_t prc = velo_file_win_parent_in_root(joined);
        return prc == VELO_SUCCESS || prc == VELO_ERROR_FILE_NOT_FOUND
                   ? check_rc
                   : prc;
    }
    if (check_rc != VELO_SUCCESS) {
        return check_rc;
    }
    /* The open follows a junction or link anywhere in the path, and the
     * handle is checked only once it is open: a create is allowed only in a
     * parent proved beneath the root, and a truncate waits for the check. */
    if ((flags & (_O_CREAT | _O_TRUNC)) != 0) {
        check_rc = velo_file_win_parent_in_root(joined);
        if (check_rc != VELO_SUCCESS) {
            return check_rc;
        }
    }
    int fd = _open(joined, flags & ~_O_TRUNC, mode);
    if (fd < 0) {
        return velo_file_win_rooted_open_error(joined);
    }
    if (!velo_file_win_fd_in_root(fd)) {
        (void)_close(fd);
        return VELO_ERROR_FILE_DENIED;
    }
    errno_t terr = (flags & _O_TRUNC) != 0 ? _chsize_s(fd, 0) : 0;
    if (terr != 0) {
        (void)_close(fd);
        return velo_file_open_error(terr);
    }
    *out_fd = fd;
    return VELO_SUCCESS;
}

/* Windows twin of the POSIX arm's velo_file_stat_rooted (see its comment
 * there for the full rationale). */
velo_error_code_t
velo_file_stat_rooted_in(int dirfd, const char *path, velo_file_info_t *out)
{
    (void)dirfd;
    if (path == NULL || out == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    velo_file_root_ensure_configured();
    if (!g_file_root_active) {
        return velo_file_stat(path, out);
    }
    out->exists = false;
    out->is_dir = false;
    out->is_file = false;
    out->size = 0;
    if (velo_file_root_win_is_absolute(path)) {
        return VELO_SUCCESS;
    }
    char joined[VELO_FILE_PATH_MAX];
    int jn = snprintf(joined, sizeof joined, "%s\\%s", g_file_root_canon, path);
    if (jn < 0 || (size_t)jn >= sizeof joined) {
        return VELO_SUCCESS;
    }
    char resolved[VELO_FILE_PATH_MAX];
    if (velo_file_root_check_joined(joined, false, resolved, sizeof resolved) !=
        VELO_SUCCESS) {
        return VELO_SUCCESS; /* absent, escaping, or unreachable: reads as
                                 "absent" either way, never leaks which */
    }
    velo_error_code_t prc = velo_file_win_joined_in_root(joined);
    if (prc != VELO_SUCCESS) {
        return VELO_SUCCESS; /* outside, dangling or missing: "absent" too */
    }
    return velo_file_stat(resolved, out);
}

/* Windows twin of the POSIX velo_file_is_symlink_rooted: a reparse point
 * (a symbolic link or a junction) is the entry itself, never its target. */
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
            snprintf(joined, sizeof joined, "%s\\%s", g_file_root_canon, path);
        if (jn < 0 || (size_t)jn >= sizeof joined) {
            return false;
        }
        leaf = joined;
    }
    DWORD attrs = GetFileAttributesA(leaf);
    return attrs != INVALID_FILE_ATTRIBUTES &&
           (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

/* Windows twin of the POSIX velo_file_meta_rooted. Under a root the check is
 * lexical (GetFullPathNameA), so a reparse point it cannot see through is
 * never followed: asked to, the call is refused, as a create onto one is. */
velo_error_code_t
velo_file_meta_rooted_in(int dirfd, const char *path, bool follow,
                         velo_file_meta_t *out)
{
    (void)dirfd;
    if (path == NULL || out == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    memset(out, 0, sizeof *out);
    velo_file_root_ensure_configured();
    velo_error_code_t rc;
    if (path[0] == '\0') {
        rc = VELO_ERROR_FILE_NOT_FOUND; /* a root would answer for itself */
    } else if (velo_file_is_device(path)) {
        /* The runtime's own devices, emulated here (the open's rule). */
        out->type = VELO_FILE_TYPE_OTHER;
        out->perm = 0666;
        rc = VELO_SUCCESS;
    } else if (!g_file_root_active) {
        rc = velo_file_win_meta_path(path, follow, out);
    } else if (velo_file_root_win_is_absolute(path)) {
        rc = VELO_ERROR_FILE_DENIED;
    } else {
        char joined[VELO_FILE_PATH_MAX];
        char resolved[VELO_FILE_PATH_MAX];
        int jn =
            snprintf(joined, sizeof joined, "%s\\%s", g_file_root_canon, path);
        rc = jn < 0 || (size_t)jn >= sizeof joined
                 ? VELO_ERROR_FILE_OPEN
                 : velo_file_root_check_joined(joined, false, resolved,
                                               sizeof resolved);
        /* A junction in the parent can lead out: its parent must resolve
         * beneath the root, whether or not the leaf is followed, and a
         * missing name answers NOT_FOUND only from inside it. */
        if (rc == VELO_SUCCESS || rc == VELO_ERROR_FILE_NOT_FOUND) {
            velo_error_code_t prc = velo_file_win_parent_in_root(joined);
            rc = prc == VELO_SUCCESS || prc == VELO_ERROR_FILE_NOT_FOUND ? rc
                                                                         : prc;
        }
        if (rc == VELO_SUCCESS) {
            DWORD attrs = GetFileAttributesA(resolved);
            rc = follow && attrs != INVALID_FILE_ATTRIBUTES &&
                         (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0
                     ? VELO_ERROR_FILE_DENIED
                     : velo_file_win_meta_path(resolved, follow, out);
        }
    }
    if (rc != VELO_SUCCESS) {
        memset(out, 0, sizeof *out);
    }
    return rc;
}

/* Windows twin of the POSIX arm's velo_file_root_resolve_path (see its doc
 * comment in file.h for the full rationale). Always
 * the path-checked mechanism, same as every other Windows entry in this
 * seam — there is no `*at()`-style beneath-root primitive here at all, so
 * this is no weaker than velo_file_root_open's own Windows arm above. */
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
    if (velo_file_root_win_is_absolute(path)) {
        return VELO_ERROR_FILE_DENIED;
    }
    char joined[VELO_FILE_PATH_MAX];
    int jn = snprintf(joined, sizeof joined, "%s\\%s", g_file_root_canon, path);
    if (jn < 0 || (size_t)jn >= sizeof joined) {
        return VELO_ERROR_FILE_OPEN;
    }
    char check_target[VELO_FILE_PATH_MAX];
    velo_error_code_t check_rc = velo_file_root_check_joined(
        joined, for_create, check_target, sizeof check_target);
    if (check_rc == VELO_SUCCESS || check_rc == VELO_ERROR_FILE_NOT_FOUND) {
        /* The lexical check followed any junction to learn the node is
         * missing: NOT_FOUND only if the way there stays inside. */
        velo_error_code_t jrc = velo_file_win_joined_in_root(joined);
        if (jrc != VELO_SUCCESS && jrc != VELO_ERROR_FILE_NOT_FOUND) {
            return jrc;
        }
    }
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

/* velo_file_readdir_rooted's Windows arm. There is no
 * `*at()`-style directory-open primitive here (the same reason
 * velo_file_root_resolve_path's own comment gives), so this resolves the
 * path FIRST — via that function, reused unchanged rather than re-derived —
 * and then enumerates the validated (joined, unresolved) result with
 * FindFirstFileA/FindNextFileA, the same TOCTOU-shaped caveat every other
 * Windows entry in this seam already carries. `for_create` is false: the
 * "connect()-style" arm — see the POSIX arm's identical comment. */
velo_error_code_t
velo_file_readdir_rooted_in(int dirfd, const char *path,
                            velo_dir_listing_t *out)
{
    (void)dirfd;
    if (path == NULL || out == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    out->entries = NULL;
    out->count = 0;

    char resolved[VELO_FILE_PATH_MAX];
    velo_error_code_t rc =
        velo_file_root_resolve_path_in(path, false, resolved, sizeof resolved);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    char pattern[VELO_FILE_PATH_MAX];
    int pn = snprintf(pattern, sizeof pattern, "%s\\*", resolved);
    if (pn < 0 || (size_t)pn >= sizeof pattern) {
        return VELO_ERROR_FILE_OPEN;
    }

    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD why = GetLastError();
        return why == ERROR_FILE_NOT_FOUND || why == ERROR_PATH_NOT_FOUND
                   ? VELO_ERROR_FILE_NOT_FOUND
               : why == ERROR_DIRECTORY     ? VELO_ERROR_FILE_NOT_DIR
               : why == ERROR_ACCESS_DENIED ? VELO_ERROR_FILE_PERMISSION
                                            : VELO_ERROR_FILE_OPEN;
    }

    size_t cap = 0;
    size_t n = 0;
    velo_dir_entry_t *entries = NULL;
    do {
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0) {
            continue;
        }
        if (n == cap) {
            size_t newcap = cap == 0 ? 16 : cap * 2;
            velo_dir_entry_t *grown =
                realloc(entries, newcap * sizeof *entries);
            if (grown == NULL) {
                velo_dir_listing_t partial = {.entries = entries, .count = n};
                velo_file_dir_listing_free(&partial);
                FindClose(h);
                return VELO_ERROR_OUT_OF_MEMORY;
            }
            entries = grown;
            cap = newcap;
        }
        size_t namelen = strlen(fd.cFileName);
        char *name = malloc(namelen + 1);
        if (name == NULL) {
            velo_dir_listing_t partial = {.entries = entries, .count = n};
            velo_file_dir_listing_free(&partial);
            FindClose(h);
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        memcpy(name, fd.cFileName, namelen + 1);
        entries[n].name = name;
        /* TYPE, NEVER RESOLVED THROUGH A REPARSE POINT — dwFileAttributes
         * describes the entry ITSELF (a symlink/junction to a directory
         * carries FILE_ATTRIBUTE_REPARSE_POINT alongside
         * FILE_ATTRIBUTE_DIRECTORY without FindFirstFileA ever following it),
         * so this never resolves anything outside what the sandbox already
         * checked — see file.h's doc comment on this function. A reparse
         * point is deliberately reported as NOT a directory, mirroring the
         * POSIX arm's DT_LNK-is-false rule. */
        entries[n].is_dir =
            (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
            (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0;
        entries[n].type =
            (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0
                ? VELO_FILE_TYPE_SYMLINK
            : entries[n].is_dir ? VELO_FILE_TYPE_DIR
                                : VELO_FILE_TYPE_FILE;
        n++;
    } while (FindNextFileA(h, &fd));
    DWORD last_err = GetLastError();
    FindClose(h);
    if (last_err != ERROR_NO_MORE_FILES) {
        velo_dir_listing_t partial = {.entries = entries, .count = n};
        velo_file_dir_listing_free(&partial);
        return VELO_ERROR_FILE_READ;
    }
    out->entries = entries;
    out->count = n;
    return VELO_SUCCESS;
}

#else /* _WIN32 */

/* Nothing here on POSIX; keeps the translation unit non-empty. */
typedef int velo_file_win_root_posix_t;

#endif /* _WIN32 */
