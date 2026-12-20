/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/session.h"

#include <errno.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <direct.h> /* _getcwd */
#else
#include <fcntl.h>
#include <sys/stat.h> /* fstat, stat: the cwd text's check */
#include <unistd.h>   /* faccessat, readlink */
#endif

#include "velo/core/file_internal.h"
#include "velo/core/session_internal.h"
#include "velo/macros.h"     /* VELO_THREAD_LOCAL */
#include "velo/task_stdio.h" /* velo_task_session_running */
#include "velo/world.h"      /* velo_world_note_chdir */

#if defined(_WIN32)
#include "platform.h" /* <windows.h>: GetFileAttributesA */
#endif

#if defined(_WIN32)
#define SESSION_PROCESS_DIRFD (-1)
#elif defined(__linux__)
/* glibc spells O_PATH only under _GNU_SOURCE; its own name is always there. */
#if !defined(O_PATH) && defined(__O_PATH)
#define O_PATH __O_PATH
#endif
#define SESSION_PROCESS_DIRFD AT_FDCWD
#define SESSION_CWD_FLAGS (O_PATH | O_DIRECTORY | O_CLOEXEC)
#else
#define SESSION_PROCESS_DIRFD AT_FDCWD
/* O_SEARCH opens a directory that may be searched but not read (mode 0111),
 * as chdir(2) enters it. */
#if defined(O_SEARCH)
#define SESSION_CWD_FLAGS (O_SEARCH | O_DIRECTORY | O_CLOEXEC)
#else
#define SESSION_CWD_FLAGS (O_RDONLY | O_DIRECTORY | O_CLOEXEC)
#endif
#endif

/* Immutable once published, but for its count. */
struct velo_session_cwd {
    atomic_uint refs;
    int dirfd;   /* POSIX with no root: owned; otherwise -1 */
    bool rooted; /* text is a root-relative view ("" = the root) */
    char *text;  /* the absolute path, or the view */
};

/* The process cwd (or, under a root, the root): never counted, never freed. */
static velo_session_cwd_t g_process_cwd = {.dirfd = SESSION_PROCESS_DIRFD};
static _Atomic(char *) g_process_text;
static velo_session_t g_default_session = {.immortal = true};
static VELO_THREAD_LOCAL velo_session_cwd_t *tl_installed;

/* A spinlock: the section it guards is one load and one count (or one
 * swap), never a system call, so a waiter never spins long. */
void
velo_session_spin_lock(velo_session_t *s)
{
    while (atomic_exchange_explicit(&s->lock, true, memory_order_acquire)) {
    }
}

void
velo_session_spin_unlock(velo_session_t *s)
{
    atomic_store_explicit(&s->lock, false, memory_order_release);
}

/* The process cwd's text, read once: it never moves. "." when unreadable. */
static const char *
process_text(void)
{
    char *t = atomic_load_explicit(&g_process_text, memory_order_acquire);
    if (t != NULL) {
        return t;
    }
    char *made = malloc(VELO_FILE_PATH_MAX);
    if (made == NULL) {
        return ".";
    }
#if defined(_WIN32)
    bool ok = _getcwd(made, VELO_FILE_PATH_MAX) != NULL;
#else
    bool ok = getcwd(made, VELO_FILE_PATH_MAX) != NULL;
#endif
    if (!ok) {
        snprintf(made, VELO_FILE_PATH_MAX, ".");
    }
    char *expected = NULL;
    if (!atomic_compare_exchange_strong_explicit(&g_process_text, &expected,
                                                 made, memory_order_acq_rel,
                                                 memory_order_acquire)) {
        free(made);
        return expected;
    }
    return made;
}

static void
cwd_retain(velo_session_cwd_t *rec)
{
    if (rec != &g_process_cwd) {
        atomic_fetch_add_explicit(&rec->refs, 1, memory_order_relaxed);
    }
}

void
velo_session_cwd_release(velo_session_cwd_t *cwd)
{
    if (cwd == NULL || cwd == &g_process_cwd) {
        return;
    }
    if (atomic_fetch_sub_explicit(&cwd->refs, 1, memory_order_acq_rel) != 1) {
        return;
    }
#if !defined(_WIN32)
    if (cwd->dirfd >= 0) {
        (void)close(cwd->dirfd);
    }
#endif
    free(cwd->text);
    free(cwd);
}

