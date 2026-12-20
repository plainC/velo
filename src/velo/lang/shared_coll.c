/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file shared_coll.c
 * @brief The shared collections over the ptrie (see shared_coll.h).
 */

#include "velo/lang/shared_coll.h"

#include <assert.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/collections/ptrie.h"
#include "velo/csprng.h"
#include "velo/lang/cgstr.h"
#include "velo/lang/faultmsg.h"
#include "velo/lang/float_ops.h"
#include "velo/lang/int_ops.h"
#include "velo/macros.h"
#include "velo/qsbr.h"      /* velo_qsbr_quiescent */
#include "velo/scheduler.h" /* velo_scheduler_self_owned */
#include "velo/types.h"     /* velo_scheduler_t */

VELO_STATIC_ASSERT_GLOBAL(sizeof(uintptr_t) == sizeof(uint64_t),
                          shared_coll_value_word_is_64_bits);

struct velo_lang_shared {
    velo_ptrie_t *trie;
    velo_lang_shared_keys_t keys;
    velo_lang_shared_values_t values;
    /* A shared List: a dense trie, its keys the indices 0..n-1 as they are
     * (no sign flip), written only by append, pop and store-at. */
    bool dense;
    /* A str-keyed trie's hash seed, its ctx: a transient trie of the same
     * keys takes it too (shared_transient). */
    uint64_t seed;
};

/* An int-like key's trie path: the sign bit flipped, so path order is numeric
 * order (§5.1). */
static uint64_t
shared_path(int64_t k)
{
    return (uint64_t)k ^ (UINT64_C(1) << 63);
}

/* ---- str keys ------------------------------------------------------------
 *
 * The trie stores a str key as a pointer to a COPY it owns: a refcounted
 * record holding the velo_cgstr and its bytes in one block, malloc'd so it
 * lives apart from every task's memory (§5.4). The key word is the record's
 * velo_cgstr, so a stored word and a caller's query word are read alike. The
 * trie's retain / release are the reference count (a str VALUE is the same
 * record, held through the trie's value references): a store mints the copy
 * with the caller's one reference and drops it after the insert, leaving the
 * trie's own (retained only if the key was new); a removed key's release
 * runs after a QSBR grace period (ptrie.h), so a concurrent reader's `eq`
 * never reads freed bytes. The trie's ctx is the collection's hash SEED
 * itself, cast to a pointer, so nothing it names can be freed before a
 * deferred release runs. */

/* The velo_cgstr leads, so the key word IS the record's address. */
typedef struct {
    velo_cgstr str; /* the key word; its bytes follow the record */
    _Atomic uint32_t refs;
} shared_str_t;

VELO_STATIC_ASSERT_GLOBAL(offsetof(shared_str_t, str) == 0,
                          shared_str_key_word_is_the_record);

static shared_str_t *
shared_str_rec(uint64_t key)
{
    return (shared_str_t *)(uintptr_t)key;
}

static uint64_t
shared_str_word(const velo_cgstr *str)
{
    return (uint64_t)(uintptr_t)str;
}

static const velo_cgstr *
shared_word_str(uint64_t key)
{
    return (const velo_cgstr *)(uintptr_t)key;
}

/* A fresh owned copy of @p key's string, holding one reference; 0 on OOM. */
static uint64_t
shared_str_own(uint64_t key)
{
    const velo_cgstr *src = shared_word_str(key);
    size_t len = (size_t)src->velo__len;
    shared_str_t *rec = malloc(sizeof(*rec) + len);
    if (rec == NULL) {
        return 0;
    }
    char *bytes = (char *)(rec + 1);
    if (len > 0) {
        memcpy(bytes, src->velo__bytes, len);
    }
    atomic_init(&rec->refs, 1);
    rec->str.velo__bytes = bytes;
    rec->str.velo__len = src->velo__len;
    return shared_str_word(&rec->str);
}

static void
shared_str_retain(void *ctx, uint64_t key)
{
    (void)ctx;
    shared_str_t *rec = shared_str_rec(key);
    atomic_fetch_add_explicit(&rec->refs, 1, memory_order_relaxed);
}

static void
shared_str_release(void *ctx, uint64_t key)
{
    (void)ctx;
    shared_str_t *rec = shared_str_rec(key);
    if (atomic_fetch_sub_explicit(&rec->refs, 1, memory_order_acq_rel) == 1) {
        free(rec);
    }
}

/* The language's str hash (velo_lang_hash_bytes, the one `hash(s)` returns)
 * mixed with the collection's seed by the int hash's mixer, so which keys
 * share a path prefix is not predictable without the seed. */
static uint64_t
shared_str_hash(void *ctx, uint64_t key)
{
    const velo_cgstr *s = shared_word_str(key);
    uint64_t h =
        (uint64_t)velo_lang_hash_bytes(s->velo__bytes, (size_t)s->velo__len);
    return (uint64_t)velo_lang_hash_i64(
        (int64_t)(h ^ (uint64_t)(uintptr_t)ctx));
}

static bool
shared_str_eq(void *ctx, uint64_t a, uint64_t b)
{
    (void)ctx;
    const velo_cgstr *x = shared_word_str(a);
    const velo_cgstr *y = shared_word_str(b);
    return velo_cgstr_span_eq(x->velo__bytes, x->velo__len, y->velo__bytes,
                              y->velo__len);
}

/* A str VALUE is the same refcounted copy as a str key, its word the
 * record's address; the trie's value references are the same count. */
static void
shared_str_value_retain(void *ctx, uintptr_t value)
{
    shared_str_retain(ctx, (uint64_t)value);
}

static void
shared_str_value_release(void *ctx, uintptr_t value)
{
    shared_str_release(ctx, (uint64_t)value);
}

static const velo_ptrie_value_ops_t k_shared_str_values = {
    .retain = shared_str_value_retain,
    .release = shared_str_value_release,
};

