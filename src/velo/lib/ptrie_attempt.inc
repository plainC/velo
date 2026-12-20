/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/*
 * ptrie_attempt.inc: THE ATTEMPT API of ptrie.c (included once, by ptrie.c,
 * after the single-op commit): the attempt's create, begin, abort and destroy,
 * its reads and buffered writes, and velo_ptrie_attempt_commit with the build
 * it validates and publishes.
 *
 * Needs from the parent, before the include: everything ptrie_commit.inc
 * needs plus <stdlib.h>, ptrie_commit.inc itself (the gate, limbo and
 * own-domain lock), and the attempt's struct definition with pt_vec_t,
 * pt_index_t, pt_chunk_t and their helpers. pt_bulk_build is declared here
 * and defined by the parent after the include.
 */

#ifndef VELO_PTRIE_C_ATTEMPT
#error "include only from ptrie.c"
#endif

velo_ptrie_attempt_t *
velo_ptrie_attempt_create(velo_ptrie_t *trie)
{
    if (!trie) {
        return NULL;
    }
    velo_ptrie_attempt_t *a = calloc(1, sizeof(*a));
    if (!a) {
        return NULL;
    }
    a->trie = trie;
    a->read_index.model = &trie->model;
    a->write_index.model = &trie->model;
    pt_chunk_init(&a->chunk, &trie->model);
    return a;
}

/* Give the gate back (the root is already ungated): the next ticket may
 * take it. */
static void
pt_gate_release(velo_ptrie_attempt_t *a)
{
    assert(a->gated);
    a->gated = false;
    if (!a->locked) {
        tl_pt_held = NULL;
    }
    atomic_fetch_add_explicit(&a->trie->ticket_owner, 1, memory_order_release);
}

/* Give the own-domain lock back (the attempt read under it). */
static void
pt_attempt_unlock(velo_ptrie_attempt_t *a)
{
    if (a->locked) {
        a->locked = false;
        tl_pt_locked = NULL;
        pt_domain_unlock(a->trie);
        if (!a->gated) {
            tl_pt_held = NULL;
        }
    }
}

static void
pt_attempt_clear(velo_ptrie_attempt_t *a)
{
    a->reads.len = 0;
    pt_index_clear(&a->read_index);
    a->writes.len = 0;
    pt_index_clear(&a->write_index);
    a->appends.len = 0;
    pt_chunk_reset(&a->chunk);
    pt_index_clear(&a->fresh);
    a->displaced.len = 0;
    a->held.len = 0;
    a->dropped.len = 0;
}

void
velo_ptrie_attempt_abort(velo_ptrie_attempt_t *a)
{
    if (!a) {
        return;
    }
    if (a->gated) {
        /* Only the holder changes a gated root, so this CAS cannot lose. */
        uintptr_t gated = a->snapshot | PT_GATE;
        bool ok = atomic_compare_exchange_strong_explicit(
            &a->trie->root, &gated, a->snapshot, memory_order_release,
            memory_order_relaxed);
        assert(ok);
        (void)ok;
        pt_gate_release(a);
    }
    pt_attempt_clear(a);
    pt_attempt_unlock(a);
    a->open = false;
}

void
velo_ptrie_attempt_destroy(velo_ptrie_attempt_t *a)
{
    if (!a) {
        return;
    }
    velo_ptrie_attempt_abort(a);
    pt_chunk_fini(&a->chunk);
    free(a->reads.items);
    pt_index_fini(&a->read_index);
    free(a->writes.items);
    pt_index_fini(&a->write_index);
    free(a->appends.items);
    pt_index_fini(&a->fresh);
    free(a->displaced.items);
    free(a->held.items);
    free(a->dropped.items);
    pt_key_drop_t **drops = (pt_key_drop_t **)a->drops.items;
    for (uint32_t i = 0; i < a->drops.len; i++) {
        pt_key_drop_free(drops[i]);
    }
    free(a->drops.items);
    free(a);
}

int
velo_ptrie_attempt_begin(velo_ptrie_attempt_t *a)
{
    if (!a || a->open || tl_pt_held != NULL) {
        return -1;
    }
    velo_ptrie_t *trie = a->trie;
    pt_attempt_clear(a);
    a->open = true;
    /* Without an owned scheduler the attempt is no QSBR participant: it
     * holds the trie's own-domain lock from here to its commit or abort, so
     * nothing it reads is freed under it (see pt_domain_lock). */
    a->limbo = pt_limbo(trie, &a->own_domain);
    if (a->own_domain) {
        pt_domain_lock(trie);
        a->locked = true;
        tl_pt_held = trie;
        tl_pt_locked = trie;
    }
    if (!a->eligible) {
        a->snapshot =
            atomic_load_explicit(&trie->root, memory_order_acquire) & ~PT_GATE;
        return 0;
    }

    a->snapshot = pt_gate_take(trie);
    a->gated = true;
    tl_pt_stats.gate_takes++;
    tl_pt_held = trie;
    return 0;
}

