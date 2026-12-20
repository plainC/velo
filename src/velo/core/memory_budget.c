/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/memory_budget.h"

#include <stdatomic.h>
#include <stdlib.h>

#if defined(__APPLE__)
#include <malloc/malloc.h> /* malloc_size */
#elif defined(_WIN32) || defined(__linux__) || defined(__GLIBC__)
#include <malloc.h> /* _msize, malloc_usable_size */
#elif defined(__FreeBSD__)
#include <malloc_np.h> /* malloc_usable_size */
#endif

#include "velo/macros.h"     /* VELO_THREAD_LOCAL */
#include "velo/task_stdio.h" /* velo_task_memory_note */

struct velo_memory_budget {
    _Atomic int64_t charged;
    int64_t limit;
    atomic_uint refs;
    atomic_bool refused;               /* a charge to this level was refused */
    struct velo_memory_budget *parent; /* a counted reference, or NULL */
};

VELO_MEMORY_BUDGET_HIDDEN VELO_THREAD_LOCAL velo_memory_budget_t
    *tl_velo_memory_budget_thread;

/* The limit of the budget that refused this thread's last charge, 0 for
 * none. */
static VELO_THREAD_LOCAL int64_t tl_velo_budget_refused;

velo_memory_budget_t *
velo_memory_budget_create(int64_t limit, velo_memory_budget_t *parent)
{
    velo_memory_budget_t *b = malloc(sizeof *b);
    if (b == NULL) {
        return NULL;
    }
    atomic_init(&b->charged, 0);
    b->limit = limit;
    atomic_init(&b->refs, 1);
    atomic_init(&b->refused, false);
    b->parent = velo_memory_budget_retain(parent);
    return b;
}

velo_memory_budget_t *
velo_memory_budget_retain(velo_memory_budget_t *budget)
{
    if (budget != NULL) {
        atomic_fetch_add_explicit(&budget->refs, 1, memory_order_relaxed);
    }
    return budget;
}

void
velo_memory_budget_release(velo_memory_budget_t *budget)
{
    /* A chain unwinds as a loop: each record held its parent's reference. */
    while (budget != NULL && atomic_fetch_sub_explicit(
                                 &budget->refs, 1, memory_order_acq_rel) == 1) {
        velo_memory_budget_t *parent = budget->parent;
        free(budget);
        budget = parent;
    }
}

bool
velo_memory_budget_charge(velo_memory_budget_t *budget, int64_t bytes)
{
    /* The note describes only the last charge, so a refusal no OOM arm read
     * cannot relabel a later, real out-of-memory. */
    tl_velo_budget_refused = 0;
    for (velo_memory_budget_t *r = budget; r != NULL; r = r->parent) {
        int64_t now = atomic_fetch_add_explicit(&r->charged, bytes,
                                                memory_order_relaxed) +
                      bytes;
        if (now > r->limit) {
            /* Undo this level and the ones below it. */
            for (velo_memory_budget_t *u = budget;; u = u->parent) {
                atomic_fetch_sub_explicit(&u->charged, bytes,
                                          memory_order_relaxed);
                if (u == r) {
                    break;
                }
            }
            tl_velo_budget_refused = r->limit;
            atomic_store_explicit(&r->refused, true, memory_order_relaxed);
            return false;
        }
    }
    if (budget != NULL) {
        velo_task_memory_note(budget, bytes);
    }
    return true;
}

void
velo_memory_budget_credit(velo_memory_budget_t *budget, int64_t bytes)
{
    for (velo_memory_budget_t *r = budget; r != NULL; r = r->parent) {
        atomic_fetch_sub_explicit(&r->charged, bytes, memory_order_relaxed);
    }
    if (budget != NULL) {
        velo_task_memory_note(budget, -bytes);
    }
}

