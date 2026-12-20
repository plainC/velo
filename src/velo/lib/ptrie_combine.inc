/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/*
 * ptrie_combine.inc: COMMIT COMBINING of ptrie.c (included once, by ptrie.c,
 * after the attempts).
 *
 * The keys are split into PT_COMBINE_LANES LANES by the root node's branch
 * they take. While the trie is ENGAGED every single op PUBLISHES itself on
 * its lane and waits; otherwise only one that lost PT_COMBINE_AFTER root
 * CASes does. Engagement follows measured contention (pt_combine_engage,
 * pt_combine_census). One writer per lane at a time is that lane's
 * COMBINER: it applies everything published on the lane as ONE transient
 * build (the attempts' build: upper nodes copied once per batch), CASes the
 * root once and hands each op its result. The lanes' combiners run in parallel;
 * their batches touch disjoint root branches, so a batch whose CAS lost to
 * another lane's MERGES at the root (a new root of the winner's branches and
 * its own) instead of building again. Every lane's combiner comes from the
 * trie's HOME L3 domain while one is there, so the nodes the batches write, and
 * the root, stay in one cache. docs/ptrie/README.md "Commit combining" has the
 * design and the measurements.
 *
 * Needs from the parent, before the include (besides the layout names of
 * ptrie.c's prologue: BRANCHES, MAX_LEVELS, word_t, the pt_* types,
 * PT_COMBINE_AFTER, VELO_PTRIE_COMBINE_FORCE): <assert.h>, <stdatomic.h>,
 * <stdbool.h>, <stddef.h>, <stdint.h>, <stdlib.h>,
 * velo/collections/ptrie.h, velo/config.h, velo/macros.h,
 * velo/core/cpu_topology.h, velo/core/thread.h, velo/qsbr.h,
 * velo/collections/ptrie_gc.h; ptrie_node.inc (pt_sub_t, the node accessors,
 * pt_node_create_n, pt_node_block, the chunk helpers pt_chunk_reset / _keep /
 * _release / _reserve / _addr, pt_key_drop_run); pt_bitmap_t, pt_branch_bit,
 * pt_msb64, pt_root_node, pt_root_gated, the root record's helpers
 * (pt_root_rec_make / _aim / _free / _retire), PT_GATE, PT_KB, PT_ST_RETIRE and
 * PT_RETIRE_DESTROY; the trie, the attempt (its chunk, fresh, displaced,
 * held, dropped and drops) and its build (velo_ptrie_attempt_create /
 * _destroy, pt_attempt_build_write, pt_attempt_reserve_drops,
 * pt_attempt_hold, pt_attempt_fresh, pt_attempt_quiesce), the gate
 * (pt_gate_take, pt_wait_ungated) and its wait (pt_wait_step), the single-op
 * pieces (pt_op_t, pt_decide, pt_descend, pt_reclaim_after_commit), pt_index_*,
 * pt_vec_push, tl_pt_held and tl_pt_stats.
 */

#ifndef VELO_PTRIE_C_COMBINE
#error "include only from ptrie.c"
#endif

/* Lanes of a trie (a power of two). */
#ifndef PT_COMBINE_LANES
#define PT_COMBINE_LANES 8u
#endif
/* Batches one combiner applies at most before it lets its lane go. */
#ifndef PT_COMBINE_PASSES
#define PT_COMBINE_PASSES 16u
#endif
/* Looks a waiter on another L3 domain than the trie's home spins before it
 * may take its lane's combiner role (the home stays where it is). */
#ifndef PT_COMBINE_FOREIGN_SPINS
#define PT_COMBINE_FOREIGN_SPINS 1024u
#endif
/* Looks between a waiter's quiescent reports (a power of two). */
#ifndef PT_COMBINE_QUIESCE_EVERY
#define PT_COMBINE_QUIESCE_EVERY 64u
#endif
/* Looks at its op's state a waiter pauses before it yields its thread (and
 * later naps: pt_wait_step). */
#ifndef PT_COMBINE_SPINS
#define PT_COMBINE_SPINS 256u
#endif

/*
 * ENGAGEMENT. A writer keeps an EWMA of the root CASes its own direct
 * commits lost (pt_combine_sense; weight 1/2^PT_SENSE_SHIFT, each sample
 * clamped to PT_SENSE_CLAMP, in 1/256ths); one whose mean reached
 * PT_COMBINE_ENGAGE_LOST engages the trie at its next lost CAS. An engaged
 * trie measures itself at the end of each combiner tenure
 * (pt_combine_census): the tenure votes to stay when the writers with an
 * op in flight number PT_COMBINE_KEEP_WRITERS or more, or its batches
 * averaged two ops or more; the votes' EWMA (weight 1/8, in 1/256ths)
 * below PT_COMBINE_KEEP_SHARE disengages it, and every writer's mean then
 * starts again. The two measures differ on purpose (the hysteresis): an
 * engaged trie's ops lose no CASes to read. Limits: a writer keeps one
 * sense, keyed by the trie's address, so one that alternates between two
 * tries never engages either (only PT_COMBINE_AFTER applies), and one that
 * first reads the epoch after a disengagement keeps what it measured
 * before it.
 */
