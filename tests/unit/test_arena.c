/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_arena.c
 * @brief Unit tests for the per-scheduler scratch bump allocator (arena.h):
 *        alloc/alignment, chunk growth, oversized allocs, reserve+checkless,
 *        reset (rewind-and-keep), used/capacity accounting, NULL-safety, and
 *        (gitea #228 S0) the ASan POISONING of everything a rewind or reset
 *        reclaims — the cases that need an instrumented build are a visible
 *        IGNORE elsewhere and run for real in asan_runtime_tier.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/arena.h"
#include "velo/config.h" /* VELO_CONFIG_APPEND_TAILS */
#include "velo/memory_budget.h"
#include "velo/region.h"
#include "velo/scheduler.h"
#include "velo/task_pipeline.h"
#include "velo/task_stdio.h" /* the running task's budget slot */

#include "unity.h"

/* The poisoning cases' __asan_region_is_poisoned (IWYU: not via arena.h). */
#if VELO_ARENA_ASAN
#include <sanitizer/asan_interface.h>
#endif

/* The forked read-after-rewind case below; never on Windows (no fork). */
#if VELO_ARENA_ASAN && !defined(_WIN32)
#include <sys/wait.h>
#include <unistd.h>
#endif

void
setUp(void)
{
}

void
tearDown(void)
{
}

static bool
is_aligned(const void *ptr)
{
    return ((uintptr_t)ptr % VELO_ARENA_ALIGN) == 0;
}

void
test_alloc_basic_and_aligned(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 4096);

    void *p1 = velo_arena_alloc(&a, 1);
    void *p2 = velo_arena_alloc(&a, 32);
    void *p3 = velo_arena_alloc(&a, 100);
    TEST_ASSERT_NOT_NULL(p1);
    TEST_ASSERT_NOT_NULL(p2);
    TEST_ASSERT_NOT_NULL(p3);
    TEST_ASSERT_TRUE(is_aligned(p1));
    TEST_ASSERT_TRUE(is_aligned(p2));
    TEST_ASSERT_TRUE(is_aligned(p3));
    /* Distinct, non-overlapping, monotonically advancing. */
    TEST_ASSERT_TRUE((char *)p2 > (char *)p1);
    TEST_ASSERT_TRUE((char *)p3 > (char *)p2);

    /* The returned memory is writable and independent. */
    memset(p1, 0xAA, 1);
    memset(p3, 0xBB, 100);
    TEST_ASSERT_EQUAL_HEX8(0xAA, *(unsigned char *)p1);

    velo_arena_fini(&a);
}

/* OVER-alignment: a boundary WIDER than VELO_ARENA_ALIGN, which is what a
 * `@align[64]` struct (a cache line, an AVX-512 vector, a tensor row) needs.
 *
 * The property is not "the arena happens to be 16-aligned and 32 is a multiple
 * of that" — it is that the padding is computed from the cursor's ADDRESS, so
 * it holds no matter where malloc put the chunk or how odd the cursor was left.
 * The odd-sized allocations between the aligned ones are the point: each one
 * leaves the cursor at a hostile offset, and the next aligned request must
 * still land on its boundary. */
void
test_alloc_over_aligned(void)
{
    static const size_t wanted[] = {32, 64, 128, 256};
    velo_arena_t a;
    velo_arena_init(&a, 4096);

    for (size_t i = 0; i < sizeof(wanted) / sizeof(wanted[0]); i++) {
        const size_t align = wanted[i];
        for (int round = 0; round < 8; round++) {
            /* Leave the cursor somewhere awkward first. */
            void *odd = velo_arena_alloc(&a, 1 + (size_t)round * 3);
            TEST_ASSERT_NOT_NULL(odd);
            void *p = velo_arena_alloc_aligned(&a, 48, align);
            TEST_ASSERT_NOT_NULL(p);
            TEST_ASSERT_EQUAL_UINT64(0, (uint64_t)((uintptr_t)p % align));
            /* Usable to its full extent, and not overlapping the odd one. */
            memset(p, 0x5A, 48);
            TEST_ASSERT_TRUE((char *)p >= (char *)odd + 1);
        }
    }
    velo_arena_fini(&a);
}

/* The same, but forced ACROSS the grow path: with chunks this small every
 * request lands in a freshly malloc'd chunk, whose base is only as aligned as
 * malloc made it. A grow path that aligned an OFFSET rather than an address
 * would pass the test above and fail here. */
void
test_over_aligned_across_chunk_growth(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 64); /* smaller than one aligned request */

    for (int i = 0; i < 16; i++) {
        void *p = velo_arena_alloc_aligned(&a, 40, 64);
        TEST_ASSERT_NOT_NULL(p);
        TEST_ASSERT_EQUAL_UINT64(0, (uint64_t)((uintptr_t)p % 64));
        memset(p, 0x3C, 40);
    }
    velo_arena_fini(&a);
}

void
test_growth_spans_chunks(void)
{
    /* Small chunks force the chain to grow across many allocations. */
    velo_arena_t a;
    velo_arena_init(&a, 64);

    for (int i = 0; i < 200; i++) {
        void *p = velo_arena_alloc(&a, 24);
        TEST_ASSERT_NOT_NULL(p);
        TEST_ASSERT_TRUE(is_aligned(p));
        memset(p, i & 0xFF, 24);
    }
    /* Capacity grew well past a single 64-byte chunk; used reflects the allocs
     * (>= 200*24, the bump may round each up to alignment). */
    TEST_ASSERT_GREATER_OR_EQUAL_size_t((size_t)200u * 24u,
                                        velo_arena_used(&a));
    /* Capacity is always at least what's been used, and grew past one chunk. */
    TEST_ASSERT_GREATER_OR_EQUAL_size_t(velo_arena_used(&a),
                                        velo_arena_capacity(&a));
    TEST_ASSERT_GREATER_THAN_size_t(64u, velo_arena_capacity(&a));

    velo_arena_fini(&a);
}

void
test_oversized_allocation(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 64);

    /* Larger than chunk_size: gets its own fitting chunk. */
    void *big = velo_arena_alloc(&a, 4096);
    TEST_ASSERT_NOT_NULL(big);
    TEST_ASSERT_TRUE(is_aligned(big));
    memset(big, 0xCD, 4096);
    TEST_ASSERT_GREATER_OR_EQUAL_size_t(4096u, velo_arena_capacity(&a));

    velo_arena_fini(&a);
}

void
test_reserve_then_checkless(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 4096);

    /* Reserve the cumulative total, then bump with no per-alloc check. */
    TEST_ASSERT_TRUE(velo_arena_reserve(&a, (size_t)10u * 16u));
    void *prev = NULL;
    for (int i = 0; i < 10; i++) {
        void *p = velo_arena_alloc_checkless(&a, 16);
        TEST_ASSERT_NOT_NULL(p);
        if (prev != NULL) {
            /* Exactly 16 apart — contiguous, no rounding. */
            TEST_ASSERT_EQUAL_PTR((char *)prev + 16, p);
        }
        prev = p;
    }
    TEST_ASSERT_EQUAL_size_t((size_t)10u * 16u, velo_arena_used(&a));

    velo_arena_fini(&a);
}

void
test_reset_rewinds_and_keeps(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 4096);

    void *first = velo_arena_alloc(&a, 128);
    velo_arena_alloc(&a, 256);
    TEST_ASSERT_GREATER_THAN_size_t(0u, velo_arena_used(&a));
    size_t cap_before = velo_arena_capacity(&a);

    velo_arena_reset(&a);

    /* Empty again, but the chunk is kept (capacity unchanged — no re-malloc).
     */
    TEST_ASSERT_EQUAL_size_t(0u, velo_arena_used(&a));
    TEST_ASSERT_EQUAL_size_t(cap_before, velo_arena_capacity(&a));

    /* The same address is handed back after reset (reuse, not re-allocation).
     */
    void *again = velo_arena_alloc(&a, 128);
    TEST_ASSERT_EQUAL_PTR(first, again);

    velo_arena_fini(&a);
}

void
test_reset_reuses_multiple_chunks(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 64);

    for (int i = 0; i < 50; i++) {
        TEST_ASSERT_NOT_NULL(velo_arena_alloc(&a, 24));
    }
    size_t cap = velo_arena_capacity(&a);
    velo_arena_reset(&a);
    /* Refill the same volume — should not grow capacity (chunks reused). */
    for (int i = 0; i < 50; i++) {
        TEST_ASSERT_NOT_NULL(velo_arena_alloc(&a, 24));
    }
    TEST_ASSERT_EQUAL_size_t(cap, velo_arena_capacity(&a));

    velo_arena_fini(&a);
}

void
test_mark_rewind_keeps_pre_mark_allocations(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 4096);

    /* A pre-mark allocation survives the rewind. */
    void *kept = velo_arena_alloc(&a, 64);
    TEST_ASSERT_NOT_NULL(kept);
    size_t used_pre = velo_arena_used(&a);
    size_t cap_pre = velo_arena_capacity(&a);

    velo_arena_mark_t mark = velo_arena_mark(&a);

    /* Transient scratch past the mark. */
    void *scratch1 = velo_arena_alloc(&a, 128);
    void *scratch2 = velo_arena_alloc(&a, 256);
    TEST_ASSERT_NOT_NULL(scratch1);
    TEST_ASSERT_NOT_NULL(scratch2);
    TEST_ASSERT_GREATER_THAN_size_t(used_pre, velo_arena_used(&a));

    velo_arena_rewind(&a, mark);

    /* Back to exactly the pre-mark usage; no chunk freed/allocated. */
    TEST_ASSERT_EQUAL_size_t(used_pre, velo_arena_used(&a));
    TEST_ASSERT_EQUAL_size_t(cap_pre, velo_arena_capacity(&a));
    /* The kept allocation is untouched, and the rewound space is handed back.
     */
    void *again = velo_arena_alloc(&a, 128);
    TEST_ASSERT_EQUAL_PTR(scratch1, again);

    velo_arena_fini(&a);
}

