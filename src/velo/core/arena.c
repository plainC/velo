/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file arena.c
 * @brief Per-scheduler scratch bump allocator: lifecycle + slow paths (see
 *        arena.h). The hot path (velo_arena_alloc / _checkless) is inline in
 * the header; here live init/fini, the grow/reserve slow path, reset, and the
 * stats accessors.
 */
#include "velo/arena.h"

#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/memory_budget.h"
#include "velo/memstats.h"
#include "velo/secure_zero.h"
#include "velo/task_stdio.h" /* velo_task_memory_budget_running */

/* A SENSITIVE span's work, out of line and laid out cold: the hot paths
 * (a rewind's chunk_retreat, a grow's chunk_extend) keep only the NULL test
 * of chunk->sensitive, so an arena with no span pays one branch and no
 * inlined wipe code. */
#if defined(__GNUC__)
#define SPAN_COLD __attribute__((cold, noinline))
#define SPAN_UNLIKELY(c) __builtin_expect((c) != 0, 0)
#elif defined(_MSC_VER)
#define SPAN_COLD __declspec(noinline)
#define SPAN_UNLIKELY(c) (c)
#else
#define SPAN_COLD
#define SPAN_UNLIKELY(c) (c)
#endif

/* The aligned size of the chunk header: a payload in the same block starts past
 * it, on VELO_ARENA_ALIGN (malloc already returns that alignment). */
static size_t
chunk_header_size(void)
{
    size_t hdr = sizeof(velo_arena_chunk_t);
    return (hdr + (VELO_ARENA_ALIGN - 1)) & ~(VELO_ARENA_ALIGN - 1);
}

/* Is @p chunk's payload a block of its own, which velo_arena_grow_last may
 * realloc while the chunk, which marks and the chain name, stays put? */
static bool
chunk_payload_detached(velo_arena_chunk_t *chunk)
{
    return chunk->base != (char *)chunk + chunk_header_size();
}

/* The budget @p arena's chunk events charge now: the running task's, for a
 * counted arena; NULL otherwise. */
static velo_memory_budget_t *
arena_budget(const velo_arena_t *arena)
{
    return arena->counted ? velo_task_memory_budget_running() : NULL;
}

/* Point @p chunk's charge at @p budget: credit its payload to the budget it
 * carries, charge it to @p budget. One compare when they already agree, which
 * is every chunk event outside a budget. False, the chunk unchanged, when
 * @p budget refuses. */
static bool
chunk_retag(velo_arena_chunk_t *chunk, velo_memory_budget_t *budget)
{
    if (chunk->budget == budget) {
        return true;
    }
    int64_t payload = (int64_t)(chunk->end - chunk->base);
    if (!velo_memory_budget_charge(budget, payload)) {
        return false;
    }
    velo_memory_budget_credit(chunk->budget, payload);
    velo_memory_budget_release(chunk->budget);
    chunk->budget = velo_memory_budget_retain(budget);
    return true;
}

/* Allocate a chunk able to bump @p payload bytes, charged to @p budget. An
 * ordinary chunk is one block: a sub-VM or a region makes one per call, so a
 * second malloc there is paid on every call. Only @p detached, a chunk made
 * for a request of at least chunk_size, keeps its payload apart. NULL on
 * malloc failure or a refusal. */
static velo_arena_chunk_t *
chunk_create(size_t payload, bool detached, velo_memory_budget_t *budget)
{
    if (!velo_memory_budget_charge(budget, (int64_t)payload)) {
        return NULL;
    }
    size_t header = chunk_header_size();
    /* The byte past a detached header keeps any other block from starting
     * where chunk_payload_detached looks for an inline payload. */
    velo_arena_chunk_t *chunk = malloc(header + (detached ? 1 : payload));
    if (chunk == NULL) {
        velo_memory_budget_credit(budget, (int64_t)payload);
        return NULL;
    }
    chunk->base = detached ? malloc(payload) : (char *)chunk + header;
    if (chunk->base == NULL) {
        free(chunk);
        velo_memory_budget_credit(budget, (int64_t)payload);
        return NULL;
    }
    chunk->next = NULL;
    chunk->cur = chunk->base;
    chunk->end = chunk->base + payload;
    chunk->budget = velo_memory_budget_retain(budget);
    chunk->sensitive = NULL;
    velo_memstats_arena_chunk((int64_t)payload);
    return chunk;
}

