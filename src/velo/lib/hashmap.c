/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file hashmap.c
 * @brief Incremental hash map with a yield/resume background rehash worker.
 *
 * The map keeps two bucket arrays: a @c stable table that holds the current
 * contents and, only while growing, a larger @c moving table. A grow is split
 * into two cooperating halves:
 *
 *   1. velo_hashmap_insert detects the load-factor breach, allocates the
 *      @c moving table, flips @c is_resizing, and queues the embedded resize
 *      worker on the owning scheduler.
 *   2. velo_hashmap_resize_run (a stackless coroutine) migrates a bounded slice
 *      of old buckets per scheduler entry, yielding between slices, until every
 *      entry lives in @c moving — then it swaps the tables and clears the flag.
 *
 * While resizing, reads consult @c moving then @c stable and new writes go
 * straight into @c moving, so the table stays fully usable throughout. Because
 * the worker and the inserting code share the map's single scheduler thread,
 * their steps interleave cooperatively and need no locking.
 */

#include "velo/collections/hashmap.h"

#include <stdlib.h>
#include <string.h>

#include "velo/scheduler.h"
#include "velo/task.h"

/* User-state resume points for the background worker (see VELO_TASK_STATES_N).
 */
VELO_TASK_STATES_1(HM_RESIZE_STEP);

/* -------------------------------------------------------------------------- */
/*                              INTERNAL HELPERS */
/* -------------------------------------------------------------------------- */

/** FNV-1a over a NUL-terminated key. */
static uint32_t
velo_hashmap_hash(const char *key)
{
    uint32_t hash = 2166136261u;
    while (*key) {
        hash ^= (unsigned char)*key++;
        hash *= 16777619u;
    }
    return hash;
}

/** Allocates a zeroed bucket array of @p size slots. Returns false on OOM. */
static bool
velo_hashmap_subtable_init(velo_hashmap_subtable_t *table, size_t size)
{
    table->buckets =
        (velo_hashmap_node_t **)calloc(size, sizeof(velo_hashmap_node_t *));
    if (!table->buckets) {
        table->size = 0;
        return false;
    }
    table->size = size;
    return true;
}

/** Frees every chained node, the keys they own, and the bucket array. */
static void
velo_hashmap_subtable_clear(velo_hashmap_subtable_t *table)
{
    if (!table->buckets) {
        return;
    }
    for (size_t i = 0; i < table->size; i++) {
        velo_hashmap_node_t *node = table->buckets[i];
        while (node) {
            velo_hashmap_node_t *next = node->next;
            free(node->key);
            free(node);
            node = next;
        }
    }
    free((void *)table->buckets);
    table->buckets = NULL;
    table->size = 0;
}

/** Prepends a fresh node into @p table. Returns false on OOM. */
static bool
velo_hashmap_subtable_insert(velo_hashmap_subtable_t *table, const char *key,
                             void *value)
{
    uint32_t idx = velo_hashmap_hash(key) % table->size;

    velo_hashmap_node_t *node = malloc(sizeof(*node));
    if (!node) {
        return false;
    }
    node->key = strdup(key);
    if (!node->key) {
        free(node);
        return false;
    }
    node->value = value;
    node->next = table->buckets[idx];
    table->buckets[idx] = node;
    return true;
}

/**
 * @brief Migrates up to @p budget old bucket slots from @c stable to @c moving.
 *
 * Advances @c migration_index by at most @p budget, rehashing every chain it
 * passes into the larger table. When the index reaches the end of @c stable it
 * swaps the tables, drops the old bucket array, and clears @c is_resizing.
 *
 * @return true when the migration has completed (tables swapped), false if more
 *         slices remain.
 */
static bool
velo_hashmap_migrate_slots(velo_hashmap_t *map, size_t budget)
{
    size_t end = map->migration_index + budget;
    if (end > map->stable.size) {
        end = map->stable.size;
    }

    for (; map->migration_index < end; map->migration_index++) {
        velo_hashmap_node_t *node = map->stable.buckets[map->migration_index];
        while (node) {
            velo_hashmap_node_t *next = node->next;
            uint32_t idx = velo_hashmap_hash(node->key) % map->moving.size;
            node->next = map->moving.buckets[idx];
            map->moving.buckets[idx] = node;
            node = next;
        }
        map->stable.buckets[map->migration_index] = NULL;
    }

    if (map->migration_index < map->stable.size) {
        return false; /* more slices to go */
    }

    /* Migration complete: promote the moving table and retire the old one. */
    free((void *)map->stable.buckets);
    map->stable = map->moving;
    map->moving.buckets = NULL;
    map->moving.size = 0;
    map->migration_index = 0;
    map->is_resizing = false;
    return true;
}

/* -------------------------------------------------------------------------- */
/*                       BACKGROUND RESIZE COROUTINE */
/* -------------------------------------------------------------------------- */

/**
 * @brief Stackless coroutine that drains the migration one slice per entry.
 *
 * Resumes at HM_RESIZE_STEP every slice (user_state is preserved across the
 * plain yield), migrating @c buckets_per_slice old slots each time, until
 * velo_hashmap_migrate_slots reports completion.
 */
