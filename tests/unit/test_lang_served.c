/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_served.c
 * @brief The served Dict runtime (velo/lang/served.h) on one scheduler: a
 *        client task posts each op and parks on its answer, the owner task
 *        answers it.
 *
 * Covers every op and its faults, the close (a queued and a later request
 * fail with SERVED_STOPPED), and the memory contract: the str copies an
 * overwrite or a delete replaces are freed (velo_lang_served_live_strs), and
 * a table emptied after a large grow is given back and reused by a refill.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/chan.h"
#include "velo/future.h"
#include "velo/lang/cgstr.h"
#include "velo/lang/faultmsg.h"
#include "velo/lang/served.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h" /* velo_worker_attach */

#include "unity.h"

/* One op of a client's script. */
typedef struct {
    velo_lang_served_op_t op;
    velo_lang_shared_op_t aug;
    uint64_t k;
    uint64_t v;
} op_t;

typedef struct client client_t;
/* The next op (false: done), and the check of each answer. */
typedef bool (*next_fn)(client_t *c, op_t *op);
typedef void (*seen_fn)(client_t *c, const op_t *op, int fault, uint64_t word);

struct client {
    velo_task_header_t header;
    velo_lang_served_t *s; /* minted by the client's first run */
    velo_lang_shared_keys_t keys;
    velo_lang_shared_values_t values;
    bool seeded; /* mint with the copy-in {1: 10, 2: 20} */
    next_fn next;
    seen_fn seen;
    op_t cur;
    velo_future_t *f;
    uint64_t i;    /* the script's counter */
    uint64_t n;    /* its length */
    int faults;    /* answers that faulted */
    uint64_t last; /* the last answer's word */
    char sbuf[64]; /* a str key's bytes */
    velo_cgstr skey;
    char vbuf[64];
    velo_cgstr sval;
    bool done;
    char bad[128]; /* the first failed check inside the task */
};

/* A check inside a task records its first failure: an assert's longjmp out
 * of a run_fn would leave the scheduler mid-dispatch. run_client asserts
 * it once the run is over. */
#define CLIENT_CHECK(c, cond, ...)                                             \
    do {                                                                       \
        if (!(cond) && (c)->bad[0] == '\0') {                                  \
            snprintf((c)->bad, sizeof(c)->bad, __VA_ARGS__);                   \
        }                                                                      \
    } while (0)

static velo_scheduler_t *g_sched;
static velo_chan_pool_t g_pool;

VELO_TASK_STATES_2(C_POST, C_TAKE);

