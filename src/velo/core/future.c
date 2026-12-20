/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file future.c
 * @brief Futures / promises: one-shot awaitable value cells (backlog §19 P2).
 *
 * See future.h for the model. The awaiter side is a per-scheduler registry that
 * mirrors the IO-waiter registry (io.c) one-to-one: register holds a reference
 * per parked task (and one on the future cell); the terminate path cancels via
 * velo_scheduler_future_cancel; teardown releases the rest via
 * velo_scheduler_future_fini.
 *
 * The awaiters of one future are single-home (the registry is single-owner, no
 * lock). The producer may be remote (P2): velo_promise_* publishes the result
 * with a release store on @c state, then reads @c home_sched (seq_cst) to route
 * the wake. A same-home resolve wakes inline (future_wake_awaiters); a remote
 * resolve wakes the home scheduler (cond broadcast + IO wakeup pipe, the
 * velo_scheduler_queue_task idiom), whose engine then drains the resolved
 * awaiters via velo_scheduler_future_poll. The registry is the source of truth,
 * so a wake can never be lost. A seq_cst handshake (publish-then-recheck on the
 * awaiter, publish-then-read-home on the producer) closes the park/resolve
 * race.
 */

#include "velo/future.h"

#include <assert.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/config.h"
#include "velo/core/sync.h"
#include "velo/io.h"
#include "velo/nursery.h" /* uses: velo_nursery_teardown_scopes */
#include "velo/ref.h"
#include "velo/region.h" /* uses: velo_region_destroy_if_unadopted */
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/task_stdio.h" /* velo_stdio_table_free */
#include "velo/termination.h"
#include "velo/timer.h"
#include "velo/types.h"

/* Sentinel home: a future whose single-home scheduler is not yet claimed (no
 * awaiter has parked on it). Claimed by the first awaiter; thereafter every
 * further await and every resolve must run on that same scheduler (P1).
 *
 * THE SAME VALUE as VELO_SCHEDULER_ID_NONE: one concept, one value. "No home"
 * here and "no scheduler" there are the same statement about the same id space,
 * and two spellings of it can only drift.
 *
 * WHAT THIS DOES NOT DO — stated because the first version of this comment
 * claimed it and was wrong. It is NOT what keeps the thread sentinel out of
 * `g_velo_schedulers[]`. `home_sched` only ever holds UNCLAIMED or a real
 * attached id, because the only writer is future_park and both of its callers
 * (velo_future_await / _await_timeout) fail early when velo_scheduler_self()
 * is NULL — and that function IS the bounds check on
 * tl_velo_this_thread_scheduler_id. An unattached thread therefore never
 * reaches the store at all. A review tried to plant the hazard and could not.
 * The unification is worth having on its own; it is not load-bearing for
 * memory safety, and saying otherwise would leave the next reader trusting the
 * wrong guarantee. */
#define FUTURE_HOME_UNCLAIMED VELO_SCHEDULER_ID_NONE

/* ----------------------------------------------------------------------------
 * The cell
 * ------------------------------------------------------------------------- */

velo_future_t *
velo_future_create(void)
{
    velo_future_t *f = calloc(1, sizeof(*f));
    if (!f) {
        return NULL;
    }
    atomic_store(&f->rc.refcount, 1);
    atomic_store_explicit(&f->state, VELO_FUTURE_PENDING, memory_order_relaxed);
    atomic_store_explicit(&f->home_sched, FUTURE_HOME_UNCLAIMED,
                          memory_order_relaxed); /* claimed by 1st awaiter */
    return f;
}

void
velo_future_acquire(velo_future_t *future)
{
    if (future) {
        velo_ref_inc(&future->rc);
    }
}

