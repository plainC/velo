/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/lang/oslang.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/file.h"       /* VELO_FILE_PATH_MAX */
#include "velo/lang/cgobj.h" /* velo_cgstr's layout, velo_cgstr_dup */
#include "velo/nursery.h"
#include "velo/os_env.h" /* velo_os_fd_limit */
#include "velo/session.h"
#include "velo/types.h" /* velo_error_code_t */

/* An id is (generation << 32) | (slot + 1), with a 31-bit generation so the
 * id stays positive: a closed slot's next id differs, so a stale id names no
 * later session until the generation wraps (2^31 closes of one slot). */
typedef struct {
    velo_session_t *session; /* the value's reference, or NULL: free */
    uint32_t gen;
} os_slot_t;

static struct {
    atomic_bool lock;
    os_slot_t *slots;
    uint32_t count;
    uint32_t cap;
} g_os;

static void
os_lock(void)
{
    while (atomic_exchange_explicit(&g_os.lock, true, memory_order_acquire)) {
    }
}

static void
os_unlock(void)
{
    atomic_store_explicit(&g_os.lock, false, memory_order_release);
}

static int64_t
os_id(uint32_t slot, uint32_t gen)
{
    return (int64_t)(((uint64_t)gen << 32) | (uint64_t)(slot + 1u));
}

/* Under the lock: the slot @p id names, or NULL. */
static os_slot_t *
os_slot_locked(int64_t id)
{
    if (id <= 0) {
        return NULL;
    }
    uint32_t slot = (uint32_t)(id & 0xffffffff) - 1u;
    uint32_t gen = (uint32_t)((uint64_t)id >> 32);
    if (slot >= g_os.count || g_os.slots[slot].session == NULL ||
        g_os.slots[slot].gen != gen) {
        return NULL;
    }
    return &g_os.slots[slot];
}

/* Registers @p s, taking over the caller's reference.
 * @return its id, or minus VELO_ERROR_OUT_OF_MEMORY (the reference dropped). */
static int64_t
os_register(velo_session_t *s)
{
    os_lock();
    uint32_t slot = 0;
    while (slot < g_os.count && g_os.slots[slot].session != NULL) {
        slot++;
    }
    if (slot == g_os.count) {
        if (g_os.count == g_os.cap) {
            uint32_t cap = g_os.cap == 0 ? 16u : g_os.cap * 2u;
            os_slot_t *grown = cap > g_os.cap
                                   ? realloc(g_os.slots, cap * sizeof *grown)
                                   : NULL;
            if (grown == NULL) {
                os_unlock();
                velo_session_release(s);
                return -(int64_t)VELO_ERROR_OUT_OF_MEMORY;
            }
            g_os.slots = grown;
            g_os.cap = cap;
        }
        g_os.slots[slot].gen = 0;
        g_os.count++;
    }
    g_os.slots[slot].session = s;
    int64_t id = os_id(slot, g_os.slots[slot].gen);
    os_unlock();
    return id;
}

int64_t
velo_oslang_session_register(velo_session_t *session)
{
    return os_register(session);
}

velo_session_t *
velo_oslang_session_take(int64_t id)
{
    if (id == 0) {
        return velo_session_default();
    }
    os_lock();
    os_slot_t *sl = os_slot_locked(id);
    velo_session_t *s = sl != NULL ? velo_session_retain(sl->session) : NULL;
    os_unlock();
    return s;
}

velo_oslang_bind_t
velo_oslang_domain_bind(velo_nursery_t *nursery, int64_t id)
{
    /* A NULL take must not reach velo_nursery_set_session: NULL there binds
     * the default session, escaping an outer one. The binding holds its own
     * reference, so the take is dropped on both of its edges. */
    if (velo_nursery_owner_id(nursery) <= 0) {
        /* An unusable scope (its owner could not register): set_session
         * would answer true and bind nothing. */
        return VELO_OSLANG_BIND_OOM;
    }
    velo_session_t *s = velo_oslang_session_take(id);
    if (s == NULL) {
        return VELO_OSLANG_BIND_CLOSED;
    }
    bool bound = velo_nursery_set_session(nursery, s);
    velo_session_release(s);
    return bound ? VELO_OSLANG_BIND_OK : VELO_OSLANG_BIND_OOM;
}

