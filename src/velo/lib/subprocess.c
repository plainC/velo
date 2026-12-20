/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/subprocess.h"

#include <errno.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/file.h" /* velo_file_root_active */
#include "velo/ipc.h"
#include "velo/launcher.h"
#include "velo/session.h"
#include "velo/task_stdio.h"
#include "velo/types.h" /* velo_error_code_t */
#include "velo/world.h" /* a child process is refused in a World */

#if defined(_WIN32)
#define VELO_SUBPROCESS_FILENO(file) _fileno(file)
#define VELO_SUBPROCESS_NAMECMP(a, b, n) _strnicmp(a, b, n)
#else
#define VELO_SUBPROCESS_FILENO(file) fileno(file)
#define VELO_SUBPROCESS_NAMECMP(a, b, n) strncmp(a, b, n)
#endif

/* One spawn, between new and free. */
typedef struct {
    bool used;
    uint32_t gen; /* kept across free; an id names (gen, index) */
    char *argv;   /* NUL-terminated strings, concatenated. */
    size_t len;
    unsigned argc;
    char *env; /* As argv; NULL with has_env false is this process's. */
    size_t env_len;
    unsigned envc;
    bool has_env;
    /* Changes to this process's environment, when has_env is false. */
    bool clear_env;
    char *sets; /* `NAME=value` strings, concatenated */
    size_t sets_len;
    char *unsets; /* names, concatenated */
    size_t unsets_len;
    velo_launcher_dir_t *dir; /* NULL: the session's cwd at the start */
    int fds[VELO_LAUNCHER_SLOTS];
} spawn_entry_t;

/* What velo_subprocess_start takes out of an entry, its own from then on. */
typedef struct {
    char *argv;
    size_t len;
    char *env;
    size_t env_len;
    bool has_env;
    bool clear_env;
    char *sets;
    size_t sets_len;
    char *unsets;
    size_t unsets_len;
    velo_launcher_dir_t *dir;
} spawn_request_t;

/* Cold: a few calls per spawn, each a short table touch, and the sync layer has
 * no static initializer. The launcher is called outside it. */
static atomic_flag g_lock = ATOMIC_FLAG_INIT;
static spawn_entry_t *g_entries;
static size_t g_cap;

static void
table_lock(void)
{
    while (atomic_flag_test_and_set_explicit(&g_lock, memory_order_acquire)) {
    }
}

static void
table_unlock(void)
{
    atomic_flag_clear_explicit(&g_lock, memory_order_release);
}

static spawn_entry_t *
entry_at(int64_t id)
{
    if (id < 0) {
        return NULL;
    }
    uint64_t index = (uint64_t)id & 0xffffffffu;
    if (index >= g_cap || !g_entries[index].used ||
        g_entries[index].gen != (uint64_t)id >> 32) {
        return NULL;
    }
    return &g_entries[index];
}

int64_t
velo_subprocess_new(void)
{
    table_lock();
    size_t i = 0;
    while (i < g_cap && g_entries[i].used) {
        i++;
    }
    if (i == g_cap) {
        size_t cap = g_cap == 0 ? 8 : g_cap * 2;
        if (cap > UINT32_MAX) { /* an id holds the slot in 32 bits */
            table_unlock();
            return -1;
        }
        spawn_entry_t *grown = realloc(g_entries, cap * sizeof(*grown));
        if (grown == NULL) {
            table_unlock();
            return -1;
        }
        memset(grown + g_cap, 0, (cap - g_cap) * sizeof(*grown));
        g_entries = grown;
        g_cap = cap;
    }
    spawn_entry_t *e = &g_entries[i];
    uint32_t gen = (e->gen + 1) & 0x7fffffffu;
    memset(e, 0, sizeof(*e));
    e->used = true;
    e->gen = gen != 0 ? gen : 1;
    for (int s = 0; s < VELO_LAUNCHER_SLOTS; s++) {
        e->fds[s] = -1;
    }
    int64_t id = (int64_t)(((uint64_t)e->gen << 32) | i);
    table_unlock();
    return id;
}

