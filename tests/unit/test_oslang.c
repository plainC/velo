/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_oslang.c
 * @brief The `os` module's session registry (velo/lang/oslang.h, DEC-OS-44
 *        (a)): an id names its session until it is closed and never again;
 *        a close is idempotent; a bound session answers a new id, holding
 *        a reference of its own, each call; and threads that make, take and
 *        close live ids at once (the TSan pin: a take holds a reference made
 *        under the registry's lock, so a concurrent close cannot free it).
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/core/thread.h"
#include "velo/lang/oslang.h"
#include "velo/mailbox.h"
#include "velo/nursery.h"
#include "velo/session.h"
#include "velo/task.h"
#include "velo/task_stdio.h"
#include "velo/types.h"

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

static velo_task_status_t
noop_run(velo_task_header_t *self)
{
    (void)self;
    return VELO_TASK_STATUS_SUCCESS;
}

/* Id 0 is the default session, which a task with no binding runs under. */
static void
test_default_is_zero(void)
{
    TEST_ASSERT_EQUAL_INT64(0, velo_oslang_session_current());
    TEST_ASSERT_TRUE(velo_oslang_session_take(0) == velo_session_default());
    velo_oslang_session_close(0); /* a no-op */
    TEST_ASSERT_TRUE(velo_oslang_session_take(0) == velo_session_default());
}

/* A closed id names nothing, its slot's next id differs, and a second close
 * does nothing. */
static void
test_close_is_final_and_idempotent(void)
{
    int64_t a = velo_oslang_session_new_bytes("", 0);
    TEST_ASSERT_TRUE(a > 0);
    velo_session_t *s = velo_oslang_session_take(a);
    TEST_ASSERT_NOT_NULL(s);
    velo_oslang_session_close(a);
    TEST_ASSERT_NULL(velo_oslang_session_take(a));
    velo_oslang_session_close(a);
    /* The reference taken before the close still holds the session. */
    char *text = velo_session_getcwd(s);
    TEST_ASSERT_NOT_NULL(text);
    free(text);
    velo_session_release(s);
    int64_t b = velo_oslang_session_new_bytes("", 0);
    TEST_ASSERT_TRUE(b > 0);
    TEST_ASSERT_TRUE(b != a);
    TEST_ASSERT_NULL(velo_oslang_session_take(a));
    velo_oslang_session_close(b);
    TEST_ASSERT_NULL(velo_oslang_session_take(-5));
    TEST_ASSERT_NULL(velo_oslang_session_take(INT64_MAX));
}

/* A cwd that is not there is the IoError code, negated; nothing registers. */
static void
test_new_session_bad_cwd(void)
{
    const char *p = "velo_oslang_no_such.d";
    TEST_ASSERT_EQUAL_INT64(-(int64_t)VELO_ERROR_FILE_NOT_FOUND,
                            velo_oslang_session_new_bytes(p, strlen(p)));
    TEST_ASSERT_EQUAL_INT64(-(int64_t)VELO_ERROR_FILE_OPEN,
                            velo_oslang_session_new_bytes("a\0b", 3));
}

/* current() answers a NEW id for a bound session each call, holding a
 * reference of its own: closing it leaves the maker's value and the binding
 * alone. */
static void
test_current_of_a_bound_session(void)
{
    int64_t id = velo_oslang_session_new_bytes("", 0);
    TEST_ASSERT_TRUE(id > 0);
    velo_session_t *s = velo_oslang_session_take(id);
    TEST_ASSERT_NOT_NULL(s);
    velo_task_header_t hdr;
    memset(&hdr, 0, sizeof hdr);
    velo_task_header_init(&hdr, 's', noop_run);
    TEST_ASSERT_TRUE(velo_task_session_set(&hdr, s));
    velo_task_header_t *prev = velo_task_running_swap(&hdr);
    int64_t cur = velo_oslang_session_current();
    TEST_ASSERT_TRUE(cur > 0 && cur != id);
    TEST_ASSERT_TRUE(velo_oslang_session_take(cur) == s);
    velo_session_release(s); /* the take just above */
    velo_oslang_session_close(cur);
    TEST_ASSERT_TRUE(velo_oslang_session_take(id) == s);
    velo_session_release(s);
    velo_oslang_session_close(id);
    int64_t again = velo_oslang_session_current();
    TEST_ASSERT_TRUE(again > 0 && again != cur);
    TEST_ASSERT_TRUE(velo_oslang_session_take(again) == s);
    velo_session_release(s);
    (void)velo_task_running_swap(prev);
    velo_oslang_session_close(again);
    velo_task_stdio_release(&hdr);
    velo_session_release(s); /* the first take */
}

/* ---- the TSan pin -------------------------------------------------------- */

/* Makers publish live ids into a ring; one closer closes them, dropping the
 * registry's reference, the session's last, while takers take the same
 * ids: a take that succeeds must hold the session past that close. */
#define RING_SLOTS 8
#define REGISTRY_ROUNDS 20000

static atomic_llong g_ring[RING_SLOTS];
static atomic_int g_makers_left;
static atomic_int g_failures;

static void *
maker_main(void *arg)
{
    unsigned k = (unsigned)(uintptr_t)arg;
    for (int i = 0; i < REGISTRY_ROUNDS / 4; i++) {
        int64_t id = velo_oslang_session_new_bytes("", 0);
        if (id <= 0) {
            atomic_fetch_add(&g_failures, 1);
            continue;
        }
        int64_t old =
            atomic_exchange(&g_ring[(k + (unsigned)i) % RING_SLOTS], id);
        velo_oslang_session_close(old);
    }
    atomic_fetch_sub(&g_makers_left, 1);
    return NULL;
}

static void *
closer_main(void *arg)
{
    (void)arg;
    unsigned i = 0;
    while (atomic_load(&g_makers_left) > 0) {
        velo_oslang_session_close(
            atomic_exchange(&g_ring[i++ % RING_SLOTS], 0));
    }
    return NULL;
}

static void *
taker_main(void *arg)
{
    unsigned k = (unsigned)(uintptr_t)arg;
    for (int i = 0; i < REGISTRY_ROUNDS; i++) {
        velo_session_t *s = velo_oslang_session_take(
            atomic_load(&g_ring[(k + (unsigned)i) % RING_SLOTS]));
        if (s != NULL) {
            char *text = velo_session_getcwd(s);
            if (text == NULL) {
                atomic_fetch_add(&g_failures, 1);
            }
            free(text);
            velo_session_release(s);
        }
    }
    return NULL;
}

static void
test_threads_make_take_close(void)
{
    enum { MAKERS = 2, TAKERS = 3 };
    velo_thread_t th[MAKERS + TAKERS + 1];
    atomic_store(&g_makers_left, MAKERS);
    for (int i = 0; i < MAKERS + TAKERS + 1; i++) {
        void *(*fn)(void *) = i < MAKERS            ? maker_main
                              : i < MAKERS + TAKERS ? taker_main
                                                    : closer_main;
        TEST_ASSERT_EQUAL_INT(
            0, velo_thread_spawn(&th[i], fn, (void *)(uintptr_t)i));
    }
    for (int i = 0; i < MAKERS + TAKERS + 1; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&th[i]));
    }
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_failures));
    for (int i = 0; i < RING_SLOTS; i++) {
        velo_oslang_session_close(atomic_exchange(&g_ring[i], 0));
    }
}