/* The key's state as the attempt sees it: its own write, else the
 * snapshot's, recorded in the read set (absent included). Returns -1 on
 * allocation failure, else 1 present (*@p value) or 0 absent. */
static int
pt_attempt_read(velo_ptrie_attempt_t *a, uint64_t key, uint64_t kpath,
                word_t *value)
{
    uint32_t w = pt_index_get(&a->write_index, key, kpath);
    if (w != 0) {
        /* Its own write: it cannot be stale, so it is not a read. */
        assert(a->writes.items != NULL && w <= a->writes.len);
        const pt_write_t *write = (const pt_write_t *)a->writes.items + (w - 1);
        if (write->kind == PT_WRITE_REMOVE) {
            return 0;
        }
        *value = write->value;
        return 1;
    }
    uint32_t r = pt_index_get(&a->read_index, key, kpath);
    if (r != 0) {
        assert(a->reads.items != NULL && r <= a->reads.len);
        const pt_read_t *read = (const pt_read_t *)a->reads.items + (r - 1);
        *value = read->value;
        return read->present ? 1 : 0;
    }
    pt_path_t path;
    pt_descend_at(&a->trie->model, pt_root_node(a->snapshot), key, kpath,
                  &path);
    pt_read_t *read = pt_vec_push(&a->reads, sizeof(pt_read_t));
    if (!read) {
        return -1;
    }
    read->key = key;
    read->path = kpath;
    read->present = (path.end == PT_END_PRESENT);
    read->value = read->present ? path.value : 0;
    if (!pt_index_put(&a->read_index, key, kpath, a->reads.len - 1)) {
        a->reads.len--;
        return -1;
    }
    *value = read->value;
    return read->present ? 1 : 0;
}

uintptr_t
velo_ptrie_attempt_find(velo_ptrie_attempt_t *a, uint64_t key,
                        uintptr_t not_found)
{
    if (!a || !a->open) {
        return not_found;
    }
    word_t value = 0;
    uint64_t kpath = pt_model_path(&a->trie->model, key);
    return pt_attempt_read(a, key, kpath, &value) == 1 ? (uintptr_t)value
                                                       : not_found;
}

int
velo_ptrie_attempt_lookup(velo_ptrie_attempt_t *a, uint64_t key, uintptr_t *out)
{
    if (!a || !a->open || !out) {
        return -1;
    }
    word_t value = 0;
    int present =
        pt_attempt_read(a, key, pt_model_path(&a->trie->model, key), &value);
    if (present == 1) {
        *out = (uintptr_t)value;
    }
    return present;
}

/* Buffer the key's final state; false on allocation failure. */
static bool
pt_attempt_write(velo_ptrie_attempt_t *a, uint64_t key, uint64_t kpath,
                 pt_write_kind_t kind, word_t value)
{
    uint32_t w = pt_index_get(&a->write_index, key, kpath);
    pt_write_t *write;
    if (w != 0) {
        assert(a->writes.items != NULL && w <= a->writes.len);
        write = (pt_write_t *)a->writes.items + (w - 1);
    } else {
        write = pt_vec_push(&a->writes, sizeof(pt_write_t));
        if (!write) {
            return false;
        }
        if (!pt_index_put(&a->write_index, key, kpath, a->writes.len - 1)) {
            a->writes.len--;
            return false;
        }
        write->key = key;
        write->path = kpath;
    }
    write->kind = kind;
    write->value = value;
    return true;
}

int
velo_ptrie_attempt_insert(velo_ptrie_attempt_t *a, uint64_t key,
                          uintptr_t value)
{
    if (!a || !a->open) {
        return -1;
    }
    return pt_attempt_write(a, key, pt_model_path(&a->trie->model, key),
                            PT_WRITE_STORE,
                            pt_chunk_value(&a->chunk, (word_t)value))
               ? 0
               : -1;
}

int
velo_ptrie_attempt_append(velo_ptrie_attempt_t *a, uintptr_t value)
{
    if (!a || !a->open || a->trie->model.keyed || PT_KB || a->bulk) {
        return -1;
    }
    word_t *slot = pt_vec_push(&a->appends, sizeof(word_t));
    if (!slot) {
        return -1;
    }
    *slot = pt_chunk_value(&a->chunk, (word_t)value);
    return 0;
}

