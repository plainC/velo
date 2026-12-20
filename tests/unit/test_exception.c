/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_exception.c
 * @brief Unit tests for the task exception system.
 *
 * The exception frame is no longer embedded in the task header
 * (docs/task-storage-spec.md): a raise writes the *active* frame
 * (velo_task_exception_frame() — the running task's retained frame, or the
 * per-thread fallback), and it is read back through velo_task_exception(task).
 * These tasks are driven directly (no scheduler), so they use the fallback;
 * setUp clears it for per-test isolation.
 */

#include <stddef.h>
#include <string.h>

#include "velo/core/internal.h"
#include "velo/scheduler.h"
#include "velo/task.h"

#include "unity.h"

/* Custom test payload structure */
typedef struct {
    velo_task_header_t header;
    bool trigger_error;
    int error_line;
} exception_mock_task_t;

void
setUp(void)
{
    /* Isolate tests: the directly-driven tasks below share the per-thread
     * fallback frame, so start each test with it cleared. */
    memset(velo_task_exception_frame(), 0, sizeof(velo_task_error_t));
}
void
tearDown(void)
{
}

/**
 * @brief Mock task callback that raises an exception if triggered.
 */
static velo_task_status_t
mock_faulty_task_run(velo_task_header_t *self)
{
    exception_mock_task_t *task =
        VELO_CONTAINER_OF(self, exception_mock_task_t, header);

    if (task->trigger_error) {
        /* Invoke the zero-allocation exception helper macro */
        task->error_line = __LINE__ + 1; // do not move!!
        VELO_RAISE_EXCEPTION(self, 503, "Type error");
        return VELO_TASK_STATUS_FAILURE;
    }

    return VELO_TASK_STATUS_SUCCESS;
}

/**
 * @brief Unit test verifying exception serialization details and metadata
 *        tracking.
 */
void
test_task_exception_raises_and_serializes_correctly(void)
{
    exception_mock_task_t mock_task = {.trigger_error = true};
    velo_task_header_init(&mock_task.header, 42, mock_faulty_task_run);

    /* 2. Execute the task callback function */
    velo_task_status_t outcome = mock_task.header.run_fn(&mock_task.header);

    /* 3. Assertions checking exception framework handoff */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, outcome);

    /* The raise landed in the active frame; read it back through the accessor.
     */
    const velo_task_error_t *exc = velo_task_exception(&mock_task.header);
    TEST_ASSERT_EQUAL_INT(503, exc->error_code);

    /* Verify filename tracking captured this specific file path string */
    TEST_ASSERT_NOT_NULL(exc->error_file);
    TEST_ASSERT_TRUE(strstr(exc->error_file, "test_exception.c") != NULL);

    TEST_ASSERT_TRUE(exc->error_line == (uint32_t)mock_task.error_line);
#if !VELO_CONFIG_TINY
    TEST_ASSERT_EQUAL_STRING("Type error", exc->error_msg);
#endif
}

/**
 * @brief Unit test ensuring a successful task does not write the exception
 *        frame (it stays as setUp left it — cleared).
 */
void
test_successful_task_leaves_exception_frame_empty(void)
{
    exception_mock_task_t mock_task = {0};
    velo_task_header_init(&mock_task.header, 42, mock_faulty_task_run);

    velo_task_status_t outcome = mock_task.header.run_fn(&mock_task.header);

    /* Assertions checking default blank structural integrity */
    const velo_task_error_t *exc = velo_task_exception(&mock_task.header);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, outcome);
    TEST_ASSERT_EQUAL_INT(0, exc->error_code);
    TEST_ASSERT_EQUAL_INT(0, exc->error_line);
    TEST_ASSERT_NULL(exc->error_file);
    TEST_ASSERT_EQUAL_STRING(
        "", velo_task_get_error_msg((velo_task_header_t *)&mock_task));
}

void
test_raise_exception_with_null_message_is_safe(void)
{
    velo_task_header_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    VELO_RAISE_EXCEPTION(&hdr, VELO_ERROR_GENERIC, NULL);
    const velo_task_error_t *exc = velo_task_exception(&hdr);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_GENERIC, exc->error_code);
    TEST_ASSERT_NOT_NULL(exc->error_file);
#if !VELO_CONFIG_TINY
    TEST_ASSERT_EQUAL_STRING("", exc->error_msg);
#endif
}

void
test_raise_exception_message_truncates_at_64_bytes(void)
{
    velo_task_header_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    /* 70 characters — error_msg buffer is 64 bytes so snprintf caps at 63. */
    const char *long_msg = "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
                           "AAAAAAAAAAAAAAAAAAA";
    VELO_RAISE_EXCEPTION(&hdr, VELO_ERROR_GENERIC, long_msg);
#if !VELO_CONFIG_TINY
    TEST_ASSERT_EQUAL_INT(63,
                          (int)strlen(velo_task_exception(&hdr)->error_msg));
#endif
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_task_exception_raises_and_serializes_correctly);
    RUN_TEST(test_successful_task_leaves_exception_frame_empty);
    RUN_TEST(test_raise_exception_with_null_message_is_safe);
    RUN_TEST(test_raise_exception_message_truncates_at_64_bytes);
    return UNITY_END();
}
