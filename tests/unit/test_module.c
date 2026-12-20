/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_module.c
 * @brief Unit tests for the module registry + caller-owned spawn (module.h).
 *
 * Covers registration/lookup/duplicate rejection, ABI-floor rejection, one-shot
 * init/fini ordering, factory minting, and — the key property — that a task
 * minted through velo_module_spawn is owned by the CALLER's nursery (cancelling
 * the owner cancels the module task), not by the module.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/chan.h" /* velo_chan (typed-spawn channel arg) */
#include "velo/config.h"
#include "velo/mailbox.h"
#include "velo/module.h"
#include "velo/nursery.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"

#include "unity.h"

/* ========================================================================== */
/* Test fixtures: in-test modules declared with VELO_MODULE                   */
/* ========================================================================== */

static int g_init_count;
static char g_fini_order[64];
static int g_slow_terminated;

static void
fini_record(const char *name)
{
    size_t n = strlen(g_fini_order);
    if (n > 0 && n < sizeof(g_fini_order) - 1) {
        g_fini_order[n++] = ',';
    }
    snprintf(g_fini_order + n, sizeof(g_fini_order) - n, "%s", name);
}

/* --- "echo": a trivial light task minted by the factory ------------------- */
static velo_task_status_t
echo_run(velo_task_header_t *self)
{
    VELO_TASK_INFO(0, 1, 0, "echo", "Module demo: completes immediately");
    VELO_TASK_ENTRY_1(self, READY);
READY:
    return VELO_TASK_STATUS_SUCCESS;
terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

static velo_task_header_t *
make_echo(const char *args)
{
    (void)args;
    return velo_task_create(0x65 /* 'e' */, echo_run);
}

/* --- "slow": yields (bounded) until cancelled; sets a flag on terminate --- */
typedef struct {
    velo_task_header_t header;
    int yields;
} slow_task_t;

static velo_task_status_t
slow_run(velo_task_header_t *self)
{
    slow_task_t *t = VELO_CONTAINER_OF(self, slow_task_t, header);
    VELO_TASK_INFO(0, 1, 0, "slow", "Module demo: yields until cancelled");
    VELO_TASK_ENTRY_2(self, READY, YIELD);
READY:
YIELD:
    /* Safety bound so a broken cancel fails the assert instead of hanging the
     * run-to-quiescence loop; cancellation drives us to terminate long before.
     */
    if (t->yields++ >= 1000) {
        return VELO_TASK_STATUS_SUCCESS;
    }
    VELO_TASK_YIELD(self);
terminate:
    g_slow_terminated = 1;
    return VELO_TASK_STATUS_SUCCESS;
}

static velo_task_header_t *
make_slow(const char *args)
{
    (void)args;
    slow_task_t *t = calloc(1, sizeof(*t));
    if (t == NULL) {
        return NULL;
    }
    velo_task_header_init(&t->header, 0x73 /* 's' */, slow_run);
    return &t->header;
}

static int
mod_init(void)
{
    g_init_count++;
    return 0;
}

static int
failing_init(void)
{
    return -1;
}

static void
mod_fini(void)
{
    fini_record("mod");
}

static void
second_fini(void)
{
    fini_record("second");
}

static const velo_module_task_t mod_tasks[] = {
    {"echo", make_echo},
    {"slow", make_slow},
};

VELO_MODULE(mod, 0, 1, 0, "mod", "Primary test module", .module_init = mod_init,
            .module_fini = mod_fini, .tasks = mod_tasks, .task_count = 2);

VELO_MODULE(second, 0, 1, 0, "second", "Second test module",
            .module_fini = second_fini);

VELO_MODULE(failing, 0, 1, 0, "failing", "Its init hook fails",
            .module_init = failing_init);

VELO_MODULE(badver, 0, 1, 0, "badver", "Needs an impossibly new runtime",
            .min_velo = {99, 0, 0});

/* --- "producer": a TYPED task — receives a channel + an int (the typed spawn
 * ABI), then sends the int onto the channel and completes. Models a C coroutine
 * handed a velo_chan to talk to its caller over. ------------------------------
 */
typedef struct {
    velo_task_header_t header;
    struct velo_chan *ch;
    int64_t val;
} producer_task_t;

static velo_task_status_t
producer_run(velo_task_header_t *self)
{
    producer_task_t *t = VELO_CONTAINER_OF(self, producer_task_t, header);
    VELO_TASK_INFO(0, 1, 0, "producer",
                   "Typed module demo: sends on a channel");
    VELO_TASK_ENTRY_1(self, READY);
READY:
    velo_chan_send_raw(t->ch, t->val);
    return VELO_TASK_STATUS_SUCCESS;
terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

static velo_task_header_t *
make_producer(const velo_module_arg_t *argv, size_t argc)
{
    if (argc != 2 || argv[0].kind != VELO_MODULE_ARG_CHAN ||
        argv[1].kind != VELO_MODULE_ARG_INT) {
        return NULL;
    }
    producer_task_t *t = calloc(1, sizeof(*t));
    if (t == NULL) {
        return NULL;
    }
    velo_task_header_init(&t->header, 0x70 /* 'p' */, producer_run);
    t->ch = (struct velo_chan *)(intptr_t)argv[0].slot;
    t->val = argv[1].slot;
    return &t->header;
}

static const velo_module_task_argv_t co_tasks[] = {
    {"producer", make_producer},
};

VELO_MODULE(co, 0, 1, 0, "co", "Typed/coroutine test module",
            .argv_tasks = co_tasks, .argv_task_count = 1);

/* The owner task is registered as a nursery owner but never queued/dispatched.
 */
static velo_task_status_t
owner_noop_run(velo_task_header_t *self)
{
    (void)self;
    return VELO_TASK_STATUS_BLOCKED;
}

/* ========================================================================== */
/* Setup                                                                      */
/* ========================================================================== */

void
setUp(void)
{
    velo_scheduler_reset_ids();
    velo_module_reset();
    g_init_count = 0;
    g_fini_order[0] = '\0';
    g_slow_terminated = 0;
}

void
tearDown(void)
{
    /* Free the now-growable registry after every case (setUp resets at the
     * start, but this also reclaims the last test's array so the process exits
     * with no still-reachable registry block). */
    velo_module_reset();
}

/* ========================================================================== */
/* Registry                                                                   */
/* ========================================================================== */

void
test_register_and_find(void)
{
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_mod));
    TEST_ASSERT_EQUAL_size_t(1, velo_module_count());
    const velo_module_manifest_t *m = velo_module_find("mod");
    TEST_ASSERT_NOT_NULL(m);
    TEST_ASSERT_EQUAL_STRING("mod", m->name);
    TEST_ASSERT_NULL(velo_module_find("nope"));
    TEST_ASSERT_NULL(velo_module_find(NULL));
}

