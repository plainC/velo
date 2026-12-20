/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_chan.c
 * @brief The core channel's per-slot teardown hook (velo_chan_set_slot_dtor):
 *        velo_chan_pool_free frees every UNDELIVERED slot's storage exactly
 *        once, in ring order, while a delivered (popped) slot is the receiver's
 *        to free. Infrastructure for by-reference channel elements (a slot is a
 *        pointer to a heap {value, region} envelope); the core stays element-
 *        agnostic (a bare int64 destructor). Heap "envelopes" here let ASan
 *        prove no leak of the undelivered and no double-free of the delivered.
 *        Also the channel's reference count: the teardown runs at the LAST
 *        release, which may outlive the minting pool and land on any thread.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include "velo/chan.h"
#include "velo/core/thread.h" /* the cross-thread last release */
#include "velo/future.h"

#include "unity.h"

void
setUp(void)
{
}
void
tearDown(void)
{
}

/* A stand-in envelope: the by-ref channel's real slot is a pointer to a
 * {value, region} heap struct; here a heap int suffices to exercise ownership.
 */
static int g_dtor_calls;

static void
free_env_dtor(int64_t bits)
{
    g_dtor_calls++;
    free((void *)(intptr_t)bits);
}

/* Send 5 heap envelopes, receive (pop + free) 2, free the pool: the destructor
 * fires on exactly the 3 UNDELIVERED slots. ASan checks the 2 delivered are not
 * double-freed and the 3 undelivered are not leaked. */
void
test_chan_slot_dtor_frees_undelivered(void)
{
    velo_chan_pool_t pool = {0};
    struct velo_chan *ch = velo_chan_new(&pool);
    TEST_ASSERT_NOT_NULL(ch);
    velo_chan_set_slot_dtor(ch, free_env_dtor);
    g_dtor_calls = 0;

    for (int i = 0; i < 5; i++) {
        int *env = malloc(sizeof *env);
        TEST_ASSERT_NOT_NULL(env);
        *env = i;
        TEST_ASSERT_TRUE(velo_chan_send_raw(ch, (int64_t)(intptr_t)env));
    }
    for (int i = 0; i < 2; i++) {
        int64_t bits = 0;
        TEST_ASSERT_TRUE(velo_chan_try_recv_raw(ch, &bits));
        int *env = (int *)(intptr_t)bits;
        TEST_ASSERT_EQUAL_INT(i, *env); /* FIFO order */
        free(env);                      /* the receiver owns a delivered slot */
    }

    velo_chan_pool_free(&pool);
    TEST_ASSERT_EQUAL_INT(3, g_dtor_calls); /* 5 sent - 2 delivered */
}

/* A scalar channel leaves slot_dtor NULL (the calloc default): pool-free never
 * invokes a destructor and never touches the raw slots. */
void
test_chan_slot_dtor_null_is_noop(void)
{
    velo_chan_pool_t pool = {0};
    struct velo_chan *ch = velo_chan_new(&pool);
    TEST_ASSERT_NOT_NULL(ch);
    g_dtor_calls = 0;

    for (int i = 0; i < 4; i++) {
        TEST_ASSERT_TRUE(velo_chan_send_raw(ch, i)); /* raw scalars, no heap */
    }
    int64_t bits = 0;
    TEST_ASSERT_TRUE(velo_chan_try_recv_raw(ch, &bits));
    TEST_ASSERT_EQUAL_INT64(0, bits);

    velo_chan_pool_free(&pool); /* must not call any destructor / crash */
    TEST_ASSERT_EQUAL_INT(0, g_dtor_calls);
}

/* The teardown walk must read the live slots in RING order (head..head+count):
 * grow to cap, advance head past the wrap point, refill so undelivered slots
 * straddle the ring boundary, then free. ASan is the real check that every
 * undelivered envelope (and no delivered one) is freed exactly once. */