static const velo_ptrie_key_ops_t k_shared_str_ops = {
    .hash = shared_str_hash,
    .eq = shared_str_eq,
    .retain = shared_str_retain,
    .release = shared_str_release,
};

/* A transient trie's str keys (shared_transient): the caller's words,
 * borrowed for one call, hashed and compared as the collection's own, so the
 * bulk ops take the two tries as compatible (one eq, one ctx). */
static const velo_ptrie_key_ops_t k_shared_str_borrowed = {
    .hash = shared_str_hash,
    .eq = shared_str_eq,
};

/* A fresh per-collection seed: one OS draw per process, then a counter
 * through the int mixer, so two collections' seeds are unrelated. The draw
 * is the `secrets` module's (velo/csprng.h): it aborts if the OS has no
 * entropy, and may block only before the OS pool is first seeded. */
static uint64_t
shared_seed(void)
{
    static _Atomic uint64_t base;
    static _Atomic uint64_t next;
    uint64_t b = atomic_load_explicit(&base, memory_order_relaxed);
    if (b == 0) {
        uint64_t drawn = (uint64_t)velo_os_random_u64() | 1u;
        uint64_t expected = 0;
        b = atomic_compare_exchange_strong_explicit(&base, &expected, drawn,
                                                    memory_order_relaxed,
                                                    memory_order_relaxed)
                ? drawn
                : expected;
    }
    uint64_t n = atomic_fetch_add_explicit(&next, 1, memory_order_relaxed);
    return (uint64_t)velo_lang_hash_i64(
        (int64_t)(b + n * UINT64_C(0x9e3779b97f4a7c15)));
}

/* The trie word of a QUERY key @p k (read, never stored). */
static uint64_t
shared_key(const velo_lang_shared_t *s, int64_t k)
{
    return s->keys == VELO_LANG_SHARED_KEYS_WORD ? shared_path(k) : (uint64_t)k;
}

static void
shared_release(void *obj)
{
    velo_lang_shared_t *s = obj;
    velo_ptrie_destroy(s->trie);
    free(s);
}

/* ---- the transaction block (§4) -----------------------------------------
 *
 * The calling thread's transaction: its attempt on the collection's trie,
 * and the str key and value copies its read and write sets name, each
 * holding one reference until the attempt ends (an attempt borrows every
 * word passed to it until its commit or abort returns). The body never parks
 * or yields, so the thread's transaction is the running task's; it stays
 * allocated across a conflict, closed, so the re-run takes the gate. */
typedef struct {
    velo_lang_shared_t *s;
    velo_ptrie_attempt_t *attempt;
    uint64_t *owned;
    uint32_t nowned;
    uint32_t owned_cap;
    bool open;
    /* An allocation failed inside the body: a read answered as absent and
     * the commit raises OOM, publishing nothing. */
    bool oom;
} shared_txn_t;

static VELO_THREAD_LOCAL shared_txn_t *tl_shared_txn;

/* The thread's OPEN transaction when it is on @p s, else NULL: an operation
 * outside every block is a single operation. */
static shared_txn_t *
shared_txn_of(const velo_lang_shared_t *s)
{
    shared_txn_t *t = tl_shared_txn;
    return t != NULL && t->open && t->s == s ? t : NULL;
}

#ifndef VELO_SHARED_READ_QUIESCE_EVERY
/* Reads between a reader's quiescent reports: a power of two. */
#define VELO_SHARED_READ_QUIESCE_EVERY 64u
#endif
VELO_STATIC_ASSERT_GLOBAL((VELO_SHARED_READ_QUIESCE_EVERY &
                           (VELO_SHARED_READ_QUIESCE_EVERY - 1u)) == 0u &&
                              VELO_SHARED_READ_QUIESCE_EVERY != 0u,
                          shared_read_quiesce_every_pow2);

/* This thread's single-op reads since its last report. */
static VELO_THREAD_LOCAL unsigned tl_shared_reads;

/* A reader that never yields would hold every grace period open, so once
 * per VELO_SHARED_READ_QUIESCE_EVERY reads it reports its owned scheduler
 * quiescent, at the START of a read: every earlier read copied its word out
 * (shared_coll.h's contract), so the thread holds no node. Never inside a
 * transaction block, whose attempt holds nodes. */
static inline void
shared_read_quiesce(void)
{
    if ((++tl_shared_reads & (VELO_SHARED_READ_QUIESCE_EVERY - 1u)) != 0u ||
        (tl_shared_txn != NULL && tl_shared_txn->open)) {
        return;
    }
    velo_scheduler_t *self = velo_scheduler_self_owned();
    if (self != NULL) {
        velo_qsbr_quiescent((unsigned)self->header.task_id);
    }
}

static void
shared_txn_release_owned(shared_txn_t *t)
{
    for (uint32_t i = 0; i < t->nowned; i++) {
        shared_str_release(NULL, t->owned[i]);
    }
    t->nowned = 0;
}

/* An owned copy of the str word @p word, held until the attempt ends, in
 * @p *out; false on OOM (the transaction is marked). */
static bool
shared_txn_own(shared_txn_t *t, uint64_t word, uint64_t *out)
{
    if (t->nowned == t->owned_cap) {
        uint32_t cap = t->owned_cap ? t->owned_cap * 2 : 8;
        uint64_t *grown = realloc(t->owned, (size_t)cap * sizeof *grown);
        if (grown == NULL) {
            t->oom = true;
            return false;
        }
        t->owned = grown;
        t->owned_cap = cap;
    }
    uint64_t copy = shared_str_own(word);
    if (copy == 0) {
        t->oom = true;
        return false;
    }
    t->owned[t->nowned++] = copy;
    *out = copy;
    return true;
}

/* The attempt's word for key @p k in @p *out; false on OOM. */
static bool
shared_txn_key(shared_txn_t *t, int64_t k, uint64_t *out)
{
    if (t->s->keys == VELO_LANG_SHARED_KEYS_WORD) {
        *out = shared_path(k);
        return true;
    }
    return shared_txn_own(t, (uint64_t)k, out);
}

