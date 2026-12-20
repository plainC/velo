/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file arena.h
 * @brief Per-scheduler scratch bump allocator (backlog #1).
 *
 * A @ref velo_arena_t is a chain of malloc'd chunks bump-allocated from a
 * moving cursor. It is the share-nothing companion to the scheduler: each
 * scheduler owns one (`velo_scheduler_arena()` reaches the calling thread's),
 * so the hot path needs **no locking**.
 *
 * Lifetime contract (load-bearing — read before using):
 * - **Single owner.** Only the owning scheduler's thread may allocate from its
 *   arena. Never share an arena across threads.
 * - **No escape.** Memory returned by the arena is valid only until the next
 *   @ref velo_arena_reset, which the engine runs at the scheduler-coroutine
 *   slice boundary (the quiescent point, after the batch of ready tasks has
 *   yielded back to the scheduler). The single arena is shared by every task
 *   the scheduler runs in that batch, so **never hold an arena pointer across a
 *   yield / return to the scheduler** (the same discipline QSBR readers
 *   follow). Copy anything that must outlive the batch into `malloc`/mailbox
 *   storage.
 *
 * Those two rules are the per-scheduler SCRATCH arena's. The same type also
 * serves as a TASK-OWNED arena (the VM's frame-locals arena, an emitted task's
 * `velo__arena`), which lives with its one task across parks; its mark rule is
 * stated at @ref velo_arena_mark.
 *
 * Because of that contract no deferred reclamation is needed: @ref
 * velo_arena_reset just rewinds the cursors and **keeps** the chunks, so a
 * warmed arena does zero malloc/free in steady state (the whole point); @ref
 * velo_arena_fini frees the chunks when the scheduler is destroyed.
 *
 * Modelled on @ref velo_spsc_queue (struct + inline hot path in the header,
 * lifecycle out of line). The fast path is @ref velo_arena_alloc; for a hot
 * loop with a known total, @ref velo_arena_reserve once then @ref
 * velo_arena_alloc_checkless to bump with no per-allocation capacity check.
 */
#ifndef VELO_ARENA_H
#define VELO_ARENA_H

#include <assert.h> /* velo_arena_alloc_aligned's power-of-two precondition */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/config.h"
#include "velo/types.h" /* velo_arena_t, velo_arena_chunk_t */

/**
 * @brief 1 when this translation unit is compiled under AddressSanitizer
 *        (GCC's @c __SANITIZE_ADDRESS__, MSVC's too, or clang's
 *        @c __has_feature(address_sanitizer)), else 0.
 *
 * Under ASan the arena POISONS what a rewind or reset gives back and
 * UNPOISONS what an allocation hands out, so a read through a pointer the
 * arena has already reclaimed is a reported use-after-poison rather than a
 * silent stale read of still-mapped memory — without it a rewind is a cursor
 * move and no ASan gate can see a missed escape (docs/scoped-pools-design.md
 * §2.1, review finding B6). Per-TU and free of ABI — the poison state lives in
 * ASan's shadow memory — BUT NOT SAFE TO MIX across a reader: every
 * translation unit that ALLOCATES arena memory which instrumented code later
 * READS must itself be built with ASan. An uninstrumented allocator skips the
 * unpoison (its inline fast path compiles it out), so memory a rewind or
 * reset poisoned stays poisoned; that is harmless only while no instrumented
 * code reads it. Otherwise ASan reports a FALSE use-after-poison — e.g. an
 * `@export` library built without ASan, linked into an ASan host and an
 * instrumented velo_core, whose velo_export_arena_reset poisons and whose
 * results the host then reads. Poisoning is GRANULE-precise (ASan's 8-byte
 * shadow granule): the trailing partial granule of a rewound range stays
 * addressable when the bytes after it are.
 */
#if defined(__SANITIZE_ADDRESS__)
#define VELO_ARENA_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define VELO_ARENA_ASAN 1
#endif
#endif
#ifndef VELO_ARENA_ASAN
#define VELO_ARENA_ASAN 0
#endif

#if VELO_ARENA_ASAN
#include <sanitizer/asan_interface.h>
/** @brief Mark @p n bytes at @p p unaddressable (ASan builds only). */
#define VELO_ARENA_POISON(p, n) ASAN_POISON_MEMORY_REGION((p), (n))
/** @brief Mark @p n bytes at @p p addressable again (ASan builds only). */
#define VELO_ARENA_UNPOISON(p, n) ASAN_UNPOISON_MEMORY_REGION((p), (n))
#else
#define VELO_ARENA_POISON(p, n) ((void)(p), (void)(n))
#define VELO_ARENA_UNPOISON(p, n) ((void)(p), (void)(n))
#endif

/**
 * @brief Widest fundamental alignment — a portable stand-in for @c
 *        max_align_t, which MSVC does not declare in C mode. The union's
 *        alignment is the max of its members', i.e. the strictest scalar
 *        alignment, so an arena block fits any scalar the caller may store.
 */
typedef union {
    long long velo_ll;
    long double velo_ld;
    void *velo_p;
} velo_max_align_t;

/** @brief Allocation alignment — covers any scalar type the caller may store.
 */
#define VELO_ARENA_ALIGN (_Alignof(velo_max_align_t))

/**
 * @brief Initialize an arena in place (no allocation; the first chunk is
 * created lazily on first use). NULL-safe.
 * @param chunk_size Default chunk payload; 0 selects @c
 * VELO_CONFIG_ARENA_CHUNK_SIZE.
 */
void velo_arena_init(velo_arena_t *arena, size_t chunk_size);

/** @brief Free every chunk. NULL-safe. Mirrors @ref velo_arena_init. */
void velo_arena_fini(velo_arena_t *arena);

/**
 * @brief Marks @p arena as holding program values: from here its chunk
 *        events charge the running task's Domain memory budget
 *        (velo/memory_budget.h), and an allocation a budget refuses returns
 *        NULL. A per-call region borrowing from it is counted too. For the
 *        arenas of a task's values only, never runtime scratch. NULL-safe.
 */
void velo_arena_set_counted(velo_arena_t *arena);

/**
 * @brief Slow path for @ref velo_arena_alloc_aligned: advance to / grow a chunk
 *        with room for @p size bytes plus alignment padding, align the cursor
 *        to @p align, then bump. Returns NULL on malloc failure. Not called
 *        directly.
 *
 * @param align A power of two; the caller's business to guarantee.
 */
void *velo_arena__grow_aligned(velo_arena_t *arena, size_t size, size_t align);

/**
 * @brief Bump-allocate @p size bytes aligned to @p align, which may EXCEED
 *        @c VELO_ARENA_ALIGN.
 *
 * The over-aligned path (`@align[64]` on a struct — a cache line, an AVX-512
 * vector, a tensor row). It works for any power of two because the padding is
 * computed from the cursor's ADDRESS, not from an offset within the chunk: a
 * chunk's base is only as aligned as malloc made it, and this never depends on
 * that. A fresh chunk for an over-alignment costs one extra `align - 1` bytes
 * of headroom, and nothing when the cursor already sits right.
 *
 * @param align MUST be a power of two (1, 2, 4, …) — asserted in a debug build,
 *              and free in a release one, where a non-power-of-two silently
 *              corrupts the mask rather than failing. Today's callers pass a
 *              constant the front end validated.
 * @return Pointer valid until the next reset, or NULL on allocation failure.
 *         Shares @ref velo_arena_alloc's zero-size hazard.
 */
static inline void *
velo_arena_alloc_aligned(velo_arena_t *arena, size_t size, size_t align)
{
    /* A non-power-of-two would silently corrupt the mask below rather than
     * fail, so state the precondition where a future caller will trip it. Debug
     * only: today's callers pass a front-end-validated constant. */
    assert(align != 0 && (align & (align - 1)) == 0);
    velo_arena_chunk_t *chunk = arena->current;
    if (chunk != NULL) {
        /* Bytes to advance @c cur to the next @p align boundary. */
        size_t pad =
            (size_t)((uintptr_t)0 - (uintptr_t)chunk->cur) & (align - 1);
        if ((size_t)(chunk->end - chunk->cur) >= pad + size) {
            char *ptr = chunk->cur + pad;
            chunk->cur = ptr + size;
            VELO_ARENA_UNPOISON(ptr, size); /* a rewind may have poisoned it */
            return ptr;
        }
    }
    return velo_arena__grow_aligned(arena, size, align);
}

/**
 * @brief Bump-allocate @p size bytes. Grows the chain as needed.
 *
 * The cursor is padded up to @c VELO_ARENA_ALIGN before each allocation, so the
 * returned pointer is always aligned — even if a prior @ref
 * velo_arena_alloc_checkless left the cursor unaligned (the next checked alloc
 * self-corrects). The bump itself is by the raw @p size; the next checked alloc
 * re-aligns.
 *
 * @warning A ZERO-size allocation advances the cursor by nothing, so it is NOT
 *          guaranteed to yield a pointer distinct from the next one — two
 *          consecutive @c velo_arena_alloc(a, 0) calls return the SAME address.
 *          Never lower a value whose IDENTITY matters onto a zero-size
 *          allocation: the two values would silently alias. This bit the C
 *          backend, which emitted a field-less `domain.velo` struct as an empty
 *          (hence zero-sized) C struct — two distinct values became one, and
 *          struct `==` (reference equality) diverged from the interpreters. It
 *          now emits a placeholder member. Give the type a byte.
 *
 * @return Pointer valid until the next reset, or NULL on allocation failure.
 */
static inline void *
velo_arena_alloc(velo_arena_t *arena, size_t size)
{
    /* The default alignment is one argument to the aligned path — ONE copy of
     * the pad-and-bump rule, rather than two that can drift. */
    return velo_arena_alloc_aligned(arena, size, VELO_ARENA_ALIGN);
}

/**
 * @brief @ref velo_arena_alloc_aligned for SENSITIVE bytes (a secret key's):
 *        the arena records the span in the chunk that holds it and zeroes it
 *        with velo_secure_zero (velo/secure_zero.h) wherever it gives those
 *        bytes back: a reset, a rewind past them (only the part past the
 *        mark), @ref velo_arena_fini, and a move by
 *        @ref velo_arena_grow_last, which grows the span with the
 *        allocation. The span travels with its chunk, so an adoption
 *        (@ref velo_arena_adopt) keeps it. Only bytes the arena reclaims are
 *        zeroed: a live span is never touched. A caller growing one copies
 *        into a sensitive allocation of its own when grow_last answers
 *        NULL: an ordinary one would carry no span. The span records are
 *        malloc'd outside any memory budget, one per allocation.
 *        (docs/sodium-design.md section 4, DEC-SODIUM-5.)
 *
 * @return As @ref velo_arena_alloc_aligned; NULL also when the span cannot
 *         be recorded (its bytes then stay allocated and unwritten). A zero
 *         @p size records nothing.
 */
void *velo_arena_alloc_sensitive(velo_arena_t *arena, size_t size,
                                 size_t align);

/**
 * @brief Ensure the current chunk has @p size contiguous bytes available,
 *        growing the chain if necessary. Pair with @ref
 *        velo_arena_alloc_checkless for a per-allocation-check-free hot loop.
 * @return true if the space is reserved; false on allocation failure.
 */
bool velo_arena_reserve(velo_arena_t *arena, size_t size);

/**
 * @brief Bump-allocate exactly @p size bytes with NO capacity check and NO
 *        alignment padding. The caller MUST have guaranteed room via @ref
 *        velo_arena_reserve for the cumulative bytes requested since that
 *        reserve. Because it neither rounds nor pads, @ref
 *        velo_arena_reserve(total) plus repeated checkless allocs whose sizes
 *        sum to @c total compose exactly. Pass @c VELO_ARENA_ALIGN-multiple
 *        sizes for aligned results; a non-multiple leaves the cursor unaligned,
 *        which a subsequent @ref velo_arena_alloc transparently re-aligns (it
 *        never corrupts a later checked allocation). The checkless fast path
 *        the backlog highlights.
 *
 * @warning Shares @ref velo_arena_alloc's zero-size hazard, and more sharply —
 *          it bumps by exactly @p size with no padding, so a zero-size request
 *          leaves the cursor untouched and returns the SAME address as the next
 *          allocation. Never lower a value whose IDENTITY matters onto one.
 */
static inline void *
velo_arena_alloc_checkless(velo_arena_t *arena, size_t size)
{
    velo_arena_chunk_t *chunk = arena->current;
    void *ptr = chunk->cur;
    chunk->cur += size;
    VELO_ARENA_UNPOISON(ptr, size); /* a rewind may have poisoned it */
    return ptr;
}

/**
 * @brief Grow the allocation @p ptr of @p old_size bytes to @p new_size without
 *        copying it, when the arena can. The first @p old_size bytes keep
 *        their contents.
 *
 * Succeeds in two shapes, neither of which leaves a dead copy in the arena:
 * - @p ptr ends at its chunk's cursor and the chunk has room: the cursor
 *   advances and the same pointer comes back. The current chunk answers in
 *   O(1).
 * - @p ptr is the ONLY allocation of a chunk made for a request of at least
 *   @c chunk_size, and the chunk has no room: its payload, a block of its own,
 *   is realloc'd to fit. A list body past @c chunk_size is normally this, so
 *   it does not have to be the arena's newest allocation.
 *
 * Only an allocation of at least @c chunk_size bytes is looked for outside the
 * current chunk (the walk of the chain then pays for itself in copying saved).
 * A move keeps every mark valid: a mark is an offset into a chunk that stays
 * put.
 *
 * @warning The second shape FREES the old block: the returned pointer replaces
 *          @p ptr and every other pointer into the allocation dangles. Call it
 *          only where nothing keeps such a pointer across the call, and only
 *          for an allocation at the default alignment (a move keeps no more
 *          than malloc's). The growth is an allocation in every other respect:
 *          it counts against a @ref velo_arena_reserve, and a mark taken after
 *          @p ptr was allocated must not be rewound to with the growth still
 *          in use (the bytes may be discarded, as a grown copy would be).
 *
 * @param ptr May be NULL, or memory this arena never handed out: the answer is
 *            then NULL.
 * @param old_size The size @p ptr was allocated with.
 * @param new_size Must be at least @p old_size.
 * @return The grown allocation, or NULL with @p ptr untouched: allocate and
 *         copy instead.
 */
void *velo_arena_grow_last(velo_arena_t *arena, void *ptr, size_t old_size,
                           size_t new_size);

/**
 * @brief Open a TAIL: @p tail .. @p limit, the unused end of an allocation
 *        this arena handed out, may be taken in order by
 *        @ref velo_arena_tail_take. @p limit is a byte INSIDE the allocation.
 *        Up to @ref VELO_CONFIG_APPEND_TAILS tails stay open, one per
 *        buffer; opening one more closes the least recently opened or taken
 *        from.
 *
 * The tail is how a run of appends shares a buffer: taking from it hands out
 * bytes no reader has been given, and moves nothing, so every pointer into
 * the allocation stays valid and every byte already published stays as it
 * is. Unlike @ref velo_arena_grow_last it does not need the allocation to be
 * the arena's newest: other allocations may land between two takes.
 *
 * A rewind or reset that reclaims the allocation closes the tail, as
 * @ref velo_arena_tail_close does.
 */
void velo_arena_tail_open(velo_arena_t *arena, char *tail, char *limit);

/**
 * @brief Take @p n bytes from the open tail starting exactly at @p tail,
 *        when it holds that many; it becomes the most recently used.
 *        O(@ref VELO_CONFIG_APPEND_TAILS).
 * @return The writable bytes (@p tail itself), or NULL with nothing taken.
 */
char *velo_arena_tail_take(velo_arena_t *arena, const char *tail, size_t n);

/** Whether one of @p arena's own open tails starts exactly at @p tail,
 *  whatever room it has (an arena its tail chain links is not asked). */
bool velo_arena_tail_at(const velo_arena_t *arena, const char *tail);

/**
 * @brief Close every open tail of @p arena and of every arena its tail chain
 *        links: no byte past a closed tail's start is written again. Call it
 *        before publishing a pointer into the arena, or into one it links,
 *        to C or another task. NULL-safe.
 */
void velo_arena_tail_close(velo_arena_t *arena);

/**
 * @brief Close the open tail starting exactly at @p tail, in @p arena or an
 *        arena its tail chain links; every other tail stays open. Call it
 *        before handing C a pointer to a value ending at @p tail. NULL-safe.
 */
void velo_arena_tail_close_at(velo_arena_t *arena, const char *tail);

/**
 * @brief Link @p peer into @p arena's tail chain, so a tail query or close
 *        on @p arena reaches @p peer's open tails too: a task's long-lived
 *        arena, whose strings the task hands out through its scratch
 *        arena's closes. A per-call region links itself the same way at
 *        its first allocation (arena.c region_open), and velo_arena_adopt
 *        unlinks it.
 */
void velo_arena_tail_link(velo_arena_t *arena, velo_arena_t *peer);

/**
 * @brief Rewind the arena to empty: every chunk's cursor returns to its start
 *        and @c current returns to @c first. Chunks are KEPT (reused), so this
 *        does no malloc/free. Run at the per-slice quiescent boundary.
 *        Under ASan (@ref VELO_ARENA_ASAN) everything it reclaims is
 *        poisoned until handed out again. NULL-safe.
 */
void velo_arena_reset(velo_arena_t *arena);

/** @brief The first chunk payload of a per-call region
 *         (@ref velo_arena_borrow_spare); each fresh chunk after it doubles,
 *         up to the lender's chunk size. */
#define VELO_ARENA_REGION_CHUNK_SIZE 1024

/**
 * @brief Bring @p region up empty as a per-call region of @p from: a chunk it
 *        needs is taken from @p from's SPARE chunks (the empty ones after
 *        its current chunk) before a fresh one is made, so the chunks the
 *        caller's rewinds keep are reused, and fresh chunks start small. It
 *        first fills the chunk behind @p from's current one, as that chunk is
 *        now (it precedes every mark the call takes). The region's chunks go
 *        to @p from with @ref velo_arena_adopt, which must follow before
 *        @p from is reset, rewound below its current position, or freed.
 *        Both arenas must be non-NULL. No allocation.
 *
 *        The region is OPENED LAZILY: until its first allocation its
 *        @c chunk_size is 0 and it is not in @p from's tail chain, so a call
 *        that stores nothing long-lived pays a few stores here and a test in
 *        @ref velo_arena_adopt. The first allocation sizes it and links it
 *        (arena.c region_open), before any tail of it can open. The links
 *        take the order of first allocations, which an outer region a
 *        nested call keeps into (a long-lived destination) may break: its
 *        adoption then unlinks it from the middle of the chain.
 */
void velo_arena_borrow_spare(velo_arena_t *region, velo_arena_t *from);

/**
 * @brief Splice every chunk of @p region into @p into right after its current
 *        chunk, and make @p region's current chunk the current one of
 *        @p into; @p region is left empty. What @p region holds then lives
 *        at least as long as an allocation @p into made at this point: a
 *        rewind to a mark taken after keeps it. A rewind to a mark taken
 *        before frees it, except what it put in the chunk behind, which only
 *        a rewind to that chunk or before frees (a leak bounded by that
 *        chunk's room).
 *        The old current chunk's room stays usable (the arena's chunk
 *        behind): @p into fills it until its next rewind, a later region
 *        until a rewind to a mark in it or before it, or a reset. No malloc
 *        or free.
 *        @p region's open tails are closed; @p into's stay open (an append
 *        run in the caller's arena goes on across the call, and a rewind
 *        that reclaims its buffer closes it). Both arenas must be non-NULL.
 *        The out-of-line half is velo_arena__adopt_chunks (not called
 *        directly).
 */
void velo_arena__adopt_chunks(velo_arena_t *into, velo_arena_t *region);
/**
 * @brief Unlink @p region from @p into's tail chain wherever it is in it,
 *        and forget its lender: the out-of-line half of an adoption whose
 *        region is not the chain's head (velo_arena_adopt; not called
 *        directly).
 */
void velo_arena__tail_unlink(velo_arena_t *into, velo_arena_t *region);
static inline void
velo_arena_adopt(velo_arena_t *into, velo_arena_t *region)
{
    if (region->chunk_size == 0) {
        return; /* never opened: it allocated nothing and is in no chain */
    }
    /* a region is adopted by its lender, or after it left the chain */
    assert(region->lender == NULL || region->lender == into);
    if (into->tail_peer == region) {
        into->tail_peer = region->tail_peer; /* the borrow's link */
        region->tail_peer = NULL;
        region->lender = NULL;
    } else if (region->lender == into) {
        /* a region an inner call kept into (its caller's, a long-lived
         * destination) opened after the inner call's own */
        velo_arena__tail_unlink(into, region);
    }
    if (region->first != NULL) {
        velo_arena__adopt_chunks(into, region);
    }
}

/**
 * @brief Capture the arena's current position as a savepoint (no allocation).
 *
 * @ref velo_arena_mark_t (defined in types.h with the other arena structs) is a
 * by-value token; valid only for the arena it came from and only until that
 * arena is @ref velo_arena_reset or @ref velo_arena_fini. The intended use is a
 * **stack-discipline scratch scope inside a single run_fn**: mark on entry to a
 * bounded computation, bump freely, rewind when done — the complement to the
 * scheduler's slice-level @ref velo_arena_reset. Marks must nest (rewind in
 * reverse order of marking). On the per-scheduler SCRATCH arena a mark, like
 * every pointer into that arena, must not straddle a yield / return to the
 * scheduler: the slice-boundary reset and the other tasks of the batch reach
 * it meanwhile.
 *
 * A TASK-OWNED arena (one embedded in a single task's own state — the VM's
 * frame-locals arena, an emitted task's `velo__arena`) is different: a mark
 * into it MAY straddle a park, because a park returns from the task's run_fn
 * with the arena untouched — provided NO OTHER ALLOCATOR can reach that arena
 * while the task is parked. That proviso is the caller's to prove; the one
 * known party that can break it is a generator's CONSUMER, which mints into
 * the arena the generator's step threads while the generator is suspended at
 * a `yield` (docs/scoped-pools-design.md §1.4/§3.2 — a scope
 * containing a `yield` is never marked across it). The scheduler's slice
 * reset never touches a task-owned arena.
 *
 * @return A token to pass to @ref velo_arena_rewind. NULL @p arena yields an
 *         empty mark (rewinding to it empties the arena).
 */
static inline velo_arena_mark_t
velo_arena_mark(const velo_arena_t *arena)
{
    velo_arena_mark_t mark;
    mark.chunk = (arena != NULL) ? arena->current : NULL;
    mark.offset =
        (mark.chunk != NULL) ? (size_t)(mark.chunk->cur - mark.chunk->base) : 0;
    return mark;
}

/**
 * @brief Roll the arena back to @p mark: discard everything allocated since the
 *        mark, keeping the chunks (no malloc/free). Allocations made before the
 *        mark survive. NULL-safe; a mark captured while empty rewinds the whole
 *        arena (equivalent to @ref velo_arena_reset). Under ASan (@ref
 *        VELO_ARENA_ASAN) the discarded range is POISONED, so a later read
 *        through a pointer into it is reported (use-after-poison) until an
 *        allocation hands those bytes out again. The out-of-line half is
 *        velo_arena__rewind (not called directly).
 */
void velo_arena__rewind(velo_arena_t *arena, velo_arena_mark_t mark);
static inline void
velo_arena_rewind(velo_arena_t *arena, velo_arena_mark_t mark)
{
    /* Nothing allocated since the mark: the cursor is where it was, the
     * chunks after it are empty (the bump only moves current forward),
     * the chunk behind, if any, is one only regions fill (the slow path
     * would keep it unchanged), and no open tail to close, so the
     * out-of-line rewind would change nothing. */
    if (arena != NULL && mark.chunk != NULL && arena->current == mark.chunk &&
        mark.chunk->cur == mark.chunk->base + mark.offset &&
        (arena->behind == NULL || arena->behind_for_regions) &&
        arena->tails[0].limit == NULL) {
        return;
    }
    velo_arena__rewind(arena, mark);
}

/** @brief Bytes currently handed out across all chunks (since the last reset).
 */
size_t velo_arena_used(const velo_arena_t *arena);

/** @brief Total usable bytes across all allocated chunks (the high-water mark).
 */
size_t velo_arena_capacity(const velo_arena_t *arena);

#endif /* VELO_ARENA_H */