void
test_chan_slot_dtor_ring_wrap(void)
{
    velo_chan_pool_t pool = {0};
    struct velo_chan *ch = velo_chan_new(&pool);
    TEST_ASSERT_NOT_NULL(ch);
    velo_chan_set_slot_dtor(ch, free_env_dtor);
    g_dtor_calls = 0;

    /* Fill to the initial capacity (4), pop 2 (head advances to 2), then send 2
     * more so the queue wraps: live slots sit at ring indices 2,3,0,1. */
    for (int i = 0; i < 4; i++) {
        int *env = malloc(sizeof *env);
        TEST_ASSERT_NOT_NULL(env);
        *env = i;
        TEST_ASSERT_TRUE(velo_chan_send_raw(ch, (int64_t)(intptr_t)env));
    }
    for (int i = 0; i < 2; i++) {
        int64_t bits = 0;
        TEST_ASSERT_TRUE(velo_chan_try_recv_raw(ch, &bits));
        free((void *)(intptr_t)bits);
    }
    for (int i = 4; i < 6; i++) {
        int *env = malloc(sizeof *env);
        TEST_ASSERT_NOT_NULL(env);
        *env = i;
        TEST_ASSERT_TRUE(velo_chan_send_raw(ch, (int64_t)(intptr_t)env));
    }
    TEST_ASSERT_EQUAL_UINT64(4, velo_chan_len(ch)); /* 4 undelivered, wrapped */

    velo_chan_pool_free(&pool);
    TEST_ASSERT_EQUAL_INT(4, g_dtor_calls);
}

/* close(): the endpoint drop. Minted OPEN (one endpoint); close returns
 * false on a double close; queued values stay receivable after close (the
 * drain); a parked receiver's wake future is fulfilled by the close so the
 * receiver re-runs its recv and observes the state instead of parking
 * forever. */
void
test_chan_close_lifecycle(void)
{
    velo_chan_pool_t pool = {0};
    struct velo_chan *ch = velo_chan_new(&pool);
    TEST_ASSERT_NOT_NULL(ch);
    TEST_ASSERT_FALSE(velo_chan_is_closed(ch));

    TEST_ASSERT_TRUE(velo_chan_send_raw(ch, 7));
    TEST_ASSERT_TRUE(velo_chan_close(ch));
    TEST_ASSERT_TRUE(velo_chan_is_closed(ch));
    TEST_ASSERT_FALSE(velo_chan_close(ch)); /* double close refused */

    /* Post-close drain stays legal. */
    int64_t v = 0;
    TEST_ASSERT_TRUE(velo_chan_try_recv_raw(ch, &v));
    TEST_ASSERT_EQUAL_INT(7, (int)v);
    TEST_ASSERT_FALSE(velo_chan_try_recv_raw(ch, &v));

    velo_chan_pool_free(&pool);
}

void
test_chan_close_wakes_parked_receiver(void)
{
    velo_chan_pool_t pool = {0};
    struct velo_chan *ch = velo_chan_new(&pool);
    TEST_ASSERT_NOT_NULL(ch);

    /* A receiver about to park takes the wake future; the close must fulfil
     * it (no payload) so the parked task is re-queued to observe closedness.
     */
    velo_future_t *f = velo_chan_recv_future(ch);
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_FALSE(velo_future_is_ready(f));

    TEST_ASSERT_TRUE(velo_chan_close(ch));
    TEST_ASSERT_TRUE(velo_future_is_ready(f));

    velo_chan_pool_free(&pool);
}

/* velo_chan_recycle: one cell leaves the pool early (swap-remove), its
 * QUEUED slots dtor-drained exactly like the pool free would — and the
 * later pool free must not double-free the recycled cell (ASan holds the
 * teeth for both halves). */
void
test_chan_recycle_unpools_and_drains(void)
{
    velo_chan_pool_t pool = {0};
    struct velo_chan *a = velo_chan_new(&pool);
    struct velo_chan *b = velo_chan_new(&pool);
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_NOT_NULL(b);

    g_dtor_calls = 0;
    velo_chan_set_slot_dtor(a, free_env_dtor);
    int *e1 = malloc(sizeof *e1);
    int *e2 = malloc(sizeof *e2);
    TEST_ASSERT_NOT_NULL(e1);
    TEST_ASSERT_NOT_NULL(e2);
    TEST_ASSERT_TRUE(velo_chan_send_raw(a, (int64_t)(intptr_t)e1));
    TEST_ASSERT_TRUE(velo_chan_send_raw(a, (int64_t)(intptr_t)e2));

    velo_chan_recycle(&pool, a);
    TEST_ASSERT_EQUAL_INT(2, g_dtor_calls); /* both undelivered drained */
    TEST_ASSERT_EQUAL_size_t(1, pool.count);
    TEST_ASSERT_EQUAL_PTR(b, pool.items[0]);

    /* Unknown / NULL are no-ops. */
    velo_chan_recycle(&pool, NULL);
    velo_chan_recycle(NULL, b);
    TEST_ASSERT_EQUAL_size_t(1, pool.count);

    velo_chan_pool_free(&pool);
    TEST_ASSERT_EQUAL_INT(2, g_dtor_calls); /* b had no dtor'd slots */
}

