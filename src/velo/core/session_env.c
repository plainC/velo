/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file session_env.c
 * @brief A session's environment table (velo/session.h).
 *
 * A table is an immutable, reference-counted array of `NAME=value` entries
 * sorted by name; a change builds a new one and swaps it in, so a reader
 * holds a table for as long as it reads, never a lock. Two changes racing on
 * one session both land: the second sees the swap and builds again.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h> /* snprintf */
#include <stdlib.h>
#include <string.h>

#include "velo/core/session_internal.h"
#include "velo/session.h"

#if defined(_WIN32)
#include <wchar.h> /* wcslen */

#include "platform.h" /* <windows.h>: GetEnvironmentStringsW */
#define ENV_NAMECMP(a, b, n) _strnicmp(a, b, n)
#else
extern char **environ;
#define ENV_NAMECMP(a, b, n) strncmp(a, b, n)
#endif

struct velo_session_env {
    atomic_uint refs;
    size_t count;
    size_t cap;     /* room in entries, its NULL end not counted */
    char **entries; /* sorted by name; each malloc'd */
};

/* The startup table, holding one reference of its own; swapped only by
 * velo_session_env_init, under g_startup_lock. */
static velo_session_env_t *g_startup_env;
static atomic_bool g_startup_lock;

static size_t
name_len(const char *entry)
{
    const char *eq = strchr(entry, '=');
    return eq != NULL ? (size_t)(eq - entry) : strlen(entry);
}

/* @p a's name (@p na bytes) against @p b's (@p nb), by the platform's rule. */
static int
name_order(const char *a, size_t na, const char *b, size_t nb)
{
    int c = ENV_NAMECMP(a, b, na < nb ? na : nb);
    if (c != 0) {
        return c;
    }
    return na < nb ? -1 : na > nb ? 1 : 0;
}

static int
entry_order(const void *x, const void *y)
{
    const char *a = *(const char *const *)x;
    const char *b = *(const char *const *)y;
    return name_order(a, name_len(a), b, name_len(b));
}

static void
env_free(velo_session_env_t *env)
{
    for (size_t i = 0; i < env->count; i++) {
        free(env->entries[i]);
    }
    free((void *)env->entries);
    free(env);
}

static velo_session_env_t *
env_new(size_t cap)
{
    velo_session_env_t *env = calloc(1, sizeof *env);
    char **entries =
        env != NULL ? (char **)calloc(cap + 1, sizeof *entries) : NULL;
    if (entries == NULL) {
        free(env);
        return NULL;
    }
    atomic_init(&env->refs, 1);
    env->cap = cap;
    env->entries = entries;
    return env;
}

/* Whether @p env (unsorted) already names @p entry's name. */
static bool
env_has_name(const velo_session_env_t *env, const char *entry)
{
    size_t n = name_len(entry);
    for (size_t i = 0; i < env->count; i++) {
        if (name_order(env->entries[i], name_len(env->entries[i]), entry, n) ==
            0) {
            return true;
        }
    }
    return false;
}

/* Adds a copy of @p entry, unsorted; false out of memory. */
static bool
env_push(velo_session_env_t *env, const char *entry, size_t n)
{
    if (env->count >= env->cap) {
        return false;
    }
    char *copy = malloc(n + 1);
    if (copy == NULL) {
        return false;
    }
    (void)snprintf(copy, n + 1, "%.*s", (int)n, entry);
    env->entries[env->count++] = copy;
    return true;
}

/* The environment the process started with, sorted, a later entry of a name
 * dropped as getenv would never answer it; Windows' hidden `=X:` entries left
 * out. NULL out of memory. */
static velo_session_env_t *
startup_build(void)
{
    size_t cap = 0;
#if defined(_WIN32)
    wchar_t *block = GetEnvironmentStringsW();
    for (const wchar_t *w = block; w != NULL && *w != L'\0';
         w += wcslen(w) + 1) {
        cap++;
    }
#else
    for (char **e = environ; e != NULL && *e != NULL; e++) {
        cap++;
    }
#endif
    velo_session_env_t *env = env_new(cap);
    bool ok = env != NULL;
#if defined(_WIN32)
    for (const wchar_t *w = block; ok && w != NULL && *w != L'\0';
         w += wcslen(w) + 1) {
        /* An entry that is no UTF-16 (a lone surrogate) has no faithful
         * UTF-8 copy: it is left out. */
        int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w, -1, NULL,
                                    0, NULL, NULL);
        char *text = n > 0 ? malloc((size_t)n) : NULL;
        if (text == NULL) {
            ok = n <= 0;
            continue;
        }
        WideCharToMultiByte(CP_UTF8, 0, w, -1, text, n, NULL, NULL);
        if (text[0] != '=' && strchr(text, '=') != NULL &&
            !env_has_name(env, text) && env->count < env->cap) {
            env->entries[env->count++] = text;
        } else {
            free(text);
        }
    }
    if (block != NULL) {
        FreeEnvironmentStringsW(block);
    }
