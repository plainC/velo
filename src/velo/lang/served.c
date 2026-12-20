/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file served.c
 * @brief The served Dict (velo/lang/served.h): the owner task, its MPSC
 *        request stack and its table.
 *
 * REQUESTS ride a lock-free MPSC stack (`inbox`): a poster pushes by CAS,
 * the owner takes the whole stack with one exchange and reverses it into
 * arrival order. A CLOSED sentinel at the top refuses every later push.
 *
 * THE DOORBELL. An owner that finds the stack empty parks on a fresh future
 * it stores in `bell`; a poster whose push made the stack non-empty takes the
 * bell and resolves it. Dekker on seq_cst: the owner stores the bell, then
 * re-reads the stack; a poster pushes, then takes the bell. One of them sees
 * the other, so a request never waits on a sleeping owner.
 *
 * THE POLL (docs/messaging-perf-design.md §3.1). Before it arms the bell,
 * an owner that found the stack empty polls it for up to the poll bound, so
 * a client that posts again within it costs no doorbell hop. The poll ends
 * at once when its scheduler has other work, and backs off after a miss.
 *
 * THE TABLE is the owner's alone: open addressing with linear probing over
 * parallel key / value / state arrays (velo_lib's hashmap is keyed by C
 * strings, so it holds neither an int key nor a str with a NUL byte). A str
 * key or value is a malloc'd copy (served_str_t) the table owns and frees
 * when it replaces or drops it. The resize policy is served.h's.
 */

#include "velo/lang/served.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/config.h"      /* VELO_CACHE_LINE_SIZE */
#include "velo/core/thread.h" /* velo_thread_spin_pause */
#include "velo/future.h"
#include "velo/lang/cgstr.h"
#include "velo/lang/faultmsg.h"
#include "velo/lang/int_ops.h" /* velo_lang_hash_i64, velo_lang_hash_bytes */
#include "velo/macros.h"
#include "velo/scheduler.h" /* velo_scheduler_self, _queue_task */
#include "velo/task.h"
#include "velo/task_pipeline.h" /* velo_scheduler_has_inbound */
#include "velo/timer.h"

#define SERVED_TASK_TYPE 0x53u /* 'S' */
/* Requests one owner slice applies before it yields its core. */
#define SERVED_BATCH 1024u
/* The most parks a missing owner takes without polling. */
#define SERVED_POLL_SKIP_MAX 64u
/* Spin hints between two looks at the clock and the scheduler. */
#define SERVED_POLL_LOOK_EVERY 4u

/* The bound every owner reads per empty drain, on a line of its own: the
 * counters below are written by every owner. */
typedef struct {
    _Alignas(VELO_CACHE_LINE_SIZE) _Atomic uint64_t ns;
} served_poll_bound_t;

static served_poll_bound_t g_poll_bound = {VELO_LANG_SERVED_POLL_NS};
static _Atomic uint64_t g_poll_closed;
static _Atomic uint64_t g_poll_other_work;
static _Atomic uint64_t g_poll_timed_out;
static _Atomic uint64_t g_poll_skipped;

enum { SLOT_EMPTY = 0, SLOT_FULL = 1, SLOT_TOMB = 2 };

/* ---- str copies --------------------------------------------------------- */

/* The velo_cgstr leads, so the word IS the record's address; the bytes
 * follow it in the same block. */
typedef struct {
    velo_cgstr str;
} served_str_t;

VELO_STATIC_ASSERT_GLOBAL(offsetof(served_str_t, str) == 0,
                          served_str_word_is_the_record);

static _Atomic size_t g_live_strs;

/* A malloc'd copy of the string word @p w; 0 on OOM. */
static uint64_t
served_str_own(uint64_t w)
{
    const velo_cgstr *src = (const velo_cgstr *)(uintptr_t)w;
    size_t len = (size_t)src->velo__len;
    served_str_t *rec = malloc(sizeof(*rec) + len);
    if (rec == NULL) {
        return 0;
    }
    char *bytes = (char *)(rec + 1);
    if (len > 0) {
        memcpy(bytes, src->velo__bytes, len);
    }
    rec->str.velo__bytes = bytes;
    rec->str.velo__len = src->velo__len;
    atomic_fetch_add_explicit(&g_live_strs, 1, memory_order_relaxed);
    return (uint64_t)(uintptr_t)rec;
}