/* @p k as the block sees it: 1 present (its value in @p *out), 0 absent,
 * the read recorded; an allocation failure answers 0 and marks the
 * transaction. */
static int
shared_txn_lookup(shared_txn_t *t, int64_t k, uint64_t *out)
{
    uint64_t key = 0;
    uintptr_t v = 0;
    int present = shared_txn_key(t, k, &key)
                      ? velo_ptrie_attempt_lookup(t->attempt, key, &v)
                      : -1;
    if (present < 0) {
        t->oom = true;
        return 0;
    }
    if (present == 1) {
        *out = (uint64_t)v;
    }
    return present;
}

/* Buffer `d[k] = v` / `s.add(k)`: false on OOM. */
static bool
shared_txn_store(shared_txn_t *t, int64_t k, uint64_t v)
{
    uint64_t key = 0;
    uint64_t value = v;
    if (!shared_txn_key(t, k, &key) ||
        (t->s->values == VELO_LANG_SHARED_VALUES_STR &&
         !shared_txn_own(t, v, &value))) {
        return false;
    }
    if (velo_ptrie_attempt_insert(t->attempt, key, (uintptr_t)value) != 0) {
        t->oom = true;
        return false;
    }
    return true;
}

static void
shared_txn_free(shared_txn_t *t)
{
    velo_ptrie_attempt_destroy(t->attempt); /* aborts it, gate included */
    shared_txn_release_owned(t);
    free(t->owned);
    free(t);
    tl_shared_txn = NULL;
}

int
velo_lang_shared_txn_begin(velo_lang_shared_t *s)
{
    shared_txn_t *t = tl_shared_txn;
    if (t != NULL && (t->open || t->s != s)) {
        /* The checker refuses a nested block and leaves no exit that skips
         * the commit or the abort. */
        assert(false && "internal: a transaction is already open");
        shared_txn_free(t);
        t = NULL;
    }
    if (t == NULL) {
        t = calloc(1, sizeof *t);
        if (t == NULL) {
            return VELO_LANG_FAULT_OOM;
        }
        t->s = s;
        t->attempt = velo_ptrie_attempt_create(s->trie);
        if (t->attempt == NULL) {
            free(t);
            return VELO_LANG_FAULT_OOM;
        }
        tl_shared_txn = t;
    }
    if (velo_ptrie_attempt_begin(t->attempt) != 0) {
        shared_txn_free(t);
        return VELO_LANG_FAULT_OOM;
    }
    t->open = true;
    t->oom = false;
    return 0;
}

int
velo_lang_shared_txn_commit(bool *committed)
{
    shared_txn_t *t = tl_shared_txn;
    *committed = true;
    if (t == NULL || !t->open) {
        assert(false && "internal: a commit with no open transaction");
        return 0;
    }
    t->open = false;
    if (t->oom) {
        shared_txn_free(t);
        return VELO_LANG_FAULT_OOM;
    }
    int rc = velo_ptrie_attempt_commit(t->attempt);
    /* The trie took its own reference to every word it now stores. */
    shared_txn_release_owned(t);
    if (rc == VELO_PTRIE_CONFLICT) {
        *committed = false;
        return 0;
    }
    shared_txn_free(t);
    return rc == VELO_PTRIE_COMMITTED ? 0 : VELO_LANG_FAULT_OOM;
}

void
velo_lang_shared_txn_abort(void)
{
    if (tl_shared_txn != NULL) {
        shared_txn_free(tl_shared_txn);
    }
}

velo_lang_shared_t *
velo_lang_shared_new(velo_chan_pool_t *pool, bool is_set,
                     velo_lang_shared_keys_t keys,
                     velo_lang_shared_values_t values)
{
    velo_lang_shared_t *s = malloc(sizeof(*s));
    if (s == NULL) {
        return NULL;
    }
    size_t value_bytes = is_set ? 0 : sizeof(uintptr_t);
    bool str_values = !is_set && values == VELO_LANG_SHARED_VALUES_STR;
    s->keys = keys;
    s->values = str_values ? values : VELO_LANG_SHARED_VALUES_WORD;
    s->dense = false;
    s->seed = keys == VELO_LANG_SHARED_KEYS_STR ? shared_seed() : 0;
    const velo_ptrie_value_ops_t *value_ops =
        str_values ? &k_shared_str_values : NULL;
    s->trie =
        keys == VELO_LANG_SHARED_KEYS_STR
            ? velo_ptrie_create_keyed(value_bytes, &k_shared_str_ops, value_ops,
                                      (void *)(uintptr_t)s->seed)
            : velo_ptrie_create_with(value_bytes, value_ops, NULL);
    if (s->trie == NULL) {
        free(s);
        return NULL;
    }
    if (!velo_chan_pool_hold(pool, s, shared_release)) {
        shared_release(s);
        return NULL;
    }
    return s;
}

bool
velo_lang_shared_find(const velo_lang_shared_t *s, int64_t k, uint64_t *out)
{
    shared_txn_t *t = shared_txn_of(s);
    if (t != NULL) {
        return shared_txn_lookup(t, k, out) == 1;
    }
    shared_read_quiesce();
    uintptr_t v = 0;
    if (!velo_ptrie_lookup(s->trie, shared_key(s, k), &v)) {
        return false;
    }
    *out = (uint64_t)v;
    return true;
}

uint64_t
velo_lang_shared_get_or(const velo_lang_shared_t *s, int64_t k, uint64_t dflt)
{
    shared_txn_t *t = shared_txn_of(s);
    if (t != NULL) {
        uint64_t v = dflt;
        (void)shared_txn_lookup(t, k, &v);
        return v;
    }
    shared_read_quiesce();
    return (uint64_t)velo_ptrie_find(s->trie, shared_key(s, k),
                                     (uintptr_t)dflt);
}

