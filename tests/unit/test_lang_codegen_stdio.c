/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_stdio.c
 * @brief Per-task stdio and pipes on both backends
 *        (tests/lang_cases/codegen/45_task_stdio.velo).
 */

#include <stdio.h> /* remove */
#include <stdlib.h>
#include <string.h>

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

void
test_stdio_every_block_context_parks(void)
{
    assert_codegen_loaded_out("stdio_ctx_if", "100000 1\n");
    assert_codegen_loaded_out("stdio_ctx_for", "100000 2\n");
    assert_codegen_loaded_out("stdio_ctx_method", "100000 100\n");
    assert_codegen_loaded_out("stdio_ctx_call", "100000 100\n");
    assert_codegen_loaded_out("stdio_ctx_match", "100000 3\n");
    assert_codegen_loaded_out("stdio_ctx_domain", "100000 50\n");
    assert_codegen_loaded_out("stdio_ctx_select", "100000 5\n");
    assert_codegen_loaded_out("stdio_ctx_error_match", "100000 8\n");
    assert_codegen_loaded_out("stdio_ctx_file_with", "100000 4\n");
    assert_codegen_loaded_out("stdio_ctx_write", "100000 6\n");
    assert_codegen_loaded_out("stdio_ctx_print_file", "100000 7\n");
}

void
test_stdio_slot_set_in_a_callee_stays(void)
{
    assert_codegen_loaded_out("stdio_slot_set_in_a_parking_callee_stays",
                              "before\nafter\nparking\n2\n\n");
    assert_codegen_loaded_out("stdio_slot_stays_after_a_callee_faults",
                              "defer\n\n");
    assert_codegen_loaded_out("stdio_slot_of_a_spawned_child_stays_its_own",
                              "1\nback\n");
    assert_codegen_loaded_out("stdio_slot_pipe_set_in_a_parking_callee", "6\n");
}

void
test_stdio_pipe_semantics(void)
{
    assert_codegen_loaded_out("stdio_yes_head", "y\ny\ny\nhead 3\ndone\n");
    assert_codegen_loaded_out("stdio_backpressure_stops_the_writer",
                              "True\n1000000 1000\n");
    assert_codegen_loaded("stdio_writer_defer_reads_a_late_local");
    assert_codegen_loaded_out("stdio_broken_pipe_in_a_called_helper", "end\n");
    assert_codegen_loaded_out("stdio_cancel_at_a_full_pipe", "end\n");
    assert_codegen_loaded("stdio_local_named_pipe_is_no_pipe");
    assert_codegen_loaded_out("stdio_two_jobs_two_redirects", "20000 30000\n");
#if defined(__linux__)
#if !VELO_CG_SANITIZED
    /* A sanitizer's quarantine and shadow memory are what VmHWM would read. */
    assert_codegen_loaded_out("stdio_rss_stays_bounded", "True\n");
#endif
    assert_codegen_loaded("stdio_slot_write_error_faults");
#endif
}

void
test_stdio_fifo_with_no_pipe_latch_loses_nothing(void)
{
    assert_codegen_loaded_out("stdio_slot_fifo_no_pipe_loses_nothing",
                              "300000\n\n");
    assert_codegen_loaded_out("stdio_file_fifo_no_pipe_loses_nothing",
                              "300000\n\n");
}

void
test_stdio_fifo_read_with_no_pipe_latch_waits_in_place(void)
{
    /* The sibling's `tick` comes last on both backends: a read that parked
     * would let it run while `consume` waits for the writer. */
    assert_codegen_loaded_out("stdio_file_fifo_read_no_pipe_waits_in_place",
                              "hello\nabcd\nefxyz\ntick\n");
    assert_codegen_loaded_out("stdio_file_fifo_for_line_no_pipe_waits_in_place",
                              "l1\nl2\ntick\n");
}

void
test_stdio_file_write_print_with_no_pipe_latch_wait_in_place(void)
{
    /* gitea #1016: no park, no cancel position, on either backend. */
    assert_codegen_loaded_out("stdio_file_write_print_no_pipe_waits_in_place",
                              "tick\none|two\n");
}

void
test_stdio_extern_program_returns_a_callees_slots(void)
{
    /* Foreign code can set a slot of the running task, so a program that
     * binds an @extern of its own marks a parking call's future as one that
     * names a setter does: the callee's table comes back to its caller, as it
     * does on the VM. A program with neither does not pay for the mark. */
    static const char with_extern[] =
        "\"\"\"m\"\"\"\nimport time\n"
        "@extern[header=\"<stdlib.h>\", name=\"abs\", lib=\"c\"]\n"
        "task c_abs(n: int) -> int\n\n"
        "task helper() -> int:\n"
        "    \"\"\"Parks, then calls foreign code.\"\"\"\n"
        "    time.sleep(1ms)\n"
        "    return c_abs(0)\n\n"
        "task main() -> int:\n"
        "    \"\"\"m\"\"\"\n"
        "    x: int = helper()\n"
        "    return x\n";
    static const char without[] = "\"\"\"m\"\"\"\nimport time\n"
                                  "task helper() -> int:\n"
                                  "    \"\"\"Parks.\"\"\"\n"
                                  "    time.sleep(1ms)\n"
                                  "    return 0\n\n"
                                  "task main() -> int:\n"
                                  "    \"\"\"m\"\"\"\n"
                                  "    x: int = helper()\n"
                                  "    return x\n";
    char *yes = emit_program_text(with_extern);
    char *no = emit_program_text(without);
    TEST_ASSERT_NOT_NULL(strstr(yes, "velo_stdio_call_begin("));
    TEST_ASSERT_NOT_NULL(strstr(yes, "velo_stdio_call_return("));
    TEST_ASSERT_NULL(strstr(no, "velo_stdio_call_begin("));
    free(yes);
    free(no);
}

