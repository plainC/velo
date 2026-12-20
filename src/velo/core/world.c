/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file world.c
 * @brief A World's journal, its refusals and its lifetime (velo/world.h);
 *        the file overlay is world_fs.c's.
 */

#include "velo/world.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/core/sync.h"
#include "velo/core/world_internal.h"
#include "velo/macros.h"  /* VELO_THREAD_LOCAL */
#include "velo/session.h" /* velo_session_current, velo_session_world */

/* Worlds alive anywhere: zero lets velo_world_current skip the session. */
static atomic_size_t g_worlds_live;

static VELO_THREAD_LOCAL velo_world_slot_t tl_slot;

/* The Worlds that have an upper directory: process exit removes theirs. A
 * spinlock: the sections are a link, an unlink or the exit walk. */
static struct {
    atomic_bool lock;
    velo_world_t *head;
    bool atexit_set;
    atomic_bool exited; /* the exit walk ran: no upper is made after it */
    /* The overlay's teardown, installed by the first upper: a program that
     * never writes in a World never links it. Set once and read only under
     * the lock. */
    velo_world_upper_remove_fn remove;
} g_uppers;

static void
uppers_lock(void)
{
    while (
        atomic_exchange_explicit(&g_uppers.lock, true, memory_order_acquire)) {
    }
}

static void
uppers_unlock(void)
{
    atomic_store_explicit(&g_uppers.lock, false, memory_order_release);
}

/* At exit: the upper trees of the Worlds nobody discarded. The walk copies
 * the paths and leaves every World as it is, since a scheduler or offload
 * thread may still be inside an operation (it holds the World's lock, not
 * this one); `exited` makes upper_ensure refuse a new tree from then on. */
static void
uppers_at_exit(void)
{
    atomic_store_explicit(&g_uppers.exited, true, memory_order_release);
    size_t n = 0;
    char **copies = NULL;
    uppers_lock();
    for (velo_world_t *w = g_uppers.head; w != NULL; w = w->uppers_next) {
        n++;
    }
    copies = n > 0 ? (char **)calloc(n, sizeof *copies) : NULL;
    size_t k = 0;
    for (velo_world_t *w = g_uppers.head; copies != NULL && w != NULL;
         w = w->uppers_next) {
        copies[k++] = strdup(w->upper);
    }
    velo_world_upper_remove_fn remove = g_uppers.remove;
    uppers_unlock();
    for (size_t i = 0; i < k; i++) {
        remove(copies[i]);
    }
    free((void *)copies);
}

bool
velo_world_exited(void)
{
    return atomic_load_explicit(&g_uppers.exited, memory_order_acquire);
}

bool
velo_world_upper_registered(velo_world_t *w, velo_world_upper_remove_fn remove)
{
    uppers_lock();
    if (g_uppers.remove == NULL) {
        g_uppers.remove = remove;
    }
    if (atomic_load_explicit(&g_uppers.exited, memory_order_acquire)) {
        uppers_unlock();
        return false; /* the exit walk is over: nothing would remove it */
    }
    if (!g_uppers.atexit_set) {
        g_uppers.atexit_set = atexit(uppers_at_exit) == 0;
    }
    w->uppers_prev = NULL;
    w->uppers_next = g_uppers.head;
    if (g_uppers.head != NULL) {
        g_uppers.head->uppers_prev = w;
    }
    g_uppers.head = w;
    uppers_unlock();
    return true;
}

/* Unlinks @p w from the live-uppers list and answers its upper directory
 * (NULL: none), which the caller removes with @p remove (set when there is
 * one). */
static char *
upper_take(velo_world_t *w, velo_world_upper_remove_fn *remove)
{
    uppers_lock();
    *remove = g_uppers.remove;
    char *upper = w->upper;
    w->upper = NULL;
    if (upper != NULL) {
        if (w->uppers_prev != NULL) {
            w->uppers_prev->uppers_next = w->uppers_next;
        } else if (g_uppers.head == w) {
            g_uppers.head = w->uppers_next;
        }
        if (w->uppers_next != NULL) {
            w->uppers_next->uppers_prev = w->uppers_prev;
        }
        w->uppers_next = NULL;
        w->uppers_prev = NULL;
    }
    uppers_unlock();
    return upper;
}

