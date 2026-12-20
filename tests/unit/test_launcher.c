/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_launcher.c
 * @brief The launcher process: spawn, exit, signal, failure to start, the
 *        caller going away, and the launcher's own end.
 */

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "velo/launcher.h"

#include "unity.h"

/* Each row: an argument and what CommandLineToArgvW must read back from. */
static void
test_quoting_follows_the_msvcrt_rules(void)
{
    static const char *const rows[][2] = {
        {"plain", "plain"},
        {"", "\"\""},
        {"a b", "\"a b\""},
        {"a\\b", "a\\b"},
        {"a\\ b", "\"a\\ b\""},
        {"a b\\", "\"a b\\\\\""},
        {"say \"hi\"", "\"say \\\"hi\\\"\""},
        {"a\\\"b", "\"a\\\\\\\"b\""},
        {"a\tb", "\"a\tb\""},
        {"trail\\", "trail\\"},
        {"a b\\\\", "\"a b\\\\\\\\\""},
        {"a\\\\\"b", "\"a\\\\\\\\\\\"b\""},
    };
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        char out[64];
        size_t n = velo_launcher_quote_arg(out, rows[i][0]);
        out[n] = '\0';
        TEST_ASSERT_EQUAL_STRING(rows[i][1], out);
    }
}

#if !defined(_WIN32)

#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "velo/core/thread.h"
#include "velo/ipc.h"

#define SH_ARGV(script) ("sh\0-c\0" script)
#define SH_ARGV_LEN(script) (sizeof("sh\0-c\0" script))

void
setUp(void)
{
    velo_launcher_request();
    TEST_ASSERT_TRUE(velo_launcher_boot());
}

void
tearDown(void)
{
    velo_launcher_stop();
}

/* Reads a non-blocking descriptor to EOF. */
static size_t
read_all(int fd, char *buf, size_t cap)
{
    size_t len = 0;
    for (;;) {
        struct pollfd p = {fd, POLLIN, 0};
        TEST_ASSERT_EQUAL_INT(1, poll(&p, 1, 30000));
        ssize_t n = read(fd, buf + len, cap - 1 - len);
        if (n < 0 && errno == EAGAIN) {
            continue;
        }
        TEST_ASSERT_TRUE(n >= 0);
        if (n == 0) {
            break;
        }
        len += (size_t)n;
    }
    buf[len] = '\0';
    return len;
}

/* The reply line of a spawn, its descriptor closed. */
static long long
reply_of(int fd)
{
    char line[32];
    TEST_ASSERT_TRUE(read_all(fd, line, sizeof(line)) >
                     1); /* EOF alone: lost */
    close(fd);
    return atoll(line);
}

static void
test_exit_status_arrives_on_the_reply_socket(void)
{
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        0,
        velo_launcher_spawn(SH_ARGV("exit 3"), SH_ARGV_LEN("exit 3"), 0, fds));
    TEST_ASSERT_EQUAL_INT(-1, fds[VELO_LAUNCHER_SLOT_STDOUT]);
    TEST_ASSERT_EQUAL_INT(3, reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]));
}

static void
test_a_signal_death_is_negative(void)
{
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(0, velo_launcher_spawn(SH_ARGV("kill -9 $$"),
                                                 SH_ARGV_LEN("kill -9 $$"), 0,
                                                 fds));
    TEST_ASSERT_EQUAL_INT64(-SIGKILL, reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]));
}

static void
test_a_missing_program_reports_its_errno(void)
{
    static const char argv[] = "velo-no-such-program";
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(0, velo_launcher_spawn(argv, sizeof(argv), 0, fds));
    TEST_ASSERT_EQUAL_INT64(VELO_LAUNCHER_REPLY_SPAWN_ERROR + ENOENT,
                            reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]));
}

static void
test_captured_streams_are_pipes_the_launcher_does_not_relay(void)
{
    static const char script[] = "sh\0-c\0read x; echo out=$x; echo err >&2";
    int fds[VELO_LAUNCHER_SLOTS];
    unsigned all = (1u << VELO_LAUNCHER_SLOT_STDIN) |
                   (1u << VELO_LAUNCHER_SLOT_STDOUT) |
                   (1u << VELO_LAUNCHER_SLOT_STDERR);
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn(script, sizeof(script), all, fds));
    struct stat st;
    TEST_ASSERT_EQUAL_INT(0, fstat(fds[VELO_LAUNCHER_SLOT_STDOUT], &st));
    TEST_ASSERT_TRUE(S_ISFIFO(st.st_mode));
    TEST_ASSERT_EQUAL_INT(3, write(fds[VELO_LAUNCHER_SLOT_STDIN], "hi\n", 3));
    close(fds[VELO_LAUNCHER_SLOT_STDIN]);
    char buf[64];
    read_all(fds[VELO_LAUNCHER_SLOT_STDOUT], buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("out=hi\n", buf);
    read_all(fds[VELO_LAUNCHER_SLOT_STDERR], buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("err\n", buf);
    close(fds[VELO_LAUNCHER_SLOT_STDOUT]);
    close(fds[VELO_LAUNCHER_SLOT_STDERR]);
    TEST_ASSERT_EQUAL_INT(0, reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]));
}

static void
test_the_child_runs_in_the_callers_current_directory(void)
{
    char before[4096];
    TEST_ASSERT_NOT_NULL(getcwd(before, sizeof(before)));
    TEST_ASSERT_EQUAL_INT(0, chdir("/"));
    static const char script[] = "pwd";
    int fds[VELO_LAUNCHER_SLOTS];
    int rc = velo_launcher_spawn(script, sizeof(script),
                                 1u << VELO_LAUNCHER_SLOT_STDOUT, fds);
    TEST_ASSERT_EQUAL_INT(0, chdir(before));
    TEST_ASSERT_EQUAL_INT(0, rc);
    char buf[64];
    read_all(fds[VELO_LAUNCHER_SLOT_STDOUT], buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("/\n", buf);
    close(fds[VELO_LAUNCHER_SLOT_STDOUT]);
    close(fds[VELO_LAUNCHER_SLOT_REPLY]);
}

/* A child that outlives its owner holds the stdout pipe open, so EOF on the
 * read end is what proves it died. */
static void
test_closing_the_reply_socket_ends_the_child(void)
{
    static const char script[] = "sleep\0"
                                 "300";
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn(script, sizeof(script),
                               1u << VELO_LAUNCHER_SLOT_STDOUT, fds));
    close(fds[VELO_LAUNCHER_SLOT_REPLY]);
    char buf[8];
    TEST_ASSERT_EQUAL_size_t(
        0, read_all(fds[VELO_LAUNCHER_SLOT_STDOUT], buf, sizeof(buf)));
    close(fds[VELO_LAUNCHER_SLOT_STDOUT]);
}

