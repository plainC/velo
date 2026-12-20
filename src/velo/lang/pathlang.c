/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file pathlang.c
 * @brief The `path` module's filesystem queries (see pathlang.h).
 *
 * Out of line rather than in the header because each makes a syscall and needs
 * a path-sized buffer: inlining buys nothing measurable and would put a 4 KB
 * frame at every call site. The header keeps only the platform predicate,
 * which really is a two-line compile-time constant.
 */

#include "velo/lang/pathlang.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>  /* snprintf */
#include <stdlib.h> /* free */
#include <string.h>

#include "velo/lang/cgobj.h" /* velo_cgstr's layout — the C backend's string */
#include "velo/macros.h"     /* VELO_THREAD_LOCAL — the dir-listing latch */
#include "velo/session.h"    /* the session cwd; velo_path_root_prefix_len */
#include "velo/types.h"      /* VELO_ERROR_FILE_* */

#if !defined(_WIN32)
#include <pwd.h>    /* getpwuid_r: home() with no HOME */
#include <unistd.h> /* getuid */
#endif

void
velo_pathlang_stat(const char *bytes, size_t len, velo_file_info_t *out)
{
    char buf[VELO_FILE_PATH_MAX];
    out->exists = false;
    out->is_dir = false;
    out->is_file = false;
    out->size = 0;
    if (bytes == NULL || len >= sizeof buf) {
        return;
    }
    memcpy(buf, bytes, len);
    buf[len] = '\0';
    /* velo_file_stat_rooted, not velo_file_stat directly: this is the ONE
     * function both backends call for exists/is_file/is_dir/size (see the
     * comment on the callers below), so it is the seam that keeps
     * a program under --file-root from probing
     * an arbitrary host path's existence/type/size any more
     * than it can read or write one. */
    (void)velo_file_stat_rooted(buf, out);
}

/* Each wrapper is the SAME three lines over a different question, which is
 * deliberate: velo_nat_ret_t has no struct return, so the language surface is
 * four predicates and each is its own `stat`. Sharing one query across them
 * would need a compile-time cache and would answer from a stale filesystem. */
static void
stat_cgstr(struct velo_cgstr *p, velo_file_info_t *out)
{
    velo_cgstr *s = (velo_cgstr *)p;
    if (s == NULL) {
        out->exists = false;
        out->is_dir = false;
        out->is_file = false;
        out->size = 0;
        return;
    }
    velo_pathlang_stat(s->velo__bytes, (size_t)s->velo__len, out);
}

bool
velo_pathlang_exists(struct velo_cgstr *p)
{
    velo_file_info_t i;
    stat_cgstr(p, &i);
    return i.exists;
}

bool
velo_pathlang_is_file(struct velo_cgstr *p)
{
    velo_file_info_t i;
    stat_cgstr(p, &i);
    return i.is_file;
}

bool
velo_pathlang_is_dir(struct velo_cgstr *p)
{
    velo_file_info_t i;
    stat_cgstr(p, &i);
    return i.is_dir;
}

int64_t
velo_pathlang_size_bytes(const char *bytes, size_t len)
{
    velo_file_info_t i;
    velo_pathlang_stat(bytes, len, &i);
    if (!i.exists) {
        return -(int64_t)VELO_ERROR_FILE_NOT_FOUND;
    }
    if (i.is_dir) {
        return -(int64_t)VELO_ERROR_FILE_IS_DIR;
    }
    if (!i.is_file) {
        return -(int64_t)VELO_ERROR_FILE_OPEN;
    }
    return i.size;
}

int64_t
velo_pathlang_size(struct velo_cgstr *p)
{
    velo_cgstr *s = (velo_cgstr *)p;
    if (s == NULL) {
        return -(int64_t)VELO_ERROR_FILE_NOT_FOUND;
    }
    return velo_pathlang_size_bytes(s->velo__bytes, (size_t)s->velo__len);
}

bool
velo_pathlang_is_symlink_bytes(const char *bytes, size_t len)
{
    char buf[VELO_FILE_PATH_MAX];
    if (bytes == NULL || len >= sizeof buf) {
        return false;
    }
    memcpy(buf, bytes, len);
    buf[len] = '\0';
    return velo_file_is_symlink_rooted(buf);
}

bool
velo_pathlang_is_symlink(struct velo_cgstr *p)
{
    velo_cgstr *s = (velo_cgstr *)p;
    if (s == NULL) {
        return false;
    }
    return velo_pathlang_is_symlink_bytes(s->velo__bytes, (size_t)s->velo__len);
}

/* ---- directory listing -------------------------
 *
 * THE LATCH IS A FIXED PER-THREAD BUFFER, never a lazily-allocated one — see
 * pathlang.h's doc comment on velo_pathlang_dir_request for why: C11 has no
 * portable thread-local destructor (the same reason debug.h's tasks_* cursor
 * gives), so anything allocated here would be lost, and correctly flagged as
 * leaked, at thread exit. A NAME-BUFFER budget rather than a fixed per-row
 * width: a fixed `char name[N]` per row either wastes space on short names
 * or, worse, TRUNCATES a long one silently into a DIFFERENT valid name — this
 * instead drops the whole entry and counts it, exactly as tasks_* truncates
 * whole rows rather than corrupting one. */