static void
served_str_free(uint64_t w)
{
    if (w != 0) {
        free((served_str_t *)(uintptr_t)w);
        atomic_fetch_sub_explicit(&g_live_strs, 1, memory_order_relaxed);
    }
}

/* A future's owned storage destructor: a str answer nobody took. */
static void
served_str_storage_free(void *p)
{
    served_str_free((uint64_t)(uintptr_t)p);
}

size_t
velo_lang_served_live_strs(void)
{
    return atomic_load_explicit(&g_live_strs, memory_order_relaxed);
}

/* ---- the handle --------------------------------------------------------- */

typedef struct served_req {
    struct served_req *next;
    velo_future_t *reply; /* the owner's reference */
    uint64_t k;           /* a str key: an owned copy */
    uint64_t v;           /* a SET / GET_OR str value: an owned copy */
    velo_lang_served_op_t op;
    velo_lang_shared_op_t aug;
    bool is_float;
} served_req_t;

/* What a reply carries. */
typedef struct {
    uint64_t word;
    int32_t fault;
} served_answer_t;

static served_req_t g_closed;
#define SERVED_CLOSED (&g_closed)

struct velo_lang_served {
    _Atomic(served_req_t *) inbox;
    _Atomic(velo_future_t *) bell;
    _Atomic uint32_t refs; /* the pool's and the owner's, once started */
    velo_lang_shared_keys_t keys;
    velo_lang_shared_values_t values;
    uint64_t seed;
    /* The owner's table. */
    uint64_t *tk;
    uint64_t *tv;
    uint8_t *ts;
    size_t cap;   /* a power of two, or 0 */
    size_t count; /* FULL slots */
    size_t tombs; /* TOMB slots */
};

typedef struct {
    velo_task_header_t header;
    velo_lang_served_t *s;
    velo_future_t *bell;   /* the owner's reference while parked */
    uint32_t poll_skip;    /* parks left to take without polling */
    uint32_t poll_backoff; /* poll_skip after the next miss, 0 after a hit */
} served_owner_t;

static bool
served_str_keys(const velo_lang_served_t *s)
{
    return s->keys == VELO_LANG_SHARED_KEYS_STR;
}

static bool
served_str_values(const velo_lang_served_t *s)
{
    return s->values == VELO_LANG_SHARED_VALUES_STR;
}

/* ---- the table ---------------------------------------------------------- */

static uint64_t
served_hash(const velo_lang_served_t *s, uint64_t k)
{
    if (served_str_keys(s)) {
        const velo_cgstr *str = (const velo_cgstr *)(uintptr_t)k;
        k = (uint64_t)velo_lang_hash_bytes(str->velo__bytes,
                                           (size_t)str->velo__len);
    }
    return (uint64_t)velo_lang_hash_i64((int64_t)(k ^ s->seed));
}

static bool
served_eq(const velo_lang_served_t *s, uint64_t a, uint64_t b)
{
    if (!served_str_keys(s)) {
        return a == b;
    }
    const velo_cgstr *x = (const velo_cgstr *)(uintptr_t)a;
    const velo_cgstr *y = (const velo_cgstr *)(uintptr_t)b;
    return velo_cgstr_span_eq(x->velo__bytes, x->velo__len, y->velo__bytes,
                              y->velo__len);
}

/* The FULL slot holding @p k, or SIZE_MAX; @p *ins (when non-NULL) gets the
 * slot an insert of @p k takes: the first TOMB on the probe, else the EMPTY
 * that ended it. */
static size_t
served_find(const velo_lang_served_t *s, uint64_t k, size_t *ins)
{
    size_t first_tomb = SIZE_MAX;
    if (s->cap == 0) {
        if (ins != NULL) {
            *ins = SIZE_MAX;
        }
        return SIZE_MAX;
    }
    size_t mask = s->cap - 1;
    for (size_t i = (size_t)served_hash(s, k) & mask;; i = (i + 1) & mask) {
        if (s->ts[i] == SLOT_EMPTY) {
            if (ins != NULL) {
                *ins = first_tomb != SIZE_MAX ? first_tomb : i;
            }
            return SIZE_MAX;
        }
        if (s->ts[i] == SLOT_TOMB) {
            if (first_tomb == SIZE_MAX) {
                first_tomb = i;
            }
        } else if (served_eq(s, s->tk[i], k)) {
            return i;
        }
    }
}

