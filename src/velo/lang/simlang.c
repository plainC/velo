/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file simlang.c
 * @brief The `sim` module's C side (velo/lang/simlang.h): the World registry
 *        and the journal read one field at a time.
 */

#include "velo/lang/simlang.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/cgobj.h"  /* velo_cgstr's layout, velo_cgstr_dup */
#include "velo/lang/oslang.h" /* velo_oslang_session_register */
#include "velo/session.h"
#include "velo/types.h" /* velo_error_code_t */
#include "velo/world.h"

/* A World and the session it runs in, both the value's references. An id is
 * (generation << 32) | (slot + 1), as oslang.c's. */
typedef struct {
    velo_world_t *world; /* NULL: a free slot */
    velo_session_t *session;
    uint32_t gen;
} sim_slot_t;

static struct {
    atomic_bool lock;
    sim_slot_t *slots;
    uint32_t count;
    uint32_t cap;
} g_sim;

static void
sim_lock(void)
{
    while (atomic_exchange_explicit(&g_sim.lock, true, memory_order_acquire)) {
    }
}

static void
sim_unlock(void)
{
    atomic_store_explicit(&g_sim.lock, false, memory_order_release);
}

/* Under the lock: the slot @p id names, or NULL. */
static sim_slot_t *
sim_slot_locked(int64_t id)
{
    if (id <= 0) {
        return NULL;
    }
    uint32_t slot = (uint32_t)(id & 0xffffffff) - 1u;
    uint32_t gen = (uint32_t)((uint64_t)id >> 32);
    if (slot >= g_sim.count || g_sim.slots[slot].world == NULL ||
        g_sim.slots[slot].gen != gen) {
        return NULL;
    }
    return &g_sim.slots[slot];
}

/* A reference on the World @p id names, or NULL. */
static velo_world_t *
sim_world_take(int64_t id)
{
    sim_lock();
    sim_slot_t *sl = sim_slot_locked(id);
    velo_world_t *w = sl != NULL ? velo_world_retain(sl->world) : NULL;
    sim_unlock();
    return w;
}

int64_t
velo_simlang_world_new(void)
{
    velo_world_t *w = velo_world_create();
    if (w == NULL) {
        return -(int64_t)VELO_ERROR_OUT_OF_MEMORY;
    }
    velo_session_t *s = velo_session_create_world(NULL, w);
    if (s == NULL) {
        velo_world_release(w);
        return -(int64_t)VELO_ERROR_OUT_OF_MEMORY;
    }
    sim_lock();
    uint32_t slot = 0;
    while (slot < g_sim.count && g_sim.slots[slot].world != NULL) {
        slot++;
    }
    if (slot == g_sim.count) {
        if (g_sim.count == g_sim.cap) {
            uint32_t cap = g_sim.cap == 0 ? 8u : g_sim.cap * 2u;
            sim_slot_t *grown = cap > g_sim.cap
                                    ? realloc(g_sim.slots, cap * sizeof *grown)
                                    : NULL;
            if (grown == NULL) {
                sim_unlock();
                velo_session_release(s);
                velo_world_release(w);
                return -(int64_t)VELO_ERROR_OUT_OF_MEMORY;
            }
            g_sim.slots = grown;
            g_sim.cap = cap;
        }
        g_sim.slots[slot].gen = 0;
        g_sim.count++;
    }
    g_sim.slots[slot].world = w;
    g_sim.slots[slot].session = s;
    int64_t id = (int64_t)(((uint64_t)g_sim.slots[slot].gen << 32) |
                           (uint64_t)(slot + 1u));
    sim_unlock();
    return id;
}

int64_t
velo_simlang_world_session(int64_t id)
{
    sim_lock();
    sim_slot_t *sl = sim_slot_locked(id);
    velo_session_t *s = sl != NULL ? velo_session_retain(sl->session) : NULL;
    sim_unlock();
    if (s == NULL) {
        return -(int64_t)VELO_ERROR_INVALID_ARGUMENT;
    }
    return velo_oslang_session_register(s);
}