int
velo_ptrie_attempt_remove(velo_ptrie_attempt_t *a, uint64_t key)
{
    if (!a || !a->open) {
        return -1;
    }
    word_t value = 0;
    uint64_t kpath = pt_model_path(&a->trie->model, key);
    int present = pt_attempt_read(a, key, kpath, &value);
    if (present != 1) {
        return present;
    }
    return pt_attempt_write(a, key, kpath, PT_WRITE_REMOVE, 0) ? 1 : -1;
}

int
velo_ptrie_attempt_discard(velo_ptrie_attempt_t *a, uint64_t key)
{
    if (!a || !a->open) {
        return -1;
    }
    return pt_attempt_write(a, key, pt_model_path(&a->trie->model, key),
                            PT_WRITE_REMOVE, 0)
               ? 0
               : -1;
}

/* Does every read still hold in the root @p root? A present read must find
 * the same value word, an absent one must still be absent (a key inserted
 * since is a phantom). Comparing words is sound only because the attempt has
 * reported no quiescence since its snapshot, so no node, value or stored
 * key word it read can have been freed and reused. */
static bool
pt_attempt_valid(const velo_ptrie_attempt_t *a, velo_ptrie_node_t *root)
{
    const pt_read_t *reads = a->reads.items;
    for (uint32_t i = 0; i < a->reads.len; i++) {
        pt_path_t path;
        pt_descend_at(&a->trie->model, root, reads[i].key, reads[i].path,
                      &path);
        bool present = (path.end == PT_END_PRESENT);
        if (present != reads[i].present ||
            (present && path.value != reads[i].value)) {
            return false;
        }
    }
    return true;
}

/* Append @p word (a value word when @p value) to @p refs; false on
 * allocation failure. */
static bool
pt_attempt_ref(pt_vec_t *refs, uint64_t word, bool value)
{
    pt_ref_t *ref = pt_vec_push(refs, sizeof(pt_ref_t));
    if (!ref) {
        return false;
    }
    ref->word = word;
    ref->value = value;
    return true;
}

/* @p node is a live block the attempt's current commit build created, so
 * still unpublished: its fresh-address index names a chunk entry still
 * holding that address. */
static bool
pt_attempt_fresh(const velo_ptrie_attempt_t *a, const velo_ptrie_node_t *node)
{
    uint64_t at = (uint64_t)(uintptr_t)node;
    uint32_t entry = pt_index_get(&a->fresh, at, at);
    return entry != 0 && pt_chunk_addr(&a->chunk, entry - 1) == node;
}

/* One write of a multi-write build, decided against @p path (descended on
 * the build's current root *@p root, which becomes the new one): built
 * TRANSIENT, the published blocks it displaces and the key and value words
 * it stores or drops recorded, *@p delta adjusted. False on allocation
 * failure. */
static bool
pt_attempt_build_write(velo_ptrie_attempt_t *a, const pt_path_t *path,
                       uint64_t key, pt_write_kind_t kind, word_t value,
                       velo_ptrie_node_t **root, ptrdiff_t *delta)
{
    const pt_model_t *m = &a->trie->model;
    bool present = (path->end == PT_END_PRESENT);
    if (!pt_chunk_reserve(&a->chunk)) {
        return false;
    }
    unsigned mark = a->chunk.len;
    pt_build_t build;
    build.levels = NULL;
    if (!pt_build(&a->chunk, path, key, kind, value, &build, a)) {
        return false;
    }
    /* Upserted by address: a node released earlier in this build may
     * have handed its block to one of these. */
    for (unsigned n = mark; n < a->chunk.len; n++) {
        uint64_t at = (uint64_t)(uintptr_t)pt_chunk_addr(&a->chunk, n);
        if (!pt_index_put(&a->fresh, at, at, n)) {
            return false;
        }
    }
    for (unsigned d = 0; d < build.ndisplaced; d++) {
        uint64_t at = (uint64_t)(uintptr_t)pt_block_addr(build.displaced[d]);
        uint32_t entry = pt_index_get(&a->fresh, at, at);
        if (entry != 0) {
            pt_chunk_release(&a->chunk, entry - 1);
            continue;
        }
        pt_block_t *slot =
            (pt_block_t *)pt_vec_push(&a->displaced, sizeof(pt_block_t));
        if (!slot) {
            return false;
        }
        *slot = build.displaced[d];
    }
    if ((build.added && m->ops.retain &&
         !pt_attempt_ref(&a->held, key, false)) ||
        (build.removed && m->ops.release &&
         !pt_attempt_ref(&a->dropped, build.removed_key, false)) ||
        (m->holds_values && kind == PT_WRITE_STORE &&
         !pt_attempt_ref(&a->held, (uint64_t)value, true)) ||
        (m->holds_values && present &&
         !pt_attempt_ref(&a->dropped, (uint64_t)path->value, true))) {
        return false;
    }
    *delta += kind == PT_WRITE_REMOVE ? -1 : (present ? 0 : 1);
    *root = build.root;
    return true;
}