void
test_mark_rewind_across_chunk_growth(void)
{
    /* Small chunks so the post-mark scratch is forced into new chunks. */
    velo_arena_t a;
    velo_arena_init(&a, 64);

    void *kept = velo_arena_alloc(&a, 24);
    TEST_ASSERT_NOT_NULL(kept);
    size_t used_pre = velo_arena_used(&a);

    velo_arena_mark_t mark = velo_arena_mark(&a);

    /* Allocate well past the current chunk to grow the chain. */
    for (int i = 0; i < 30; i++) {
        TEST_ASSERT_NOT_NULL(velo_arena_alloc(&a, 24));
    }
    size_t cap_after_growth = velo_arena_capacity(&a);
    TEST_ASSERT_GREATER_THAN_size_t(used_pre, velo_arena_used(&a));

    velo_arena_rewind(&a, mark);

    /* Grown chunks are kept (capacity unchanged) but emptied; used is back to
     * the pre-mark amount even though current moved across chunks. */
    TEST_ASSERT_EQUAL_size_t(used_pre, velo_arena_used(&a));
    TEST_ASSERT_EQUAL_size_t(cap_after_growth, velo_arena_capacity(&a));

    velo_arena_fini(&a);
}

/* Mark every spare chunk (the empty ones after the current chunk) with a
 * sentinel cursor one byte in, which an emptying walk would clear. */
static int
spares_mark(velo_arena_t *a)
{
    int n = 0;
    for (velo_arena_chunk_t *k = a->current->next; k != NULL; k = k->next) {
        TEST_ASSERT_EQUAL_PTR(k->base, k->cur);
        k->cur = k->base + 1;
        n++;
    }
    return n;
}

/* Count the sentinels a reset or rewind cleared, restoring the rest. */
static int
spares_walked(velo_arena_t *a, velo_arena_chunk_t *first_spare)
{
    int walked = 0;
    for (velo_arena_chunk_t *k = first_spare; k != NULL; k = k->next) {
        if (k->cur == k->base) {
            walked++;
        }
        k->cur = k->base;
    }
    return walked;
}

/* A rewind or reset empties the chunks in use and stops at the current one:
 * the spares a bigger earlier pass left are empty already, so walking them
 * made each small scope's rewind cost every spare (a loop of parses went
 * superlinear, gitea #1757). */
void
test_rewind_and_reset_leave_the_spares_alone(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 64);
    for (int i = 0; i < 400; i++) {
        TEST_ASSERT_NOT_NULL(velo_arena_alloc(&a, 24));
    }
    velo_arena_reset(&a);
    (void)velo_arena_alloc(&a, 24);
    velo_arena_mark_t mark = velo_arena_mark(&a);
    for (int i = 0; i < 4; i++) {
        TEST_ASSERT_NOT_NULL(velo_arena_alloc(&a, 24)); /* past the mark's */
    }
    TEST_ASSERT_TRUE(a.current != mark.chunk);
    velo_arena_chunk_t *spare = a.current->next;
    int spares = spares_mark(&a);
    TEST_ASSERT_GREATER_THAN_INT(100, spares);
    velo_arena_rewind(&a, mark);
    TEST_ASSERT_EQUAL_INT(0, spares_walked(&a, spare));
    TEST_ASSERT_EQUAL_PTR(mark.chunk, a.current);
    TEST_ASSERT_EQUAL_size_t(24, velo_arena_used(&a));

    /* the same with the mark's chunk current: nothing past it is touched */
    mark = velo_arena_mark(&a);
    (void)velo_arena_alloc(&a, 8);
    spare = a.current->next;
    (void)spares_mark(&a);
    velo_arena_rewind(&a, mark);
    TEST_ASSERT_EQUAL_INT(0, spares_walked(&a, spare));

    for (int i = 0; i < 4; i++) {
        TEST_ASSERT_NOT_NULL(velo_arena_alloc(&a, 24));
    }
    spare = a.current->next;
    (void)spares_mark(&a);
    velo_arena_reset(&a);
    TEST_ASSERT_EQUAL_INT(0, spares_walked(&a, spare));
    TEST_ASSERT_EQUAL_size_t(0, velo_arena_used(&a));
    TEST_ASSERT_EQUAL_PTR(a.first, a.current);
    velo_arena_fini(&a);
}

/* velo_region_contains stops at the region's current chunk: a chunk past it
 * is an empty spare, so the walk costs the chunks in use (gitea #1774). A
 * sentinel cursor planted in a spare is found only by a walk that goes on. */
void
test_region_contains_stops_at_the_current_chunk(void)
{
    velo_region_t *r = velo_region_create(0);
    velo_arena_t *a = velo_region_arena(r);
    for (int i = 0; i < 200; i++) {
        TEST_ASSERT_NOT_NULL(velo_region_alloc(r, 60000));
    }
    velo_arena_reset(a);
    char *live = velo_region_alloc(r, 16);
    TEST_ASSERT_NOT_NULL(live);
    TEST_ASSERT_TRUE(velo_region_contains(r, live));
    velo_arena_chunk_t *spare = a->current->next;
    TEST_ASSERT_NOT_NULL(spare);
    int spares = spares_mark(a);
    TEST_ASSERT_GREATER_THAN_INT(50, spares);
    TEST_ASSERT_FALSE(velo_region_contains(r, spare->base));
    TEST_ASSERT_TRUE(velo_region_contains(r, live));
    (void)spares_walked(a, spare);
    velo_region_destroy(r);
}

/* An outer region a nested call keeps into (a long-lived destination) may
 * open after the nested call's own: its link then sits above the nested
 * one's, and adopting the nested region first unlinks it from the middle
 * of the lender's chain, leaving the outer one linked. */
void
test_region_adopted_from_the_middle_of_the_chain(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    (void)velo_arena_alloc(&a, 16);
    velo_arena_t outer;
    velo_arena_borrow_spare(&outer, &a);
    velo_arena_t inner;
    velo_arena_borrow_spare(&inner, &a);
    char *ib = velo_arena_alloc(&inner, 16);
    char *ob = velo_arena_alloc(&outer, 16);
    TEST_ASSERT_NOT_NULL(ib);
    TEST_ASSERT_NOT_NULL(ob);
    TEST_ASSERT_EQUAL_PTR(&outer, a.tail_peer);
    TEST_ASSERT_EQUAL_PTR(&inner, outer.tail_peer);
    velo_arena_adopt(&a, &inner);
    TEST_ASSERT_EQUAL_PTR(&outer, a.tail_peer);
    TEST_ASSERT_NULL(outer.tail_peer);
    TEST_ASSERT_NULL(inner.lender);
    TEST_ASSERT_NULL(inner.tail_peer);
    /* the outer region still allocates and keeps what it holds */
    memset(ob, 'o', 16);
    char *ob2 = velo_arena_alloc(&outer, 16);
    TEST_ASSERT_NOT_NULL(ob2);
    velo_arena_tail_close(&a);
    velo_arena_adopt(&a, &outer);
    TEST_ASSERT_NULL(a.tail_peer);
    TEST_ASSERT_EQUAL_CHAR('o', ob[15]);
    velo_arena_fini(&a);
}

/* gitea #1230: a large allocation one byte larger every pass, rewound each
 * pass (a carried str over the chunk size), reuses its one large chunk: the
 * capacity stays bounded instead of keeping a dead chunk per pass. */
void
test_rewind_reuses_a_growing_large_chunk(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 1024);
    TEST_ASSERT_NOT_NULL(velo_arena_alloc(&a, 16));
    velo_arena_mark_t mark = velo_arena_mark(&a);
    for (size_t pass = 0; pass < 200; pass++) {
        char *big = velo_arena_alloc(&a, 4096 + pass);
        TEST_ASSERT_NOT_NULL(big);
        big[4096 + pass - 1] = 'x';
        TEST_ASSERT_LESS_THAN_size_t(4 * 4096 + 2 * 1024,
                                     velo_arena_capacity(&a));
        velo_arena_rewind(&a, mark);
    }
    velo_arena_fini(&a);
}

void
test_mark_while_empty_rewinds_fully(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 4096);

    /* Marked before any allocation (current == NULL): rewinding empties all. */
    velo_arena_mark_t mark = velo_arena_mark(&a);
    velo_arena_alloc(&a, 100);
    velo_arena_alloc(&a, 200);
    TEST_ASSERT_GREATER_THAN_size_t(0u, velo_arena_used(&a));

    velo_arena_rewind(&a, mark);
    TEST_ASSERT_EQUAL_size_t(0u, velo_arena_used(&a));

    velo_arena_fini(&a);
}

void
test_rewind_null_safe(void)
{
    velo_arena_mark_t mark = velo_arena_mark(NULL);
    velo_arena_rewind(NULL, mark); /* must not crash */
    TEST_PASS();
}

void
test_null_safety(void)
{
    /* All lifecycle ops are NULL-safe; stats return 0. */
    velo_arena_init(NULL, 0);
    velo_arena_reset(NULL);
    velo_arena_fini(NULL);
    TEST_ASSERT_EQUAL_size_t(0u, velo_arena_used(NULL));
    TEST_ASSERT_EQUAL_size_t(0u, velo_arena_capacity(NULL));
}

void
test_default_chunk_size(void)
{
    /* chunk_size 0 selects the configured default. */
    velo_arena_t a;
    velo_arena_init(&a, 0);
    void *p = velo_arena_alloc(&a, 8);
    TEST_ASSERT_NOT_NULL(p);
    TEST_ASSERT_GREATER_OR_EQUAL_size_t((size_t)VELO_CONFIG_ARENA_CHUNK_SIZE,
                                        velo_arena_capacity(&a));
    velo_arena_fini(&a);
}