void
velo_future_release(velo_future_t *future)
{
    /* The future-typed pairing of velo_ref_dec's caller-frees contract: the
     * last reference runs the cell's whole teardown — reclaim the result
     * region nobody took (backlog #41; region is CORE, so no upward call is
     * involved), then free the one flat allocation.
     *
     * WHY HERE AND NOT IN THE LANG POOL, where the reclaim first lived: the
     * pool reclaimed at ITS teardown (and at recycle) whatever the refcount
     * said, which was safe only because no taker outlives the pool; the last
     * release is provably after every HOLDER, taker or not. The
     * happens-before edge with the producer is NOT bought by the refcount
     * for free — today's emitted producer borrows the pool's reference and
     * never decs, so the discharging edges are the ones future.h's ordering
     * note now spells out (single-core driver, the consumer's state acquire,
     * the drain-join before the pool's releases); a producer that
     * holds-and-drops its own reference would buy the refcount edge too.
     * What is still recorded here is exactly what nobody took: a consumer
     * that adopts first takes the region with velo_future_take_region, which
     * clears the record, and take-on-adopt
     * (never the region's own state) is the discriminator — an adopter may
     * legitimately destroy its region while references remain, and a stale
     * record would then be read after free. */
    if (future && velo_ref_dec(&future->rc)) {
        velo_region_destroy_if_unadopted(future->result_region);
        if (future->result_storage != NULL) {
            future->result_storage_free(future->result_storage);
        }
        velo_stdio_table_free(future->result_stdio);
        free(future);
    }
}

void
velo_future_forget_region(velo_future_t *future)
{
    if (future != NULL) {
        future->result_region = NULL;
    }
}

struct velo_region *
velo_future_take_region(velo_future_t *future)
{
    if (future == NULL) {
        return NULL;
    }
    struct velo_region *region = future->result_region;
    future->result_region = NULL;
    return region;
}

/* Acquire-load the published state: pairs with the release/seq_cst store in
 * future_resolve so a reader that sees a resolved state also sees value/err. */
static velo_future_state_t
future_load_state(const velo_future_t *future)
{
    return atomic_load_explicit(&future->state, memory_order_acquire);
}

bool
velo_future_is_ready(const velo_future_t *future)
{
    return future != NULL && future_load_state(future) != VELO_FUTURE_PENDING;
}

bool
velo_future_failed(const velo_future_t *future)
{
    return future != NULL && future_load_state(future) == VELO_FUTURE_FAILED;
}

int
velo_future_error(const velo_future_t *future)
{
    return (future != NULL && future_load_state(future) == VELO_FUTURE_FAILED)
               ? future->err
               : 0;
}

size_t
velo_future_get(const velo_future_t *future, void *out, size_t cap)
{
    if (!future || future_load_state(future) != VELO_FUTURE_FULFILLED) {
        return 0;
    }
    size_t n = future->size < cap ? future->size : cap;
    if (n > 0 && out != NULL) {
        memcpy(out, future->value, n);
    }
    return n;
}

size_t
velo_future_fail_detail(const velo_future_t *future, void *out, size_t cap)
{
    if (!future || future_load_state(future) != VELO_FUTURE_FAILED) {
        return 0;
    }
    size_t n = future->size < cap ? future->size : cap;
    if (n > 0 && out != NULL) {
        memcpy(out, future->value, n);
    }
    return n;
}

/* ----------------------------------------------------------------------------
 * Resolution + awaiter wakeup
 * ------------------------------------------------------------------------- */

/* Drop @p w's share of future_receive_waiters, if it is a future-OR-message
 * park. Every path that removes a registry entry calls this exactly once for
 * it. */
static void
future_waiter_forget(velo_scheduler_t *sched, const velo_future_waiter_t *w)
{
    if (w->or_receive) {
        assert(sched->future_receive_waiters > 0);
        sched->future_receive_waiters--;
    }
}

/* Re-queue one parked awaiter and drop the references the registry held for it
 * (one on the task, one on the future cell). Runs on the awaiter's home thread,
 * which owns the registry. Shared by the same-home wake and the poll. */