/* A child that ignores SIGTERM takes the SIGKILL arm. */
static void
test_a_child_that_ignores_sigterm_is_killed(void)
{
    static const char script[] =
        "sh\0-c\0trap '' TERM; echo up; while :; do sleep 1; done";
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn(script, sizeof(script),
                               1u << VELO_LAUNCHER_SLOT_STDOUT, fds));
    int reply = fds[VELO_LAUNCHER_SLOT_REPLY];
    int out = fds[VELO_LAUNCHER_SLOT_STDOUT];
    struct pollfd p = {out, POLLIN, 0};
    TEST_ASSERT_EQUAL_INT(1, poll(&p, 1, 30000)); /* The trap is installed. */
    close(reply);
    /* The loop's `sleep` keeps the pipe open past its parent's death for up
     * to a second; EOF is still bounded by grace + that second. */
    char buf[64];
    read_all(out, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("up\n", buf);
    close(out);
}

/* What the parent's death does, whatever killed it. */
static void
test_stopping_the_launcher_ends_a_live_child(void)
{
    static const char script[] = "sleep\0"
                                 "300";
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn(script, sizeof(script),
                               1u << VELO_LAUNCHER_SLOT_STDOUT, fds));
    velo_launcher_stop();
    char buf[8];
    TEST_ASSERT_EQUAL_size_t(
        0, read_all(fds[VELO_LAUNCHER_SLOT_STDOUT], buf, sizeof(buf)));
    close(fds[VELO_LAUNCHER_SLOT_STDOUT]);
    close(fds[VELO_LAUNCHER_SLOT_REPLY]);
}

/* A sibling must not hold anything of an earlier child's. */
#if defined(__linux__)
static void
test_a_child_inherits_stdio_and_clean_signals_only(void)
{
    static const char sibling[] = "sleep\0"
                                  "300";
    static const char script[] =
        "sh\0-c\0ls /proc/self/fd | wc -l; grep -E 'SigIgn|SigBlk' "
        "/proc/self/status";
    int live[VELO_LAUNCHER_SLOTS];
    int fds[VELO_LAUNCHER_SLOTS];
    unsigned out = 1u << VELO_LAUNCHER_SLOT_STDOUT;
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn(sibling, sizeof(sibling), out, live));
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn(script, sizeof(script), out, fds));
    char buf[256];
    read_all(fds[VELO_LAUNCHER_SLOT_STDOUT], buf, sizeof(buf));
    /* wc's ls: 0, 1, 2 and ls's own directory fd. */
    TEST_ASSERT_EQUAL_INT(4, atoi(buf));
    /* The shell ignores nothing of its own here. */
    TEST_ASSERT_NOT_NULL(strstr(buf, "SigBlk:\t0000000000000000"));
    TEST_ASSERT_NOT_NULL(strstr(buf, "SigIgn:\t0000000000000000"));
    close(fds[VELO_LAUNCHER_SLOT_STDOUT]);
    TEST_ASSERT_EQUAL_INT(0, reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]));
    close(live[VELO_LAUNCHER_SLOT_STDOUT]);
    close(live[VELO_LAUNCHER_SLOT_REPLY]);
}

/* This process's child named velo-launcher, or -1. */
static pid_t
launcher_pid(void)
{
    pid_t found = -1;
    DIR *proc = opendir("/proc");
    TEST_ASSERT_NOT_NULL(proc);
    struct dirent *e;
    while (found < 0 && (e = readdir(proc)) != NULL) {
        char path[300];
        char line[512];
        snprintf(path, sizeof(path), "/proc/%s/stat", e->d_name);
        FILE *f = fopen(path, "r");
        if (f == NULL) {
            continue;
        }
        int pid = 0;
        int ppid = 0;
        char comm[32] = "";
        if (fgets(line, sizeof(line), f) != NULL &&
            sscanf(line, "%d (%31[^)]) %*c %d", &pid, comm, &ppid) == 3 &&
            ppid == (int)getpid() && strcmp(comm, "velo-launcher") == 0) {
            found = (pid_t)pid;
        }
        fclose(f);
    }
    closedir(proc);
    return found;
}

/* Parks until a byte or EOF arrives on the descriptor at @p arg. */
static void *
park_on_pipe(void *arg)
{
    char byte;
    ssize_t n = read(*(const int *)arg, &byte, 1);
    (void)n;
    return NULL;
}

/* A launcher forked while another thread runs still answers its child. It
 * keeps SIGCHLD blocked and reads it from a signalfd: under ThreadSanitizer a
 * process forked from a multithreaded one runs no signal handler, and the
 * child was never reaped (that hang needs a TSan build; the mask is the pin
 * every build holds). */
static void
test_a_launcher_forked_beside_a_thread_reaps_its_child(void)
{
    velo_launcher_stop();
    int gate[2];
    TEST_ASSERT_EQUAL_INT(0, pipe(gate));
    velo_thread_t parked;
    TEST_ASSERT_EQUAL_INT(0,
                          velo_thread_spawn(&parked, park_on_pipe, &gate[0]));
    TEST_ASSERT_TRUE(velo_launcher_boot());
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        0,
        velo_launcher_spawn(SH_ARGV("exit 3"), SH_ARGV_LEN("exit 3"), 0, fds));
    TEST_ASSERT_EQUAL_INT(3, reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]));
    pid_t pid = launcher_pid();
    TEST_ASSERT_TRUE(pid > 0);
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/status", (int)pid);
    FILE *f = fopen(path, "r");
    TEST_ASSERT_NOT_NULL(f);
    char line[256];
    unsigned long long blocked = 0;
    bool seen = false;
    while (fgets(line, sizeof(line), f) != NULL) {
        if (sscanf(line, "SigBlk: %llx", &blocked) == 1) {
            seen = true;
        }
    }
    fclose(f);
    TEST_ASSERT_TRUE(seen);
    TEST_ASSERT_TRUE((blocked >> (SIGCHLD - 1)) & 1u);
    close(gate[1]);
    TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&parked));
    close(gate[0]);
}
#endif