bool
velo_lang_shared_contains(const velo_lang_shared_t *s, int64_t k)
{
    shared_txn_t *t = shared_txn_of(s);
    if (t != NULL) {
        uint64_t v = 0;
        return shared_txn_lookup(t, k, &v) == 1;
    }
    shared_read_quiesce();
    return velo_ptrie_contains(s->trie, shared_key(s, k));
}

int64_t
velo_lang_shared_len(const velo_lang_shared_t *s)
{
    shared_read_quiesce();
    if (s->dense) {
        /* One snapshot's last index, never the count: a dense trie's
         * length is its last key + 1. */
        uint64_t last = 0;
        uintptr_t v = 0;
        return velo_ptrie_last(s->trie, &last, &v) ? (int64_t)last + 1 : 0;
    }
    return (int64_t)velo_ptrie_count(s->trie);
}

bool
velo_lang_shared_store(velo_lang_shared_t *s, int64_t k, uint64_t v)
{
    shared_txn_t *t = shared_txn_of(s);
    if (t != NULL) {
        return shared_txn_store(t, k, v);
    }
    /* A str key or value the insert may store is an owned copy; the
     * caller's reference to each is dropped after it (the trie took its own
     * for every word it kept). */
    bool own_key = s->keys == VELO_LANG_SHARED_KEYS_STR;
    bool own_value = s->values == VELO_LANG_SHARED_VALUES_STR;
    uint64_t key = own_key ? shared_str_own((uint64_t)k) : shared_path(k);
    uint64_t value = own_value ? shared_str_own(v) : v;
    int rc = -1;
    if ((!own_key || key != 0) && (!own_value || value != 0)) {
        rc = velo_ptrie_insert(s->trie, key, (uintptr_t)value);
    }
    if (own_key && key != 0) {
        shared_str_release(NULL, key);
    }
    if (own_value && value != 0) {
        shared_str_release(NULL, value);
    }
    return rc == 0;
}

/* setdefault's callback: store the value when the key is absent; a key
 * present by then is left as it is (the caller reads it again). */
static bool
shared_setdefault_fn(uintptr_t old, bool present, void *ctx, uintptr_t *out)
{
    (void)old;
    *out = *(const uintptr_t *)ctx;
    return !present;
}

bool
velo_lang_shared_setdefault(velo_lang_shared_t *s, int64_t k, uint64_t v,
                            uint64_t *out)
{
    shared_txn_t *t = shared_txn_of(s);
    if (t != NULL) {
        if (shared_txn_lookup(t, k, out) == 1) {
            return true;
        }
        if (t->oom || !shared_txn_store(t, k, v)) {
            return false;
        }
        *out = v;
        return true;
    }
    /* A hit is a plain read, as `d.get` is, so the word it hands back is
     * protected the same way until the caller copies it out; a miss commits
     * v and hands back the caller's own word. An insert that loses to a
     * racing one (the update declines) reads the winner's value again. As
     * velo_lang_shared_store, a str key or value the commit may store is an
     * owned copy, and this call's reference to each is dropped after. */
    shared_read_quiesce();
    bool own_key = s->keys == VELO_LANG_SHARED_KEYS_STR;
    bool own_value = s->values == VELO_LANG_SHARED_VALUES_STR;
    uint64_t key = own_key ? shared_str_own((uint64_t)k) : shared_path(k);
    uint64_t value = own_value ? shared_str_own(v) : v;
    uintptr_t word = (uintptr_t)value;
    int rc = -1;
    if ((!own_key || key != 0) && (!own_value || value != 0)) {
        for (;;) {
            uintptr_t cur = 0;
            if (velo_ptrie_lookup(s->trie, key, &cur)) {
                *out = (uint64_t)cur;
                rc = 0;
                break;
            }
            rc = velo_ptrie_update(s->trie, key, shared_setdefault_fn, &word);
            if (rc != 0) {
                *out = v;
                break;
            }
        }
    }
    if (own_key && key != 0) {
        shared_str_release(NULL, key);
    }
    if (own_value && value != 0) {
        shared_str_release(NULL, value);
    }
    return rc >= 0;
}

int
velo_lang_shared_remove(velo_lang_shared_t *s, int64_t k)
{
    shared_txn_t *t = shared_txn_of(s);
    if (t != NULL) {
        uint64_t key = 0;
        int removed = shared_txn_key(t, k, &key)
                          ? velo_ptrie_attempt_remove(t->attempt, key)
                          : -1;
        if (removed < 0) {
            t->oom = true;
        }
        return removed < 0 ? -1 : removed;
    }
    int rc = velo_ptrie_remove(s->trie, shared_key(s, k));
    return rc < 0 ? -1 : rc;
}

/* The read-modify-write's operator and operand, and what the last run of the
 * callback decided. The callback may run once per lost race; every run
 * overwrites @c fault on every path and a decline is final, so the field is
 * the deciding run's, the only state it leaves but @c *out. */
typedef struct {
    velo_lang_shared_op_t op;
    bool is_float;
    uint64_t operand;
    int fault;
} shared_update_t;

static double
shared_f64(uint64_t w)
{
    double d;
    memcpy(&d, &w, sizeof d);
    return d;
}

static uint64_t
shared_word_f64(double d)
{
    uint64_t w;
    memcpy(&w, &d, sizeof w);
    return w;
}

