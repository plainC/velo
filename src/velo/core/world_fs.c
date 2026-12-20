/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file world_fs.c
 * @brief A World's copy-on-write file overlay (velo/core/world_internal.h,
 *        docs/testing-dream.md 5.1 and 5.8).
 *
 * THE LAYERS. The LOWER layer is the real file system; the UPPER layer is a
 * directory of the World's own, made on the first write, holding a mirror of
 * every absolute path the World wrote (`/a/b` at `<upper>/root/a/b`, `C:/a` at
 * `<upper>/drive-C/a`). A table keyed by the absolute, lexically clean path
 * says what the World did there: UPPER_FILE (the content is the upper copy),
 * UPPER_DIR (a directory the World made), OPAQUE_DIR (made where a lower one
 * was removed: the lower contents stay hidden) and WHITEOUT (removed). A
 * path with no row reads the lower layer, unless an ancestor's row hides it.
 *
 * EVERY OPERATION holds the World's lock for its whole length, the I/O
 * included, and acts on the real file system through the ordinary
 * `velo_file_*` entries with absolute paths and no World installed
 * (velo_world_install(NULL)), so an overlay operation never re-enters the
 * overlay.
 */
#include <limits.h> /* PATH_MAX */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/core/world_internal.h"
#if defined(_WIN32)
#include <direct.h>  /* _mkdir */
#include <process.h> /* _getpid */
#else
#include <unistd.h> /* mkdtemp (stdlib on glibc), getpid */
#endif

#include "velo/core/file_internal.h" /* velo_file_root_ensure_configured */
#include "velo/core/sync.h"
#include "velo/file.h"
#include "velo/session.h"
#include "velo/timer.h" /* velo_clock_host_ns: an upper directory's name */
#if defined(_WIN32)
#include "platform.h" /* <windows.h>: GetTempPathA */
#endif

/* ---- keys ---------------------------------------------------------------- */

/* The longest path the host's own calls take: macOS refuses a path past its
 * PATH_MAX (1024) with ENAMETOOLONG, so an upper path past it could be
 * neither made nor removed. */
#if !defined(_WIN32) && defined(PATH_MAX) && PATH_MAX < VELO_FILE_PATH_MAX
#define HOST_PATH_MAX PATH_MAX
#else
#define HOST_PATH_MAX VELO_FILE_PATH_MAX
#endif

/* The longest key the overlay takes: with the upper directory's own path
 * (TEMP_ROOT_MAX, plus its name) every upper path and every child key fits
 * HOST_PATH_MAX, so no join is ever cut short and every upper path is one
 * the host can make and remove. */
#define KEY_MAX (HOST_PATH_MAX / 2 - 64)
#define TEMP_ROOT_MAX (HOST_PATH_MAX / 2 - 128)

/* A path separator: '/', and on Windows '\\' too. */
static bool
is_sep(char c)
{
#if defined(_WIN32)
    return c == '/' || c == '\\';
#else
    return c == '/';
#endif
}

/* Windows' separators made '/' in @p p, in place (nothing elsewhere). */
static void
// NOLINTNEXTLINE(readability-non-const-parameter): written on Windows
slashes(char *p)
{
#if defined(_WIN32)
    for (char *c = p; *c != '\0'; c++) {
        if (*c == '\\') {
            *c = '/';
        }
    }
#else
    (void)p;
#endif
}

/* @p path made absolute against @p rec's text (NULL: the record an
 * operation started now resolves against) and lexically clean, '/'
 * separated: the key of the lower file it names, malloc'd into @p *out.
 * VELO_ERROR_FILE_OPEN for a path or key too long (KEY_MAX), and on
 * Windows for a UNC path (no drive to mirror; a limit, testing-dream.md
 * 5.8); VELO_ERROR_OUT_OF_MEMORY otherwise failing. */
