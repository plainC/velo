/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/*
 * ptrie_commit.inc: THE SINGLE-OP COMMIT of ptrie.c (included once, by
 * ptrie.c): the commit gate's wait and its take (pt_gate_take), the limbo a
 * write retires into and the own-domain lock, the writer's own reclaim, the
 * thread's commit statistics (velo_ptrie_commit_stats), and pt_commit_op, the
 * descend / decide / build / CAS loop every insert, update and remove runs.
 *
 * Needs from the parent, before the include: <assert.h>, <stdatomic.h>,
 * <stdbool.h>, <string.h>, velo/core/thread.h, velo/qsbr.h,
 * velo/scheduler.h, velo/timer.h, velo/collections/ptrie_gc.h; ptrie_node.inc
 * (the chunk and block helpers, pt_key_drop_*); the bit and root-word helpers
 * (pt_msb64, pt_root_gated, pt_root_node) and the root record's
 * (pt_root_rec_make / _aim / _free / _retire); PT_GATE; the descent and the
 * build (pt_descend, pt_decide, pt_build and their types); tl_pt_held,
 * tl_pt_locked and tl_pt_stats.
 */

#ifndef VELO_PTRIE_C_COMMIT
#error "include only from ptrie.c"
#endif

/* Looks a waiter spins on while the gate is held before it yields. */
#define PT_GATE_SPINS 64u
/* How long a waiter (for the gate, a combiner or the own-domain lock) yields
 * before it naps between looks: longer than a queue of long-body holds takes
 * on a busy box, far shorter than the multi-second waits of a holder starved
 * by yielding waiters. */
#define PT_WAIT_NAP_AFTER_NS 2000000u

/* One look of a wait past its spins: yield, or nap once @p may_nap and the
 * wait has yielded for PT_WAIT_NAP_AFTER_NS (*@p since: its first yield's
 * time, 0 before it). True when it napped. Counted in time, not looks: a
 * yield costs a microsecond on an idle box and a whole slice on a crowded
 * one. */
static bool
pt_wait_step(uint64_t *since, bool may_nap)
{
    uint64_t now = velo_clock_host_ns();
    if (*since == 0) {
        *since = now;
    }
    if (may_nap && now - *since >= PT_WAIT_NAP_AFTER_NS) {
        velo_thread_wait_nap();
        return true;
    }
    velo_thread_yield();
    return false;
}

/* The root word once it is ungated. A waiter spins briefly, then yields its
 * OS thread, then naps (pt_wait_step; never a velo yield: nothing a
 * commit does is a resume point), so a holder whose thread was descheduled
 * gets a core back. */
static uintptr_t
pt_wait_ungated(velo_ptrie_t *trie, uintptr_t word)
{
    if (pt_root_gated(word)) {
        tl_pt_stats.gate_waits++;
    }
    uint64_t since = 0;
    for (unsigned spins = 0; pt_root_gated(word); spins++) {
        if (spins >= PT_GATE_SPINS) {
            (void)pt_wait_step(&since, true);
        }
        word = atomic_load_explicit(&trie->root, memory_order_acquire);
    }
    return word;
}

/* Report the calling scheduler quiescent: the attempt holds no node. */
static void
pt_attempt_quiesce(void)
{
    velo_scheduler_t *self = velo_scheduler_self_owned();
    if (self) {
        velo_qsbr_quiescent((unsigned)self->header.task_id);
    }
}

/* Take @p trie's commit gate, in ticket order: the root word it gated, as
 * it was (ungated). The waiter holds no node, so it reports quiescence while
 * it waits: a long wait stalls no one's reclaim. The waiter whose ticket is
 * next never naps: the handoff stays a yield away, and one waiter yielding
 * cannot starve the holder the way a crowd of them can. */
static uintptr_t
pt_gate_take(velo_ptrie_t *trie)
{
    uint64_t ticket =
        atomic_fetch_add_explicit(&trie->ticket_next, 1, memory_order_relaxed);
    uint64_t owner;
    uint64_t since = 0;
    for (unsigned spins = 0;
         (owner = atomic_load_explicit(&trie->ticket_owner,
                                       memory_order_acquire)) != ticket;
         spins++) {
        if (spins >= PT_GATE_SPINS) {
            pt_attempt_quiesce();
            (void)pt_wait_step(&since, ticket - owner != 1);
        }
    }
    uintptr_t word = atomic_load_explicit(&trie->root, memory_order_acquire);
    for (;;) {
        word = pt_wait_ungated(trie, word);
        if (atomic_compare_exchange_weak_explicit(
                &trie->root, &word, word | PT_GATE, memory_order_acq_rel,
                memory_order_acquire)) {
            return word;
        }
    }
}

