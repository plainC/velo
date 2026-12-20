/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_shell.c
 * @brief Integration tests for the interactive --shell task: the velo REPL.
 *
 * Each case feeds a canned command script into the shell over a real pipe on
 * STDIN_FILENO and captures the REPL's stdout and stderr into a temp file,
 * then drives an engine to completion. The engine must terminate on `exit` or
 * stdin EOF (never hang), and the captured output must reflect the command.
 */

#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "velo/apps/builtins.h"
#include "velo/apps/shell_host.h"
#include "velo/config.h" /* VELO_VERSION: the version pin's one source */
#include "velo/engine.h"
#include "velo/scheduler.h"
#include "velo/task_pipeline.h"
#include "velo/velo.h"

#include "unity.h"

static char g_capture[8192];

void
setUp(void)
{
    /* velo_init resets the process-wide shutdown-request flag, so a prior
     * case's `exit` does not make this case's engine return immediately. The
     * test never configures a log stream, so engine logging stays silent and
     * out of the captured REPL output. */
    velo_init();
}

void
tearDown(void)
{
    /* `eval` lazily creates a process-wide Lisp session; release it between
     * cases so it does not leak. */
    velo_apps_shutdown();
}

/*
 * Run the shell against `input` on a single scheduler, returning its captured
 * stdout and stderr. Redirects STDIN_FILENO from a pipe pre-filled with `input`
 * (closed to signal EOF) and STDOUT_FILENO and STDERR_FILENO into a temp file,
 * then restores all three.
 */
static const char *
run_shell_capture(const char *input)
{
    int in_pipe[2];
    TEST_ASSERT_EQUAL_INT(0, pipe(in_pipe));
    TEST_ASSERT_EQUAL_INT((ssize_t)strlen(input),
                          write(in_pipe[1], input, strlen(input)));
    close(in_pipe[1]); /* EOF follows the scripted input */

    int saved_in = dup(STDIN_FILENO);
    int saved_out = dup(STDOUT_FILENO);
    TEST_ASSERT_TRUE(saved_in >= 0);
    TEST_ASSERT_TRUE(saved_out >= 0);
    FILE *capture = tmpfile();
    TEST_ASSERT_NOT_NULL(capture);

    dup2(in_pipe[0], STDIN_FILENO);
    close(in_pipe[0]);
    /* Clear any sticky EOF/error left on the stdin FILE* by a prior case (a
     * case ending on EOF sets it), so fgets reads this case's fresh pipe rather
     * than returning EOF immediately. */
    clearerr(stdin);
    fflush(stdout);
    dup2(fileno(capture), STDOUT_FILENO);
    /* A shell's diagnostics, "command not found" among them, are stderr's. */
    int saved_err = dup(STDERR_FILENO);
    TEST_ASSERT_TRUE(saved_err >= 0);
    dup2(fileno(capture), STDERR_FILENO);

    velo_scheduler_t *scheduler = velo_scheduler_create();
    velo_worker_attach(scheduler);
    velo_task_header_t *shell = velo_apps_shell_repl_create(1);
    TEST_ASSERT_NOT_NULL(shell);
    velo_scheduler_queue_task(scheduler, shell);
    velo_engine_t *engine = velo_engine_create(scheduler, 1, 0);

    velo_engine_run(engine); /* must return, not hang */

    /* The shell task terminates on exit/EOF, so the ready queue drains. */
    bool queue_empty = !velo_scheduler_has_tasks(scheduler);

    /* The scheduler dropped the queue's reference when the task terminated;
     * release the one the factory handed back to us so the task is freed. */
    velo_task_destroy(shell);

    velo_engine_destroy(engine);
    velo_scheduler_destroy(scheduler);
    /* The REPL's end asked for the engine's: a case may run another. */
    velo_engine_clear_global_shutdown();

    fflush(stdout);
    dup2(saved_out, STDOUT_FILENO);
    close(saved_out);
    dup2(saved_err, STDERR_FILENO);
    close(saved_err);
    dup2(saved_in, STDIN_FILENO);
    close(saved_in);

    TEST_ASSERT_EQUAL_INT(0, fseek(capture, 0, SEEK_SET));
    size_t n = fread(g_capture, 1, sizeof(g_capture) - 1, capture);
    g_capture[n] = '\0';
    fclose(capture);

    TEST_ASSERT_TRUE_MESSAGE(queue_empty, "shell task did not terminate");
    return g_capture;
}