int64_t
velo_subprocess_arg(int64_t id, const char *arg)
{
    size_t n = strlen(arg) + 1;
    int64_t rc = 0;
    table_lock();
    spawn_entry_t *e = entry_at(id);
    if (e == NULL) {
        rc = EINVAL;
    } else if (e->len + n > VELO_LAUNCHER_MAX_ARGV_BYTES ||
               e->argc == VELO_LAUNCHER_MAX_ARGS) {
        rc = E2BIG;
    } else {
        char *grown = realloc(e->argv, e->len + n);
        if (grown == NULL) {
            rc = ENOMEM;
        } else {
            memcpy(grown + e->len, arg, n);
            e->argv = grown;
            e->len += n;
            e->argc++;
        }
    }
    table_unlock();
    return rc;
}

int64_t
velo_subprocess_env(int64_t id, const char *entry)
{
    size_t n = strlen(entry);
    const char *eq = strchr(entry, '=');
    int64_t rc = 0;
    table_lock();
    spawn_entry_t *e = entry_at(id);
    if (e == NULL || (n > 0 && (eq == NULL || eq == entry))) {
        rc = EINVAL;
    } else if (n == 0) {
        e->has_env = true;
    } else if (e->env_len + n + 1 > VELO_LAUNCHER_MAX_ENV_BYTES ||
               e->envc == VELO_LAUNCHER_MAX_ARGS) {
        rc = E2BIG;
    } else {
        char *grown = realloc(e->env, e->env_len + n + 1);
        if (grown == NULL) {
            rc = ENOMEM;
        } else {
            memcpy(grown + e->env_len, entry, n + 1);
            e->env = grown;
            e->env_len += n + 1;
            e->envc++;
            e->has_env = true;
        }
    }
    table_unlock();
    return rc;
}

/* Appends @p n bytes of @p a and a NUL to @p blob, within the launcher's
 * environment limit. Returns 0 or an errno. */
static int64_t
blob_append(char **blob, size_t *len, const char *a, size_t n)
{
    if (*len + n + 1 > VELO_LAUNCHER_MAX_ENV_BYTES) {
        return E2BIG;
    }
    char *grown = realloc(*blob, *len + n + 1);
    if (grown == NULL) {
        return ENOMEM;
    }
    memcpy(grown + *len, a, n);
    grown[*len + n] = '\0';
    *blob = grown;
    *len += n + 1;
    return 0;
}

/* A name an environment change may carry: not empty, no `=`. */
static bool
env_name_ok(const char *name)
{
    return name[0] != '\0' && strchr(name, '=') == NULL;
}

int64_t
velo_subprocess_setenv(int64_t id, const char *name, const char *value)
{
    if (!env_name_ok(name)) {
        return EINVAL;
    }
    size_t n = strlen(name);
    size_t m = strlen(value);
    char *entry = malloc(n + m + 2);
    if (entry == NULL) {
        return ENOMEM;
    }
    (void)snprintf(entry, n + m + 2, "%s=%s", name, value);
    table_lock();
    spawn_entry_t *e = entry_at(id);
    int64_t rc = e == NULL
                     ? EINVAL
                     : blob_append(&e->sets, &e->sets_len, entry, n + m + 1);
    table_unlock();
    free(entry);
    return rc;
}

int64_t
velo_subprocess_unsetenv(int64_t id, const char *name)
{
    if (!env_name_ok(name)) {
        return EINVAL;
    }
    table_lock();
    spawn_entry_t *e = entry_at(id);
    int64_t rc =
        e == NULL ? EINVAL
                  : blob_append(&e->unsets, &e->unsets_len, name, strlen(name));
    table_unlock();
    return rc;
}

int64_t
velo_subprocess_clear_env(int64_t id)
{
    table_lock();
    spawn_entry_t *e = entry_at(id);
    if (e != NULL) {
        e->clear_env = true;
    }
    table_unlock();
    return e != NULL ? 0 : EINVAL;
}

int64_t
velo_subprocess_cwd(int64_t id, const char *path)
{
    velo_file_root_resolve();
    if (velo_file_root_active()) {
        return VELO_ERROR_FILE_DENIED;
    }
    velo_launcher_dir_t *dir = NULL;
    int err = velo_launcher_dir_open(path, &dir);
    if (err != 0) {
        return err == ENOMEM ? VELO_ERROR_OUT_OF_MEMORY
                             : velo_file_errno_code(err);
    }
    table_lock();
    spawn_entry_t *e = entry_at(id);
    velo_launcher_dir_t *old = NULL;
    if (e != NULL) {
        old = e->dir;
        e->dir = dir;
        dir = NULL;
    }
    table_unlock();
    velo_launcher_dir_close(old);
    velo_launcher_dir_close(dir);
    return e != NULL ? VELO_SUCCESS : VELO_ERROR_INVALID_ARGUMENT;
}