/* FAN-IN (first-taker) at the core: several parked receivers SHARE the one
 * wake future; a send wakes them all, one takes the value, the losers
 * re-park on a FRESH pending future (the resolved one is replaced). Pins
 * docs/channel-lifetime.md 4a — the work-queue multiplicity the core has
 * always had, previously untested. */
void
test_chan_fan_in_shared_wake_future(void)
{
    velo_chan_pool_t pool = {0};
    struct velo_chan *ch = velo_chan_new(&pool);
    TEST_ASSERT_NOT_NULL(ch);

    /* Two receivers about to park take the SAME future. Hold our own
     * reference across the later replacement — without it the released
     * cell's address can be REUSED by the fresh create and a pointer
     * inequality test lies (it did, in this test's first cut). */
    velo_future_t *f1 = velo_chan_recv_future(ch);
    velo_future_t *f2 = velo_chan_recv_future(ch);
    TEST_ASSERT_NOT_NULL(f1);
    TEST_ASSERT_EQUAL_PTR(f1, f2);
    velo_future_acquire(f1);
    TEST_ASSERT_FALSE(velo_future_is_ready(f1));

    /* A send wakes them all (fulfils the shared future). */
    TEST_ASSERT_TRUE(velo_chan_send_raw(ch, 9));
    TEST_ASSERT_TRUE(velo_future_is_ready(f1));

    /* The winner takes the value; the loser's re-run finds it empty and
     * re-parks — on a FRESH pending future, not the resolved one. */
    int64_t v = 0;
    TEST_ASSERT_TRUE(velo_chan_try_recv_raw(ch, &v));
    TEST_ASSERT_EQUAL_INT(9, (int)v);
    TEST_ASSERT_FALSE(velo_chan_try_recv_raw(ch, &v));
    velo_future_t *f3 = velo_chan_recv_future(ch);
    TEST_ASSERT_NOT_NULL(f3);
    TEST_ASSERT_TRUE(f3 != f1);
    TEST_ASSERT_FALSE(velo_future_is_ready(f3));
    TEST_ASSERT_TRUE(velo_future_is_ready(f1)); /* the old one, still ours */
    velo_future_release(f1);

    velo_chan_pool_free(&pool);
}

/* gitea #479: a channel armed with velo_chan_set_drop_on_close DROPS its
 * queue at the close (every queued slot through the destructor, nothing
 * receivable afterwards), and a push that lands after the close — either
 * send, the reserved one a racing ask's — is dropped the same way and still
 * answers true. ASan proves each envelope freed exactly once. */
void
test_chan_drop_on_close_drops_queue_and_late_pushes(void)
{
    velo_chan_pool_t pool = {0};
    struct velo_chan *ch = velo_chan_new(&pool);
    TEST_ASSERT_NOT_NULL(ch);
    velo_chan_set_slot_dtor(ch, free_env_dtor);
    velo_chan_set_drop_on_close(ch);
    g_dtor_calls = 0;

    for (int i = 0; i < 3; i++) {
        int *env = malloc(sizeof *env);
        TEST_ASSERT_NOT_NULL(env);
        *env = i;
        TEST_ASSERT_TRUE(velo_chan_send_raw(ch, (int64_t)(intptr_t)env));
    }
    /* A sender that reserved before the close and pushes after it. */
    TEST_ASSERT_TRUE(velo_chan_send_reserve(ch));
    TEST_ASSERT_TRUE(velo_chan_close(ch));
    TEST_ASSERT_EQUAL_INT(3, g_dtor_calls); /* the queue went at the close */
    TEST_ASSERT_EQUAL_size_t(0, velo_chan_len(ch));

    int *late = malloc(sizeof *late);
    TEST_ASSERT_NOT_NULL(late);
    TEST_ASSERT_TRUE(velo_chan_send_reserved_raw(ch, (int64_t)(intptr_t)late));
    int *late2 = malloc(sizeof *late2);
    TEST_ASSERT_NOT_NULL(late2);
    TEST_ASSERT_TRUE(velo_chan_send_raw(ch, (int64_t)(intptr_t)late2));
    TEST_ASSERT_EQUAL_INT(5, g_dtor_calls); /* both late pushes dropped */
    TEST_ASSERT_EQUAL_size_t(0, velo_chan_len(ch));
    int64_t bits = 0;
    TEST_ASSERT_FALSE(velo_chan_try_recv_raw(ch, &bits));

    velo_chan_pool_free(&pool);
    TEST_ASSERT_EQUAL_INT(5, g_dtor_calls); /* nothing left for the pool */
}