int64_t
velo_oslang_session_new_bytes(const char *cwd, size_t len)
{
    if (len >= VELO_FILE_PATH_MAX || memchr(cwd, '\0', len) != NULL) {
        return -(int64_t)VELO_ERROR_FILE_OPEN;
    }
    velo_session_t *s = velo_session_create(NULL);
    if (s == NULL) {
        return -(int64_t)VELO_ERROR_OUT_OF_MEMORY;
    }
    if (len > 0) {
        char path[VELO_FILE_PATH_MAX];
        memcpy(path, cwd, len);
        path[len] = '\0';
        velo_error_code_t rc = velo_session_chdir(s, path);
        if (rc != VELO_SUCCESS) {
            velo_session_release(s);
            return -(int64_t)rc;
        }
    }
    return os_register(s);
}

int64_t
velo_oslang_session_current(void)
{
    velo_session_t *s = velo_session_current();
    if (s == velo_session_default()) {
        return 0;
    }
    /* The running task's binding holds @p s, so it cannot go meanwhile. */
    return os_register(velo_session_retain(s));
}

void
velo_oslang_session_close(int64_t id)
{
    os_lock();
    os_slot_t *sl = os_slot_locked(id);
    velo_session_t *s = NULL;
    if (sl != NULL) {
        s = sl->session;
        sl->session = NULL;
        sl->gen = (sl->gen + 1u) & 0x7fffffffu;
    }
    os_unlock();
    velo_session_release(s);
}

int64_t
velo_oslang_chdir_bytes(const char *p, size_t len)
{
    if (len >= VELO_FILE_PATH_MAX || memchr(p, '\0', len) != NULL) {
        return (int64_t)VELO_ERROR_FILE_OPEN;
    }
    char path[VELO_FILE_PATH_MAX];
    memcpy(path, p, len);
    path[len] = '\0';
    return (int64_t)velo_session_chdir(NULL, path);
}

char *
velo_oslang_getcwd_text(void)
{
    return velo_session_getcwd(NULL);
}

static const char *
str_bytes(const struct velo_cgstr *s)
{
    return s != NULL && s->velo__bytes != NULL ? s->velo__bytes : "";
}

static size_t
str_len(const struct velo_cgstr *s)
{
    return s != NULL && s->velo__bytes != NULL ? (size_t)s->velo__len : 0;
}

int64_t
velo_oslang_session_new(struct velo_cgstr *cwd)
{
    return velo_oslang_session_new_bytes(str_bytes(cwd), str_len(cwd));
}

int64_t
velo_oslang_chdir(struct velo_cgstr *p)
{
    return velo_oslang_chdir_bytes(str_bytes(p), str_len(p));
}

struct velo_cgstr *
velo_oslang_getcwd(velo_arena_t *velo__arena)
{
    char *text = velo_oslang_getcwd_text();
    velo_cgstr view = {text != NULL ? text : "",
                       text != NULL ? (int64_t)strlen(text) : 0};
    struct velo_cgstr *out = velo_cgstr_dup(velo__arena, &view);
    free(text);
    return out;
}

/* ---- the environment table ----------------------------------------------- */

/* The session @p id names, a reference the caller drops with
 * velo_session_release; -1 (any negative id) is the current session's, held
 * by its binding for the call. *ok is false for an id that names none. */
static velo_session_t *
env_session(int64_t id, bool *ok)
{
    *ok = true;
    if (id < 0) {
        return velo_session_retain(velo_session_current());
    }
    velo_session_t *s = velo_oslang_session_take(id);
    *ok = s != NULL;
    return s;
}

/* @p len bytes of @p s as a C string, malloc'd; NULL out of memory. */
static char *
span_copy(const char *s, size_t len)
{
    char *copy = malloc(len + 1);
    if (copy != NULL) {
        if (len > 0) {
            memcpy(copy, s, len);
        }
        copy[len] = '\0';
    }
    return copy;
}