static void
wake_waiter(velo_scheduler_t *sched, const velo_future_waiter_t *waiter)
{
    velo_task_header_t *task = waiter->task;
    velo_future_t *future = waiter->future;
    /* The future won the race: clear any timeout flag and cancel a paired
     * timeout timer (velo_future_await_timeout) so it cannot also wake this
     * now-running task — the future-side mirror of io.c's wake. No-op for a
     * plain (untimed) await. */
    task->timed_out = 0;
    velo_scheduler_timer_cancel(sched, task);
    future_waiter_forget(sched, waiter);
    task->sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(sched, task); /* takes its own ref */
    velo_task_release(task);                /* drop the parked task ref */
    velo_future_release(future);            /* drop the parked future ref */
}

/* Wake every task parked on @p future in @p sched's registry, compacting the
 * registry over the holes. The same-home (producer == awaiters' scheduler) fast
 * path: we are already on the home thread, so wake inline. */
static void
future_wake_awaiters(velo_scheduler_t *sched, velo_future_t *future)
{
    if (!sched || sched->future_waiter_count == 0) {
        return;
    }

    int w = 0;
    for (int i = 0; i < sched->future_waiter_count; i++) {
        if (sched->future_waiters[i].future != future) {
            if (w != i) {
                sched->future_waiters[w] = sched->future_waiters[i];
            }
            w++;
            continue;
        }
        wake_waiter(sched, &sched->future_waiters[i]);
    }
    sched->future_waiter_count = w;
}

void
velo_scheduler_future_poll(velo_scheduler_t *scheduler)
{
    if (!scheduler || scheduler->future_waiter_count == 0) {
        return;
    }

    /* Scan for awaiters whose future a (possibly remote) producer has resolved
     * and wake them. The acquire-load pairs with future_resolve's release
     * store, so a resolved state also publishes value/size/err. Compact over
     * the woken holes. */
    int w = 0;
    for (int i = 0; i < scheduler->future_waiter_count; i++) {
        if (future_load_state(scheduler->future_waiters[i].future) ==
            VELO_FUTURE_PENDING) {
            if (w != i) {
                scheduler->future_waiters[w] = scheduler->future_waiters[i];
            }
            w++;
            continue;
        }
        wake_waiter(scheduler, &scheduler->future_waiters[i]);
    }
    scheduler->future_waiter_count = w;
}

bool
velo_scheduler_has_future_waiters(const velo_scheduler_t *scheduler)
{
    return scheduler != NULL && scheduler->future_waiter_count > 0;
}

bool
velo_scheduler_future_any_ready(const velo_scheduler_t *scheduler)
{
    if (!scheduler) {
        return false;
    }
    /* Read-only scan of futures' published state. A home calls it after it
     * set and fenced cond_parked, and a remote producer stamps the state,
     * fences, then reads the flag (future_wake_remote), so a resolve that
     * raced the wait predicate is seen here or broadcasts.
     */
    for (int i = 0; i < scheduler->future_waiter_count; i++) {
        if (future_load_state(scheduler->future_waiters[i].future) !=
            VELO_FUTURE_PENDING) {
            return true;
        }
    }
    return false;
}

/* Wake the awaiters' home scheduler when a remote producer resolved a future:
 * broadcast the shared work cond (breaks a deep/timed cond_wait) and signal the
 * wakeup pipe (breaks a blocking IO poll). The home's engine then drains the
 * resolved awaiter via future_poll. The broadcast, a lock on the cluster's
 * one mutex, runs only when the home is parked on the cond: its engine sets
 * cond_parked before it checks its predicates, and the fence here orders the
 * future's stamp before the read of the flag, so one of the two sees the
 * other (Dekker). */