#ifndef PT_COMBINE_ENGAGE_LOST
#define PT_COMBINE_ENGAGE_LOST (6u * 256u)
#endif
#ifndef PT_COMBINE_KEEP_WRITERS
#define PT_COMBINE_KEEP_WRITERS 9
#endif
#ifndef PT_COMBINE_KEEP_SHARE
#define PT_COMBINE_KEEP_SHARE 128u
#endif
#ifndef PT_SENSE_WARM
#define PT_SENSE_WARM 64u
#endif
#ifndef PT_COMBINE_SHORT
#define PT_COMBINE_SHORT 256u
#endif
#ifndef PT_COMBINE_STRIKES
#define PT_COMBINE_STRIKES 10u
#endif
#define PT_SENSE_SHIFT 5u
#define PT_SENSE_CLAMP 16u
/* The low bit of trie->combine: the trie is engaged. */
#define PT_COMBINE_ENGAGED ((uintptr_t)1)
/* A writer's sense epoch before it read its trie's. */
#define PT_SENSE_ANY UINT32_MAX
/* Lost batch CASes before the batch is built under the commit gate. */
#define PT_COMBINE_TRIES 8u

/* A published op, on its publisher's stack until the combiner stores its
 * state: after that one store the combiner never touches it again, and
 * before it the combiner only reads it (a write would pull the line from
 * its spinning publisher mid-build). Two cache lines. */
typedef struct pt_pub {
    _Alignas(VELO_CACHE_LINE_SIZE) struct pt_pub *next;
    uint64_t key;
    pt_op_t op;
    /* PT_PUB_WAITING, else the result plus PT_PUB_DONE: 1 written, 0
     * nothing to write, -1 failure. */
    _Atomic int state;
    unsigned die; /* the publisher's L3 domain */
} pt_pub_t;

#define PT_PUB_WAITING 0
#define PT_PUB_DONE 2

/* A taken op and the result its batch decided. */
typedef struct {
    pt_pub_t *pub;
    int result;
} pt_taken_t;

/* A lane, two cache lines: the publishers' stack and its count of ops
 * published and not yet answered (raised before the push, lowered by the
 * combiner after it answers); the combiner's own state. */
typedef struct {
    _Alignas(VELO_CACHE_LINE_SIZE) _Atomic(pt_pub_t *) head;
    _Atomic int waiting;
    _Alignas(VELO_CACHE_LINE_SIZE) _Atomic bool combining;
    velo_ptrie_attempt_t *batch; /* the build state, made by the first */
    pt_vec_t taken;              /* pt_taken_t: the batch being applied */
} pt_lane_t;

struct pt_combine {
    pt_lane_t lanes[PT_COMBINE_LANES];
    /* The L3 domain every lane's combiner comes from while one is there
     * (velo_cpu_l3_current's numbering): the trie's written nodes and its
     * root stay in that domain's cache. */
    _Alignas(VELO_CACHE_LINE_SIZE) _Atomic unsigned home;
    void *raw; /* the allocation, aligned up to this */
    /* The engaged trie's keep votes (pt_combine_census), and the count of
     * its disengagements: a writer's sense older than that is stale. */
    _Alignas(VELO_CACHE_LINE_SIZE) _Atomic unsigned keep;
    _Atomic uint32_t epoch;
    /* Censuses since the trie engaged, and how many engagements in a row
     * ended within PT_COMBINE_SHORT of them: each doubles the direct
     * commits a writer measures before it may engage the trie again. */
    _Atomic unsigned tenures;
    _Atomic unsigned strikes;
    /* The EWMA (in 1/256ths, weight 1/8 per tenure) of the share of
     * combined ops whose publisher was not on the home domain. */
    _Atomic unsigned away;
};

/* L3 domains the home vote tells apart; ops from a larger index count in
 * one more slot, which the home never moves to. */
#define PT_COMBINE_DOMAINS 32u
/* The away share past which the home moves to the domain most of a
 * tenure's ops came from. */
#ifndef PT_COMBINE_AWAY_MOVE
#define PT_COMBINE_AWAY_MOVE 160u
#endif

/* A combiner tallies and votes on one tenure in this many (a power of
 * two): the vote writes a line every lane's combiner shares. */
#ifndef PT_COMBINE_VOTE_EVERY
#define PT_COMBINE_VOTE_EVERY 8u
#endif
static VELO_THREAD_LOCAL unsigned tl_pt_tenures;

/* The L3 domain of the calling thread: the one a publish records and a
 * new trie's home starts on. */
#ifndef PT_COMBINE_DIE
#define PT_COMBINE_DIE() (velo_cpu_l3_count() <= 1 ? 0u : velo_cpu_l3_current())
#endif

/* After a tenure, read while the home was @p home, whose @p ops came
 * @p from_die[d] from each domain (PT_COMBINE_DOMAINS + 1 slots) and
 * @p at_home of them from the home: move the home to where most of the ops
 * come from, once they mostly have. A move CASes from @p home, so of two
 * lanes voting at once one moves it. */