/* The length of @p entry's name, up to its `=` (all of it for a bare name). */
static size_t
env_name_len(const char *entry)
{
    const char *eq = strchr(entry, '=');
    return eq != NULL ? (size_t)(eq - entry) : strlen(entry);
}

/* Whether @p blob (@p len bytes of entries or names) names @p name (@p n
 * bytes), by the platform's rule (case-insensitive on Windows). */
static bool
env_names(const char *blob, size_t len, const char *name, size_t n)
{
    for (size_t off = 0; blob != NULL && off < len;
         off += strlen(blob + off) + 1) {
        const char *item = blob + off;
        if (env_name_len(item) == n &&
            VELO_SUBPROCESS_NAMECMP(item, name, n) == 0) {
            return true;
        }
    }
    return false;
}

/* The child's environment for @p r's changes into r->env: the current
 * session's table (nothing with clear_env), less unsets and every name a set
 * gives, plus the sets (the last of a name winning). Returns 0 or an errno. */
static int
compose_environment(spawn_request_t *r)
{
    size_t base_len = 0;
    char *base = NULL;
    if (r->clear_env) {
        base = calloc(1, 1);
        if (base == NULL) {
            return ENOMEM;
        }
    } else if (velo_session_environ(NULL, &base, &base_len) != VELO_SUCCESS) {
        return ENOMEM;
    }
    char *out = NULL;
    size_t len = 0;
    int64_t rc = 0;
    for (size_t off = 0; rc == 0 && off < base_len;
         off += strlen(base + off) + 1) {
        const char *entry = base + off;
        size_t n = env_name_len(entry);
        if (!env_names(r->unsets, r->unsets_len, entry, n) &&
            !env_names(r->sets, r->sets_len, entry, n)) {
            rc = blob_append(&out, &len, entry, strlen(entry));
        }
    }
    for (size_t off = 0; rc == 0 && r->sets != NULL && off < r->sets_len;
         off += strlen(r->sets + off) + 1) {
        const char *entry = r->sets + off;
        size_t next = off + strlen(entry) + 1;
        if (!env_names(r->sets + next, r->sets_len - next, entry,
                       env_name_len(entry))) {
            rc = blob_append(&out, &len, entry, strlen(entry));
        }
    }
    free(base);
    if (rc == 0 && out == NULL) {
        out = calloc(1, 1);
        rc = out != NULL ? 0 : ENOMEM;
    }
    if (rc != 0) {
        free(out);
        return (int)rc;
    }
    r->env = out;
    r->env_len = len;
    r->has_env = true;
    return 0;
}

/* What a child inherits for @p slot: the running task's slot, or -1 for this
 * process's stream. Whatever a `FILE *` has buffered goes first, so the child's
 * output lands after it. Returns 0 or EBADF for a stream with no descriptor. */
static int
slot_descriptor(velo_stdio_slot_t slot, int *out)
{
    velo_stdio_stream_t *s = velo_stdio_get(slot);
    FILE *file = s != NULL ? velo_stdio_stream_file(s) : NULL;
    if (s == NULL && slot != VELO_STDIO_IN) {
        file = slot == VELO_STDIO_OUT ? stdout : stderr;
    }
    if (file != NULL) {
        (void)fflush(file);
    }
    if (s == NULL) {
        return 0;
    }
    if (file == NULL) {
        *out = velo_stdio_stream_fd(s);
        return 0;
    }
    *out = VELO_SUBPROCESS_FILENO(file);
    return *out >= 0 ? 0 : EBADF;
}

int
velo_subprocess_slot_fd(int slot, int *out)
{
    return slot_descriptor((velo_stdio_slot_t)slot, out);
}

/* Moves what a start needs out of @p e, leaving it with its streams only. */
static void
take_request(spawn_entry_t *e, spawn_request_t *r)
{
    *r = (spawn_request_t){e->argv,    e->len,        e->env,  e->env_len,
                           e->has_env, e->clear_env,  e->sets, e->sets_len,
                           e->unsets,  e->unsets_len, e->dir};
    e->argv = NULL;
    e->len = 0;
    e->argc = 0;
    e->env = NULL;
    e->env_len = 0;
    e->envc = 0;
    e->has_env = false;
    e->clear_env = false;
    e->sets = NULL;
    e->sets_len = 0;
    e->unsets = NULL;
    e->unsets_len = 0;
    e->dir = NULL;
}