/* Unarmed (a `Chan[T]`), a close keeps the queue receivable: the drain after
 * close stays legal and the pool frees only what nobody took. */
void
test_chan_close_unarmed_keeps_queue(void)
{
    velo_chan_pool_t pool = {0};
    struct velo_chan *ch = velo_chan_new(&pool);
    TEST_ASSERT_NOT_NULL(ch);
    velo_chan_set_slot_dtor(ch, free_env_dtor);
    g_dtor_calls = 0;

    for (int i = 0; i < 2; i++) {
        int *env = malloc(sizeof *env);
        TEST_ASSERT_NOT_NULL(env);
        *env = i;
        TEST_ASSERT_TRUE(velo_chan_send_raw(ch, (int64_t)(intptr_t)env));
    }
    TEST_ASSERT_TRUE(velo_chan_close(ch));
    TEST_ASSERT_EQUAL_INT(0, g_dtor_calls);
    int64_t bits = 0;
    TEST_ASSERT_TRUE(velo_chan_try_recv_raw(ch, &bits));
    free((void *)(intptr_t)bits);

    velo_chan_pool_free(&pool);
    TEST_ASSERT_EQUAL_INT(1, g_dtor_calls);
}

/* The quiescence list's run filter: ctx points at the verdict. */
static bool
owned_if(uint32_t tag, void *ctx)
{
    (void)tag;
    return *(const bool *)ctx;
}

/* gitea #479 DEC-479-1 (c): velo_chan_quiesce_drop drops the queue of every
 * ARMED channel its filter owns — the channel stays OPEN and takes new
 * pushes — and leaves an unarmed channel's queue alone; a refused filter
 * changes nothing; after velo_chan_quiesce_forget the channel is off the
 * list (the pool free then reclaims what is queued). ASan proves each
 * envelope freed exactly once. */
void
test_chan_quiesce_drop_and_forget(void)
{
    velo_chan_pool_t pool = {0};
    struct velo_chan *armed = velo_chan_new(&pool);
    struct velo_chan *plain = velo_chan_new(&pool);
    TEST_ASSERT_NOT_NULL(armed);
    TEST_ASSERT_NOT_NULL(plain);
    velo_chan_set_slot_dtor(armed, free_env_dtor);
    velo_chan_set_drop_on_close(armed);
    velo_chan_set_drop_on_close(armed); /* idempotent: listed once */
    velo_chan_set_slot_dtor(plain, free_env_dtor);
    g_dtor_calls = 0;
    for (int i = 0; i < 2; i++) {
        int *a = malloc(sizeof *a);
        int *b = malloc(sizeof *b);
        TEST_ASSERT_NOT_NULL(a);
        TEST_ASSERT_NOT_NULL(b);
        TEST_ASSERT_TRUE(velo_chan_send_raw(armed, (int64_t)(intptr_t)a));
        TEST_ASSERT_TRUE(velo_chan_send_raw(plain, (int64_t)(intptr_t)b));
    }
    bool no = false;
    bool yes = true;
    TEST_ASSERT_EQUAL_size_t(0, velo_chan_quiesce_drop(owned_if, &no, false));
    TEST_ASSERT_EQUAL_size_t(2, velo_chan_len(armed));

    TEST_ASSERT_EQUAL_size_t(2, velo_chan_quiesce_drop(owned_if, &yes, false));
    TEST_ASSERT_EQUAL_INT(2, g_dtor_calls);
    TEST_ASSERT_EQUAL_size_t(0, velo_chan_len(armed));
    TEST_ASSERT_FALSE(velo_chan_is_closed(armed));     /* not a close */
    TEST_ASSERT_EQUAL_size_t(2, velo_chan_len(plain)); /* never listed */
    TEST_ASSERT_EQUAL_size_t(0, velo_chan_quiesce_drop(owned_if, &yes, false));

    int *late = malloc(sizeof *late);
    TEST_ASSERT_NOT_NULL(late);
    TEST_ASSERT_TRUE(velo_chan_send_raw(armed, (int64_t)(intptr_t)late));
    TEST_ASSERT_EQUAL_size_t(1, velo_chan_len(armed)); /* open: queued */

    velo_chan_quiesce_forget(owned_if, &yes);
    TEST_ASSERT_EQUAL_size_t(0, velo_chan_quiesce_drop(owned_if, &yes, false));
    TEST_ASSERT_EQUAL_size_t(1, velo_chan_len(armed));

    velo_chan_pool_free(&pool);
    TEST_ASSERT_EQUAL_INT(5, g_dtor_calls); /* 1 armed + 2 plain at free */
}

