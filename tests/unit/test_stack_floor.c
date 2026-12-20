/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_stack_floor.c
 * @brief The per-thread stack floor (velo/stack_floor.h), on every platform's
 *        arm: it is unset on a fresh thread, set from the thread's own stack
 *        by velo_stack_floor_init and by velo_worker_attach, keeps its first
 *        answer, and a recursion that asks it stops before the stack ends.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "velo/config.h"
#include "velo/core/thread.h"
#include "velo/scheduler.h"
#include "velo/stack_floor.h"
#include "velo/task_pipeline.h"

#include "unity.h"

#define SMALL_STACK ((size_t)1024 * 1024)

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* What a probe thread saw; the asserts run on the test's thread. */
typedef struct {
    uintptr_t floor_before;
    uintptr_t floor_after;
    uintptr_t floor_again;
    uintptr_t frame;
    bool reached_at_entry;
    size_t depth;
    bool reached_in_recursion;
} probe_t;

static void *
probe_init(void *arg)
{
    probe_t *p = arg;
    p->floor_before = tl_velo_stack_floor;
    velo_stack_floor_init();
    p->floor_after = tl_velo_stack_floor;
    p->frame = velo_stack_frame_address();
    p->reached_at_entry = velo_stack_floor_reached();
    velo_stack_floor_init();
    p->floor_again = tl_velo_stack_floor;
    return NULL;
}

static void
run_probe(void *(*body)(void *), probe_t *p, size_t stack_bytes)
{
    memset(p, 0, sizeof(*p));
    velo_thread_t thread;
    TEST_ASSERT_EQUAL_INT(
        0, velo_thread_spawn_sized(&thread, body, p, stack_bytes));
    TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&thread));
}

/* The floor sits below the frame, inside the stack, with the margin above
 * the stack's end: the distance from a frame near the top to the floor is
 * the stack less the margin, give or take what the thread start used and,
 * on macOS, the guard pages the reported size counts. */
static void
assert_floor_fits(const probe_t *p, size_t stack_bytes)
{
    size_t margin = stack_bytes / 4 < VELO_STACK_FLOOR_MARGIN_BYTES
                        ? stack_bytes / 4
                        : VELO_STACK_FLOOR_MARGIN_BYTES;
    TEST_ASSERT_TRUE(p->floor_after != 0);
    TEST_ASSERT_TRUE(p->floor_after < p->frame);
    uintptr_t room = p->frame - p->floor_after;
    TEST_ASSERT_TRUE(room <= stack_bytes - margin + (size_t)64 * 1024);
    TEST_ASSERT_TRUE(room >= stack_bytes - margin - (size_t)64 * 1024);
}

void
test_a_fresh_thread_has_no_floor_and_init_sets_it(void)
{
    probe_t p;
    run_probe(probe_init, &p, SMALL_STACK);
    TEST_ASSERT_TRUE(p.floor_before == 0);
    assert_floor_fits(&p, SMALL_STACK);
    TEST_ASSERT_FALSE(p.reached_at_entry);
    TEST_ASSERT_TRUE(p.floor_again == p.floor_after);
}

void
test_a_scheduler_sized_thread_gets_the_scheduler_stack(void)
{
    probe_t p;
    run_probe(probe_init, &p, VELO_CONFIG_SCHEDULER_STACK_BYTES);
    assert_floor_fits(&p, VELO_CONFIG_SCHEDULER_STACK_BYTES);
}

/* About a kilobyte per frame; volatile so no level is folded away. */
static size_t
recurse_to_floor(size_t depth, bool *reached)
{
    volatile char pad[1024];
    pad[0] = (char)depth;
    if (velo_stack_floor_reached()) {
        *reached = true;
        return depth;
    }
    if (depth > 100000) {
        return depth;
    }
    /* Written after the call, so the frame is live across it: no tail call
     * folds the recursion into a loop. */
    size_t got = recurse_to_floor(depth + 1, reached);
    pad[1] = (char)got;
    return got;
}

static void *
probe_recurse(void *arg)
{
    probe_t *p = arg;
    velo_stack_floor_init();
    p->floor_after = tl_velo_stack_floor;
    p->depth = recurse_to_floor(0, &p->reached_in_recursion);
    return NULL;
}

void
test_a_recursion_that_asks_stops_before_the_stack_ends(void)
{
    probe_t p;
    run_probe(probe_recurse, &p, SMALL_STACK);
    TEST_ASSERT_TRUE(p.floor_after != 0);
    TEST_ASSERT_TRUE(p.reached_in_recursion);
    /* A 1 MiB stack holds at most a thousand kilobyte frames. */
    TEST_ASSERT_TRUE(p.depth > 100);
    TEST_ASSERT_TRUE(p.depth < 1024);
}

static void *
probe_attach(void *arg)
{
    probe_t *p = arg;
    p->floor_before = tl_velo_stack_floor;
    velo_scheduler_t *sched = velo_scheduler_create();
    if (sched == NULL) {
        return NULL;
    }
    velo_worker_attach(sched);
    p->floor_after = tl_velo_stack_floor;
    p->frame = velo_stack_frame_address();
    velo_worker_detach(sched);
    p->floor_again = tl_velo_stack_floor;
    velo_scheduler_destroy(sched);
    return NULL;
}

void
test_binding_a_scheduler_sets_the_floor(void)
{
    velo_scheduler_reset_ids();
    probe_t p;
    run_probe(probe_attach, &p, SMALL_STACK);
    TEST_ASSERT_TRUE(p.floor_before == 0);
    assert_floor_fits(&p, SMALL_STACK);
    /* The stack outlives the binding, and so does its floor. */
    TEST_ASSERT_TRUE(p.floor_again == p.floor_after);
}

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_a_fresh_thread_has_no_floor_and_init_sets_it);
    RUN_TEST(test_a_scheduler_sized_thread_gets_the_scheduler_stack);
    RUN_TEST(test_a_recursion_that_asks_stops_before_the_stack_ends);
    RUN_TEST(test_binding_a_scheduler_sets_the_floor);

    return UNITY_END();
}