static void
future_wake_remote(velo_scheduler_t *home)
{
    if (!home) {
        return;
    }
    atomic_thread_fence(memory_order_seq_cst);
    if (home->global_sync_mutex && home->global_work_cond &&
        atomic_load_explicit(&home->cond_parked, memory_order_seq_cst) != 0) {
        velo_mutex_lock(home->global_sync_mutex);
        velo_cond_broadcast(home->global_work_cond);
        velo_mutex_unlock(home->global_sync_mutex);
    }
    velo_scheduler_io_wakeup_signal(home);
    /* The pairless termination-group member's park: the state
     * is already stamped, so the count follows the publish as required. */
    velo_termination_notify(home);
}

/* Shared resolve path: stamp state/value once, then wake awaiters. Returns
 * false if the future was already resolved (write-once). Single-producer. */
static bool
future_resolve(velo_future_t *future, velo_future_state_t state,
               const void *data, size_t size, int err)
{
    if (!future || atomic_load_explicit(&future->state, memory_order_relaxed) !=
                       VELO_FUTURE_PENDING) {
        return false;
    }

    /* The payload is stamped in BOTH arms: a fulfilled future's value, or a
     * failed one's optional DETAIL (velo_promise_fail_detail). Writing the
     * size unconditionally is what makes a detail-less failure read back as
     * "no detail" (0) rather than as whatever size a cell happened to hold. */
    size_t n = size < VELO_CONFIG_PAYLOAD_MAX ? size : VELO_CONFIG_PAYLOAD_MAX;
    if (n > 0 && data != NULL) {
        memcpy(future->value, data, n);
    }
    future->size = n;
    if (state != VELO_FUTURE_FULFILLED) {
        future->err = err;
    }
    /* Publish the result. seq_cst (not just release) so it sits in the same
     * total order as future_park's home_sched store + state recheck: that
     * handshake guarantees either the parking awaiter sees this resolve, or the
     * home_sched load below sees the awaiter's home — so the wake is never
     * lost.
     */
    atomic_store_explicit(&future->state, state, memory_order_seq_cst);

    uint32_t home =
        atomic_load_explicit(&future->home_sched, memory_order_seq_cst);
    if (home == FUTURE_HOME_UNCLAIMED) {
        return true; /* no awaiter has parked; a later await sees resolved */
    }

    if (home == tl_velo_this_thread_scheduler_id &&
        home < VELO_CONFIG_MAX_SCHEDULERS) {
        /* The bounds test is redundant TODAY — home is UNCLAIMED or a real
         * attached id (see FUTURE_HOME_UNCLAIMED above), and UNCLAIMED returned
         * a few lines up. It is here so the safety of this index is a LOCAL
         * fact: without it the argument spans three files and two functions in
         * another translation unit, which is how it came to be believed
         * incorrectly once already. */
        future_wake_awaiters(g_velo_schedulers[home],
                             future); /* inline, same home */
    } else if (home < VELO_CONFIG_MAX_SCHEDULERS) {
        future_wake_remote(
            g_velo_schedulers[home]); /* route to the awaiters' home */
    }
    return true;
}

bool
velo_promise_fulfill(velo_future_t *future, const void *data, size_t size)
{
    return future_resolve(future, VELO_FUTURE_FULFILLED, data, size, 0);
}

bool
velo_promise_fulfill_region(velo_future_t *future, const void *data,
                            size_t size, struct velo_region *region)
{
    if (future == NULL) {
        return false;
    }
    /* BEFORE the resolve, not after: future_resolve's release-store on `state`
     * is what publishes the payload to a consumer that may be on another
     * scheduler, and this rides along with it. Stored after, a remote consumer
     * could observe a fulfilled future whose region is still NULL. */
    future->result_region = region;
    return future_resolve(future, VELO_FUTURE_FULFILLED, data, size, 0);
}