/* A reference on @p s's record; the process record needs no lock. */
static velo_session_cwd_t *
cwd_take(velo_session_t *s)
{
    if (atomic_load_explicit(&s->cwd, memory_order_acquire) == NULL) {
        return &g_process_cwd;
    }
    velo_session_spin_lock(s);
    velo_session_cwd_t *rec =
        atomic_load_explicit(&s->cwd, memory_order_relaxed);
    if (rec != NULL) {
        cwd_retain(rec);
    }
    velo_session_spin_unlock(s);
    return rec != NULL ? rec : &g_process_cwd;
}

velo_session_t *
velo_session_default(void)
{
    return &g_default_session;
}

velo_session_t *
velo_session_current(void)
{
    velo_session_t *s = velo_task_session_running();
    return s != NULL ? s : &g_default_session;
}

velo_session_t *
velo_session_create(velo_session_t *from)
{
    velo_session_t *s = calloc(1, sizeof *s);
    if (s == NULL) {
        return NULL;
    }
    atomic_init(&s->refs, 1);
    atomic_init(&s->lock, false);
    velo_session_t *src = from != NULL ? from : velo_session_current();
    velo_session_cwd_t *rec = cwd_take(src);
    atomic_init(&s->cwd, rec == &g_process_cwd ? NULL : rec);
    /* A session made in a World stays in it: binding it cannot escape. */
    s->world = velo_world_retain(src->world);
    atomic_init(&s->env, velo_session_env_share(src));
    return s;
}

velo_session_t *
velo_session_create_world(velo_session_t *from, velo_world_t *world)
{
    velo_session_t *s = velo_session_create(from);
    if (s != NULL) {
        velo_world_release(s->world);
        s->world = velo_world_retain(world);
    }
    return s;
}

velo_world_t *
velo_session_world(const velo_session_t *session)
{
    return session != NULL ? session->world : NULL;
}

velo_session_t *
velo_session_retain(velo_session_t *session)
{
    if (session != NULL && !session->immortal) {
        atomic_fetch_add_explicit(&session->refs, 1, memory_order_relaxed);
    }
    return session;
}

void
velo_session_release(velo_session_t *session)
{
    if (session == NULL || session->immortal) {
        return;
    }
    if (atomic_fetch_sub_explicit(&session->refs, 1, memory_order_acq_rel) !=
        1) {
        return;
    }
    velo_session_cwd_release(
        atomic_load_explicit(&session->cwd, memory_order_relaxed));
    velo_world_release(session->world);
    velo_session_env_release(
        atomic_load_explicit(&session->env, memory_order_relaxed));
    free(session);
}

velo_session_cwd_t *
velo_session_cwd_acquire(void)
{
    velo_session_cwd_t *rec = tl_installed;
    if (rec != NULL) {
        cwd_retain(rec);
        return rec;
    }
    return cwd_take(velo_session_current());
}

char *
velo_session_cwd_text(const velo_session_cwd_t *cwd)
{
    if (cwd == NULL || cwd == &g_process_cwd) {
        return velo_file_root_active() ? NULL : strdup(process_text());
    }
    return cwd->rooted ? NULL : strdup(cwd->text);
}

velo_session_cwd_t *
velo_session_cwd_install(velo_session_cwd_t *cwd)
{
    velo_session_cwd_t *prev = tl_installed;
    tl_installed = cwd;
    return prev;
}

/* ---- the clamped join ---------------------------------------------------- */

size_t
velo_path_root_prefix_len(const char *s)
{
    if (s[0] == '/') {
        return 1;
    }
#if defined(_WIN32)
    if (s[0] == '\\') {
        return 1;
    }
    if (((s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= 'a' && s[0] <= 'z')) &&
        s[1] == ':') {
        return (s[2] == '/' || s[2] == '\\') ? 3 : 2;
    }
#endif
    return 0;
}

/* A segment stack over `base` then `rel`, split on '/'; a ".." at an empty
 * stack is absorbed and sets *clamped. base's root marker is copied as it
 * is, so an absolute base stays absolute. False when the text of `out` is not
 * the whole join: a segment past the stack or the pool, a segment cut to the
 * joined buffer, or `out` too small. */