/* SIGTERM, not the SIGKILL that follows the grace: a child that kept SIGTERM
 * ignored would take the whole grace to die. */
static void
test_a_child_dies_of_sigterm_inside_the_grace(void)
{
    static const char script[] = "sleep\0"
                                 "300";
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn(script, sizeof(script),
                               1u << VELO_LAUNCHER_SLOT_STDOUT, fds));
    close(fds[VELO_LAUNCHER_SLOT_REPLY]);
    time_t start = time(NULL);
    char buf[8];
    read_all(fds[VELO_LAUNCHER_SLOT_STDOUT], buf, sizeof(buf));
    close(fds[VELO_LAUNCHER_SLOT_STDOUT]);
    TEST_ASSERT_TRUE(time(NULL) - start < VELO_LAUNCHER_GRACE_MS / 1000);
}

/* A child that outlives SIGTERM still gets its line, as -SIGKILL. */
static void
test_a_stopped_launcher_reports_the_kill(void)
{
    static const char script[] =
        "sh\0-c\0trap '' TERM; echo up; while :; do sleep 1; done";
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn(script, sizeof(script),
                               1u << VELO_LAUNCHER_SLOT_STDOUT, fds));
    struct pollfd p = {fds[VELO_LAUNCHER_SLOT_STDOUT], POLLIN, 0};
    TEST_ASSERT_EQUAL_INT(1, poll(&p, 1, 30000));
    velo_launcher_stop();
    TEST_ASSERT_EQUAL_INT64(-SIGKILL, reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]));
    close(fds[VELO_LAUNCHER_SLOT_STDOUT]);
}

/* The real thing: a process that boots a launcher and is SIGKILLed takes its
 * child with it. The child alone holds the write end of `held` as its stdout
 * after the helper dies, so EOF here proves it gone. */
static void
test_sigkill_of_the_parent_ends_the_child(void)
{
    velo_launcher_stop();
    int held[2];
    TEST_ASSERT_EQUAL_INT(0, pipe(held));
    pid_t helper = fork();
    TEST_ASSERT_TRUE(helper >= 0);
    if (helper == 0) {
        static const char script[] = "sh\0-c\0echo up; exec sleep 300";
        close(held[0]);
        dup2(held[1], STDOUT_FILENO);
        close(held[1]);
        velo_launcher_boot();
        int fds[VELO_LAUNCHER_SLOTS];
        if (velo_launcher_spawn(script, sizeof(script), 0, fds) != 0) {
            _exit(1);
        }
        close(STDOUT_FILENO); /* The child's copy is the last one. */
        poll(NULL, 0, 200);   /* The child reaches its `sleep`. */
        raise(SIGKILL);
        _exit(1);
    }
    close(held[1]);
    int status;
    TEST_ASSERT_EQUAL_INT(helper, waitpid(helper, &status, 0));
    TEST_ASSERT_TRUE(WIFSIGNALED(status));
    TEST_ASSERT_EQUAL_INT(0, fcntl(held[0], F_SETFL, O_NONBLOCK));
    char buf[16];
    TEST_ASSERT_EQUAL_STRING_LEN("up\n", buf,
                                 read_all(held[0], buf, sizeof(buf)));
    close(held[0]);
}

/* Out of descriptors, a request gets an answer, never a hang. */
static void
test_a_launcher_out_of_descriptors_still_answers(void)
{
    velo_launcher_stop();
    struct rlimit was;
    struct rlimit low;
    TEST_ASSERT_EQUAL_INT(0, getrlimit(RLIMIT_NOFILE, &was));
    low = was;
    low.rlim_cur = 12;
    pid_t helper = fork();
    TEST_ASSERT_TRUE(helper >= 0);
    if (helper == 0) {
        /* Every spawn below sleeps, so the launcher's table fills. */
        static const char script[] = "sleep\0"
                                     "300";
        setrlimit(RLIMIT_NOFILE, &low);
        velo_launcher_boot();
        low.rlim_cur = was.rlim_cur;
        setrlimit(RLIMIT_NOFILE, &low);
        int seen_full = 0;
        for (int i = 0; i < 16 && !seen_full; i++) {
            int fds[VELO_LAUNCHER_SLOTS];
            if (velo_launcher_spawn(script, sizeof(script), 0, fds) != 0) {
                _exit(2);
            }
            struct pollfd p = {fds[VELO_LAUNCHER_SLOT_REPLY], POLLIN, 0};
            if (poll(&p, 1, 300) == 1) {
                char line[32] = {0};
                ssize_t n = read(fds[VELO_LAUNCHER_SLOT_REPLY], line, 31);
                seen_full =
                    n > 0 && atoll(line) >= VELO_LAUNCHER_REPLY_SPAWN_ERROR;
            }
        }
        _exit(seen_full ? 0 : 3);
    }
    int status;
    TEST_ASSERT_EQUAL_INT(helper, waitpid(helper, &status, 0));
    TEST_ASSERT_TRUE(WIFEXITED(status));
    TEST_ASSERT_EQUAL_INT(0, WEXITSTATUS(status));
}

/* The background `sleep` holds the stdout pipe, so EOF there is its death. */
static void
test_a_stop_ends_what_the_child_started(void)
{
    static const char script[] = "sh\0-c\0sleep 300 & echo up; wait";
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn(script, sizeof(script),
                               1u << VELO_LAUNCHER_SLOT_STDOUT, fds));
    struct pollfd p = {fds[VELO_LAUNCHER_SLOT_STDOUT], POLLIN, 0};
    TEST_ASSERT_EQUAL_INT(1, poll(&p, 1, 30000));
    close(fds[VELO_LAUNCHER_SLOT_REPLY]);
    char buf[8];
    (void)read_all(fds[VELO_LAUNCHER_SLOT_STDOUT], buf, sizeof(buf));
    close(fds[VELO_LAUNCHER_SLOT_STDOUT]);
}

/* The child dies of its SIGTERM at once; the grandchild outlives it, and only
 * the sweep's note of it can send the SIGKILL. */