/* `a op b` on floats, the VM's ADD/SUB/MUL/DIV/FLOORDIV/MOD/POW_FLOAT. */
static int
shared_apply_f64(velo_lang_shared_op_t op, double a, double b, double *r)
{
    int ok = 1;
    switch (op) {
    case VELO_LANG_SHARED_OP_ADD:
        *r = a + b;
        return 0;
    case VELO_LANG_SHARED_OP_SUB:
        *r = a - b;
        return 0;
    case VELO_LANG_SHARED_OP_MUL:
        *r = a * b;
        return 0;
    case VELO_LANG_SHARED_OP_DIV:
        *r = velo_lang_fdiv(a, b, &ok);
        return ok ? 0 : VELO_LANG_FAULT_DIV_ZERO;
    case VELO_LANG_SHARED_OP_FLOORDIV:
        *r = velo_lang_ffloordiv(a, b, &ok);
        return ok ? 0 : VELO_LANG_FAULT_DIV_ZERO;
    case VELO_LANG_SHARED_OP_POW:
        *r = velo_lang_fpow(a, b);
        return 0;
    case VELO_LANG_SHARED_OP_MOD:
        *r = velo_lang_fmod(a, b, &ok);
        return ok ? 0 : VELO_LANG_FAULT_MOD_ZERO;
    case VELO_LANG_SHARED_OP_BITOR:
    case VELO_LANG_SHARED_OP_BITAND:
    case VELO_LANG_SHARED_OP_BITXOR:
    case VELO_LANG_SHARED_OP_SHL:
    case VELO_LANG_SHARED_OP_SHR:
        break;
    }
    assert(false && "internal: a float operator the checker rejects");
    return VELO_LANG_FAULT_OOM;
}

/* `a op b` on ints, the VM's *_INT opcodes. */
static int
shared_apply_i64(velo_lang_shared_op_t op, int64_t a, int64_t b, int64_t *r)
{
    switch (op) {
    case VELO_LANG_SHARED_OP_ADD:
        *r = velo_lang_iadd(a, b);
        return 0;
    case VELO_LANG_SHARED_OP_SUB:
        *r = velo_lang_isub(a, b);
        return 0;
    case VELO_LANG_SHARED_OP_MUL:
        *r = velo_lang_imul(a, b);
        return 0;
    case VELO_LANG_SHARED_OP_FLOORDIV:
        if (b == 0) {
            return VELO_LANG_FAULT_DIV_ZERO;
        }
        *r = velo_lang_ifloordiv(a, b);
        return 0;
    case VELO_LANG_SHARED_OP_MOD:
        if (b == 0) {
            return VELO_LANG_FAULT_MOD_ZERO;
        }
        *r = velo_lang_imod(a, b);
        return 0;
    case VELO_LANG_SHARED_OP_POW:
        if (b < 0) {
            return VELO_LANG_FAULT_POW_NEG_EXP;
        }
        *r = velo_lang_ipow(a, b);
        return 0;
    case VELO_LANG_SHARED_OP_BITOR:
        *r = a | b;
        return 0;
    case VELO_LANG_SHARED_OP_BITAND:
        *r = a & b;
        return 0;
    case VELO_LANG_SHARED_OP_BITXOR:
        *r = a ^ b;
        return 0;
    case VELO_LANG_SHARED_OP_SHL:
    case VELO_LANG_SHARED_OP_SHR: {
        int ok = 1;
        *r = op == VELO_LANG_SHARED_OP_SHL ? velo_lang_ishl(a, b, &ok)
                                           : velo_lang_ishr(a, b, &ok);
        return ok ? 0 : VELO_LANG_FAULT_SHIFT_RANGE;
    }
    case VELO_LANG_SHARED_OP_DIV:
        break;
    }
    assert(false && "internal: an int operator the checker rejects");
    return VELO_LANG_FAULT_OOM;
}

int
velo_lang_shared_apply_word(velo_lang_shared_op_t op, bool is_float,
                            uint64_t old, uint64_t operand, uint64_t *out)
{
    if (is_float) {
        double r = 0.0;
        int f = shared_apply_f64(op, shared_f64(old), shared_f64(operand), &r);
        *out = shared_word_f64(r);
        return f;
    }
    int64_t r = 0;
    int f = shared_apply_i64(op, (int64_t)old, (int64_t)operand, &r);
    *out = (uint64_t)r;
    return f;
}

static bool
shared_update_fn(uintptr_t old, bool present, void *ctx, uintptr_t *out)
{
    shared_update_t *u = ctx;
    if (!present) {
        u->fault = VELO_LANG_FAULT_KEY_NOT_FOUND;
        return false;
    }
    uint64_t r = 0;
    u->fault = velo_lang_shared_apply_word(u->op, u->is_float, (uint64_t)old,
                                           u->operand, &r);
    *out = (uintptr_t)r;
    return u->fault == 0;
}

int
velo_lang_shared_update(velo_lang_shared_t *s, int64_t k,
                        velo_lang_shared_op_t op, bool is_float, uint64_t v)
{
    shared_update_t u = {.op = op, .is_float = is_float, .operand = v};
    shared_txn_t *t = shared_txn_of(s);
    if (t != NULL) {
        /* Inside a block: a snapshot read and a buffered write (§2.3). */
        uint64_t old = 0;
        bool present = shared_txn_lookup(t, k, &old) == 1;
        if (t->oom) {
            return VELO_LANG_FAULT_OOM;
        }
        uintptr_t out = 0;
        if (!shared_update_fn((uintptr_t)old, present, &u, &out)) {
            return u.fault;
        }
        /* An update's value is a word (int or float, the checker's rule):
         * nothing to copy. */
        assert(s->values == VELO_LANG_SHARED_VALUES_WORD);
        uint64_t key = 0;
        if (!shared_txn_key(t, k, &key) ||
            velo_ptrie_attempt_insert(t->attempt, key, out) != 0) {
            t->oom = true;
            return VELO_LANG_FAULT_OOM;
        }
        return 0;
    }
    if (velo_ptrie_update(s->trie, shared_key(s, k), shared_update_fn, &u) <
        0) {
        return VELO_LANG_FAULT_OOM;
    }
    return u.fault;
}

/* ---- bulk operations ----------------------------------------------------- */

/* A word array of @p n entries; NULL on OOM (or a size that cannot be). */
static uint64_t *
shared_words(size_t n)
{
    if (n > SIZE_MAX / sizeof(uint64_t)) {
        return NULL;
    }
    return malloc((n > 0 ? n : 1) * sizeof(uint64_t));
}