/* Zero the sensitive bytes of @p chunk at or past @p to, which the chunk is
 * giving back: a span past @p to is wiped and dropped, a span across it is
 * wiped from @p to on and keeps its live head. Bytes before @p to are never
 * touched. */
SPAN_COLD static void
spans_wipe_from(velo_arena_chunk_t *chunk, const char *to)
{
    velo_arena_span_t **link = &chunk->sensitive;
    while (*link != NULL) {
        velo_arena_span_t *s = *link;
        if (s->at >= to) {
            velo_secure_zero(s->at, s->len);
            *link = s->next;
            free(s);
            continue;
        }
        if (s->at + s->len > to) {
            velo_secure_zero((char *)to, (size_t)(s->at + s->len - to));
            s->len = (size_t)(to - s->at);
        }
        link = &s->next;
    }
}

/* Grow the sensitive span of @p chunk that is the allocation @p ptr ..
 * @p old_end to end at @p new_end: velo_arena_grow_last extended it. */
SPAN_COLD static void
spans_extend(velo_arena_chunk_t *chunk, const char *ptr, const char *old_end,
             const char *new_end)
{
    for (velo_arena_span_t *s = chunk->sensitive; s != NULL; s = s->next) {
        if (s->at >= ptr && s->at + s->len == old_end) {
            s->len = (size_t)(new_end - s->at);
        }
    }
}

/* Could @p chunk bump @p size bytes at @p align from where its cursor is? */
static bool
chunk_fits(const velo_arena_chunk_t *chunk, size_t size, size_t align)
{
    size_t pad = (size_t)(-(uintptr_t)chunk->cur) & (align - 1);
    size_t room = (size_t)(chunk->end - chunk->cur);
    return room >= pad && room - pad >= size;
}

/* Unlink and return the first of @p lender's spare chunks (the empty ones
 * after its current chunk) that fits @p size bytes at @p align, or NULL. */
static velo_arena_chunk_t *
steal_spare(velo_arena_t *lender, size_t size, size_t align)
{
    velo_arena_chunk_t *prev = lender->current;
    if (prev == NULL) {
        return NULL;
    }
    for (velo_arena_chunk_t *k = prev->next; k != NULL; prev = k, k = k->next) {
        if (chunk_fits(k, size, align)) {
            prev->next = k->next;
            k->next = NULL;
            return k;
        }
    }
    return NULL;
}

/* Give EMPTY @p chunk, whose payload is a block of its own (a chunk made for
 * one large request), a fresh payload of at least @p need bytes in place of
 * one too small, at least doubling it: a large value rebuilt a little larger
 * every pass (a carried str) then reuses one chunk, refitted a logarithmic
 * number of times, instead of leaving a dead one per pass. False, with the
 * chunk unchanged, when it is in use, not detached, or malloc fails. */
static bool
chunk_refit(velo_arena_chunk_t *chunk, size_t need)
{
    if (chunk->cur != chunk->base || !chunk_payload_detached(chunk)) {
        return false;
    }
    assert(chunk->sensitive == NULL); /* an empty chunk holds no span */
    size_t old_payload = (size_t)(chunk->end - chunk->base);
    size_t payload = old_payload <= SIZE_MAX / 2 && 2 * old_payload > need
                         ? 2 * old_payload
                         : need;
    int64_t delta = (int64_t)payload - (int64_t)old_payload;
    if (!velo_memory_budget_charge(chunk->budget, delta)) {
        return false;
    }
    char *fresh = malloc(payload);
    if (fresh == NULL) {
        velo_memory_budget_credit(chunk->budget, delta);
        return false;
    }
    /* the allocator gets its block back fully addressable (ASan builds) */
    VELO_ARENA_UNPOISON(chunk->base, old_payload);
    free(chunk->base);
    velo_memstats_arena_chunk((int64_t)payload - (int64_t)old_payload);
    chunk->base = fresh;
    chunk->cur = fresh;
    chunk->end = fresh + payload;
    return true;
}

