/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_task_storage.c
 * @brief The canonical task storage-spec reference (backlog #1 / P1).
 *
 * The citable, compiled, sanitiser-clean worked example for the declarative
 * per-task storage spec (docs/task-storage-spec.md). A task declares a
 * task-lifetime arena in VELO_TASK_INFO (.storage); the runtime provisions it
 * on first dispatch, reaches it via velo_task_arena_self(), and frees it at
 * teardown. The point it proves — and the reason a task arena is more usable
 * than the slice-scoped scheduler arena — is that an allocation from it
 * **survives a yield**:
 *
 *   1. Declare `.storage.arena_chunk_size` in VELO_TASK_INFO. Provisioning is
 *      automatic (folded into the VELO_TASK_ENTRY dispatch); no embedding, no
 *      header growth per capability.
 *   2. Reach it with velo_task_arena_self() from inside the run_fn (only valid
 *      on a scheduler thread).
 *   3. An allocation made before a yield is still valid after it — unlike the
 *      slice-reset scheduler arena.
 *   4. Each task gets its own arena (isolation); the runtime frees it at
 *      teardown (no leak — see the valgrind run).
 */

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "velo/arena.h"
#include "velo/macros.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"

#include "unity.h"

#define STORE_TASK_TYPE 'S'
#define STORE_SENTINEL 0x5EED

VELO_TASK_STATES_2(TS_ALLOC, TS_CHECK);

typedef struct {
    velo_task_header_t header;
    int *persisted;          /* a pointer INTO the task arena, set pre-yield */
    velo_arena_t *seen;      /* the arena pointer (for the isolation check)  */
    bool persisted_survived; /* set post-yield: the value + ptr held         */
    bool done;
} store_task_t;

static velo_task_status_t
store_run(velo_task_header_t *self)
{
    store_task_t *t = VELO_CONTAINER_OF(self, store_task_t, header);

    VELO_TASK_INFO(0, 1, 0, "store-ref", "task storage-spec reference",
                   .storage = {.arena_chunk_size = 1024});
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
YIELD:
    VELO_TASK_READY_ENTER_2(self, TS_ALLOC, TS_CHECK);

TS_ALLOC_label: {
    /* The runtime provisioned the arena from .storage before this ran. */
    velo_arena_t *a = velo_task_arena_self();
    TEST_ASSERT_NOT_NULL(a);
    t->seen = a;
    t->persisted = velo_arena_alloc(a, sizeof(int));
    TEST_ASSERT_NOT_NULL(t->persisted);
    *t->persisted = STORE_SENTINEL;
}
    self->user_state = TS_CHECK;
    return VELO_TASK_STATUS_YIELD; /* park; re-queued next slice */

TS_CHECK_label: {
    /* Same arena, and the pre-yield allocation still holds its value — a task
     * arena persists across yields where the scheduler (slice) arena would not.
     */
    velo_arena_t *a = velo_task_arena_self();
    t->persisted_survived = (a == t->seen) && (t->persisted != NULL) &&
                            (*t->persisted == STORE_SENTINEL) &&
                            (velo_arena_used(a) >= sizeof(int));
    t->done = true;
}
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

void
setUp(void)
{
    velo_scheduler_reset_ids();
}

void
tearDown(void)
{
}

/* Drive a task to completion on a single owner scheduler. */
static void
run_to_done(velo_scheduler_t *owner, const store_task_t *t)
{
    for (int slice = 0; slice < 8 && !t->done; slice++) {
        velo_scheduler_as_coroutine_run(&owner->header);
    }
}

void
test_task_arena_persists_across_yield(void)
{
    velo_scheduler_t *owner = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(owner);
    velo_worker_attach(owner);

    store_task_t task = {0};
    velo_task_header_init(&task.header, STORE_TASK_TYPE, store_run);
    task.header.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(owner, &task.header);

    run_to_done(owner, &task);

    TEST_ASSERT_TRUE(task.done);
    TEST_ASSERT_TRUE(task.persisted_survived); /* alloc survived the yield */
    /* The runtime freed the block at teardown (SUCCESS path); nothing leaks
     * (see valgrind), and the dispatch bracket restored the thread-local. */
    TEST_ASSERT_NULL(velo_task_arena_self());

    velo_scheduler_destroy(owner);
}

void
test_each_task_gets_its_own_arena(void)
{
    velo_scheduler_t *owner = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(owner);
    velo_worker_attach(owner);

    store_task_t a = {0};
    store_task_t b = {0};
    velo_task_header_init(&a.header, STORE_TASK_TYPE, store_run);
    velo_task_header_init(&b.header, STORE_TASK_TYPE, store_run);
    a.header.sched_state = VELO_TASK_STATUS_READY;
    b.header.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(owner, &a.header);
    velo_scheduler_queue_task(owner, &b.header);

    for (int slice = 0; slice < 8 && !(a.done && b.done); slice++) {
        velo_scheduler_as_coroutine_run(&owner->header);
    }

    TEST_ASSERT_TRUE(a.done && b.done);
    TEST_ASSERT_NOT_NULL(a.seen);
    TEST_ASSERT_NOT_NULL(b.seen);
    TEST_ASSERT_TRUE(a.seen != b.seen); /* per-task isolation */
    TEST_ASSERT_TRUE(a.persisted_survived && b.persisted_survived);

    velo_scheduler_destroy(owner);
}

/* A task that declares a retained exception frame and raises into it. */
typedef struct {
    velo_task_header_t header;
} exc_task_t;

static velo_task_status_t
exc_run(velo_task_header_t *self)
{
    VELO_TASK_INFO(0, 1, 0, "exc-ref", "retained exception frame",
                   .storage = {.exception = true});
    VELO_TASK_ENTRY_1(self, READY);
READY:
    VELO_RAISE_EXCEPTION(self, 777, "retained boom");
    return VELO_TASK_STATUS_FAILURE;
terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

void
test_opt_in_exception_frame_is_retained(void)
{
    velo_scheduler_reset_ids();
    velo_scheduler_t *owner = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(owner);
    velo_worker_attach(owner);

    exc_task_t t = {0};
    velo_task_header_init(&t.header, 'E', exc_run);
    t.header.sched_state = VELO_TASK_STATUS_READY;

    /* Drive directly (not via the scheduler, which would destroy a FAILURE'd
     * task before we could inspect it). The ENTRY hook provisions the storage
     * + retained frame and points the active frame at it, so the raise lands in
     * the retained frame. */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, t.header.run_fn(&t.header));

    /* The error is retained in the task's own block, distinct from the
     * per-thread fallback. */
    TEST_ASSERT_NOT_NULL(t.header.storage);
    TEST_ASSERT_NOT_NULL(t.header.storage->exception);
    TEST_ASSERT_EQUAL_PTR(t.header.storage->exception,
                          velo_task_exception(&t.header));
    TEST_ASSERT_EQUAL_INT(777, velo_task_exception(&t.header)->error_code);

    /* The scheduler restores the active frame after each dispatch; simulate
     * that, then raise elsewhere — the retained frame must be untouched. */
    tl_velo_exception_frame = NULL;
    velo_task_header_t other;
    memset(&other, 0, sizeof(other));
    VELO_RAISE_EXCEPTION(&other, 111, "transient"); /* hits the fallback */
    TEST_ASSERT_EQUAL_INT(777, t.header.storage->exception->error_code);
    TEST_ASSERT_EQUAL_INT(111, velo_task_exception_frame()->error_code);

    velo_task_storage_release(&t.header);
    velo_scheduler_destroy(owner);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_task_arena_persists_across_yield);
    RUN_TEST(test_each_task_gets_its_own_arena);
    RUN_TEST(test_opt_in_exception_frame_is_retained);
    return UNITY_END();
}