void
test_shell_version_then_exit(void)
{
    const char *out = run_shell_capture("version\nexit\n");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "Velo version"),
                                 "version output missing");
}

void
test_shell_transcript_is_exact(void)
{
    /* The prompts are part of the parity: no other row reads them. */
    char want[256];
    snprintf(want, sizeof(want),
             "Velo interactive shell (version %s). Type 'help' for commands.\n"
             "velo> Velo version %s\nvelo> ",
             VELO_VERSION, VELO_VERSION);
    TEST_ASSERT_EQUAL_STRING(want, run_shell_capture("version\nexit\n"));
}

void
test_shell_quit_alias(void)
{
    /* `quit` is an alias for `exit`; reaching here without hanging is the test
     * (run_shell_capture asserts the queue drained). */
    const char *out = run_shell_capture("quit\n");
    TEST_ASSERT_NOT_NULL(strstr(out, "Velo interactive shell"));
}

void
test_shell_ps_lists_scheduler(void)
{
    const char *out = run_shell_capture("ps\nexit\n");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "SID"), "ps header missing");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "STAT"), "ps STAT column missing");
}

void
test_shell_proc_shows_detail(void)
{
    const char *out = run_shell_capture("proc 0\nexit\n");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "Sched:"),
                                 "proc Sched line missing");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "Quantum:"),
                                 "proc Quantum line missing");
}

void
test_shell_proc_bad_id(void)
{
    /* Only scheduler 0 exists in the harness; id 9 is out of range. */
    const char *out = run_shell_capture("proc 9\nexit\n");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "no such scheduler"),
                                 "proc out-of-range diagnostic missing");
}

void
test_shell_unknown_command(void)
{
    const char *out = run_shell_capture("frobnicate\nexit\n");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "command not found"),
                                 "unknown-command diagnostic missing");
}

/* A command's text, run on this thread into a stream: the bytes a stage
 * writes. */
static void
command_text(const char *name, const char *args, char *dst, size_t cap)
{
    char *buf = NULL;
    size_t size = 0;
    FILE *mem = open_memstream(&buf, &size);
    TEST_ASSERT_NOT_NULL(mem);
    TEST_ASSERT_TRUE(velo_apps_builtin_run(mem, 0, name, args));
    fclose(mem);
    snprintf(dst, cap, "%s", buf);
    free(buf);
}

void
test_shell_echo_module_bytes(void)
{
    /* The module's own echo, as `command echo` reaches it: the line verbatim,
     * and a bare one a blank line. Pin both exactly. */
    char out[64];
    command_text("echo", "hello   world", out, sizeof(out));
    TEST_ASSERT_EQUAL_STRING("hello   world\n", out);
    command_text("echo", NULL, out, sizeof(out));
    TEST_ASSERT_EQUAL_STRING("\n", out);
}

void
test_shell_version_module_bytes(void)
{
    char out[64];
    command_text("version", NULL, out, sizeof(out));
    TEST_ASSERT_EQUAL_STRING("Velo version " VELO_VERSION "\n", out);
    command_text("version", "foo", out, sizeof(out));
    TEST_ASSERT_EQUAL_STRING("Velo version " VELO_VERSION "\n", out);
}

void
test_shell_no_such_c_command(void)
{
    /* The C half knows its rows by their primary names only: `vsh.velo`'s
     * table resolves an alias, and owns `help` and `exit`. */
    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    TEST_ASSERT_FALSE(velo_apps_builtin_run(sink, 0, "lisp", "1"));
    TEST_ASSERT_FALSE(velo_apps_builtin_run(sink, 0, "help", NULL));
    TEST_ASSERT_FALSE(velo_apps_builtin_run(sink, 0, "exit", NULL));
    fclose(sink);
}