int
velo_lang_shared_store_many(velo_lang_shared_t *s, const int64_t *keys,
                            const uint64_t *values, size_t n)
{
    shared_txn_t *t = shared_txn_of(s);
    if (t != NULL) {
        /* Inside a block: a blind buffered write per key (§2.3). */
        for (size_t i = 0; i < n; i++) {
            if (!shared_txn_store(t, keys[i], values != NULL ? values[i] : 0)) {
                return VELO_LANG_FAULT_OOM;
            }
        }
        return 0;
    }
    if (n == 0) {
        return 0;
    }
    /* As velo_lang_shared_store: every str key or value is an owned copy,
     * the caller's reference to each dropped after the commit (the trie took
     * its own for every word it kept). */
    bool own_key = s->keys == VELO_LANG_SHARED_KEYS_STR;
    bool own_value = values != NULL && s->values == VELO_LANG_SHARED_VALUES_STR;
    uint64_t *kw = shared_words(n);
    uint64_t *vw = values != NULL ? shared_words(n) : NULL;
    size_t made = 0;
    int rc = -1;
    if (kw != NULL && (values == NULL || vw != NULL)) {
        for (; made < n; made++) {
            uint64_t k = own_key ? shared_str_own((uint64_t)keys[made])
                                 : shared_path(keys[made]);
            uint64_t v = 0;
            if (values != NULL) {
                v = own_value ? shared_str_own(values[made]) : values[made];
            }
            if ((own_key && k == 0) || (own_value && v == 0)) {
                if (own_key && k != 0) {
                    shared_str_release(NULL, k);
                }
                if (own_value && v != 0) {
                    shared_str_release(NULL, v);
                }
                break;
            }
            kw[made] = k;
            if (vw != NULL) {
                vw[made] = v;
            }
        }
        if (made == n) {
            rc = velo_ptrie_insert_many(s->trie, kw, (const uintptr_t *)vw, n);
        }
    }
    for (size_t i = 0; i < made; i++) {
        if (own_key) {
            shared_str_release(NULL, kw[i]);
        }
        if (own_value) {
            shared_str_release(NULL, vw[i]);
        }
    }
    free(kw);
    free(vw);
    return rc == 0 ? 0 : VELO_LANG_FAULT_OOM;
}

/* A transient set of the @p n keys, keyed as @p s is (a str key under @p s's
 * seed, its word borrowed from the caller for the call), so
 * velo_ptrie_difference_from / _intersect_from take it beside @p s's trie;
 * NULL on OOM. The caller destroys it. */
static velo_ptrie_t *
shared_transient(const velo_lang_shared_t *s, const int64_t *keys, size_t n)
{
    bool str = s->keys == VELO_LANG_SHARED_KEYS_STR;
    velo_ptrie_t *tmp =
        str ? velo_ptrie_create_keyed(0, &k_shared_str_borrowed, NULL,
                                      (void *)(uintptr_t)s->seed)
            : velo_ptrie_create_with(0, NULL, NULL);
    uint64_t *kw = shared_words(n);
    if (tmp == NULL || kw == NULL) {
        velo_ptrie_destroy(tmp);
        free(kw);
        return NULL;
    }
    for (size_t i = 0; i < n; i++) {
        kw[i] = str ? (uint64_t)keys[i] : shared_path(keys[i]);
    }
    int rc = velo_ptrie_insert_many(tmp, kw, NULL, n);
    free(kw);
    if (rc != 0) {
        velo_ptrie_destroy(tmp);
        return NULL;
    }
    return tmp;
}

int
velo_lang_shared_remove_many(velo_lang_shared_t *s, const int64_t *keys,
                             size_t n)
{
    shared_txn_t *t = shared_txn_of(s);
    if (t != NULL) {
        /* Inside a block: a blind buffered remove per key, so a concurrent
         * write of one of them does not re-run the block. */
        for (size_t i = 0; i < n; i++) {
            uint64_t key = 0;
            if (!shared_txn_key(t, keys[i], &key) ||
                velo_ptrie_attempt_discard(t->attempt, key) < 0) {
                t->oom = true;
                return VELO_LANG_FAULT_OOM;
            }
        }
        return 0;
    }
    if (n == 0) {
        return 0;
    }
    velo_ptrie_t *tmp = shared_transient(s, keys, n);
    int rc = tmp != NULL ? velo_ptrie_difference_from(s->trie, tmp) : -1;
    velo_ptrie_destroy(tmp);
    return rc == 0 ? 0 : VELO_LANG_FAULT_OOM;
}

int
velo_lang_shared_intersect_many(velo_lang_shared_t *s, const int64_t *keys,
                                size_t n)
{
    /* The checker refuses `&=` in a block on its root: it reads every key. */
    assert(shared_txn_of(s) == NULL);
    velo_ptrie_t *tmp = shared_transient(s, keys, n);
    int rc = tmp != NULL ? velo_ptrie_intersect_from(s->trie, tmp) : -1;
    velo_ptrie_destroy(tmp);
    return rc == 0 ? 0 : VELO_LANG_FAULT_OOM;
}

/* ---- the snapshot walk --------------------------------------------------- */

/* A test seam: runs after each element a whole read visits, so a test commits
 * a write BETWEEN two element reads of one walk and checks the read still
 * answers one snapshot. */
#ifndef SHARED_AFTER_ELEMENT
#define SHARED_AFTER_ELEMENT() ((void)0)
#endif

/* velo_lang_shared_walk's adapter: a path back to its int key (the sign flip
 * is its own inverse), a str key's word as it is. */
typedef struct shared_walk {
    velo_lang_shared_visit_fn fn;
    void *ctx;
    bool word_keys;
} shared_walk_t;