/* Open a per-call region velo_arena_borrow_spare left unopened, at its first
 * allocation: small first (a call that keeps a few values takes a small
 * chunk, whose room the caller then uses: velo_arena_adopt makes it
 * current), and linked into its lender's tail chain before any tail of it
 * can open, so the lender's tail queries and closes reach it. */
static void
region_open(velo_arena_t *region)
{
    const velo_arena_t *from = region->lender;
    assert(region->tail_peer == NULL);
    region->chunk_size =
        from->chunk_size != 0 && from->chunk_size < VELO_ARENA_REGION_CHUNK_SIZE
            ? from->chunk_size
            : VELO_ARENA_REGION_CHUNK_SIZE;
    velo_arena_tail_link(region->lender, region);
}

/* The chunk that fits @p size bytes at @p align: the current one; else the
 * chunk behind it (@p allow_behind; not for a reserve, whose checkless bumps
 * go to the current chunk), which stays behind; else the current chunk is
 * moved forward to an already-allocated next chunk where possible, else to
 * one a region steals from its lender's spares, else to a new one of
 * @p fresh_size bytes linked at the tail. Does NOT bump. NULL on allocation
 * failure. Shared by the alloc grow path and velo_arena_reserve. */
static velo_arena_chunk_t *
position_fit(velo_arena_t *arena, size_t size, size_t align, size_t fresh_size,
             bool allow_behind)
{
    if (arena->chunk_size == 0) {
        if (arena->lender != NULL) {
            region_open(arena);
        } else {
            /* never left by velo_arena_init: a zeroed arena gets its default */
            arena->chunk_size = VELO_CONFIG_ARENA_CHUNK_SIZE;
        }
    }
    velo_arena_chunk_t *chunk = arena->current;
    if (chunk != NULL && chunk_fits(chunk, size, align)) {
        return chunk;
    }
    /* A chunk before the current one: what lands there outlives a rewind to
     * a mark taken since (kept, never freed early: every mark into it or
     * before it predates it). A region's is its lender's AT THE BORROW,
     * before every mark the call takes; the lender's own may since have
     * moved past a mark of the call (an adoption inside it). Once a rewind
     * kept it, only a region fills it (behind_for_regions). */
    if (allow_behind && arena->behind != NULL &&
        (arena->lender != NULL || !arena->behind_for_regions) &&
        chunk_fits(arena->behind, size, align)) {
        return arena->behind;
    }
    /* Walk any pre-allocated chunks (kept across reset) before mallocing; a
     * large request refits an empty large chunk too small for it. */
    velo_memory_budget_t *budget = arena_budget(arena);
    if (chunk != NULL) {
        while (chunk->next != NULL) {
            /* A kept chunk is charged to whoever fills it now, so spares from
             * before a budget opened, or from a closed one, are not free. */
            if (!chunk_retag(chunk->next, budget)) {
                return NULL;
            }
            chunk = chunk->next;
            arena->current = chunk;
            if (chunk_fits(chunk, size, align)) {
                return chunk;
            }
            if (fresh_size >= arena->chunk_size &&
                chunk_refit(chunk, fresh_size) &&
                chunk_fits(chunk, size, align)) {
                return chunk;
            }
        }
    }
    velo_arena_chunk_t *fresh = NULL;
    if (arena->lender != NULL) {
        fresh = steal_spare(arena->lender, size, align);
        if (fresh != NULL && !chunk_retag(fresh, budget)) {
            /* Back at the head of the lender's spares, still empty. */
            fresh->next = arena->lender->current->next;
            arena->lender->current->next = fresh;
            return NULL;
        }
    }
    if (fresh == NULL) {
        size_t payload =
            (fresh_size > arena->chunk_size) ? fresh_size : arena->chunk_size;
        fresh = chunk_create(payload, fresh_size >= arena->chunk_size, budget);
        if (fresh == NULL) {
            return NULL;
        }
        if (arena->lender != NULL &&
            arena->chunk_size < arena->lender->chunk_size) {
            arena->chunk_size *= 2; /* a region grows geometrically */
        }
    }
    if (chunk == NULL) {
        arena->first = fresh; /* empty arena: this is the first chunk */
    } else {
        chunk->next = fresh; /* chunk is the chain tail here */
    }
    arena->current = fresh;
    return fresh;
}