static void
make_long_line(char *dst, size_t cap, const char *prefix, size_t as)
{
    size_t p = strlen(prefix);
    TEST_ASSERT_TRUE(p + as + 1 <= cap);
    memcpy(dst, prefix, p);
    memset(dst + p, 'A', as);
    dst[p + as] = '\0';
}

void
test_shell_refuses_an_over_long_line(void)
{
    char line[512];
    make_long_line(line, sizeof(line), "echo ", 300);
    char input[600];
    snprintf(input, sizeof(input), "%s\nversion\nexit\n", line);

    const char *out = run_shell_capture(input);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "line too long"),
                                 "the over-long line was not refused");
    TEST_ASSERT_NULL_MESSAGE(strstr(out, "AAAAAAAAAA"),
                             "part of the over-long line was echoed");
    TEST_ASSERT_NULL_MESSAGE(strstr(out, "command not found"),
                             "the tail of the line ran as a second command");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "Velo version"),
                                 "the line after the refused one did not run");
}

void
test_shell_line_refusal_is_exact(void)
{
    /* The C reader's exact bytes. `vsh.velo`'s script reader writes the same
     * text, which the system row `over_long_refused` pins; the two literals are
     * held together by those two tests. */
    char line[512];
    make_long_line(line, sizeof(line), "echo ", 300);
    char input[600];
    snprintf(input, sizeof(input), "%s\nexit\n", line);
    const char *out = run_shell_capture(input);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(out, "velo> velo: line too long (limit 255 bytes)\nvelo> "),
        out);
}

void
test_shell_line_length_boundary_accepts_255(void)
{
    char line[512];
    make_long_line(line, sizeof(line), "echo ", 250); /* 5 + 250 = 255 */
    TEST_ASSERT_EQUAL_size_t(255, strlen(line));
    char input[600];
    snprintf(input, sizeof(input), "%s\nexit\n", line);
    const char *out = run_shell_capture(input);
    TEST_ASSERT_NULL_MESSAGE(strstr(out, "line too long"),
                             "a 255-byte line was refused");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "AAAAAAAAAA"),
                                 "the 255-byte line did not run");
}

void
test_shell_line_length_boundary_refuses_256(void)
{
    char line[512];
    make_long_line(line, sizeof(line), "echo ", 251); /* 5 + 251 = 256 */
    TEST_ASSERT_EQUAL_size_t(256, strlen(line));
    char input[600];
    snprintf(input, sizeof(input), "%s\nexit\n", line);
    const char *out = run_shell_capture(input);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "line too long"),
                                 "a 256-byte line was accepted");
    TEST_ASSERT_NULL_MESSAGE(strstr(out, "AAAAAAAAAA"),
                             "the refused line still echoed");
}

void
test_shell_eof_terminates(void)
{
    /* No exit command: the closed pipe yields EOF, which must shut down. */
    const char *out = run_shell_capture("version\n");
    TEST_ASSERT_NOT_NULL(strstr(out, "Velo version"));
}

void
test_shell_eval_prints_result(void)
{
    /* `(` is sh's operator, so the expression is quoted, as in a script. */
    const char *out = run_shell_capture("eval '(+ 1 2)'\nexit\n");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "velo> 3\n"), out);
}

void
test_shell_eval_defines_persist_across_lines(void)
{
    const char *out = run_shell_capture(
        "eval '(define x 40)'\neval '(+ x 2)'\nlisp '(* x 1)'\nexit\n");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "42"),
                                 "persisted define result missing");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "velo> 40\n"),
                                 "the alias did not reach eval");
}