void
test_stdio_declines_where_no_park_can_stand(void)
{
    assert_codegen_declines("stdio_print_in_defer_declines", 3);
    assert_codegen_value("stdio_for_over_a_file", 2);
    assert_codegen_value("stdio_read_in_a_condition", 4);
    assert_codegen_out("stdio_read_in_expressions",
                       "second\n2\nf\n\nTrue\n1\n");
    assert_codegen_declines("stdio_str_dunder_called_explicitly_declines", 3);
    assert_codegen_declines("stdio_defer_print_with_a_live_exit_declines", 1);
    assert_codegen_declines(
        "stdio_defer_print_when_the_body_falls_off_declines", 0);
    assert_codegen_declines("stdio_defer_print_in_a_loop_with_a_break_declines",
                            0);
}

/* Where the VM runs a write with no_park set (a generator, a `__str__`, a
 * cancel-time defer) native writes in place too: a full pipe faults at the
 * print, a gone reader drops a cleanup's line. */
void
test_stdio_no_park_writes(void)
{
    assert_codegen_value("stdio_generator_prints_in_a_pipe_program", 1);
    assert_codegen_value("stdio_cleanup_print_at_a_gone_reader", 6);
    assert_codegen_value("stdio_cleanup_write_at_a_gone_reader", 6);
    assert_codegen_value("stdio_cleanup_print_file_at_a_gone_reader", 6);
    assert_codegen_value("stdio_str_dunder_prints_in_a_pipe_program", 3);
    assert_codegen_loaded_out("stdio_str_dunder_writes_a_file", "w\nf\np\n");
    assert_fault_position_msg(
        "stdio_generator_fills_a_pipe", "print(\"xxxx",
        "a full pipe cannot be waited for here: this code cannot park");
    assert_fault_position_msg(
        "stdio_str_dunder_fills_a_pipe", "print(\"xxxx",
        "a full pipe cannot be waited for here: this code cannot park");
}

void
test_stdio_slots(void)
{
    assert_codegen_loaded_out("stdio_stderr_joins_stdout_in_order",
                              "one\ntwo\nthree\n\n");
    assert_codegen_loaded_out("stdio_stderr_split_by_order_of_redirects",
                              "to a\n\nto b\n\n");
    assert_codegen_loaded_out("stdio_child_inherits_at_the_spawn",
                              "parent\nchild\n\n");
    assert_codegen_loaded("stdio_set_refuses_the_wrong_direction");
}

/* print(…, flush=…) (gitea #1055) in each unit shape the print helper
 * settles its write for: no fault latch, a latch, Files, a pipe program. That
 * the flushed line reaches a live reader is system_print_flush's row. */
void
test_stdio_print_flush(void)
{
    assert_codegen_loaded_out("print_flush_no_latch", "a 1\nb\nTrue\n");
    assert_codegen_loaded_out("print_flush_forms",
                              "a 1\nb [2, 3]\n\nline 0\nline 1\nline 2\n"
                              "line 3\n");
    assert_codegen_loaded_out("print_flush_file_and_slot",
                              "slot\nfile stdout\nread one\nread two 2\n"
                              "read three\nlines 3\n");
    remove("print_flush_file_and_slot.txt");
    assert_codegen_loaded_out("print_flush_in_a_pipe_program",
                              "r w 0\nr w 1\nr w 2\nreader 3\n");
    assert_codegen_loaded_out("stdin_read_shapes_park", "4 3 three 2\n");
    assert_codegen_loaded_out("pipe_latch_bound_read_operands",
                              "pick pipe_latch_bound_read_operands.txt\n"
                              "size a\nsize b\n6 4 abc abc\n");
    (void)remove("pipe_latch_bound_read_operands.txt");
    assert_fault_position_after("print_flush_faulting_line_writes_nothing",
                                "return str(self.xs[3])", "before\n");
}

#endif /* VELO_CG_RUNS */

int
main(void)
{
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_stdio_every_block_context_parks);
    RUN_TEST(test_stdio_slot_set_in_a_callee_stays);
    RUN_TEST(test_stdio_pipe_semantics);
#if !defined(_WIN32) /* a FIFO (mkfifo) is POSIX-only */
    RUN_TEST(test_stdio_fifo_with_no_pipe_latch_loses_nothing);
    RUN_TEST(test_stdio_fifo_read_with_no_pipe_latch_waits_in_place);
#endif
    RUN_TEST(test_stdio_file_write_print_with_no_pipe_latch_wait_in_place);
    RUN_TEST(test_stdio_extern_program_returns_a_callees_slots);
    RUN_TEST(test_stdio_declines_where_no_park_can_stand);
    RUN_TEST(test_stdio_no_park_writes);
    RUN_TEST(test_stdio_slots);
    RUN_TEST(test_stdio_print_flush);
#endif
    return UNITY_END();
}