#else
    for (char **e = environ; ok && e != NULL && *e != NULL; e++) {
        if ((*e)[0] != '=' && strchr(*e, '=') != NULL &&
            !env_has_name(env, *e)) {
            ok = env_push(env, *e, strlen(*e));
        }
    }
#endif
    if (!ok) {
        if (env != NULL) {
            env_free(env);
        }
        return NULL;
    }
    qsort((void *)env->entries, env->count, sizeof *env->entries, entry_order);
    return env;
}

static void
env_retain(velo_session_env_t *env)
{
    if (env != NULL) {
        atomic_fetch_add_explicit(&env->refs, 1, memory_order_relaxed);
    }
}

void
velo_session_env_release(velo_session_env_t *env)
{
    if (env != NULL &&
        atomic_fetch_sub_explicit(&env->refs, 1, memory_order_acq_rel) == 1) {
        env_free(env);
    }
}

static void
startup_lock(void)
{
    while (
        atomic_exchange_explicit(&g_startup_lock, true, memory_order_acquire)) {
    }
}

static void
startup_unlock(void)
{
    atomic_store_explicit(&g_startup_lock, false, memory_order_release);
}

/* A reference on the startup table, built here at the first need; NULL out
 * of memory. */
static velo_session_env_t *
startup_take(void)
{
    startup_lock();
    velo_session_env_t *env = g_startup_env;
    env_retain(env);
    startup_unlock();
    if (env != NULL) {
        return env;
    }
    velo_session_env_t *made = startup_build();
    if (made == NULL) {
        return NULL;
    }
    startup_lock();
    if (g_startup_env == NULL) {
        g_startup_env = made; /* the global's reference */
        made = NULL;
    }
    env = g_startup_env;
    env_retain(env);
    startup_unlock();
    if (made != NULL) {
        env_free(made); /* another thread built it first */
    }
    return env;
}

void
velo_session_env_init(void)
{
    velo_session_env_t *made = startup_build();
    if (made != NULL) { /* out of memory: the old table stays */
        startup_lock();
        velo_session_env_t *old = g_startup_env;
        g_startup_env = made;
        startup_unlock();
        velo_session_env_release(old);
    }
    /* The run starts from the process's environment, as a new process does. */
    velo_session_t *s = velo_session_default();
    velo_session_spin_lock(s);
    velo_session_env_t *own =
        atomic_load_explicit(&s->env, memory_order_relaxed);
    atomic_store_explicit(&s->env, NULL, memory_order_release);
    velo_session_spin_unlock(s);
    velo_session_env_release(own);
}

velo_session_env_t *
velo_session_env_share(velo_session_t *s)
{
    velo_session_spin_lock(s);
    velo_session_env_t *env =
        atomic_load_explicit(&s->env, memory_order_relaxed);
    env_retain(env);
    velo_session_spin_unlock(s);
    return env;
}

/* A reference on @p s's table: its own (*own set to it), or the startup one
 * (*own NULL). NULL out of memory. */
static velo_session_env_t *
env_take(velo_session_t *s, velo_session_env_t **own)
{
    velo_session_env_t *env = velo_session_env_share(s);
    *own = env;
    return env != NULL ? env : startup_take();
}

/* The index of @p name (@p n bytes) in @p env, or where it would go
 * (*found false). */
static size_t
env_find(const velo_session_env_t *env, const char *name, size_t n, bool *found)
{
    size_t lo = 0;
    size_t hi = env->count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        const char *e = env->entries[mid];
        int c = name_order(e, name_len(e), name, n);
        if (c == 0) {
            *found = true;
            return mid;
        }
        if (c < 0) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    *found = false;
    return lo;
}

/* @p old with @p name set to @p value (NULL: removed), as a new table; NULL
 * out of memory. */
static velo_session_env_t *
env_with(const velo_session_env_t *old, const char *name, const char *value)
{
    size_t n = strlen(name);
    bool found = false;
    size_t at = env_find(old, name, n, &found);
    velo_session_env_t *env = env_new(old->count + 1);
    bool ok = env != NULL;
    for (size_t i = 0; ok && i <= old->count; i++) {
        if (i == at && value != NULL) {
            size_t m = strlen(value);
            char *entry = malloc(n + m + 2);
            ok = entry != NULL && env->count < env->cap;
            if (ok) {
                (void)snprintf(entry, n + m + 2, "%s=%s", name, value);
                env->entries[env->count++] = entry;
            } else {
                free(entry);
            }
        }
        if (ok && i < old->count && !(found && i == at)) {
            ok = env_push(env, old->entries[i], strlen(old->entries[i]));
        }
    }
    if (!ok) {
        if (env != NULL) {
            env_free(env);
        }
        return NULL;
    }
    return env;
}