void
test_scheduler_arena_accessor_and_per_slice_reset(void)
{
    /* The per-scheduler seam: velo_scheduler_arena() reaches the attached
     * thread's scratch arena, and the scheduler coroutine rewinds it at each
     * slice boundary. */
    velo_scheduler_reset_ids();
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);

    velo_arena_t *arena = velo_scheduler_arena();
    TEST_ASSERT_NOT_NULL(arena);

    /* Allocate into it; the arena is now non-empty. */
    void *p = velo_arena_alloc(arena, 64);
    TEST_ASSERT_NOT_NULL(p);
    TEST_ASSERT_TRUE(is_aligned(p));
    TEST_ASSERT_GREATER_THAN_size_t(0u, velo_arena_used(arena));

    /* Running one scheduler slice resets the arena at the quiescent boundary.
     */
    velo_scheduler_as_coroutine_run(&sched->header);
    TEST_ASSERT_EQUAL_size_t(0u, velo_arena_used(arena));

    velo_scheduler_destroy(sched);
}

/* ---- ASan poisoning of reclaimed arena memory (gitea #228 S0) ------------
 *
 * Without it a rewind is a cursor move over still-mapped memory, so a read
 * through a pointer the arena already reclaimed is a SILENT stale read even
 * under ASan — and the native half of the scoped-pools ASan corpus could not
 * fail (docs/scoped-pools-design.md, review finding B6). Every size here is a
 * multiple of ASan's 8-byte granule, so the whole range is poisonable (see
 * VELO_ARENA_ASAN on the partial trailing granule). */

#if VELO_ARENA_ASAN
#define ASSERT_POISONED(p, n)                                                  \
    TEST_ASSERT_EQUAL_PTR((const void *)(p),                                   \
                          __asan_region_is_poisoned((void *)(p), (n)))
#define ASSERT_ADDRESSABLE(p, n)                                               \
    TEST_ASSERT_NULL(__asan_region_is_poisoned((void *)(p), (n)))
#endif

void
test_rewind_poisons_the_discarded_range(void)
{
#if VELO_ARENA_ASAN
    velo_arena_t a;
    velo_arena_init(&a, 4096);
    char *kept = velo_arena_alloc(&a, 64);
    velo_arena_mark_t mark = velo_arena_mark(&a);
    char *gone = velo_arena_alloc(&a, 256);
    TEST_ASSERT_NOT_NULL(kept);
    TEST_ASSERT_NOT_NULL(gone);
    ASSERT_ADDRESSABLE(gone, 256);

    velo_arena_rewind(&a, mark);
    ASSERT_POISONED(gone, 256);
    ASSERT_ADDRESSABLE(kept, 64); /* below the mark: untouched */

    /* An allocation hands the bytes out again, exactly as many as it asked. */
    char *again = velo_arena_alloc(&a, 128);
    TEST_ASSERT_EQUAL_PTR(gone, again);
    ASSERT_ADDRESSABLE(again, 128);
    memset(again, 0x5A, 128);
    ASSERT_POISONED(gone + 128, 128); /* the rest stays reclaimed */
    velo_arena_fini(&a);
#else
    TEST_IGNORE_MESSAGE("needs an AddressSanitizer build (asan_runtime_tier)");
#endif
}

void
test_rewind_poisons_across_chunk_growth(void)
{
#if VELO_ARENA_ASAN
    velo_arena_t a;
    velo_arena_init(&a, 64); /* small chunks: the scratch spans several */
    char *kept = velo_arena_alloc(&a, 16);
    velo_arena_mark_t mark = velo_arena_mark(&a);
    char *later[30];
    for (int i = 0; i < 30; i++) {
        later[i] = velo_arena_alloc(&a, 24);
        TEST_ASSERT_NOT_NULL(later[i]);
    }
    velo_arena_rewind(&a, mark);
    ASSERT_ADDRESSABLE(kept, 16);
    for (int i = 0; i < 30; i++) {
        /* 24 bytes = three whole granules, each one reclaimed. */
        ASSERT_POISONED(later[i], 24);
    }
    /* Refill: the allocations walk back into the kept, poisoned chunks
     * through the SLOW path (velo_arena__grow_aligned's chunk advance), whose
     * unpoison only this pins at unit level. */
    for (int i = 0; i < 30; i++) {
        char *p = velo_arena_alloc(&a, 24);
        TEST_ASSERT_NOT_NULL(p);
        ASSERT_ADDRESSABLE(p, 24);
    }
    velo_arena_fini(&a);
#else
    TEST_IGNORE_MESSAGE("needs an AddressSanitizer build (asan_runtime_tier)");
#endif
}

void
test_reset_poisons_and_checkless_unpoisons(void)
{
#if VELO_ARENA_ASAN
    velo_arena_t a;
    velo_arena_init(&a, 4096);
    char *p = velo_arena_alloc(&a, 128);
    TEST_ASSERT_NOT_NULL(p);
    velo_arena_reset(&a);
    ASSERT_POISONED(p, 128);

    /* The reserve + checkless fast path unpoisons what it hands out. */
    TEST_ASSERT_TRUE(velo_arena_reserve(&a, 64));
    char *q = velo_arena_alloc_checkless(&a, 32);
    char *r = velo_arena_alloc_checkless(&a, 32);
    TEST_ASSERT_EQUAL_PTR(p, q);
    ASSERT_ADDRESSABLE(q, 32);
    ASSERT_ADDRESSABLE(r, 32);
    ASSERT_POISONED(r + 32, 64);
    velo_arena_fini(&a);
#else
    TEST_IGNORE_MESSAGE("needs an AddressSanitizer build (asan_runtime_tier)");
#endif
}

/* The END-TO-END form of the pin: a real read through a rewound pointer is
 * REPORTED by ASan (a use-after-poison), not merely flagged in the shadow.
 * Run in a forked child, whose ASan report and nonzero exit the parent
 * observes; POSIX only — the instrumented tier is Linux (sys/wait.h and
 * unistd.h are included at the top under the same condition). */

#if VELO_ARENA_ASAN && !defined(_WIN32)
/* The stale read, out of line ON PURPOSE. Measured (GCC 15, -O0): written
 * inline after `stale[0] = 1`, the load past the rewind carried NO ASan check
 * at all — GCC's sanitizer-check optimisation treated the earlier store's
 * check of the same address as covering it, across the opaque
 * velo_arena_rewind call — so the child exited 0 and this pin read "not
 * reported" for a range that WAS poisoned. A separate, non-inlined function
 * has no dominating check to borrow. (Worth knowing for every ASan pin of a
 * rewind: the access must not be dominated by a check of the same address.) */
__attribute__((noinline)) static int
read_byte(const volatile char *p)
{
    return p[0];
}
#endif

void
test_read_after_rewind_is_reported(void)
{
#if VELO_ARENA_ASAN && !defined(_WIN32)
    int fds[2];
    TEST_ASSERT_EQUAL_INT(0, pipe(fds));
    pid_t pid = fork();
    TEST_ASSERT_TRUE(pid >= 0);
    if (pid == 0) {
        close(fds[0]);
        dup2(fds[1], 2); /* ASan reports on stderr */
        velo_arena_t a;
        velo_arena_init(&a, 4096);
        velo_arena_mark_t mark = velo_arena_mark(&a);
        volatile char *stale = velo_arena_alloc(&a, 64);
        stale[0] = 1;
        velo_arena_rewind(&a, mark);
        int c = read_byte(stale); /* must be reported: ASan exits nonzero */
        _exit(c == 1 ? 0 : 2);    /* reaching here = NOT reported */
    }
    close(fds[1]);
    char buf[8192];
    size_t got = 0;
    for (;;) {
        ssize_t n = read(fds[0], buf + got, sizeof buf - 1 - got);
        if (n <= 0) {
            break;
        }
        got += (size_t)n;
        if (got >= sizeof buf - 1) {
            break;
        }
    }
    buf[got] = '\0';
    close(fds[0]);
    int status = 0;
    TEST_ASSERT_EQUAL_INT(pid, waitpid(pid, &status, 0));
    TEST_ASSERT_FALSE_MESSAGE(
        WIFEXITED(status) && WEXITSTATUS(status) == 0,
        "a read after velo_arena_rewind was NOT reported");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf, "use-after-poison"), buf);
#else
    TEST_IGNORE_MESSAGE("needs a POSIX AddressSanitizer build "
                        "(asan_runtime_tier)");
#endif
}

/* ---- the open tail (gitea #418) ------------------------------------------ */

void
test_tail_takes_in_order(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    char *b = velo_arena_alloc(&a, 16);
    TEST_ASSERT_NULL(velo_arena_tail_take(&a, b, 1)); /* no open tail */
    velo_arena_tail_open(&a, b + 4, b + 15);
    TEST_ASSERT_TRUE(velo_arena_tail_at(&a, b + 4));
    TEST_ASSERT_NULL(velo_arena_tail_take(&a, b + 3, 1));  /* not at the tail */
    TEST_ASSERT_NULL(velo_arena_tail_take(&a, b + 4, 12)); /* over the limit */
    TEST_ASSERT_EQUAL_PTR(b + 4, velo_arena_tail_take(&a, b + 4, 11));
    TEST_ASSERT_FALSE(velo_arena_tail_at(&a, b + 4)); /* one taker per byte */
    TEST_ASSERT_TRUE(velo_arena_tail_at(&a, b + 15));
    TEST_ASSERT_NULL(velo_arena_tail_take(&a, b + 15, 1));
    velo_arena_tail_close(&a);
    TEST_ASSERT_FALSE(velo_arena_tail_at(&a, b + 15));
    velo_arena_tail_close(NULL);
    TEST_ASSERT_FALSE(velo_arena_tail_at(NULL, b));
    velo_arena_fini(&a);
}

