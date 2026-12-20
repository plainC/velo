/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file region.c
 * @brief Transferable value region — see region.h for the ownership-transfer
 *        model and the load-bearing lifetime + memory-safety contracts.
 *
 * A region is a @ref velo_arena_t (the bump mechanics) wrapped in a
 * debug-asserted ownership state machine (BUILDING -> SEALED -> ADOPTED). It
 * carries no synchronisation of its own: the transport that hands the region
 * pointer across the boundary (a future / channel) supplies the happens-before,
 * so the region only keeps the memory alive and keeps ownership single. The
 * state field is written only by the current owner's thread — the producer up
 * to detach, the consumer from adopt — so it needs no atomics.
 */
#include "velo/region.h"

#include <assert.h>
#include <stdbool.h>
#include <stdlib.h>

#include "velo/arena.h"
#include "velo/config.h" /* VELO_CONFIG_REGION_CHUNK_SIZE */
#include "velo/types.h"

/* The ownership lifecycle. Advanced only by the current owner's thread, so a
 * plain field: the transport orders the producer's last write (detach) against
 * the consumer's first read (adopt). */
typedef enum {
    VELO_REGION_BUILDING = 0, /* producer allocating the value graph */
    VELO_REGION_SEALED,       /* detached; ready to publish + hand off */
    VELO_REGION_ADOPTED,      /* consumer owns it */
} velo_region_state_t;

struct velo_region {
    velo_arena_t arena;
    velo_region_state_t state;
};

velo_region_t *
velo_region_create(size_t chunk_size)
{
    velo_region_t *region = calloc(1, sizeof *region);
    if (region == NULL) {
        return NULL;
    }
    /* 0 means "the REGION default", not the arena's. velo_arena_init would
     * substitute VELO_CONFIG_ARENA_CHUNK_SIZE (64 KB) — right for the
     * per-scheduler scratch arena it was sized for, and ~256x too big for a
     * region, which holds a single boundary-crossing value and is created once
     * per crossing. Substituting here rather than at each call site keeps the
     * knob in one place and needs no change in the generated C. */
    velo_arena_init(&region->arena, chunk_size != 0
                                        ? chunk_size
                                        : VELO_CONFIG_REGION_CHUNK_SIZE);
    /* A region holds a value crossing a boundary: program data, charged to
     * the budget of the task that builds it. */
    velo_arena_set_counted(&region->arena);
    region->state = VELO_REGION_BUILDING;
    return region;
}

void *
velo_region_alloc(velo_region_t *region, size_t size)
{
    if (region == NULL) {
        return NULL;
    }
    assert(region->state == VELO_REGION_BUILDING &&
           "velo_region_alloc: only the producer allocates, before detach");
    return velo_arena_alloc(&region->arena, size);
}

void *
velo_region_alloc_aligned(velo_region_t *region, size_t size, size_t align)
{
    if (region == NULL) {
        return NULL;
    }
    assert(region->state == VELO_REGION_BUILDING &&
           "velo_region_alloc_aligned: only the producer allocates, before "
           "detach");
    return velo_arena_alloc_aligned(&region->arena, size, align);
}

velo_arena_t *
velo_region_arena(velo_region_t *region)
{
    if (region == NULL) {
        return NULL;
    }
    assert(region->state == VELO_REGION_BUILDING &&
           "velo_region_arena: build INTO the region only before detach");
    return &region->arena;
}

void
velo_region_detach(velo_region_t *region)
{
    if (region == NULL) {
        return;
    }
    assert(region->state == VELO_REGION_BUILDING &&
           "velo_region_detach: detach once, from BUILDING");
    region->state = VELO_REGION_SEALED;
}

void
velo_region_adopt(velo_region_t *region)
{
    if (region == NULL) {
        return;
    }
    assert(region->state == VELO_REGION_SEALED &&
           "velo_region_adopt: adopt a SEALED region (detach must precede the "
           "publish)");
    region->state = VELO_REGION_ADOPTED;
}

void
velo_region_destroy(velo_region_t *region)
{
    if (region == NULL) {
        return;
    }
    /* Freed by the current owner (consumer after adopt, or producer abandoning
     * an unpublished region). velo_arena_fini frees the chunks. */
    velo_arena_fini(&region->arena);
    free(region);
}

void
velo_region_destroy_if_unadopted(velo_region_t *region)
{
    if (region == NULL || region->state == VELO_REGION_ADOPTED) {
        return;
    }
    velo_region_destroy(region);
}

bool
velo_region_contains(const velo_region_t *region, const void *p)
{
    if (region == NULL || p == NULL) {
        return false;
    }
    const char *c = (const char *)p;
    for (const velo_arena_chunk_t *chunk = region->arena.first; chunk != NULL;
         chunk = chunk->next) {
        if (c >= chunk->base && c < chunk->cur) {
            return true;
        }
        if (chunk == region->arena.current) {
            break; /* every chunk past the current one is an empty spare */
        }
    }
    return false;
}

size_t
velo_region_used(const velo_region_t *region)
{
    return region != NULL ? velo_arena_used(&region->arena) : 0;
}

size_t
velo_region_capacity(const velo_region_t *region)
{
    return region != NULL ? velo_arena_capacity(&region->arena) : 0;
}
