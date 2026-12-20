/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file hashmap.h
 * @brief Incremental (chaining) hash map whose resize runs as a Velo coroutine.
 *
 * @ref velo_hashmap_t is a string-keyed open-chaining hash map. Its defining
 * feature is that growing the table never blocks the caller: when the load
 * factor is exceeded the map allocates a larger @c moving table, flips into the
 * resizing state, and hands the rehash off to a background coroutine task that
 * migrates a bounded number of bucket slots per scheduler slice
 * (yield / resume). Lookups transparently consult both tables while a migration
 * is in flight; new writes land directly in the larger table.
 *
 * ### Velo integration
 * - The map is bound to one @ref velo_scheduler_t at creation. Because a
 *   scheduler owns exactly one OS thread, the map (like a task mailbox) is
 *   single-thread / single-scheduler data — it is NOT safe to touch from more
 *   than one scheduler concurrently.
 * - The rehash worker is a concrete task (@ref velo_hashmap_resize_task_t)
 *   embedded directly in the map. It embeds @ref velo_task_header_t as its
 *   first member and is driven by the same scheduler that owns the map, so
 *   inserts and migration steps interleave cooperatively without any locking.
 * - If created with a NULL scheduler the map still works: the resize is then
 *   performed synchronously, in full, at the moment it is triggered.
 *
 * ### Lifetime contract
 * Do NOT call @ref velo_hashmap_destroy while a background resize is still
 * queued on the scheduler — the embedded worker task would be left dangling in
 * the ready queue. Drain the scheduler first (run it until idle), or destroy
 * the map only after its scheduler has stopped. @ref velo_hashmap_is_resizing
 * reports whether a migration is still pending.
 *
 * ### Usage
 * @code
 * velo_hashmap_t *map = velo_hashmap_create(scheduler);
 *
 * // Inserting past the load factor queues a background grow; it does not
 * // block here.
 * velo_hashmap_insert(map, "alpha", payload);
 *
 * // Run the scheduler: the worker drains the migration in steps. (Under the
 * // real engine this happens as a side effect of the scheduler ticking.)
 * velo_scheduler_run(scheduler);
 *
 * // Lookups work before, during, and after a migration.
 * void *v = velo_hashmap_find(map, "alpha");
 *
 * // Destroy only once the scheduler is idle (no resize still queued).
 * velo_hashmap_destroy(map);
 * @endcode
 */
#ifndef VELO_COLLECTIONS_HASHMAP_H
#define VELO_COLLECTIONS_HASHMAP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/types.h"

/* -------------------------------------------------------------------------- */
/*                              TUNING CONSTANTS */
/* -------------------------------------------------------------------------- */

/** @brief Bucket count of a freshly created map. Need not be a power of two;
 *         indexing uses a modulo reduction. */
#ifndef VELO_HASHMAP_INITIAL_CAPACITY
#define VELO_HASHMAP_INITIAL_CAPACITY 8
#endif

/** @brief Load-factor trigger expressed as an integer percentage. A resize
 *         starts once @c live_count * 100 >= @c size * this value. */
#ifndef VELO_HASHMAP_LOAD_PERCENT
#define VELO_HASHMAP_LOAD_PERCENT 75
#endif

/** @brief Multiplier applied to the bucket count on each grow. */
#ifndef VELO_HASHMAP_GROWTH_FACTOR
#define VELO_HASHMAP_GROWTH_FACTOR 2
#endif

/** @brief Default number of old bucket slots the background worker migrates per
 *         scheduler slice before yielding. Tune via
 *         @ref velo_hashmap_set_migrate_budget. */
#ifndef VELO_HASHMAP_DEFAULT_MIGRATE_BUDGET
#define VELO_HASHMAP_DEFAULT_MIGRATE_BUDGET 4
#endif

/** @brief Task discriminator stamped into the embedded resize worker's
 *         @c header.type. */
#define VELO_HASHMAP_RESIZE_TASK_TYPE 0x48 /* 'H' */

/* -------------------------------------------------------------------------- */
/*                                STRUCTURES */
/* -------------------------------------------------------------------------- */

/**
 * @struct velo_hashmap_node_t
 * @brief Single chained entry. Keys are owned (duplicated) by the map; values
 *        are opaque pointers owned by the caller.
 */
typedef struct velo_hashmap_node {
    char *key;   /**< Owned copy of the key, freed with the node. */
    void *value; /**< Caller-owned; the map never frees or dereferences it. */
    struct velo_hashmap_node *next; /**< Next node of the same bucket chain. */
} velo_hashmap_node_t;

/**
 * @struct velo_hashmap_subtable_t
 * @brief One bucket array. A map holds a @c stable table and, only while
 *        resizing, a larger @c moving table that entries migrate into.
 */