bool
velo_promise_fulfill_owned(velo_future_t *future, const void *data, size_t size,
                           void *storage, void (*storage_free)(void *storage))
{
    if (future == NULL) {
        return false;
    }
    if (future->result_storage != NULL ||
        future_load_state(future) != VELO_FUTURE_PENDING) {
        return false; /* refused: the caller keeps @p storage */
    }
    /* BEFORE the resolve, for velo_promise_fulfill_region's reason: the
     * release-store on `state` publishes the payload and this with it. */
    future->result_storage = storage;
    future->result_storage_free = storage_free;
    if (!future_resolve(future, VELO_FUTURE_FULFILLED, data, size, 0)) {
        /* Lost a race to another resolver. Benign today: nothing else
         * resolves a VM child's result future concurrently (the child is its
         * one producer), so this undoes a record nobody has read. */
        future->result_storage = NULL; /* the caller keeps @p storage */
        future->result_storage_free = NULL;
        return false;
    }
    return true;
}

bool
velo_promise_fulfill_region_owned(velo_future_t *future, const void *data,
                                  size_t size, struct velo_region *region,
                                  void *storage,
                                  void (*storage_free)(void *storage))
{
    if (future == NULL || future->result_storage != NULL ||
        future_load_state(future) != VELO_FUTURE_PENDING) {
        return false;
    }
    /* BEFORE the resolve: its release-store publishes these with the value. */
    future->result_region = region;
    future->result_storage = storage;
    future->result_storage_free = storage_free;
    if (!future_resolve(future, VELO_FUTURE_FULFILLED, data, size, 0)) {
        future->result_region = NULL;
        future->result_storage = NULL;
        future->result_storage_free = NULL;
        return false;
    }
    return true;
}

bool
velo_promise_own_storage(velo_future_t *future, void *storage,
                         void (*storage_free)(void *storage))
{
    if (future == NULL || future->result_storage != NULL ||
        future_load_state(future) != VELO_FUTURE_PENDING) {
        return false;
    }
    future->result_storage = storage;
    future->result_storage_free = storage_free;
    return true;
}

void *
velo_future_owned_storage(const velo_future_t *future)
{
    return future != NULL ? future->result_storage : NULL;
}

bool
velo_future_owned_storage_is(const velo_future_t *future,
                             void (*storage_free)(void *storage))
{
    return future != NULL && future->result_storage != NULL &&
           future->result_storage_free == storage_free;
}

void
velo_future_adopt_owned(velo_future_t *future, const void *value, size_t size)
{
    if (future == NULL || future->result_storage == NULL) {
        return;
    }
    if (value != NULL) {
        if (size > sizeof(future->value)) {
            size = sizeof(future->value);
        }
        memcpy(future->value, value, size);
        future->size = size;
    }
    future->result_storage_free(future->result_storage);
    future->result_storage = NULL;
    future->result_storage_free = NULL;
}

void
velo_future_replace_value(velo_future_t *future, const void *value, size_t size)
{
    if (future == NULL || value == NULL ||
        future_load_state(future) != VELO_FUTURE_FULFILLED ||
        future->result_storage != NULL) {
        return;
    }
    if (size > sizeof(future->value)) {
        size = sizeof(future->value);
    }
    memcpy(future->value, value, size);
    future->size = size;
}

bool
velo_promise_fail(velo_future_t *future, int err)
{
    return future_resolve(future, VELO_FUTURE_FAILED, NULL, 0, err);
}

bool
velo_promise_fail_detail(velo_future_t *future, int err, const void *detail,
                         size_t size)
{
    return future_resolve(future, VELO_FUTURE_FAILED, detail, size, err);
}

bool
velo_promise_break(velo_future_t *future)
{
    return future_resolve(future, VELO_FUTURE_FAILED, NULL, 0,
                          VELO_ERROR_FUTURE_BROKEN);
}

/* Grow the future-waiter registry if it is full (single-owner — only this
 * scheduler's thread touches it, so no lock). The first await allocates
 * VELO_CONFIG_MAX_FUTURE_WAITERS slots and it doubles beyond that, so a typical
 * load never reallocs but the count is not a hard ceiling. false on OOM.
 */
