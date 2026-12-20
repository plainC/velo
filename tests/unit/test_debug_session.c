/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/*
 * The `debug` rows answer through velo/lang/debug_session.h, whose table a
 * program with no VM never installs. A program must not see which side of that
 * seam it is on, so every row's answer with NO table has to be what the real
 * session answers when detached. Tested in one order only: the first snapshot
 * has to run before anything in the process attaches.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/debuglang.h"
#include "velo/lang/vmdebug.h"

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

#define ROWS_MAX 64

/* A bit pattern per row, so a NaN compares equal to itself. */
static size_t
snapshot(uint64_t *rows)
{
    size_t n = 0;
    size_t len = 77;
#define INT_ROW(call) rows[n++] = (uint64_t)(int64_t)(call)
#define FLOAT_ROW(call)                                                        \
    do {                                                                       \
        double d_ = (call);                                                    \
        memcpy(&rows[n++], &d_, sizeof d_);                                    \
    } while (0)
    INT_ROW(velo_debuglang_attached());
    INT_ROW(velo_debuglang_break_set_bytes("5", 1));
    INT_ROW(velo_debuglang_break_clear_all());
    INT_ROW(velo_debuglang_break_count());
    INT_ROW(velo_debuglang_break_line(0));
    INT_ROW(velo_debuglang_break_path_bytes(0, &len) != NULL);
    INT_ROW(len);
    INT_ROW(velo_debuglang_break_clear_others());
    INT_ROW(velo_debuglang_interrupt());
    INT_ROW(velo_debuglang_stopped());
    INT_ROW(velo_debuglang_stop_task_id());
    INT_ROW(velo_debuglang_stop_line());
    INT_ROW(velo_debuglang_stop_col());
    INT_ROW(velo_debuglang_stop_nframes());
    INT_ROW(velo_debuglang_stop_reason());
    INT_ROW(velo_debuglang_stop_path_len());
    INT_ROW(velo_debuglang_stop_path_byte(0));
    INT_ROW(velo_debuglang_unpausable_hits());
    INT_ROW(velo_debuglang_frame_locals(0));
    INT_ROW(velo_debuglang_local_defined(0, 0));
    INT_ROW(velo_debuglang_local_kind(0, 0));
    INT_ROW(velo_debuglang_local_int(0, 0));
    FLOAT_ROW(velo_debuglang_local_float(0, 0));
    INT_ROW(velo_debuglang_local_bool(0, 0));
    INT_ROW(velo_debuglang_local_name_len(0, 0));
    INT_ROW(velo_debuglang_local_name_byte(0, 0, 0));
    INT_ROW(velo_debuglang_local_str_len(0, 0));
    INT_ROW(velo_debuglang_local_str_byte(0, 0, 0));
    INT_ROW(velo_debuglang_frame_name_bytes(0, &len) != NULL);
    INT_ROW(len);
    INT_ROW(velo_debuglang_frame_path_bytes(0, &len) != NULL);
    INT_ROW(len);
    INT_ROW(velo_debuglang_frame_line(0));
    INT_ROW(velo_debuglang_frame_col(0));
    INT_ROW(velo_debuglang_array_request(0, 0));
    INT_ROW(velo_debuglang_array_count());
    INT_ROW(velo_debuglang_array_nan_count());
    FLOAT_ROW(velo_debuglang_array_min());
    FLOAT_ROW(velo_debuglang_array_max());
    FLOAT_ROW(velo_debuglang_array_mean());
    INT_ROW(velo_debuglang_array_ndim());
    INT_ROW(velo_debuglang_array_dim(0));
    INT_ROW(velo_debuglang_array_dtype_bytes(&len) != NULL);
    INT_ROW(len);
    INT_ROW(velo_debuglang_repl_continue());
    INT_ROW(velo_debuglang_repl_quit());
    INT_ROW(velo_debuglang_repl_step_into());
    INT_ROW(velo_debuglang_repl_step_over());
    INT_ROW(velo_debuglang_repl_step_out());
    INT_ROW(velo_debuglang_set_frame(0));
    INT_ROW(velo_debuglang_frame());
    INT_ROW(velo_debuglang_repl_take());
    INT_ROW(velo_debuglang_debuggee_scheduler());
    INT_ROW(velo_debuglang_targets_set(1));
    INT_ROW(velo_debuglang_targets_default());
    INT_ROW(velo_debuglang_targets_count());
    INT_ROW(velo_debuglang_targets_id(0));
    INT_ROW(velo_debuglang_targets_has(1));
#undef INT_ROW
#undef FLOAT_ROW
    TEST_ASSERT_TRUE(n <= ROWS_MAX);
    return n;
}

static void
test_no_session_answers_like_a_detached_one(void)
{
    uint64_t before[ROWS_MAX];
    uint64_t after[ROWS_MAX];
    size_t n = snapshot(before);

    /* The attach installs the table; the detach leaves it, so the second
     * snapshot reads the real session in its detached state. */
    velo_lang_debug_hooks_t hooks = {0};
    velo_lang_debug_attach(&hooks);
    TEST_ASSERT_TRUE(velo_debuglang_attached());
    velo_lang_debug_detach();

    TEST_ASSERT_EQUAL_size_t(n, snapshot(after));
    TEST_ASSERT_EQUAL_MEMORY(before, after, n * sizeof before[0]);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_no_session_answers_like_a_detached_one);
    return UNITY_END();
}