static void
request_free(spawn_request_t *r)
{
    free(r->argv);
    free(r->env);
    free(r->sets);
    free(r->unsets);
    velo_launcher_dir_close(r->dir);
}

int64_t
velo_subprocess_start(int64_t id, int64_t capture)
{
    velo_file_root_resolve();
    if (velo_file_root_active()) {
        return EACCES;
    }
    spawn_request_t r = {0};
    table_lock();
    spawn_entry_t *e = entry_at(id);
    if (e != NULL && e->argc != 0) {
        take_request(e, &r); /* Ours until the launcher has it. */
    }
    table_unlock();
    if (r.argv == NULL) {
        return EINVAL;
    }
    velo_world_t *world = velo_world_current();
    if (world != NULL) {
        /* argv is the arguments end to end, each NUL-terminated. */
        int64_t refused =
            velo_world_refuse(world, VELO_WORLD_CAP_PROC, "start", r.argv);
        request_free(&r);
        return refused;
    }
    int rc = 0;
    if (!r.has_env && (r.clear_env || r.sets != NULL || r.unsets != NULL ||
                       velo_session_env_changed(NULL))) {
        rc = compose_environment(&r);
    }
    int inherit[VELO_STDIO_SLOTS];
    for (int i = 0; i < VELO_STDIO_SLOTS && rc == 0; i++) {
        inherit[i] = -1;
        if (((unsigned)capture & (1u << i)) == 0) {
            rc = slot_descriptor((velo_stdio_slot_t)i, &inherit[i]);
        }
    }
    int fds[VELO_LAUNCHER_SLOTS];
    if (rc == 0) {
        rc = velo_launcher_spawn_in(
            r.argv, r.len, r.has_env ? (r.env != NULL ? r.env : "") : NULL,
            r.env_len, r.dir, (unsigned)capture, inherit, fds);
    }
    request_free(&r);
    if (rc == 0) {
        table_lock();
        e = entry_at(id);
        if (e != NULL) {
            memcpy(e->fds, fds, sizeof(fds));
        }
        table_unlock();
    }
    return rc;
}

int64_t
velo_subprocess_code(int64_t err)
{
    switch (err) {
    case ENOENT:
        return VELO_ERROR_SUBPROCESS_NOT_FOUND;
    case EACCES:
        return VELO_ERROR_FILE_DENIED;
    case VELO_ERROR_FILE_SIMULATED: /* a World's refusal; no errno is 1412 */
        return VELO_ERROR_FILE_SIMULATED;
    case ECHILD:
        return VELO_ERROR_SUBPROCESS_NO_LAUNCHER;
    case EBADF:
    case ENOTSUP:
        return VELO_ERROR_SUBPROCESS_NO_STREAM;
    default:
        return VELO_ERROR_SUBPROCESS_START;
    }
}

int
velo_subprocess_take(int64_t id, int64_t slot)
{
    int fd = -1;
    table_lock();
    spawn_entry_t *e = entry_at(id);
    if (e != NULL && slot >= 0 && slot < VELO_LAUNCHER_SLOTS) {
        fd = e->fds[slot];
        e->fds[slot] = -1;
    }
    table_unlock();
    return fd;
}

int64_t
velo_subprocess_adopt(int64_t id, int64_t slot, int fd)
{
    int64_t rc = EINVAL;
    table_lock();
    spawn_entry_t *e = entry_at(id);
    if (e != NULL && slot >= 0 && slot < VELO_LAUNCHER_SLOTS) {
        e->fds[slot] = fd;
        rc = 0;
    }
    table_unlock();
    return rc;
}

void
velo_subprocess_free(int64_t id)
{
    table_lock();
    spawn_entry_t *e = entry_at(id);
    if (e != NULL) {
        for (int s = 0; s < VELO_LAUNCHER_SLOTS; s++) {
            velo_ipc_close(e->fds[s]);
        }
        spawn_request_t r;
        take_request(e, &r);
        uint32_t gen = e->gen;
        memset(e, 0, sizeof(*e));
        e->gen = gen; /* a stale id for this slot stays refused */
        table_unlock();
        request_free(&r); /* outside the lock: frees and a close */
        return;
    }
    table_unlock();
}