static bool
future_waiters_reserve(velo_scheduler_t *sched)
{
    if (sched->future_waiter_count < sched->future_waiter_cap) {
        return true;
    }
    int newcap = sched->future_waiter_cap == 0 ? VELO_CONFIG_MAX_FUTURE_WAITERS
                                               : sched->future_waiter_cap * 2;
    velo_future_waiter_t *grown =
        realloc(sched->future_waiters, (size_t)newcap * sizeof(*grown));
    if (grown == NULL) {
        return false;
    }
    sched->future_waiters = grown;
    sched->future_waiter_cap = newcap;
    return true;
}

/* ----------------------------------------------------------------------------
 * Await
 * ------------------------------------------------------------------------- */

/* Register @p self as an awaiter of @p future on @p sched, holding one parked
 * reference, and suspend. The caller has already verified there is room and
 * that the future is still pending. Shared by the plain and timeout awaits. */
static velo_task_status_t
future_park(velo_task_header_t *self, velo_scheduler_t *sched,
            velo_future_t *future, bool or_receive)
{
    /* Claim the future's home scheduler (the awaiters' shared home) on the
     * first await; every later awaiter must match it — they stay single-home so
     * the registry needs no lock (P2 relaxes only the producer). seq_cst
     * publish so a remote producer's seq_cst home_sched load orders against it.
     * Only the home thread writes this field, so the load+store needs no CAS.
     */
    uint32_t me = tl_velo_this_thread_scheduler_id;
    if (atomic_load_explicit(&future->home_sched, memory_order_seq_cst) ==
        FUTURE_HOME_UNCLAIMED) {
        atomic_store_explicit(&future->home_sched, me, memory_order_seq_cst);
    } else {
        assert(atomic_load_explicit(&future->home_sched,
                                    memory_order_relaxed) == me &&
               "velo_future_await: awaiters must share one scheduler");
    }

    self->timed_out = 0; /* set only if a paired timeout timer wins the race */
    velo_ref_inc(
        &self->refc); /* parked task ref, dropped on wake/cancel/fini */
    velo_future_acquire(future); /* parked future ref, keeps the cell alive
                                    until the home wakes us (producer may be
                                    remote and drop its handle meanwhile) */
    int slot = sched->future_waiter_count++;
    sched->future_waiters[slot].task = self;
    sched->future_waiters[slot].future = future;
    sched->future_waiters[slot].or_receive = or_receive;
    if (or_receive) {
        sched->future_receive_waiters++;
    }

    /* Recheck after registering: a remote producer may have resolved the future
     * between our pending-check and this registration. The seq_cst load pairs
     * with future_resolve's seq_cst state store — if it resolved, that
     * handshake guarantees we observe it here, so we unwind and re-queue
     * ourselves rather than parking on a wake that already happened. */
    if (atomic_load_explicit(&future->state, memory_order_seq_cst) !=
        VELO_FUTURE_PENDING) {
        /* Cancel a paired timeout timer (velo_future_await_timeout armed one
         * before parking) so it cannot fire on this now-resuming task after it
         * has completed — a no-op for a plain await. Mirrors wake_waiter. */
        velo_scheduler_timer_cancel(sched, self);
        velo_scheduler_future_cancel(sched, self); /* drops task+future refs */
        self->sched_state = VELO_TASK_STATUS_READY;
        velo_scheduler_queue_task(sched, self);
        return VELO_TASK_STATUS_BLOCKED;
    }

    /* A future-OR-message park waits in BLOCKED_RECEIVE, so a message wakes
     * it too (velo_task_wake_on_message then cancels this entry). */
    if (or_receive) {
        self->sched_state = VELO_TASK_STATUS_BLOCKED_RECEIVE;
        return VELO_TASK_STATUS_BLOCKED_RECEIVE;
    }
    self->sched_state = VELO_TASK_STATUS_BLOCKED;
    return VELO_TASK_STATUS_BLOCKED;
}