void
test_tail_survives_other_allocations(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    char *b = velo_arena_alloc(&a, 16);
    velo_arena_tail_open(&a, b, b + 15);
    TEST_ASSERT_NOT_NULL(velo_arena_alloc(&a, 1024)); /* a new chunk */
    TEST_ASSERT_EQUAL_PTR(b, velo_arena_tail_take(&a, b, 8));
    velo_arena_fini(&a);
}

void
test_tail_closed_by_a_rewind_over_it(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    velo_arena_mark_t m = velo_arena_mark(&a);
    char *b = velo_arena_alloc(&a, 16);
    velo_arena_tail_open(&a, b, b + 16);
    velo_arena_rewind(&a, m);
    TEST_ASSERT_FALSE(velo_arena_tail_at(&a, b));

    (void)velo_arena_alloc(&a, 8);
    m = velo_arena_mark(&a);
    b = velo_arena_alloc(&a, 16);
    velo_arena_tail_open(&a, b + 2, b + 16);
    velo_arena_rewind(&a, m);
    TEST_ASSERT_FALSE(velo_arena_tail_at(&a, b + 2));

    b = velo_arena_alloc(&a, 16);
    velo_arena_tail_open(&a, b, b + 16);
    velo_arena_reset(&a);
    TEST_ASSERT_FALSE(velo_arena_tail_at(&a, b));

    /* A tail with no room, at the very mark: its NUL's byte is reclaimed. */
    (void)velo_arena_alloc(&a, 16);
    m = velo_arena_mark(&a);
    b = velo_arena_alloc(&a, 1);
    velo_arena_tail_open(&a, b, b);
    velo_arena_rewind(&a, m);
    TEST_ASSERT_FALSE(velo_arena_tail_at(&a, b));
    velo_arena_fini(&a);
}

void
test_tail_kept_by_a_rewind_short_of_it(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    char *b = velo_arena_alloc(&a, 16);
    velo_arena_tail_open(&a, b, b + 15);
    velo_arena_mark_t m = velo_arena_mark(&a);
    (void)velo_arena_alloc(&a, 32);
    velo_arena_rewind(&a, m);
    TEST_ASSERT_TRUE(velo_arena_tail_at(&a, b));
    velo_arena_fini(&a);
}

/* gitea #1300: adopting a per-call region closes the region's tail and
 * leaves the adopting arena's open (an append run goes on across the call);
 * a rewind to a mark before the tail's buffer still closes it. */
void
test_tail_kept_by_an_adoption(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    velo_arena_mark_t m = velo_arena_mark(&a);
    char *b = velo_arena_alloc(&a, 16);
    velo_arena_tail_open(&a, b + 4, b + 15);
    velo_arena_t r;
    velo_arena_borrow_spare(&r, &a);
    char *rb = velo_arena_alloc(&r, 16);
    TEST_ASSERT_NOT_NULL(rb);
    velo_arena_tail_open(&r, rb, rb + 15);
    velo_arena_adopt(&a, &r);
    TEST_ASSERT_FALSE(velo_arena_tail_at(&r, rb));
    TEST_ASSERT_TRUE(velo_arena_tail_at(&a, b + 4));
    TEST_ASSERT_EQUAL_PTR(b + 4, velo_arena_tail_take(&a, b + 4, 8));
    velo_arena_rewind(&a, m);
    TEST_ASSERT_FALSE(velo_arena_tail_at(&a, b + 12));
    velo_arena_fini(&a);
}

/* gitea #1407: an arena keeps VELO_CONFIG_APPEND_TAILS tails open, one per
 * buffer, so appends to several accumulators in turn each extend in place;
 * one more evicts the least recently used. Closes and rewinds close only the
 * tails they name or reclaim. */
void
test_tails_interleave_and_evict_the_least_recently_used(void)
{
    enum { N = VELO_CONFIG_APPEND_TAILS };
    velo_arena_t a;
    velo_arena_init(&a, 1024);
    char *b[N + 1];
    for (int i = 0; i <= N; i++) {
        b[i] = velo_arena_alloc(&a, 16);
    }
    for (int i = 0; i < N; i++) {
        velo_arena_tail_open(&a, b[i], b[i] + 15);
    }
    for (int i = 0; i < N; i++) {
        TEST_ASSERT_EQUAL_PTR(b[i], velo_arena_tail_take(&a, b[i], 1));
        b[i]++;
    }
    /* b[0] taken from again: b[1] is the least recently used */
    TEST_ASSERT_EQUAL_PTR(b[0], velo_arena_tail_take(&a, b[0], 1));
    b[0]++;
    velo_arena_tail_open(&a, b[N], b[N] + 15);
    TEST_ASSERT_FALSE(velo_arena_tail_at(&a, b[1]));
    TEST_ASSERT_NULL(velo_arena_tail_take(&a, b[1], 1));
    for (int i = 0; i <= N; i++) {
        TEST_ASSERT_EQUAL_INT(i != 1, velo_arena_tail_at(&a, b[i]));
    }
    velo_arena_tail_close_at(&a, b[2]);
    TEST_ASSERT_FALSE(velo_arena_tail_at(&a, b[2]));
    TEST_ASSERT_TRUE(velo_arena_tail_at(&a, b[0]));
    TEST_ASSERT_TRUE(velo_arena_tail_at(&a, b[N]));

    /* A per-call region's tails close at its adoption, the arena's stay. */
    velo_arena_t r;
    velo_arena_borrow_spare(&r, &a);
    char *rb = velo_arena_alloc(&r, 16);
    TEST_ASSERT_NOT_NULL(rb);
    velo_arena_tail_open(&r, rb, rb + 15);
    velo_arena_adopt(&a, &r);
    TEST_ASSERT_FALSE(velo_arena_tail_at(&r, rb));
    TEST_ASSERT_TRUE(velo_arena_tail_at(&a, b[0]));
    TEST_ASSERT_TRUE(velo_arena_tail_at(&a, b[N]));

    /* A rewind closes the tails over the bytes it reclaims, no other. */
    velo_arena_mark_t m = velo_arena_mark(&a);
    char *late = velo_arena_alloc(&a, 16);
    velo_arena_tail_open(&a, late, late + 15);
    velo_arena_rewind(&a, m);
    TEST_ASSERT_FALSE(velo_arena_tail_at(&a, late));
    TEST_ASSERT_TRUE(velo_arena_tail_at(&a, b[0]));
    TEST_ASSERT_TRUE(velo_arena_tail_at(&a, b[N]));
    TEST_ASSERT_EQUAL_PTR(b[N], velo_arena_tail_take(&a, b[N], 14));

    velo_arena_tail_close(&a);
    for (int i = 0; i <= N; i++) {
        TEST_ASSERT_FALSE(velo_arena_tail_at(&a, b[i]));
    }
    velo_arena_fini(&a);
}

/* ---- velo_arena_grow_last (gitea #502) ----------------------------------- */

void
test_grow_last_extends_in_place(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 1024);
    char *p = velo_arena_alloc(&a, 32);
    memset(p, 0x5A, 32);
    size_t used = velo_arena_used(&a);

    TEST_ASSERT_EQUAL_PTR(p, velo_arena_grow_last(&a, p, 32, 64));
    TEST_ASSERT_EQUAL_size_t(used + 32, velo_arena_used(&a));
    TEST_ASSERT_EACH_EQUAL_HEX8(0x5A, p, 32);

    char *after = velo_arena_alloc(&a, 16);
    TEST_ASSERT_TRUE(after >= p + 64);
    velo_arena_fini(&a);
}

void
test_grow_last_declines_what_it_cannot_prove(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 1024);
    char local[32];
    char *p = velo_arena_alloc(&a, 32);
    char *q = velo_arena_alloc(&a, 32);
    size_t used = velo_arena_used(&a);

    TEST_ASSERT_NULL(velo_arena_grow_last(&a, p, 32, 64)); /* not the last */
    TEST_ASSERT_NULL(velo_arena_grow_last(&a, NULL, 0, 64));
    TEST_ASSERT_NULL(velo_arena_grow_last(&a, local, 32, 64));
    TEST_ASSERT_NULL(velo_arena_grow_last(NULL, q, 32, 64));
    /* The last allocation of a chunk it shares: no room, and it cannot move. */
    TEST_ASSERT_NULL(velo_arena_grow_last(&a, q, 32, 4096));
    TEST_ASSERT_EQUAL_size_t(used, velo_arena_used(&a));
    velo_arena_fini(&a);
}

void
test_oversized_allocation_shares_no_chunk(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    char *big = velo_arena_alloc(&a, 512);
    velo_arena_alloc(&a, 1); /* must not land in spare bytes behind big */
    char *moved = velo_arena_grow_last(&a, big, 512, 1024);
    TEST_ASSERT_NOT_NULL(moved);
    TEST_ASSERT_EQUAL_size_t(1024 + 1, velo_arena_used(&a));
    velo_arena_fini(&a);
}

/* An ordinary chunk is one malloc: a VM dunder call and a region crossing each
 * make one, so a second block is paid per call. Its payload cannot move. */
void
test_ordinary_chunk_is_one_block(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    char *p = velo_arena_alloc(&a, 255);
    char *header = (char *)a.first;
    TEST_ASSERT_TRUE(p > header && p < header + 2 * sizeof(*a.first));
    TEST_ASSERT_NULL(velo_arena_grow_last(&a, p, 255, 4096));
    TEST_ASSERT_EQUAL_size_t(255, velo_arena_used(&a));
    velo_arena_fini(&a);
}

/* An allocation of exactly chunk_size is the first that gets a block of its
 * own, so a body landing on that size still moves. */
void
test_exactly_chunk_size_can_move(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    char *p = velo_arena_alloc(&a, 256);
    memset(p, 0x44, 256);
    velo_arena_alloc(&a, 1);
    char *g = velo_arena_grow_last(&a, p, 256, 4096);
    TEST_ASSERT_NOT_NULL(g);
    TEST_ASSERT_EACH_EQUAL_HEX8(0x44, g, 256);
    velo_arena_fini(&a);
}