/* gitea #505: the EXACT pass (unheld_only) drops only the queue of a
 * channel no live task holds — an owner hold keeps it for the channel's
 * life, a counted hold until its release — and the coarse pass still drops
 * every owned queue. A release after the channel's free touches only the
 * cell (ASan: no use-after-free, no leak). */
void
test_chan_quiesce_exact_holds(void)
{
    velo_chan_pool_t pool = {0};
    struct velo_chan *owner = velo_chan_new(&pool);
    struct velo_chan *held = velo_chan_new(&pool);
    TEST_ASSERT_NOT_NULL(owner);
    TEST_ASSERT_NOT_NULL(held);
    struct velo_chan *both[2] = {owner, held};
    for (int c = 0; c < 2; c++) {
        velo_chan_set_slot_dtor(both[c], free_env_dtor);
        velo_chan_set_drop_on_close(both[c]);
    }
    TEST_ASSERT_FALSE(velo_chan_rx_held(owner));
    velo_chan_rx_hold_owner(owner);
    velo_chan_rx_t *h1 = velo_chan_rx_hold(held);
    velo_chan_rx_t *h2 = velo_chan_rx_hold(held);
    TEST_ASSERT_NOT_NULL(h1);
    TEST_ASSERT_TRUE(h1 == h2); /* one cell per channel */
    g_dtor_calls = 0;
    for (int c = 0; c < 2; c++) {
        int *a = malloc(sizeof *a);
        TEST_ASSERT_NOT_NULL(a);
        TEST_ASSERT_TRUE(velo_chan_send_raw(both[c], (int64_t)(intptr_t)a));
    }
    bool yes = true;
    TEST_ASSERT_EQUAL_size_t(0, velo_chan_quiesce_drop(owned_if, &yes, true));
    velo_chan_rx_release(h1);
    TEST_ASSERT_TRUE(velo_chan_rx_held(held)); /* h2 still counts */
    TEST_ASSERT_EQUAL_size_t(0, velo_chan_quiesce_drop(owned_if, &yes, true));
    velo_chan_rx_release(h2);
    TEST_ASSERT_FALSE(velo_chan_rx_held(held));
    TEST_ASSERT_EQUAL_size_t(1, velo_chan_quiesce_drop(owned_if, &yes, true));
    TEST_ASSERT_EQUAL_size_t(0, velo_chan_len(held));
    TEST_ASSERT_EQUAL_size_t(1, velo_chan_len(owner)); /* owner-held */
    TEST_ASSERT_EQUAL_size_t(1, velo_chan_quiesce_drop(owned_if, &yes, false));
    TEST_ASSERT_EQUAL_INT(2, g_dtor_calls);

    velo_chan_rx_t *late = velo_chan_rx_hold(held);
    TEST_ASSERT_NOT_NULL(late);
    velo_chan_pool_free(&pool);
    velo_chan_rx_release(late); /* the cell outlives the channel */
    velo_chan_rx_release(NULL);
    velo_chan_rx_hold_owner(NULL);
    TEST_ASSERT_NULL(velo_chan_rx_hold(NULL));
}

void
test_chan_close_null_safe(void)
{
    TEST_ASSERT_FALSE(velo_chan_close(NULL));
    TEST_ASSERT_TRUE(velo_chan_is_closed(NULL));
}

/* ---- THE CHANNEL'S REFERENCES (velo_chan_retain / velo_chan_release) ---- */

/* A channel another holder retained outlives its minting pool: the pool's
 * free drops only the pool's reference, the queue stays receivable, and the
 * undelivered slot's destructor runs at the LAST release, exactly once. */