velo_task_status_t
velo_future_await(velo_task_header_t *self, velo_future_t *future)
{
    if (!self) {
        return VELO_TASK_STATUS_FAILURE;
    }

    if (!future) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_INVALID_ARGUMENT,
                             "velo_future_await: NULL future");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }

    /* Register on the scheduler whose thread is running this task — the one a
     * same-home producer will resolve on (matches io.c's choice of the running
     * scheduler over the task_id home bits). */
    velo_scheduler_t *sched = velo_scheduler_self();
    if (!sched) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_INVALID_ARGUMENT,
                             "velo_future_await: no running scheduler");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }

    /* Already resolved: do not park (no producer will wake us). Re-queue self
     * so the resume label runs on a fresh dispatch — like
     * velo_task_sleep_ms(0). */
    if (future_load_state(future) != VELO_FUTURE_PENDING) {
        self->sched_state = VELO_TASK_STATUS_READY;
        velo_scheduler_queue_task(sched, self);
        return VELO_TASK_STATUS_BLOCKED;
    }

    if (!future_waiters_reserve(sched)) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_FUTURE_AWAITERS_FULL,
                             "velo_future_await: future-waiter registry OOM");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }

    return future_park(self, sched, future, false);
}

velo_task_status_t
velo_future_await_timeout(velo_task_header_t *self, velo_future_t *future,
                          uint32_t timeout_ms)
{
    if (!self) {
        return VELO_TASK_STATUS_FAILURE;
    }

    if (!future) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_INVALID_ARGUMENT,
                             "velo_future_await_timeout: NULL future");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }

    velo_scheduler_t *sched = velo_scheduler_self();
    if (!sched) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_INVALID_ARGUMENT,
                             "velo_future_await_timeout: no running scheduler");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }

    /* Already resolved: deliver immediately (never timed out). */
    if (future_load_state(future) != VELO_FUTURE_PENDING) {
        self->timed_out = 0;
        self->sched_state = VELO_TASK_STATUS_READY;
        velo_scheduler_queue_task(sched, self);
        return VELO_TASK_STATUS_BLOCKED;
    }

    /* Need room in the future registry before arming anything, so a partial
     * registration never needs rolling back (grow now, not mid-registration).
     */
    if (!future_waiters_reserve(sched)) {
        VELO_RAISE_EXCEPTION(
            self, VELO_ERROR_FUTURE_AWAITERS_FULL,
            "velo_future_await_timeout: future-waiter registry OOM");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }
    /* Arm the timer first: it is the one that can still fail (capacity), and it
     * leaves nothing to undo if it does (mirrors velo__io_wait_timeout). */
    if (!velo_scheduler_timer_try_arm(sched, self, timeout_ms)) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_TIMERS_FULL,
                             "velo_future_await_timeout: timer heap OOM");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }

    /* Park on the future. Whichever fires first — fulfill or the timer drain —
     * wakes the task and cancels the other: future_wake_awaiters cancels the
     * timer (and clears timed_out); velo_scheduler_timer_drain cancels this
     * waiter (and sets timed_out). On resume, velo_task_timed_out tells them
     * apart. */
    return future_park(self, sched, future, false);
}