/* Build every buffered write on @p root in the chunk: *@p out is the new
 * root and *@p delta the change in the key count. A node an earlier write
 * built and a later one displaced is released at once; only published nodes
 * are listed as displaced. False on allocation failure. */
static bool
pt_attempt_build(velo_ptrie_attempt_t *a, velo_ptrie_node_t *root,
                 velo_ptrie_node_t **out, ptrdiff_t *delta)
{
    pt_chunk_reset(&a->chunk);
    pt_index_clear(&a->fresh);
    a->displaced.len = 0;
    a->held.len = 0;
    a->dropped.len = 0;
    *delta = 0;

    const pt_write_t *writes = a->writes.items;
    for (uint32_t i = 0; i < a->writes.len; i++) {
        pt_path_t path;
        pt_descend_at(&a->trie->model, root, writes[i].key, writes[i].path,
                      &path);
        bool present = (path.end == PT_END_PRESENT);
        pt_write_kind_t kind = writes[i].kind;
        if (kind == PT_WRITE_REMOVE
                ? !present
                : present && path.value == writes[i].value) {
            continue;
        }
        if (!pt_attempt_build_write(a, &path, writes[i].key, kind,
                                    writes[i].value, &root, delta)) {
            return false;
        }
    }
    /* The appends take the indices after this root's last key, so a rebase
     * onto a newer root decides them again: they read nothing. */
    uint64_t next = 0;
    word_t last_value = 0;
    if (a->appends.len > 0 &&
        pt_last(&a->trie->model, root, &next, &last_value)) {
        if (next == UINT64_MAX) {
            return false; /* no next index after UINT64_MAX */
        }
        next++;
    }
    const word_t *appends = a->appends.items;
    for (uint32_t i = 0; i < a->appends.len; i++, next++) {
        pt_path_t path;
        pt_descend(&a->trie->model, root, next, &path);
        if (!pt_attempt_build_write(a, &path, next, PT_WRITE_STORE, appends[i],
                                    &root, delta)) {
            return false;
        }
    }
    *out = root;
    return true;
}

/* A release record for every key word the built write set removes; false
 * on allocation failure. */
static bool
pt_attempt_reserve_drops(velo_ptrie_attempt_t *a)
{
    while (a->drops.len < a->dropped.len) {
        pt_key_drop_t *drop = pt_key_drop_alloc(&a->trie->model);
        if (!drop) {
            return false;
        }
        pt_key_drop_t **slot =
            (pt_key_drop_t **)pt_vec_push(&a->drops, sizeof(pt_key_drop_t *));
        if (!slot) {
            pt_key_drop_free(drop);
            return false;
        }
        *slot = drop;
    }
    return true;
}

/* Take (@p take) or give back the trie's reference to every key and value
 * word the built write set newly stores. */
static void
pt_attempt_hold(velo_ptrie_attempt_t *a, bool take)
{
    const pt_model_t *m = &a->trie->model;
    const pt_ref_t *held = a->held.items;
    for (uint32_t i = 0; i < a->held.len; i++) {
        if (held[i].value) {
            if (take) {
                m->value_ops.retain(m->ctx, (uintptr_t)held[i].word);
            } else {
                m->value_ops.release(m->ctx, (uintptr_t)held[i].word);
            }
        } else if (take) {
            m->ops.retain(m->ctx, held[i].word);
        } else {
            m->ops.release(m->ctx, held[i].word);
        }
    }
}

/* Abandon a commit that lost: its nodes back to the pool, quiescence
 * reported (so it re-runs from a fresh root and never rebases), and the
 * next begin takes the gate. */
static int
pt_attempt_conflict(velo_ptrie_attempt_t *a)
{
    pt_attempt_clear(a);
    pt_attempt_unlock(a);
    a->open = false;
    a->eligible = true;
    pt_attempt_quiesce();
    return VELO_PTRIE_CONFLICT;
}