static void
test_a_grandchild_that_ignores_sigterm_is_killed_after_its_parent(void)
{
    static const char script[] =
        "sh\0-c\0(trap '' TERM; echo up; exec sleep 300) & wait";
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn(script, sizeof(script),
                               1u << VELO_LAUNCHER_SLOT_STDOUT, fds));
    struct pollfd p = {fds[VELO_LAUNCHER_SLOT_STDOUT], POLLIN, 0};
    TEST_ASSERT_EQUAL_INT(1, poll(&p, 1, 30000));
    close(fds[VELO_LAUNCHER_SLOT_REPLY]);
    char buf[8];
    (void)read_all(fds[VELO_LAUNCHER_SLOT_STDOUT], buf, sizeof(buf));
    close(fds[VELO_LAUNCHER_SLOT_STDOUT]);
}

static void
test_stopping_the_launcher_ends_what_a_live_child_started(void)
{
    static const char script[] =
        "sh\0-c\0(trap '' TERM; echo up; exec sleep 300) & wait";
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn(script, sizeof(script),
                               1u << VELO_LAUNCHER_SLOT_STDOUT, fds));
    struct pollfd p = {fds[VELO_LAUNCHER_SLOT_STDOUT], POLLIN, 0};
    TEST_ASSERT_EQUAL_INT(1, poll(&p, 1, 30000));
    velo_launcher_stop();
    char buf[8];
    (void)read_all(fds[VELO_LAUNCHER_SLOT_STDOUT], buf, sizeof(buf));
    close(fds[VELO_LAUNCHER_SLOT_STDOUT]);
    close(fds[VELO_LAUNCHER_SLOT_REPLY]);
}

/* A child that exits on its own was not stopped. What it left runs on, under
 * the launcher, unharmed by a stop next door. */
static void
test_what_a_child_leaves_behind_is_not_swept(void)
{
    /* $4 of its own stat is its parent's pid, once its first parent is gone. */
    static const char left[] =
        "sh\0-c\0sh -c 'sleep 1; set -- $(cat /proc/$$/stat); "
        "cat /proc/$4/comm' &";
    static const char other[] = "sleep\0"
                                "300";
    int fds[VELO_LAUNCHER_SLOTS];
    int stop[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn(left, sizeof(left),
                               1u << VELO_LAUNCHER_SLOT_STDOUT, fds));
    TEST_ASSERT_EQUAL_INT(0, reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]));
    TEST_ASSERT_EQUAL_INT(0,
                          velo_launcher_spawn(other, sizeof(other), 0, stop));
    close(stop[VELO_LAUNCHER_SLOT_REPLY]);
    char buf[16];
    (void)read_all(fds[VELO_LAUNCHER_SLOT_STDOUT], buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("velo-launcher\n", buf);
    close(fds[VELO_LAUNCHER_SLOT_STDOUT]);
}

/* A non-blocking write end, as a task holds it: the child must not see EAGAIN
 * (dd, since head retries it),
 * and the caller's end must stay non-blocking. */
static void
test_a_child_inherits_a_nonblocking_pipe_as_blocking(void)
{
    static const char script[] =
        "sh\0-c\0dd if=/dev/zero bs=65536 count=5 2>/dev/null; "
        "echo status=$? >&2";
    int out[2];
    int err[2];
    TEST_ASSERT_EQUAL_INT(0, pipe(out));
    TEST_ASSERT_EQUAL_INT(0, pipe(err));
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_set_nonblocking(out[1]));
    int inherit[3] = {-1, out[1], err[1]};
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn_stdio(script, sizeof(script), 0, inherit, fds));
    TEST_ASSERT_TRUE((fcntl(out[1], F_GETFL) & O_NONBLOCK) != 0);
    close(out[1]);
    close(err[1]);
    static char buf[327681];
    /* Late, so that the child has met the full pipe. */
    usleep(100000);
    TEST_ASSERT_EQUAL_size_t(327680, read_all(out[0], buf, sizeof(buf)));
    char line[32];
    (void)read_all(err[0], line, sizeof(line));
    TEST_ASSERT_EQUAL_STRING("status=0\n", line);
    close(out[0]);
    close(err[0]);
    TEST_ASSERT_EQUAL_INT(0, reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]));
}

/* The read side: the child meets an empty pipe first, and must wait, not see
 * EAGAIN. Off Linux the end is held blocking until the child has exited
 * (velo/launcher.h). */
static void
test_a_child_reads_a_nonblocking_pipe_as_blocking(void)
{
    static const char script[] = "sh\0-c\0cat; echo status=$? >&2";
    int in[2];
    int err[2];
    TEST_ASSERT_EQUAL_INT(0, pipe(in));
    TEST_ASSERT_EQUAL_INT(0, pipe(err));
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_set_nonblocking(in[0]));
    int inherit[3] = {in[0], -1, err[1]};
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn_stdio(script, sizeof(script),
                                     1u << VELO_LAUNCHER_SLOT_STDOUT, inherit,
                                     fds));
    close(err[1]);
    usleep(100000);
    TEST_ASSERT_EQUAL_INT(6, write(in[1], "hello\n", 6));
    close(in[1]);
    char buf[16];
    (void)read_all(fds[VELO_LAUNCHER_SLOT_STDOUT], buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("hello\n", buf);
    (void)read_all(err[0], buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("status=0\n", buf);
    close(err[0]);
    close(fds[VELO_LAUNCHER_SLOT_STDOUT]);
    TEST_ASSERT_EQUAL_INT(0, reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]));
    TEST_ASSERT_TRUE((fcntl(in[0], F_GETFL) & O_NONBLOCK) != 0);
    close(in[0]);
}

/* Two children on one non-blocking stdin pipe: it stays held blocking until
 * the last has exited, and is non-blocking after. */
static void
test_overlapping_children_hold_a_stdin_pipe_until_the_last_exits(void)
{
    static const char script[] = "sh\0-c\0cat";
    int in[2];
    TEST_ASSERT_EQUAL_INT(0, pipe(in));
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_set_nonblocking(in[0]));
    int inherit[3] = {in[0], -1, -1};
    int a[VELO_LAUNCHER_SLOTS];
    int b[VELO_LAUNCHER_SLOTS];
    unsigned cap = 1u << VELO_LAUNCHER_SLOT_STDOUT;
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn_stdio(script, sizeof(script), cap, inherit, a));
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn_stdio(script, sizeof(script), cap, inherit, b));
    usleep(100000);
    /* Both are waiting on an empty pipe; EOF ends both. */
    close(in[1]);
    char buf[8];
    (void)read_all(a[VELO_LAUNCHER_SLOT_STDOUT], buf, sizeof(buf));
    (void)read_all(b[VELO_LAUNCHER_SLOT_STDOUT], buf, sizeof(buf));
    TEST_ASSERT_EQUAL_INT(0, reply_of(a[VELO_LAUNCHER_SLOT_REPLY]));
    TEST_ASSERT_EQUAL_INT(0, reply_of(b[VELO_LAUNCHER_SLOT_REPLY]));
    TEST_ASSERT_TRUE((fcntl(in[0], F_GETFL) & O_NONBLOCK) != 0);
    close(in[0]);
    close(a[VELO_LAUNCHER_SLOT_STDOUT]);
    close(b[VELO_LAUNCHER_SLOT_STDOUT]);
}