velo_task_status_t
velo_future_await_receive(velo_task_header_t *self, velo_future_t *future,
                          uint32_t timeout_ms)
{
    if (!self) {
        return VELO_TASK_STATUS_FAILURE;
    }
    /* A LIGHT task can never be a message target: the future (+ timer) wait
     * is the whole park, as velo__io_wait_receive degrades. */
    if (velo_task_mailbox_of(self) == NULL) {
        return timeout_ms == 0
                   ? velo_future_await(self, future)
                   : velo_future_await_timeout(self, future, timeout_ms);
    }
    if (!future) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_INVALID_ARGUMENT,
                             "velo_future_await_receive: NULL future");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }

    velo_scheduler_t *sched = velo_scheduler_self();
    if (!sched) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_INVALID_ARGUMENT,
                             "velo_future_await_receive: no running scheduler");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }

    /* Already resolved: deliver at once (never timed out). */
    if (future_load_state(future) != VELO_FUTURE_PENDING) {
        self->timed_out = 0;
        self->sched_state = VELO_TASK_STATUS_READY;
        velo_scheduler_queue_task(sched, self);
        return VELO_TASK_STATUS_BLOCKED;
    }

    /* Room in the registry first, then the timer (the one that can still fail
     * and leaves nothing to undo): velo_future_await_timeout's order. */
    if (!future_waiters_reserve(sched)) {
        VELO_RAISE_EXCEPTION(
            self, VELO_ERROR_FUTURE_AWAITERS_FULL,
            "velo_future_await_receive: future-waiter registry OOM");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }
    if (timeout_ms != 0 &&
        !velo_scheduler_timer_try_arm(sched, self, timeout_ms)) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_TIMERS_FULL,
                             "velo_future_await_receive: timer heap OOM");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }

    /* Whichever comes first wakes the task and cancels the others: a resolve
     * (wake_waiter cancels the timer), a message (velo_task_wake_on_message
     * cancels the timer and this entry), the timer (its drain cancels this
     * entry and sets timed_out). */
    return future_park(self, sched, future, true);
}

/* ----------------------------------------------------------------------------
 * Scheduler-side registry plumbing (mirrors velo_scheduler_io_cancel / _fini)
 * ------------------------------------------------------------------------- */

void
velo_scheduler_future_cancel(velo_scheduler_t *scheduler,
                             velo_task_header_t *task)
{
    if (!scheduler || !task || scheduler->future_waiter_count == 0) {
        return;
    }

    /* A task has at most one outstanding await; find it, compact the array down
     * over the hole, and drop the parked references (task + future cell). */
    for (int i = 0; i < scheduler->future_waiter_count; i++) {
        if (scheduler->future_waiters[i].task != task) {
            continue;
        }
        velo_future_t *future = scheduler->future_waiters[i].future;
        future_waiter_forget(scheduler, &scheduler->future_waiters[i]);
        int last = --scheduler->future_waiter_count;
        if (i != last) {
            scheduler->future_waiters[i] = scheduler->future_waiters[last];
        }
        velo_task_release(task);
        velo_future_release(future);
        return;
    }
}

void
velo_scheduler_future_fini(velo_scheduler_t *scheduler)
{
    if (!scheduler) {
        return;
    }

    /* Release the references held for tasks still parked awaiting a future (one
     * on the task, one on the future cell). They are off every ready queue, so
     * this is their only release path at teardown (the scheduler's drain loop
     * would otherwise miss them). */
    for (int i = 0; i < scheduler->future_waiter_count; i++) {
        velo_task_header_t *task = scheduler->future_waiters[i].task;
        /* Registry first — the dec below may FREE the task, and the guard
         * inside reads its task_id. See the note in velo_scheduler_io_fini
         * (backlog #64). */
        velo_task_unregister_task(task);
        /* Cut the JOIN-PIN cycle before the releases below: a nursery owner
         * parked here (an `await` inside an open scope) is pinned by its own
         * nursery, and nothing can ever run its `terminate:` to fini it. Safe
         * at this position — the park reference dropped below still holds the
         * memory through the walk. */
        velo_nursery_teardown_scopes(task);
        /* Also release an unwinding reference: velo_task_destroy is never
         * called on a parked task, so this is its only release path. */
        velo_task_release_unwinding(task);
        velo_task_release(task);
        velo_future_release(scheduler->future_waiters[i].future);
    }
    free(scheduler->future_waiters);
    scheduler->future_waiters = NULL;
    scheduler->future_waiter_count = 0;
    scheduler->future_waiter_cap = 0;
    scheduler->future_receive_waiters = 0;
}