void
test_shell_eval_runs_in_its_line(void)
{
    /* A line is a foreground pipeline: the next one runs after it. */
    const char *out = run_shell_capture("eval '(+ 1 2)'\nversion\nexit\n");
    const char *three = strstr(out, "velo> 3\n");
    const char *version = strstr(out, "Velo version");
    TEST_ASSERT_NOT_NULL_MESSAGE(three, out);
    TEST_ASSERT_NOT_NULL_MESSAGE(version, out);
    TEST_ASSERT_TRUE_MESSAGE(three < version, out);
}

void
test_shell_help_lists_the_table(void)
{
    const char *out = run_shell_capture("help\nexit\n");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "velo> Commands:\n"), out);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(out, "  eval <expr> Evaluate a Lisp expression (alias: lisp)\n"),
        out);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(out, "  exit [n]    Stop the engine and quit (alias: quit)\n"),
        out);
}

void
test_shell_help_of_a_command(void)
{
    /* A C row's long help comes from its task's info record; the alias finds
     * the same row. */
    const char *out = run_shell_capture("help lisp\nexit\n");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "eval <expr>\n"), out);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "cons"), out);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "lambda"), out);
    out = run_shell_capture("help ps\nhelp bogus\necho status=$?\nexit\n");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(out, "ps\n  List schedulers and their ready-queue depth\n"),
        out);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "help: bogus: no such command"),
                                 out);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "status=1"), out);
}

void
test_shell_kill_is_posix_and_info_is_gone(void)
{
    /* `kill` is a row of vsh's own (a job's, not a task's); `info` is no row
     * (a program of that name on PATH, if any, is another matter). */
    const char *out = run_shell_capture(
        "help\nkill\necho kill=$?\nkill 999\necho gone=$?\nexit\n");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "\n  kill [-s SIG]"), out);
    TEST_ASSERT_NULL_MESSAGE(strstr(out, "\n  info "), out);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "kill=2"), out);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "gone=1"), out);
}

void
test_shell_a_plain_line_is_sh(void)
{
    /* No line takes another path: a table row gets globs, variables and the
     * built-ins like any line. */
    const char *out = run_shell_capture("x=world\necho hello   $x\nexit\n");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "velo> hello world\n"), out);
}

void
test_shell_scope_zero_is_the_process(void)
{
    /* A session is the process: what one REPL set, the next one in the same
     * process reads, since scope 0 and the job queue are process-wide. */
    run_shell_capture("kept_by_the_process=yes\nexit\n");
    const char *out =
        run_shell_capture("echo kept=$kept_by_the_process\nexit\n");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "kept=yes"), out);
}

void
test_shell_table_matches_the_c_side(void)
{
    /* The table is vsh.velo's and the bodies are C's: a name one half has and
     * the other lacks would fail only when typed. Every row `help` lists has a
     * body (or is vsh's own), and every body the C side holds has a row. */
    const char *out = run_shell_capture("help\nexit\n");
    char names[64][32];
    int count = 0;
    for (const char *line = strstr(out, "Commands:\n"); line != NULL;
         line = strchr(line + 1, '\n')) {
        if (strncmp(line, "\n  ", 3) != 0 || count == 64) {
            continue;
        }
        size_t len = strcspn(line + 3, " \n");
        TEST_ASSERT_TRUE(len > 0 && len < sizeof(names[0]));
        memcpy(names[count], line + 3, len);
        names[count][len] = '\0';
        count++;
    }
    TEST_ASSERT_GREATER_THAN_INT_MESSAGE(2, count, out);
    for (int i = 0; i < count; i++) {
        bool own =
            strcmp(names[i], "help") == 0 || strcmp(names[i], "exit") == 0 ||
            strcmp(names[i], "kill") == 0 || strcmp(names[i], "jobs") == 0 ||
            strcmp(names[i], "fg") == 0 || strcmp(names[i], "bg") == 0 ||
            strcmp(names[i], "top") == 0 || strcmp(names[i], "edit") == 0;
        TEST_ASSERT_TRUE_MESSAGE(
            own || velo_apps_builtin_find(names[i]) != NULL ||
                velo_apps_builtin_stage_module(names[i]) != NULL,
            names[i]);
    }
    for (size_t k = 0; velo_apps_builtin_name(k) != NULL; k++) {
        const char *name = velo_apps_builtin_name(k);
        bool listed = false;
        for (int i = 0; i < count; i++) {
            listed = listed || strcmp(names[i], name) == 0;
        }
        TEST_ASSERT_TRUE_MESSAGE(listed, name);
    }
}

