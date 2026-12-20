/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_fd_table.c
 * @brief The runtime grows the process descriptor table while single-threaded,
 *        so no later open/accept waits on the kernel's RCU grace period.
 *
 * The table's size is `FDSize` in /proc/self/status. Each case forks, so the
 * table it starts from is small and the rlimit it lowers dies with the child.
 */
#include <stdint.h>
#include <stdio.h>

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

#if defined(__linux__)
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include "velo/core/lang_cluster.h"
#include "velo/core/thread.h"
#include "velo/scheduler.h"

#define WANT_SLOTS 4096u
#define FRESH_NOT_SMALL 23

static long
fd_table_size(void)
{
    FILE *f = fopen("/proc/self/status", "r");
    char line[256];
    long size = -1;
    while (f != NULL && fgets(line, sizeof line, f) != NULL) {
        if (sscanf(line, "FDSize: %ld", &size) == 1) {
            break;
        }
    }
    if (f != NULL) {
        fclose(f);
    }
    return size;
}

/* A limit that allows the growth (soft raised to WANT_SLOTS) and a table not
 * yet that big (a high descriptor inherited from the harness makes fork copy a
 * big one, and a table never shrinks). Returns 0 when the child is a valid
 * subject, FRESH_NOT_SMALL when the case must be skipped. */
static int
fresh_child(void)
{
    struct rlimit lim;
    if (getrlimit(RLIMIT_NOFILE, &lim) != 0) {
        return 20;
    }
    if (lim.rlim_max != RLIM_INFINITY && lim.rlim_max < WANT_SLOTS) {
        return 21;
    }
    lim.rlim_cur = WANT_SLOTS;
    if (setrlimit(RLIMIT_NOFILE, &lim) != 0) {
        return 22;
    }
    return fd_table_size() < (long)WANT_SLOTS ? 0 : FRESH_NOT_SMALL;
}

/* Runs `body` in a child; its exit status is the verdict. */
static void
in_child(int (*body)(void))
{
    pid_t pid = fork();
    TEST_ASSERT_TRUE(pid >= 0);
    if (pid == 0) {
        int fresh = fresh_child();
        _exit(fresh != 0 ? fresh : body());
    }
    int status = 0;
    TEST_ASSERT_EQUAL_INT(pid, waitpid(pid, &status, 0));
    TEST_ASSERT_TRUE(WIFEXITED(status));
    if (WEXITSTATUS(status) == FRESH_NOT_SMALL) {
        TEST_IGNORE_MESSAGE("inherited descriptor table is already large");
    }
    TEST_ASSERT_EQUAL_INT(0, WEXITSTATUS(status));
}

static int
child_grow(void)
{
    if (velo_thread_grow_fd_table(WANT_SLOTS) != WANT_SLOTS) {
        return 11;
    }
    return fd_table_size() >= (long)WANT_SLOTS ? 0 : 12;
}

static int
child_respects_limit(void)
{
    struct rlimit lim = {.rlim_cur = 300, .rlim_max = 300};
    if (setrlimit(RLIMIT_NOFILE, &lim) != 0) {
        return 10;
    }
    uint32_t got = velo_thread_grow_fd_table(WANT_SLOTS);
    if (got != 300u) {
        return 11;
    }
    return fd_table_size() < (long)WANT_SLOTS ? 0 : 12;
}

static int
child_leaves_no_descriptor(void)
{
    int before = dup(0);
    if (before < 0) {
        return 10;
    }
    close(before);
    (void)velo_thread_grow_fd_table(WANT_SLOTS);
    int after = dup(0);
    int rc = after == before ? 0 : 11;
    close(after);
    return rc;
}

/* Once the limit leaves no room to open anything, only an answer from memory
 * can still be WANT_SLOTS. */
static int
child_grows_once(void)
{
    if (velo_thread_grow_fd_table(WANT_SLOTS) != WANT_SLOTS) {
        return 11;
    }
    struct rlimit lim;
    if (getrlimit(RLIMIT_NOFILE, &lim) != 0) {
        return 10;
    }
    lim.rlim_cur = 1;
    if (setrlimit(RLIMIT_NOFILE, &lim) != 0) {
        return 10;
    }
    return velo_thread_grow_fd_table(WANT_SLOTS) == WANT_SLOTS ? 0 : 12;
}

static int
child_refusal_is_not_remembered(void)
{
    struct rlimit lim;
    if (getrlimit(RLIMIT_NOFILE, &lim) != 0) {
        return 10;
    }
    uint64_t soft = lim.rlim_cur;
    lim.rlim_cur = 1;
    if (setrlimit(RLIMIT_NOFILE, &lim) != 0) {
        return 10;
    }
    if (velo_thread_grow_fd_table(WANT_SLOTS) != 0) {
        return 11;
    }
    lim.rlim_cur = soft;
    if (setrlimit(RLIMIT_NOFILE, &lim) != 0) {
        return 10;
    }
    return velo_thread_grow_fd_table(WANT_SLOTS) == WANT_SLOTS ? 0 : 12;
}

/* A forked child's table is small again, so it must grow its own. */
static int
child_forks_and_regrows(void)
{
    if (velo_thread_grow_fd_table(WANT_SLOTS) != WANT_SLOTS) {
        return 11;
    }
    pid_t pid = fork();
    if (pid < 0) {
        return 10;
    }
    if (pid == 0) {
        if (fd_table_size() >= (long)WANT_SLOTS) {
            _exit(12);
        }
        (void)velo_thread_grow_fd_table(WANT_SLOTS);
        _exit(fd_table_size() >= (long)WANT_SLOTS ? 0 : 13);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status)) {
        return 14;
    }
    return WEXITSTATUS(status);
}

static int
child_cluster_boot(void)
{
    velo_scheduler_t *core0 = velo_scheduler_create();
    velo_lang_cluster_t cluster;
    if (core0 == NULL || !velo_lang_cluster_boot(&cluster, core0, 2, 0)) {
        return 11;
    }
    return fd_table_size() >= (long)WANT_SLOTS ? 0 : 12;
}

void
test_grow_reaches_the_requested_slots(void)
{
    in_child(child_grow);
}

void
test_grow_respects_the_soft_limit(void)
{
    in_child(child_respects_limit);
}

void
test_grow_keeps_no_descriptor_open(void)
{
    in_child(child_leaves_no_descriptor);
}

void
test_grow_runs_once_per_process(void)
{
    in_child(child_grows_once);
}

void
test_grow_does_not_remember_a_refusal(void)
{
    in_child(child_refusal_is_not_remembered);
}

void
test_a_forked_child_grows_its_own_table(void)
{
    in_child(child_forks_and_regrows);
}

void
test_a_lang_cluster_boot_grows_the_table(void)
{
    in_child(child_cluster_boot);
}
#endif

int
main(void)
{
    UNITY_BEGIN();
#if defined(__linux__)
    RUN_TEST(test_grow_reaches_the_requested_slots);
    RUN_TEST(test_grow_respects_the_soft_limit);
    RUN_TEST(test_grow_keeps_no_descriptor_open);
    RUN_TEST(test_grow_runs_once_per_process);
    RUN_TEST(test_grow_does_not_remember_a_refusal);
    RUN_TEST(test_a_forked_child_grows_its_own_table);
    RUN_TEST(test_a_lang_cluster_boot_grows_the_table);
#endif
    return UNITY_END();
}