/* Move every entry into a fresh table of @p cap slots (a power of two above
 * the count): grows, shrinks, and clears the tombstones. false on OOM (the
 * old table stands). */
static bool
served_rehash(velo_lang_served_t *s, size_t cap)
{
    uint64_t *tk = malloc(cap * sizeof *tk);
    uint64_t *tv = malloc(cap * sizeof *tv);
    uint8_t *ts = calloc(cap, 1);
    if (tk == NULL || tv == NULL || ts == NULL) {
        free(tk);
        free(tv);
        free(ts);
        return false;
    }
    uint64_t *ok = s->tk;
    uint64_t *ov = s->tv;
    uint8_t *os = s->ts;
    size_t ocap = s->cap;
    s->tk = tk;
    s->tv = tv;
    s->ts = ts;
    s->cap = cap;
    s->tombs = 0;
    for (size_t i = 0; i < ocap; i++) {
        if (os[i] != SLOT_FULL) {
            continue;
        }
        size_t at = 0;
        (void)served_find(s, ok[i], &at);
        tk[at] = ok[i];
        tv[at] = ov[i];
        ts[at] = SLOT_FULL;
    }
    free(ok);
    free(ov);
    free(os);
    return true;
}

/* The power of two that holds @p n entries at a quarter load, at least the
 * minimum. */
static size_t
served_cap_for(size_t n)
{
    size_t cap = VELO_LANG_SERVED_MIN_SLOTS;
    while (cap < n * 4) {
        cap *= 2;
    }
    return cap;
}

/* Room for one more entry: occupied slots (FULL and TOMB) stay at most half
 * the table. false on OOM. */
static bool
served_reserve(velo_lang_served_t *s)
{
    if ((s->count + s->tombs + 1) * 2 <= s->cap) {
        return true;
    }
    size_t cap = served_cap_for(s->count + 1);
    return served_rehash(s, cap > s->cap ? cap : s->cap);
}

/* After a delete: halve below an eighth live, clear tombstones past a
 * quarter. A failed rehash keeps the table, which is still correct. */
static void
served_after_delete(velo_lang_served_t *s)
{
    if (s->cap > VELO_LANG_SERVED_MIN_SLOTS && s->count * 8 < s->cap) {
        (void)served_rehash(s, served_cap_for(s->count));
    } else if (s->tombs * 4 > s->cap) {
        (void)served_rehash(s, s->cap);
    }
}

/* Store @p k -> @p v, ADOPTING both words (str copies the table now owns);
 * an existing key keeps its copy, @p k is freed and the old value too.
 * false on OOM (nothing adopted). */
static bool
served_store(velo_lang_served_t *s, uint64_t k, uint64_t v)
{
    size_t at = served_find(s, k, NULL);
    if (at != SIZE_MAX) {
        if (served_str_values(s)) {
            served_str_free(s->tv[at]);
        }
        s->tv[at] = v;
        if (served_str_keys(s)) {
            served_str_free(k);
        }
        return true;
    }
    if (!served_reserve(s)) {
        return false;
    }
    (void)served_find(s, k, &at);
    if (s->ts[at] == SLOT_TOMB) {
        s->tombs--;
    }
    s->tk[at] = k;
    s->tv[at] = v;
    s->ts[at] = SLOT_FULL;
    s->count++;
    return true;
}

static void
served_table_free(velo_lang_served_t *s)
{
    for (size_t i = 0; i < s->cap; i++) {
        if (s->ts[i] != SLOT_FULL) {
            continue;
        }
        if (served_str_keys(s)) {
            served_str_free(s->tk[i]);
        }
        if (served_str_values(s)) {
            served_str_free(s->tv[i]);
        }
    }
    free(s->tk);
    free(s->tv);
    free(s->ts);
    s->tk = NULL;
    s->tv = NULL;
    s->ts = NULL;
    s->cap = 0;
    s->count = 0;
    s->tombs = 0;
}