static void
pt_combine_home_vote(struct pt_combine *c, unsigned home,
                     const unsigned *from_die, unsigned at_home, unsigned ops)
{
    if (ops == 0) {
        return;
    }
    unsigned top = home < PT_COMBINE_DOMAINS ? home : 0;
    for (unsigned d = 0; d < PT_COMBINE_DOMAINS; d++) {
        if (from_die[d] > from_die[top]) {
            top = d;
        }
    }
    unsigned share = (ops - at_home) * 256u / ops;
    unsigned away = atomic_load_explicit(&c->away, memory_order_relaxed);
    unsigned was = away;
    away = away - (away >> 3) + (share >> 3);
    if (away > PT_COMBINE_AWAY_MOVE && top != home &&
        from_die[top] > from_die[PT_COMBINE_DOMAINS] &&
        atomic_compare_exchange_strong_explicit(
            &c->home, &home, top, memory_order_relaxed, memory_order_relaxed)) {
        away = 0;
        tl_pt_stats.combine_home_moves++;
    }
    if (away != was) {
        atomic_store_explicit(&c->away, away, memory_order_relaxed);
    }
}

/* What a writer measured of its last trie's contention: the EWMA of the
 * root CASes its direct commits lost, in 1/256ths, and the trie's epoch
 * when it last looked (PT_SENSE_ANY: not yet). */
typedef struct {
    const velo_ptrie_t *trie;
    uint32_t lost;
    uint32_t epoch;
    uint32_t since; /* direct commits measured since lost started at 0 */
} pt_sense_t;

static VELO_THREAD_LOCAL pt_sense_t tl_pt_sense;

static inline struct pt_combine *
pt_combine_ptr(uintptr_t word)
{
    return (struct pt_combine *)(word & ~PT_COMBINE_ENGAGED);
}

/* The trie's lanes, made by the first op that publishes; NULL when that
 * allocation fails (the op then keeps retrying its CAS). */
static struct pt_combine *
pt_combine_of(velo_ptrie_t *trie)
{
    uintptr_t word = atomic_load_explicit(&trie->combine, memory_order_acquire);
    if (word != 0) {
        return pt_combine_ptr(word);
    }
    void *raw = calloc(1, sizeof(struct pt_combine) + VELO_CACHE_LINE_SIZE);
    if (raw == NULL) {
        return NULL;
    }
    struct pt_combine *fresh =
        (struct pt_combine *)(((uintptr_t)raw + VELO_CACHE_LINE_SIZE - 1) &
                              ~(uintptr_t)(VELO_CACHE_LINE_SIZE - 1));
    fresh->raw = raw;
    atomic_init(&fresh->home, PT_COMBINE_DIE());
    if (!atomic_compare_exchange_strong_explicit(
            &trie->combine, &word, (uintptr_t)fresh, memory_order_acq_rel,
            memory_order_acquire)) {
        free(raw);
        return pt_combine_ptr(word);
    }
    return fresh;
}

/* At destroy: nothing is published any more. */
static void
pt_combine_destroy(velo_ptrie_t *trie)
{
    struct pt_combine *c = pt_combine_ptr(
        atomic_load_explicit(&trie->combine, memory_order_acquire));
    if (c == NULL) {
        return;
    }
    for (unsigned i = 0; i < PT_COMBINE_LANES; i++) {
        assert(atomic_load(&c->lanes[i].head) == NULL);
        velo_ptrie_attempt_destroy(c->lanes[i].batch);
        free(c->lanes[i].taken.items);
    }
    free(c->raw);
}

/* The lane of a key whose descent is @p path: by the root's branch. */
static inline unsigned
pt_combine_lane(const pt_path_t *path)
{
    return path->depth > 0 ? path->steps[0].index % PT_COMBINE_LANES : 0;
}

/* Fold a direct commit that lost @p retries root CASes on @p trie into the
 * writer's sense: a few instructions, on every direct commit. */
static inline void
pt_combine_sense(const velo_ptrie_t *trie, unsigned retries)
{
    pt_sense_t *s = &tl_pt_sense;
    if (s->trie != trie) {
        s->trie = trie;
        s->lost = 0;
        s->epoch = PT_SENSE_ANY;
        s->since = 0;
    }
    s->since++;
    unsigned x = retries < PT_SENSE_CLAMP ? retries : PT_SENSE_CLAMP;
    s->lost =
        s->lost - (s->lost >> PT_SENSE_SHIFT) + (x << (8u - PT_SENSE_SHIFT));
}

/* After a lost CAS: engage @p trie if this writer's sense says it is
 * contended enough (and is not older than the trie's last disengagement).
 * True when the op should publish. */
static bool
pt_combine_engage(velo_ptrie_t *trie)
{
    pt_sense_t *s = &tl_pt_sense;
    if (s->trie != trie || s->lost < PT_COMBINE_ENGAGE_LOST) {
        return false;
    }
    struct pt_combine *c = pt_combine_of(trie);
    if (c == NULL) {
        return false;
    }
    uint32_t epoch = atomic_load_explicit(&c->epoch, memory_order_relaxed);
    if (s->epoch != epoch && s->epoch != PT_SENSE_ANY) {
        /* Measured (partly) while the trie was engaged: measure again. */
        s->epoch = epoch;
        s->lost = 0;
        s->since = 0;
        return false;
    }
    s->epoch = epoch;
    unsigned strikes = atomic_load_explicit(&c->strikes, memory_order_relaxed);
    if (s->since < (PT_SENSE_WARM << strikes)) {
        return false;
    }
    atomic_store_explicit(&c->keep, 256u, memory_order_relaxed);
    atomic_store_explicit(&c->tenures, 0u, memory_order_relaxed);
    /* Release: a census that sees the bit sees the fresh votes. */
    uintptr_t was = atomic_fetch_or_explicit(&trie->combine, PT_COMBINE_ENGAGED,
                                             memory_order_release);
    if ((was & PT_COMBINE_ENGAGED) == 0) {
        tl_pt_stats.combine_engages++;
    }
    return true;
}