static volatile sig_atomic_t g_usr2_seen;

static void
on_usr2(int sig)
{
    (void)sig;
    g_usr2_seen = 1;
}

/* The shell numbers signals as Linux does on every host: each host signal
 * maps to Linux's number, and `kill -s 12` sends the host's SIGUSR2. The
 * identity on Linux; the table elsewhere. */
void
test_shell_signals_are_numbered_as_on_linux(void)
{
    static const struct {
        int host;
        int64_t shell;
    } rows[] = {
        {SIGHUP, 1},   {SIGINT, 2},   {SIGKILL, 9},   {SIGBUS, 7},
        {SIGUSR1, 10}, {SIGUSR2, 12}, {SIGPIPE, 13},  {SIGTERM, 15},
        {SIGCHLD, 17}, {SIGCONT, 18}, {SIGSTOP, 19},  {SIGTSTP, 20},
        {SIGURG, 23},  {SIGIO, 29},   {SIGWINCH, 28}, {SIGSYS, 31},
    };
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        TEST_ASSERT_EQUAL_INT64(rows[i].shell,
                                velo_apps_shell_signal_of_host(rows[i].host));
    }
    struct sigaction sa;
    struct sigaction was;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_usr2;
    TEST_ASSERT_EQUAL_INT(0, sigaction(SIGUSR2, &sa, &was));
    g_usr2_seen = 0;
    TEST_ASSERT_EQUAL_INT64(0, velo_apps_shell_kill_pid(getpid(), 12));
    /* Another thread of the process may take it: wait for it, bounded. */
    for (int i = 0; i < 1000 && g_usr2_seen == 0; i++) {
        struct timespec ms = {0, 1000000};
        (void)nanosleep(&ms, NULL);
    }
    TEST_ASSERT_EQUAL_INT(1, g_usr2_seen);
    (void)sigaction(SIGUSR2, &was, NULL);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_shell_version_then_exit);
    RUN_TEST(test_shell_transcript_is_exact);
    RUN_TEST(test_shell_quit_alias);
    RUN_TEST(test_shell_ps_lists_scheduler);
    RUN_TEST(test_shell_proc_shows_detail);
    RUN_TEST(test_shell_proc_bad_id);
    RUN_TEST(test_shell_unknown_command);
    RUN_TEST(test_shell_echo_module_bytes);
    RUN_TEST(test_shell_version_module_bytes);
    RUN_TEST(test_shell_no_such_c_command);
    RUN_TEST(test_shell_refuses_an_over_long_line);
    RUN_TEST(test_shell_line_refusal_is_exact);
    RUN_TEST(test_shell_line_length_boundary_accepts_255);
    RUN_TEST(test_shell_line_length_boundary_refuses_256);
    RUN_TEST(test_shell_eof_terminates);
    RUN_TEST(test_shell_eval_prints_result);
    RUN_TEST(test_shell_eval_defines_persist_across_lines);
    RUN_TEST(test_shell_eval_runs_in_its_line);
    RUN_TEST(test_shell_help_lists_the_table);
    RUN_TEST(test_shell_help_of_a_command);
    RUN_TEST(test_shell_kill_is_posix_and_info_is_gone);
    RUN_TEST(test_shell_a_plain_line_is_sh);
    RUN_TEST(test_shell_scope_zero_is_the_process);
    RUN_TEST(test_shell_table_matches_the_c_side);
    RUN_TEST(test_shell_signals_are_numbered_as_on_linux);
    return UNITY_END();
}