/* `with Domain(session=s)`'s bind: a live id binds for the scope and holds
 * the session past its close; a closed id binds NOTHING (never the default,
 * which would let the body escape an outer session) and leaves the owner's
 * binding as it was. The fini puts the binding back either way. */
static void
test_domain_bind(void)
{
    int64_t id = velo_oslang_session_new_bytes("", 0);
    TEST_ASSERT_TRUE(id > 0);
    velo_session_t *s = velo_oslang_session_take(id);
    TEST_ASSERT_NOT_NULL(s);
    velo_messaging_task_header_t hdr;
    memset(&hdr, 0, sizeof hdr);
    velo_messaging_task_header_init(&hdr, 'o', noop_run);
    velo_nursery_t outer;
    velo_nursery_t inner;
    velo_nursery_init(&outer, &hdr.base);
    TEST_ASSERT_EQUAL_INT(VELO_OSLANG_BIND_OK,
                          velo_oslang_domain_bind(&outer, id));
    TEST_ASSERT_TRUE(velo_task_session(&hdr.base) == s);
    velo_oslang_session_close(id);
    TEST_ASSERT_NULL(velo_oslang_session_take(id));
    velo_nursery_init(&inner, &hdr.base);
    TEST_ASSERT_EQUAL_INT(VELO_OSLANG_BIND_CLOSED,
                          velo_oslang_domain_bind(&inner, id));
    TEST_ASSERT_TRUE(velo_task_session(&hdr.base) == s);
    TEST_ASSERT_EQUAL_INT(VELO_OSLANG_BIND_CLOSED,
                          velo_oslang_domain_bind(&inner, id + 1));
    velo_nursery_fini(&inner);
    TEST_ASSERT_TRUE(velo_task_session(&hdr.base) == s);
    /* An unusable scope (no registered owner) binds nothing either. */
    int64_t live = velo_oslang_session_new_bytes("", 0);
    velo_nursery_t dead;
    memset(&dead, 0, sizeof dead);
    TEST_ASSERT_EQUAL_INT(VELO_OSLANG_BIND_OOM,
                          velo_oslang_domain_bind(&dead, live));
    TEST_ASSERT_TRUE(velo_task_session(&hdr.base) == s);
    velo_oslang_session_close(live);
    velo_nursery_fini(&outer);
    TEST_ASSERT_NULL(velo_task_session(&hdr.base));
    velo_session_release(s);
    velo_task_stdio_release(&hdr.base);
    velo_task_mailbox_t *mbox = velo_task_mailbox_of(&hdr.base);
    velo_task_mailbox_drain(mbox);
    velo_task_mailbox_destroy(mbox);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_default_is_zero);
    RUN_TEST(test_close_is_final_and_idempotent);
    RUN_TEST(test_new_session_bad_cwd);
    RUN_TEST(test_current_of_a_bound_session);
    RUN_TEST(test_threads_make_take_close);
    RUN_TEST(test_domain_bind);
    return UNITY_END();
}