/* stdout and stderr on one pipe keep the child's order. */
static void
test_stdout_and_stderr_on_one_pipe_keep_their_order(void)
{
    static const char script[] = "sh\0-c\0echo a; echo b >&2; echo c";
    int out[2];
    TEST_ASSERT_EQUAL_INT(0, pipe(out));
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_set_nonblocking(out[0]));
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_set_nonblocking(out[1]));
    int inherit[3] = {-1, out[1], out[1]};
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn_stdio(script, sizeof(script), 0, inherit, fds));
    close(out[1]);
    char buf[16];
    TEST_ASSERT_EQUAL_STRING_LEN("a\nb\nc\n", buf,
                                 read_all(out[0], buf, sizeof(buf)));
    close(out[0]);
    TEST_ASSERT_EQUAL_INT(0, reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]));
}

/* The exit line waits until what the child wrote has reached the caller's
 * pipe: here a full one, drained slowly, so a relay could not keep up. What
 * was read plus what is queued at the line is everything. */
static void
test_the_exit_line_waits_for_what_the_child_wrote(void)
{
    static const char script[] =
        "sh\0-c\0dd if=/dev/zero bs=1000 count=20 2>/dev/null";
    int out[2];
    TEST_ASSERT_EQUAL_INT(0, pipe(out));
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_set_nonblocking(out[0]));
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_set_nonblocking(out[1]));
    static char fill[4096];
    size_t pre = 0;
    ssize_t n;
    while ((n = write(out[1], fill, sizeof(fill))) > 0) {
        pre += (size_t)n;
    }
    int inherit[3] = {-1, out[1], -1};
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn_stdio(script, sizeof(script), 0, inherit, fds));
    close(out[1]);
    usleep(300000);
    struct pollfd rp = {fds[VELO_LAUNCHER_SLOT_REPLY], POLLIN, 0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, poll(&rp, 1, 0), "early reply");
    static char buf[1 << 20];
    size_t got = 0;
    for (;;) {
        if (poll(&rp, 1, 0) == 1) {
            break;
        }
        n = read(out[0], buf, 512);
        if (n > 0) {
            got += (size_t)n;
        } else {
            usleep(1000);
        }
    }
    int queued = 0;
    TEST_ASSERT_EQUAL_INT(0, ioctl(out[0], FIONREAD, &queued));
    TEST_ASSERT_EQUAL_size_t(pre + 20000, got + (size_t)queued);
    while ((n = read(out[0], buf, sizeof(buf))) > 0) {
        got += (size_t)n;
    }
    close(out[0]);
    TEST_ASSERT_EQUAL_INT(0, reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]));
}

/* Closing the reply socket stops a child whose streams are inherited pipes:
 * EOF on its stdout pipe is its end. */
static void
test_closing_the_reply_socket_ends_a_child_on_inherited_pipes(void)
{
    static const char script[] = "sh\0-c\0echo up; exec sleep 300";
    int out[2];
    TEST_ASSERT_EQUAL_INT(0, pipe(out));
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_set_nonblocking(out[0]));
    int inherit[3] = {-1, out[1], -1};
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn_stdio(script, sizeof(script), 0, inherit, fds));
    close(out[1]);
    struct pollfd p = {out[0], POLLIN, 0};
    TEST_ASSERT_EQUAL_INT(1, poll(&p, 1, 30000));
    close(fds[VELO_LAUNCHER_SLOT_REPLY]);
    time_t start = time(NULL);
    char buf[8];
    TEST_ASSERT_EQUAL_STRING_LEN("up\n", buf,
                                 read_all(out[0], buf, sizeof(buf)));
    TEST_ASSERT_TRUE(time(NULL) - start < VELO_LAUNCHER_GRACE_MS / 1000 + 5);
    close(out[0]);
}

/* A shutdown of the reply's write side is a stop whose status still comes
 * back: the child's death by SIGTERM. */
static void
test_a_write_shutdown_stops_the_child_and_answers(void)
{
    static const char script[] = "sleep\0"
                                 "300";
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(0,
                          velo_launcher_spawn(script, sizeof(script), 0, fds));
    TEST_ASSERT_EQUAL_INT(
        0, velo_ipc_shutdown_write(fds[VELO_LAUNCHER_SLOT_REPLY]));
    TEST_ASSERT_EQUAL_INT64(-SIGTERM, reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]));
}

/* The same stop of a child that ignores SIGTERM answers its SIGKILL, after
 * the grace. */
static void
test_a_write_shutdown_kills_a_child_that_ignores_sigterm(void)
{
    static const char script[] =
        "sh\0-c\0trap '' TERM; echo up; exec sleep 300";
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn(script, sizeof(script),
                               1u << VELO_LAUNCHER_SLOT_STDOUT, fds));
    struct pollfd p = {fds[VELO_LAUNCHER_SLOT_STDOUT], POLLIN, 0};
    TEST_ASSERT_EQUAL_INT(1, poll(&p, 1, 30000)); /* The trap is installed. */
    TEST_ASSERT_EQUAL_INT(
        0, velo_ipc_shutdown_write(fds[VELO_LAUNCHER_SLOT_REPLY]));
    TEST_ASSERT_EQUAL_INT64(-SIGKILL, reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]));
    close(fds[VELO_LAUNCHER_SLOT_STDOUT]);
}

/* Through a relay (off Linux, a child on an inherited non-blocking pipe) the
 * shutdown reaches the launcher as a stop and the status still comes back. */