void
test_chan_retain_outlives_pool(void)
{
    velo_chan_pool_t pool = {0};
    struct velo_chan *ch = velo_chan_new(&pool);
    TEST_ASSERT_NOT_NULL(ch);
    velo_chan_set_slot_dtor(ch, free_env_dtor);
    g_dtor_calls = 0;
    for (int i = 0; i < 2; i++) {
        int *env = malloc(sizeof(*env));
        TEST_ASSERT_NOT_NULL(env);
        *env = i;
        TEST_ASSERT_TRUE(velo_chan_send_raw(ch, (int64_t)(intptr_t)env));
    }
    velo_chan_retain(ch);
    velo_chan_pool_free(&pool);
    TEST_ASSERT_EQUAL_INT(0, g_dtor_calls);

    int64_t bits = 0;
    TEST_ASSERT_TRUE(velo_chan_try_recv_raw(ch, &bits));
    TEST_ASSERT_EQUAL_INT(0, *(int *)(intptr_t)bits);
    free((void *)(intptr_t)bits);
    TEST_ASSERT_TRUE(velo_chan_send_raw(ch, (int64_t)(intptr_t)malloc(4)));

    velo_chan_release(ch);
    TEST_ASSERT_EQUAL_INT(2, g_dtor_calls);
    velo_chan_release(NULL); /* NULL-safe */
}

/* A pool that ADOPTS a reference (a receiving task's pool) keeps the channel
 * alive past its minting pool's free, and frees it at its own. */
void
test_chan_pool_adopt_holds_until_its_free(void)
{
    velo_chan_pool_t minter = {0};
    velo_chan_pool_t receiver = {0};
    struct velo_chan *ch = velo_chan_new(&minter);
    TEST_ASSERT_NOT_NULL(ch);
    velo_chan_set_slot_dtor(ch, free_env_dtor);
    g_dtor_calls = 0;
    TEST_ASSERT_TRUE(velo_chan_send_raw(ch, (int64_t)(intptr_t)malloc(4)));
    velo_chan_retain(ch); /* the in-flight reference ... */
    TEST_ASSERT_TRUE(velo_chan_pool_adopt(&receiver, ch)); /* ... adopted */
    velo_chan_pool_free(&minter);
    /* Before any use of the channel: a broken count fails here by name
     * rather than spinning on a freed ring lock. */
    TEST_ASSERT_EQUAL_INT(0, g_dtor_calls);
    TEST_ASSERT_EQUAL_size_t(1, velo_chan_len(ch));
    velo_chan_pool_free(&receiver);
    TEST_ASSERT_EQUAL_INT(1, g_dtor_calls);
}

/* velo_chan_pool_take moves every reference a pool holds (an envelope's
 * counted channels) to another, leaving the first empty: freeing the empty
 * one releases nothing, and the channel goes at the taker's free. */
void
test_chan_pool_take_moves_references(void)
{
    velo_chan_pool_t minter = {0};
    velo_chan_pool_t env = {0};
    velo_chan_pool_t receiver = {0};
    struct velo_chan *ch = velo_chan_new(&minter);
    TEST_ASSERT_NOT_NULL(ch);
    velo_chan_set_slot_dtor(ch, free_env_dtor);
    g_dtor_calls = 0;
    TEST_ASSERT_TRUE(velo_chan_send_raw(ch, (int64_t)(intptr_t)malloc(4)));
    velo_chan_retain(ch);
    TEST_ASSERT_TRUE(velo_chan_pool_adopt(&env, ch));
    velo_chan_pool_free(&minter);
    TEST_ASSERT_TRUE(velo_chan_pool_take(&receiver, &env));
    TEST_ASSERT_EQUAL_size_t(0, env.nheld);
    velo_chan_pool_free(&env); /* empty: releases nothing */
    TEST_ASSERT_EQUAL_INT(0, g_dtor_calls);
    TEST_ASSERT_EQUAL_size_t(1, velo_chan_len(ch));
    velo_chan_pool_free(&receiver);
    TEST_ASSERT_EQUAL_INT(1, g_dtor_calls);
}

/* velo_chan_pool_rebind: a binding's hold keeps ONE channel. Each rebind
 * releases the binding's previous channel (here the last reference, so its
 * undelivered slot goes), takes over the hold and leaves the pool's other
 * holds alone; a channel another holder retained outlives the rebind; a
 * rebind whose adopt did not happen (the newest hold is another channel)
 * changes nothing. */