/* Unlinks @p w's upper directory and removes it, if it has one. */
static void
upper_drop(velo_world_t *w)
{
    velo_world_upper_remove_fn remove = NULL;
    char *upper = upper_take(w, &remove);
    if (upper != NULL) {
        remove(upper);
    }
}

velo_world_t *
velo_world_create(void)
{
    velo_world_t *w = calloc(1, sizeof *w);
    if (w == NULL) {
        return NULL;
    }
    w->lock = velo_mutex_create();
    if (w->lock == NULL) {
        free(w);
        return NULL;
    }
    atomic_init(&w->refs, 1);
    atomic_fetch_add_explicit(&g_worlds_live, 1, memory_order_relaxed);
    return w;
}

velo_world_t *
velo_world_retain(velo_world_t *world)
{
    if (world != NULL) {
        atomic_fetch_add_explicit(&world->refs, 1, memory_order_relaxed);
    }
    return world;
}

static void
entries_free(world_entry_t *entries, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        free(entries[i].what);
        free(entries[i].path);
        free(entries[i].to);
        free(entries[i].key);
    }
    free(entries);
}

void
velo_world_release(velo_world_t *world)
{
    if (world == NULL ||
        atomic_fetch_sub_explicit(&world->refs, 1, memory_order_acq_rel) != 1) {
        return;
    }
    upper_drop(world);
    velo_world_rows_free(world);
    entries_free(world->entries, world->count);
    velo_mutex_destroy(world->lock);
    free(world);
    atomic_fetch_sub_explicit(&g_worlds_live, 1, memory_order_relaxed);
}

velo_world_t *
velo_world_current(void)
{
    if (atomic_load_explicit(&g_worlds_live, memory_order_relaxed) == 0) {
        return NULL;
    }
    if (tl_slot.on) {
        return tl_slot.world;
    }
    return velo_session_world(velo_session_current());
}

velo_world_slot_t
velo_world_install(velo_world_t *world)
{
    velo_world_slot_t prev = tl_slot;
    tl_slot.on = true;
    tl_slot.world = world;
    return prev;
}

void
velo_world_uninstall(velo_world_slot_t prev)
{
    tl_slot = prev;
}

size_t
velo_world_live(void)
{
    return atomic_load_explicit(&g_worlds_live, memory_order_acquire);
}

/* The text name of @p cap: "fs", "proc", "net", "extern". */
static const char *
world_cap_name(velo_world_cap_t cap)
{
    switch (cap) {
    case VELO_WORLD_CAP_FS:
        return "fs";
    case VELO_WORLD_CAP_PROC:
        return "proc";
    case VELO_WORLD_CAP_NET:
        return "net";
    case VELO_WORLD_CAP_EXTERN:
        return "extern";
    }
    return "?";
}

/* A copy of @p s, "" for NULL. */
static char *
text_dup(const char *s)
{
    return strdup(s != NULL ? s : "");
}

/* Under the lock: appends an entry with copies of its texts; false on OOM
 * (the entry is lost). */
static bool
entry_add(velo_world_t *w, velo_world_kind_t kind, const char *what,
          const char *named, const char *to, const char *key)
{
    if (w->count == w->cap) {
        size_t cap = w->cap == 0 ? 8 : w->cap * 2;
        world_entry_t *grown = realloc(w->entries, cap * sizeof *grown);
        if (grown == NULL) {
            return false;
        }
        w->entries = grown;
        w->cap = cap;
    }
    world_entry_t e = {kind, text_dup(what), text_dup(named), text_dup(to),
                       text_dup(key)};
    if (e.what == NULL || e.path == NULL || e.to == NULL || e.key == NULL) {
        free(e.what);
        free(e.path);
        free(e.to);
        free(e.key);
        return false;
    }
    w->entries[w->count++] = e;
    return true;
}

void
velo_world_journal_locked(velo_world_t *w, velo_world_kind_t kind,
                          const char *named, const char *to, const char *key)
{
    if (w->discarded) {
        return;
    }
    for (size_t i = 0; i < w->count; i++) {
        world_entry_t *e = &w->entries[i];
        if (e->kind == kind && strcmp(e->key, key) == 0) {
            if (to != NULL && strcmp(e->to, to) != 0) {
                char *copy = strdup(to);
                if (copy != NULL) {
                    free(e->to);
                    e->to = copy;
                }
            }
            return;
        }
    }
    (void)entry_add(w, kind, "", named, to, key);
}