static velo_task_status_t
velo_hashmap_resize_run(velo_task_header_t *self)
{
    velo_hashmap_resize_task_t *task =
        VELO_CONTAINER_OF(self, velo_hashmap_resize_task_t, header);
    velo_hashmap_t *map = NULL;

    VELO_TASK_INFO(0, 1, 0, "hashmap-resize", "Incremental hashmap resize");
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
YIELD:
    /* Deref the concrete task only after the dispatch: an info-query runs this
     * run_fn with a light query header (see velo_task_request_info). */
    map = task->map;
    VELO_TASK_READY_ENTER_1(self, HM_RESIZE_STEP);

HM_RESIZE_STEP_label:
    /* Defensive: nothing to do if the resize was already finalised elsewhere
     * (e.g. a synchronous fallback ran). */
    if (!map->is_resizing) {
        VELO_TASK_SUCCEED(self);
    }

    task->slices++;

    if (!velo_hashmap_migrate_slots(map, task->buckets_per_slice)) {
        /* user_state is still HM_RESIZE_STEP, so a plain yield resumes here. */
        VELO_TASK_YIELD(self);
    }

    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

/**
 * @brief Begins a grow: allocates the larger table and either queues the
 *        background worker or, lacking a scheduler, migrates synchronously.
 *
 * Best-effort: on allocation failure the map simply stays at its current size
 * and keeps accepting inserts into @c stable.
 */
static void
velo_hashmap_begin_resize(velo_hashmap_t *map)
{
    size_t new_size = map->stable.size * VELO_HASHMAP_GROWTH_FACTOR;
    if (!velo_hashmap_subtable_init(&map->moving, new_size)) {
        return; /* OOM: defer the grow, keep using the stable table */
    }

    map->migration_index = 0;
    map->is_resizing = true;

    if (!map->scheduler) {
        /* No scheduler to host the worker: migrate the whole table at once. */
        velo_hashmap_migrate_slots(map, map->stable.size);
        return;
    }

    /* Re-initialise the embedded worker and hand it to the scheduler. The map
     * retains the init reference for the worker's whole lifetime; we never call
     * velo_task_destroy on it (that would free the enclosing map), the final
     * free(map) reclaims it instead. */
    velo_task_header_init(&map->resize_task.header,
                          VELO_HASHMAP_RESIZE_TASK_TYPE,
                          velo_hashmap_resize_run);
    map->resize_task.header.sched_state = VELO_TASK_STATUS_READY;
    map->resize_task.map = map;
    map->resize_task.buckets_per_slice = map->migrate_budget;
    map->resize_task.slices = 0;

    velo_scheduler_queue_task(map->scheduler, &map->resize_task.header);
}

/* -------------------------------------------------------------------------- */
/*                                 PUBLIC API */
/* -------------------------------------------------------------------------- */

velo_hashmap_t *
velo_hashmap_create(velo_scheduler_t *scheduler)
{
    velo_hashmap_t *map = calloc(1, sizeof(*map));
    if (!map) {
        return NULL;
    }

    if (!velo_hashmap_subtable_init(&map->stable,
                                    VELO_HASHMAP_INITIAL_CAPACITY)) {
        free(map);
        return NULL;
    }

    map->migrate_budget = VELO_HASHMAP_DEFAULT_MIGRATE_BUDGET;
    map->scheduler = scheduler;
    /* moving table, counters, and resize_task stay zeroed until the first grow.
     */
    return map;
}

void
velo_hashmap_destroy(velo_hashmap_t *map)
{
    if (!map) {
        return;
    }
    velo_hashmap_subtable_clear(&map->stable);
    velo_hashmap_subtable_clear(&map->moving);
    free(map);
}

bool
velo_hashmap_insert(velo_hashmap_t *map, const char *key, void *value)
{
    if (!map || !key) {
        return false;
    }

    /* Trigger a grow on load-factor breach, but only when not already mid-grow:
     * integer form of live_count / size >= LOAD_PERCENT / 100. */
    if (!map->is_resizing &&
        map->live_count * 100u >=
            map->stable.size * (size_t)VELO_HASHMAP_LOAD_PERCENT) {
        velo_hashmap_begin_resize(map);
    }

    /* New writes land in the larger table while a migration is in flight. */
    velo_hashmap_subtable_t *target =
        map->is_resizing ? &map->moving : &map->stable;

    if (!velo_hashmap_subtable_insert(target, key, value)) {
        return false;
    }
    map->live_count++;
    return true;
}

void *
velo_hashmap_find(const velo_hashmap_t *map, const char *key)
{
    if (!map || !key) {
        return NULL;
    }

    uint32_t hash = velo_hashmap_hash(key);

    /* Consult the migration target first: entries already moved (and any new
     * writes) live there during a resize. */
    if (map->is_resizing) {
        velo_hashmap_node_t *node =
            map->moving.buckets[hash % map->moving.size];
        while (node) {
            if (strcmp(node->key, key) == 0) {
                return node->value;
            }
            node = node->next;
        }
    }

    velo_hashmap_node_t *node = map->stable.buckets[hash % map->stable.size];
    while (node) {
        if (strcmp(node->key, key) == 0) {
            return node->value;
        }
        node = node->next;
    }

    return NULL;
}

size_t
velo_hashmap_count(const velo_hashmap_t *map)
{
    return map ? map->live_count : 0;
}

bool
velo_hashmap_is_resizing(const velo_hashmap_t *map)
{
    return map ? map->is_resizing : false;
}

void
velo_hashmap_set_migrate_budget(velo_hashmap_t *map, size_t budget)
{
    if (!map) {
        return;
    }
    map->migrate_budget = budget < 1 ? 1 : budget;
}