static bool
shared_walk_visit(uint64_t key, uintptr_t value, void *ctx)
{
    const shared_walk_t *w = ctx;
    int64_t k =
        w->word_keys ? (int64_t)shared_path((int64_t)key) : (int64_t)key;
    bool more = w->fn(k, (uint64_t)value, w->ctx);
    SHARED_AFTER_ELEMENT();
    return more;
}

int
velo_lang_shared_walk(const velo_lang_shared_t *s, velo_lang_shared_visit_fn fn,
                      void *ctx)
{
    /* The checker refuses a whole-collection read inside its block. */
    assert(shared_txn_of(s) == NULL);
    shared_walk_t w = {fn, ctx, s->keys == VELO_LANG_SHARED_KEYS_WORD};
    return velo_ptrie_walk(s->trie, shared_walk_visit, &w) == 0
               ? 0
               : VELO_LANG_FAULT_OOM;
}

/* velo_lang_shared_list_range's adapter: the index as it is. */
typedef struct shared_range {
    velo_lang_shared_visit_fn fn;
    void *ctx;
} shared_range_t;

static bool
shared_range_visit(uint64_t key, uintptr_t value, void *ctx)
{
    const shared_range_t *r = ctx;
    bool more = r->fn((int64_t)key, (uint64_t)value, r->ctx);
    SHARED_AFTER_ELEMENT();
    return more;
}

int
velo_lang_shared_list_range(const velo_lang_shared_t *s, bool has_lo,
                            int64_t lo, bool has_hi, int64_t hi,
                            velo_lang_shared_visit_fn fn, void *ctx)
{
    assert(s->dense);
    assert(shared_txn_of(s) == NULL);
    shared_range_t r = {fn, ctx};
    int rc = velo_ptrie_walk_slice(s->trie, has_lo, lo, has_hi, hi,
                                   shared_range_visit, &r);
    return rc == 0 ? 0 : VELO_LANG_FAULT_OOM;
}

/* velo_lang_shared_list_has's walk: one element against the needle. */
typedef struct shared_has {
    velo_lang_shared_needle_t kind;
    uint64_t needle;
    size_t visited;
    bool found;
} shared_has_t;

static bool
shared_has_visit(uint64_t key, uintptr_t value, void *ctx)
{
    (void)key;
    shared_has_t *h = ctx;
    h->visited++;
    switch (h->kind) {
    case VELO_LANG_SHARED_NEEDLE_FLOAT: {
        double a;
        double b;
        uint64_t va = (uint64_t)value;
        memcpy(&a, &va, sizeof a);
        memcpy(&b, &h->needle, sizeof b);
        h->found = a == b;
        break;
    }
    case VELO_LANG_SHARED_NEEDLE_STR: {
        const velo_cgstr *x = shared_word_str((uint64_t)value);
        const velo_cgstr *y = shared_word_str(h->needle);
        h->found = velo_cgstr_span_eq(x->velo__bytes, x->velo__len,
                                      y->velo__bytes, y->velo__len);
        break;
    }
    default:
        h->found = (uint64_t)value == h->needle;
        break;
    }
    SHARED_AFTER_ELEMENT();
    return !h->found;
}

int
velo_lang_shared_list_has(const velo_lang_shared_t *s,
                          velo_lang_shared_needle_t kind, uint64_t needle,
                          size_t *visited)
{
    assert(s->dense);
    assert(shared_txn_of(s) == NULL);
    shared_has_t h = {kind, needle, 0, false};
    (void)velo_ptrie_walk(s->trie, shared_has_visit, &h);
    if (visited != NULL) {
        *visited = h.visited;
    }
    return h.found ? 1 : 0;
}

/* ---- shared List ----------------------------------------------------- */

velo_lang_shared_t *
velo_lang_shared_list_new(velo_chan_pool_t *pool,
                          velo_lang_shared_values_t values)
{
    velo_lang_shared_t *s =
        velo_lang_shared_new(pool, false, VELO_LANG_SHARED_KEYS_WORD, values);
    if (s != NULL) {
        s->dense = true;
    }
    return s;
}

/* `xs[i]` inside the block on @p t's List: a validated read of index @p i
 * (from the start only: a negative one would read the length). */
static int
shared_txn_list_read(shared_txn_t *t, int64_t i, uint64_t *out)
{
    if (i < 0) {
        return VELO_LANG_FAULT_TXN_NEGATIVE_INDEX;
    }
    uintptr_t v = 0;
    int present = velo_ptrie_attempt_lookup(t->attempt, (uint64_t)i, &v);
    if (present < 0) {
        t->oom = true;
        return VELO_LANG_FAULT_OOM;
    }
    *out = (uint64_t)v;
    return present == 1 ? 0 : VELO_LANG_FAULT_INDEX_RANGE;
}

int
velo_lang_shared_list_get(const velo_lang_shared_t *s, int64_t i, uint64_t *out)
{
    assert(s->dense);
    shared_txn_t *t = shared_txn_of(s);
    if (t != NULL) {
        return shared_txn_list_read(t, i, out);
    }
    shared_read_quiesce();
    uintptr_t v = 0;
    if (!velo_ptrie_at(s->trie, i, &v)) {
        return VELO_LANG_FAULT_INDEX_RANGE;
    }
    *out = (uint64_t)v;
    return 0;
}