void
test_register_duplicate_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_mod));
    TEST_ASSERT_NOT_EQUAL(0, velo_module_register(&velo_module_mod));
    TEST_ASSERT_EQUAL_size_t(1, velo_module_count());
}

void
test_register_null_rejected(void)
{
    TEST_ASSERT_NOT_EQUAL(0, velo_module_register(NULL));
    TEST_ASSERT_EQUAL_size_t(0, velo_module_count());
}

void
test_register_version_floor_rejected(void)
{
    /* min_velo = 99.0.0 is far newer than the runtime, so registration fails.
     */
    TEST_ASSERT_NOT_EQUAL(0, velo_module_register(&velo_module_badver));
    TEST_ASSERT_EQUAL_size_t(0, velo_module_count());
    TEST_ASSERT_NULL(velo_module_find("badver"));
}

void
test_register_grows_past_initial_capacity(void)
{
    /* VELO_CONFIG_MAX_MODULES is the registry's INITIAL size, not a cap: the
     * array grows on demand. Register well past it and confirm every
     * registration is accepted and every entry is still findable afterwards. */
    enum { N = VELO_CONFIG_MAX_MODULES * 2 + 1 };
    static velo_module_manifest_t mods[N];
    static char names[N][16];
    for (int i = 0; i < N; i++) {
        snprintf(names[i], sizeof(names[i]), "grow%d", i);
        mods[i] = (velo_module_manifest_t){
            .struct_bytes = sizeof(velo_module_manifest_t),
            .name = names[i],
            .own = {0, 1, 0},
            .min_velo = {0, 0, 0},
        };
        TEST_ASSERT_EQUAL_INT(0, velo_module_register(&mods[i]));
    }
    TEST_ASSERT_EQUAL_size_t((size_t)N, velo_module_count());
    /* First, a mid-list, and the last entry all survived the realloc(s). */
    TEST_ASSERT_NOT_NULL(velo_module_find("grow0"));
    TEST_ASSERT_NOT_NULL(velo_module_find(names[N / 2]));
    TEST_ASSERT_NOT_NULL(velo_module_find(names[N - 1]));
}

