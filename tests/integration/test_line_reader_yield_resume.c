/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_line_reader_yield_resume.c
 * @brief Integration test: line-by-line text processing via yield-resume.
 *
 * Drives a stackless coroutine task through the real engine + scheduler
 * pipeline. The task processes input text one line at a time, yielding
 * after each line to preserve state across scheduler entries.
 *
 * Demonstrates the loop idiom where the same resume state is visited
 * repeatedly: plain VELO_TASK_YIELD (not VELO_TASK_YIELD_RESUME) loops
 * back to the same resume point.
 */

#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/core/sync.h"
#include "velo/engine.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"

#include "unity.h"

/* ========================================================================== */
/* Line reader task                                                           */
/* ========================================================================== */

typedef struct {
    velo_task_header_t header;
    const char *input;        /* Input text to process (read-only) */
    size_t pos;               /* Current position in input */
    uint32_t line_count;      /* Number of lines processed */
    uint32_t word_count;      /* Total words across all lines */
    uint32_t total_chars;     /* Total non-whitespace characters */
    uint32_t scheduler_steps; /* Number of times we resumed at PROCESS_LINE */
} line_reader_task_t;

VELO_TASK_STATES_2(READER_INIT, READER_PROCESS_LINE);

static velo_task_status_t
line_reader_task_run(velo_task_header_t *self)
{
    line_reader_task_t *task =
        VELO_CONTAINER_OF(self, line_reader_task_t, header);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
YIELD:
    VELO_TASK_READY_ENTER_2(self, READER_INIT, READER_PROCESS_LINE);

READER_INIT_label:
    if (!task->input) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_INVALID_ARGUMENT, "No input");
        VELO_TASK_FAIL(self);
    }

    task->pos = 0;
    task->line_count = 0;
    task->word_count = 0;
    task->total_chars = 0;
    task->scheduler_steps = 0;

    if (task->input[0] == '\0') {
        /* Empty input: succeed immediately */
        VELO_TASK_SUCCEED(self);
    }

    VELO_TASK_YIELD_RESUME(self, READER_PROCESS_LINE);

    /* READER_PROCESS_LINE_label: process one line, then loop back with
     * plain VELO_TASK_YIELD until we reach EOF. One line per scheduler
     * entry. */
    {
        /* Extract the current line */
        const char *line_start = &task->input[task->pos];
        const char *line_end = strchr(line_start, '\n');
        if (!line_end) {
            line_end = strchr(line_start, '\0');
        }

        size_t line_len = line_end - line_start;

        /* Count words in this line: contiguous non-whitespace sequences */
        uint32_t line_words = 0;
        bool in_word = false;
        for (size_t i = 0; i < line_len; i++) {
            if (!isspace((unsigned char)line_start[i])) {
                if (!in_word) {
                    line_words++;
                    in_word = true;
                }
                task->total_chars++;
            } else {
                in_word = false;
            }
        }

        task->word_count += line_words;
        task->line_count++;

        /* Advance to the next line */
        if (*line_end == '\n') {
            task->pos += line_len + 1;
        } else {
            task->pos += line_len;
        }

        task->scheduler_steps++;
    }

    /* If we haven't reached EOF, loop back to READER_PROCESS_LINE_label */
    if (task->input[task->pos] != '\0') {
        VELO_TASK_YIELD(self);
    }

    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

/* ========================================================================== */
/* Harness: run one line_reader task through the real engine + scheduler     */
/* ========================================================================== */

static line_reader_task_t *
run_line_reader_task(const char *input)
{
    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);
    scheduler->quantum_ticks = 4;

    velo_mutex_t *mutex = velo_mutex_create();
    velo_cond_t *cond = velo_cond_create();
    scheduler->global_sync_mutex = mutex;
    scheduler->global_work_cond = cond;

    velo_worker_attach(scheduler);
    velo_engine_t *engine = velo_engine_create(scheduler, 1, 0);
    TEST_ASSERT_NOT_NULL(engine);

    line_reader_task_t *task =
        (line_reader_task_t *)calloc(1, sizeof(line_reader_task_t));
    TEST_ASSERT_NOT_NULL(task);

    velo_task_header_init(&task->header, 4, line_reader_task_run);
    task->input = input;

    /* header_init leaves sched_state at INIT; the entry dispatcher only
     * accepts READY (first run) or YIELD (re-entries). */
    task->header.sched_state = VELO_TASK_STATUS_READY;

    velo_scheduler_queue_task(scheduler, &task->header);
    velo_engine_run(engine);

    velo_engine_destroy(engine);
    velo_scheduler_destroy(scheduler);
    velo_mutex_destroy(mutex);
    velo_cond_destroy(cond);

    return task;
}

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* ========================================================================== */
/* Tests */
/* ========================================================================== */

