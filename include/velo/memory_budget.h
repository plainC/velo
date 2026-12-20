/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file memory_budget.h
 * @brief A Domain's memory budget: the record a `with Domain(memory=...)`
 *        charges its counted arena chunks to.
 *
 * WHAT IS COUNTED. Only the chunks of an arena marked with
 * @ref velo_arena_set_counted (and the VM's struct pool), at the chunk events:
 * a chunk made, refitted, moved, retagged or freed. Nothing is counted per
 * allocation. See docs/domain-memory-budget-design.md section 4.
 *
 * WHO PAYS. A charge goes to the RUNNING task's current budget
 * (@ref velo_task_memory_budget_running) and to every budget it chains to
 * (`parent`). A chunk records the budget it was charged to, holding a
 * reference, and is credited back to that same budget when it is freed or
 * retagged, whichever task does it.
 *
 * LIFETIME. Reference counted: the nursery that opened the budget holds one,
 * each task whose table points at it one, each charged chunk one, and a child
 * record one on its parent. The last release frees it.
 *
 * THE THREAD BUDGET. A synchronous run outside any task (compile-time
 * evaluation: velo_lang_macro_run) installs a budget for this thread with
 * @ref velo_memory_budget_thread_swap. While one is installed it is the
 * running budget (ahead of the task's own, which it chains to), and the
 * velo_memory_budget_malloc family charges it per allocation as well: the
 * VM's malloc'd values (strings, lists, arrays, ...) that no arena holds.
 * With none installed those wrappers are malloc and free behind one branch.
 */
#ifndef VELO_MEMORY_BUDGET_H
#define VELO_MEMORY_BUDGET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "velo/macros.h" /* VELO_THREAD_LOCAL */

/** The smallest budget a Domain takes, in bytes (0 is unbounded). */
#define VELO_MEMORY_BUDGET_FLOOR ((int64_t)1 << 20)

typedef struct velo_memory_budget velo_memory_budget_t;

/**
 * @brief A budget of @p limit bytes (> 0) inside @p parent (NULL for none),
 *        on which it takes a reference. One reference for the caller.
 * @return NULL on OOM.
 */
velo_memory_budget_t *velo_memory_budget_create(int64_t limit,
                                                velo_memory_budget_t *parent);

/** Takes one more reference; answers @p budget. NULL-safe. */
velo_memory_budget_t *velo_memory_budget_retain(velo_memory_budget_t *budget);

/** Drops one reference; the last frees it. NULL-safe. */
void velo_memory_budget_release(velo_memory_budget_t *budget);

/**
 * @brief Charges @p bytes to @p budget and every budget it chains to.
 * @return true when every level has room (also for a NULL @p budget). On a
 *         refusal nothing stays charged, and the thread notes the refusing
 *         limit for @ref velo_memory_budget_refused_take.
 * Any thread.
 */
bool velo_memory_budget_charge(velo_memory_budget_t *budget, int64_t bytes);

/** Credits @p bytes back to @p budget and every budget it chains to.
 *  NULL-safe. Any thread. */
void velo_memory_budget_credit(velo_memory_budget_t *budget, int64_t bytes);

/** True when @p a and @p b are the same budget or one chains to the other
 *  (a nested block and the block around it). NULL is related to nothing. */
bool velo_memory_budget_related(const velo_memory_budget_t *a,
                                const velo_memory_budget_t *b);

/** The bytes charged to @p budget now (its own and its inner budgets'). */
int64_t velo_memory_budget_charged(const velo_memory_budget_t *budget);

/**
 * @brief True when this thread's last failed allocation was a budget's
 *        refusal, with that budget's limit in @p limit; clears the note.
 *
 * Read only on an allocation's out-of-memory path, which then reports
 * VELO_ERROR_MEMORY_BUDGET instead.
 */
bool velo_memory_budget_refused_take(int64_t *limit);

/** True once a charge to @p budget itself (not to one it chains to) has
 *  been refused. */
bool velo_memory_budget_was_refused(const velo_memory_budget_t *budget);

/**
 * @brief Installs @p budget (borrowed, NULL for none) as this thread's
 *        budget and answers the one it replaces, for the caller to put
 *        back when its run ends.
 *
 * Every allocation the velo_memory_budget_malloc family makes while it is
 * installed must be freed (or reallocated) through this family while the
 * same budget is installed, or not credited at all: a free or realloc under
 * a budget of a block allocated before it was installed, or by another
 * allocator, would credit bytes it never charged.
 */
velo_memory_budget_t *
velo_memory_budget_thread_swap(velo_memory_budget_t *budget);

/** This thread's budget, NULL for none (borrowed). */
velo_memory_budget_t *velo_memory_budget_thread(void);

/* The thread budget's storage, read by the inline wrappers below and
 * nothing else. HIDDEN: the executable exports no thread-local a dlopened
 * library could bind (gate dynamic_exports), so only the runtime archives
 * linked into the executable or app reach it. */
#if defined(__GNUC__) && !defined(_WIN32)
#define VELO_MEMORY_BUDGET_HIDDEN __attribute__((visibility("hidden")))
#else
#define VELO_MEMORY_BUDGET_HIDDEN
#endif
extern VELO_MEMORY_BUDGET_HIDDEN VELO_THREAD_LOCAL velo_memory_budget_t
    *tl_velo_memory_budget_thread;

/** Slow halves of the wrappers below (a thread budget installed). */
void *velo_memory_budget_malloc_(size_t size, bool zero);
void *velo_memory_budget_realloc_(void *ptr, size_t size);
void velo_memory_budget_free_(void *ptr);

/** malloc, charged to the thread budget when one is installed: NULL when
 *  the budget has no room for @p size (nothing is allocated then). */
static inline void *
velo_memory_budget_malloc(size_t size)
{
    if (tl_velo_memory_budget_thread == NULL) {
        return malloc(size);
    }
    return velo_memory_budget_malloc_(size, false);
}

/** calloc, charged as @ref velo_memory_budget_malloc. */
static inline void *
velo_memory_budget_calloc(size_t count, size_t size)
{
    if (tl_velo_memory_budget_thread == NULL) {
        return calloc(count, size);
    }
    if (size != 0 && count > SIZE_MAX / size) {
        return NULL;
    }
    return velo_memory_budget_malloc_(count * size, true);
}

/** realloc, charged as @ref velo_memory_budget_malloc; on a refusal
 *  @p ptr is left as it was. */
static inline void *
velo_memory_budget_realloc(void *ptr, size_t size)
{
    if (tl_velo_memory_budget_thread == NULL) {
        return realloc(ptr, size);
    }
    return velo_memory_budget_realloc_(ptr, size);
}

/** @ref velo_memory_budget_realloc in a growable buffer's grow-callback
 *  shape (a render sink's, velo/lang/render.h): @p ctx and @p oldcap are
 *  unused. */
static inline void *
velo_memory_budget_grow(void *ctx, void *old, size_t oldcap, size_t newcap)
{
    (void)ctx;
    (void)oldcap;
    return velo_memory_budget_realloc(old, newcap);
}

/** free, crediting the thread budget when one is installed. */
static inline void
velo_memory_budget_free(void *ptr)
{
    if (tl_velo_memory_budget_thread == NULL || ptr == NULL) {
        free(ptr);
        return;
    }
    velo_memory_budget_free_(ptr);
}

#endif /* VELO_MEMORY_BUDGET_H */