/* The trie's own domain is created, and a racing writer's spare destroyed,
 * through these seams (a test fails the one and counts the other). */
#ifndef PT_DOMAIN_CREATE
#define PT_DOMAIN_CREATE velo_qsbr_domain_create
#endif
#ifndef PT_DOMAIN_DESTROY
#define PT_DOMAIN_DESTROY velo_qsbr_domain_destroy
#endif

/* The limbo a write on this thread retires into: the owned scheduler's, else
 * the trie's own domain (*@p own_domain is set), shared by every writer
 * without one and created by the first. NULL when that creation fails, which
 * fails the write (velo_qsbr_reserve refuses a NULL domain); the next such
 * write tries again. */
static velo_qsbr_domain_t *
pt_limbo(velo_ptrie_t *trie, bool *own_domain)
{
    velo_qsbr_domain_t *limbo = velo_scheduler_gc_domain();
    *own_domain = (limbo == NULL);
    if (limbo != NULL) {
        return limbo;
    }
    velo_qsbr_domain_t *own =
        atomic_load_explicit(&trie->domain, memory_order_acquire);
    if (own != NULL) {
        return own;
    }
    velo_qsbr_domain_t *fresh = PT_DOMAIN_CREATE();
    if (fresh == NULL) {
        return NULL;
    }
    /* A writer that loses the race drops its domain and takes the winner's. */
    if (!atomic_compare_exchange_strong_explicit(&trie->domain, &own, fresh,
                                                 memory_order_acq_rel,
                                                 memory_order_acquire)) {
        PT_DOMAIN_DESTROY(fresh);
        return own;
    }
    return fresh;
}

/* Spins on the domain lock before an OS yield (then pt_wait_step). */
#define PT_LOCK_SPINS 64u

/* The trie's own-domain lock. A writer without an owned scheduler holds it
 * for its WHOLE write, from reading the root to retiring what it displaced:
 * such a writer is no QSBR participant, so only the lock keeps another such
 * writer, or velo_ptrie_reclaim, from freeing a node it is still reading. */
static void
pt_domain_lock(velo_ptrie_t *trie)
{
    uint64_t since = 0;
    for (unsigned spins = 0; atomic_flag_test_and_set_explicit(
             &trie->domain_lock, memory_order_acquire);
         spins++) {
        if (spins >= PT_LOCK_SPINS) {
            (void)pt_wait_step(&since, true);
        }
    }
}

/* The lock if it is free, without waiting: true when taken. */
static bool
pt_domain_trylock(velo_ptrie_t *trie)
{
    return !atomic_flag_test_and_set_explicit(&trie->domain_lock,
                                              memory_order_acquire);
}

static void
pt_domain_unlock(velo_ptrie_t *trie)
{
    atomic_flag_clear_explicit(&trie->domain_lock, memory_order_release);
}

/* This thread's retires since its last own reclaim. */
static VELO_THREAD_LOCAL size_t tl_pt_retired;

/* The writer's own reclaim of its owned scheduler's limbo, once per
 * VELO_QSBR_RECLAIM_BATCH retires and never more often (a limbo another
 * participant holds past the mark would free nothing): it reports the
 * scheduler quiescent and frees up to two batches (more than a run of
 * single-op commits retires between two calls), so a lone writer's limbo
 * cannot creep. Legal after a commit, which leaves the writer holding no
 * node (reads copy out, the commit is published); without the report a loop
 * that never yields would hold back every grace period, its own limbo's
 * included. */
static void
pt_reclaim_after_commit(velo_qsbr_domain_t *limbo, size_t retired)
{
    tl_pt_retired += retired;
    if (tl_pt_retired < VELO_QSBR_RECLAIM_BATCH) {
        return;
    }
    tl_pt_retired = 0;
    velo_scheduler_t *self = velo_scheduler_self_owned();
    if (self != NULL) {
        (void)velo_qsbr_reclaim_quiescent(limbo, (unsigned)self->header.task_id,
                                          2 * (size_t)VELO_QSBR_RECLAIM_BATCH);
    }
}

/* A published commit that lost @p retries CASes first. */
static inline void
pt_stats_commit(unsigned retries)
{
    if (retries == 0) {
        tl_pt_stats.retries[0]++;
        return;
    }
    unsigned bucket = retries < 4 ? retries : 2u + pt_msb64((uint64_t)retries);
    if (bucket >= VELO_PTRIE_RETRY_BUCKETS) {
        bucket = VELO_PTRIE_RETRY_BUCKETS - 1;
    }
    tl_pt_stats.retries[bucket]++;
    if (retries > tl_pt_stats.max_retries) {
        tl_pt_stats.max_retries = retries;
    }
}