void
test_empty_input_completes_in_init(void)
{
    line_reader_task_t *task = run_line_reader_task("");

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, task->header.sched_state);
    TEST_ASSERT_EQUAL_UINT32(0, task->line_count);
    TEST_ASSERT_EQUAL_UINT32(0, task->word_count);
    TEST_ASSERT_EQUAL_UINT32(0, task->total_chars);
    TEST_ASSERT_EQUAL_UINT32(0, task->scheduler_steps);

    free(task);
}

void
test_single_line_no_words(void)
{
    line_reader_task_t *task = run_line_reader_task("   \n");

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, task->header.sched_state);
    TEST_ASSERT_EQUAL_UINT32(1, task->line_count);
    TEST_ASSERT_EQUAL_UINT32(0, task->word_count);
    TEST_ASSERT_EQUAL_UINT32(0, task->total_chars);
    TEST_ASSERT_EQUAL_UINT32(1, task->scheduler_steps);

    free(task);
}

void
test_single_line_with_words(void)
{
    line_reader_task_t *task = run_line_reader_task("hello world\n");

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, task->header.sched_state);
    TEST_ASSERT_EQUAL_UINT32(1, task->line_count);
    TEST_ASSERT_EQUAL_UINT32(2, task->word_count);
    TEST_ASSERT_EQUAL_UINT32(10, task->total_chars); /* hello + world = 10 */
    TEST_ASSERT_EQUAL_UINT32(1, task->scheduler_steps);

    free(task);
}

void
test_multiple_lines_one_per_step(void)
{
    const char *input = "foo bar\nbaz\nqux quux quuz\n";
    line_reader_task_t *task = run_line_reader_task(input);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, task->header.sched_state);

    /* 3 lines: "foo bar", "baz", "qux quux quuz" */
    TEST_ASSERT_EQUAL_UINT32(3, task->line_count);

    /* Word counts: 2 + 1 + 3 = 6 */
    TEST_ASSERT_EQUAL_UINT32(6, task->word_count);

    /* Character counts: foo(3)+bar(3)+baz(3)+qux(3)+quux(4)+quuz(4) = 20 chars
     */
    TEST_ASSERT_EQUAL_UINT32(20, task->total_chars);

    /* 3 scheduler steps, one per line */
    TEST_ASSERT_EQUAL_UINT32(3, task->scheduler_steps);

    free(task);
}

void
test_line_without_final_newline(void)
{
    const char *input = "alpha beta";
    line_reader_task_t *task = run_line_reader_task(input);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, task->header.sched_state);
    TEST_ASSERT_EQUAL_UINT32(1, task->line_count);
    TEST_ASSERT_EQUAL_UINT32(2, task->word_count);
    TEST_ASSERT_EQUAL_UINT32(9, task->total_chars); /* alpha + beta = 9 */
    TEST_ASSERT_EQUAL_UINT32(1, task->scheduler_steps);

    free(task);
}

void
test_multiple_words_per_line(void)
{
    const char *input = "one two three\nfour five\n";
    line_reader_task_t *task = run_line_reader_task(input);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, task->header.sched_state);
    TEST_ASSERT_EQUAL_UINT32(2, task->line_count);
    TEST_ASSERT_EQUAL_UINT32(5, task->word_count); /* 3 + 2 */
    TEST_ASSERT_EQUAL_UINT32(
        19, task->total_chars); /* onetwothree(11)+fourfive(8) = 19 */
    TEST_ASSERT_EQUAL_UINT32(2, task->scheduler_steps);

    free(task);
}

void
test_mixed_whitespace(void)
{
    const char *input = "a  \t  b\n  c  \n";
    line_reader_task_t *task = run_line_reader_task(input);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, task->header.sched_state);
    TEST_ASSERT_EQUAL_UINT32(2, task->line_count);
    TEST_ASSERT_EQUAL_UINT32(3, task->word_count); /* a, b, c */
    TEST_ASSERT_EQUAL_UINT32(3, task->total_chars);
    TEST_ASSERT_EQUAL_UINT32(2, task->scheduler_steps);

    free(task);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_empty_input_completes_in_init);
    RUN_TEST(test_single_line_no_words);
    RUN_TEST(test_single_line_with_words);
    RUN_TEST(test_multiple_lines_one_per_step);
    RUN_TEST(test_line_without_final_newline);
    RUN_TEST(test_multiple_words_per_line);
    RUN_TEST(test_mixed_whitespace);
    return UNITY_END();
}