int
velo_lang_shared_list_set(velo_lang_shared_t *s, int64_t i, uint64_t v)
{
    assert(s->dense);
    shared_txn_t *t = shared_txn_of(s);
    if (t != NULL) {
        /* A replace, never an insert: the index is read (validated), so a
         * concurrent pop of it re-runs the block. */
        uint64_t old = 0;
        int fault = shared_txn_list_read(t, i, &old);
        if (fault != 0) {
            return fault == VELO_LANG_FAULT_INDEX_RANGE
                       ? VELO_LANG_FAULT_LIST_SETINDEX_RANGE
                       : fault;
        }
        uint64_t value = v;
        if ((s->values == VELO_LANG_SHARED_VALUES_STR &&
             !shared_txn_own(t, v, &value)) ||
            velo_ptrie_attempt_insert(t->attempt, (uint64_t)i,
                                      (uintptr_t)value) != 0) {
            t->oom = true;
            return VELO_LANG_FAULT_OOM;
        }
        return 0;
    }
    /* A str element is stored as an owned copy; this call's reference is
     * dropped after (the trie took its own if it stored it). */
    bool own = s->values == VELO_LANG_SHARED_VALUES_STR;
    uint64_t value = own ? shared_str_own(v) : v;
    if (own && value == 0) {
        return VELO_LANG_FAULT_OOM;
    }
    int rc = velo_ptrie_store_at(s->trie, i, (uintptr_t)value);
    if (own) {
        shared_str_release(NULL, value);
    }
    if (rc < 0) {
        return VELO_LANG_FAULT_OOM;
    }
    return rc == 1 ? 0 : VELO_LANG_FAULT_LIST_SETINDEX_RANGE;
}

int
velo_lang_shared_list_append(velo_lang_shared_t *s, uint64_t v)
{
    assert(s->dense);
    shared_txn_t *t = shared_txn_of(s);
    if (t != NULL) {
        /* Deferred: it takes its index at the commit (DEC-68-31). */
        uint64_t value = v;
        if ((s->values == VELO_LANG_SHARED_VALUES_STR &&
             !shared_txn_own(t, v, &value)) ||
            velo_ptrie_attempt_append(t->attempt, (uintptr_t)value) != 0) {
            t->oom = true;
            return VELO_LANG_FAULT_OOM;
        }
        return 0;
    }
    bool own = s->values == VELO_LANG_SHARED_VALUES_STR;
    uint64_t value = own ? shared_str_own(v) : v;
    if (own && value == 0) {
        return VELO_LANG_FAULT_OOM;
    }
    int rc = velo_ptrie_append(s->trie, (uintptr_t)value, NULL);
    if (own) {
        shared_str_release(NULL, value);
    }
    return rc == 0 ? 0 : VELO_LANG_FAULT_OOM;
}

int
velo_lang_shared_list_update(velo_lang_shared_t *s, int64_t i,
                             velo_lang_shared_op_t op, bool is_float,
                             uint64_t v)
{
    assert(s->dense);
    /* The checker admits only int and float elements here. */
    assert(s->values == VELO_LANG_SHARED_VALUES_WORD);
    shared_update_t u = {.op = op, .is_float = is_float, .operand = v};
    shared_txn_t *t = shared_txn_of(s);
    if (t != NULL) {
        /* A validated read of the index and a buffered replace of it. */
        uint64_t old = 0;
        int fault = shared_txn_list_read(t, i, &old);
        if (fault != 0) {
            return fault;
        }
        uintptr_t out = 0;
        if (!shared_update_fn((uintptr_t)old, true, &u, &out)) {
            return u.fault;
        }
        if (velo_ptrie_attempt_insert(t->attempt, (uint64_t)i, out) != 0) {
            t->oom = true;
            return VELO_LANG_FAULT_OOM;
        }
        return 0;
    }
    int rc = velo_ptrie_update_at(s->trie, i, shared_update_fn, &u);
    if (rc < 0) {
        return VELO_LANG_FAULT_OOM;
    }
    return rc == 0 ? VELO_LANG_FAULT_INDEX_RANGE : u.fault;
}

int
velo_lang_shared_list_extend(velo_lang_shared_t *s, const uint64_t *values,
                             size_t n)
{
    assert(s->dense);
    shared_txn_t *t = shared_txn_of(s);
    if (t != NULL) {
        /* Deferred, as a run of appends: consecutive at the commit. */
        for (size_t i = 0; i < n; i++) {
            if (velo_lang_shared_list_append(s, values[i]) != 0) {
                return VELO_LANG_FAULT_OOM;
            }
        }
        return 0;
    }
    if (n == 0) {
        return 0;
    }
    /* As velo_lang_shared_store_many: every str element an owned copy, this
     * call's reference to each dropped after the commit. */
    bool own = s->values == VELO_LANG_SHARED_VALUES_STR;
    if (!own) {
        return velo_ptrie_append_many(s->trie, (const uintptr_t *)values, n) ==
                       0
                   ? 0
                   : VELO_LANG_FAULT_OOM;
    }
    uint64_t *vw = shared_words(n);
    size_t made = 0;
    int rc = -1;
    if (vw != NULL) {
        for (; made < n; made++) {
            vw[made] = shared_str_own(values[made]);
            if (vw[made] == 0) {
                break;
            }
        }
        if (made == n) {
            rc = velo_ptrie_append_many(s->trie, (const uintptr_t *)vw, n);
        }
    }
    for (size_t i = 0; i < made; i++) {
        shared_str_release(NULL, vw[i]);
    }
    free(vw);
    return rc == 0 ? 0 : VELO_LANG_FAULT_OOM;
}

int
velo_lang_shared_list_pop(velo_lang_shared_t *s, uint64_t *out)
{
    assert(s->dense);
    /* The checker refuses pop inside the List's block (DEC-68-31). */
    assert(shared_txn_of(s) == NULL);
    uintptr_t v = 0;
    int rc = velo_ptrie_pop(s->trie, &v);
    if (rc < 0) {
        return VELO_LANG_FAULT_OOM;
    }
    if (rc == 0) {
        return VELO_LANG_FAULT_LIST_POP_EMPTY;
    }
    /* A str element keeps the reference the pop handed over: the trie's
     * own may be released by this very commit's reclaim. */
    *out = (uint64_t)v;
    return 0;
}

void
velo_lang_shared_list_release(const velo_lang_shared_t *s, uint64_t word)
{
    if (s->values == VELO_LANG_SHARED_VALUES_STR) {
        shared_str_release(NULL, word);
    }
}