/* The memstats high-water sample, taken before a reset, rewind or
 * teardown shrinks the in-use extent. The enabled test comes first so the two
 * chunk-chain walks are never paid when the counters are off. */
static void
memstats_sample(const velo_arena_t *arena)
{
    if (velo_memstats_enabled()) {
        velo_memstats_arena_sample_(velo_arena_used(arena),
                                    velo_arena_capacity(arena));
    }
}

/* The open tails are a prefix of arena->tails, most recently used first. */

static void
tails_close(velo_arena_t *arena)
{
    for (int i = 0; i < VELO_CONFIG_APPEND_TAILS; i++) {
        arena->tails[i].at = NULL;
        arena->tails[i].limit = NULL;
    }
}

/* The slot of the open tail starting exactly at @p tail, or -1. */
static int
tails_find(const velo_arena_t *arena, const char *tail)
{
    for (int i = 0;
         i < VELO_CONFIG_APPEND_TAILS && arena->tails[i].limit != NULL; i++) {
        if (arena->tails[i].at == tail) {
            return i;
        }
    }
    return -1;
}

/* Move slot @p i to the front, the slots before it one back. */
static void
tails_to_front(velo_arena_t *arena, int i)
{
    velo_arena_tail_t moved = arena->tails[i];
    for (; i > 0; i--) {
        arena->tails[i] = arena->tails[i - 1];
    }
    arena->tails[0] = moved;
}

/* Close slot @p i, the open slots after it one forward. */
static void
tails_drop(velo_arena_t *arena, int i)
{
    for (;
         i + 1 < VELO_CONFIG_APPEND_TAILS && arena->tails[i + 1].limit != NULL;
         i++) {
        arena->tails[i] = arena->tails[i + 1];
    }
    arena->tails[i].at = NULL;
    arena->tails[i].limit = NULL;
}

void
velo_arena_init(velo_arena_t *arena, size_t chunk_size)
{
    if (arena == NULL) {
        return;
    }
    arena->current = NULL;
    arena->first = NULL;
    tails_close(arena);
    arena->behind = NULL;
    arena->lender = NULL;
    arena->tail_peer = NULL;
    arena->counted = false;
    arena->behind_for_regions = false;
    arena->chunk_size =
        (chunk_size != 0) ? chunk_size : VELO_CONFIG_ARENA_CHUNK_SIZE;
}

void
velo_arena_set_counted(velo_arena_t *arena)
{
    if (arena != NULL) {
        arena->counted = true;
    }
}

void
velo_arena_fini(velo_arena_t *arena)
{
    if (arena == NULL) {
        return;
    }
    memstats_sample(arena);
    velo_arena_chunk_t *chunk = arena->first;
    while (chunk != NULL) {
        velo_arena_chunk_t *next = chunk->next;
        size_t payload = (size_t)(chunk->end - chunk->base);
        velo_memstats_arena_chunk(-(int64_t)payload);
        velo_memory_budget_credit(chunk->budget, (int64_t)payload);
        velo_memory_budget_release(chunk->budget);
        /* Hand the allocator its block back fully addressable: a rewind may
         * have user-poisoned part of the payload (ASan builds only). */
        VELO_ARENA_UNPOISON(chunk->base, payload);
        spans_wipe_from(chunk, chunk->base);
        if (chunk_payload_detached(chunk)) {
            free(chunk->base);
        }
        free(chunk);
        chunk = next;
    }
    arena->first = NULL;
    arena->current = NULL;
    arena->behind = NULL;
    tails_close(arena);
    arena->tail_peer = NULL;
}