static const velo_module_result_t *
planted_reader(velo_task_header_t *task)
{
    (void)task;
    TEST_FAIL_MESSAGE("read past struct_bytes");
    return NULL;
}

/* A module built before task_result: its manifest ends short of the field, so
 * whatever lies there is not a reader. It registers and reads as "no channel".
 */
void
test_old_manifest_has_no_result_channel(void)
{
    static velo_module_manifest_t old = {
        .struct_bytes = offsetof(velo_module_manifest_t, task_result),
        .name = "oldabi",
        .task_result = planted_reader,
    };
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&old));
    velo_task_header_t t;
    memset(&t, 0, sizeof t);
    const velo_module_result_t *r = NULL;
    TEST_ASSERT_LESS_THAN_INT(0, velo_module_task_result("oldabi", &t, &r));
    TEST_ASSERT_NULL(r);
}

void
test_init_runs_once(void)
{
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_mod));
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_second));
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_failing));
    /* Hooks that ran, the failing one included; a NULL hook is not one.
     * The count keeps a daemon's program process from caching a run forked
     * after a hook (main.c). */
    TEST_ASSERT_EQUAL_size_t(2, velo_module_init_all());
    TEST_ASSERT_EQUAL_INT(1, g_init_count);
}

void
test_fini_runs_reverse_order(void)
{
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_mod));
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_second));
    velo_module_fini_all();
    /* Registered mod then second; fini runs in reverse: second, mod. */
    TEST_ASSERT_EQUAL_STRING("second,mod", g_fini_order);
}

/* ========================================================================== */
/* Factory                                                                    */
/* ========================================================================== */

void
test_make_returns_runnable_task(void)
{
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_mod));
    velo_task_header_t *t = velo_module_make("mod", "echo", NULL);
    TEST_ASSERT_NOT_NULL(t);
    TEST_ASSERT_NOT_NULL(t->run_fn);
    velo_task_destroy(t); /* not queued: drop the creation reference */
}

void
test_make_unknown_returns_null(void)
{
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_mod));
    TEST_ASSERT_NULL(velo_module_make("mod", "nope", NULL));
    TEST_ASSERT_NULL(velo_module_make("nope", "echo", NULL));
}

/* ========================================================================== */
/* Caller-owned instances                                                     */
/* ========================================================================== */

void
test_spawned_task_is_owned_by_caller(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched); /* sets the id velo__nursery_spawn queues on */

    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_mod));

    velo_messaging_task_header_t owner;
    velo_messaging_task_header_init(&owner, 0x6F /* 'o' */, owner_noop_run);
    velo_nursery_t nursery;
    velo_nursery_init(&nursery, &owner.base);

    /* Mint a module task under the caller's nursery: the nursery owns it. */
    TEST_ASSERT_EQUAL_INT(0, velo_module_spawn(&nursery, "mod", "slow", NULL));
    TEST_ASSERT_EQUAL_INT(1, nursery.outstanding);
    TEST_ASSERT_EQUAL_INT(1, nursery.child_count);

    /* Cancelling the OWNER cancels the module task (the module never owns it).
     */
    velo_nursery_cancel(&nursery);
    velo_scheduler_run(sched); /* child runs its terminate path and reports */

    velo_nursery_drain(&nursery, &owner.base, NULL, NULL);
    TEST_ASSERT_EQUAL_INT(0, nursery.outstanding);
    TEST_ASSERT_EQUAL_INT(1, g_slow_terminated);

    velo_nursery_fini(&nursery);
    velo_task_mailbox_destroy(&owner.mailbox);
    velo_scheduler_destroy(sched);
}