/* A retry built @p chunk's entries from @p from on: the work a lost CAS
 * cost. */
static void
pt_stats_retry_built(const pt_chunk_t *chunk, unsigned from)
{
    for (unsigned i = from; i < chunk->len; i++) {
        if (chunk->blocks[i] != 0) {
            tl_pt_stats.retry_blocks++;
            tl_pt_stats.retry_bytes += pt_block_bytes(chunk->blocks[i]);
        }
    }
}

void
velo_ptrie_commit_stats(velo_ptrie_commit_stats_t *out)
{
    if (!out) {
        return;
    }
    *out = tl_pt_stats;
    out->commits = 0;
    for (unsigned i = 0; i < VELO_PTRIE_RETRY_BUCKETS; i++) {
        out->commits += out->retries[i];
    }
}

void
velo_ptrie_commit_stats_reset(void)
{
    memset(&tl_pt_stats, 0, sizeof(tl_pt_stats));
}

#if PT_CAS_REBASE
/*
 * A lost single op's REBASE onto the winner's root @p root: descend it along
 * the op's key into *@p path, which held the lost build's path. A node the
 * new path shares with the lost one heads a subtree the winner left alone
 * (copy-on-write: a changed subtree is a new node), so the lost build below
 * it holds as it is: at the first shared node the build's record @p levels
 * splices that part in, and only the steps above it are copied again, from
 * the new path; the rest of the lost build becomes the chunk's spares.
 * Nothing reported quiescence since the lost path was read, so none of its
 * nodes was freed and reused: an equal pointer is the same node.
 * Returns 1 rebased (*@p out the new build), 0 when the paths share no node
 * (the caller decides and builds afresh on *@p path), -1 on allocation
 * failure.
 */
static int
pt_rebase(pt_chunk_t *chunk, pt_path_t *path, pt_build_t *out,
          velo_ptrie_node_t *root, uint64_t key)
{
    pt_path_t next;
    pt_descend_at(chunk->model, root, key, path->path, &next);
    unsigned j = 0;
    unsigned k = 0;
    for (; k < next.depth; k++) {
        while (j < path->depth && path->steps[j].bit < next.steps[k].bit) {
            j++;
        }
        if (j < path->depth && path->steps[j].bit == next.steps[k].bit &&
            path->steps[j].node == next.steps[k].node) {
            break;
        }
    }
    if (k == next.depth) {
        *path = next;
        return 0;
    }
    pt_level_t *levels = out->levels;
    /* The same node, so the same descent below it. */
    assert(next.depth - k == path->depth - j && next.end == path->end);
    /* j < path->depth (the loop broke there), and the build that recorded
     * the lost path filled levels[0 .. depth). */
    // NOLINTNEXTLINE(clang-analyzer-core.uninitialized.Assign)
    unsigned mark = levels[j].chunk_len;
    pt_chunk_spare(chunk, mark);
    out->ndisplaced = levels[j].ndisplaced;
    memmove(&levels[k], &levels[j], (path->depth - j) * sizeof(*levels));
    *path = next;
    bool ok = pt_build_up(chunk, path, k, levels[k].sub, out, NULL);
    pt_chunk_spare_drop(chunk);
    if (!ok) {
        return -1;
    }
    tl_pt_stats.rebased++;
    pt_stats_retry_built(chunk, mark);
    return 1;
}
#endif

/* A test's seam between a single op's build and its publish: a unity
 * include defines it to publish a rival write there (through
 * pt_commit_op_locked, the lock already held), so the CAS loses. */
#ifndef PT_BEFORE_PUBLISH
#define PT_BEFORE_PUBLISH(trie, limbo, own_domain) ((void)0)
#endif
/* A test seam run right after a single op's root CAS succeeds. */
#ifndef PT_AFTER_PUBLISH
#define PT_AFTER_PUBLISH(trie, limbo, own_domain) ((void)0)
#endif

/*
 * THE single-op commit: descend the published root, decide, rebuild, and
 * CAS the root. A lost CAS REBASES (pt_rebase): when the new root's path
 * shares a node with the lost one, the key's subtree is unchanged, so the
 * decision and the build below that node stand and only the nodes above it
 * are copied again; otherwise the op is decided again (an update's callback
 * re-reads the key) and built afresh on the lost build's spare blocks. A writer
 * on a scheduler it owns is an online QSBR participant that reports no
 * quiescence until its commit is published, which keeps every node it reads
 * alive across a rebase; a writer without one holds the trie's domain lock
 * throughout instead. Returns 1 written, 0 nothing to write, -1 allocation
 * failure.
 */