static bool
join_clamped(const char *base, const char *rel, char *out, size_t outsz,
             bool *clamped)
{
    size_t root_len = velo_path_root_prefix_len(base);
    char root[4];
    memcpy(root, base, root_len);
    root[root_len] = '\0';
    bool root_ends_in_sep = root_len > 0 && (root[root_len - 1] == '/' ||
                                             root[root_len - 1] == '\\');

    char pool[2 * VELO_FILE_PATH_MAX];
    size_t pool_used = 0;
    bool exact = true;
    const char *stack[128];
    size_t top = 0;
    const char *sources[2] = {base, rel};
    size_t start_offsets[2] = {root_len, 0};
    for (int src = 0; src < 2; src++) {
        const char *s = sources[src];
        size_t slen = strlen(s);
        size_t i = start_offsets[src];
        while (i <= slen) {
            size_t start = i;
            while (i < slen && s[i] != '/') {
                i++;
            }
            size_t seglen = i - start;
            if (seglen == 0 || (seglen == 1 && s[start] == '.')) {
                /* an empty component or a bare "." names nothing */
            } else if (seglen == 2 && s[start] == '.' && s[start + 1] == '.') {
                if (top > 0) {
                    top--;
                } else if (clamped != NULL) {
                    *clamped = true;
                }
            } else if (top < (sizeof stack / sizeof stack[0]) &&
                       pool_used + seglen + 1 <= sizeof pool) {
                memcpy(pool + pool_used, s + start, seglen);
                pool[pool_used + seglen] = '\0';
                stack[top++] = pool + pool_used;
                pool_used += seglen + 1;
            } else {
                exact = false;
            }
            i++;
        }
    }
    if (top == 0) {
        return (size_t)snprintf(out, outsz, "%s", root_len > 0 ? root : ".") <
                   outsz &&
               exact;
    }
    /* `used <= sizeof joined - 1` holds throughout: room is found by
     * subtracting, never by adding two operands. */
    char joined[2 * VELO_FILE_PATH_MAX];
    size_t used = root_len;
    memcpy(joined, root, root_len);
    for (size_t k = 0; k < top; k++) {
        size_t seglen = strlen(stack[k]);
        /* No separator before the first segment, unless a root marker that
         * does not end in one ("C:") precedes it. */
        bool need_sep = (k > 0) || (root_len > 0 && !root_ends_in_sep);
        if (need_sep && used < sizeof joined - 1) {
            joined[used++] = '/';
        }
        size_t budget = sizeof joined - 1 - used;
        size_t take = seglen < budget ? seglen : budget;
        exact = exact && take == seglen;
        memcpy(joined + used, stack[k], take);
        used += take;
    }
    joined[used] = '\0';
    return (size_t)snprintf(out, outsz, "%s", joined) < outsz && exact;
}

bool
velo_path_join_clamped(const char *base, const char *rel, char *out,
                       size_t outsz)
{
    return join_clamped(base, rel, out, outsz, NULL);
}

/* ---- readying a path ----------------------------------------------------- */