void *
velo_arena__grow_aligned(velo_arena_t *arena, size_t size, size_t align)
{
    /* Reserve room for the request plus worst-case alignment padding. For the
     * DEFAULT alignment a fresh or reset chunk already starts aligned, so the
     * pad is consumed only when reusing a chunk whose cursor a checkless alloc
     * left unaligned. For an OVER-alignment (`@align[64]`) it is load-bearing:
     * a chunk's base is only as aligned as malloc made it, so the padding here
     * is what buys the boundary — computed from the cursor's ADDRESS, never
     * from an offset within the chunk. A fresh chunk's payload already sits on
     * VELO_ARENA_ALIGN (malloc's own guarantee), so at the default alignment
     * it needs no pad: spare bytes would take the next small allocation, and an
     * oversized allocation sharing its chunk cannot grow by moving it
     * (velo_arena_grow_last). */
    size_t fresh_size = align <= VELO_ARENA_ALIGN ? size : size + (align - 1);
    velo_arena_chunk_t *chunk =
        position_fit(arena, size, align, fresh_size, true);
    if (chunk == NULL) {
        return NULL;
    }
    size_t pad = (size_t)(-(uintptr_t)chunk->cur) & (align - 1);
    assert((size_t)(chunk->end - chunk->cur) >= pad + size);
    char *ptr = chunk->cur + pad;
    chunk->cur = ptr + size;
    VELO_ARENA_UNPOISON(ptr, size); /* a rewind may have poisoned it */
    return ptr;
}

/* Are @p p .. @p p + @p size handed-out bytes of @p chunk (NULL-safe)? */
static bool
chunk_holds(const velo_arena_chunk_t *chunk, const char *p, size_t size)
{
    return chunk != NULL && p >= chunk->base && p <= chunk->cur &&
           size <= (size_t)(chunk->cur - p);
}

void *
velo_arena_alloc_sensitive(velo_arena_t *arena, size_t size, size_t align)
{
    char *p = velo_arena_alloc_aligned(arena, size, align);
    if (p == NULL || size == 0) {
        return p;
    }
    /* An allocation lands in the current chunk or the chunk behind it
     * (position_fit). */
    velo_arena_chunk_t *chunk = arena->current;
    if (!chunk_holds(chunk, p, size)) {
        chunk = arena->behind;
    }
    if (!chunk_holds(chunk, p, size)) {
        return NULL; /* unreachable: refuse rather than record it wrong */
    }
    velo_arena_span_t *s = malloc(sizeof *s);
    if (s == NULL) {
        return NULL;
    }
    s->at = p;
    s->len = size;
    s->next = chunk->sensitive;
    chunk->sensitive = s;
    return p;
}

bool
velo_arena_reserve(velo_arena_t *arena, size_t size)
{
    return position_fit(arena, size, 1, size, false) != NULL;
}

/* Extend the allocation at @p ptr, which ends at @p chunk's cursor, to
 * @p new_size bytes. NULL when the chunk has no room. */
static void *
chunk_extend(velo_arena_chunk_t *chunk, char *ptr, size_t old_size,
             size_t new_size)
{
    if ((size_t)(chunk->end - ptr) < new_size) {
        return NULL;
    }
    chunk->cur = ptr + new_size;
    VELO_ARENA_UNPOISON(ptr + old_size, new_size - old_size);
    if (chunk->sensitive != NULL) {
        spans_extend(chunk, ptr, ptr + old_size, ptr + new_size);
    }
    return ptr;
}