void
velo_lang_served_set_poll_ns(uint64_t ns)
{
    if (ns > VELO_LANG_SERVED_POLL_MAX_NS) {
        ns = VELO_LANG_SERVED_POLL_MAX_NS;
    }
    atomic_store_explicit(&g_poll_bound.ns, ns, memory_order_relaxed);
}

void
velo_lang_served_poll_counts(velo_lang_served_poll_counts_t *out)
{
    out->closed = atomic_load_explicit(&g_poll_closed, memory_order_relaxed);
    out->other_work =
        atomic_load_explicit(&g_poll_other_work, memory_order_relaxed);
    out->timed_out =
        atomic_load_explicit(&g_poll_timed_out, memory_order_relaxed);
    out->skipped = atomic_load_explicit(&g_poll_skipped, memory_order_relaxed);
}

size_t
velo_lang_served_slots(const velo_lang_served_t *s)
{
    return s != NULL ? s->cap : 0;
}

/* ---- requests ----------------------------------------------------------- */

/* Free @p r's owned copies, release its reply reference and free it. */
static void
served_req_free(velo_lang_served_t *s, served_req_t *r)
{
    if (served_str_keys(s)) {
        served_str_free(r->k);
    }
    if (served_str_values(s)) {
        served_str_free(r->v);
    }
    velo_future_release(r->reply);
    free(r);
}

/* Fail every request of the list @p r (a closed Dict's). */
static void
served_fail_all(velo_lang_served_t *s, served_req_t *r)
{
    while (r != NULL && r != SERVED_CLOSED) {
        served_req_t *next = r->next;
        (void)velo_promise_fail(r->reply, VELO_ERROR_CHAN_CLOSED);
        served_req_free(s, r);
        r = next;
    }
}

/* Resolve the parked owner's bell, if one is armed. */
static void
served_ring(velo_lang_served_t *s)
{
    velo_future_t *b = atomic_exchange(&s->bell, NULL);
    if (b != NULL) {
        (void)velo_promise_fulfill(b, NULL, 0);
        velo_future_release(b);
    }
}

/* Close @p s: the sentinel refuses later posts, the queued requests fail,
 * and a parked owner wakes to end. Idempotent. */
static void
served_close(velo_lang_served_t *s)
{
    served_req_t *old = atomic_exchange(&s->inbox, SERVED_CLOSED);
    if (old != SERVED_CLOSED) {
        served_fail_all(s, old);
    }
    served_ring(s);
}

static void
served_unref(velo_lang_served_t *s)
{
    if (atomic_fetch_sub(&s->refs, 1) == 1) {
        served_table_free(s);
        free(s);
    }
}

/* The pool's release (velo_chan_pool_hold): its minting task ended. */
static void
served_pool_release(void *obj)
{
    velo_lang_served_t *s = obj;
    served_close(s);
    served_unref(s);
}