typedef struct {
    /** Owned array of @c size chain heads; NULL while unallocated (the
     *  @c moving table outside a resize, after clear, or on allocation
     *  failure). */
    velo_hashmap_node_t **buckets;
    /** Slot count of @c buckets (0 if none). */
    size_t size;
} velo_hashmap_subtable_t;

typedef struct velo_hashmap velo_hashmap_t;

/**
 * @struct velo_hashmap_resize_task_t
 * @brief Background rehash worker embedded in a @ref velo_hashmap_t.
 *
 * Embeds @ref velo_task_header_t as its first member so the scheduler can drive
 * it polymorphically. It is re-initialised (never re-allocated) at the start of
 * each grow and migrates @c buckets_per_slice old slots per scheduler entry
 * until the @c moving table holds every entry.
 */
typedef struct {
    velo_task_header_t header; /* MUST be first member */
    velo_hashmap_t *map;       /* table being rehashed */
    size_t buckets_per_slice;  /* migration budget per scheduler slice */
    uint32_t slices; /* number of slices observed (diagnostics/tests) */
} velo_hashmap_resize_task_t;

/**
 * @struct velo_hashmap
 * @brief Incremental hash map with a background-coroutine rehash.
 */
struct velo_hashmap {
    velo_hashmap_subtable_t stable; /* authoritative table */
    velo_hashmap_subtable_t moving; /* destination table during a resize */

    size_t live_count;      /* number of live entries across both tables */
    size_t migration_index; /* next old bucket slot the worker will migrate */
    size_t migrate_budget;  /* slots migrated per slice when scheduler-driven */
    bool is_resizing;       /* true while a migration is in flight */

    velo_scheduler_t *scheduler; /* drives the resize worker; may be NULL */
    velo_hashmap_resize_task_t resize_task; /* embedded background worker */
};

/* -------------------------------------------------------------------------- */
/*                                 PUBLIC API */
/* -------------------------------------------------------------------------- */

/**
 * @brief Allocates and initialises a map bound to @p scheduler.
 *
 * @param scheduler Scheduler that will run the background resize worker. If
 *                  NULL, resizes are performed synchronously and in full.
 * @return New map (caller owns; release with @ref velo_hashmap_destroy), or
 *         NULL on allocation failure.
 */
velo_hashmap_t *velo_hashmap_create(velo_scheduler_t *scheduler);

/**
 * @brief Releases the map and every entry it owns (including duplicated keys).
 *
 * Does not free caller-owned values. No-op if NULL. The caller must ensure no
 * background resize is still queued on the scheduler (see the lifetime contract
 * in the file header).
 *
 * @param map Map to destroy.
 */
void velo_hashmap_destroy(velo_hashmap_t *map);

/**
 * @brief Inserts or prepends a @p key → @p value association.
 *
 * Crossing the load-factor threshold queues a background grow (or performs a
 * synchronous one when the map has no scheduler). During a migration the new
 * entry is written into the larger table. Note: like the reference design this
 * prepends without de-duplicating, so repeated keys shadow older ones until
 * removed.
 *
 * @param map   Target map. No-op (returns false) if NULL.
 * @param key   NUL-terminated key; duplicated internally. Required.
 * @param value Opaque value pointer (may be NULL).
 * @return true on success, false on invalid argument or allocation failure.
 */
bool velo_hashmap_insert(velo_hashmap_t *map, const char *key, void *value);

/**
 * @brief Looks up @p key, consulting the migration target table first.
 *
 * During a resize the larger table is searched before the stable one, so a
 * key already migrated (or newly written) is found without a second probe.
 *
 * @param map Map to query. Returns NULL if NULL.
 * @param key Key to find. Required.
 * @return The stored value, or NULL if absent. Note a NULL return is
 *         ambiguous when NULL values are stored; use @ref velo_hashmap_count
 *         or avoid NULL values if you must distinguish "absent" from "present
 *         but NULL".
 */
void *velo_hashmap_find(const velo_hashmap_t *map, const char *key);

/**
 * @brief Returns the number of live entries in the map.
 * @param map Map to inspect. Returns 0 if NULL.
 */
size_t velo_hashmap_count(const velo_hashmap_t *map);

/**
 * @brief Reports whether a background migration is still in progress.
 * @param map Map to inspect. Returns false if NULL.
 */
bool velo_hashmap_is_resizing(const velo_hashmap_t *map);

/**
 * @brief Overrides how many old bucket slots the worker migrates per slice.
 *
 * Takes effect on the next grow. A larger budget finishes resizes in fewer
 * slices at the cost of longer individual slices.
 *
 * @param map    Map to configure. No-op if NULL.
 * @param budget Slots per slice; clamped to a minimum of 1.
 */
void velo_hashmap_set_migrate_budget(velo_hashmap_t *map, size_t budget);

#endif /* VELO_COLLECTIONS_HASHMAP_H */