static int
pt_commit_op_locked(velo_ptrie_t *trie, uint64_t key, const pt_op_t *op,
                    velo_qsbr_domain_t *limbo, bool own_domain)
{
    const pt_model_t *m = &trie->model;
    pt_chunk_t chunk;
    pt_chunk_init(&chunk, m);
    pt_path_t path;
    path.value =
        0; /* every commit descends first; the analyzer cannot see it */
    pt_build_t build;
#if PT_CAS_REBASE
    pt_level_t levels[MAX_LEVELS];
    build.levels = levels;
#else
    build.levels = NULL;
#endif
    pt_write_kind_t kind = PT_WRITE_NONE; /* decided, kept by a rebase */
    word_t value = 0;
    pt_key_drop_t *drop = NULL;  /* the removed key word's release, kept
                                  * across rebases */
    pt_key_drop_t *vdrop = NULL; /* the displaced value word's, likewise */
    bool drop_key = false;       /* the final build removes a key word */
    bool drop_value = false;     /* ... or displaces a held value word */
    unsigned retries = 0;        /* CASes lost so far */
    pt_root_rec_t *rec = NULL;   /* the record it publishes, kept likewise */
    uintptr_t root = atomic_load_explicit(&trie->root, memory_order_acquire);
    for (;;) {
        root = pt_wait_ungated(trie, root);
        int rebased = 0;
        if (op->derive != PT_DERIVE_NONE &&
            !pt_derive_key(m, op, pt_root_node(root), &key)) {
            pt_chunk_reset(&chunk);
            pt_key_drop_free(drop);
            pt_key_drop_free(vdrop);
            pt_root_rec_free(rec);
            return 0;
        }
#if PT_CAS_REBASE
        if (retries > 0 && op->derive == PT_DERIVE_NONE) {
            rebased = pt_rebase(&chunk, &path, &build, pt_root_node(root), key);
            if (rebased < 0) {
                goto fail;
            }
        } else {
            pt_descend(m, pt_root_node(root), key, &path);
        }
#else
        pt_descend(m, pt_root_node(root), key, &path);
#endif
#if PT_COMBINE
        /* Contended (the trie combines, or the op lost PT_COMBINE_AFTER
         * CASes): publish to the key's lane instead of retrying alone. */
        if (pt_combine_wanted(trie, retries)) {
            pt_chunk_reset(&chunk);
            int rc =
                pt_combine_publish(trie, key, op, &path, limbo, own_domain);
            if (rc != -2) {
                pt_key_drop_free(drop);
                pt_key_drop_free(vdrop);
                pt_root_rec_free(rec);
                if (rc == 1) {
                    pt_stats_commit(retries);
                }
                return rc;
            }
            rebased = 0;
        }
#endif
        if (rebased == 0) {
            /* Decided and built afresh, on the lost build's spares. */
            if (retries > 0) {
                pt_chunk_spare(&chunk, 0);
            }
            kind = pt_decide(m, op, &path, &value);
            if (kind == PT_WRITE_NONE) {
                pt_chunk_reset(&chunk);
                pt_key_drop_free(drop);
                pt_key_drop_free(vdrop);
                pt_root_rec_free(rec);
                return 0;
            }
            bool built =
                pt_build(&chunk, &path, key, kind, value, &build, NULL);
            if (retries > 0) {
                pt_chunk_spare_drop(&chunk);
            }
            if (!built) {
                goto fail;
            }
            if (retries > 0) {
                tl_pt_stats.rebuilt++;
                pt_stats_retry_built(&chunk, 0);
            }
        }
        PT_BEFORE_PUBLISH(trie, limbo, own_domain);
        drop_key = build.removed && m->ops.release;
        if (drop_key && !drop) {
            drop = pt_key_drop_alloc(m);
            if (!drop) {
                goto fail;
            }
        }
        /* A replaced or removed value is still read by a concurrent
         * reader's copy-out: released after a grace, as a key is. */
        drop_value = m->holds_values && path.end == PT_END_PRESENT;
        if (drop_value && !vdrop) {
            vdrop = pt_key_drop_alloc(m);
            if (!vdrop) {
                goto fail;
            }
        }
        /* Writer backpressure: past the high-water mark a commit first frees
         * a bounded batch itself, so a writer cannot outrun reclamation. A
         * plain reclaim reports no quiescence (the writer holds its path);
         * pt_reclaim_after_commit, past the publish, does. Then reserve, so
         * retiring after the publish cannot fail. */
        if (velo_qsbr_over_high_water(limbo)) {
            (void)velo_qsbr_reclaim(limbo);
        }
        if (!velo_qsbr_reserve(limbo, build.ndisplaced + (drop_key ? 1 : 0) +
                                          (drop_value ? 1 : 0) + 1)) {
            goto fail;
        }
        ptrdiff_t delta = build.added ? 1 : kind == PT_WRITE_REMOVE ? -1 : 0;
        if (rec == NULL) {
            rec = pt_root_rec_make(root, build.root, delta);
            if (rec == NULL) {
                goto fail;
            }
        } else {
            pt_root_rec_aim(rec, root, build.root, delta);
        }
        /* The trie's own reference to a key it newly stores is taken before
         * the publish, so a remove racing in after it can never drop the
         * caller's; so is its reference to the value it stores. */
        bool hold_key = build.added && m->ops.retain;
        if (hold_key) {
            m->ops.retain(m->ctx, key);
        }
        bool hold_value = m->holds_values && kind == PT_WRITE_STORE;
        if (hold_value) {
            m->value_ops.retain(m->ctx, (uintptr_t)value);
        }
        uintptr_t expected = root;
        if (atomic_compare_exchange_strong_explicit(
                &trie->root, &expected, (uintptr_t)rec, memory_order_acq_rel,
                memory_order_acquire)) {
            break;
        }
        root = expected;
        /* Rebase on the root the failed CAS loaded; the key was never
         * published under that reference. */
        if (hold_key) {
            m->ops.release(m->ctx, key);
        }
        if (hold_value) {
            m->value_ops.release(m->ctx, (uintptr_t)value);
        }
        tl_pt_stats.lost_cas++;
        retries++;
#if !PT_CAS_REBASE
        pt_chunk_reset(&chunk);
#endif
    }

    PT_AFTER_PUBLISH(trie, limbo, own_domain);
    pt_stats_commit(retries);
#if PT_COMBINE
    pt_combine_sense(trie, retries);
#endif
    if (op->out_key) {
        *op->out_key = key;
    }
    if (op->out_value) {
        /* A POP hands the caller its own reference before the trie's
         * goes after the grace. */
        *op->out_value = path.value;
        if (m->holds_values) {
            m->value_ops.retain(m->ctx, (uintptr_t)path.value);
        }
    }
    pt_chunk_keep(&chunk);
    for (unsigned i = 0; i < build.ndisplaced; i++) {
        /* Infallible: reserved above. */
        PT_ST_RETIRE(build.displaced[i]);
        velo_qsbr_retire(limbo, (void *)build.displaced[i], PT_RETIRE_DESTROY);
    }
    if (drop_key) {
        /* A reader may still compare against it: dropped after a grace. */
        assert(drop != NULL);
        drop->key = build.removed_key;
        velo_qsbr_retire(limbo, drop, pt_key_drop_run);
    } else {
        pt_key_drop_free(drop);
    }
    if (drop_value) {
        assert(vdrop != NULL);
        vdrop->key = (uint64_t)path.value;
        vdrop->value = true;
        velo_qsbr_retire(limbo, vdrop, pt_key_drop_run);
    } else {
        pt_key_drop_free(vdrop);
    }
    if (!own_domain && build.ndisplaced > 0) {
        velo_ptrie_gc_wake();
    }
    pt_root_rec_retire(limbo, root);
    if (!own_domain) {
        pt_reclaim_after_commit(limbo, build.ndisplaced);
    }
    return 1;

fail:
    pt_chunk_reset(&chunk);
    pt_key_drop_free(drop);
    pt_key_drop_free(vdrop);
    pt_root_rec_free(rec);
    return -1;
}

static int
pt_commit_op(velo_ptrie_t *trie, uint64_t key, const pt_op_t *op)
{
    if (tl_pt_held != NULL) {
        return -1;
    }
    bool own_domain;
    velo_qsbr_domain_t *limbo = pt_limbo(trie, &own_domain);
    if (!own_domain) {
        return pt_commit_op_locked(trie, key, op, limbo, false);
    }
    pt_domain_lock(trie);
    /* Held, so an update callback's write is refused and its reclaim or
     * pending never waits for a lock (pt_call_lock): of this trie they
     * answer 0, as the lock is taken. Not tl_pt_locked: an update callback
     * has no side effect (velo_ptrie_update_fn), so its reclaim must not
     * free or trim the limbo of the write that runs it. */
    tl_pt_held = trie;
    int rc = pt_commit_op_locked(trie, key, op, limbo, true);
    tl_pt_held = NULL;
    pt_domain_unlock(trie);
    return rc;
}