static bool pt_bulk_build(velo_ptrie_attempt_t *a, velo_ptrie_node_t *root,
                          velo_ptrie_node_t **out, ptrdiff_t *delta);

int
velo_ptrie_attempt_commit(velo_ptrie_attempt_t *a)
{
    if (!a || !a->open) {
        return -1;
    }
    velo_ptrie_t *trie = a->trie;
    if (a->writes.len == 0 && a->appends.len == 0 && !a->bulk) {
        /* Its reads all came from one snapshot: nothing to publish. */
        velo_ptrie_attempt_abort(a);
        a->eligible = false;
        return VELO_PTRIE_COMMITTED;
    }

    velo_qsbr_domain_t *limbo = a->limbo;
    uintptr_t base = a->snapshot;
    velo_ptrie_node_t *new_root = NULL;
    ptrdiff_t delta = 0;
    unsigned retries = 0; /* CASes lost so far */
    pt_root_rec_t *rec = pt_root_rec_make(base, NULL, 0);
    if (rec == NULL) {
        velo_ptrie_attempt_abort(a);
        return -1;
    }
    for (;;) {
        if (!(a->bulk ? pt_bulk_build(a, pt_root_node(base), &new_root, &delta)
                      : pt_attempt_build(a, pt_root_node(base), &new_root,
                                         &delta))) {
            pt_root_rec_free(rec);
            velo_ptrie_attempt_abort(a);
            return -1;
        }
        if (retries > 0) {
            pt_stats_retry_built(&a->chunk, 0);
        }
        if (velo_qsbr_over_high_water(limbo)) {
            (void)velo_qsbr_reclaim(limbo);
        }
        if (!pt_attempt_reserve_drops(a) ||
            !velo_qsbr_reserve(limbo, a->displaced.len + a->dropped.len + 1)) {
            pt_root_rec_free(rec);
            velo_ptrie_attempt_abort(a);
            return -1;
        }
        /* The trie's references to the keys it newly stores, before the
         * publish (as a single op takes its one). */
        pt_attempt_hold(a, true);
        pt_root_rec_aim(rec, base, new_root, delta);
        /* The holder commits from its gated root, which nothing else can
         * replace; everyone else from the ungated one it read. */
        uintptr_t expected = a->gated ? (base | PT_GATE) : base;
        if (atomic_compare_exchange_strong_explicit(
                &trie->root, &expected, (uintptr_t)rec, memory_order_acq_rel,
                memory_order_acquire)) {
            break;
        }
        pt_attempt_hold(a, false); /* never published */
        assert(!a->gated && "nothing replaces a gated root but its holder");
        tl_pt_stats.lost_cas++;
        retries++;
        /* Behind a held gate, a bulk op, or a key it read has changed:
         * re-run. A root that changed elsewhere only: REBASE onto it, with no
         * quiescence reported since the snapshot, so its reads are still
         * protected. */
        if (pt_root_gated(expected) || a->strict ||
            !pt_attempt_valid(a, pt_root_node(expected))) {
            tl_pt_stats.conflicts++;
            pt_root_rec_free(rec);
            return pt_attempt_conflict(a);
        }
        base = expected;
    }

    pt_stats_commit(retries);
    pt_chunk_keep(&a->chunk);
    const pt_block_t *displaced = a->displaced.items;
    for (uint32_t i = 0; i < a->displaced.len; i++) {
        /* Infallible: reserved above. */
        PT_ST_RETIRE(displaced[i]);
        velo_qsbr_retire(limbo, (void *)displaced[i], PT_RETIRE_DESTROY);
    }
    const pt_ref_t *dropped = a->dropped.items;
    pt_key_drop_t **drops = (pt_key_drop_t **)a->drops.items;
    for (uint32_t i = 0; i < a->dropped.len; i++) {
        /* A reader may still compare against or copy it: dropped after a
         * grace. */
        pt_key_drop_t *drop = drops[--a->drops.len];
        drop->key = dropped[i].word;
        drop->value = dropped[i].value;
        velo_qsbr_retire(limbo, drop, pt_key_drop_run);
    }
    pt_root_rec_retire(limbo, base);
    size_t retired = a->displaced.len;
    if (!a->own_domain && retired > 0) {
        velo_ptrie_gc_wake();
    }
    if (a->gated) {
        pt_gate_release(a);
    }
    a->eligible = false;
    pt_attempt_clear(a);
    pt_attempt_unlock(a);
    a->open = false;
    if (!a->own_domain) {
        pt_reclaim_after_commit(limbo, retired);
    }
    return VELO_PTRIE_COMMITTED;
}