void
velo_world_refuse_locked(velo_world_t *w, velo_world_cap_t cap,
                         const char *verb, const char *object)
{
    if (w->discarded) {
        return;
    }
    size_t n = strlen(verb) + (object != NULL ? strlen(object) + 1 : 0) + 1;
    char *text = malloc(n);
    if (text == NULL) {
        return;
    }
    snprintf(text, n, "%s%s%s", verb, object != NULL ? " " : "",
             object != NULL ? object : "");
    const char *what = world_cap_name(cap);
    bool seen = false;
    for (size_t i = 0; i < w->count && !seen; i++) {
        const world_entry_t *e = &w->entries[i];
        seen = e->kind == VELO_WORLD_REFUSED && strcmp(e->what, what) == 0 &&
               strcmp(e->path, text) == 0;
    }
    if (!seen) {
        (void)entry_add(w, VELO_WORLD_REFUSED, what, text, NULL, text);
    }
    free(text);
}

velo_error_code_t
velo_world_refuse(velo_world_t *world, velo_world_cap_t cap, const char *verb,
                  const char *object)
{
    if (world != NULL) {
        velo_mutex_lock(world->lock);
        velo_world_refuse_locked(world, cap, verb, object);
        velo_mutex_unlock(world->lock);
    }
    return VELO_ERROR_FILE_SIMULATED;
}

void
velo_world_note_chdir(velo_world_t *world, const char *cwd)
{
    if (world == NULL || cwd == NULL) {
        return;
    }
    velo_mutex_lock(world->lock);
    world_entry_t *found = NULL;
    for (size_t i = 0; i < world->count; i++) {
        if (world->entries[i].kind == VELO_WORLD_CHDIR) {
            found = &world->entries[i];
        }
    }
    if (world->discarded) {
        /* forgotten: nothing is journaled after a discard */
    } else if (found != NULL) {
        char *copy = strdup(cwd);
        if (copy != NULL) {
            free(found->path);
            found->path = copy;
        }
    } else {
        (void)entry_add(world, VELO_WORLD_CHDIR, "", cwd, NULL, "");
    }
    velo_mutex_unlock(world->lock);
}

void
velo_world_discard(velo_world_t *world)
{
    if (world == NULL) {
        return;
    }
    velo_mutex_lock(world->lock);
    world_entry_t *entries = world->entries;
    size_t count = world->count;
    world->entries = NULL;
    world->count = 0;
    world->cap = 0;
    world->discarded = true;
    velo_world_rows_free(world);
    velo_world_upper_remove_fn remove = NULL;
    char *upper = upper_take(world, &remove);
    velo_mutex_unlock(world->lock);
    entries_free(entries, count);
    if (upper != NULL) {
        remove(upper);
    }
}

bool
velo_world_discarded(velo_world_t *world)
{
    if (world == NULL) {
        return false;
    }
    velo_mutex_lock(world->lock);
    bool d = world->discarded;
    velo_mutex_unlock(world->lock);
    return d;
}

size_t
velo_world_effect_count(velo_world_t *world)
{
    if (world == NULL) {
        return 0;
    }
    velo_mutex_lock(world->lock);
    size_t n = world->count;
    velo_mutex_unlock(world->lock);
    return n;
}

bool
velo_world_effect_at(velo_world_t *world, size_t i, velo_world_effect_t *out)
{
    memset(out, 0, sizeof *out);
    if (world == NULL) {
        return false;
    }
    velo_mutex_lock(world->lock);
    bool ok = i < world->count;
    if (ok) {
        const world_entry_t *e = &world->entries[i];
        out->kind = e->kind;
        out->what = strdup(e->what);
        out->path = strdup(e->path);
        out->to = strdup(e->to);
        out->size = e->kind == VELO_WORLD_FILE_WRITE
                        ? velo_world_fs_size_locked(world, e->key)
                        : 0;
    }
    velo_mutex_unlock(world->lock);
    if (ok && (out->what == NULL || out->path == NULL || out->to == NULL)) {
        velo_world_effect_fini(out);
        return false;
    }
    return ok;
}

void
velo_world_effect_fini(velo_world_effect_t *effect)
{
    free(effect->what);
    free(effect->path);
    free(effect->to);
    effect->what = NULL;
    effect->path = NULL;
    effect->to = NULL;
}