void
test_grow_last_moves_a_sole_occupant(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    velo_arena_alloc(&a, 16);
    char *p = velo_arena_alloc(&a, 512);
    memset(p, 0x11, 512);
    size_t cap = velo_arena_capacity(&a);

    char *g = velo_arena_grow_last(&a, p, 512, 8192);
    TEST_ASSERT_NOT_NULL(g);
    TEST_ASSERT_EACH_EQUAL_HEX8(0x11, g, 512);
    memset(g, 0x22, 8192);
    TEST_ASSERT_EQUAL_size_t(cap + 8192 - 512, velo_arena_capacity(&a));

    /* The chain still reaches it, the arena still allocates, and a reset
     * still empties everything. */
    char *after = velo_arena_alloc(&a, 64);
    memset(after, 0x33, 64);
    TEST_ASSERT_EACH_EQUAL_HEX8(0x22, g, 8192);
    velo_arena_reset(&a);
    TEST_ASSERT_EQUAL_size_t(0, velo_arena_used(&a));
    velo_arena_fini(&a);
}

void
test_grow_last_takes_turns_between_two_bodies(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    char *x = velo_arena_alloc(&a, 512);
    char *y = velo_arena_alloc(&a, 512);
    memset(x, 0x44, 512);
    memset(y, 0x55, 512);
    size_t nx = 512;
    size_t ny = 512;
    for (int i = 0; i < 6; i++) {
        x = velo_arena_grow_last(&a, x, nx, nx * 2);
        TEST_ASSERT_NOT_NULL(x); /* not the newest, and not current */
        memset(x + nx, 0x44, nx);
        nx *= 2;
        y = velo_arena_grow_last(&a, y, ny, ny * 2);
        TEST_ASSERT_NOT_NULL(y);
        memset(y + ny, 0x55, ny);
        ny *= 2;
    }
    TEST_ASSERT_EACH_EQUAL_HEX8(0x44, x, nx);
    TEST_ASSERT_EACH_EQUAL_HEX8(0x55, y, ny);
    TEST_ASSERT_EQUAL_size_t(nx + ny, velo_arena_used(&a));
    TEST_ASSERT_EQUAL_size_t(nx + ny, velo_arena_capacity(&a));
    velo_arena_fini(&a);
}

/* A callee's scope marks the chunk it finds current, usually the body's. */
void
test_grow_last_moves_a_chunk_a_finished_scope_marked(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    char *p = velo_arena_alloc(&a, 512);
    memset(p, 0x31, 512);
    velo_arena_mark_t mark = velo_arena_mark(&a);
    velo_arena_alloc(&a, 16);
    velo_arena_rewind(&a, mark);

    char *g = velo_arena_grow_last(&a, p, 512, 1024);
    TEST_ASSERT_NOT_NULL(g);
    TEST_ASSERT_EACH_EQUAL_HEX8(0x31, g, 512);
    TEST_ASSERT_EQUAL_size_t(1024, velo_arena_used(&a));
    velo_arena_fini(&a);
}

/* A live mark at a moved chunk's start: the rewind empties the moved chunk. */
void
test_mark_survives_a_move_of_its_chunk(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    char *first = velo_arena_alloc(&a, 512);
    velo_arena_alloc(&a, 16);
    velo_arena_mark_t empty = velo_arena_mark(&a); /* later chunk, offset 16 */
    (void)first;
    char *p = velo_arena_alloc(&a, 512);
    TEST_ASSERT_NOT_NULL(velo_arena_grow_last(&a, p, 512, 2048));
    velo_arena_rewind(&a, empty);
    TEST_ASSERT_EQUAL_size_t(512 + 16, velo_arena_used(&a));

    velo_arena_reset(&a);
    velo_arena_alloc(&a, 512); /* the first chunk again: sole, full */
    velo_arena_chunk_t *c = a.current;
    velo_arena_rewind(&a, (velo_arena_mark_t){c, 0});
    p = velo_arena_alloc(&a, 512);
    velo_arena_mark_t zero = {c, 0};
    TEST_ASSERT_NOT_NULL(velo_arena_grow_last(&a, p, 512, 4096));
    velo_arena_rewind(&a, zero);
    TEST_ASSERT_EQUAL_size_t(0, velo_arena_used(&a));
    TEST_ASSERT_EQUAL_PTR(c, a.current);
    velo_arena_fini(&a);
}

/* An exact-fit chunk must be reused by the same request, or a rewinding loop
 * mallocs one per iteration. */
void
test_exact_fit_chunk_is_reused_after_a_rewind(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 4096);
    velo_arena_alloc(&a, 16);
    velo_arena_mark_t mark = velo_arena_mark(&a);
    velo_arena_alloc(&a, 100000);
    size_t cap = velo_arena_capacity(&a);
    for (int i = 0; i < 100; i++) {
        velo_arena_rewind(&a, mark);
        velo_arena_alloc(&a, 100000);
    }
    TEST_ASSERT_EQUAL_size_t(cap, velo_arena_capacity(&a));
    for (int i = 0; i < 100; i++) {
        velo_arena_reset(&a);
        velo_arena_alloc(&a, 16);
        velo_arena_alloc(&a, 100000);
    }
    TEST_ASSERT_EQUAL_size_t(cap, velo_arena_capacity(&a));
    velo_arena_fini(&a);
}

void
test_rewind_walks_past_a_moved_chunk(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    char *keep = velo_arena_alloc(&a, 16);
    memset(keep, 0x66, 16);
    velo_arena_mark_t mark = velo_arena_mark(&a);
    char *p = velo_arena_alloc(&a, 512);
    velo_arena_alloc(&a, 1);
    char *g = velo_arena_grow_last(&a, p, 512, 4096);
    TEST_ASSERT_NOT_NULL(g);
    velo_arena_rewind(&a, mark);
    TEST_ASSERT_EQUAL_size_t(16, velo_arena_used(&a));
    TEST_ASSERT_EACH_EQUAL_HEX8(0x66, keep, 16);

    /* The moved chunk is kept and reused, big enough to fit the rebuilt body
     * in place. */
    size_t cap = velo_arena_capacity(&a);
    p = velo_arena_alloc(&a, 512);
    TEST_ASSERT_EQUAL_PTR(p, velo_arena_grow_last(&a, p, 512, 4000));
    TEST_ASSERT_EQUAL_size_t(cap, velo_arena_capacity(&a));
    velo_arena_fini(&a);
}

/* An extension behind a mark is an allocation like any other: the rewind takes
 * the extended bytes back and the older bytes survive. */
void
test_rewind_discards_an_extension_past_the_mark(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 1024);
    char *p = velo_arena_alloc(&a, 64);
    memset(p, 0x77, 64);
    velo_arena_mark_t mark = velo_arena_mark(&a);
    TEST_ASSERT_EQUAL_PTR(p, velo_arena_grow_last(&a, p, 64, 128));
    memset(p + 64, 0x78, 64);
    velo_arena_rewind(&a, mark);
    TEST_ASSERT_EQUAL_size_t(64, velo_arena_used(&a));
    TEST_ASSERT_EACH_EQUAL_HEX8(0x77, p, 64);
#if VELO_ARENA_ASAN
    ASSERT_POISONED(p + 64, 64);
#endif

    /* Growing again hands the poisoned bytes back. */
    TEST_ASSERT_EQUAL_PTR(p, velo_arena_grow_last(&a, p, 64, 128));
#if VELO_ARENA_ASAN
    ASSERT_ADDRESSABLE(p, 128);
#endif
    velo_arena_fini(&a);
}

void
test_grow_last_in_a_region(void)
{
    velo_region_t *r = velo_region_create(0);
    velo_arena_t *a = velo_region_arena(r);
    size_t n = (size_t)VELO_CONFIG_REGION_CHUNK_SIZE * 2;
    char *p = velo_region_alloc(r, n);
    memset(p, 0x12, n);
    char *g = velo_arena_grow_last(a, p, n, n * 4);
    TEST_ASSERT_NOT_NULL(g);
    TEST_ASSERT_EACH_EQUAL_HEX8(0x12, g, n);
    velo_region_destroy(r);
}

/* A region borrowed from an arena with no spare chunk mallocs its own; once
 * adopted, its bytes sit after the arena's current position: a mark taken
 * before the borrow gives them back, one taken after the adoption keeps them
 * (a per-call long-lived region, docs/memory-management-v3-design.md §2.2). */
void
test_adopt_places_the_region_at_the_current_position(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    char *keep = velo_arena_alloc(&a, 16);
    memset(keep, 0x11, 16);
    velo_arena_mark_t before = velo_arena_mark(&a);
    velo_arena_t r;
    velo_arena_borrow_spare(&r, &a);
    TEST_ASSERT_NULL(r.first);
    char *kept = velo_arena_alloc(&r, 32);
    memset(kept, 0x22, 32);
    velo_arena_adopt(&a, &r);
    TEST_ASSERT_NULL(r.first);
    TEST_ASSERT_NULL(r.current);
    TEST_ASSERT_EQUAL_size_t(48, velo_arena_used(&a));
    velo_arena_mark_t after = velo_arena_mark(&a);
    (void)velo_arena_alloc(&a, 8);
    velo_arena_rewind(&a, after);
    TEST_ASSERT_EACH_EQUAL_HEX8(0x22, kept, 32);
    TEST_ASSERT_EQUAL_size_t(48, velo_arena_used(&a));
    velo_arena_rewind(&a, before);
    TEST_ASSERT_EQUAL_size_t(16, velo_arena_used(&a));
    TEST_ASSERT_EACH_EQUAL_HEX8(0x11, keep, 16);
#if VELO_ARENA_ASAN
    TEST_ASSERT_TRUE(__asan_address_is_poisoned(kept));
#endif
    velo_arena_fini(&a);
}