/* realloc for a payload holding sensitive spans: a copy, the old block
 * wiped before it is freed (realloc would free it unwiped), the spans moved
 * with it. Only its @p used bytes are live. NULL when malloc fails, with
 * the payload untouched. */
SPAN_COLD static char *
payload_move_wiped(velo_arena_chunk_t *chunk, size_t used, size_t new_size)
{
    char *moved = malloc(new_size);
    if (moved == NULL) {
        return NULL;
    }
    memcpy(moved, chunk->base, used);
    for (velo_arena_span_t *s = chunk->sensitive; s != NULL; s = s->next) {
        s->at = moved + (s->at - chunk->base);
    }
    velo_secure_zero(chunk->base, used);
    free(chunk->base);
    return moved;
}

/* Realloc the payload of @p chunk, whose only allocation is at its base, to
 * hold @p new_size. NULL when its payload shares the chunk's block or realloc
 * fails, with the chunk intact. */
static void *
chunk_move(const velo_arena_t *arena, velo_arena_chunk_t *chunk,
           size_t new_size)
{
    if (!chunk_payload_detached(chunk) ||
        !chunk_retag(chunk, arena_budget(arena))) {
        return NULL;
    }
    size_t old_payload = (size_t)(chunk->end - chunk->base);
    int64_t delta = (int64_t)new_size - (int64_t)old_payload;
    if (!velo_memory_budget_charge(chunk->budget, delta)) {
        return NULL;
    }
    /* realloc may read and free the block: a rewind may have poisoned it. */
    VELO_ARENA_UNPOISON(chunk->base, old_payload);
    size_t used = (size_t)(chunk->cur - chunk->base);
    char *moved = chunk->sensitive == NULL
                      ? realloc(chunk->base, new_size)
                      : payload_move_wiped(chunk, used, new_size);
    if (moved == NULL) {
        velo_memory_budget_credit(chunk->budget, delta);
        return NULL;
    }
    if (chunk->sensitive != NULL) {
        spans_extend(chunk, moved, moved + used, moved + new_size);
    }
    velo_memstats_arena_chunk((int64_t)new_size - (int64_t)old_payload);
    chunk->base = moved;
    chunk->cur = moved + new_size;
    chunk->end = chunk->cur;
    return moved;
}

void *
velo_arena_grow_last(velo_arena_t *arena, void *ptr, size_t old_size,
                     size_t new_size)
{
    if (arena == NULL || ptr == NULL) {
        return NULL;
    }
    char *body = ptr;
    velo_arena_chunk_t *current = arena->current;
    if (current != NULL && body >= current->base &&
        body + old_size == current->cur) {
        void *grown = chunk_extend(current, body, old_size, new_size);
        if (grown != NULL) {
            return grown;
        }
        return body == current->base ? chunk_move(arena, current, new_size)
                                     : NULL;
    }
    if (old_size < arena->chunk_size) {
        return NULL;
    }
    for (velo_arena_chunk_t *chunk = arena->first; chunk != NULL;
         chunk = chunk->next) {
        if (body < chunk->base || body >= chunk->end ||
            body + old_size != chunk->cur) {
            continue;
        }
        void *grown = chunk_extend(chunk, body, old_size, new_size);
        if (grown == NULL && body == chunk->base) {
            grown = chunk_move(arena, chunk, new_size);
        }
        return grown;
    }
    return NULL;
}

void
velo_arena_tail_open(velo_arena_t *arena, char *tail, char *limit)
{
    /* the first closed slot, else the least recently used: the last */
    int i = 0;
    while (i < VELO_CONFIG_APPEND_TAILS - 1 && arena->tails[i].limit != NULL) {
        i++;
    }
    tails_to_front(arena, i);
    arena->tails[0].at = tail;
    arena->tails[0].limit = limit;
}