/* Apply one request and resolve its reply. */
static void
served_apply(velo_lang_served_t *s, served_req_t *r)
{
    served_answer_t a = {0, 0};
    uint64_t storage = 0; /* a str answer's copy, the reply's to free */
    size_t at =
        r->op == VELO_LANG_SERVED_LEN ? SIZE_MAX : served_find(s, r->k, NULL);
    switch (r->op) {
    case VELO_LANG_SERVED_GET:
    case VELO_LANG_SERVED_GET_OR:
        if (at == SIZE_MAX && r->op == VELO_LANG_SERVED_GET) {
            a.fault = VELO_LANG_FAULT_KEY_NOT_FOUND;
        } else if (at == SIZE_MAX) {
            a.word = r->v;
            if (served_str_values(s)) {
                storage = r->v;
                r->v = 0;
            }
        } else if (served_str_values(s)) {
            storage = served_str_own(s->tv[at]);
            a.word = storage;
            if (storage == 0) {
                a.fault = VELO_LANG_FAULT_OOM;
            }
        } else {
            a.word = s->tv[at];
        }
        break;
    case VELO_LANG_SERVED_HAS:
        a.word = at != SIZE_MAX;
        break;
    case VELO_LANG_SERVED_LEN:
        a.word = (uint64_t)s->count;
        break;
    case VELO_LANG_SERVED_SET:
        if (served_store(s, r->k, r->v)) {
            r->k = 0; /* adopted, or freed by the store */
            r->v = 0;
        } else {
            a.fault = VELO_LANG_FAULT_OOM;
        }
        break;
    case VELO_LANG_SERVED_DEL:
        if (at == SIZE_MAX) {
            a.fault = VELO_LANG_FAULT_KEY_NOT_FOUND;
            break;
        }
        if (served_str_keys(s)) {
            served_str_free(s->tk[at]);
        }
        if (served_str_values(s)) {
            served_str_free(s->tv[at]);
        }
        s->ts[at] = SLOT_TOMB;
        s->count--;
        s->tombs++;
        served_after_delete(s);
        break;
    case VELO_LANG_SERVED_UPDATE:
        if (at == SIZE_MAX) {
            a.fault = VELO_LANG_FAULT_KEY_NOT_FOUND;
            break;
        }
        {
            uint64_t out = 0;
            a.fault = velo_lang_shared_apply_word(r->aug, r->is_float,
                                                  s->tv[at], r->v, &out);
            if (a.fault == 0) {
                s->tv[at] = out;
            }
        }
        break;
    }
    if (storage != 0) {
        if (!velo_promise_fulfill_owned(r->reply, &a, sizeof a,
                                        (void *)(uintptr_t)storage,
                                        served_str_storage_free)) {
            served_str_free(storage);
        }
    } else {
        (void)velo_promise_fulfill(r->reply, &a, sizeof a);
    }
    served_req_free(s, r);
}

/* Take the whole stack: NULL when empty, SERVED_CLOSED once closed. */
static served_req_t *
served_take_all(velo_lang_served_t *s)
{
    served_req_t *head = atomic_load(&s->inbox);
    while (head != NULL && head != SERVED_CLOSED &&
           !atomic_compare_exchange_weak(&s->inbox, &head, NULL)) {
    }
    return head;
}

/* ---- the owner task ----------------------------------------------------- */

/* The owner's end: idempotent, from the normal stop, a terminate, or a
 * failed park. Closing first fails whatever is still queued. */
static void
served_owner_stop(served_owner_t *o)
{
    if (o->bell != NULL) {
        velo_future_release(o->bell);
        o->bell = NULL;
    }
    if (o->s != NULL) {
        served_close(o->s);
        served_unref(o->s);
        o->s = NULL;
    }
}

static void
served_poll_count(_Atomic uint64_t *counter)
{
    atomic_fetch_add_explicit(counter, 1, memory_order_relaxed);
}

/* Whether @p sched has work the poll must not stand in front of: a ready
 * task, a bus message or credit hint, a resolved future, a report request,
 * a due timer. IO readiness costs a system call to ask, so it waits out the
 * bound. */
static bool
served_sched_has_work(velo_scheduler_t *sched)
{
    if (velo_scheduler_has_tasks(sched) ||
        velo_scheduler_has_report_request(sched) ||
        velo_scheduler_has_inbound(sched) ||
        velo_scheduler_future_any_ready(sched)) {
        return true;
    }
    uint64_t next = velo_scheduler_timer_next_ns(sched);
    return next != 0 && next <= velo_clock_now_ns();
}

/* The poll of an owner that found the stack empty: the stack once a request
 * or the close lands within the bound, else NULL (park). A miss doubles the
 * parks the owner then takes without polling, up to SERVED_POLL_SKIP_MAX; a
 * hit resets them; a stop for other work leaves them. */