/* The region takes the arena's spare chunks and gives them back, while the
 * arena itself still finds spares of its own: a borrow, allocations on both
 * sides and an adoption per pass of a rewinding loop malloc nothing once the
 * arena is warm. */
void
test_borrow_reuses_the_spare_chunks(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    (void)velo_arena_alloc(&a, 16);
    velo_arena_mark_t pass = velo_arena_mark(&a);
    velo_arena_t r;
    velo_arena_borrow_spare(&r, &a);
    (void)velo_arena_alloc(&r, 64);
    (void)velo_arena_alloc(&a, 250);
    velo_arena_adopt(&a, &r);
    velo_arena_rewind(&a, pass);
    size_t cap = velo_arena_capacity(&a);
    for (int i = 0; i < 1000; i++) {
        velo_arena_borrow_spare(&r, &a);
        char *v = velo_arena_alloc(&r, 64);
        memset(v, 0x33, 64);
        (void)velo_arena_alloc(&a, 8);
        (void)velo_arena_alloc(&a, 250); /* the arena needs a spare too */
        velo_arena_adopt(&a, &r);
        (void)velo_arena_alloc(&a, 8);
        velo_arena_rewind(&a, pass);
    }
    TEST_ASSERT_EQUAL_size_t(cap, velo_arena_capacity(&a));
    velo_arena_fini(&a);
}

/* A region that allocated nothing leaves the arena where it was: its spares
 * go back behind the current chunk, which keeps its room, so a loop of such
 * calls with no rewind at all does not walk the arena chunk by chunk. */
void
test_adopt_of_an_unused_region_keeps_the_current_chunk(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    (void)velo_arena_alloc(&a, 16);
    velo_arena_mark_t m = velo_arena_mark(&a);
    (void)velo_arena_alloc(&a, 512);
    (void)velo_arena_alloc(&a, 200);
    velo_arena_rewind(&a, m);
    velo_arena_chunk_t *cur = a.current;
    size_t cap = velo_arena_capacity(&a);
    for (int i = 0; i < 1000; i++) {
        velo_arena_t r;
        velo_arena_borrow_spare(&r, &a);
        velo_arena_adopt(&a, &r);
        TEST_ASSERT_EQUAL_PTR(cur, a.current);
    }
    TEST_ASSERT_EQUAL_size_t(cap, velo_arena_capacity(&a));
    velo_arena_fini(&a);
}

/* Spares the arena grew while the region was out (the callee's own passes)
 * stay empty and after the new current chunk; an empty arena takes the
 * region whole. Each chunk is freed once by the fini (ASan / LSan see a
 * double free or a leak). */
void
test_adopt_keeps_every_chunk_once(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    (void)velo_arena_alloc(&a, 16);
    velo_arena_t r;
    velo_arena_borrow_spare(&r, &a);
    char *v = velo_arena_alloc(&r, 200);
    memset(v, 0x44, 200);
    (void)velo_arena_alloc(&r, 200);
    velo_arena_mark_t m = velo_arena_mark(&a);
    (void)velo_arena_alloc(&a, 240);
    (void)velo_arena_alloc(&a, 240);
    velo_arena_rewind(&a, m);
    size_t used = velo_arena_used(&a) + velo_arena_used(&r);
    size_t cap = velo_arena_capacity(&a) + velo_arena_capacity(&r);
    velo_arena_adopt(&a, &r);
    TEST_ASSERT_EQUAL_size_t(used, velo_arena_used(&a));
    TEST_ASSERT_EQUAL_size_t(cap, velo_arena_capacity(&a));
    for (velo_arena_chunk_t *k = a.current->next; k != NULL; k = k->next) {
        TEST_ASSERT_TRUE(k->cur == k->base);
    }
    TEST_ASSERT_EACH_EQUAL_HEX8(0x44, v, 200);
    velo_arena_fini(&a);

    velo_arena_t e;
    velo_arena_init(&e, 256);
    velo_arena_borrow_spare(&r, &e);
    v = velo_arena_alloc(&r, 300);
    memset(v, 0x55, 300);
    velo_arena_adopt(&e, &r);
    TEST_ASSERT_EQUAL_size_t(300, velo_arena_used(&e));
    TEST_ASSERT_EACH_EQUAL_HEX8(0x55, v, 300);
    velo_arena_reset(&e);
    TEST_ASSERT_EQUAL_size_t(0, velo_arena_used(&e));
    velo_arena_fini(&e);
}

/* A loop that never rewinds, each pass a call keeping a little: the caller
 * fills the region's chunk once it is current, then the room it left behind,
 * so the arena grows by what is allocated, not by a chunk per call. */
void
test_adopt_without_rewinds_wastes_no_chunk_per_call(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 4096);
    for (int i = 0; i < 1000; i++) {
        velo_arena_t r;
        velo_arena_borrow_spare(&r, &a);
        memset(velo_arena_alloc(&r, 64), 0x66, 64);
        velo_arena_adopt(&a, &r);
        (void)velo_arena_alloc(&a, 64);
    }
    TEST_ASSERT_EQUAL_size_t(128000, velo_arena_used(&a));
    TEST_ASSERT_TRUE(velo_arena_capacity(&a) < 128000 + 3 * 4096);
    velo_arena_fini(&a);
}

/* What lands in the chunk behind outlives a rewind to a mark taken after the
 * adoption, and dies with one to a mark taken before the call. */
void
test_behind_allocation_follows_the_marks(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    (void)velo_arena_alloc(&a, 16);
    velo_arena_mark_t before = velo_arena_mark(&a);
    velo_arena_t r;
    velo_arena_borrow_spare(&r, &a);
    (void)velo_arena_alloc(&r, 240); /* fills the region's chunk */
    velo_arena_adopt(&a, &r);
    velo_arena_mark_t after = velo_arena_mark(&a);
    char *b = velo_arena_alloc(&a, 64); /* misses current: behind */
    memset(b, 0x77, 64);
    TEST_ASSERT_EQUAL_size_t(16 + 240 + 64, velo_arena_used(&a));
    velo_arena_rewind(&a, after);
    TEST_ASSERT_EACH_EQUAL_HEX8(0x77, b, 64);
    TEST_ASSERT_EQUAL_size_t(16 + 240 + 64, velo_arena_used(&a));
    velo_arena_rewind(&a, before);
    TEST_ASSERT_EQUAL_size_t(16, velo_arena_used(&a));
#if VELO_ARENA_ASAN
    TEST_ASSERT_TRUE(__asan_address_is_poisoned(b));
#endif
    velo_arena_fini(&a);
}

/* gitea #1790: a rewind to a mark past the chunk behind keeps it, for
 * regions only. A later call keeps into its room instead of a chunk of its
 * own (a fresh chunk per call, and a fresh one for the caller after it, took
 * a 264 MB parse to 683 MB), while the caller's own allocations stay where
 * its rewinds reclaim them. A rewind to a mark before it forgets it. */
void
test_rewind_keeps_the_chunk_behind_for_regions(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    (void)velo_arena_alloc(&a, 16);
    velo_arena_mark_t before = velo_arena_mark(&a);
    velo_arena_t r;
    velo_arena_borrow_spare(&r, &a);
    (void)velo_arena_alloc(&r, 240); /* fills the region's chunk */
    velo_arena_adopt(&a, &r);
    const velo_arena_chunk_t *behind = a.behind;
    TEST_ASSERT_NOT_NULL(behind);
    velo_arena_mark_t pass = velo_arena_mark(&a);
    (void)velo_arena_alloc(&a, 8);
    velo_arena_rewind(&a, pass);
    TEST_ASSERT_EQUAL_PTR(behind, a.behind);
    /* the caller's allocation misses current: a chunk its rewind reclaims */
    size_t used = velo_arena_used(&a);
    char *g = velo_arena_alloc(&a, 64);
    TEST_ASSERT_TRUE(g < behind->base || g >= behind->end);
    velo_arena_rewind(&a, pass);
    TEST_ASSERT_EQUAL_size_t(used, velo_arena_used(&a));
    /* a call's region keeps into the chunk behind: no chunk of its own */
    velo_arena_borrow_spare(&r, &a);
    char *k = velo_arena_alloc(&r, 64);
    TEST_ASSERT_TRUE(k >= behind->base && k < behind->end);
    memset(k, 0x3c, 64);
    TEST_ASSERT_NULL(r.first);
    velo_arena_adopt(&a, &r);
    velo_arena_rewind(&a, pass);
    TEST_ASSERT_EACH_EQUAL_HEX8(0x3c, k, 64);
    velo_arena_rewind(&a, before);
    TEST_ASSERT_NULL(a.behind);
    TEST_ASSERT_EQUAL_size_t(16, velo_arena_used(&a));
    velo_arena_fini(&a);
}

/* A region fills only the chunk behind its lender AS IT WAS AT THE BORROW: an
 * adoption inside the call (a nested call returning) moves the lender's
 * chunk behind past the call's own pass mark, and a region allocation there
 * would die with that pass. */
void
test_region_ignores_a_behind_chunk_set_during_the_call(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    (void)velo_arena_alloc(&a, 16);
    velo_arena_t r;
    velo_arena_borrow_spare(&r, &a);
    velo_arena_mark_t pass = velo_arena_mark(&a); /* the callee's pass */
    (void)velo_arena_alloc(&a, 16);
    velo_arena_t r2;
    velo_arena_borrow_spare(&r2, &a);
    (void)velo_arena_alloc(&r2, 200); /* a nested call keeps something */
    velo_arena_adopt(&a, &r2);        /* a's chunk behind: the pass chunk */
    char *kept = velo_arena_alloc(&r, 64);
    memset(kept, 0x5a, 64);
    velo_arena_rewind(&a, pass);
    TEST_ASSERT_EACH_EQUAL_HEX8(0x5a, kept, 64);
#if VELO_ARENA_ASAN
    TEST_ASSERT_FALSE(__asan_address_is_poisoned(kept));
#endif
    /* the pass's own allocations again: none may land on the kept bytes */
    (void)velo_arena_alloc(&a, 16);
    TEST_ASSERT_TRUE(velo_arena_alloc(&a, 64) != (void *)kept);
    velo_arena_adopt(&a, &r);
    velo_arena_fini(&a);
}