char *
velo_arena_tail_take(velo_arena_t *arena, const char *tail, size_t n)
{
    int i = tails_find(arena, tail);
    if (i < 0 || (size_t)(arena->tails[i].limit - arena->tails[i].at) < n) {
        return NULL;
    }
    if (i > 0) {
        tails_to_front(arena, i); /* a no-op move would stall the next load */
    }
    char *taken = arena->tails[0].at;
    arena->tails[0].at += n;
    return taken;
}

bool
velo_arena_tail_at(const velo_arena_t *arena, const char *tail)
{
    return arena != NULL && tails_find(arena, tail) >= 0;
}

void
velo_arena_tail_close(velo_arena_t *arena)
{
    for (; arena != NULL; arena = arena->tail_peer) {
        tails_close(arena);
    }
}

void
velo_arena_tail_close_at(velo_arena_t *arena, const char *tail)
{
    for (; arena != NULL; arena = arena->tail_peer) {
        int i = tails_find(arena, tail);
        if (i >= 0) {
            tails_drop(arena, i);
        }
    }
}

void
velo_arena_tail_link(velo_arena_t *arena, velo_arena_t *peer)
{
    peer->tail_peer = arena->tail_peer;
    arena->tail_peer = peer;
}

/* The retreat without the sensitive wipe: call only through chunk_retreat or
 * chunk_retreat_sensitive. */
static inline void
chunk_retreat_plain(velo_arena_t *arena, velo_arena_chunk_t *chunk, char *to)
{
    if (chunk->cur > to) {
        VELO_ARENA_POISON(to, (size_t)(chunk->cur - to));
    }
    /* this arena's own tails in the reclaimed bytes: the open slots are
     * packed from slot 0, so no slot 0 means none to look at */
    if (arena->tails[0].limit != NULL) {
        for (int i = VELO_CONFIG_APPEND_TAILS - 1; i >= 0; i--) {
            char *limit = arena->tails[i].limit;
            if (limit != NULL && limit >= to && limit <= chunk->cur) {
                tails_drop(arena, i);
            }
        }
    }
    chunk->cur = to;
}

/* The wipe, then the plain retreat: a span's bytes are wiped before the poison,
 * while they are still live. */
SPAN_COLD static void
chunk_retreat_sensitive(velo_arena_t *arena, velo_arena_chunk_t *chunk,
                        char *to)
{
    spans_wipe_from(chunk, to);
    chunk_retreat_plain(arena, chunk, to);
}

/* Return @p chunk's cursor to @p to, poisoning the bytes it gives back under
 * ASan (see VELO_ARENA_ASAN in arena.h; a no-op otherwise) and closing a tail
 * in them. The ONE place a cursor moves backwards, so reset and rewind cannot
 * disagree about what is poisoned or wiped. The sensitive case is one branch
 * to a cold tail call, so the plain path is meant to set up no frame. */
static void
chunk_retreat(velo_arena_t *arena, velo_arena_chunk_t *chunk, char *to)
{
    if (SPAN_UNLIKELY(chunk->sensitive != NULL)) {
        chunk_retreat_sensitive(arena, chunk, to);
        return;
    }
    chunk_retreat_plain(arena, chunk, to);
}

/* Empty the chunks from @p from through the arena's current chunk, which
 * must not lie before @p from. The walk stops there: every chunk past the
 * current one is an EMPTY SPARE (position_fit moves the current chunk forward
 * only onto an empty one, velo_arena__adopt_chunks splices in before the
 * spares), so a reset or rewind costs the chunks in use, not every spare an
 * earlier, bigger pass left. */
static void
chunks_empty_through_current(velo_arena_t *arena, velo_arena_chunk_t *from)
{
    for (velo_arena_chunk_t *chunk = from; chunk != NULL; chunk = chunk->next) {
        chunk_retreat(arena, chunk, chunk->base);
        if (chunk == arena->current) {
            break;
        }
    }
}

void
velo_arena_reset(velo_arena_t *arena)
{
    if (arena == NULL) {
        return;
    }
    memstats_sample(arena);
    if (arena->first != NULL) {
        chunks_empty_through_current(arena, arena->first);
    }
    arena->current = arena->first;
    arena->behind = NULL;
}