void
velo_simlang_world_discard(int64_t id)
{
    sim_lock();
    sim_slot_t *sl = sim_slot_locked(id);
    velo_world_t *w = NULL;
    velo_session_t *s = NULL;
    if (sl != NULL) {
        w = sl->world;
        s = sl->session;
        sl->world = NULL;
        sl->session = NULL;
        sl->gen = (sl->gen + 1u) & 0x7fffffffu;
    }
    sim_unlock();
    velo_world_discard(w);
    velo_session_release(s);
    velo_world_release(w);
}

int64_t
velo_simlang_effect_count(int64_t id)
{
    velo_world_t *w = sim_world_take(id);
    int64_t n = (int64_t)velo_world_effect_count(w);
    velo_world_release(w);
    return n;
}

/* Entry @p i of World @p id into @p out (velo_world_effect_fini it). */
static bool
sim_effect(int64_t id, int64_t i, velo_world_effect_t *out)
{
    memset(out, 0, sizeof *out);
    if (i < 0) {
        return false;
    }
    velo_world_t *w = sim_world_take(id);
    bool ok = velo_world_effect_at(w, (size_t)i, out);
    velo_world_release(w);
    return ok;
}

int64_t
velo_simlang_effect_kind(int64_t id, int64_t i)
{
    velo_world_effect_t e;
    bool ok = sim_effect(id, i, &e);
    velo_world_effect_fini(&e);
    return ok ? (int64_t)e.kind : -1;
}

int64_t
velo_simlang_effect_size(int64_t id, int64_t i)
{
    velo_world_effect_t e;
    (void)sim_effect(id, i, &e);
    velo_world_effect_fini(&e);
    return e.size;
}

/* One text of entry @p i (0 what, 1 path, 2 to), malloc'd; NULL for none. */
static char *
sim_effect_text(int64_t id, int64_t i, int which)
{
    velo_world_effect_t e;
    if (!sim_effect(id, i, &e)) {
        return NULL;
    }
    char **slot = which == 0 ? &e.what : which == 1 ? &e.path : &e.to;
    char *text = *slot;
    *slot = NULL;
    velo_world_effect_fini(&e);
    return text;
}

char *
velo_simlang_effect_what_text(int64_t id, int64_t i)
{
    return sim_effect_text(id, i, 0);
}

char *
velo_simlang_effect_path_text(int64_t id, int64_t i)
{
    return sim_effect_text(id, i, 1);
}

char *
velo_simlang_effect_to_text(int64_t id, int64_t i)
{
    return sim_effect_text(id, i, 2);
}

/* @p text (malloc'd, NULL for "") as a velo string in @p arena; frees it. */
static struct velo_cgstr *
sim_cgstr(velo_arena_t *arena, char *text)
{
    velo_cgstr view = {text != NULL ? text : "",
                       text != NULL ? (int64_t)strlen(text) : 0};
    struct velo_cgstr *out = velo_cgstr_dup(arena, &view);
    free(text);
    return out;
}

struct velo_cgstr *
velo_simlang_effect_what(velo_arena_t *velo__arena, int64_t id, int64_t i)
{
    return sim_cgstr(velo__arena, velo_simlang_effect_what_text(id, i));
}

struct velo_cgstr *
velo_simlang_effect_path(velo_arena_t *velo__arena, int64_t id, int64_t i)
{
    return sim_cgstr(velo__arena, velo_simlang_effect_path_text(id, i));
}

struct velo_cgstr *
velo_simlang_effect_to(velo_arena_t *velo__arena, int64_t id, int64_t i)
{
    return sim_cgstr(velo__arena, velo_simlang_effect_to_text(id, i));
}

bool
velo_lang_extern_world_refused(const char *symbol)
{
    velo_world_t *w = velo_world_current();
    if (w == NULL) {
        return false;
    }
    (void)velo_world_refuse(w, VELO_WORLD_CAP_EXTERN, symbol, NULL);
    return true;
}