void
test_chan_pool_rebind_keeps_one_per_binding(void)
{
    velo_chan_pool_t minter = {0};
    velo_chan_pool_t receiver = {0};
    struct velo_chan *a = velo_chan_new(&minter);
    struct velo_chan *b = velo_chan_new(&minter);
    struct velo_chan *c = velo_chan_new(&minter);
    struct velo_chan *other = velo_chan_new(&minter);
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_NOT_NULL(b);
    TEST_ASSERT_NOT_NULL(c);
    TEST_ASSERT_NOT_NULL(other);
    velo_chan_set_slot_dtor(a, free_env_dtor);
    velo_chan_set_slot_dtor(b, free_env_dtor);
    g_dtor_calls = 0;
    TEST_ASSERT_TRUE(velo_chan_send_raw(a, (int64_t)(intptr_t)malloc(4)));
    TEST_ASSERT_TRUE(velo_chan_send_raw(b, (int64_t)(intptr_t)malloc(4)));
    int64_t slot = 0;

    velo_chan_retain(a);
    TEST_ASSERT_TRUE(velo_chan_pool_adopt(&receiver, a));
    velo_chan_pool_rebind(&receiver, &slot, a);
    TEST_ASSERT_EQUAL_INT64(1, slot); /* the first hold, index 0 */
    velo_chan_retain(other);          /* another name's plain hold */
    TEST_ASSERT_TRUE(velo_chan_pool_adopt(&receiver, other));
    velo_chan_retain(c);          /* this test's own holder of c */
    velo_chan_retain(b);          /* b in flight */
    velo_chan_pool_free(&minter); /* a and b: the receiver's alone */

    TEST_ASSERT_TRUE(velo_chan_pool_adopt(&receiver, b));
    velo_chan_pool_rebind(&receiver, &slot, b);
    TEST_ASSERT_EQUAL_INT(1, g_dtor_calls); /* a went, at the rebind */
    TEST_ASSERT_EQUAL_INT64(1, slot);
    TEST_ASSERT_EQUAL_size_t(2, receiver.nheld);
    TEST_ASSERT_EQUAL_PTR(b, receiver.held[0].obj);
    TEST_ASSERT_EQUAL_PTR(other, receiver.held[1].obj);

    velo_chan_pool_rebind(&receiver, &slot, c); /* no adopt of c: no-op */
    TEST_ASSERT_EQUAL_size_t(2, receiver.nheld);
    TEST_ASSERT_EQUAL_PTR(b, receiver.held[0].obj);

    velo_chan_retain(c); /* c in flight */
    TEST_ASSERT_TRUE(velo_chan_pool_adopt(&receiver, c));
    velo_chan_pool_rebind(&receiver, &slot, c);
    TEST_ASSERT_EQUAL_INT(2, g_dtor_calls); /* b went */
    TEST_ASSERT_EQUAL_size_t(2, receiver.nheld);
    velo_chan_pool_free(&receiver);             /* c's hold and other's go */
    TEST_ASSERT_TRUE(velo_chan_send_raw(c, 7)); /* c lives: the test holds it */
    TEST_ASSERT_EQUAL_size_t(1, velo_chan_len(c));
    velo_chan_release(c);
}

/* velo_chan_pool_rebind of a fresh MINT (gitea #1673): the minting reference
 * becomes the binding's hold, so the next mint into the binding releases the
 * previous channel (here a sent copy, retained, outlives it; then the last
 * reference goes); the held mint is no longer the pool's, so a recycle of it
 * changes nothing; a channel minted before another is not the newest mint
 * and is left alone. */
void
test_chan_pool_rebind_takes_a_mint(void)
{
    velo_chan_pool_t pool = {0};
    int64_t slot = 0;
    struct velo_chan *a = velo_chan_new(&pool);
    TEST_ASSERT_NOT_NULL(a);
    velo_chan_pool_rebind(&pool, &slot, a);
    TEST_ASSERT_EQUAL_INT64(1, slot);
    TEST_ASSERT_EQUAL_size_t(0, pool.count);
    TEST_ASSERT_EQUAL_size_t(1, pool.nheld);
    velo_chan_retain(a); /* sent: a slot's reference */

    velo_chan_recycle(&pool, a); /* not the pool's mint any more: no-op */
    TEST_ASSERT_EQUAL_size_t(1, pool.nheld);

    struct velo_chan *b = velo_chan_new(&pool);
    TEST_ASSERT_NOT_NULL(b);
    velo_chan_set_slot_dtor(b, free_env_dtor);
    g_dtor_calls = 0;
    TEST_ASSERT_TRUE(velo_chan_send_raw(b, (int64_t)(intptr_t)malloc(4)));
    velo_chan_pool_rebind(&pool, &slot, b);
    TEST_ASSERT_EQUAL_size_t(0, pool.count);
    TEST_ASSERT_EQUAL_size_t(1, pool.nheld);
    TEST_ASSERT_EQUAL_PTR(b, pool.held[0].obj);
    TEST_ASSERT_TRUE(velo_chan_send_raw(a, 5)); /* a lives: the slot's ref */
    TEST_ASSERT_EQUAL_size_t(1, velo_chan_len(a));
    velo_chan_release(a);

    struct velo_chan *c = velo_chan_new(&pool);
    struct velo_chan *d = velo_chan_new(&pool);
    TEST_ASSERT_NOT_NULL(c);
    TEST_ASSERT_NOT_NULL(d);
    velo_chan_pool_rebind(&pool, &slot, c); /* not the newest mint: no-op */
    TEST_ASSERT_EQUAL_size_t(2, pool.count);
    TEST_ASSERT_EQUAL_PTR(b, pool.held[0].obj);
    TEST_ASSERT_EQUAL_INT(0, g_dtor_calls);

    velo_chan_pool_rebind(&pool, &slot, d);
    TEST_ASSERT_EQUAL_INT(1, g_dtor_calls); /* b went, its slot with it */
    TEST_ASSERT_EQUAL_size_t(1, pool.count);
    TEST_ASSERT_EQUAL_PTR(d, pool.held[0].obj);
    velo_chan_pool_free(&pool);
}