void
velo_arena_borrow_spare(velo_arena_t *region, velo_arena_t *from)
{
    /* every field velo_arena_init sets; chunk_size 0 = not opened yet */
    region->current = NULL;
    region->first = NULL;
    region->chunk_size = 0;
    tails_close(region);
    region->behind = from->behind;
    region->lender = from;
    region->tail_peer = NULL;
    region->counted = from->counted;
    region->behind_for_regions = false;
}

void
velo_arena__tail_unlink(velo_arena_t *into, velo_arena_t *region)
{
    for (velo_arena_t *k = into; k != NULL; k = k->tail_peer) {
        if (k->tail_peer == region) {
            k->tail_peer = region->tail_peer;
            break;
        }
    }
    region->tail_peer = NULL;
    region->lender = NULL;
}

void
velo_arena__adopt_chunks(velo_arena_t *into, velo_arena_t *region)
{
    /* the region's tails only: @p into's own open tails, and a long-lived
     * arena's linked to it, stay open across the call (a rewind that
     * reclaims a tail's buffer closes it, chunk_retreat) */
    tails_close(region);
    /* A region's chunks are all used, its current one last: it takes a chunk
     * only to allocate in it and never rewinds. */
    velo_arena_chunk_t *used = region->current;
    velo_arena_chunk_t *old = into->current;
    if (old == NULL) {
        into->first = region->first;
    } else {
        /* After the old current chunk, so every chunk past the new current
         * one (the arena's own spares) stays empty; the old current chunk's
         * room stays usable as the arena's chunk behind. */
        used->next = old->next;
        old->next = region->first;
        size_t room = (size_t)(old->end - old->cur);
        if (into->behind == NULL ||
            room > (size_t)(into->behind->end - into->behind->cur)) {
            into->behind = old;
            into->behind_for_regions = false;
        }
    }
    into->current = used;
    region->first = NULL;
    region->current = NULL;
    region->lender = NULL;
    region->behind = NULL;
}

void
velo_arena__rewind(velo_arena_t *arena, velo_arena_mark_t mark)
{
    if (arena == NULL) {
        return;
    }
    if (mark.chunk == NULL) {
        /* Marked while empty: nothing predates the mark, so rewind fully. */
        velo_arena_reset(arena);
        return;
    }
    memstats_sample(arena);
    /* Empty every chunk grown/advanced after the mark's chunk, then restore the
     * marked chunk's cursor and make it current again. */
    if (mark.chunk != arena->current) {
        chunks_empty_through_current(arena, mark.chunk->next);
    }
    /* The chunk behind stays when the mark lies past it: every mark into it
     * or before it predates it, so it stays before current. A rewind to such
     * a mark retreats it or empties it (an empty chunk behind is no loss). */
    if (arena->behind != NULL) {
        if (arena->behind == mark.chunk ||
            arena->behind->cur == arena->behind->base) {
            arena->behind = NULL;
        } else {
            arena->behind_for_regions = true;
        }
    }
    chunk_retreat(arena, mark.chunk, mark.chunk->base + mark.offset);
    arena->current = mark.chunk;
}

size_t
velo_arena_used(const velo_arena_t *arena)
{
    if (arena == NULL) {
        return 0;
    }
    size_t used = 0;
    for (const velo_arena_chunk_t *chunk = arena->first; chunk != NULL;
         chunk = chunk->next) {
        used += (size_t)(chunk->cur - chunk->base);
    }
    return used;
}

size_t
velo_arena_capacity(const velo_arena_t *arena)
{
    if (arena == NULL) {
        return 0;
    }
    size_t cap = 0;
    for (const velo_arena_chunk_t *chunk = arena->first; chunk != NULL;
         chunk = chunk->next) {
        cap += (size_t)(chunk->end - chunk->base);
    }
    return cap;
}