/* gitea #1221: a per-call region opens at its first allocation. One that
 * allocates nothing joins no tail chain and its adoptions change nothing;
 * one that opens links into its lender's chain, so a tail close through
 * the lender reaches it, and a nested region opened first links first. */
void
test_region_opens_at_its_first_allocation(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    (void)velo_arena_alloc(&a, 16);
    const velo_arena_chunk_t *cur = a.current;
    size_t used = velo_arena_used(&a);
    velo_arena_t r;
    velo_arena_borrow_spare(&r, &a);
    TEST_ASSERT_NULL(a.tail_peer);
    velo_arena_adopt(&a, &r);
    velo_arena_adopt(&a, &r); /* the wrapper's after a pre-rewind one */
    TEST_ASSERT_NULL(a.tail_peer);
    TEST_ASSERT_EQUAL_PTR(cur, a.current);
    TEST_ASSERT_NULL(a.behind);
    TEST_ASSERT_EQUAL_size_t(used, velo_arena_used(&a));
    /* allocated into after its no-op adoptions: it opens, links, adopts */
    TEST_ASSERT_NOT_NULL(velo_arena_alloc(&r, 16));
    TEST_ASSERT_EQUAL_PTR(&r, a.tail_peer);
    velo_arena_adopt(&a, &r);
    TEST_ASSERT_NULL(a.tail_peer);
    TEST_ASSERT_TRUE(velo_arena_used(&a) > used);

    velo_arena_t outer;
    velo_arena_borrow_spare(&outer, &a);
    velo_arena_t inner;
    velo_arena_borrow_spare(&inner, &a);
    char *ib = velo_arena_alloc(&inner, 16);
    TEST_ASSERT_NOT_NULL(ib);
    TEST_ASSERT_EQUAL_PTR(&inner, a.tail_peer);
    TEST_ASSERT_NULL(inner.tail_peer);
    velo_arena_tail_open(&inner, ib, ib + 15);
    velo_arena_tail_close_at(&a, ib);
    TEST_ASSERT_FALSE(velo_arena_tail_at(&inner, ib));
    velo_arena_adopt(&a, &inner);
    TEST_ASSERT_NULL(a.tail_peer);
    TEST_ASSERT_NOT_NULL(velo_arena_alloc(&outer, 16));
    TEST_ASSERT_EQUAL_PTR(&outer, a.tail_peer);
    velo_arena_adopt(&a, &outer);
    TEST_ASSERT_NULL(a.tail_peer);
    velo_arena_fini(&a);
}

/* The arena state a rewind can change: each chunk's cursor offset, which
 * chunk is current and which behind (and whether only regions fill it), the
 * open tail, the bytes used. */
typedef struct {
    size_t cur[8];
    int current;
    int behind;
    int behind_for_regions;
    ptrdiff_t tail;
    ptrdiff_t tail_limit;
    size_t used;
} arena_shape_t;

static int
chunk_index(const velo_arena_t *a, const velo_arena_chunk_t *c)
{
    int i = 0;
    for (const velo_arena_chunk_t *k = a->first; k != NULL; k = k->next) {
        if (k == c) {
            return i;
        }
        i++;
    }
    return -1;
}

static arena_shape_t
arena_shape(const velo_arena_t *a)
{
    arena_shape_t s;
    memset(&s, 0, sizeof s);
    int i = 0;
    for (const velo_arena_chunk_t *k = a->first; k != NULL && i < 8;
         k = k->next) {
        s.cur[i++] = (size_t)(k->cur - k->base);
    }
    s.current = chunk_index(a, a->current);
    s.behind = chunk_index(a, a->behind);
    s.behind_for_regions = a->behind != NULL && a->behind_for_regions;
    s.tail = a->tails[0].at != NULL ? a->tails[0].at - a->current->base : -1;
    s.tail_limit =
        a->tails[0].limit != NULL ? a->tails[0].limit - a->current->base : -1;
    s.used = velo_arena_used(a);
    return s;
}

/* Scenario @p which into @p a: allocations, a mark, maybe more; returns the
 * mark the rewind goes back to. */
static velo_arena_mark_t
rewind_scenario(velo_arena_t *a, int which)
{
    velo_arena_init(a, 256);
    velo_arena_mark_t m;
    char *b = NULL;
    velo_arena_t r;
    switch (which) {
    case 0: /* marked while empty */
        return velo_arena_mark(a);
    case 1: /* nothing since the mark */
        (void)velo_arena_alloc(a, 16);
        return velo_arena_mark(a);
    case 2: /* nothing since a mark in a later chunk */
        (void)velo_arena_alloc(a, 200);
        (void)velo_arena_alloc(a, 200);
        return velo_arena_mark(a);
    case 3: /* an open tail before the cursor: kept */
        b = velo_arena_alloc(a, 16);
        velo_arena_tail_open(a, b, b + 8);
        return velo_arena_mark(a);
    case 4: /* a chunk behind (an adoption): kept, for regions only */
        (void)velo_arena_alloc(a, 16);
        velo_arena_borrow_spare(&r, a);
        (void)velo_arena_alloc(&r, 240);
        velo_arena_adopt(a, &r);
        return velo_arena_mark(a);
    case 6: /* an open tail ending at the cursor: the rewind closes it */
        b = velo_arena_alloc(a, 16);
        velo_arena_tail_open(a, b, b + 16);
        return velo_arena_mark(a);
    case 7: /* an allocation since the mark, in the mark's chunk */
        (void)velo_arena_alloc(a, 16);
        m = velo_arena_mark(a);
        (void)velo_arena_alloc(a, 16);
        return m;
    default: /* an allocation since the mark, past the mark's chunk */
        (void)velo_arena_alloc(a, 16);
        m = velo_arena_mark(a);
        (void)velo_arena_alloc(a, 300);
        return m;
    }
}

/* The inline rewind leaves exactly the state the out-of-line one does,
 * whether or not anything was allocated since the mark. */
void
test_rewind_fast_path_matches_the_slow_path(void)
{
    for (int which = 0; which <= 7; which++) {
        velo_arena_t fast;
        velo_arena_t slow;
        velo_arena_mark_t mf = rewind_scenario(&fast, which);
        velo_arena_mark_t ms = rewind_scenario(&slow, which);
        arena_shape_t before = arena_shape(&fast);
        velo_arena_rewind(&fast, mf);
        velo_arena__rewind(&slow, ms);
        arena_shape_t f = arena_shape(&fast);
        arena_shape_t s = arena_shape(&slow);
        char msg[32];
        snprintf(msg, sizeof msg, "scenario %d", which);
        TEST_ASSERT_EQUAL_MEMORY_MESSAGE(&s, &f, sizeof f, msg);
        if (which == 1 || which == 2) {
            TEST_ASSERT_EQUAL_MEMORY(&before, &f, sizeof f);
        }
        if (which == 3) {
            TEST_ASSERT_EQUAL_INT(8, f.tail_limit - f.tail);
        }
        if (which == 4) {
            TEST_ASSERT_NOT_EQUAL(-1, before.behind);
            TEST_ASSERT_EQUAL_INT(before.behind, f.behind);
            TEST_ASSERT_EQUAL_INT(0, before.behind_for_regions);
            TEST_ASSERT_EQUAL_INT(1, f.behind_for_regions);
        }
        if (which == 6) {
            TEST_ASSERT_NOT_EQUAL(-1, before.tail_limit);
            TEST_ASSERT_EQUAL_INT(-1, f.tail_limit);
        }
        velo_arena_fini(&fast);
        velo_arena_fini(&slow);
    }
}

/* gitea #22: a counted arena charges its chunks to the running task's
 * budget and every one it chains to, refuses past the tightest, credits on
 * fini, and a kept chunk reused under another budget is retagged to it. An
 * uncounted arena charges nothing. */
static void
test_counted_arena_budget(void)
{
    velo_task_header_t task;
    memset(&task, 0, sizeof task);
    velo_memory_budget_t *outer = velo_memory_budget_create(1 << 20, NULL);
    velo_memory_budget_t *inner = velo_memory_budget_create(1 << 30, outer);
    TEST_ASSERT_TRUE(velo_task_memory_budget_set(&task, inner));
    velo_task_header_t *prev = velo_task_running_swap(&task);

    velo_arena_t plain;
    velo_arena_init(&plain, (size_t)64 * 1024);
    TEST_ASSERT_NOT_NULL(velo_arena_alloc(&plain, 2 << 20));
    TEST_ASSERT_EQUAL_INT64(0, velo_memory_budget_charged(outer));

    velo_arena_t a;
    velo_arena_init(&a, (size_t)64 * 1024);
    velo_arena_set_counted(&a);
    int got = 0;
    while (got < 64 && velo_arena_alloc(&a, (size_t)60 * 1024) != NULL) {
        got++;
    }
    /* 16 chunks of 64 KiB fill 1 MiB: the outer budget is the bound. */
    TEST_ASSERT_EQUAL_INT(16, got);
    TEST_ASSERT_EQUAL_INT64(1 << 20, velo_memory_budget_charged(outer));
    TEST_ASSERT_EQUAL_INT64(1 << 20, velo_memory_budget_charged(inner));
    int64_t limit = 0;
    TEST_ASSERT_TRUE(velo_memory_budget_refused_take(&limit));
    TEST_ASSERT_EQUAL_INT64(1 << 20, limit);
    TEST_ASSERT_FALSE(velo_memory_budget_refused_take(&limit));

    /* Reused under no budget, the kept chunks are credited back as the walk
     * reaches them; the first, current after the reset, is filled with no
     * chunk event and keeps its tag until it is freed. */
    velo_arena_reset(&a);
    TEST_ASSERT_TRUE(velo_task_memory_budget_set(&task, NULL));
    for (int i = 0; i < 16; i++) {
        TEST_ASSERT_NOT_NULL(velo_arena_alloc(&a, (size_t)60 * 1024));
    }
    TEST_ASSERT_EQUAL_INT64((int64_t)64 * 1024,
                            velo_memory_budget_charged(outer));
    velo_arena_fini(&a);
    TEST_ASSERT_EQUAL_INT64(0, velo_memory_budget_charged(outer));
    TEST_ASSERT_EQUAL_INT64(0, velo_memory_budget_charged(inner));

    velo_arena_fini(&plain);
    (void)velo_task_running_swap(prev);
    velo_task_stdio_release(&task);
    velo_memory_budget_release(inner);
    velo_memory_budget_release(outer);
}