/* Should a single op, after @p retries lost CASes, publish rather than
 * build? An op on a trie never contended reads one word. */
static inline bool
pt_combine_wanted(velo_ptrie_t *trie, unsigned retries)
{
    if (VELO_PTRIE_COMBINE_FORCE) {
        return true;
    }
    uintptr_t word = atomic_load_explicit(&trie->combine, memory_order_relaxed);
    if ((word & PT_COMBINE_ENGAGED) != 0) {
        return true;
    }
    if (retries == 0) {
        return false;
    }
    if (retries >= PT_COMBINE_AFTER) {
        /* Its direct commit never comes: its losses are the sample. */
        pt_combine_sense(trie, retries);
        (void)pt_combine_engage(trie);
        return true;
    }
    return pt_combine_engage(trie);
}

/* At the end of a tenure of @p batches batches and @p ops ops: an engaged
 * trie votes whether to stay engaged, and disengages when the votes say
 * so. Reads the lanes' waiting counts (one line each). */
static void
pt_combine_census(velo_ptrie_t *trie, struct pt_combine *c, unsigned ops,
                  unsigned batches)
{
    if (batches == 0 ||
        (atomic_load_explicit(&trie->combine, memory_order_acquire) &
         PT_COMBINE_ENGAGED) == 0) {
        return;
    }
    int writers = 0;
    for (unsigned i = 0; i < PT_COMBINE_LANES; i++) {
        writers +=
            atomic_load_explicit(&c->lanes[i].waiting, memory_order_relaxed);
    }
    if (writers < 0) {
        writers = 0;
    }
    tl_pt_stats.combine_censuses++;
    tl_pt_stats.combine_census_writers += (uint64_t)writers;
    bool stay = writers >= PT_COMBINE_KEEP_WRITERS || ops >= 2 * batches;
    unsigned keep = atomic_load_explicit(&c->keep, memory_order_relaxed);
    keep = keep - (keep >> 3) + (stay ? 32u : 0u);
    atomic_store_explicit(&c->keep, keep, memory_order_relaxed);
    unsigned tenures = atomic_load_explicit(&c->tenures, memory_order_relaxed);
    if (tenures < PT_COMBINE_SHORT) {
        atomic_store_explicit(&c->tenures, tenures + 1, memory_order_relaxed);
    }
    if (keep >= PT_COMBINE_KEEP_SHARE) {
        return;
    }
    uintptr_t was = atomic_fetch_and_explicit(
        &trie->combine, ~PT_COMBINE_ENGAGED, memory_order_relaxed);
    if ((was & PT_COMBINE_ENGAGED) != 0) {
        unsigned strikes =
            atomic_load_explicit(&c->strikes, memory_order_relaxed);
        strikes = tenures < PT_COMBINE_SHORT
                      ? (strikes < PT_COMBINE_STRIKES ? strikes + 1 : strikes)
                      : 0;
        atomic_store_explicit(&c->strikes, strikes, memory_order_relaxed);
        atomic_fetch_add_explicit(&c->epoch, 1, memory_order_relaxed);
        tl_pt_stats.combine_disengages++;
    }
}

/* Push @p pub on @p lane, counted waiting first. Its fields are set: the
 * push publishes them. */
static void
pt_combine_push(pt_lane_t *lane, pt_pub_t *pub)
{
    atomic_fetch_add_explicit(&lane->waiting, 1, memory_order_relaxed);
    pt_pub_t *head = atomic_load_explicit(&lane->head, memory_order_relaxed);
    do {
        pub->next = head;
    } while (!atomic_compare_exchange_weak_explicit(
        &lane->head, &head, pub, memory_order_release, memory_order_relaxed));
}

/* Hand @p pub its @p result: the combiner's last touch of it. */
static inline void
pt_combine_done(pt_pub_t *pub, int result)
{
    atomic_store_explicit(&pub->state, result + PT_PUB_DONE,
                          memory_order_release);
}

/* Hand every taken op its result (-1 each when @p failed). */
static void
pt_combine_finish(pt_lane_t *lane, bool failed)
{
    pt_taken_t *taken = lane->taken.items;
    for (uint32_t i = 0; i < lane->taken.len; i++) {
        pt_combine_done(taken[i].pub, failed ? -1 : taken[i].result);
    }
    lane->taken.len = 0;
}

/* A batch of @p n ops is counted in bucket 1, 2-3, 4-7, ... */
static void
pt_stats_batch(unsigned n)
{
    unsigned bucket = pt_msb64((uint64_t)n);
    if (bucket >= VELO_PTRIE_BATCH_BUCKETS) {
        bucket = VELO_PTRIE_BATCH_BUCKETS - 1;
    }
    tl_pt_stats.batch_sizes[bucket]++;
    tl_pt_stats.combine_batches++;
    tl_pt_stats.combine_ops += n;
}

