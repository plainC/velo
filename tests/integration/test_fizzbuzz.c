/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <stdint.h>

#include "velo/velo.h" // Public API

#include "unity.h"

#define MAX_ITERATIONS 15000

// Define the concrete task structure
typedef struct {
    velo_task_header_t header; // Polymorphic base header
    uint64_t current_value;    // Custom generator state
    uint32_t iteration_count;  // Total steps taken
} collatz_task_t;

void
setUp(void)
{
}
void
tearDown(void)
{
}

// The polymorphic run_fn callback matching your interface
velo_task_status_t
collatz_generator_run(velo_task_header_t *self)
{
    // Recover the concrete task context using your container macro
    collatz_task_t *task = VELO_CONTAINER_OF(self, collatz_task_t, header);

    task->iteration_count++;

    // Stop condition: sequence hit the end loop or reached our test limit
    if (task->current_value <= 1 || task->iteration_count >= MAX_ITERATIONS) {
        self->user_state = 1; // Mark completion in user-visible state
        return VELO_TASK_STATUS_SUCCESS;
    }

    // Compute the next step in the Collatz sequence
    if (task->current_value % 2 == 0) {
        task->current_value /= 2;
    } else {
        task->current_value = (3 * task->current_value) + 1;
    }

    // Yield execution back to the system
    return VELO_TASK_STATUS_YIELD;
}

// Pure mathematical reference function (runs instantly in the test loop)
uint64_t
get_next_collatz_reference(uint64_t val)
{
    if (val % 2 == 0)
        return val / 2;
    return (3 * val) + 1;
}

void
test_generator_integration(void)
{
    collatz_task_t generator_task = {.current_value = 7, .iteration_count = 0};
    velo_task_header_init(&generator_task.header, 1, collatz_generator_run);

    uint32_t safety_loop_count = 0;

    // Run the loop for thousands of iterations
    while (generator_task.header.user_state == 0 &&
           safety_loop_count < MAX_ITERATIONS) {
        // 1. Capture the value BEFORE the task runs
        uint64_t expected_next =
            get_next_collatz_reference(generator_task.current_value);

        // 2. Fire the scheduler execution step
        velo_task_status_t status =
            generator_task.header.run_fn(&generator_task.header);

        // 3. CRITICAL VALIDATION: Check the value IMMEDIATELY after execution
        if (generator_task.current_value > 1 &&
            status == VELO_TASK_STATUS_YIELD) {
            TEST_ASSERT_EQUAL_UINT64_MESSAGE(
                expected_next, generator_task.current_value,
                "State corruption detected during task yield switch!");
        }

        safety_loop_count++;
    }

    // Final sanity checks
    TEST_ASSERT_EQUAL_UINT32(1, generator_task.header.user_state);
    TEST_ASSERT_EQUAL_UINT64(1, generator_task.current_value);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_generator_integration);
    return UNITY_END();
}