static void
test_a_write_shutdown_through_inherited_pipes_answers(void)
{
    static const char script[] = "sh\0-c\0echo up; exec sleep 300";
    int out[2];
    TEST_ASSERT_EQUAL_INT(0, pipe(out));
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_set_nonblocking(out[0]));
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_set_nonblocking(out[1]));
    int inherit[3] = {-1, out[1], -1};
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn_stdio(script, sizeof(script), 0, inherit, fds));
    close(out[1]);
    struct pollfd p = {out[0], POLLIN, 0};
    TEST_ASSERT_EQUAL_INT(1, poll(&p, 1, 30000));
    TEST_ASSERT_EQUAL_INT(
        0, velo_ipc_shutdown_write(fds[VELO_LAUNCHER_SLOT_REPLY]));
    TEST_ASSERT_EQUAL_INT64(-SIGTERM, reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]));
    char buf[8];
    TEST_ASSERT_EQUAL_STRING_LEN("up\n", buf,
                                 read_all(out[0], buf, sizeof(buf)));
    close(out[0]);
}

/* A given environment is the child's whole one, and its PATH finds the
 * program. */
static void
test_a_given_environment_is_the_childs_whole_one(void)
{
    static const char env[] = "A=one\0B=two words\0PATH=/usr/bin:/bin";
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn_env(SH_ARGV("echo \"$A|$B|${HOME-none}\""),
                                   SH_ARGV_LEN("echo \"$A|$B|${HOME-none}\""),
                                   env, sizeof(env),
                                   1u << VELO_LAUNCHER_SLOT_STDOUT, NULL, fds));
    char buf[64];
    read_all(fds[VELO_LAUNCHER_SLOT_STDOUT], buf, sizeof(buf));
    close(fds[VELO_LAUNCHER_SLOT_STDOUT]);
    TEST_ASSERT_EQUAL_STRING("one|two words|none\n", buf);
    TEST_ASSERT_EQUAL_INT(0, reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]));
    /* An empty one leaves `env` nothing to print. */
    static const char argv[] = "env";
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn_env(argv, sizeof(argv), "", 0,
                                   1u << VELO_LAUNCHER_SLOT_STDOUT, NULL, fds));
    read_all(fds[VELO_LAUNCHER_SLOT_STDOUT], buf, sizeof(buf));
    close(fds[VELO_LAUNCHER_SLOT_STDOUT]);
    TEST_ASSERT_EQUAL_STRING("", buf);
    TEST_ASSERT_EQUAL_INT(0, reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]));
    TEST_ASSERT_EQUAL_INT(
        EINVAL,
        velo_launcher_spawn_env(argv, sizeof(argv), "=x", 3, 0, NULL, fds));
    TEST_ASSERT_EQUAL_INT(
        EINVAL,
        velo_launcher_spawn_env(argv, sizeof(argv), "x", 2, 0, NULL, fds));
    TEST_ASSERT_EQUAL_INT(
        EINVAL, velo_launcher_spawn_env("\x01", 2, NULL, 0, 0, NULL, fds));
}

/* IGNORE_INT leaves SIGINT and SIGQUIT ignored in the child, with the group
 * mark and an environment ahead of it on the wire; without it they are the
 * defaults and the child dies of its own signal. */
static void
test_ignore_int_starts_the_child_with_both_ignored(void)
{
    static const char env[] = "PATH=/usr/bin:/bin";
    static const char argv[] =
        "sh\0-c\0kill -s INT $$; kill -s QUIT $$; echo ok";
    char buf[16];
    int fds[VELO_LAUNCHER_SLOTS];
    unsigned both = VELO_LAUNCHER_OWN_GROUP | VELO_LAUNCHER_IGNORE_INT;
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn_env(argv, sizeof(argv), env, sizeof(env),
                                   both | (1u << VELO_LAUNCHER_SLOT_STDOUT),
                                   NULL, fds));
    read_all(fds[VELO_LAUNCHER_SLOT_STDOUT], buf, sizeof(buf));
    close(fds[VELO_LAUNCHER_SLOT_STDOUT]);
    TEST_ASSERT_EQUAL_STRING("ok\n", buf);
    TEST_ASSERT_EQUAL_INT(0, reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]));
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn(argv, sizeof(argv),
                               1u << VELO_LAUNCHER_SLOT_STDOUT, fds));
    read_all(fds[VELO_LAUNCHER_SLOT_STDOUT], buf, sizeof(buf));
    close(fds[VELO_LAUNCHER_SLOT_STDOUT]);
    TEST_ASSERT_EQUAL_STRING("", buf);
    TEST_ASSERT_EQUAL_INT64(-SIGINT, reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]));
    TEST_ASSERT_EQUAL_INT(
        EINVAL, velo_launcher_spawn("\x03", 2, VELO_LAUNCHER_IGNORE_INT, fds));
    /* The marks do not count against the arguments' limit. */
    static char big[VELO_LAUNCHER_MAX_ARGV_BYTES];
    memset(big, 'x', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\0';
    TEST_ASSERT_EQUAL_INT(0, velo_launcher_spawn(big, sizeof(big), both, fds));
    TEST_ASSERT_TRUE(reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]) >
                     VELO_LAUNCHER_REPLY_SPAWN_ERROR);
}

/* An environment near its limit travels in one request beside the arguments;
 * past it the call refuses. */
static void
test_a_large_environment_reaches_the_child(void)
{
    static char env[VELO_LAUNCHER_MAX_ENV_BYTES + 1];
    static const char head[] = "PATH=/usr/bin:/bin";
    memcpy(env, head, sizeof(head));
    size_t value = VELO_LAUNCHER_MAX_ENV_BYTES - sizeof(head) - 5;
    memcpy(env + sizeof(head), "BIG=", 4);
    memset(env + sizeof(head) + 4, 'v', value);
    size_t len = sizeof(head) + 4 + value + 1;
    env[len - 1] = '\0';
    TEST_ASSERT_EQUAL_size_t(VELO_LAUNCHER_MAX_ENV_BYTES, len);
    static const char argv[] = "sh\0-c\0echo ${#BIG}";
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn_env(argv, sizeof(argv), env, len,
                                   1u << VELO_LAUNCHER_SLOT_STDOUT, NULL, fds));
    char buf[32];
    read_all(fds[VELO_LAUNCHER_SLOT_STDOUT], buf, sizeof(buf));
    close(fds[VELO_LAUNCHER_SLOT_STDOUT]);
    char want[32];
    snprintf(want, sizeof(want), "%zu\n", value);
    TEST_ASSERT_EQUAL_STRING(want, buf);
    TEST_ASSERT_EQUAL_INT(0, reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]));
    env[len - 1] = 'v'; /* one byte longer, still NUL-terminated */
    env[len] = '\0';
    TEST_ASSERT_EQUAL_INT(E2BIG,
                          velo_launcher_spawn_env(argv, sizeof(argv), env,
                                                  len + 1, 0, NULL, fds));
}