static velo_error_code_t
fs_key(velo_session_cwd_t *rec, const char *path, char **out)
{
    *out = NULL;
    size_t plen = strlen(path);
    if (plen >= KEY_MAX) {
        return VELO_ERROR_FILE_OPEN;
    }
    char p[VELO_FILE_PATH_MAX];
    memcpy(p, path, plen + 1);
    slashes(p);
#if defined(_WIN32)
    if (p[0] == '/' && p[1] == '/') {
        return VELO_ERROR_FILE_OPEN;
    }
#endif
    char key[VELO_FILE_PATH_MAX];
    if (velo_path_root_prefix_len(p) > 0) {
        if (!velo_path_join_clamped(p, "", key, sizeof key)) {
            return VELO_ERROR_FILE_OPEN;
        }
    } else {
        velo_session_cwd_t *own =
            rec != NULL ? NULL : velo_session_cwd_acquire();
        char *base = velo_session_cwd_text(rec != NULL ? rec : own);
        velo_session_cwd_release(own);
        if (base == NULL) {
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        slashes(base);
        bool fits = strlen(base) + plen + 2 < KEY_MAX &&
                    velo_path_join_clamped(base, p, key, sizeof key);
        free(base);
        if (!fits) {
            return VELO_ERROR_FILE_OPEN;
        }
    }
    *out = strdup(key);
    return *out != NULL ? VELO_SUCCESS : VELO_ERROR_OUT_OF_MEMORY;
}

/* How an operation uses its path, for the checks the real entries make on
 * its text before they resolve it (file_mutate.c's). */
typedef enum {
    USE_READ,
    USE_WRITE,
    USE_MAKE_DIR,
    USE_REMOVE,
    USE_RENAME
} path_use_t;

/* A leaf that names no entry of its parent ("." or ".."; on Windows any run
 * of dots and spaces), as file_mutate.c's mut_dot_leaf. */
static bool
dot_leaf(const char *path)
{
    size_t n = strlen(path);
    size_t start = n;
    while (start > 0 && path[start - 1] != '/'
#if defined(_WIN32)
           && path[start - 1] != '\\'
#endif
    ) {
        start--;
    }
    const char *leaf = path + start;
#if defined(_WIN32)
    size_t m = strlen(leaf);
    while (m > 0 && (leaf[m - 1] == '.' || leaf[m - 1] == ' ')) {
        m--;
    }
    return leaf[0] != '\0' && m == 0;
#else
    return strcmp(leaf, ".") == 0 || strcmp(leaf, "..") == 0;
#endif
}

/* @p path ends in a separator, so it must name a directory. */
static bool
trailing_sep(const char *path)
{
    size_t n = strlen(path);
    return n > 1 && (path[n - 1] == '/'
#if defined(_WIN32)
                     || path[n - 1] == '\\'
#endif
                    );
}

/* The answer the real entry gives @p path's text for @p use before it looks
 * at the file system, or VELO_SUCCESS to go on. */
static velo_error_code_t
text_answer(const char *path, path_use_t use)
{
    if (path[0] == '\0') {
        return VELO_ERROR_FILE_NOT_FOUND;
    }
    if (strlen(path) >= VELO_FILE_PATH_MAX) {
        return VELO_ERROR_FILE_OPEN;
    }
    if (dot_leaf(path)) {
        if (use == USE_MAKE_DIR) {
            return VELO_ERROR_FILE_EXISTS; /* its parent, or the parent's */
        }
        if (use == USE_REMOVE || use == USE_RENAME) {
            return VELO_ERROR_FILE_OPEN;
        }
    }
    return VELO_SUCCESS;
}

/* ---- the row table: open addressing over keys ---------------------------- */

#define ROW_TOMB ((char *)1)

static uint64_t
row_hash(const char *key)
{
    uint64_t h = 1469598103934665603ull;
    for (const unsigned char *c = (const unsigned char *)key; *c != '\0'; c++) {
        h = (h ^ *c) * 1099511628211ull;
    }
    return h;
}

/* Under the lock: @p key's row, or NULL. */
static world_row_t *
row_find(velo_world_t *w, const char *key)
{
    if (w->rows_cap == 0) {
        return NULL;
    }
    size_t mask = w->rows_cap - 1;
    for (size_t i = (size_t)row_hash(key) & mask;; i = (i + 1) & mask) {
        world_row_t *r = &w->rows[i];
        if (r->key == NULL) {
            return NULL;
        }
        if (r->key != ROW_TOMB && strcmp(r->key, key) == 0) {
            return r;
        }
    }
}

static world_state_t
row_state(velo_world_t *w, const char *key)
{
    world_row_t *r = row_find(w, key);
    return r != NULL ? r->state : ROW_NONE;
}

/* Rehashes the table, doubling it unless removed slots, not live rows, fill
 * it (then the same size drops them). */
static bool
rows_grow(velo_world_t *w)
{
    size_t cap = w->rows_cap == 0                 ? 16
                 : w->rows_live * 4 < w->rows_cap ? w->rows_cap
                                                  : w->rows_cap * 2;
    world_row_t *rows = calloc(cap, sizeof *rows);
    if (rows == NULL) {
        return false;
    }
    for (size_t i = 0; i < w->rows_cap; i++) {
        world_row_t *r = &w->rows[i];
        if (r->key == NULL || r->key == ROW_TOMB) {
            continue;
        }
        size_t j = (size_t)row_hash(r->key) & (cap - 1);
        while (rows[j].key != NULL) {
            j = (j + 1) & (cap - 1);
        }
        rows[j] = *r;
    }
    free(w->rows);
    w->rows = rows;
    w->rows_cap = cap;
    w->rows_used = w->rows_live;
    return true;
}

/* Under the lock: sets @p key's state (a copy of the key is kept). */
static bool
row_set(velo_world_t *w, const char *key, world_state_t state)
{
    world_row_t *r = row_find(w, key);
    if (r != NULL) {
        r->state = state;
        return true;
    }
    if ((w->rows_used + 1) * 2 > w->rows_cap && !rows_grow(w)) {
        return false;
    }
    char *copy = strdup(key);
    if (copy == NULL) {
        return false;
    }
    size_t mask = w->rows_cap - 1;
    size_t i = (size_t)row_hash(key) & mask;
    while (w->rows[i].key != NULL && w->rows[i].key != ROW_TOMB) {
        i = (i + 1) & mask;
    }
    if (w->rows[i].key == NULL) {
        w->rows_used++;
    }
    w->rows[i] = (world_row_t){.key = copy, .state = state};
    w->rows_live++;
    return true;
}

static void
row_drop(velo_world_t *w, const char *key)
{
    world_row_t *r = row_find(w, key);
    if (r != NULL) {
        free(r->key);
        r->key = ROW_TOMB;
        w->rows_live--;
    }
}

/* Whether @p key ends in a separator (a root: `/`, `C:/`). */
static bool
key_ends_sep(const char *key)
{
    size_t n = strlen(key);
    return n > 0 && key[n - 1] == '/';
}

/* Whether @p key lies strictly beneath @p dir. */
static bool
key_under(const char *key, const char *dir)
{
    size_t n = strlen(dir);
    return strncmp(key, dir, n) == 0 &&
           (key[n] == '/' || (n > 0 && dir[n - 1] == '/' && key[n] != '\0'));
}

/* Drops every row strictly beneath @p dir. */
static void
rows_drop_under(velo_world_t *w, const char *dir)
{
    for (size_t i = 0; i < w->rows_cap; i++) {
        world_row_t *r = &w->rows[i];
        if (r->key != NULL && r->key != ROW_TOMB && key_under(r->key, dir)) {
            free(r->key);
            r->key = ROW_TOMB;
            w->rows_live--;
        }
    }
}

void
velo_world_rows_free(velo_world_t *w)
{
    for (size_t i = 0; i < w->rows_cap; i++) {
        if (w->rows[i].key != NULL && w->rows[i].key != ROW_TOMB) {
            free(w->rows[i].key);
        }
    }
    free(w->rows);
    w->rows = NULL;
    w->rows_cap = 0;
    w->rows_used = 0;
    w->rows_live = 0;
}

/* ---- the upper directory ------------------------------------------------- */

static void upper_remove(char *upper);

/* The system's temporary directory, without a trailing separator. */
static void
temp_root(char *out, size_t cap)
{
#if defined(_WIN32)
    char buf[MAX_PATH + 1];
    DWORD n = GetTempPathA(sizeof buf, buf);
    if (n == 0 || n >= sizeof buf) {
        snprintf(out, cap, ".");
        return;
    }
    while (n > 0 && (buf[n - 1] == '\\' || buf[n - 1] == '/')) {
        buf[--n] = '\0';
    }
    snprintf(out, cap, "%s", buf);
#else
    const char *t = getenv("TMPDIR");
    snprintf(out, cap, "%s", t != NULL && t[0] == '/' ? t : "/tmp");
    size_t n = strlen(out);
    while (n > 1 && out[n - 1] == '/') {
        out[--n] = '\0';
    }
#endif
}

/* Under the lock: makes @p w's upper directory once. */
static velo_error_code_t
upper_ensure(velo_world_t *w)
{
    if (w->upper != NULL) {
        return VELO_SUCCESS;
    }
    if (velo_world_exited()) {
        return VELO_ERROR_FILE_SIMULATED;
    }
    char root[VELO_FILE_PATH_MAX / 2];
    temp_root(root, sizeof root);
    if (strlen(root) > TEMP_ROOT_MAX) {
        return VELO_ERROR_FILE_OPEN;
    }
    char dir[VELO_FILE_PATH_MAX];
#if defined(_WIN32)
    bool made = false;
    for (unsigned attempt = 0; attempt < 64 && !made; attempt++) {
        snprintf(dir, sizeof dir, "%s\\velo-world-%d-%llx-%u", root, _getpid(),
                 (unsigned long long)velo_clock_host_ns(), attempt);
        made = _mkdir(dir) == 0;
    }
    if (!made) {
        return VELO_ERROR_FILE_OPEN;
    }
    for (char *c = dir; *c != '\0'; c++) {
        if (*c == '\\') {
            *c = '/';
        }
    }
#else
    snprintf(dir, sizeof dir, "%s/velo-world-XXXXXX", root);
    if (mkdtemp(dir) == NULL) {
        return VELO_ERROR_FILE_OPEN;
    }
#endif
    w->upper = strdup(dir);
    if (w->upper == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    if (!velo_world_upper_registered(w, upper_remove)) {
        char *made = w->upper;
        w->upper = NULL;
        upper_remove(made);
        return VELO_ERROR_FILE_SIMULATED;
    }
    return VELO_SUCCESS;
}

/* The upper mirror of @p key into @p out: `/a/b` is `<upper>/root/a/b`,
 * `C:/a` is `<upper>/drive-C/a`, so a drive and a driveless path never meet.
 * KEY_MAX and TEMP_ROOT_MAX keep it whole. */
static void
upper_path(const velo_world_t *w, const char *key, char *out, size_t cap)
{
    size_t root = velo_path_root_prefix_len(key);
    const char *rest = key + root;
#if defined(_WIN32)
    if (root >= 2 && key[1] == ':') {
        snprintf(out, cap, "%s/drive-%c%s%s", w->upper, key[0],
                 rest[0] != '\0' ? "/" : "", rest);
        return;
    }
#endif
    snprintf(out, cap, "%s/root%s%s", w->upper, rest[0] != '\0' ? "/" : "",
             rest);
}

/* @p key's parent key into @p out; false for a root. */
static bool
key_parent(const char *key, char *out, size_t cap)
{
    size_t root = velo_path_root_prefix_len(key);
    const char *slash = strrchr(key + root, '/');
    if (key[root] == '\0') {
        return false;
    }
    size_t n = slash != NULL ? (size_t)(slash - key) : root;
    if (n >= cap) {
        return false;
    }
    memcpy(out, key, n);
    out[n] = '\0';
    return true;
}

/* Removes the tree at absolute @p path, best effort (no World installed). */
static void
tree_remove(const char *path)
{
    velo_file_meta_t meta;
    if (velo_file_meta_rooted(path, false, &meta) != VELO_SUCCESS) {
        return;
    }
    if (meta.type == VELO_FILE_TYPE_DIR) {
        velo_dir_listing_t list;
        if (velo_file_readdir_rooted(path, &list) == VELO_SUCCESS) {
            for (size_t i = 0; i < list.count; i++) {
                char child[VELO_FILE_PATH_MAX];
                snprintf(child, sizeof child, "%s/%s", path,
                         list.entries[i].name);
                tree_remove(child);
            }
            velo_file_dir_listing_free(&list);
        }
        (void)velo_file_remove_dir_at(NULL, path);
    } else {
        (void)velo_file_remove_file_at(NULL, path);
    }
}

/* Removes the upper tree @p upper (malloc'd; freed); NULL is none. No lock
 * needed. upper_ensure installs it as world.c's teardown hook. */
static void
upper_remove(char *upper)
{
    if (upper == NULL) {
        return;
    }
    velo_world_slot_t prev = velo_world_install(NULL);
    tree_remove(upper);
    velo_world_uninstall(prev);
    free(upper);
}

/* ---- the merged view ----------------------------------------------------- */

typedef enum {
    SEEN_NONE, /* nothing at the key in the World's view */
    SEEN_FILE, /* a file, or a link to one, or a dangling link */
    SEEN_DIR   /* a directory, or a link to one */
} seen_kind_t;

typedef struct {
    seen_kind_t kind;
    bool upper;            /* the real path is the upper copy */
    bool hidden;           /* the lower layer beneath an ancestor is hidden */
    bool not_dir;          /* an ancestor is a file */
    bool link;             /* a lower symbolic link (kind is its target's) */
    bool other;            /* a lower device, FIFO or socket */
    velo_error_code_t err; /* SEEN_NONE from the lower layer: its answer */
    char real[VELO_FILE_PATH_MAX];
} seen_t;

/* Under the lock, with no World installed: what the World sees at @p key. */
static void
seen(velo_world_t *w, const char *key, seen_t *out)
{
    out->kind = SEEN_NONE;
    out->upper = false;
    out->hidden = false;
    out->not_dir = false;
    out->link = false;
    out->other = false;
    out->err = VELO_SUCCESS;
    out->real[0] = '\0';
    size_t len = strlen(key);
    size_t root = velo_path_root_prefix_len(key);
    char prefix[VELO_FILE_PATH_MAX];
    for (size_t i = root; i < len; i++) {
        if (key[i] != '/') {
            continue;
        }
        memcpy(prefix, key, i);
        prefix[i] = '\0';
        switch (row_state(w, prefix)) {
        case ROW_WHITEOUT:
            return;
        case ROW_UPPER_FILE:
            out->not_dir = true;
            return;
        case ROW_UPPER_DIR:
        case ROW_OPAQUE_DIR:
            out->hidden = true;
            break;
        case ROW_NONE:
            break;
        }
    }
    world_state_t st = row_state(w, key);
    if (st == ROW_WHITEOUT) {
        return;
    }
    if (st != ROW_NONE) {
        upper_path(w, key, out->real, sizeof out->real);
        out->upper = true;
        out->kind = st == ROW_UPPER_FILE ? SEEN_FILE : SEEN_DIR;
        return;
    }
    if (out->hidden) {
        return;
    }
    velo_file_meta_t meta;
    velo_error_code_t rc = velo_file_meta_rooted(key, false, &meta);
    if (rc != VELO_SUCCESS) {
        out->err = rc;
        return;
    }
    snprintf(out->real, sizeof out->real, "%s", key);
    out->link = meta.type == VELO_FILE_TYPE_SYMLINK;
    if (out->link && velo_file_meta_rooted(key, true, &meta) != VELO_SUCCESS) {
        meta.type = VELO_FILE_TYPE_FILE; /* dangling: a name, no target */
    }
    out->other = meta.type == VELO_FILE_TYPE_OTHER;
    out->kind = meta.type == VELO_FILE_TYPE_DIR ? SEEN_DIR : SEEN_FILE;
}

/* The answer for a path the World sees nothing at: the lower layer's own
 * (NOT_DIR, PERMISSION, ...), NOT_DIR beneath a file, else NOT_FOUND. */
static velo_error_code_t
seen_error(const seen_t *s)
{
    if (s->not_dir) {
        return VELO_ERROR_FILE_NOT_DIR;
    }
    return s->err != VELO_SUCCESS ? s->err : VELO_ERROR_FILE_NOT_FOUND;
}

/* Under the lock: whether the LOWER layer has something at @p key that the
 * World's view would show but for @p key's own row. */
static bool
lower_shows(velo_world_t *w, const char *key)
{
    seen_t s;
    world_row_t *r = row_find(w, key);
    world_state_t saved = r != NULL ? r->state : ROW_NONE;
    if (r != NULL) {
        r->state = ROW_NONE;
    }
    seen(w, key, &s);
    if (r != NULL) {
        r->state = saved;
    }
    return s.kind != SEEN_NONE && !s.upper;
}

/* The answer an operation on @p s's parent gives when it is no directory. */
static velo_error_code_t
parent_error(const seen_t *s)
{
    return s->kind == SEEN_NONE ? seen_error(s) : VELO_ERROR_FILE_NOT_DIR;
}

velo_world_t *
velo_world_overlay(void)
{
    velo_world_t *w = velo_world_current();
    if (w == NULL) {
        return NULL;
    }
    velo_file_root_ensure_configured();
    return velo_file_root_active() ? NULL : w;
}

/* ---- an operation's frame ------------------------------------------------ */

/* One overlay operation: the World locked and uninstalled for its length, the
 * key of its path. */
typedef struct {
    velo_world_t *w;
    velo_world_slot_t prev;
    char *key;
} op_t;

static void
op_end(op_t *op)
{
    velo_world_uninstall(op->prev);
    velo_mutex_unlock(op->w->lock);
    free(op->key);
    op->key = NULL;
}

/* Begins an operation on @p path used as @p use: the text's own answer, the
 * key, the lock; then a trailing separator on what is no directory answers
 * as the real call does (nothing: its error; else NOT_DIR). Nothing is held
 * when it fails. */
static velo_error_code_t
op_begin(op_t *op, velo_world_t *w, velo_session_cwd_t *rec, const char *path,
         path_use_t use)
{
    op->w = w;
    op->key = NULL;
    velo_error_code_t rc = text_answer(path, use);
    if (rc == VELO_SUCCESS) {
        rc = fs_key(rec, path, &op->key);
    }
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    velo_mutex_lock(w->lock);
    op->prev = velo_world_install(NULL);
    if (use != USE_MAKE_DIR && trailing_sep(path)) {
        seen_t s;
        seen(w, op->key, &s);
        if (s.kind != SEEN_DIR) {
            rc = s.kind == SEEN_NONE ? seen_error(&s) : VELO_ERROR_FILE_NOT_DIR;
            op_end(op);
        }
    }
    return rc;
}

/* Under the lock: a discarded World refuses every write (and journals none). */
static bool
op_discarded(const op_t *op)
{
    return op->w->discarded;
}

/* Under the lock: makes the upper mirror of @p key's parent. */
static velo_error_code_t
upper_parent_make(velo_world_t *w, const char *key)
{
    if (velo_world_exited()) {
        return VELO_ERROR_FILE_SIMULATED; /* the trees are gone */
    }
    velo_error_code_t rc = upper_ensure(w);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    char parent[VELO_FILE_PATH_MAX];
    if (!key_parent(key, parent, sizeof parent)) {
        return VELO_SUCCESS;
    }
    char up[VELO_FILE_PATH_MAX];
    upper_path(w, parent, up, sizeof up);
    return velo_file_make_dir_at(NULL, up, true, 0700);
}

/* Under the lock: readies @p key (named @p named) for a write and points
 * @p real at the upper copy. @p content copies a lower file's bytes up (an
 * append, a read-write open); without it a lower file is copied up empty,
 * with its permission bits. @p exclusive refuses a path that exists (a
 * dangling link included). A device, FIFO or socket cannot be copied: the
 * write is refused. @p *pending is true while the row is not set: the
 * caller's operation creates or fills the upper file, and write_done sets
 * the row only once it succeeded, else removes what was copied. */
static velo_error_code_t
copy_up(velo_world_t *w, const char *key, const char *named, bool content,
        bool exclusive, char *real, size_t cap, bool *pending)
{
    *pending = false;
    seen_t s;
    seen(w, key, &s);
    if (s.not_dir) {
        return VELO_ERROR_FILE_NOT_DIR;
    }
    if (s.kind == SEEN_DIR) {
        return VELO_ERROR_FILE_IS_DIR;
    }
    if (exclusive && s.kind != SEEN_NONE) {
        return VELO_ERROR_FILE_EXISTS;
    }
    if (s.other) {
        velo_world_refuse_locked(w, VELO_WORLD_CAP_FS, "write", named);
        return VELO_ERROR_FILE_SIMULATED;
    }
    char parent[VELO_FILE_PATH_MAX];
    if (key_parent(key, parent, sizeof parent)) {
        seen_t ps;
        seen(w, parent, &ps);
        if (ps.kind != SEEN_DIR) {
            return parent_error(&ps);
        }
    }
    velo_error_code_t rc = upper_parent_make(w, key);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    upper_path(w, key, real, cap);
    if (s.upper) {
        return VELO_SUCCESS;
    }
    *pending = true;
    if (s.kind == SEEN_NONE) {
        return VELO_SUCCESS;
    }
    if (content) {
        rc = velo_file_copy_file_at(NULL, s.real, real, NULL);
    } else {
        velo_file_meta_t meta;
        rc = velo_file_meta_rooted(s.real, true, &meta);
        if (rc == VELO_SUCCESS) {
            rc = velo_file_write_file_at(NULL, real, "", 0, meta.perm, false);
        }
    }
    return rc;
}

/* Under the lock: a write to @p key (upper copy @p real) ended with @p rc.
 * A pending row is set once it succeeded, and the write journaled; a failed
 * one's copy is removed, so the lower file shows again. */
static velo_error_code_t
write_done(velo_world_t *w, const char *key, const char *named, bool pending,
           const char *real, velo_error_code_t rc)
{
    if (rc != VELO_SUCCESS) {
        if (pending && real[0] != '\0') {
            (void)velo_file_remove_file_at(NULL, real);
        }
        return rc;
    }
    if (pending && !row_set(w, key, ROW_UPPER_FILE)) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    velo_world_journal_locked(w, VELO_WORLD_FILE_WRITE, named, NULL, key);
    return VELO_SUCCESS;
}

/* ---- reads --------------------------------------------------------------- */

velo_error_code_t
velo_world_fs_reader_open(velo_world_t *w, velo_session_cwd_t *rec,
                          velo_file_reader_t *reader, const char *path)
{
    op_t op;
    velo_error_code_t rc = op_begin(&op, w, rec, path, USE_READ);
    if (rc != VELO_SUCCESS) {
        memset(reader, 0, sizeof *reader);
        reader->fd = -1;
        return rc;
    }
    seen_t s;
    seen(w, op.key, &s);
    if (s.kind == SEEN_NONE) {
        memset(reader, 0, sizeof *reader);
        reader->fd = -1;
        rc = seen_error(&s);
    } else {
        rc = velo_file_reader_open(reader, s.real);
    }
    op_end(&op);
    return rc;
}

velo_error_code_t
velo_world_fs_stat(velo_world_t *w, velo_session_cwd_t *rec, const char *path,
                   velo_file_info_t *out)
{
    op_t op;
    memset(out, 0, sizeof *out);
    if (op_begin(&op, w, rec, path, USE_READ) != VELO_SUCCESS) {
        return VELO_SUCCESS; /* the family's answer: cannot ask, so absent */
    }
    seen_t s;
    seen(w, op.key, &s);
    velo_error_code_t rc = VELO_SUCCESS;
    if (s.kind != SEEN_NONE) {
        rc = velo_file_stat_rooted(s.real, out);
    }
    op_end(&op);
    return rc;
}

bool
velo_world_fs_is_symlink(velo_world_t *w, velo_session_cwd_t *rec,
                         const char *path)
{
    op_t op;
    if (op_begin(&op, w, rec, path, USE_READ) != VELO_SUCCESS) {
        return false;
    }
    seen_t s;
    seen(w, op.key, &s);
    bool link = s.kind != SEEN_NONE && velo_file_is_symlink_rooted(s.real);
    op_end(&op);
    return link;
}

velo_error_code_t
velo_world_fs_meta(velo_world_t *w, velo_session_cwd_t *rec, const char *path,
                   bool follow, velo_file_meta_t *out)
{
    op_t op;
    memset(out, 0, sizeof *out);
    velo_error_code_t rc = op_begin(&op, w, rec, path, USE_READ);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    seen_t s;
    seen(w, op.key, &s);
    if (s.kind == SEEN_NONE) {
        rc = seen_error(&s);
    } else {
        rc = velo_file_meta_rooted(s.real, follow, out);
    }
    op_end(&op);
    return rc;
}

/* Appends @p name (type @p type) to @p out unless it is there already. */
static bool
listing_add(velo_dir_listing_t *out, size_t *cap, const char *name,
            velo_file_type_t type)
{
    for (size_t i = 0; i < out->count; i++) {
        if (strcmp(out->entries[i].name, name) == 0) {
            out->entries[i].type = type;
            out->entries[i].is_dir = type == VELO_FILE_TYPE_DIR;
            return true;
        }
    }
    if (out->count == *cap) {
        size_t grown_cap = *cap == 0 ? 8 : *cap * 2;
        velo_dir_entry_t *grown =
            realloc(out->entries, grown_cap * sizeof *grown);
        if (grown == NULL) {
            return false;
        }
        out->entries = grown;
        *cap = grown_cap;
    }
    char *copy = strdup(name);
    if (copy == NULL) {
        return false;
    }
    out->entries[out->count].name = copy;
    out->entries[out->count].type = type;
    out->entries[out->count].is_dir = type == VELO_FILE_TYPE_DIR;
    out->count++;
    return true;
}

/* Under the lock: the World's listing of directory @p key (seen as @p s):
 * the lower entries but the removed ones, then the upper ones. */
static velo_error_code_t
listing_merged(velo_world_t *w, const char *key, const seen_t *s,
               velo_dir_listing_t *out)
{
    out->entries = NULL;
    out->count = 0;
    size_t cap = 0;
    bool ok = true;
    if (!s->upper) {
        velo_dir_listing_t lower;
        velo_error_code_t rc = velo_file_readdir_rooted(s->real, &lower);
        if (rc != VELO_SUCCESS) {
            return rc;
        }
        for (size_t i = 0; ok && i < lower.count; i++) {
            char child[VELO_FILE_PATH_MAX];
            snprintf(child, sizeof child, key_ends_sep(key) ? "%s%s" : "%s/%s",
                     key, lower.entries[i].name);
            if (row_state(w, child) != ROW_WHITEOUT) {
                ok = listing_add(out, &cap, lower.entries[i].name,
                                 lower.entries[i].type);
            }
        }
        velo_file_dir_listing_free(&lower);
    }
    if (ok && w->upper != NULL) {
        char up[VELO_FILE_PATH_MAX];
        upper_path(w, key, up, sizeof up);
        velo_dir_listing_t upper;
        if (velo_file_readdir_rooted(up, &upper) == VELO_SUCCESS) {
            for (size_t i = 0; ok && i < upper.count; i++) {
                ok = listing_add(out, &cap, upper.entries[i].name,
                                 upper.entries[i].type);
            }
            velo_file_dir_listing_free(&upper);
        }
    }
    if (!ok) {
        velo_file_dir_listing_free(out);
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    return VELO_SUCCESS;
}

velo_error_code_t
velo_world_fs_readdir(velo_world_t *w, velo_session_cwd_t *rec,
                      const char *path, velo_dir_listing_t *out)
{
    op_t op;
    out->entries = NULL;
    out->count = 0;
    velo_error_code_t rc = op_begin(&op, w, rec, path, USE_READ);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    seen_t s;
    seen(w, op.key, &s);
    if (s.kind == SEEN_NONE) {
        rc = seen_error(&s);
    } else if (s.kind != SEEN_DIR) {
        rc = VELO_ERROR_FILE_NOT_DIR;
    } else {
        rc = listing_merged(w, op.key, &s, out);
    }
    op_end(&op);
    return rc;
}

/* ---- writes -------------------------------------------------------------- */

/* Under the lock: refuses @p verb on @p named in a discarded World. */
static velo_error_code_t
op_refuse(op_t *op, const char *verb, const char *named)
{
    velo_world_refuse_locked(op->w, VELO_WORLD_CAP_FS, verb, named);
    return VELO_ERROR_FILE_SIMULATED;
}

velo_error_code_t
velo_world_fs_writer_open(velo_world_t *w, velo_session_cwd_t *rec,
                          velo_file_writer_t *writer, const char *path,
                          velo_file_write_mode_t mode, int perm)
{
    op_t op;
    memset(writer, 0, sizeof *writer);
    writer->fd = -1;
    velo_error_code_t rc = op_begin(&op, w, rec, path, USE_WRITE);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    if (op_discarded(&op)) {
        rc = op_refuse(&op, "write", path);
    } else {
        char real[VELO_FILE_PATH_MAX] = "";
        bool pending = false;
        rc = copy_up(w, op.key, path, mode == VELO_FILE_WRITE_APPEND,
                     mode == VELO_FILE_WRITE_EXCLUSIVE, real, sizeof real,
                     &pending);
        if (rc == VELO_SUCCESS) {
            rc = velo_file_writer_open_mode(writer, real, mode, perm);
        }
        rc = write_done(w, op.key, path, pending, real, rc);
    }
    op_end(&op);
    return rc;
}

velo_error_code_t
velo_world_fs_open_read_write(velo_world_t *w, velo_session_cwd_t *rec,
                              const char *path, bool create,
                              velo_file_write_mode_t mode, int perm,
                              int *out_fd)
{
    op_t op;
    *out_fd = -1;
    velo_error_code_t rc = op_begin(&op, w, rec, path, USE_WRITE);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    if (op_discarded(&op)) {
        rc = op_refuse(&op, "write", path);
        op_end(&op);
        return rc;
    }
    seen_t s;
    seen(w, op.key, &s);
    if (!create && s.kind == SEEN_NONE) {
        /* "r+" opens only what exists. */
        rc = seen_error(&s);
    } else {
        char real[VELO_FILE_PATH_MAX] = "";
        bool pending = false;
        rc = copy_up(w, op.key, path,
                     !create || mode != VELO_FILE_WRITE_TRUNCATE,
                     create && mode == VELO_FILE_WRITE_EXCLUSIVE, real,
                     sizeof real, &pending);
        if (rc == VELO_SUCCESS) {
            rc = velo_file_open_read_write(real, create, mode, perm, out_fd);
        }
        rc = write_done(w, op.key, path, pending, real, rc);
    }
    op_end(&op);
    return rc;
}

/* write_file / append_file: the whole content through the upper copy. */
static velo_error_code_t
fs_write_whole(velo_world_t *w, velo_session_cwd_t *rec, const char *path,
               const void *bytes, size_t len, int perm, bool atomic,
               bool append)
{
    op_t op;
    velo_error_code_t rc = op_begin(&op, w, rec, path, USE_WRITE);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    if (op_discarded(&op)) {
        rc = op_refuse(&op, append ? "append" : "write", path);
    } else {
        char real[VELO_FILE_PATH_MAX] = "";
        bool pending = false;
        rc = copy_up(w, op.key, path, append, false, real, sizeof real,
                     &pending);
        if (rc == VELO_SUCCESS) {
            rc = append ? velo_file_append_file_at(NULL, real, bytes, len)
                        : velo_file_write_file_at(NULL, real, bytes, len, perm,
                                                  atomic);
        }
        rc = write_done(w, op.key, path, pending, real, rc);
    }
    op_end(&op);
    return rc;
}

velo_error_code_t
velo_world_fs_write_file(velo_world_t *w, velo_session_cwd_t *rec,
                         const char *path, const void *bytes, size_t len,
                         int perm, bool atomic)
{
    return fs_write_whole(w, rec, path, bytes, len, perm, atomic, false);
}

velo_error_code_t
velo_world_fs_append_file(velo_world_t *w, velo_session_cwd_t *rec,
                          const char *path, const void *bytes, size_t len)
{
    return fs_write_whole(w, rec, path, bytes, len, 0644, false, true);
}

/* @p named without its last @p drop components into @p out; false when it
 * has too few, or a `.`/`..` component that the key resolved away. */
static bool
named_prefix(const char *named, size_t drop, char *out, size_t cap)
{
    size_t n = strlen(named);
    while (n > 1 && is_sep(named[n - 1])) {
        n--;
    }
    for (size_t k = 0; k < drop; k++) {
        while (n > 0 && !is_sep(named[n - 1])) {
            n--;
        }
        while (n > 0 && is_sep(named[n - 1])) {
            n--;
        }
        if (n == 0) {
            return false;
        }
    }
    if (n >= cap) {
        return false;
    }
    memcpy(out, named, n);
    out[n] = '\0';
    for (size_t i = 0; i < n; i++) {
        bool start = i == 0 || is_sep(out[i - 1]);
        size_t dots = 0;
        while (i + dots < n && out[i + dots] == '.') {
            dots++;
        }
        if (start && (dots == 1 || dots == 2) &&
            (i + dots == n || is_sep(out[i + dots]))) {
            return false;
        }
    }
    return true;
}

/* Under the lock: makes the one directory @p key (its parent is one). */
static velo_error_code_t
dir_make_one(velo_world_t *w, const char *key, const char *named, int perm)
{
    velo_error_code_t rc = upper_parent_make(w, key);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    char up[VELO_FILE_PATH_MAX];
    upper_path(w, key, up, sizeof up);
    rc = velo_file_make_dir_at(NULL, up, true, perm);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    world_state_t st =
        row_state(w, key) == ROW_WHITEOUT ? ROW_OPAQUE_DIR : ROW_UPPER_DIR;
    if (!row_set(w, key, st)) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    velo_world_journal_locked(w, VELO_WORLD_DIR_MAKE, named, NULL, key);
    return VELO_SUCCESS;
}

velo_error_code_t
velo_world_fs_make_dir(velo_world_t *w, velo_session_cwd_t *rec,
                       const char *path, bool parents, int perm)
{
    op_t op;
    velo_error_code_t rc = op_begin(&op, w, rec, path, USE_MAKE_DIR);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    if (op_discarded(&op)) {
        rc = op_refuse(&op, "make_dir", path);
        op_end(&op);
        return rc;
    }
    seen_t s;
    seen(w, op.key, &s);
    if (s.kind == SEEN_DIR && parents) {
        rc = VELO_SUCCESS;
    } else if (s.kind != SEEN_NONE) {
        rc = VELO_ERROR_FILE_EXISTS;
    } else if (s.not_dir) {
        rc = VELO_ERROR_FILE_NOT_DIR;
    } else if (!parents) {
        char parent[VELO_FILE_PATH_MAX];
        seen_t ps;
        if (key_parent(op.key, parent, sizeof parent)) {
            seen(w, parent, &ps);
        } else {
            ps.kind = SEEN_DIR;
        }
        rc = ps.kind == SEEN_DIR ? dir_make_one(w, op.key, path, perm)
                                 : parent_error(&ps);
    } else {
        /* Each missing ancestor, root first, journaled by the matching
         * prefix of the name the program gave (its key when that name does
         * not reach so far up). */
        size_t len = strlen(op.key);
        size_t root = velo_path_root_prefix_len(op.key);
        char prefix[VELO_FILE_PATH_MAX];
        for (size_t i = root + 1; rc == VELO_SUCCESS && i <= len; i++) {
            if (i < len && op.key[i] != '/') {
                continue;
            }
            memcpy(prefix, op.key, i);
            prefix[i] = '\0';
            seen_t ps;
            seen(w, prefix, &ps);
            if (ps.kind == SEEN_DIR) {
                continue;
            }
            if (ps.kind == SEEN_FILE || ps.not_dir) {
                rc = VELO_ERROR_FILE_NOT_DIR;
                break;
            }
            size_t drop = 0;
            for (size_t j = i; j < len; j++) {
                drop += op.key[j] == '/';
            }
            char named[VELO_FILE_PATH_MAX];
            rc = dir_make_one(
                w, prefix,
                named_prefix(path, drop, named, sizeof named) ? named : prefix,
                perm);
        }
    }
    op_end(&op);
    return rc;
}

velo_error_code_t
velo_world_fs_remove_file(velo_world_t *w, velo_session_cwd_t *rec,
                          const char *path)
{
    op_t op;
    velo_error_code_t rc = op_begin(&op, w, rec, path, USE_REMOVE);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    if (op_discarded(&op)) {
        rc = op_refuse(&op, "remove_file", path);
        op_end(&op);
        return rc;
    }
    seen_t s;
    seen(w, op.key, &s);
    if (s.kind == SEEN_NONE) {
        rc = seen_error(&s);
    } else if (s.kind == SEEN_DIR && (!s.link || trailing_sep(path))) {
        /* A trailing separator follows a link, as unlink(2) does. */
        rc = VELO_ERROR_FILE_IS_DIR;
    } else {
        /* A link goes, never its target. */
        if (s.upper) {
            rc = velo_file_remove_file_at(NULL, s.real);
        }
        if (rc == VELO_SUCCESS) {
            bool ok = lower_shows(w, op.key) ? row_set(w, op.key, ROW_WHITEOUT)
                                             : (row_drop(w, op.key), true);
            rc = ok ? VELO_SUCCESS : VELO_ERROR_OUT_OF_MEMORY;
        }
        if (rc == VELO_SUCCESS) {
            velo_world_journal_locked(w, VELO_WORLD_FILE_REMOVE, path, NULL,
                                      op.key);
        }
    }
    op_end(&op);
    return rc;
}

velo_error_code_t
velo_world_fs_remove_dir(velo_world_t *w, velo_session_cwd_t *rec,
                         const char *path)
{
    op_t op;
    velo_error_code_t rc = op_begin(&op, w, rec, path, USE_REMOVE);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    if (op_discarded(&op)) {
        rc = op_refuse(&op, "remove_dir", path);
        op_end(&op);
        return rc;
    }
    seen_t s;
    seen(w, op.key, &s);
    velo_dir_listing_t list = {0};
    if (s.kind == SEEN_NONE) {
        rc = seen_error(&s);
    } else if (s.kind != SEEN_DIR || s.link) {
        rc = VELO_ERROR_FILE_NOT_DIR;
    } else {
        rc = listing_merged(w, op.key, &s, &list);
        if (rc == VELO_SUCCESS && list.count > 0) {
            rc = VELO_ERROR_FILE_NOT_EMPTY;
        }
    }
    velo_file_dir_listing_free(&list);
    if (rc == VELO_SUCCESS && w->upper != NULL) {
        char up[VELO_FILE_PATH_MAX];
        upper_path(w, op.key, up, sizeof up);
        velo_file_meta_t meta;
        if (velo_file_meta_rooted(up, false, &meta) == VELO_SUCCESS) {
            rc = velo_file_remove_dir_at(NULL, up);
        }
    }
    if (rc == VELO_SUCCESS) {
        rows_drop_under(w, op.key);
        bool ok = lower_shows(w, op.key) ? row_set(w, op.key, ROW_WHITEOUT)
                                         : (row_drop(w, op.key), true);
        rc = ok ? VELO_SUCCESS : VELO_ERROR_OUT_OF_MEMORY;
    }
    if (rc == VELO_SUCCESS) {
        velo_world_journal_locked(w, VELO_WORLD_DIR_REMOVE, path, NULL, op.key);
    }
    op_end(&op);
    return rc;
}

/* Under the lock: whether every row beneath @p from keeps its key under
 * KEY_MAX once moved beneath @p to. */
static bool
rows_fit_under(velo_world_t *w, const char *from, const char *to)
{
    size_t nf = strlen(from);
    size_t nt = strlen(to);
    for (size_t i = 0; i < w->rows_cap; i++) {
        const world_row_t *r = &w->rows[i];
        if (r->key != NULL && r->key != ROW_TOMB && key_under(r->key, from) &&
            nt + strlen(r->key) - nf >= KEY_MAX) {
            return false;
        }
    }
    return true;
}

/* Under the lock: moves every row strictly beneath @p from to beneath @p to
 * (a directory the World made, renamed). */
static bool
rows_move_under(velo_world_t *w, const char *from, const char *to)
{
    size_t nf = strlen(from);
    for (size_t i = 0; i < w->rows_cap; i++) {
        world_row_t *r = &w->rows[i];
        if (r->key == NULL || r->key == ROW_TOMB || !key_under(r->key, from)) {
            continue;
        }
        char moved[VELO_FILE_PATH_MAX];
        snprintf(moved, sizeof moved, "%s%s", to, r->key + nf);
        world_state_t st = r->state;
        free(r->key);
        r->key = ROW_TOMB;
        w->rows_live--;
        if (!row_set(w, moved, st)) {
            return false;
        }
        /* row_set may rehash: restart the scan over the new table. */
        i = (size_t)-1;
    }
    return true;
}

/* Both ends of a two-path operation, keyed against the one record. */
typedef struct {
    op_t op;
    char *dst;
} op2_t;

/* op_begin for a source used as @p src_use and a destination used as
 * @p dst_use; @p *at_dst says a failure was the destination's. */
static velo_error_code_t
op2_begin(op2_t *o, velo_world_t *w, velo_session_cwd_t *rec, const char *src,
          const char *dst, path_use_t src_use, path_use_t dst_use, bool *at_dst)
{
    *at_dst = false;
    o->dst = NULL;
    velo_session_cwd_t *own = rec != NULL ? NULL : velo_session_cwd_acquire();
    velo_session_cwd_t *one = rec != NULL ? rec : own;
    velo_error_code_t rc = text_answer(src, src_use);
    if (rc == VELO_SUCCESS) {
        rc = text_answer(dst, dst_use);
        if (rc == VELO_SUCCESS) {
            rc = fs_key(one, dst, &o->dst);
        }
        *at_dst = rc != VELO_SUCCESS;
    }
    if (rc == VELO_SUCCESS) {
        rc = op_begin(&o->op, w, one, src, src_use);
    }
    velo_session_cwd_release(own);
    if (rc != VELO_SUCCESS) {
        free(o->dst);
        o->dst = NULL;
    }
    return rc;
}

static void
op2_end(op2_t *o)
{
    op_end(&o->op);
    free(o->dst);
    o->dst = NULL;
}

/* Under the lock: the destination @p dst of a rename or copy of a file is
 * ready (its parent a directory, itself no directory); @p *at_dst says the
 * failure was the destination's. */
static velo_error_code_t
dst_ready(velo_world_t *w, const char *dst, bool *at_dst)
{
    seen_t ds;
    seen(w, dst, &ds);
    if (ds.kind == SEEN_DIR) {
        *at_dst = true;
        return VELO_ERROR_FILE_IS_DIR;
    }
    if (ds.not_dir) {
        *at_dst = true;
        return VELO_ERROR_FILE_NOT_DIR;
    }
    char parent[VELO_FILE_PATH_MAX];
    if (key_parent(dst, parent, sizeof parent)) {
        seen_t ps;
        seen(w, parent, &ps);
        if (ps.kind != SEEN_DIR) {
            *at_dst = true;
            return parent_error(&ps);
        }
    }
    return VELO_SUCCESS;
}

/* Under the lock: moves the directory @p sk (seen as @p s) to @p dst, the
 * rename's directory arm; @p *dst_side says a failure was the destination's.
 * Only a directory the World made, over none of the lower layer's, moves: a
 * lower one would have to be copied up whole (an honest limit,
 * testing-dream.md 5.8). */
static velo_error_code_t
rename_dir(op2_t *o, const char *sk, const seen_t *s, const char *src,
           bool *dst_side)
{
    velo_world_t *w = o->op.w;
    seen_t ds;
    seen(w, o->dst, &ds);
    seen_t ps = {.kind = SEEN_DIR};
    char parent[VELO_FILE_PATH_MAX];
    if (key_parent(o->dst, parent, sizeof parent)) {
        seen(w, parent, &ps);
    }
    if (key_under(o->dst, sk) || !rows_fit_under(w, sk, o->dst)) {
        /* into itself (EINVAL), or a moved key would pass KEY_MAX */
        return VELO_ERROR_FILE_OPEN;
    }
    if (row_state(w, sk) != ROW_UPPER_DIR) {
        return op_refuse(&o->op, "rename", src);
    }
    if (ds.not_dir || ds.kind == SEEN_FILE || ds.link) {
        *dst_side = true;
        return VELO_ERROR_FILE_NOT_DIR;
    }
    velo_error_code_t rc = VELO_SUCCESS;
    if (ds.kind == SEEN_DIR) {
        velo_dir_listing_t dl = {0};
        rc = listing_merged(w, o->dst, &ds, &dl);
        bool full = dl.count > 0;
        velo_file_dir_listing_free(&dl);
        if (rc != VELO_SUCCESS) {
            return rc;
        }
        if (full) {
            *dst_side = true;
            return VELO_ERROR_FILE_NOT_EMPTY;
        }
        /* An empty directory there is replaced, as rename(2) does. */
        if (ds.upper) {
            rc = velo_file_remove_dir_at(NULL, ds.real);
        }
        if (rc == VELO_SUCCESS) {
            bool ok = lower_shows(w, o->dst) ? row_set(w, o->dst, ROW_WHITEOUT)
                                             : (row_drop(w, o->dst), true);
            rc = ok ? VELO_SUCCESS : VELO_ERROR_OUT_OF_MEMORY;
        }
    } else if (ps.kind != SEEN_DIR) {
        *dst_side = true;
        return parent_error(&ps);
    }
    if (rc == VELO_SUCCESS) {
        rc = upper_parent_make(w, o->dst);
    }
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    char up[VELO_FILE_PATH_MAX];
    upper_path(w, o->dst, up, sizeof up);
    rc = velo_file_rename_at(NULL, s->real, up, NULL);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    world_state_t st =
        row_state(w, o->dst) == ROW_WHITEOUT ? ROW_OPAQUE_DIR : ROW_UPPER_DIR;
    row_drop(w, sk);
    return rows_move_under(w, sk, o->dst) && row_set(w, o->dst, st)
               ? VELO_SUCCESS
               : VELO_ERROR_OUT_OF_MEMORY;
}

/* Under the lock: moves the file @p sk (seen as @p s) to @p dst: the upper
 * copy moves, or the lower file is copied up there and whited out. */
static velo_error_code_t
rename_file(op2_t *o, const char *sk, const seen_t *s, bool *dst_side)
{
    velo_world_t *w = o->op.w;
    velo_error_code_t rc = dst_ready(w, o->dst, dst_side);
    if (rc == VELO_SUCCESS) {
        rc = upper_parent_make(w, o->dst);
    }
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    char up[VELO_FILE_PATH_MAX];
    upper_path(w, o->dst, up, sizeof up);
    rc = s->upper ? velo_file_rename_at(NULL, s->real, up, NULL)
                  : velo_file_copy_file_at(NULL, s->real, up, NULL);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    bool ok = lower_shows(w, sk) ? row_set(w, sk, ROW_WHITEOUT)
                                 : (row_drop(w, sk), true);
    ok = ok && row_set(w, o->dst, ROW_UPPER_FILE);
    return ok ? VELO_SUCCESS : VELO_ERROR_OUT_OF_MEMORY;
}

velo_error_code_t
velo_world_fs_rename(velo_world_t *w, velo_session_cwd_t *rec, const char *src,
                     const char *dst, bool *at_dst)
{
    bool dst_side = false;
    op2_t o;
    velo_error_code_t rc =
        op2_begin(&o, w, rec, src, dst, USE_RENAME, USE_RENAME, &dst_side);
    if (rc != VELO_SUCCESS) {
        if (at_dst != NULL) {
            *at_dst = dst_side;
        }
        return rc;
    }
    const char *sk = o.op.key;
    seen_t s;
    seen(w, sk, &s);
    bool same = strcmp(sk, o.dst) == 0;
    if (s.kind == SEEN_NONE && !op_discarded(&o.op)) {
        rc = seen_error(&s);
    } else if (same && !op_discarded(&o.op)) {
        rc = VELO_SUCCESS;
    } else if (op_discarded(&o.op) || s.link) {
        /* A lower link would be copied up as its target (5.8's limit). */
        rc = op_refuse(&o.op, "rename", src);
    } else if (s.kind == SEEN_DIR) {
        rc = rename_dir(&o, sk, &s, src, &dst_side);
    } else {
        rc = rename_file(&o, sk, &s, &dst_side);
    }
    if (rc == VELO_SUCCESS && !same) {
        velo_world_journal_locked(w, VELO_WORLD_RENAME, src, dst, sk);
    }
    op2_end(&o);
    if (at_dst != NULL) {
        *at_dst = dst_side;
    }
    return rc;
}

velo_error_code_t
velo_world_fs_copy_file(velo_world_t *w, velo_session_cwd_t *rec,
                        const char *src, const char *dst, bool *at_dst)
{
    bool dst_side = false;
    op2_t o;
    velo_error_code_t rc =
        op2_begin(&o, w, rec, src, dst, USE_READ, USE_WRITE, &dst_side);
    if (rc != VELO_SUCCESS) {
        if (at_dst != NULL) {
            *at_dst = dst_side;
        }
        return rc;
    }
    seen_t s;
    seen(w, o.op.key, &s);
    if (op_discarded(&o.op)) {
        rc = op_refuse(&o.op, "copy_file", dst);
    } else if (s.kind == SEEN_NONE) {
        rc = seen_error(&s);
    } else if (s.kind == SEEN_DIR) {
        rc = VELO_ERROR_FILE_IS_DIR;
    } else {
        rc = dst_ready(w, o.dst, &dst_side);
    }
    if (rc == VELO_SUCCESS && s.kind == SEEN_FILE && !op_discarded(&o.op)) {
        char real[VELO_FILE_PATH_MAX] = "";
        bool pending = false;
        rc = copy_up(w, o.dst, dst, false, false, real, sizeof real, &pending);
        if (rc == VELO_SUCCESS) {
            rc = velo_file_copy_file_at(NULL, s.real, real, NULL);
        }
        rc = write_done(w, o.dst, dst, pending, real, rc);
    }
    op2_end(&o);
    if (at_dst != NULL) {
        *at_dst = dst_side;
    }
    return rc;
}

/* ---- the journal's sizes ------------------------------------------------- */

int64_t
velo_world_fs_size_locked(velo_world_t *w, const char *key)
{
    velo_world_slot_t prev = velo_world_install(NULL);
    seen_t s;
    seen(w, key, &s);
    int64_t size = 0;
    velo_file_meta_t meta;
    if (s.kind == SEEN_FILE &&
        velo_file_meta_rooted(s.real, true, &meta) == VELO_SUCCESS) {
        size = meta.size;
    }
    velo_world_uninstall(prev);
    return size;
}