/* Take everything published on @p lane into lane->taken, in arrival order:
 * true when there was any. An op the vector has no room for fails at once
 * (-1, as an allocation failure of its own commit would). */
static bool
pt_combine_take(pt_lane_t *lane)
{
    lane->taken.len = 0;
    if (atomic_load_explicit(&lane->head, memory_order_relaxed) == NULL) {
        return false;
    }
    pt_pub_t *list =
        atomic_exchange_explicit(&lane->head, NULL, memory_order_acquire);
    for (; list != NULL; list = list->next) {
        pt_taken_t *t = pt_vec_push(&lane->taken, sizeof(pt_taken_t));
        if (t == NULL) {
            int failed = 0;
            while (list != NULL) {
                pt_pub_t *next = list->next;
                pt_combine_done(list, -1);
                failed++;
                list = next;
            }
            atomic_fetch_sub_explicit(&lane->waiting, failed,
                                      memory_order_relaxed);
            break;
        }
        t->pub = list;
    }
    /* The stack is newest first. */
    pt_taken_t *seg = lane->taken.items;
    for (uint32_t lo = 0, hi = lane->taken.len; lo + 1 < hi; lo++, hi--) {
        pt_taken_t tmp = seg[lo];
        seg[lo] = seg[hi - 1];
        seg[hi - 1] = tmp;
    }
    return lane->taken.len > 0;
}

/* A test's seam between two ops of a batch's build (nothing of the batch
 * published) and one before each batch CAS: a unity include defines them
 * to check that the published snapshot is not touched, and to publish a
 * rival write. */
#ifndef PT_COMBINE_BETWEEN
#define PT_COMBINE_BETWEEN(trie) ((void)0)
#endif
#ifndef PT_COMBINE_BEFORE_CAS
#define PT_COMBINE_BEFORE_CAS(trie) ((void)0)
#endif

/* Build the taken batch on @p base: decide each op on the build's current
 * root (a later op on the same key sees the earlier one's write: last
 * writer wins) and build it transient. *@p out is the new root, *@p delta
 * the change in the key count, *@p read the root branches the ops'
 * descents took (every branch a decision rests on). False on allocation
 * failure. */
static bool
pt_combine_build(velo_ptrie_t *trie, pt_lane_t *lane, velo_ptrie_node_t *base,
                 velo_ptrie_node_t **out, ptrdiff_t *delta, pt_bitmap_t *read)
{
    const pt_model_t *m = &trie->model;
    velo_ptrie_attempt_t *a = lane->batch;
    pt_chunk_reset(&a->chunk);
    pt_index_clear(&a->fresh);
    a->displaced.len = 0;
    a->held.len = 0;
    a->dropped.len = 0;
    *delta = 0;
    *read = 0;
    velo_ptrie_node_t *built = base;
    pt_taken_t *taken = lane->taken.items;
    for (uint32_t i = 0; i < lane->taken.len; i++) {
        PT_COMBINE_BETWEEN(trie);
        const pt_pub_t *p = taken[i].pub;
        uint64_t key = p->key;
        if (p->op.derive != PT_DERIVE_NONE &&
            !pt_derive_key(m, &p->op, built, &key)) {
            taken[i].result = 0;
            *read = ~(pt_bitmap_t)0;
            continue;
        }
        pt_path_t path;
        pt_descend(m, built, key, &path);
#if !PT_KB
        /* A descent from a root of another shape (an earlier op of the
         * batch reshaped it) names no root branch of base's: the batch
         * cannot merge. */
        if (path.depth > 0 && base != NULL &&
            pt_node_prefix_len(path.steps[0].node) ==
                pt_node_prefix_len(base) &&
            pt_node_prefix(path.steps[0].node) == pt_node_prefix(base)) {
            *read |= pt_branch_bit(path.steps[0].index);
        } else {
            *read = ~(pt_bitmap_t)0;
        }
#endif
        if (p->op.derive != PT_DERIVE_NONE) {
            /* The derived key rests on the whole snapshot's last entry. */
            *read = ~(pt_bitmap_t)0;
            if (p->op.out_key) {
                *p->op.out_key = key;
            }
            if (p->op.out_value) {
                *p->op.out_value = path.value;
            }
        }
        word_t value = 0;
        pt_write_kind_t kind = pt_decide(m, &p->op, &path, &value);
        taken[i].result = kind == PT_WRITE_NONE ? 0 : 1;
        if (kind != PT_WRITE_NONE &&
            !pt_attempt_build_write(a, &path, key, kind, value, &built,
                                    delta)) {
            return false;
        }
    }
    *out = built;
    return true;
}

#if !PT_KB
/* Branch @p t of the internal node @p n, as a sub. */
static pt_sub_t
pt_combine_slot(const pt_model_t *m, const velo_ptrie_node_t *n, unsigned t)
{
    pt_sub_t s = {PT_SUB_NONE, 0, {0, 0}};
    if (!pt_node_has_child(n, t)) {
        return s;
    }
    if (pt_node_is_inline(n, t)) {
        const word_t *e = pt_node_inline_entry(n, t);
        s.kind = PT_SUB_ENTRY;
        s.entry[0] = e[0];
        s.entry[1] = m->keys_only ? 0 : e[1];
        return s;
    }
    s.kind = PT_SUB_NODE;
    s.node = pt_node_get_child(n, t);
    return s;
}

