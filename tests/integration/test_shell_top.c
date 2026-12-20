/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_shell_top.c
 * @brief The shell's live view `stats` (gitea #162, pass 1).
 *
 * `stats` is dispatched through the real builtin table FROM INSIDE A SLICE (how
 * a C row really runs): it says so when nothing is recording and prints the
 * real report lines when it is. `top` is the shell's own, in velo
 * (modules/shell/vsh_top.velo), pinned by its golden (`shell_top_frame`) and
 * the system rows.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/apps/builtins.h"
#include "velo/apps/shell_host.h"
#include "velo/config.h"
#include "velo/debug.h"
#include "velo/schedstats.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/types.h"

#include "shell_command.h"
#include "test_helpers.h"
#include "unity.h"

void
setUp(void)
{
    for (uint32_t i = 0; i < 8 && i < VELO_CONFIG_MAX_SCHEDULERS; i++) {
        g_velo_schedulers[i] = NULL;
    }
    tl_velo_this_thread_scheduler_id = VELO_SCHEDULER_ID_NONE;
    velo_scheduler_reset_ids();
}

void
tearDown(void)
{
    tl_velo_this_thread_scheduler_id = VELO_SCHEDULER_ID_NONE;
    velo_apps_shutdown();
}

static velo_task_status_t
yielding_run(velo_task_header_t *self)
{
    (void)self;
    return VELO_TASK_STATUS_YIELD;
}

static const char *g_line;
static char g_captured[4096];
static bool g_done;

static velo_task_status_t
dispatch_run(velo_task_header_t *self)
{
    (void)self;
    if (!g_done) {
        g_done = true;
        char *buf = NULL;
        size_t sz = 0;
        FILE *mem = velo_open_memstream(&buf, &sz);
        if (mem != NULL) {
            shell_command_run(mem, 1, g_line);
            fflush(mem);
            velo_close_memstream(mem, &buf, &sz);
            snprintf(g_captured, sizeof(g_captured), "%s",
                     buf != NULL ? buf : "");
            free(buf);
        }
    }
    return VELO_TASK_STATUS_YIELD;
}

typedef struct {
    uint64_t index;
    uint64_t cpu_ns;
    uint8_t type;
} subject_t;

/* Plant `n` subjects on a fresh scheduler, dispatch `line` from a top-band
 * task, and leave the output in g_captured. */
static void
run_line(const char *line, const subject_t *subs, int n)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;

    velo_task_header_t *tasks[8];
    for (int i = 0; i < n; i++) {
        tasks[i] = calloc(1, sizeof(*tasks[i]));
        TEST_ASSERT_NOT_NULL(tasks[i]);
        velo_task_header_init(tasks[i], 0, yielding_run);
        tasks[i]->task_id = VELO_TASK_MAKE_ID(subs[i].index, 3);
        tasks[i]->type = subs[i].type;
        tasks[i]->cpu_ns = subs[i].cpu_ns;
        velo_scheduler_queue_task(sched, tasks[i]);
    }

    velo_task_header_t *runner = calloc(1, sizeof(*runner));
    TEST_ASSERT_NOT_NULL(runner);
    velo_task_header_init(runner, 0, dispatch_run);
    runner->task_id = VELO_TASK_MAKE_ID(900, wid);
    velo_task_set_priority(runner, VELO_PRIORITY_CRITICAL);
    velo_scheduler_queue_task(sched, runner);

    g_line = line;
    g_done = false;
    g_captured[0] = '\0';
    for (int slice = 0; slice < 512 && !g_done; slice++) {
        velo_scheduler_as_coroutine_run(&sched->header);
    }
    TEST_ASSERT_TRUE_MESSAGE(g_done, "the dispatcher never got its slice");

    while (velo_scheduler_pop_next(sched) != NULL) {
    }
    for (int i = 0; i < n; i++) {
        free(tasks[i]);
    }
    free(runner);
    velo_scheduler_destroy(sched);
    g_velo_schedulers[wid] = NULL;
}

void
test_stats_says_so_when_nothing_is_recording(void)
{
    TEST_ASSERT_FALSE(velo_schedstats_enabled());
    run_line("stats", NULL, 0);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(g_captured, "no recording is on"),
                                 g_captured);
}

void
test_stats_prints_the_report_lines_mid_run(void)
{
    /* The real init, not a forced flag: it also allocates the enqueue-stamp
     * table the queue path writes. There is no off switch, so every case that
     * needs recording OFF runs before this one (see main). */
    setenv("VELO_SCHEDSTATS", "1", 1);
    velo_schedstats_init();
    TEST_ASSERT_TRUE(velo_schedstats_enabled());
    velo_schedstats_note_slice(0, 0, 1000, 4096, false);
    run_line("stats", NULL, 0);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(g_captured, "VELO_SCHEDSTATS sched=0 kind=slice n="),
        g_captured);
    TEST_ASSERT_NOT_NULL(strstr(g_captured, " b12="));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(g_captured, "memory recording is off"),
                                 g_captured);
}

void
test_help_stats_carries_long_form_text(void)
{
    const char *stats = velo_apps_shell_command_help("stats");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(stats, "VELO_MEMSTATS"), stats);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_stats_says_so_when_nothing_is_recording);
    RUN_TEST(test_help_stats_carries_long_form_text);
    RUN_TEST(test_stats_prints_the_report_lines_mid_run); /* LAST: no off */
    return UNITY_END();
}
