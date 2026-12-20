/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_fault_msg.c
 * @brief `fault(msg)` (gitea #1127): both backends fault at the call with
 *        the message on the fault line, and the stdlib faults built on it
 *        (tests/lang_cases/codegen/84_fault_msg.velo spells each case).
 *
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include <string.h>

#include "velo/lang/stdlib.h"

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "unity.h"

#if VELO_CG_RUNS

/* The message is the str's bytes, an f-string's included; the position is
 * the fault() call's statement, in a task, a method and a match arm. */
void
test_fault_msg_positions(void)
{
    assert_fault_position_msg_after("fault_msg_in_a_task",
                                    "fault(f\"check: n must", "6\n",
                                    "check: n must be >= 0, got -1");
    assert_fault_position_msg_after("fault_msg_in_a_method",
                                    "fault(f\"withdraw:", "6\n",
                                    "withdraw: 40 is more than the balance 6");
    assert_fault_position_msg_after("fault_msg_in_a_match_arm",
                                    "fault(\"pick: unknown code\")", "one\n",
                                    "pick: unknown code");
}

/* A user task named `fault` shadows the builtin on both backends. */
void
test_fault_msg_user_task_shadows(void)
{
    assert_codegen_out("fault_msg_user_task_shadows", "2\n");
}

/* A fault while evaluating the message is the one reported. */
void
test_fault_msg_argument_fault_wins(void)
{
    assert_fault_position_msg_after("fault_msg_argument_fault_wins",
                                    "fault(f\"never", "before\n",
                                    "index out of range");
}

/* A spawned child's fault(msg) is the child's fault line; its parent's
 * await reports the failed child. */
void
test_fault_msg_in_a_domain_child(void)
{
    assert_child_fault_lines("fault_msg_in_a_domain_child",
                             "4:5: child 7 gave up");
}

/* A stdlib fault names the stdlib file and line, with the message. */
static void
assert_stdlib_fault(const char *name, const char *module, const char *needle,
                    const char *out_before, const char *msg)
{
    const char *src = velo_lang_stdlib_source(module, strlen(module));
    TEST_ASSERT_NOT_NULL_MESSAGE(src, module);
    char path[32];
    (void)snprintf(path, sizeof path, "<%s>", module);
    assert_fault_position_in(name, src, path, needle, out_before, true, msg);
}

void
test_fault_msg_stdlib(void)
{
    assert_stdlib_fault("fault_msg_json_wrong_kind", "json",
                        "fault(f\"json: expected", "1\n",
                        "json: expected string, got number");
    assert_stdlib_fault("fault_msg_http_bad_status", "http",
                        "fault(f\"http: status",
                        "OK\nSee Other\nUnauthorized\nConflict\nFound\n"
                        "Unprocessable Content\nToo Many Requests\n"
                        "Service Unavailable\nUnknown Status\n",
                        "http: status 42 is outside 100-599");
    assert_stdlib_fault("native_http_response_header_value_crlf_faults", "http",
                        "fault(f\"http: refusing header", "",
                        "http: refusing header X-Evil: value contains a CR "
                        "or LF");
    assert_stdlib_fault("random_choices_fault_short_weights", "random",
                        "fault(f\"random.choices:", "before\n",
                        "random.choices: weights length differs from xs");
    assert_stdlib_fault("testing_recorder_past_script_faults", "testing",
                        "fault(f\"Recorder.call:", "a\n",
                        "Recorder.call: no scripted return for call 2");
    /* A mock's fault is at its protocol: the checker wrote the method. */
    assert_fault_position_msg_after("testing_mock_past_script_faults",
                                    "protocol Clock:", "10\n",
                                    "Mock[Clock].now: no scripted return for "
                                    "call 2");
}

#endif /* VELO_CG_RUNS */

int
main(void)
{
    if (!cg_shard_from_env()) {
        return 2;
    }
    velo_test_ignore_sigpipe();
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_fault_msg_positions);
    RUN_TEST(test_fault_msg_argument_fault_wins);
    RUN_TEST(test_fault_msg_user_task_shadows);
    RUN_TEST(test_fault_msg_in_a_domain_child);
    RUN_TEST(test_fault_msg_stdlib);
#endif
    return UNITY_END();
}