static bool
pt_combine_slot_eq(const pt_sub_t *x, const pt_sub_t *y)
{
    if (x->kind != y->kind) {
        return false;
    }
    if (x->kind == PT_SUB_NODE) {
        return x->node == y->node;
    }
    return x->kind == PT_SUB_NONE ||
           (x->entry[0] == y->entry[0] && x->entry[1] == y->entry[1]);
}

/* Is @p n an internal node at level 0 with prefix @p plen / @p prefix? */
static bool
pt_combine_root_shape(const velo_ptrie_node_t *n, unsigned plen,
                      uint64_t prefix)
{
    return n != NULL && pt_node_prefix_len(n) == plen &&
           pt_node_prefix(n) == prefix &&
           plen + pt_node_branch_levels(n) < MAX_LEVELS;
}

/*
 * A batch built on the root @p r (its new root *@p n; its descents took the
 * root branches @p read) lost its CAS to @p r2. When the three roots have
 * one shape and every branch the batch read is the same in @p r2 as in
 * @p r (the winner wrote other branches: copy-on-write makes an unchanged
 * branch the same word), the batch's decisions and its subtrees stand: *@p n
 * becomes a new root of @p r2's branches with the batch's in place of
 * them, and the displaced root @p r becomes @p r2. Returns 1 merged, 0 when
 * it cannot (the caller builds again), -1 on allocation failure.
 */
static int
pt_combine_merge(velo_ptrie_attempt_t *a, velo_ptrie_node_t *r,
                 velo_ptrie_node_t *r2, pt_bitmap_t read, velo_ptrie_node_t **n)
{
    const pt_model_t *m = &a->trie->model;
    velo_ptrie_node_t *nn = *n;
    if (r == NULL || nn == NULL || r == nn || !pt_attempt_fresh(a, nn)) {
        return 0;
    }
    unsigned plen = pt_node_prefix_len(r);
    uint64_t prefix = pt_node_prefix(r);
    if (!pt_combine_root_shape(r, plen, prefix) ||
        !pt_combine_root_shape(r2, plen, prefix) ||
        !pt_combine_root_shape(nn, plen, prefix)) {
        return 0;
    }
    unsigned idx[BRANCHES];
    pt_sub_t subs[BRANCHES];
    unsigned nb = 0;
    pt_bitmap_t any =
        pt_node_bitmap(r) | pt_node_bitmap(r2) | pt_node_bitmap(nn);
    for (unsigned t = 0; t < BRANCHES; t++) {
        if ((any & pt_branch_bit(t)) == 0) {
            continue;
        }
        pt_sub_t rs = pt_combine_slot(m, r, t);
        pt_sub_t ns = pt_combine_slot(m, nn, t);
        pt_sub_t ws = pt_combine_slot(m, r2, t);
        if ((read & pt_branch_bit(t)) != 0 && !pt_combine_slot_eq(&ws, &rs)) {
            return 0;
        }
        /* A branch the batch changed is one it read: every op's descent
         * started at a root of base's shape (else read is all ones). */
        pt_sub_t keep = pt_combine_slot_eq(&rs, &ns) ? ws : ns;
        if (keep.kind != PT_SUB_NONE) {
            idx[nb] = t;
            subs[nb++] = keep;
        }
    }
    if (nb < 2) {
        return 0;
    }
    if (!pt_chunk_reserve(&a->chunk)) {
        return -1;
    }
    velo_ptrie_node_t *merged =
        pt_node_create_n(&a->chunk, plen, prefix, nb, idx, subs);
    if (merged == NULL) {
        return -1;
    }
    uint64_t at = (uint64_t)(uintptr_t)merged;
    if (!pt_index_put(&a->fresh, at, at, a->chunk.len - 1)) {
        return -1;
    }
    /* The batch's own root is unpublished: back to the pool. */
    at = (uint64_t)(uintptr_t)nn;
    pt_chunk_release(&a->chunk, pt_index_get(&a->fresh, at, at) - 1);
    pt_block_t gone = pt_node_block(m, r, false);
    pt_block_t *displaced = a->displaced.items;
    for (uint32_t i = 0; i < a->displaced.len; i++) {
        if (displaced[i] == gone) {
            displaced[i] = pt_node_block(m, r2, false);
            *n = merged;
            return 1;
        }
    }
    assert(0 && "a batch that copied the root displaced it");
    return 0;
}
#endif

/*
 * Apply the taken batch as ONE commit: build it on the published root and
 * CAS it in; a lost CAS merges at the root (pt_combine_merge) or builds
 * again on the new root, and after PT_COMBINE_TRIES losses the batch is
 * built under the commit gate, where it cannot lose. Then retire what it
 * displaced into @p limbo once and hand each op its result. On allocation
 * failure nothing is published and every op of the batch fails.
 */