static velo_task_status_t
client_run(velo_task_header_t *self)
{
    client_t *c = VELO_CONTAINER_OF(self, client_t, header);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_READY_ENTER_2(self, C_POST, C_TAKE);

C_POST_label:
    if (c->s == NULL) { /* minted in a task, as every caller mints */
        c->s = velo_lang_served_create(c->keys, c->values);
        bool ok = c->s != NULL;
        if (ok && c->seeded) {
            ok = velo_lang_served_seed(c->s, 1, 10) &&
                 velo_lang_served_seed(c->s, 2, 20);
        }
        ok = ok && velo_lang_served_start(c->s, &g_pool);
        CLIENT_CHECK(c, ok, "mint failed");
        if (!ok) {
            c->s = NULL;
            VELO_TASK_SUCCEED(self);
        }
    }
    if (!c->next(c, &c->cur)) {
        c->done = true;
        VELO_TASK_SUCCEED(self);
    }
    c->f = velo_lang_served_post(c->s, c->cur.op, c->cur.aug, false, c->cur.k,
                                 c->cur.v);
    CLIENT_CHECK(c, c->f != NULL, "post failed");
    if (c->f == NULL) {
        VELO_TASK_SUCCEED(self);
    }
    self->user_state = C_TAKE;
    return velo_future_await(self, c->f);

C_TAKE_label: {
    uint64_t w = 0;
    int fault = velo_lang_served_take(c->f, &w);
    c->last = w;
    if (fault != 0) {
        c->faults++;
    }
    if (c->seen != NULL) {
        c->seen(c, &c->cur, fault, w);
    }
    velo_future_release(c->f);
    c->f = NULL;
}
    goto C_POST_label;

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

void
setUp(void)
{
    velo_scheduler_reset_ids();
    g_sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(g_sched);
    velo_worker_attach(g_sched);
    memset(&g_pool, 0, sizeof g_pool);
}

void
tearDown(void)
{
    velo_chan_pool_free(&g_pool); /* closes every Dict: its owner ends */
    velo_scheduler_run(g_sched);
    velo_scheduler_destroy(g_sched);
    TEST_ASSERT_EQUAL_size_t(0, velo_lang_served_live_strs());
}

/* Run @p c to the end of its script on the test scheduler. */
static void
run_client(client_t *c, velo_lang_shared_keys_t keys,
           velo_lang_shared_values_t values, next_fn next, seen_fn seen,
           uint64_t n)
{
    memset(c, 0, sizeof *c);
    c->keys = keys;
    c->values = values;
    c->next = next;
    c->seen = seen;
    c->n = n;
    velo_task_header_init(&c->header, 1, client_run);
    c->header.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(g_sched, &c->header);
    velo_scheduler_run(g_sched);
    TEST_ASSERT_EQUAL_STRING("", c->bad);
    TEST_ASSERT_TRUE(c->done);
}

/* ---- every op, word keys and values --------------------------------------
 */

static const op_t k_ops[] = {
    {VELO_LANG_SERVED_SET, 0, 1, 10},
    {VELO_LANG_SERVED_SET, 0, 2, 20},
    {VELO_LANG_SERVED_GET, 0, 1, 0},
    {VELO_LANG_SERVED_GET, 0, 3, 0}, /* missing: KEY_NOT_FOUND */
    {VELO_LANG_SERVED_GET_OR, 0, 3, 7},
    {VELO_LANG_SERVED_HAS, 0, 2, 0},
    {VELO_LANG_SERVED_HAS, 0, 3, 0},
    {VELO_LANG_SERVED_LEN, 0, 0, 0},
    {VELO_LANG_SERVED_UPDATE, VELO_LANG_SHARED_OP_ADD, 1, 5},
    {VELO_LANG_SERVED_GET, 0, 1, 0},
    {VELO_LANG_SERVED_UPDATE, VELO_LANG_SHARED_OP_ADD, 9, 5},      /* missing */
    {VELO_LANG_SERVED_UPDATE, VELO_LANG_SHARED_OP_FLOORDIV, 2, 0}, /* /0 */
    {VELO_LANG_SERVED_DEL, 0, 2, 0},
    {VELO_LANG_SERVED_DEL, 0, 2, 0}, /* missing */
    {VELO_LANG_SERVED_LEN, 0, 0, 0},
};
static const struct {
    int fault;
    uint64_t word;
} k_want[] = {
    {0, 0},
    {0, 0},
    {0, 10},
    {VELO_LANG_FAULT_KEY_NOT_FOUND, 0},
    {0, 7},
    {0, 1},
    {0, 0},
    {0, 2},
    {0, 0},
    {0, 15},
    {VELO_LANG_FAULT_KEY_NOT_FOUND, 0},
    {VELO_LANG_FAULT_DIV_ZERO, 0},
    {0, 0},
    {VELO_LANG_FAULT_KEY_NOT_FOUND, 0},
    {0, 1},
};

static bool
ops_next(client_t *c, op_t *op)
{
    if (c->i >= sizeof k_ops / sizeof k_ops[0]) {
        return false;
    }
    *op = k_ops[c->i];
    return true;
}

static void
ops_seen(client_t *c, const op_t *op, int fault, uint64_t word)
{
    (void)op;
    char what[32];
    snprintf(what, sizeof what, "op %llu", (unsigned long long)c->i);
    CLIENT_CHECK(c, k_want[c->i].fault == fault, "%s: fault %d", what, fault);
    CLIENT_CHECK(c, fault != 0 || k_want[c->i].word == word, "%s: word %llu",
                 what, (unsigned long long)word);
    c->i++;
}

void
test_every_op_answers_in_order_with_its_fault(void)
{
    client_t c;
    run_client(&c, VELO_LANG_SHARED_KEYS_WORD, VELO_LANG_SHARED_VALUES_WORD,
               ops_next, ops_seen, 0);
    TEST_ASSERT_EQUAL_UINT64(sizeof k_ops / sizeof k_ops[0], c.i);
}

/* Reads before any write: only the copy-in can answer them. */
static const op_t k_seed_ops[] = {
    {VELO_LANG_SERVED_GET, 0, 1, 0},
    {VELO_LANG_SERVED_LEN, 0, 0, 0},
    {VELO_LANG_SERVED_HAS, 0, 2, 0},
    {VELO_LANG_SERVED_GET, 0, 2, 0},
};
static const uint64_t k_seed_want[] = {10, 2, 1, 20};

static bool
seed_next(client_t *c, op_t *op)
{
    if (c->i >= sizeof k_seed_ops / sizeof k_seed_ops[0]) {
        return false;
    }
    *op = k_seed_ops[c->i];
    return true;
}

static void
seed_seen(client_t *c, const op_t *op, int fault, uint64_t word)
{
    (void)op;
    CLIENT_CHECK(c, fault == 0 && word == k_seed_want[c->i],
                 "seeded op %llu: fault %d word %llu", (unsigned long long)c->i,
                 fault, (unsigned long long)word);
    c->i++;
}

void
test_a_seeded_dict_serves_its_copy_in(void)
{
    client_t c;
    memset(&c, 0, sizeof c);
    c.keys = VELO_LANG_SHARED_KEYS_WORD;
    c.values = VELO_LANG_SHARED_VALUES_WORD;
    c.seeded = true;
    c.next = seed_next;
    c.seen = seed_seen;
    velo_task_header_init(&c.header, 1, client_run);
    c.header.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(g_sched, &c.header);
    velo_scheduler_run(g_sched);
    TEST_ASSERT_EQUAL_STRING("", c.bad);
    TEST_ASSERT_TRUE(c.done);
    TEST_ASSERT_EQUAL_UINT64(sizeof k_seed_ops / sizeof k_seed_ops[0], c.i);
}

/* ---- str keys and values: the copies are the Dict's ---------------------- */

static void
str_key(client_t *c, uint64_t i)
{
    int n =
        snprintf(c->sbuf, sizeof c->sbuf, "key-%llu", (unsigned long long)i);
    c->skey.velo__bytes = c->sbuf;
    c->skey.velo__len = n;
}

static void
str_val(client_t *c, uint64_t i)
{
    int n = snprintf(c->vbuf, sizeof c->vbuf, "value-%llu-xxxxxxxxxxxxxxxx",
                     (unsigned long long)i);
    c->sval.velo__bytes = c->vbuf;
    c->sval.velo__len = n;
}

/* SET key (i % 1000) to a fresh value: n overwrites over 1000 keys. */
static bool
overwrite_next(client_t *c, op_t *op)
{
    if (c->i >= c->n) {
        return false;
    }
    str_key(c, c->i % 1000);
    str_val(c, c->i);
    *op = (op_t){VELO_LANG_SERVED_SET, 0, (uint64_t)(uintptr_t)&c->skey,
                 (uint64_t)(uintptr_t)&c->sval};
    c->i++;
    return true;
}

void
test_str_overwrites_free_what_they_replace(void)
{
    client_t c;
    run_client(&c, VELO_LANG_SHARED_KEYS_STR, VELO_LANG_SHARED_VALUES_STR,
               overwrite_next, NULL, 200000);
    TEST_ASSERT_EQUAL_INT(0, c.faults);
    /* One key and one value copy per live entry, nothing else. */
    TEST_ASSERT_EQUAL_size_t(2000, velo_lang_served_live_strs());
}

/* GET a str value back: the answer is a copy the future owns. */
static bool
str_get_next(client_t *c, op_t *op)
{
    if (c->i >= 2) {
        return false;
    }
    str_key(c, 7);
    str_val(c, 7);
    *op = (op_t){c->i == 0 ? VELO_LANG_SERVED_SET : VELO_LANG_SERVED_GET, 0,
                 (uint64_t)(uintptr_t)&c->skey, (uint64_t)(uintptr_t)&c->sval};
    c->i++;
    return true;
}

static void
str_get_seen(client_t *c, const op_t *op, int fault, uint64_t word)
{
    CLIENT_CHECK(c, fault == 0, "fault %d", fault);
    if (fault == 0 && op->op == VELO_LANG_SERVED_GET) {
        const velo_cgstr *v = (const velo_cgstr *)(uintptr_t)word;
        CLIENT_CHECK(c,
                     v->velo__len == c->sval.velo__len &&
                         memcmp(c->sval.velo__bytes, v->velo__bytes,
                                (size_t)v->velo__len) == 0,
                     "the str read is not the stored value");
    }
}

void
test_a_str_read_answers_a_copy_of_the_value(void)
{
    client_t c;
    run_client(&c, VELO_LANG_SHARED_KEYS_STR, VELO_LANG_SHARED_VALUES_STR,
               str_get_next, str_get_seen, 0);
    TEST_ASSERT_EQUAL_size_t(2, velo_lang_served_live_strs());
}

/* Insert 1000 str keys, delete them, n / 2000 rounds. */
static bool
churn_next(client_t *c, op_t *op)
{
    if (c->i >= c->n) {
        return false;
    }
    bool del = (c->i / 1000) % 2 == 1;
    str_key(c, c->i % 1000);
    str_val(c, c->i);
    *op = (op_t){del ? VELO_LANG_SERVED_DEL : VELO_LANG_SERVED_SET, 0,
                 (uint64_t)(uintptr_t)&c->skey, (uint64_t)(uintptr_t)&c->sval};
    c->i++;
    return true;
}

void
test_str_churn_frees_every_deleted_entry(void)
{
    client_t c;
    run_client(&c, VELO_LANG_SHARED_KEYS_STR, VELO_LANG_SHARED_VALUES_STR,
               churn_next, NULL, 200000);
    TEST_ASSERT_EQUAL_INT(0, c.faults);
    TEST_ASSERT_EQUAL_size_t(0, velo_lang_served_live_strs());
    TEST_ASSERT_EQUAL_size_t(VELO_LANG_SERVED_MIN_SLOTS,
                             velo_lang_served_slots(c.s));
}

/* Grow to n word keys, delete them all, refill. */
static bool
grow_next(client_t *c, op_t *op)
{
    uint64_t n = c->n;
    if (c->i >= 3 * n) {
        return false;
    }
    bool del = c->i >= n && c->i < 2 * n;
    *op = (op_t){del ? VELO_LANG_SERVED_DEL : VELO_LANG_SERVED_SET, 0,
                 c->i % n + 1, c->i};
    c->i++;
    return true;
}

static size_t g_slots_at_full;

static void
grow_seen(client_t *c, const op_t *op, int fault, uint64_t word)
{
    (void)op;
    (void)word;
    CLIENT_CHECK(c, fault == 0, "fault %d", fault);
    if (c->i == c->n) {
        g_slots_at_full = velo_lang_served_slots(c->s);
    } else if (c->i == 2 * c->n) {
        CLIENT_CHECK(
            c, velo_lang_served_slots(c->s) == VELO_LANG_SERVED_MIN_SLOTS,
            "emptied, the table holds %zu slots", velo_lang_served_slots(c->s));
    }
}

void
test_a_table_emptied_after_a_grow_is_given_back_and_refilled(void)
{
    client_t c;
    run_client(&c, VELO_LANG_SHARED_KEYS_WORD, VELO_LANG_SHARED_VALUES_WORD,
               grow_next, grow_seen, 1000000);
    TEST_ASSERT_TRUE(g_slots_at_full >= 2000000);
    /* The refill grows no bigger table than the first fill did. */
    TEST_ASSERT_TRUE(velo_lang_served_slots(c.s) <= g_slots_at_full);
}

/* ---- the close -----------------------------------------------------------
 * Minted and posted from inside a task, as every caller is. */

typedef struct {
    velo_task_header_t header;
    velo_future_t *queued;
    velo_future_t *later;
    velo_lang_served_t *s;
} minter_t;

static const velo_cgstr g_k = {"key", 3};
static const velo_cgstr g_v = {"value", 5};

static velo_task_status_t
minter_run(velo_task_header_t *self)
{
    minter_t *m = VELO_CONTAINER_OF(self, minter_t, header);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY: {
    velo_lang_served_t *s = velo_lang_served_new(
        &g_pool, VELO_LANG_SHARED_KEYS_STR, VELO_LANG_SHARED_VALUES_STR);
    if (s == NULL) {
        VELO_TASK_SUCCEED(self); /* the NULL futures fail the test */
    }
    /* Queued before the owner ever runs, then the minting task's end. */
    m->queued = velo_lang_served_post(s, VELO_LANG_SERVED_SET, 0, false,
                                      (uint64_t)(uintptr_t)&g_k,
                                      (uint64_t)(uintptr_t)&g_v);
    velo_chan_pool_free(&g_pool);
    memset(&g_pool, 0, sizeof g_pool);
    /* The owner still holds the handle until it runs. */
    m->later = velo_lang_served_post(s, VELO_LANG_SERVED_LEN, 0, false, 0, 0);
}
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

void
test_a_closed_dict_fails_queued_and_later_requests(void)
{
    minter_t m;
    memset(&m, 0, sizeof m);
    velo_task_header_init(&m.header, 1, minter_run);
    m.header.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(g_sched, &m.header);
    velo_scheduler_run(g_sched); /* the owner then sees the close and ends */
    velo_future_t *f[2] = {m.queued, m.later};
    for (int i = 0; i < 2; i++) {
        TEST_ASSERT_NOT_NULL(f[i]);
        TEST_ASSERT_TRUE(velo_future_failed(f[i]));
        uint64_t w = 1;
        TEST_ASSERT_EQUAL_INT(VELO_LANG_FAULT_SERVED_STOPPED,
                              velo_lang_served_take(f[i], &w));
        velo_future_release(f[i]);
    }
}

/* The owner torn down by the run while the pool still holds the Dict. */
static velo_task_status_t
mint_only_run(velo_task_header_t *self)
{
    minter_t *m = VELO_CONTAINER_OF(self, minter_t, header);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    m->s = velo_lang_served_new(&g_pool, VELO_LANG_SHARED_KEYS_STR,
                                VELO_LANG_SHARED_VALUES_STR);
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

static velo_task_status_t
post_after_run(velo_task_header_t *self)
{
    minter_t *m = VELO_CONTAINER_OF(self, minter_t, header);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    m->later = velo_lang_served_post(m->s, VELO_LANG_SERVED_SET, 0, false,
                                     (uint64_t)(uintptr_t)&g_k,
                                     (uint64_t)(uintptr_t)&g_v);
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

void
test_a_terminated_owner_fails_every_later_request(void)
{
    minter_t m;
    memset(&m, 0, sizeof m);
    velo_task_header_init(&m.header, 1, mint_only_run);
    m.header.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(g_sched, &m.header);
    velo_scheduler_run(g_sched); /* the owner is parked on its bell */
    TEST_ASSERT_NOT_NULL(m.s);
    TEST_ASSERT_TRUE(velo_scheduler_terminate_tasks(g_sched) > 0);
    velo_scheduler_run(g_sched); /* the owner's terminate: closes the Dict */
    velo_task_header_init(&m.header, 1, post_after_run);
    m.header.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(g_sched, &m.header);
    velo_scheduler_run(g_sched);
    TEST_ASSERT_NOT_NULL(m.later);
    uint64_t w = 1;
    TEST_ASSERT_EQUAL_INT(VELO_LANG_FAULT_SERVED_STOPPED,
                          velo_lang_served_take(m.later, &w));
    velo_future_release(m.later);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_every_op_answers_in_order_with_its_fault);
    RUN_TEST(test_a_seeded_dict_serves_its_copy_in);
    RUN_TEST(test_str_overwrites_free_what_they_replace);
    RUN_TEST(test_a_str_read_answers_a_copy_of_the_value);
    RUN_TEST(test_str_churn_frees_every_deleted_entry);
    RUN_TEST(test_a_table_emptied_after_a_grow_is_given_back_and_refilled);
    RUN_TEST(test_a_closed_dict_fails_queued_and_later_requests);
    RUN_TEST(test_a_terminated_owner_fails_every_later_request);
    return UNITY_END();
}