/* A named directory is opened at the call, so a missing one fails there; the
 * child starts in it, and a program name with a separator resolves there. */
static void
test_a_named_directory_is_the_childs(void)
{
    velo_launcher_dir_t *dir = NULL;
    TEST_ASSERT_EQUAL_INT(ENOENT,
                          velo_launcher_dir_open("/velo-no-such-dir", &dir));
    TEST_ASSERT_EQUAL_INT(ENOTDIR, velo_launcher_dir_open("/dev/null", &dir));
    TEST_ASSERT_EQUAL_INT(0, velo_launcher_dir_open("/bin", &dir));
    static const char argv[] = "./sh\0-c\0pwd -P";
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn_in(argv, sizeof(argv), NULL, 0, dir,
                                  1u << VELO_LAUNCHER_SLOT_STDOUT, NULL, fds));
    velo_launcher_dir_close(dir);
    char buf[64];
    read_all(fds[VELO_LAUNCHER_SLOT_STDOUT], buf, sizeof(buf));
    close(fds[VELO_LAUNCHER_SLOT_STDOUT]);
    char real[PATH_MAX];
    TEST_ASSERT_NOT_NULL(realpath("/bin", real));
    char want[PATH_MAX + 2];
    snprintf(want, sizeof(want), "%s\n", real);
    TEST_ASSERT_EQUAL_STRING(want, buf);
    TEST_ASSERT_EQUAL_INT(0, reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]));
    velo_launcher_dir_close(NULL);
}

static void
test_limits_and_no_launcher_are_refused_at_the_call(void)
{
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        E2BIG,
        velo_launcher_spawn("x", VELO_LAUNCHER_MAX_ARGV_BYTES + 1, 0, fds));
    velo_launcher_stop();
    TEST_ASSERT_EQUAL_INT(ECHILD, velo_launcher_spawn("true", 5, 0, fds));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_quoting_follows_the_msvcrt_rules);
    RUN_TEST(test_exit_status_arrives_on_the_reply_socket);
    RUN_TEST(test_a_signal_death_is_negative);
    RUN_TEST(test_a_missing_program_reports_its_errno);
    RUN_TEST(test_captured_streams_are_pipes_the_launcher_does_not_relay);
    RUN_TEST(test_the_child_runs_in_the_callers_current_directory);
    RUN_TEST(test_closing_the_reply_socket_ends_the_child);
    RUN_TEST(test_a_child_that_ignores_sigterm_is_killed);
    RUN_TEST(test_stopping_the_launcher_ends_a_live_child);
    RUN_TEST(test_a_given_environment_is_the_childs_whole_one);
#if defined(__linux__)
    RUN_TEST(test_a_child_inherits_stdio_and_clean_signals_only);
    RUN_TEST(test_a_launcher_forked_beside_a_thread_reaps_its_child);
#endif
    RUN_TEST(test_a_child_dies_of_sigterm_inside_the_grace);
    RUN_TEST(test_a_stopped_launcher_reports_the_kill);
    RUN_TEST(test_sigkill_of_the_parent_ends_the_child);
    RUN_TEST(test_a_launcher_out_of_descriptors_still_answers);
#if defined(__linux__)
    RUN_TEST(test_a_stop_ends_what_the_child_started);
    RUN_TEST(test_a_grandchild_that_ignores_sigterm_is_killed_after_its_parent);
    RUN_TEST(test_stopping_the_launcher_ends_what_a_live_child_started);
    RUN_TEST(test_what_a_child_leaves_behind_is_not_swept);
#endif
    RUN_TEST(test_a_child_inherits_a_nonblocking_pipe_as_blocking);
    RUN_TEST(test_a_child_reads_a_nonblocking_pipe_as_blocking);
    RUN_TEST(test_overlapping_children_hold_a_stdin_pipe_until_the_last_exits);
    RUN_TEST(test_stdout_and_stderr_on_one_pipe_keep_their_order);
    RUN_TEST(test_the_exit_line_waits_for_what_the_child_wrote);
    RUN_TEST(test_closing_the_reply_socket_ends_a_child_on_inherited_pipes);
    RUN_TEST(test_a_write_shutdown_stops_the_child_and_answers);
    RUN_TEST(test_a_write_shutdown_kills_a_child_that_ignores_sigterm);
    RUN_TEST(test_a_write_shutdown_through_inherited_pipes_answers);
    RUN_TEST(test_ignore_int_starts_the_child_with_both_ignored);
    RUN_TEST(test_a_large_environment_reaches_the_child);
    RUN_TEST(test_a_named_directory_is_the_childs);
    RUN_TEST(test_limits_and_no_launcher_are_refused_at_the_call);
    return UNITY_END();
}

#else /* _WIN32 */

#include "velo/ipc.h"

#define CMD_ARGV(line) ("cmd\0/c\0" line)
#define CMD_ARGV_LEN(line) (sizeof("cmd\0/c\0" line))

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* Reads a non-blocking socket to EOF. */
static size_t
read_all(int fd, char *buf, size_t cap)
{
    size_t len = 0;
    for (;;) {
        TEST_ASSERT_EQUAL_INT(1, velo_ipc_poll_in(fd, 60000));
        uint32_t n = 0;
        if (velo_ipc_read(fd, buf + len, (uint32_t)(cap - 1 - len), &n) != 0) {
            continue; /* The poll's wakeup raced an empty read. */
        }
        if (n == 0) {
            break;
        }
        len += n;
    }
    buf[len] = '\0';
    return len;
}

static long long
reply_of(int fd)
{
    char line[32];
    TEST_ASSERT_TRUE(read_all(fd, line, sizeof(line)) > 1);
    velo_ipc_close(fd);
    return atoll(line);
}

static void
test_exit_status_arrives_on_the_reply_socket(void)
{
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(0,
                          velo_launcher_spawn(CMD_ARGV("exit 3"),
                                              CMD_ARGV_LEN("exit 3"), 0, fds));
    TEST_ASSERT_EQUAL_INT(3, reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]));
}