static void
pt_combine_batch(velo_ptrie_t *trie, pt_lane_t *lane, velo_qsbr_domain_t *limbo,
                 bool own_domain)
{
    velo_ptrie_attempt_t *a = lane->batch;
    uintptr_t base = atomic_load_explicit(&trie->root, memory_order_acquire);
    velo_ptrie_node_t *built = NULL;
    ptrdiff_t delta = 0;
    pt_bitmap_t read = 0;
    bool gated = false;
    unsigned tries = 0;
    bool build = true;
    pt_root_rec_t *rec = NULL; /* the record it publishes */
    bool wrote = false;
    for (;;) {
        if (!gated) {
            base = pt_wait_ungated(trie, base);
        }
        if (build && !pt_combine_build(trie, lane, pt_root_node(base), &built,
                                       &delta, &read)) {
            goto fail;
        }
        if (built == pt_root_node(base)) {
            /* Nothing to write: every op decided so on this root. */
            break;
        }
        if (velo_qsbr_over_high_water(limbo)) {
            (void)velo_qsbr_reclaim(limbo);
        }
        if (!pt_attempt_reserve_drops(a) ||
            !velo_qsbr_reserve(limbo, a->displaced.len + a->dropped.len + 1)) {
            goto fail;
        }
        if (rec == NULL) {
            rec = pt_root_rec_make(base, built, delta);
            if (rec == NULL) {
                goto fail;
            }
        } else {
            pt_root_rec_aim(rec, base, built, delta);
        }
        pt_attempt_hold(a, true);
        if (gated) {
            /* Only the gate's holder replaces a gated root. */
            atomic_store_explicit(&trie->root, (uintptr_t)rec,
                                  memory_order_release);
            wrote = true;
            break;
        }
        PT_COMBINE_BEFORE_CAS(trie);
        uintptr_t expected = base;
        if (atomic_compare_exchange_strong_explicit(
                &trie->root, &expected, (uintptr_t)rec, memory_order_acq_rel,
                memory_order_acquire)) {
            wrote = true;
            break;
        }
        pt_attempt_hold(a, false); /* never published */
        tl_pt_stats.lost_cas++;
        if (++tries >= PT_COMBINE_TRIES) {
            base = pt_gate_take(trie) | PT_GATE;
            tl_pt_stats.gate_takes++;
            gated = true;
            build = true;
            continue;
        }
        int merged = 0;
#if !PT_KB
        if (!pt_root_gated(expected)) {
            merged = pt_combine_merge(a, pt_root_node(base),
                                      pt_root_node(expected), read, &built);
        }
#endif
        if (merged < 0) {
            goto fail;
        }
        build = merged == 0;
        if (merged > 0) {
            tl_pt_stats.combine_merged++;
        } else {
            tl_pt_stats.combine_rebuilt++;
        }
        base = expected;
    }
    if (gated) {
        if (built == pt_root_node(base)) {
            atomic_store_explicit(&trie->root, base & ~PT_GATE,
                                  memory_order_release);
        }
        atomic_fetch_add_explicit(&trie->ticket_owner, 1, memory_order_release);
    }

    pt_stats_batch(lane->taken.len);
    const pt_model_t *m = &trie->model;
    if (m->holds_values) {
        /* Each POP the batch published hands its caller a reference. */
        const pt_taken_t *tk = lane->taken.items;
        for (uint32_t i = 0; i < lane->taken.len; i++) {
            if (tk[i].result == 1 && tk[i].pub->op.out_value) {
                m->value_ops.retain(m->ctx,
                                    (uintptr_t)*tk[i].pub->op.out_value);
            }
        }
    }
    pt_chunk_keep(&a->chunk);
    pt_index_clear(&a->fresh);
    const pt_block_t *displaced = a->displaced.items;
    for (uint32_t i = 0; i < a->displaced.len; i++) {
        /* Infallible: reserved above. */
        PT_ST_RETIRE(displaced[i]);
        velo_qsbr_retire(limbo, (void *)displaced[i], PT_RETIRE_DESTROY);
    }
    const pt_ref_t *dropped = a->dropped.items;
    pt_key_drop_t **drops = (pt_key_drop_t **)a->drops.items;
    for (uint32_t i = 0; i < a->dropped.len; i++) {
        pt_key_drop_t *drop = drops[--a->drops.len];
        drop->key = dropped[i].word;
        drop->value = dropped[i].value;
        velo_qsbr_retire(limbo, drop, pt_key_drop_run);
    }
    if (wrote) {
        pt_root_rec_retire(limbo, base);
    } else {
        pt_root_rec_free(rec);
    }
    size_t retired = a->displaced.len;
    if (!own_domain && retired > 0) {
        velo_ptrie_gc_wake();
    }
    pt_combine_finish(lane, false);
    if (!own_domain) {
        pt_reclaim_after_commit(limbo, retired);
    }
    return;

fail:
    pt_root_rec_free(rec);
    pt_chunk_reset(&a->chunk);
    pt_index_clear(&a->fresh);
    if (gated) {
        atomic_store_explicit(&trie->root, base & ~PT_GATE,
                              memory_order_release);
        atomic_fetch_add_explicit(&trie->ticket_owner, 1, memory_order_release);
    }
    pt_combine_finish(lane, true);
}

/* One TENURE as @p lane's combiner: up to PT_COMBINE_PASSES batches, each
 * everything published on the lane since the last; then the census. */