/* @p a, then @p sep, then @p b into a malloc'd sp->joined. */
static velo_error_code_t
path_join(velo_session_path_t *sp, const char *a, const char *sep,
          const char *b)
{
    size_t al = strlen(a);
    size_t sl = strlen(sep);
    size_t bl = strlen(b);
    if (al >= VELO_FILE_PATH_MAX || bl >= VELO_FILE_PATH_MAX ||
        al + sl + bl >= VELO_FILE_PATH_MAX) {
        return VELO_ERROR_FILE_OPEN;
    }
    char *j = malloc(al + sl + bl + 1);
    if (j == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    snprintf(j, al + sl + bl + 1, "%s%s%s", a, sep, b);
    sp->joined = j;
    sp->path = j;
    return VELO_SUCCESS;
}

#if defined(_WIN32)
static bool
win_sep(char c)
{
    return c == '/' || c == '\\';
}

static bool
win_drive(const char *p)
{
    return ((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) &&
           p[1] == ':';
}

/* The length of @p base's drive ("C:") or UNC share root
 * ("\\server\share"), 0 for neither. */
static size_t
win_volume_len(const char *base)
{
    if (win_drive(base)) {
        return 2;
    }
    if (win_sep(base[0]) && win_sep(base[1])) {
        size_t i = 2;
        for (int part = 0; part < 2; part++) {
            while (base[i] != '\0' && !win_sep(base[i])) {
                i++;
            }
            if (part == 0 && base[i] != '\0') {
                i++;
            }
        }
        return i;
    }
    return 0;
}

/* DEC-OS-39: a drive-qualified or UNC path ignores the base; `\x` takes
 * the base's volume; `D:x` the base when it is on D, else D's root. */
static velo_error_code_t
win_join(velo_session_path_t *sp, const char *base, const char *path)
{
    if (win_sep(path[0]) && win_sep(path[1])) {
        return VELO_SUCCESS;
    }
    if (win_drive(path)) {
        if (win_sep(path[2])) {
            return VELO_SUCCESS;
        }
        if (win_drive(base) && (base[0] | 0x20) == (path[0] | 0x20)) {
            return path_join(sp, base, "\\", path + 2);
        }
        char root[4] = {path[0], ':', '\\', '\0'};
        return path_join(sp, root, "", path + 2);
    }
    if (win_sep(path[0])) {
        size_t vl = win_volume_len(base);
        char vol[VELO_FILE_PATH_MAX];
        if (vl == 0 || vl >= sizeof vol) {
            return VELO_SUCCESS;
        }
        memcpy(vol, base, vl);
        vol[vl] = '\0';
        return path_join(sp, vol, "", path);
    }
    return path_join(sp, base, "\\", path);
}
#endif

velo_error_code_t
velo_session_path_begin(velo_session_path_t *sp, velo_session_cwd_t *cwd,
                        const char *path, unsigned flags)
{
    sp->path = path;
    sp->dirfd = SESSION_PROCESS_DIRFD;
    sp->base = NULL;
    sp->joined = NULL;
    sp->cwd = NULL;
    if (path == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    velo_session_cwd_t *rec = cwd;
    if (rec != NULL) {
        cwd_retain(rec);
    } else {
        rec = velo_session_cwd_acquire();
    }
    sp->cwd = rec;
    if (rec == &g_process_cwd || path[0] == '\0') {
        return VELO_SUCCESS;
    }
    velo_file_root_ensure_configured();
    bool rooted = velo_file_root_active();
    if (rooted != rec->rooted) {
        return VELO_SUCCESS; /* a record from before the root: the process */
    }
    if (rooted) {
        if (velo_path_root_prefix_len(path) > 0 || rec->text[0] == '\0') {
            return VELO_SUCCESS; /* the root refuses it, or the view is it */
        }
        return path_join(sp, rec->text, "/", path);
    }
#if defined(_WIN32)
    (void)flags;
    return win_join(sp, rec->text, path);
#else
    if (path[0] == '/') {
        return VELO_SUCCESS;
    }
    if ((flags & VELO_SESSION_PATH_TEXT) != 0) {
        return path_join(sp, rec->text, "/", path);
    }
    sp->dirfd = rec->dirfd;
    sp->own_base.dirfd = rec->dirfd;
    sp->own_base.dir = rec->text;
    sp->base = &sp->own_base;
    return VELO_SUCCESS;
#endif
}

void
velo_session_path_end(velo_session_path_t *sp)
{
    free(sp->joined);
    sp->joined = NULL;
    velo_session_cwd_release(sp->cwd);
    sp->cwd = NULL;
    sp->base = NULL;
}

/* ---- chdir and getcwd ---------------------------------------------------- */

static velo_session_cwd_t *
cwd_new(int dirfd, bool rooted, const char *text)
{
    velo_session_cwd_t *rec = malloc(sizeof *rec);
    char *copy = rec != NULL ? strdup(text) : NULL;
    if (copy == NULL) {
        free(rec);
        return NULL;
    }
    atomic_init(&rec->refs, 1);
    rec->dirfd = dirfd;
    rec->rooted = rooted;
    rec->text = copy;
    return rec;
}

#if !defined(_WIN32)
/* False for a directory nobody may search: O_PATH opens one, and no relative
 * name or child could use it, so a chdir refuses it as chdir(2) does. */
static bool
fd_searchable(int fd)
{
    int rc = faccessat(fd, ".", X_OK, AT_EACCESS);
    if (rc != 0 && errno == EINVAL) {
        rc = faccessat(fd, ".", X_OK, 0);
    }
    return rc == 0 || errno != EACCES;
}
#endif

/* Under a root: the view is the old one with @p path joined lexically, and
 * a `..` that would climb above the root refuses the whole move, or with
 * VELO_SESSION_CHDIR_CLAMP stops at the root. */
static velo_error_code_t
chdir_rooted(const velo_session_cwd_t *cur, const char *path, unsigned flags,
             velo_session_cwd_t **out)
{
    if (velo_path_root_prefix_len(path) > 0) {
        return VELO_ERROR_FILE_DENIED;
    }
    const char *view = cur != &g_process_cwd && cur->rooted ? cur->text : "";
    char cand[VELO_FILE_PATH_MAX];
    bool clamped = false;
    if (!join_clamped(view[0] != '\0' ? view : ".", path, cand, sizeof cand,
                      &clamped)) {
        return VELO_ERROR_FILE_OPEN;
    }
    if (clamped && (flags & VELO_SESSION_CHDIR_CLAMP) == 0) {
        return VELO_ERROR_FILE_DENIED;
    }
    /* The candidate is root-relative already: check it from the root. */
    velo_file_meta_t meta;
    velo_error_code_t rc =
        velo_file_meta_rooted_in(VELO_FILE_CWD_FD, cand, true, &meta);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    if (meta.type != VELO_FILE_TYPE_DIR) {
        return VELO_ERROR_FILE_NOT_DIR;
    }
#if !defined(_WIN32)
    /* Opened through the root, so the kernel answers for the directory the
     * candidate really names beneath it. */
    int dfd = -1;
    rc = velo_file_root_open(cand, SESSION_CWD_FLAGS, 0, false, &dfd);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    bool searchable = fd_searchable(dfd);
    (void)close(dfd);
    if (!searchable) {
        return VELO_ERROR_FILE_PERMISSION;
    }
#endif
    *out = cwd_new(-1, true, strcmp(cand, ".") == 0 ? "" : cand);
    return *out != NULL ? VELO_SUCCESS : VELO_ERROR_OUT_OF_MEMORY;
}

static velo_error_code_t
chdir_plain(const velo_session_cwd_t *cur, const char *path,
            velo_session_cwd_t **out)
{
    const char *cur_text = cur == &g_process_cwd ? process_text() : cur->text;
#if defined(_WIN32)
    velo_session_path_t sp = {.path = path};
    velo_error_code_t rc = win_join(&sp, cur_text, path);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    char full[VELO_FILE_PATH_MAX];
    bool named = _fullpath(full, sp.path, sizeof full) != NULL;
    free(sp.joined);
    if (!named) {
        return VELO_ERROR_FILE_NOT_FOUND;
    }
    DWORD attrs = GetFileAttributesA(full);
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        DWORD why = GetLastError();
        return why == ERROR_ACCESS_DENIED ? VELO_ERROR_FILE_PERMISSION
                                          : VELO_ERROR_FILE_NOT_FOUND;
    }
    if ((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        return VELO_ERROR_FILE_NOT_DIR;
    }
    *out = cwd_new(-1, false, full);
    return *out != NULL ? VELO_SUCCESS : VELO_ERROR_OUT_OF_MEMORY;
#else
    int fd = openat(cur->dirfd, path, SESSION_CWD_FLAGS);
    if (fd < 0) {
        return velo_file_open_error(errno);
    }
    if (!fd_searchable(fd)) {
        (void)close(fd);
        return VELO_ERROR_FILE_PERMISSION;
    }
    char text[VELO_FILE_PATH_MAX];
    bool named = false;
#if defined(__linux__)
    /* The descriptor's own path: a `..` after a link goes where the open
     * went, which a lexical join cannot know. Kept only while it still
     * names the descriptor's directory: a removed one reads back with a
     * " (deleted)" the kernel adds. */
    char link[64];
    snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
    ssize_t n = readlink(link, text, sizeof text - 1);
    if (n > 0 && text[0] == '/') {
        text[n] = '\0';
        struct stat by_fd;
        struct stat by_name;
        named = fstat(fd, &by_fd) == 0 && stat(text, &by_name) == 0 &&
                by_fd.st_dev == by_name.st_dev &&
                by_fd.st_ino == by_name.st_ino;
    }
#endif
    if (!named) {
        /* A text the join could not hold whole would name another directory
         * than the descriptor: refused, on every platform alike. The open
         * answers first and the join is measured, so `../..` from a long cwd
         * is judged by where it goes, not by the length of its spelling. */
        char joined[2 * VELO_FILE_PATH_MAX];
        if (strlen(path) >= VELO_FILE_PATH_MAX) {
            (void)close(fd);
            return VELO_ERROR_FILE_OPEN;
        }
        if (!velo_path_join_clamped(path[0] == '/' ? "/" : cur_text, path,
                                    joined, sizeof joined) ||
            strlen(joined) >= sizeof text) {
            (void)close(fd);
            return VELO_ERROR_FILE_OPEN;
        }
        memcpy(text, joined, strlen(joined) + 1);
    }
    *out = cwd_new(fd, false, text);
    if (*out == NULL) {
        (void)close(fd);
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    return VELO_SUCCESS;
#endif
}

/* Publishes @p rec (owned; NULL for the process record) as @p s's cwd. */
static void
cwd_publish(velo_session_t *s, velo_session_cwd_t *rec)
{
    velo_session_spin_lock(s);
    velo_session_cwd_t *old =
        atomic_load_explicit(&s->cwd, memory_order_relaxed);
    atomic_store_explicit(&s->cwd, rec, memory_order_release);
    velo_session_spin_unlock(s);
    velo_session_cwd_release(old);
    if (s->world != NULL) {
        /* Read after the swap: of two racing chdirs the journal keeps the
         * cwd read last, best effort. */
        char *text = velo_session_getcwd(s);
        velo_world_note_chdir(s->world, text);
        free(text);
    }
}

velo_error_code_t
velo_session_chdir(velo_session_t *session, const char *path)
{
    return velo_session_chdir_flags(session, path, 0);
}

velo_error_code_t
velo_session_chdir_flags(velo_session_t *session, const char *path,
                         unsigned flags)
{
    velo_session_t *s = session != NULL ? session : velo_session_current();
    if (path == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    if (path[0] == '\0') {
        return VELO_ERROR_FILE_NOT_FOUND;
    }
    velo_file_root_ensure_configured();
    velo_session_cwd_t *cur = cwd_take(s);
    /* A record from the other side of a root's setting is the process's. */
    if (cur != &g_process_cwd && cur->rooted != velo_file_root_active()) {
        velo_session_cwd_release(cur);
        cur = &g_process_cwd;
    }
    velo_session_cwd_t *rec = NULL;
    velo_error_code_t rc = velo_file_root_active()
                               ? chdir_rooted(cur, path, flags, &rec)
                               : chdir_plain(cur, path, &rec);
    velo_session_cwd_release(cur);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    cwd_publish(s, rec);
    return VELO_SUCCESS;
}

void
velo_session_cwd_restore(velo_session_t *session, velo_session_cwd_t *cwd)
{
    velo_session_t *s = session != NULL ? session : velo_session_current();
    velo_session_cwd_t *rec = cwd == &g_process_cwd ? NULL : cwd;
    if (rec != NULL) {
        cwd_retain(rec);
    }
    cwd_publish(s, rec);
}

char *
velo_session_getcwd(velo_session_t *session)
{
    velo_session_t *s = session != NULL ? session : velo_session_current();
    velo_file_root_ensure_configured();
    velo_session_cwd_t *rec = cwd_take(s);
    bool rooted = velo_file_root_active();
    char *text = NULL;
    if (rooted) {
        const char *view =
            rec != &g_process_cwd && rec->rooted ? rec->text : "";
        size_t n = strlen(view) + 2;
        text = malloc(n);
        if (text != NULL) {
            snprintf(text, n, "/%s", view);
        }
    } else {
        text = strdup(rec != &g_process_cwd && !rec->rooted ? rec->text
                                                            : process_text());
    }
    velo_session_cwd_release(rec);
    return text;
}