static served_req_t *
served_owner_poll(served_owner_t *o, velo_lang_served_t *s)
{
    uint64_t bound =
        atomic_load_explicit(&g_poll_bound.ns, memory_order_relaxed);
    velo_scheduler_t *sched = velo_scheduler_self();
    if (bound == 0 || sched == NULL) {
        return NULL;
    }
    if (o->poll_skip > 0) {
        o->poll_skip--;
        served_poll_count(&g_poll_skipped);
        return NULL;
    }
    if (served_sched_has_work(sched)) { /* a same-core reply woke a client */
        served_poll_count(&g_poll_other_work);
        return NULL;
    }
    uint64_t end = velo_clock_host_ns() + bound;
    for (unsigned turn = 1;; turn++) {
        velo_thread_spin_pause();
        if (atomic_load_explicit(&s->inbox, memory_order_relaxed) != NULL) {
            /* Only the owner empties the stack, so it is still non-empty. */
            served_req_t *head = served_take_all(s);
            o->poll_backoff = 0;
            if (head == SERVED_CLOSED) {
                served_poll_count(&g_poll_closed);
            }
            return head;
        }
        if (turn % SERVED_POLL_LOOK_EVERY != 0) {
            continue;
        }
        if (served_sched_has_work(sched)) {
            served_poll_count(&g_poll_other_work);
            return NULL;
        }
        if (velo_clock_host_ns() >= end) {
            o->poll_backoff = o->poll_backoff == 0 ? 1u : o->poll_backoff * 2u;
            if (o->poll_backoff > SERVED_POLL_SKIP_MAX) {
                o->poll_backoff = SERVED_POLL_SKIP_MAX;
            }
            o->poll_skip = o->poll_backoff;
            served_poll_count(&g_poll_timed_out);
            return NULL;
        }
    }
}

static velo_task_status_t
served_owner_run(velo_task_header_t *self)
{
    served_owner_t *o = VELO_CONTAINER_OF(self, served_owner_t, header);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
YIELD:
    if (o->bell != NULL) { /* woken: the bell rang */
        velo_future_release(o->bell);
        o->bell = NULL;
    }
    for (unsigned n = 0; n < SERVED_BATCH;) {
        velo_lang_served_t *s = o->s;
        served_req_t *head = served_take_all(s);
        if (head == NULL) {
            head = served_owner_poll(o, s);
        }
        if (head == SERVED_CLOSED) {
            served_owner_stop(o);
            VELO_TASK_SUCCEED(self);
        }
        if (head == NULL) {
            velo_future_t *f = velo_future_create();
            if (f == NULL) {
                VELO_TASK_YIELD(self); /* poll until memory returns */
            }
            velo_future_acquire(f); /* the bell slot's reference */
            atomic_store(&s->bell, f);
            if (atomic_load(&s->inbox) != NULL &&
                atomic_exchange(&s->bell, NULL) == f) {
                velo_future_release(f);
                velo_future_release(f);
                continue; /* a request landed before the bell was seen */
            }
            o->bell = f; /* a poster may already have rung it */
            velo_task_status_t st = velo_future_await(self, f);
            if (st == VELO_TASK_STATUS_FAILURE) {
                /* The task fails here, so it can never serve again: fail
                 * the callers now rather than leave them parked. */
                served_owner_stop(o);
            }
            return st;
        }
        served_req_t *fifo = NULL; /* the stack is LIFO: arrival order back */
        while (head != NULL) {
            served_req_t *next = head->next;
            head->next = fifo;
            fifo = head;
            head = next;
        }
        while (fifo != NULL) {
            served_req_t *r = fifo;
            fifo = r->next;
            served_apply(s, r);
            n++;
        }
    }
    VELO_TASK_YIELD(self);

terminate:
    served_owner_stop(o);
    return VELO_TASK_STATUS_SUCCESS;
}

/* ---- the API ------------------------------------------------------------ */

int
velo_lang_served_operands(velo_lang_served_op_t op)
{
    switch (op) {
    case VELO_LANG_SERVED_LEN:
        return 1;
    case VELO_LANG_SERVED_SET:
    case VELO_LANG_SERVED_GET_OR:
    case VELO_LANG_SERVED_UPDATE:
        return 3;
    default:
        return 2;
    }
}

velo_lang_served_t *
velo_lang_served_create(velo_lang_shared_keys_t keys,
                        velo_lang_shared_values_t values)
{
    velo_lang_served_t *s = calloc(1, sizeof(*s));
    if (s == NULL) {
        return NULL;
    }
    atomic_init(&s->inbox, NULL);
    atomic_init(&s->bell, NULL);
    atomic_init(&s->refs, 1);
    s->keys = keys;
    s->values = values;
    s->seed = (uint64_t)velo_lang_hash_i64((int64_t)(uintptr_t)s);
    return s;
}