static void
pt_combine_run(velo_ptrie_t *trie, struct pt_combine *c, pt_lane_t *lane,
               velo_qsbr_domain_t *limbo, bool own_domain)
{
    tl_pt_stats.combine_holds++;
    if (lane->batch == NULL) {
        lane->batch = velo_ptrie_attempt_create(trie);
    }
    /* An update callback that writes a ptrie is refused, not deadlocked. A
     * bare-thread combiner already holds the trie (pt_commit_op). */
    const struct velo_ptrie *held = tl_pt_held;
    tl_pt_held = trie;
    unsigned pass = 0;
    unsigned ops = 0;
    unsigned from_die[PT_COMBINE_DOMAINS + 1];
    unsigned at_home = 0;
    unsigned home = 0;
    bool vote = (++tl_pt_tenures & (PT_COMBINE_VOTE_EVERY - 1)) == 0;
    if (vote) {
        memset(from_die, 0, sizeof(from_die));
        home = atomic_load_explicit(&c->home, memory_order_relaxed);
    }
    /* The combiner is a writer in flight for its whole tenure. */
    atomic_fetch_add_explicit(&lane->waiting, 1, memory_order_relaxed);
    while (pass < PT_COMBINE_PASSES && pt_combine_take(lane)) {
        pass++;
        unsigned n = lane->taken.len;
        ops += n;
        /* Read before the batch answers them: a publisher's record is
         * gone once its op is. */
        const pt_taken_t *taken = lane->taken.items;
        for (unsigned i = 0; vote && i < n; i++) {
            unsigned d = taken[i].pub->die;
            at_home += d == home;
            from_die[d < PT_COMBINE_DOMAINS ? d : PT_COMBINE_DOMAINS]++;
        }
        if (lane->batch == NULL) {
            pt_combine_finish(lane, true);
        } else {
            pt_combine_batch(trie, lane, limbo, own_domain);
        }
        atomic_fetch_sub_explicit(&lane->waiting, (int)n, memory_order_relaxed);
    }
    tl_pt_held = held;
    if (pass > tl_pt_stats.combine_max_tenure) {
        tl_pt_stats.combine_max_tenure = pass;
    }
    pt_combine_census(trie, c, ops, pass);
    if (vote) {
        pt_combine_home_vote(c, home, from_die, at_home, ops);
    }
    atomic_fetch_sub_explicit(&lane->waiting, 1, memory_order_relaxed);
}

/*
 * Publish the single op (@p key, @p op), whose descent is @p path, on its
 * lane and wait for its result: 1 written, 0 nothing to write, -1 failure;
 * -2 when it could not publish (the caller commits it alone). A waiter
 * that finds its lane without a combiner becomes it, at once on the lane's
 * own L3 domain, else after PT_COMBINE_FOREIGN_SPINS: its own op is in the
 * first batch it takes, since it pushed before it looked.
 */
static int
pt_combine_publish(velo_ptrie_t *trie, uint64_t key, const pt_op_t *op,
                   const pt_path_t *path, velo_qsbr_domain_t *limbo,
                   bool own_domain)
{
    struct pt_combine *c = pt_combine_of(trie);
    if (c == NULL) {
        return -2;
    }
    /* Every dense op reads the tail, and its batch never merges: one lane
     * keeps them in one batch instead of racing combiners. */
    pt_lane_t *lane =
        &c->lanes[op->derive != PT_DERIVE_NONE ? 0u : pt_combine_lane(path)];
    unsigned die = PT_COMBINE_DIE();
    bool home = die == atomic_load_explicit(&c->home, memory_order_relaxed);
    pt_pub_t pub;
    pub.key = key;
    pub.op = *op;
    pub.die = die;
    atomic_init(&pub.state, PT_PUB_WAITING);
    pt_combine_push(lane, &pub);
    tl_pt_stats.published++;
    bool served = true;
    bool napping = false;
    uint64_t since = 0;
    int state;
    for (unsigned spins = 0;
         (state = atomic_load_explicit(&pub.state, memory_order_acquire)) ==
         PT_PUB_WAITING;
         spins++) {
        /* The lane's flag is every waiter's: looked at every 16th spin,
         * so the combiner's own stores to the lane are not starved, and at
         * every look once the waiter naps between them. */
        if (((spins & 15) == 0 || napping) &&
            (home || spins >= PT_COMBINE_FOREIGN_SPINS) &&
            !atomic_load_explicit(&lane->combining, memory_order_relaxed) &&
            !atomic_exchange_explicit(&lane->combining, true,
                                      memory_order_acquire)) {
            served = false;
            pt_combine_run(trie, c, lane, limbo, own_domain);
            atomic_store_explicit(&lane->combining, false,
                                  memory_order_release);
            continue;
        }
        /* The waiter holds no node: reporting quiescence keeps the
         * combiners' grace periods short, so their blocks recycle warm. */
        if (napping || (spins & (PT_COMBINE_QUIESCE_EVERY - 1)) ==
                           PT_COMBINE_QUIESCE_EVERY - 1) {
            pt_attempt_quiesce();
        }
        if (spins >= PT_COMBINE_SPINS) {
            tl_pt_stats.combine_yields++;
            napping = pt_wait_step(&since, true);
        } else {
            velo_thread_spin_pause();
        }
    }
    if (served) {
        tl_pt_stats.combine_waits++;
    }
    return state - PT_PUB_DONE;
}