#define VELO_PATHLANG_DIR_ROW_CAP 128
#define VELO_PATHLANG_DIR_BUF_CAP 4096

typedef struct {
    uint32_t offset; /**< Into tl_dir_buf; the name there is NUL-terminated. */
    bool is_dir;
} velo_pathlang_dir_row_t;

static VELO_THREAD_LOCAL velo_pathlang_dir_row_t
    tl_dir_rows[VELO_PATHLANG_DIR_ROW_CAP];
static VELO_THREAD_LOCAL char tl_dir_buf[VELO_PATHLANG_DIR_BUF_CAP];
static VELO_THREAD_LOCAL size_t tl_dir_count;
static VELO_THREAD_LOCAL size_t tl_dir_buf_used;
static VELO_THREAD_LOCAL int64_t tl_dir_truncated;

static void
dir_latch_clear(void)
{
    tl_dir_count = 0;
    tl_dir_buf_used = 0;
    tl_dir_truncated = 0;
}

int64_t
velo_pathlang_dir_scan(const char *bytes, size_t len)
{
    dir_latch_clear();
    char buf[VELO_FILE_PATH_MAX];
    if (bytes == NULL || len >= sizeof buf) {
        /* cannot name anything: velo_pathlang_stat's answer too */
        return -(int64_t)VELO_ERROR_FILE_NOT_FOUND;
    }
    memcpy(buf, bytes, len);
    buf[len] = '\0';

    velo_dir_listing_t listing;
    velo_error_code_t rc = velo_file_readdir_rooted(buf, &listing);
    if (rc != VELO_SUCCESS) {
        return -(int64_t)rc;
    }
    for (size_t i = 0; i < listing.count; i++) {
        size_t namelen = strlen(listing.entries[i].name);
        if (tl_dir_count >= VELO_PATHLANG_DIR_ROW_CAP ||
            tl_dir_buf_used + namelen + 1 > VELO_PATHLANG_DIR_BUF_CAP) {
            tl_dir_truncated++;
            continue;
        }
        memcpy(tl_dir_buf + tl_dir_buf_used, listing.entries[i].name,
               namelen + 1);
        tl_dir_rows[tl_dir_count].offset = (uint32_t)tl_dir_buf_used;
        tl_dir_rows[tl_dir_count].is_dir = listing.entries[i].is_dir;
        tl_dir_buf_used += namelen + 1;
        tl_dir_count++;
    }
    /* FREED HERE, before returning — nothing dynamically allocated is ever
     * held across a call, which is what keeps the thread-exit leak concern
     * above from applying to the SOURCE walk despite it being unbounded. */
    velo_file_dir_listing_free(&listing);
    return (int64_t)tl_dir_count;
}

int64_t
velo_pathlang_dir_request(struct velo_cgstr *p)
{
    velo_cgstr *s = (velo_cgstr *)p;
    if (s == NULL) {
        dir_latch_clear();
        return -(int64_t)VELO_ERROR_FILE_NOT_FOUND;
    }
    return velo_pathlang_dir_scan(s->velo__bytes, (size_t)s->velo__len);
}

int64_t
velo_pathlang_dir_truncated(void)
{
    return tl_dir_truncated;
}

const char *
velo_pathlang_dir_name_bytes(int64_t index, size_t *len)
{
    if (index < 0 || (uint64_t)index >= (uint64_t)tl_dir_count) {
        *len = 0;
        return NULL;
    }
    const char *name = tl_dir_buf + tl_dir_rows[(size_t)index].offset;
    *len = strlen(name);
    return name;
}

/* The C backend's `str`, minted in the caller's arena — debug.frame_name's
 * two-symbol shape, verbatim (see its comment in debuglang.c for why this is
 * a deep copy rather than an alias: it gives the native answer the same
 * ownership story as the VM's pooled copy). */
static velo_cgstr *
dir_cgstr_copy(velo_arena_t *arena, const char *bytes, size_t len)
{
    velo_cgstr src = {bytes != NULL ? bytes : "",
                      bytes != NULL ? (int64_t)len : 0};
    return velo_cgstr_dup(arena, &src);
}

struct velo_cgstr *
velo_pathlang_dir_name(velo_arena_t *velo__arena, int64_t index)
{
    size_t len = 0;
    const char *bytes = velo_pathlang_dir_name_bytes(index, &len);
    return dir_cgstr_copy(velo__arena, bytes, len);
}

bool
velo_pathlang_dir_is_dir(int64_t index)
{
    if (index < 0 || (uint64_t)index >= (uint64_t)tl_dir_count) {
        return false;
    }
    return tl_dir_rows[(size_t)index].is_dir;
}

/* ---- the session cwd ---------------------------
 *
 * See pathlang.h's section note: the state is the current session's cwd
 * record (velo/session.h), which is already locked and per session. */

const char *
velo_pathlang_cwd_get_bytes(size_t *len)
{
    *len = 1;
    return ".";
}