bool
velo_memory_budget_related(const velo_memory_budget_t *a,
                           const velo_memory_budget_t *b)
{
    if (a == NULL || b == NULL) {
        return false;
    }
    for (const velo_memory_budget_t *r = a; r != NULL; r = r->parent) {
        if (r == b) {
            return true;
        }
    }
    for (const velo_memory_budget_t *r = b; r != NULL; r = r->parent) {
        if (r == a) {
            return true;
        }
    }
    return false;
}

int64_t
velo_memory_budget_charged(const velo_memory_budget_t *budget)
{
    return atomic_load_explicit(&budget->charged, memory_order_relaxed);
}

bool
velo_memory_budget_refused_take(int64_t *limit)
{
    if (tl_velo_budget_refused == 0) {
        return false;
    }
    *limit = tl_velo_budget_refused;
    tl_velo_budget_refused = 0;
    return true;
}

bool
velo_memory_budget_was_refused(const velo_memory_budget_t *budget)
{
    return atomic_load_explicit(&budget->refused, memory_order_relaxed);
}

velo_memory_budget_t *
velo_memory_budget_thread(void)
{
    return tl_velo_memory_budget_thread;
}

velo_memory_budget_t *
velo_memory_budget_thread_swap(velo_memory_budget_t *budget)
{
    velo_memory_budget_t *old = tl_velo_memory_budget_thread;
    tl_velo_memory_budget_thread = budget;
    return old;
}

/* The bytes the allocator holds for @p ptr, the same at the charge and at
 * the credit, so the two always match; 0 where the platform cannot say (the
 * charge is then the requested size and nothing is credited back). */
static size_t
block_size(void *ptr)
{
#if defined(__APPLE__)
    return malloc_size(ptr);
#elif defined(_WIN32)
    return _msize(ptr);
#elif defined(__linux__) || defined(__GLIBC__) || defined(__FreeBSD__)
    return malloc_usable_size(ptr);
#else
    (void)ptr;
    return 0;
#endif
}

/* Charge @p p's block past the @p size already charged: the allocator's
 * rounding, a few bytes, charged even past the limit (the block exists), so
 * the free's credit of the whole block matches. */
static void
charge_rounding(velo_memory_budget_t *b, void *p, size_t size)
{
    size_t got = block_size(p);
    if (got > size) {
        velo_memory_budget_credit(b, -(int64_t)(got - size));
    }
}

/* Charge the requested @p size first, so a request past the room left is
 * refused before anything is allocated, then settle the charge to the block
 * the allocator handed out. */
void *
velo_memory_budget_malloc_(size_t size, bool zero)
{
    velo_memory_budget_t *b = tl_velo_memory_budget_thread;
    if (size > (size_t)INT64_MAX ||
        !velo_memory_budget_charge(b, (int64_t)size)) {
        return NULL;
    }
    void *p = zero ? calloc(1, size) : malloc(size);
    if (p == NULL) {
        velo_memory_budget_credit(b, (int64_t)size);
        return NULL;
    }
    charge_rounding(b, p, size);
    return p;
}

void *
velo_memory_budget_realloc_(void *ptr, size_t size)
{
    if (ptr == NULL) {
        return velo_memory_budget_malloc_(size, false);
    }
    velo_memory_budget_t *b = tl_velo_memory_budget_thread;
    size_t old = block_size(ptr);
    /* The old block stays charged until the move is done: a growing realloc
     * may hold both at once. */
    if (size > (size_t)INT64_MAX ||
        !velo_memory_budget_charge(b, (int64_t)size)) {
        return NULL;
    }
    void *p = realloc(ptr, size);
    if (p == NULL) {
        velo_memory_budget_credit(b, (int64_t)size);
        return NULL;
    }
    velo_memory_budget_credit(b, (int64_t)old);
    charge_rounding(b, p, size);
    return p;
}

void
velo_memory_budget_free_(void *ptr)
{
    velo_memory_budget_credit(tl_velo_memory_budget_thread,
                              (int64_t)block_size(ptr));
    free(ptr);
}