/* velo_chan_slot_release is the slot destructor of a channel whose element
 * is a channel: an undelivered inner channel's reference goes with the
 * outer channel's teardown. */
void
test_chan_slot_release_drops_undelivered_channel(void)
{
    velo_chan_pool_t pool = {0};
    struct velo_chan *outer = velo_chan_new(&pool);
    struct velo_chan *inner = velo_chan_new(&pool);
    TEST_ASSERT_NOT_NULL(outer);
    TEST_ASSERT_NOT_NULL(inner);
    velo_chan_set_slot_dtor(outer, velo_chan_slot_release);
    velo_chan_set_slot_dtor(inner, free_env_dtor);
    g_dtor_calls = 0;
    TEST_ASSERT_TRUE(velo_chan_send_raw(inner, (int64_t)(intptr_t)malloc(4)));
    velo_chan_retain(inner);
    TEST_ASSERT_TRUE(velo_chan_send_raw(outer, (int64_t)(intptr_t)inner));
    velo_chan_pool_free(&pool);
    TEST_ASSERT_EQUAL_INT(1, g_dtor_calls); /* inner freed exactly once */
}

/* The last release may come from another thread (a receiver placed on
 * another scheduler): the teardown runs there, once. */
static void *
release_thread(void *arg)
{
    velo_chan_release(arg);
    return NULL;
}

void
test_chan_last_release_on_another_thread(void)
{
    velo_chan_pool_t pool = {0};
    struct velo_chan *ch = velo_chan_new(&pool);
    TEST_ASSERT_NOT_NULL(ch);
    velo_chan_set_slot_dtor(ch, free_env_dtor);
    g_dtor_calls = 0;
    TEST_ASSERT_TRUE(velo_chan_send_raw(ch, (int64_t)(intptr_t)malloc(4)));
    velo_chan_retain(ch);
    velo_chan_pool_free(&pool);
    TEST_ASSERT_EQUAL_INT(0, g_dtor_calls);
    velo_thread_t t;
    TEST_ASSERT_EQUAL_INT(0, velo_thread_spawn(&t, release_thread, ch));
    TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&t));
    TEST_ASSERT_EQUAL_INT(1, g_dtor_calls);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_chan_slot_dtor_frees_undelivered);
    RUN_TEST(test_chan_slot_dtor_null_is_noop);
    RUN_TEST(test_chan_slot_dtor_ring_wrap);
    RUN_TEST(test_chan_close_lifecycle);
    RUN_TEST(test_chan_close_wakes_parked_receiver);
    RUN_TEST(test_chan_recycle_unpools_and_drains);
    RUN_TEST(test_chan_fan_in_shared_wake_future);
    RUN_TEST(test_chan_drop_on_close_drops_queue_and_late_pushes);
    RUN_TEST(test_chan_close_unarmed_keeps_queue);
    RUN_TEST(test_chan_quiesce_drop_and_forget);
    RUN_TEST(test_chan_quiesce_exact_holds);
    RUN_TEST(test_chan_close_null_safe);
    RUN_TEST(test_chan_retain_outlives_pool);
    RUN_TEST(test_chan_pool_adopt_holds_until_its_free);
    RUN_TEST(test_chan_pool_take_moves_references);
    RUN_TEST(test_chan_pool_rebind_keeps_one_per_binding);
    RUN_TEST(test_chan_pool_rebind_takes_a_mint);
    RUN_TEST(test_chan_slot_release_drops_undelivered_channel);
    RUN_TEST(test_chan_last_release_on_another_thread);
    return UNITY_END();
}