/* ========================================================================== */
/* Typed spawn ABI (channels into a native task)                              */
/* ========================================================================== */

/* The typed spawn ABI hands a velo_chan (and a scalar) to a native C module
 * task, which sends onto the shared channel — the runtime bridge a coroutine
 * @extern needs: a native C task talking to velo code over ONE core channel. */
void
test_spawn_v_passes_channel(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);

    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_co));

    velo_messaging_task_header_t owner;
    velo_messaging_task_header_init(&owner, 0x6F /* 'o' */, owner_noop_run);
    velo_nursery_t nursery;
    velo_nursery_init(&nursery, &owner.base);

    /* A shared channel the native task will send onto. */
    velo_chan_pool_t chans = {0};
    struct velo_chan *ch = velo_chan_new(&chans);
    TEST_ASSERT_NOT_NULL(ch);

    velo_module_arg_t argv[2] = {
        {VELO_MODULE_ARG_CHAN, (int64_t)(intptr_t)ch},
        {VELO_MODULE_ARG_INT, 42},
    };
    TEST_ASSERT_EQUAL_INT(
        0, velo_module_spawn_v(&nursery, "co", "producer", argv, 2));
    TEST_ASSERT_EQUAL_INT(1, nursery.outstanding);

    velo_scheduler_run(sched); /* the producer sends 42, then completes */

    /* The value the native task sent is on the shared channel. */
    int64_t got = 0;
    TEST_ASSERT_TRUE(velo_chan_try_recv_raw(ch, &got));
    TEST_ASSERT_EQUAL_INT64(42, got);

    /* The completing child reported DONE; drain reaps it. */
    velo_nursery_drain(&nursery, &owner.base, NULL, NULL);
    TEST_ASSERT_EQUAL_INT(0, nursery.outstanding);

    velo_nursery_fini(&nursery);
    velo_chan_pool_free(&chans);
    velo_task_mailbox_destroy(&owner.mailbox);
    velo_scheduler_destroy(sched);
}

/* An unknown typed task (or a wrong module) fails the spawn cleanly. */
void
test_spawn_v_unknown_fails(void)
{
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_co));
    TEST_ASSERT_NULL(velo_module_make_v("co", "nope", NULL, 0));
    /* A string task is NOT reachable through the typed table, and vice versa.
     */
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_mod));
    TEST_ASSERT_NULL(velo_module_make_v("mod", "echo", NULL, 0));
    TEST_ASSERT_NULL(velo_module_make("co", "producer", NULL));
}

/* ========================================================================== */
/* Main                                                                       */
/* ========================================================================== */

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_register_and_find);
    RUN_TEST(test_register_duplicate_rejected);
    RUN_TEST(test_register_null_rejected);
    RUN_TEST(test_register_version_floor_rejected);
    RUN_TEST(test_register_grows_past_initial_capacity);
    RUN_TEST(test_old_manifest_has_no_result_channel);
    RUN_TEST(test_init_runs_once);
    RUN_TEST(test_fini_runs_reverse_order);

    RUN_TEST(test_make_returns_runnable_task);
    RUN_TEST(test_make_unknown_returns_null);

    RUN_TEST(test_spawned_task_is_owned_by_caller);
    RUN_TEST(test_spawn_v_passes_channel);
    RUN_TEST(test_spawn_v_unknown_fails);

    return UNITY_END();
}
