/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_subprocess.c
 * @brief The `subprocess` module (gitea #266) on both backends
 *        (tests/lang_cases/codegen/44_subprocess.velo).
 *
 * Every case's stdout is an ABSOLUTE expectation. The launcher behind it is
 * pinned by test_launcher. The command every case runs is velo_test_child
 * (tests/fixtures/subprocess/child.c), whose path main() hands them in
 * $VELO_TEST_CHILD. One of the test_lang_codegen_* binaries: the shared
 * harness is lang_codegen_harness.c.
 */

#include <stdbool.h>
#include <stdlib.h>

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

#include "velo/lang/loader.h"
#include "velo/lang/stdlib.h" /* velo_lang_stdlib_source */

void
test_subprocess_run(void)
{
    assert_codegen_loaded_pure_out("subprocess_run_captures_and_exit_status",
                                   "3\nhi\n\ne\n\n");
    assert_codegen_loaded_pure_out(
        "subprocess_run_large_output_does_not_deadlock", "0 259072 128000\n");
}

void
test_subprocess_signal_death(void)
{
    assert_codegen_loaded_pure_out(
        "subprocess_signal_death_is_signaled",
        "signaled 9\nFalse\nexited 0 True\nexited 4 False\n");
    /* `yes | head`, the writer the command: it dies of SIGPIPE. */
    assert_codegen_loaded_pure_out("subprocess_writes_a_pipe_whose_reader_left",
                                   "-13\n");
}

void
test_subprocess_start_and_chan(void)
{
    assert_codegen_loaded_pure_out("subprocess_start_streams_by_hand",
                                   "got=abc\n\n7\n");
    assert_codegen_loaded_pure_out("subprocess_status_reaches_a_chan", "9\n");
#if defined(_WIN32)
    assert_codegen_loaded_pure_out("subprocess_terminate",
                                   "ready\nexited 1\nexited 3\ndone\n");
#else
    assert_codegen_loaded_pure_out("subprocess_terminate",
                                   "ready\nsignaled 9\nexited 3\ndone\n");
#endif
}

void
test_subprocess_failures_are_io_errors(void)
{
    assert_codegen_loaded_pure_out("subprocess_missing_program_is_an_io_error",
                                   "velo-no-such-program 1901\n");
    assert_codegen_loaded_pure_out("subprocess_refused_arguments_are_io_errors",
                                   "subprocess 1900\necho 1900\n");
}

void
test_subprocess_inherits_the_task_slots(void)
{
    assert_codegen_loaded_pure_out("subprocess_inherits_a_file_slot",
                                   "4\nbefore\nout\nerr\nafter\n\n");
    assert_codegen_loaded_pure_out("subprocess_inherits_a_pipe_read_by_a_task",
                                   "0\n1000000\n");
#if defined(__linux__)
    /* Elsewhere there is no second open of a pipe: the child shares the end
     * and a task's first write turns it non-blocking under the child. */
    assert_codegen_loaded_pure_out(
        "subprocess_shares_a_pipe_end_a_task_then_writes", "0 2000002\n");
#endif
    assert_codegen_loaded_pure_out("subprocess_reads_a_pipe_written_by_a_task",
                                   "done=0\n0\n");
}

void
test_subprocess_stop_reaches_the_grandchild(void)
{
    assert_codegen_loaded_pure_out(
        "subprocess_owner_end_reaches_the_grandchild", "0\n");
    assert_codegen_loaded_pure_out("subprocess_cancel_reaches_the_grandchild",
                                   "0\n");
}

void
test_subprocess_block_contexts(void)
{
    assert_codegen_loaded_pure_out("subprocess_in_every_block_context",
                                   "5\n7\n6\ndeferred\n4\n5\n5\n12\n");
}

void
test_subprocess_closed_reader_is_not_a_failure(void)
{
    assert_codegen_loaded_pure_out(
        "subprocess_command_that_stops_reading_is_no_failure",
        "5 out\n\n1503\n");
}

void
test_subprocess_module_dotted_positions(void)
{
    assert_codegen_loaded_pure_out("subprocess_module_dotted_in_every_position",
                                   "3\n5\nhi\n\n6\n26\n9\n"
                                   "velo-no-such-program 1901\n");
}

/* cwd=, env=, clear_env=, unset_env= (tests/lang_cases/codegen/
 * 124_subprocess_options.velo). */
void
test_subprocess_cwd(void)
{
    assert_codegen_loaded_pure_out(
        "subprocess_cwd_starts_the_child_there",
        "velo_cg_sp_cwd.d\nvelo_cg_sp_cwd_\xc3\xa4\xc3\x9f.d\ninner 0\n4\n"
        "velo_cg_sp_cwd.d\ninner\n");
    assert_codegen_loaded_pure_out("subprocess_missing_cwd_fails_at_start",
                                   "velo_cg_sp_no_such.d 1403\n"
                                   "velo_cg_sp_file.txt 1406\n"
                                   "velo_cg_sp_no_such.d/x 1403\n");
    assert_codegen_loaded_pure_out(
        "subprocess_program_path_resolves_against_cwd",
#if defined(_WIN32)
        "here 0\nslash 0\nsearched\n"
#else
        "here 0\nslash 0\nsearched 1901\n"
#endif
    );
}

void
test_subprocess_env(void)
{
    assert_codegen_loaded_pure_out("subprocess_env_changes_reach_the_child",
                                   "\xc3\xa9t\xc3\xa9\nreplaced\n\n<unset>\n"
                                   "True\n2\nx\n\n\n0\n1\n");
    assert_codegen_loaded_pure_out(
        "subprocess_refused_environment_is_an_io_error",
        " 1900\nA=B 1900\nA 1900\nB=C 1900\nVELO_CG_BIG 1900\n");
    assert_codegen_loaded_pure_out("subprocess_large_environment_spawns",
                                   "100000 0\n");
}

/* A session's own environment table reaches its children and stays in it
 * (125_os_environment.velo). */
void
test_subprocess_session_environment(void)
{
    assert_codegen_loaded_pure_out(
        "os_env_sessions_hold_their_own",
        "outer outer outer\ncopied True\ninner inner inner\n"
        "spawned inner inner\nafter outer outer\nagain inner inner\n"
        "unset <unset>\n");
}

void
test_subprocess_options_block_contexts(void)
{
    assert_codegen_loaded_pure_out("subprocess_options_in_every_block_context",
                                   "5\n7\n6\ndeferred\n4\n5\n1403\n7\n12\n");
}

/* A Socket field lent to a spawned task inside its Domain block (gitea
 * #1573, 139_spawn_borrow.velo): the stream stays the owner's, shared until
 * the join, and is the owner's again after it. */
void
test_spawn_borrow_drains_both_streams(void)
{
    /* Each pipe overflows while the command writes the other: one reader at
     * a time deadlocks. */
    assert_codegen_loaded_pure_out(
        "spawn_borrow_drains_both_streams_then_waits", "128000 128000\n4\n");
}

void
test_spawn_borrow_block_contexts(void)
{
    assert_codegen_loaded_pure_out("spawn_borrow_in_every_block_context",
                                   "5\n2\n7\n0\n4\n6\n8\n11\n10\n0\n3\n6\n");
}

void
test_spawn_borrow_child_fault_and_cancel(void)
{
    /* The child read "ab" and faulted (contained) or was cancelled parked:
     * either way the owner reads on from where it stopped. */
    assert_codegen_loaded_pure_out("spawn_borrow_child_fault_is_contained",
                                   "cdef\n\n0\n");
    assert_codegen_loaded_pure_out("spawn_borrow_child_cancelled_by_deadline",
                                   "late\n\n0\n");
}

void
test_spawn_borrow_closed_stream_after_the_block(void)
{
    /* Both backends print the count, then fault on the read (the harness's
     * `E` marker: the VM faulted, and native must too). */
    assert_codegen_loaded_pure_out(
        "spawn_borrow_closed_stream_faults_after_the_block", "4\n");
}

/* The widening is about a module-dotted parking task, not about `subprocess`:
 * a plain two-file program, with a local task of the member's name and a
 * different result, so that no temp is shared by name. */
void
test_read_after_readline_owes_the_count(void)
{
    assert_codegen_loaded_pure_out("read_after_readline_owes_the_count",
                                   "header\n 8000 2000\n");
}

void
test_module_dotted_parking_task_positions(void)
{
    static const char *const kMod =
        "\"\"\"cg927: parking tasks reached through a dotted name.\"\"\"\n"
        "import time\n"
        "task may(n: int) -> int ! IoError:\n"
        "    \"\"\"Parks, then answers or fails.\"\"\"\n"
        "    time.sleep(1ms)\n"
        "    if n < 0:\n"
        "        fail IoError(\"may\", 7)\n"
        "    return n + 1\n"
        "\n"
        "task quiet(n: int) -> None ! IoError:\n"
        "    \"\"\"No ok value.\"\"\"\n"
        "    time.sleep(1ms)\n"
        "    if n < 0:\n"
        "        fail IoError(\"quiet\", 8)\n"
        "    return None\n"
        "\n"
        "task gone(n: int) -> None:\n"
        "    \"\"\"Infallible and without a result.\"\"\"\n"
        "    time.sleep(1ms)\n"
        "    print(\"gone\", n)\n"
        "    return None\n"
        "\n"
        "task ok(n: int) -> bool:\n"
        "    \"\"\"A condition that parks.\"\"\"\n"
        "    time.sleep(1ms)\n"
        "    return n > 0\n";
    static const char *const kMain =
        "\"\"\"cg927: every position of a dotted parking callee.\"\"\"\n"
        "import time\n"
        "import cg927_mod as pk\n"
        "\n"
        "task may(n: int) -> str ! IoError:\n"
        "    \"\"\"The member's name, another result.\"\"\"\n"
        "    time.sleep(1ms)\n"
        "    return f\"s{n}\"\n"
        "\n"
        "struct Runner:\n"
        "    tag: int\n"
        "    def go(self) -> int ! IoError:\n"
        "        \"\"\"A method body.\"\"\"\n"
        "        mut s: int = self.tag\n"
        "        for i in range(2):\n"
        "            s = s + pk.may(i) !\n"
        "        return s\n"
        "\n"
        "task through(n: int) -> int ! IoError:\n"
        "    \"\"\"`return` over the `!`.\"\"\"\n"
        "    return pk.may(n) !\n"
        "\n"
        "task subject(n: int) -> int:\n"
        "    \"\"\"Two subjects, one spelling, two result types.\"\"\"\n"
        "    match may(n):\n"
        "        case IoError(p, c):\n"
        "            print(p, c)\n"
        "        case text:\n"
        "            print(text)\n"
        "    match pk.may(n):\n"
        "        case IoError(p, c):\n"
        "            print(p, c)\n"
        "            return c\n"
        "        case v:\n"
        "            return v\n"
        "    return -1\n"
        "\n"
        "task loops(n: int) -> int ! IoError:\n"
        "    \"\"\"Loops, branches, a discard, a condition.\"\"\"\n"
        "    mut t: int = 0\n"
        "    for i in range(n):\n"
        "        a: int = pk.may(i) !\n"
        "        t = t + a\n"
        "        pk.quiet(i) !\n"
        "        pk.gone(i)\n"
        "    while pk.ok(n - t):\n"
        "        t = t + 1\n"
        "    if pk.ok(n):\n"
        "        t = pk.may(t) !\n"
        "    return t\n"
        "\n"
        "task domain(n: int) -> int ! IoError:\n"
        "    \"\"\"A Domain body, its nested blocks, its error edge.\"\"\"\n"
        "    mut s: int = 0\n"
        "    with Domain() as d:\n"
        "        s = pk.may(n) !\n"
        "        pk.quiet(n) !\n"
        "        if n > 0:\n"
        "            s = s + pk.may(n) !\n"
        "        for i in range(2):\n"
        "            s = s + pk.may(i) !\n"
        "    return s\n"
        "\n"
        "task main() -> int ! IoError:\n"
        "    \"\"\"d\"\"\"\n"
        "    print(through(1) !)\n"
        "    print(subject(2))\n"
        "    print(loops(3) !)\n"
        "    print(domain(1) !)\n"
        "    print(Runner(10).go() !)\n"
        "    match domain(-1):\n"
        "        case IoError(p, c):\n"
        "            print(p, c)\n"
        "        case v:\n"
        "            print(v)\n"
        "    return 0\n";
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files("cg927", kMod, kMain, &loaded);
    g_cg_expect_out = "2\ns2\n3\ngone 0\ngone 1\ngone 2\n7\n7\n13\nmay 7\n";
    assert_codegen_prog(loaded.merged, "module_dotted_parking_task_positions");
    velo_lang_loaded_free(&loaded);
}

/* run_timeout= and TimedOut (os-api S3; 124_subprocess_options.velo): the
 * stop keeps what was written and awaits the end, the grandchild included. */
void
test_subprocess_run_timeout(void)
{
    assert_codegen_loaded_pure_out(
        "subprocess_run_timeout_answers_timed_out",
        "timed out early warn False\nexited 2 fast False\ntimed out\n"
        "exited 5\nexited 6\n");
    assert_codegen_loaded_pure_out(
        "subprocess_run_timeout_stops_the_grandchild", "timed out\n0\n");
    assert_codegen_loaded_pure_out(
        "subprocess_run_timeout_in_every_block_context",
        "deferred\n113\nTrue\nTrue\nTrue\n");
}

/* Case @p name faults in `subprocess` at @p needle with @p msg. */
static void
assert_subprocess_fault(const char *name, const char *needle, const char *msg)
{
    const char *src = velo_lang_stdlib_source("subprocess", 10);
    TEST_ASSERT_NOT_NULL(src);
    assert_fault_position_in(name, src, "<subprocess>", needle, "", true, msg);
}

/* docs/dos-census.md row F4 and the run_timeout rule (gitea #1976;
 * 124_subprocess_options.velo): max_output stops an endless writer with
 * IoError 1413; run_timeout 0 or negative, and a negative max_output, fault
 * in the call. */
void
test_subprocess_max_output_and_faults(void)
{
    assert_codegen_loaded_pure_out("subprocess_run_max_output", "111\n");
    assert_subprocess_fault(
        "subprocess_run_timeout_zero_fault",
        "fault(\"subprocess.\" + call + \"(): run_timeout",
        "subprocess.run(): run_timeout must be positive or None");
    assert_subprocess_fault(
        "subprocess_call_timeout_negative_fault",
        "fault(\"subprocess.\" + call + \"(): run_timeout",
        "subprocess.call(): run_timeout must be positive or None");
    assert_subprocess_fault("subprocess_run_max_output_negative_fault",
                            "fault(\"subprocess.run(): max_output",
                            "subprocess.run(): max_output must be >= 0");
}

/* A sum or protocol ok half crossing a sync call and a spawn's await
 * (145_sum_ok_crossing.velo): the shape wait and call answer. */
void
test_sum_ok_half_crossings(void)
{
    assert_codegen_out("sum_ok_half_crosses_a_sync_call",
                       "deferred\nok 1 n=1|sig 7|sig 8|ok 3 n=3|late\n"
                       "deferred\nlate|sig 7|sig 8|ok 3 n=3|none\n"
                       "ok 4 n=4\nslow -7\nsig 6\n");
    assert_codegen_out("sum_ok_half_crosses_an_await",
                       "ok 2 n=2\nsig 9\nanswer -3\nbang n=1\n");
    assert_codegen_out("protocol_ok_half_crosses_a_sync_call", "32\nmake -2\n");
    assert_codegen_out("sum_ok_half_crosses_a_fault_view",
                       "ok 3\nsig 7\nfault plain\nok 4\nio fallible -5\n"
                       "fault fallible\nselect sig 9\nselect fault plain\n");
    assert_codegen_out("protocol_ok_half_crosses_an_await", "make -1\n14\n");
}

#endif

int
main(void)
{
#if VELO_CG_RUNS
#if defined(_WIN32)
    (void)_putenv_s("VELO_TEST_CHILD", VELO_TEST_CHILD);
#else
    (void)setenv("VELO_TEST_CHILD", VELO_TEST_CHILD, 1);
#endif
#endif
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_subprocess_run);
#if !defined(_WIN32) /* a death by signal is POSIX-only */
    RUN_TEST(test_subprocess_signal_death);
#endif
    RUN_TEST(test_subprocess_start_and_chan);
    RUN_TEST(test_subprocess_cwd);
    RUN_TEST(test_subprocess_env);
    RUN_TEST(test_subprocess_options_block_contexts);
    RUN_TEST(test_subprocess_session_environment);
    RUN_TEST(test_subprocess_failures_are_io_errors);
    RUN_TEST(test_subprocess_inherits_the_task_slots);
    RUN_TEST(test_subprocess_stop_reaches_the_grandchild);
    RUN_TEST(test_read_after_readline_owes_the_count);
    RUN_TEST(test_subprocess_block_contexts);
    RUN_TEST(test_subprocess_closed_reader_is_not_a_failure);
    RUN_TEST(test_subprocess_module_dotted_positions);
    RUN_TEST(test_module_dotted_parking_task_positions);
    RUN_TEST(test_spawn_borrow_drains_both_streams);
    RUN_TEST(test_spawn_borrow_block_contexts);
    RUN_TEST(test_spawn_borrow_child_fault_and_cancel);
    RUN_TEST(test_spawn_borrow_closed_stream_after_the_block);
    RUN_TEST(test_subprocess_run_timeout);
    RUN_TEST(test_subprocess_max_output_and_faults);
    RUN_TEST(test_sum_ok_half_crossings);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