static void
test_a_missing_program_reports_its_errno(void)
{
    static const char argv[] = "velo-no-such-program";
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(0, velo_launcher_spawn(argv, sizeof(argv), 0, fds));
    TEST_ASSERT_EQUAL_INT64(VELO_LAUNCHER_REPLY_SPAWN_ERROR + ENOENT,
                            reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]));
}

static void
test_a_batch_file_is_refused(void)
{
    static const char *const names[] = {"harmless.CMD", "harmless.bat",
                                        "harmless.bat.", "harmless.cmd ",
                                        "harmless.bat. ."};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        int fds[VELO_LAUNCHER_SLOTS];
        TEST_ASSERT_EQUAL_INT(
            0, velo_launcher_spawn(names[i], strlen(names[i]) + 1, 0, fds));
        TEST_ASSERT_EQUAL_INT64(VELO_LAUNCHER_REPLY_SPAWN_ERROR + EINVAL,
                                reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]));
    }
}

static void
test_captured_streams_are_sockets(void)
{
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn(CMD_ARGV("echo out"), CMD_ARGV_LEN("echo out"),
                               (1u << VELO_LAUNCHER_SLOT_STDOUT) |
                                   (1u << VELO_LAUNCHER_SLOT_STDERR),
                               fds));
    char buf[64];
    read_all(fds[VELO_LAUNCHER_SLOT_STDOUT], buf, sizeof(buf));
    TEST_ASSERT_NOT_NULL(strstr(buf, "out"));
    velo_ipc_close(fds[VELO_LAUNCHER_SLOT_STDOUT]);
    velo_ipc_close(fds[VELO_LAUNCHER_SLOT_STDERR]);
    TEST_ASSERT_EQUAL_INT(0, reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]));
}

/* A given environment is the child's whole one. */
static void
test_a_given_environment_is_the_childs_whole_one(void)
{
    static const char env[] = "VELO_A=one\0SYSTEMROOT=C:\\windows";
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn_env(CMD_ARGV("echo %VELO_A%%VELO_B%"),
                                   CMD_ARGV_LEN("echo %VELO_A%%VELO_B%"), env,
                                   sizeof(env), 1u << VELO_LAUNCHER_SLOT_STDOUT,
                                   NULL, fds));
    char buf[64];
    read_all(fds[VELO_LAUNCHER_SLOT_STDOUT], buf, sizeof(buf));
    velo_ipc_close(fds[VELO_LAUNCHER_SLOT_STDOUT]);
    TEST_ASSERT_NOT_NULL(strstr(buf, "one%VELO_B%"));
    TEST_ASSERT_EQUAL_INT(0, reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]));
}

/* A child waiting on its stdin ends when the caller drops the reply socket:
 * the stdout pump then sees the pipe break. */
static void
test_closing_the_reply_socket_ends_the_child(void)
{
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn(CMD_ARGV("set /p x="), CMD_ARGV_LEN("set /p x="),
                               (1u << VELO_LAUNCHER_SLOT_STDIN) |
                                   (1u << VELO_LAUNCHER_SLOT_STDOUT),
                               fds));
    velo_ipc_close(fds[VELO_LAUNCHER_SLOT_REPLY]);
    char buf[64];
    read_all(fds[VELO_LAUNCHER_SLOT_STDOUT], buf, sizeof(buf));
    velo_ipc_close(fds[VELO_LAUNCHER_SLOT_STDOUT]);
    velo_ipc_close(fds[VELO_LAUNCHER_SLOT_STDIN]);
}

/* A shutdown of the reply's write side ends the child's job and still
 * answers: the job's end status, 1. */
static void
test_a_write_shutdown_stops_the_child_and_answers(void)
{
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn(CMD_ARGV("set /p x="), CMD_ARGV_LEN("set /p x="),
                               (1u << VELO_LAUNCHER_SLOT_STDIN) |
                                   (1u << VELO_LAUNCHER_SLOT_STDOUT),
                               fds));
    TEST_ASSERT_EQUAL_INT(
        0, velo_ipc_shutdown_write(fds[VELO_LAUNCHER_SLOT_REPLY]));
    TEST_ASSERT_EQUAL_INT(1, reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]));
    char buf[64];
    read_all(fds[VELO_LAUNCHER_SLOT_STDOUT], buf, sizeof(buf));
    velo_ipc_close(fds[VELO_LAUNCHER_SLOT_STDOUT]);
    velo_ipc_close(fds[VELO_LAUNCHER_SLOT_STDIN]);
}

/* The inner cmd waits on the stdin it shares and holds the stdout pipe, so EOF
 * on the socket is the death of both: a job stop, not TerminateProcess. */
static void
test_a_stop_ends_what_the_child_started(void)
{
    static const char tree[] = "cmd\0/c\0echo\0up&\0cmd\0/c\0set\0/p\0y=";
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn(tree, sizeof(tree),
                               (1u << VELO_LAUNCHER_SLOT_STDIN) |
                                   (1u << VELO_LAUNCHER_SLOT_STDOUT),
                               fds));
    TEST_ASSERT_EQUAL_INT(
        1, velo_ipc_poll_in(fds[VELO_LAUNCHER_SLOT_STDOUT], 60000));
    velo_ipc_close(fds[VELO_LAUNCHER_SLOT_REPLY]);
    char buf[64];
    read_all(fds[VELO_LAUNCHER_SLOT_STDOUT], buf, sizeof(buf));
    velo_ipc_close(fds[VELO_LAUNCHER_SLOT_STDOUT]);
    velo_ipc_close(fds[VELO_LAUNCHER_SLOT_STDIN]);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_quoting_follows_the_msvcrt_rules);
    RUN_TEST(test_exit_status_arrives_on_the_reply_socket);
    RUN_TEST(test_a_missing_program_reports_its_errno);
    RUN_TEST(test_a_batch_file_is_refused);
    RUN_TEST(test_a_stop_ends_what_the_child_started);
    RUN_TEST(test_captured_streams_are_sockets);
    RUN_TEST(test_a_given_environment_is_the_childs_whole_one);
    RUN_TEST(test_closing_the_reply_socket_ends_the_child);
    RUN_TEST(test_a_write_shutdown_stops_the_child_and_answers);
    return UNITY_END();
}

#endif