struct velo_cgstr *
velo_pathlang_cwd_get(velo_arena_t *velo__arena)
{
    return dir_cgstr_copy(velo__arena, ".", 1);
}

int64_t
velo_pathlang_cwd_set_bytes(const char *bytes, size_t len)
{
    if (bytes == NULL || len >= VELO_FILE_PATH_MAX) {
        /* NULL is defensive (a velo `str` is never a null pointer); an
         * over-long argument cannot name anything either. */
        return -2;
    }
    if (len == 0) {
        velo_session_cwd_restore(NULL, NULL); /* a bare `cd` */
        return 0;
    }
    if (memchr(bytes, '\0', len) != NULL) {
        return -2;
    }
    char arg[VELO_FILE_PATH_MAX];
    memcpy(arg, bytes, len);
    arg[len] = '\0';
    velo_error_code_t rc =
        velo_session_chdir_flags(NULL, arg, VELO_SESSION_CHDIR_CLAMP);
    if (rc == VELO_SUCCESS) {
        return 0;
    }
    if (rc == VELO_ERROR_FILE_NOT_DIR) {
        return -3;
    }
    if (velo_file_root_active()) {
        /* DEC-80-4, extended to `cd`: see docs/file-root.md. Any other
         * refusal under a root reads as absent, so an escape is not told
         * apart from a typo. */
        return velo_path_root_prefix_len(arg) > 0 ? -1 : -2;
    }
    return rc == VELO_ERROR_FILE_PERMISSION ? -4 : -2;
}

int64_t
velo_pathlang_cwd_set(struct velo_cgstr *p)
{
    velo_cgstr *s = (velo_cgstr *)p;
    if (s == NULL) {
        return velo_pathlang_cwd_set_bytes(NULL, 0);
    }
    return velo_pathlang_cwd_set_bytes(s->velo__bytes, (size_t)s->velo__len);
}

/* pwd's text into @p out: velo_session_getcwd's, "" out of memory. */
static void
cwd_display_compute(char *out, size_t outsz)
{
    char *text = velo_session_getcwd(NULL);
    snprintf(out, outsz, "%s", text != NULL ? text : "");
    free(text);
}

const char *
velo_pathlang_cwd_display_bytes(size_t *len)
{
    /* Per thread: two placed children's `pwd` must not share one scratch. */
    static VELO_THREAD_LOCAL char scratch[VELO_FILE_PATH_MAX];
    cwd_display_compute(scratch, sizeof scratch);
    *len = strlen(scratch);
    return scratch;
}

struct velo_cgstr *
velo_pathlang_cwd_display(velo_arena_t *velo__arena)
{
    char buf[VELO_FILE_PATH_MAX];
    cwd_display_compute(buf, sizeof buf);
    return dir_cgstr_copy(velo__arena, buf, strlen(buf));
}

/* ---- home and the session's working directory ---------------------------- */

/* @p name's value in the current session's environment appended to @p buf
 * (@p cap bytes, @p *len used): true when it is set, not empty and fits. */
static bool
home_env_append(const char *name, char *buf, size_t cap, size_t *len)
{
    char *value = NULL;
    if (velo_session_getenv(NULL, name, &value) != VELO_SUCCESS ||
        value == NULL) {
        return false;
    }
    size_t n = strlen(value);
    bool ok = n > 0 && *len + n < cap;
    if (ok) {
        memcpy(buf + *len, value, n + 1);
        *len += n;
    }
    free(value);
    return ok;
}

size_t
velo_pathlang_home_text(char *buf, size_t cap)
{
    size_t len = 0;
    if (cap == 0) {
        return 0;
    }
    buf[0] = '\0';
#if defined(_WIN32)
    if (home_env_append("USERPROFILE", buf, cap, &len)) {
        return len;
    }
    if (home_env_append("HOMEDRIVE", buf, cap, &len) &&
        home_env_append("HOMEPATH", buf, cap, &len)) {
        return len;
    }
    buf[0] = '\0';
    return 0;
#else
    if (home_env_append("HOME", buf, cap, &len)) {
        return len;
    }
    /* The account's entry; a lookup that cannot answer leaves "". */
    char scratch[4096];
    struct passwd pw;
    struct passwd *found = NULL;
    if (getpwuid_r(getuid(), &pw, scratch, sizeof scratch, &found) == 0 &&
        found != NULL && found->pw_dir != NULL) {
        size_t n = strlen(found->pw_dir);
        if (n < cap) {
            memcpy(buf, found->pw_dir, n + 1);
            return n;
        }
    }
    buf[0] = '\0';
    return 0;
#endif
}

struct velo_cgstr *
velo_pathlang_home(velo_arena_t *velo__arena)
{
    char text[VELO_FILE_PATH_MAX];
    size_t len = velo_pathlang_home_text(text, sizeof text);
    return dir_cgstr_copy(velo__arena, text, len);
}

struct velo_cgstr *
velo_pathlang_session_cwd(velo_arena_t *velo__arena)
{
    char *text = velo_session_getcwd(NULL);
    struct velo_cgstr *s = dir_cgstr_copy(velo__arena, text != NULL ? text : "",
                                          text != NULL ? strlen(text) : 0);
    free(text);
    return s;
}