bool
velo_lang_served_seed(velo_lang_served_t *s, uint64_t k, uint64_t v)
{
    uint64_t kc = served_str_keys(s) ? served_str_own(k) : k;
    uint64_t vc = served_str_values(s) ? served_str_own(v) : v;
    if ((served_str_keys(s) && kc == 0) || (served_str_values(s) && vc == 0) ||
        !served_store(s, kc, vc)) {
        if (served_str_keys(s)) {
            served_str_free(kc);
        }
        if (served_str_values(s)) {
            served_str_free(vc);
        }
        return false;
    }
    return true;
}

void
velo_lang_served_destroy(velo_lang_served_t *s)
{
    if (s != NULL) {
        served_table_free(s);
        free(s);
    }
}

bool
velo_lang_served_start(velo_lang_served_t *s, velo_chan_pool_t *pool)
{
    velo_scheduler_t *sched = velo_scheduler_self();
    served_owner_t *o = sched != NULL ? calloc(1, sizeof(*o)) : NULL;
    if (o == NULL) {
        velo_lang_served_destroy(s);
        return false;
    }
    atomic_store(&s->refs, 2); /* the pool's and the owner's */
    if (!velo_chan_pool_hold(pool, s, served_pool_release)) {
        free(o);
        velo_lang_served_destroy(s);
        return false;
    }
    velo_task_header_init(&o->header, SERVED_TASK_TYPE, served_owner_run);
    o->s = s;
    o->header.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(sched, &o->header);
    velo_task_release(&o->header); /* the queue holds its own */
    return true;
}

velo_lang_served_t *
velo_lang_served_new(velo_chan_pool_t *pool, velo_lang_shared_keys_t keys,
                     velo_lang_shared_values_t values)
{
    velo_lang_served_t *s = velo_lang_served_create(keys, values);
    return s != NULL && velo_lang_served_start(s, pool) ? s : NULL;
}

velo_future_t *
velo_lang_served_post(velo_lang_served_t *s, velo_lang_served_op_t op,
                      velo_lang_shared_op_t aug, bool is_float, uint64_t k,
                      uint64_t v)
{
    served_req_t *r = calloc(1, sizeof(*r));
    velo_future_t *f = r != NULL ? velo_future_create() : NULL;
    if (f == NULL) {
        free(r);
        return NULL;
    }
    r->op = op;
    r->aug = aug;
    r->is_float = is_float;
    bool takes_key = op != VELO_LANG_SERVED_LEN;
    bool takes_value =
        op == VELO_LANG_SERVED_SET || op == VELO_LANG_SERVED_GET_OR;
    bool ok = true;
    if (takes_key) {
        r->k = served_str_keys(s) ? served_str_own(k) : k;
        ok = !served_str_keys(s) || r->k != 0;
    }
    if (ok && takes_value) {
        r->v = served_str_values(s) ? served_str_own(v) : v;
        ok = !served_str_values(s) || r->v != 0;
    } else if (ok && op == VELO_LANG_SERVED_UPDATE) {
        r->v = v; /* an operand is a word, never a copy */
        assert(!served_str_values(s) && "the checker admits no str update");
        ok = !served_str_values(s);
    }
    if (!ok) {
        r->reply = NULL;
        if (served_str_keys(s)) {
            served_str_free(r->k);
        }
        if (served_str_values(s) && op != VELO_LANG_SERVED_UPDATE) {
            served_str_free(r->v);
        }
        free(r);
        velo_future_release(f);
        return NULL;
    }
    velo_future_acquire(f); /* the owner's reference */
    r->reply = f;
    served_req_t *head = atomic_load(&s->inbox);
    do {
        if (head == SERVED_CLOSED) {
            (void)velo_promise_fail(f, VELO_ERROR_CHAN_CLOSED);
            served_req_free(s, r);
            return f;
        }
        r->next = head;
    } while (!atomic_compare_exchange_weak(&s->inbox, &head, r));
    if (head == NULL) {
        served_ring(s); /* the push woke an empty stack */
    }
    return f;
}

int
velo_lang_served_take(const velo_future_t *f, uint64_t *out)
{
    *out = 0;
    if (velo_future_failed(f)) {
        return VELO_LANG_FAULT_SERVED_STOPPED;
    }
    served_answer_t a = {0, 0};
    (void)velo_future_get(f, &a, sizeof a);
    *out = a.word;
    return a.fault;
}