/* gitea #22 S4: a task's count (debug.tasks_memory_bytes) is what its own
 * chunk events put on its budget. A chunk it made and a task under no budget
 * frees credits the budget and never touches the freer's count. (Under the
 * SAME budget the freer's count falls: approximate, design 4.9.) A nested
 * budget's close keeps the count the outer one had run up. */
static void
test_task_memory_bytes_follows_the_charging_task(void)
{
    velo_task_header_t child;
    velo_task_header_t owner;
    memset(&child, 0, sizeof child);
    memset(&owner, 0, sizeof owner);
    velo_memory_budget_t *b = velo_memory_budget_create(1 << 30, NULL);
    TEST_ASSERT_TRUE(velo_task_memory_budget_set(&child, b));
    TEST_ASSERT_EQUAL_INT64(0, velo_task_memory_bytes(&child));
    TEST_ASSERT_EQUAL_INT64(0, velo_task_memory_bytes(&owner));

    velo_task_header_t *prev = velo_task_running_swap(&child);
    velo_arena_t a;
    velo_arena_init(&a, (size_t)64 * 1024);
    velo_arena_set_counted(&a);
    for (int i = 0; i < 4; i++) {
        TEST_ASSERT_NOT_NULL(velo_arena_alloc(&a, (size_t)60 * 1024));
    }
    int64_t held = velo_memory_budget_charged(b);
    TEST_ASSERT_TRUE(held >= (int64_t)4 * 60 * 1024);
    TEST_ASSERT_EQUAL_INT64(held, velo_task_memory_bytes(&child));

    (void)velo_task_running_swap(&owner);
    velo_arena_fini(&a);
    TEST_ASSERT_EQUAL_INT64(0, velo_memory_budget_charged(b));
    TEST_ASSERT_EQUAL_INT64(0, velo_task_memory_bytes(&owner));
    TEST_ASSERT_EQUAL_INT64(held, velo_task_memory_bytes(&child));

    /* Nested: the count survives an inner budget and its close. */
    velo_memory_budget_t *inner = velo_memory_budget_create(1 << 30, b);
    (void)velo_task_running_swap(&child);
    velo_arena_t c;
    velo_arena_init(&c, (size_t)64 * 1024);
    velo_arena_set_counted(&c);
    TEST_ASSERT_NOT_NULL(velo_arena_alloc(&c, (size_t)60 * 1024));
    int64_t mine = velo_task_memory_bytes(&child);
    TEST_ASSERT_TRUE(mine > held);
    TEST_ASSERT_TRUE(velo_task_memory_budget_set(&child, inner));
    TEST_ASSERT_EQUAL_INT64(mine, velo_task_memory_bytes(&child));
    TEST_ASSERT_TRUE(velo_task_memory_budget_set(&child, b));
    TEST_ASSERT_EQUAL_INT64(mine, velo_task_memory_bytes(&child));
    velo_arena_fini(&c);
    TEST_ASSERT_EQUAL_INT64(held, velo_task_memory_bytes(&child));
    (void)velo_task_running_swap(&owner);
    velo_memory_budget_release(inner);

    /* Kept chunks moved between a budget and its inner one are a charge to
     * one and a credit to the other: the count tracks the budget, never
     * grows with the cycles. */
    inner = velo_memory_budget_create(1 << 30, b);
    (void)velo_task_running_swap(&child);
    velo_arena_t cyc;
    velo_arena_init(&cyc, (size_t)64 * 1024);
    velo_arena_set_counted(&cyc);
    int64_t base = velo_task_memory_bytes(&child);
    for (int k = 0; k < 3; k++) {
        TEST_ASSERT_TRUE(velo_task_memory_budget_set(&child, inner));
        velo_arena_reset(&cyc);
        for (int i = 0; i < 4; i++) {
            TEST_ASSERT_NOT_NULL(velo_arena_alloc(&cyc, (size_t)60 * 1024));
        }
        TEST_ASSERT_TRUE(velo_task_memory_budget_set(&child, b));
        velo_arena_reset(&cyc);
        for (int i = 0; i < 4; i++) {
            TEST_ASSERT_NOT_NULL(velo_arena_alloc(&cyc, (size_t)60 * 1024));
        }
        TEST_ASSERT_EQUAL_INT64(held + velo_memory_budget_charged(b),
                                velo_task_memory_bytes(&child));
        TEST_ASSERT_TRUE(velo_task_memory_bytes(&child) <
                         base + (int64_t)512 * 1024);
    }
    velo_arena_fini(&cyc);
    TEST_ASSERT_EQUAL_INT64(held, velo_task_memory_bytes(&child));
    (void)velo_task_running_swap(&owner);
    velo_memory_budget_release(inner);

    /* Leaving every budget starts the count over. */
    TEST_ASSERT_TRUE(velo_task_memory_budget_set(&child, NULL));
    TEST_ASSERT_EQUAL_INT64(0, velo_task_memory_bytes(&child));
    (void)velo_task_running_swap(prev);
    velo_task_stdio_release(&child);
    velo_memory_budget_release(b);
}

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_alloc_basic_and_aligned);
    RUN_TEST(test_counted_arena_budget);
    RUN_TEST(test_task_memory_bytes_follows_the_charging_task);
    RUN_TEST(test_alloc_over_aligned);
    RUN_TEST(test_over_aligned_across_chunk_growth);
    RUN_TEST(test_growth_spans_chunks);
    RUN_TEST(test_oversized_allocation);
    RUN_TEST(test_reserve_then_checkless);
    RUN_TEST(test_reset_rewinds_and_keeps);
    RUN_TEST(test_reset_reuses_multiple_chunks);
    RUN_TEST(test_mark_rewind_keeps_pre_mark_allocations);
    RUN_TEST(test_mark_rewind_across_chunk_growth);
    RUN_TEST(test_mark_while_empty_rewinds_fully);
    RUN_TEST(test_rewind_null_safe);
    RUN_TEST(test_null_safety);
    RUN_TEST(test_default_chunk_size);
    RUN_TEST(test_scheduler_arena_accessor_and_per_slice_reset);
    RUN_TEST(test_rewind_poisons_the_discarded_range);
    RUN_TEST(test_rewind_poisons_across_chunk_growth);
    RUN_TEST(test_reset_poisons_and_checkless_unpoisons);
    RUN_TEST(test_read_after_rewind_is_reported);
    RUN_TEST(test_grow_last_extends_in_place);
    RUN_TEST(test_grow_last_declines_what_it_cannot_prove);
    RUN_TEST(test_oversized_allocation_shares_no_chunk);
    RUN_TEST(test_ordinary_chunk_is_one_block);
    RUN_TEST(test_exactly_chunk_size_can_move);
    RUN_TEST(test_grow_last_moves_a_sole_occupant);
    RUN_TEST(test_grow_last_takes_turns_between_two_bodies);
    RUN_TEST(test_grow_last_moves_a_chunk_a_finished_scope_marked);
    RUN_TEST(test_mark_survives_a_move_of_its_chunk);
    RUN_TEST(test_exact_fit_chunk_is_reused_after_a_rewind);
    RUN_TEST(test_rewind_walks_past_a_moved_chunk);
    RUN_TEST(test_rewind_discards_an_extension_past_the_mark);
    RUN_TEST(test_grow_last_in_a_region);
    RUN_TEST(test_tail_takes_in_order);
    RUN_TEST(test_tail_survives_other_allocations);
    RUN_TEST(test_tail_closed_by_a_rewind_over_it);
    RUN_TEST(test_tail_kept_by_a_rewind_short_of_it);
    RUN_TEST(test_tail_kept_by_an_adoption);
    RUN_TEST(test_tails_interleave_and_evict_the_least_recently_used);
    RUN_TEST(test_adopt_places_the_region_at_the_current_position);
    RUN_TEST(test_borrow_reuses_the_spare_chunks);
    RUN_TEST(test_adopt_of_an_unused_region_keeps_the_current_chunk);
    RUN_TEST(test_adopt_keeps_every_chunk_once);
    RUN_TEST(test_adopt_without_rewinds_wastes_no_chunk_per_call);
    RUN_TEST(test_behind_allocation_follows_the_marks);
    RUN_TEST(test_region_ignores_a_behind_chunk_set_during_the_call);
    RUN_TEST(test_rewind_keeps_the_chunk_behind_for_regions);
    RUN_TEST(test_region_opens_at_its_first_allocation);
    RUN_TEST(test_region_contains_stops_at_the_current_chunk);
    RUN_TEST(test_region_adopted_from_the_middle_of_the_chain);
    RUN_TEST(test_rewind_reuses_a_growing_large_chunk);
    RUN_TEST(test_rewind_fast_path_matches_the_slow_path);
    RUN_TEST(test_rewind_and_reset_leave_the_spares_alone);

    return UNITY_END();
}