char *
velo_oslang_env_get_text(int64_t id, const char *name, size_t len,
                         size_t *out_len)
{
    *out_len = 0;
    bool ok;
    velo_session_t *s = env_session(id, &ok);
    char *key =
        ok && memchr(name, '\0', len) == NULL ? span_copy(name, len) : NULL;
    char *value = NULL;
    velo_error_code_t rc =
        key != NULL ? velo_session_getenv(s, key, &value) : VELO_SUCCESS;
    free(key);
    velo_session_release(s);
    if (rc != VELO_SUCCESS) {
        return NULL;
    }
    size_t m = value != NULL ? strlen(value) + 1 : 0;
    char *out = malloc(m + 1);
    if (out != NULL && value != NULL) {
        out[0] = '=';
        memcpy(out + 1, value, m); /* its NUL included */
    } else if (out != NULL) {
        out[0] = '\0';
    }
    free(value);
    *out_len = out != NULL ? m : 0;
    return out;
}

char *
velo_oslang_env_list_text(int64_t id, size_t *out_len)
{
    *out_len = 0;
    bool ok;
    velo_session_t *s = env_session(id, &ok);
    char *blob = NULL;
    size_t len = 0;
    velo_error_code_t rc =
        ok ? velo_session_environ(s, &blob, &len) : VELO_SUCCESS;
    velo_session_release(s);
    if (rc != VELO_SUCCESS) {
        return NULL;
    }
    if (blob == NULL) {
        blob = calloc(1, 1);
    }
    *out_len = blob != NULL ? len : 0;
    return blob;
}

int64_t
velo_oslang_env_set_bytes(int64_t id, const char *name, size_t name_len,
                          const char *value, size_t value_len)
{
    if (memchr(name, '\0', name_len) != NULL ||
        memchr(value, '\0', value_len) != NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    bool ok;
    velo_session_t *s = env_session(id, &ok);
    char *n = ok ? span_copy(name, name_len) : NULL;
    char *v = n != NULL ? span_copy(value, value_len) : NULL;
    int64_t rc = !ok         ? VELO_ERROR_INVALID_ARGUMENT
                 : v == NULL ? VELO_ERROR_OUT_OF_MEMORY
                             : velo_session_setenv(s, n, v);
    free(n);
    free(v);
    velo_session_release(s);
    return rc;
}

int64_t
velo_oslang_env_unset_bytes(int64_t id, const char *name, size_t len)
{
    if (memchr(name, '\0', len) != NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    bool ok;
    velo_session_t *s = env_session(id, &ok);
    char *n = ok ? span_copy(name, len) : NULL;
    int64_t rc = !ok         ? VELO_ERROR_INVALID_ARGUMENT
                 : n == NULL ? VELO_ERROR_OUT_OF_MEMORY
                             : velo_session_unsetenv(s, n);
    free(n);
    velo_session_release(s);
    return rc;
}

int64_t
velo_oslang_env_clear(int64_t id)
{
    bool ok;
    velo_session_t *s = env_session(id, &ok);
    int64_t rc = ok ? velo_session_clearenv(s) : VELO_ERROR_INVALID_ARGUMENT;
    velo_session_release(s);
    return rc;
}

/* A malloc'd span as a velo string in @p arena; "" for NULL. Frees it. */
static struct velo_cgstr *
mint_owned(velo_arena_t *arena, char *text, size_t len)
{
    velo_cgstr view = {text != NULL ? text : "",
                       text != NULL ? (int64_t)len : 0};
    struct velo_cgstr *out = velo_cgstr_dup(arena, &view);
    free(text);
    return out;
}

struct velo_cgstr *
velo_oslang_env_get(velo_arena_t *velo__arena, int64_t id,
                    struct velo_cgstr *name)
{
    size_t len = 0;
    char *text =
        velo_oslang_env_get_text(id, str_bytes(name), str_len(name), &len);
    return mint_owned(velo__arena, text, len);
}

struct velo_cgstr *
velo_oslang_env_list(velo_arena_t *velo__arena, int64_t id)
{
    size_t len = 0;
    char *text = velo_oslang_env_list_text(id, &len);
    return mint_owned(velo__arena, text, len);
}

int64_t
velo_oslang_env_set(int64_t id, struct velo_cgstr *name,
                    struct velo_cgstr *value)
{
    return velo_oslang_env_set_bytes(id, str_bytes(name), str_len(name),
                                     str_bytes(value), str_len(value));
}

int64_t
velo_oslang_env_unset(int64_t id, struct velo_cgstr *name)
{
    return velo_oslang_env_unset_bytes(id, str_bytes(name), str_len(name));
}

int64_t
velo_oslang_fd_limit(void)
{
    return velo_os_fd_limit();
}