/* A name a table may hold: not empty, no `=`. */
static bool
name_ok(const char *name)
{
    return name != NULL && name[0] != '\0' && strchr(name, '=') == NULL;
}

/* Sets (@p value non-NULL) or removes @p name in @p session's table: builds
 * from the table it took and swaps, again when another change got there
 * first. */
static velo_error_code_t
env_change(velo_session_t *session, const char *name, const char *value)
{
    velo_session_t *s = session != NULL ? session : velo_session_current();
    for (;;) {
        velo_session_env_t *own = NULL;
        velo_session_env_t *old = env_take(s, &own);
        if (old == NULL) {
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        bool found = false;
        (void)env_find(old, name, strlen(name), &found);
        if (value == NULL && !found) {
            velo_session_env_release(old);
            return VELO_SUCCESS;
        }
        velo_session_env_t *made = env_with(old, name, value);
        if (made == NULL) {
            velo_session_env_release(old);
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        velo_session_spin_lock(s);
        bool won = atomic_load_explicit(&s->env, memory_order_relaxed) == own;
        if (won) {
            atomic_store_explicit(&s->env, made, memory_order_release);
        }
        velo_session_spin_unlock(s);
        velo_session_env_release(old); /* the take's */
        if (won) {
            velo_session_env_release(own); /* the session's hold on it */
            return VELO_SUCCESS;
        }
        env_free(made);
    }
}

velo_error_code_t
velo_session_setenv(velo_session_t *session, const char *name,
                    const char *value)
{
    if (!name_ok(name) || value == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    return env_change(session, name, value);
}

velo_error_code_t
velo_session_unsetenv(velo_session_t *session, const char *name)
{
    if (!name_ok(name)) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    return env_change(session, name, NULL);
}

velo_error_code_t
velo_session_clearenv(velo_session_t *session)
{
    velo_session_t *s = session != NULL ? session : velo_session_current();
    velo_session_env_t *made = env_new(0);
    if (made == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    velo_session_spin_lock(s);
    velo_session_env_t *old =
        atomic_load_explicit(&s->env, memory_order_relaxed);
    atomic_store_explicit(&s->env, made, memory_order_release);
    velo_session_spin_unlock(s);
    velo_session_env_release(old);
    return VELO_SUCCESS;
}

velo_error_code_t
velo_session_getenv(velo_session_t *session, const char *name, char **value)
{
    *value = NULL;
    if (!name_ok(name)) {
        return VELO_SUCCESS; /* no table holds such a name */
    }
    velo_session_env_t *own = NULL;
    velo_session_env_t *env =
        env_take(session != NULL ? session : velo_session_current(), &own);
    if (env == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    bool found = false;
    size_t at = env_find(env, name, strlen(name), &found);
    velo_error_code_t rc = VELO_SUCCESS;
    if (found) {
        const char *v = strchr(env->entries[at], '=') + 1;
        size_t m = strlen(v);
        *value = malloc(m + 1);
        if (*value == NULL) {
            rc = VELO_ERROR_OUT_OF_MEMORY;
        } else {
            memcpy(*value, v, m + 1);
        }
    }
    velo_session_env_release(env);
    return rc;
}

bool
velo_session_env_changed(velo_session_t *session)
{
    velo_session_t *s = session != NULL ? session : velo_session_current();
    /* Only a change stores a table; a stored one is always a changed one. */
    return atomic_load_explicit(&s->env, memory_order_acquire) != NULL;
}

velo_error_code_t
velo_session_environ(velo_session_t *session, char **blob, size_t *len)
{
    *blob = NULL;
    *len = 0;
    velo_session_env_t *own = NULL;
    velo_session_env_t *env =
        env_take(session != NULL ? session : velo_session_current(), &own);
    if (env == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    size_t total = 0;
    for (size_t i = 0; i < env->count; i++) {
        total += strlen(env->entries[i]) + 1;
    }
    char *out = malloc(total + 1);
    if (out != NULL) {
        size_t at = 0;
        for (size_t i = 0; i < env->count; i++) {
            size_t n = strlen(env->entries[i]) + 1;
            memcpy(out + at, env->entries[i], n);
            at += n;
        }
        out[total] = '\0';
        *blob = out;
        *len = total;
    }
    velo_session_env_release(env);
    return out != NULL ? VELO_SUCCESS : VELO_ERROR_OUT_OF_MEMORY;
}
