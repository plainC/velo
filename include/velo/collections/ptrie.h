/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file ptrie.h
 * @brief Path-compressed bitmap trie keyed on @c uint64_t with lock-free reads.
 *
 * @ref velo_ptrie_t is an ordered map from a 64-bit key to an opaque word
 * value. Internally it is a 64-way (6 bits per level; 32-way in a build
 * configured with VELO_PTRIE_WIDTH=5) bitmap trie with path compression:
 * chains of single-child nodes collapse into a packed prefix, and each node
 * stores only the child pointers that are actually present, indexed by the
 * population count of a 64-bit branch bitmap (the HAMT layout).
 *
 * ### Concurrency contract
 * The trie is a many-writer / many-reader structure:
 * - Any number of threads may write (@ref velo_ptrie_insert,
 *   @ref velo_ptrie_update, @ref velo_ptrie_remove) concurrently: each write
 *   publishes a new immutable snapshot with one CAS of the root, and a write
 *   whose CAS loses rebases its path onto the new root and tries again.
 * - Any number of threads may call @ref velo_ptrie_find,
 *   @ref velo_ptrie_contains, @ref velo_ptrie_walk and
 *   @ref velo_ptrie_count concurrently with the
 *   writers and with each other; reads are lock-free and never block.
 * A reader always observes either the whole update or none of it.
 * A write from a thread that holds a trie through an open attempt (see
 * Attempts) is refused with a negative return. Nodes
 * displaced by a write are retired for quiescent-state-based reclamation (QSBR)
 * and freed once every participant has passed a quiescent state since
 * retirement (see Reclamation below). @ref velo_ptrie_destroy frees the live
 * tree and the trie's own-domain limbo; it must be called only once no reader
 * or writer is still touching the trie.
 *
 * ### Reclamation
 * For memory to be reclaimed, reader and writer threads must report quiescent
 * states through the QSBR registry (see velo/qsbr.h); a scheduler does this at
 * slice boundaries. A writer running on a scheduler it owns retires displaced
 * nodes into that scheduler's limbo. Its reclaimers: the scheduler's GC
 * task (velo/collections/ptrie_gc.h), the scheduler's own slice-boundary
 * reclaim, a write past the limbo's high-water mark
 * (@c VELO_QSBR_PENDING_HIGH), which first frees a bounded batch itself, and
 * the writer itself: after a commit, once per @c VELO_QSBR_RECLAIM_BATCH
 * retires, it reports its scheduler quiescent and frees a bounded batch, so
 * a caller on a scheduler it owns holds no QSBR-protected pointer across any
 * write, as at a yield (every read here copies its word out). The
 * scheduler's teardown drains what is left. So EVERY READER AND WRITER of a
 * trie written on a scheduler thread MUST be a QSBR participant: a
 * non-participant's reads can reach freed nodes. A writer with no owned
 * scheduler retires into the trie's own domain, which someone must drive with
 * @ref velo_ptrie_reclaim; such writers are serialized by the trie's lock for
 * the whole write (and with that reclaim), so an update callback must not
 * call into the trie. The first such write attempt (an attempt begun, or a
 * write even if it changes nothing) creates that domain (a trie only
 * scheduler writers touch has none), so a failure to allocate it fails that
 * write, not @ref velo_ptrie_create.
 *
 * ### Values
 * Values are opaque @c uintptr_t words owned by the caller; the trie never
 * dereferences or frees them, unless it was made with value ops
 * (@ref velo_ptrie_value_ops_t), when it holds its own reference to each
 * value word it stores. A NULL/zero value is indistinguishable from
 * "absent" via @ref velo_ptrie_find unless you supply a sentinel
 * @p not_found that you never store; @ref velo_ptrie_contains answers
 * presence alone. A trie made by @ref velo_ptrie_create_with (0) stores no
 * value at all (a set). A plain trie stores no key: the path through the
 * trie is the key. A KEYED trie (@ref velo_ptrie_create_keyed) hashes a key
 * word onto the path and stores the word, so its keys may be strings or
 * structs; keys whose hashes are equal share a collision bucket.
 */
#ifndef VELO_COLLECTIONS_PTRIE_H
#define VELO_COLLECTIONS_PTRIE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * @brief Opaque path-compressed trie handle.
 *
 * Created with @ref velo_ptrie_create and released with
 * @ref velo_ptrie_destroy. The layout lives in the implementation file.
 */
typedef struct velo_ptrie velo_ptrie_t;

/**
 * @brief Reserves @p bytes of address space for every trie's nodes now, in
 *        one range.
 *
 * By default node memory is reserved 64 MiB at a time as tries grow; after
 * this call it is cut from the one range until that is used up, then
 * reserved 64 MiB at a time again. Only address space is reserved: memory
 * is committed as it is used either way. Process-wide; the `velo` tool's
 * `--ptrie-reserve-gb` calls it. A call with @p bytes over 0 before the
 * first trie node takes precedence over VELO_PTRIE_RESERVE_GB, which the
 * heap otherwise reads once, at its first chunk (so a compiled app and any
 * C program take it too).
 *
 * @param bytes Bytes, rounded up to 64 MiB; at most 4 TiB is used. 0 does
 *              nothing.
 * @return false when a range was reserved already, the system refuses the
 *         address space, or the build keeps nodes in malloc
 *         (VELO_PTRIE_HEAP=OFF); true otherwise.
 */
bool velo_ptrie_reserve_node_space(size_t bytes);

/**
 * @brief Allocates and initialises an empty trie.
 * @return New trie (caller owns; release with @ref velo_ptrie_destroy), or
 *         NULL on allocation failure.
 *
 * The map form: the same as @ref velo_ptrie_create_with
 * (@c sizeof(uintptr_t), NULL, NULL).
 */
velo_ptrie_t *velo_ptrie_create(void);

/**
 * @brief How a map trie references its VALUE words: the optional
 * @c value_ops of @ref velo_ptrie_create_with and
 * @ref velo_ptrie_create_keyed. Both, or neither (a record of two NULLs is
 * plain words).
 *
 * The trie calls @p retain on a value word before the publish that stores it
 * (and @p release at once if that publish loses), and @p release on a stored
 * value word once it stops storing it (the key's value replaced, or the key
 * removed) after a QSBR grace period, through a pool record in the limbo of
 * the writer's scheduler (or the trie's own domain), so a reader that found
 * the word before the write still reads a live value; and at
 * @ref velo_ptrie_destroy for every live value. A write storing the word a
 * key already holds changes nothing and calls neither. The caller keeps its
 * own reference to a word it passes in and drops it when it likes. Each op
 * takes the trie's one @c ctx first, shared with the key ops. Neither op may
 * call into the trie.
 */
typedef struct velo_ptrie_value_ops {
    /** @brief Takes the trie's reference to a value word it stores. */
    void (*retain)(void *ctx, uintptr_t value);
    /** @brief Drops that reference. */
    void (*release)(void *ctx, uintptr_t value);
} velo_ptrie_value_ops_t;

/**
 * @brief Allocates and initialises an empty trie whose values are
 * @p value_bytes bytes.
 *
 * @p value_bytes is @c sizeof(uintptr_t) (a map: every key holds a value
 * word) or 0 (a set: a key is present or absent and stores nothing). A set
 * takes the same calls as a map: @ref velo_ptrie_insert ignores its value,
 * and @ref velo_ptrie_find answers 1 for a present key (ask
 * @ref velo_ptrie_contains for presence in either form).
 *
 * @param value_bytes 0 or @c sizeof(uintptr_t).
 * @param value_ops   NULL (the caller owns every value word), or how a map
 *                    references its values (@ref velo_ptrie_value_ops_t);
 *                    copied.
 * @param ctx         Passed first to every value op; it stays valid until
 *                    the trie is destroyed AND every value release it
 *                    scheduled has run (a replaced value is released after a
 *                    grace period, which may be after destroy).
 * @return New trie (caller owns; release with @ref velo_ptrie_destroy), or
 *         NULL on allocation failure, another @p value_bytes, value ops on a
 *         set or with only one of @c retain / @c release.
 */
velo_ptrie_t *velo_ptrie_create_with(size_t value_bytes,
                                     const velo_ptrie_value_ops_t *value_ops,
                                     void *ctx);

/**
 * @brief How a KEYED trie reads its key words (@ref velo_ptrie_create_keyed).
 *
 * A keyed trie's key word is anything @p hash and @p eq understand (a
 * pointer to a string, a struct, a small int): its 64-bit path through the
 * trie is @p hash of it, and keys whose hashes are fully equal share a
 * collision bucket, told apart by @p eq. Both are called concurrently from
 * readers and writers, on any key word the trie stores or is asked about,
 * and must agree: equal keys hash equal. No op may call into the trie.
 *
 * Every op takes the trie's CONTEXT first (the @p ctx given to
 * @ref velo_ptrie_create_keyed: a hash seed, an interning table), then the
 * key word(s).
 *
 * A key word the trie stores is held while it is stored. With @p retain and
 * @p release (both, or neither) the trie takes its own reference: @p retain
 * when it stores a new key word, @p release once it stops storing it, after
 * a QSBR grace period (so a concurrent reader's @p eq never sees a released
 * key), or at @ref velo_ptrie_destroy. Of two equal keys the trie keeps the
 * one stored first. Without the pair, the caller keeps every key word it
 * stored valid for as long as the trie or its pending reclamation may hold
 * it. The trie copies the record at create.
 */
typedef struct velo_ptrie_key_ops {
    /** @brief The key's 64-bit path. */
    uint64_t (*hash)(void *ctx, uint64_t key);
    /** @brief Whether two key words name one key. */
    bool (*eq)(void *ctx, uint64_t a, uint64_t b);
    /** @brief Takes the trie's reference to a key word it stores, or NULL. */
    void (*retain)(void *ctx, uint64_t key);
    /** @brief Drops that reference, or NULL. */
    void (*release)(void *ctx, uint64_t key);
} velo_ptrie_key_ops_t;

/**
 * @brief Allocates an empty KEYED trie: its keys are hashed onto the path
 * and stored, so any key @p ops can hash and compare may be used.
 *
 * Every call takes it as it takes a plain trie, with the key word in place of
 * the 64-bit key. A key stores its word beside its value (nothing more when
 * no other key shares its hash); keys whose hashes are fully equal share a
 * collision bucket.
 *
 * @param value_bytes 0 (a set) or @c sizeof(uintptr_t) (a map).
 * @param ops Hash and equality (required) and the optional reference pair;
 *            copied.
 * @param value_ops NULL, or the value references (as
 *                  @ref velo_ptrie_create_with); copied.
 * @param ctx Passed first to every key and value op. It stays valid until the
 *            trie is destroyed AND every key and value release it scheduled
 *            has run: a removed key is released after a grace period, from
 *            the limbo of the scheduler that removed it, which may be after
 *            destroy.
 * @return New trie (caller owns; release with @ref velo_ptrie_destroy), or
 *         NULL on allocation failure, another @p value_bytes, an @p ops
 *         without @c hash and @c eq or with only one of @c retain /
 *         @c release, or value ops refused as @ref velo_ptrie_create_with
 *         refuses them.
 */
velo_ptrie_t *velo_ptrie_create_keyed(size_t value_bytes,
                                      const velo_ptrie_key_ops_t *ops,
                                      const velo_ptrie_value_ops_t *value_ops,
                                      void *ctx);

/**
 * @brief Releases the trie and every node it owns.
 *
 * Caller-owned values are never touched; a keyed trie with a @c release
 * releases every key word it stores, and a trie with value references every
 * value word. No-op if NULL.
 *
 * @param trie Trie to destroy.
 */
void velo_ptrie_destroy(velo_ptrie_t *trie);

/**
 * @brief An update's callback: the new value of a key from its current one.
 *
 * Called with the key's value (0 when absent) and whether it is present. It
 * returns true and sets @p *out to store @p *out under the key, or false to
 * leave the key as it is. It may run more than once for one
 * @ref velo_ptrie_update (at most once per lost race, each time against
 * the newer value), so it must have no side effect but @p *out. On a trie with
 * value ops, @p old is BORROWED (valid for the call, never released by it) and
 * the word stored in @p *out stays the caller's: the trie retains it when it
 * publishes it and releases the replaced @p old after a grace period, as a
 * plain insert does.
 */
typedef bool (*velo_ptrie_update_fn)(uintptr_t old, bool present, void *ctx,
                                     uintptr_t *out);

/**
 * @brief Inserts or replaces the value associated with @p key.
 *
 * On success the affected root-to-leaf path is rebuilt copy-on-write and the
 * new root is published atomically. An existing key has its value overwritten
 * without changing the entry count; when it already holds @p value (always,
 * in a set) nothing is written.
 *
 * Safe to call concurrently with any other write or read (see the
 * concurrency contract).
 *
 * @param trie  Target trie. Returns an error if NULL.
 * @param key   The 64-bit key, or a keyed trie's key word.
 * @param value Opaque value word to associate with @p key.
 * @return 0 on success, a negative value on allocation failure.
 */
int velo_ptrie_insert(velo_ptrie_t *trie, uint64_t key, uintptr_t value);

/**
 * @brief Atomically replaces the value of @p key with one computed from it.
 *
 * A read-modify-write in one commit: @p fn sees the key's value in the
 * snapshot the write commits against, so no concurrent write is lost between
 * the read and the store. Safe to call concurrently with any other write or
 * read.
 *
 * @param trie Target trie. Returns an error if NULL.
 * @param key  The 64-bit key, or a keyed trie's key word.
 * @param fn   Computes the new value; see @ref velo_ptrie_update_fn. Returns
 *             an error if NULL.
 * @param ctx  Passed to @p fn.
 * @return 1 when a value was stored, 0 when @p fn declined (or the value
 *         was unchanged), a negative value on allocation failure.
 */
int velo_ptrie_update(velo_ptrie_t *trie, uint64_t key, velo_ptrie_update_fn fn,
                      void *ctx);

/**
 * @brief Removes @p key.
 *
 * The node the key leaves empty, or an internal node it leaves with one
 * child, folds away, so the trie keeps the shape a fresh build of its keys
 * would have. Safe to call concurrently with any other write or read.
 *
 * @param trie Target trie. Returns an error if NULL.
 * @param key  The 64-bit key, or a keyed trie's key word.
 * @return 1 when the key was present and is removed, 0 when it was absent,
 *         a negative value on allocation failure.
 */
int velo_ptrie_remove(velo_ptrie_t *trie, uint64_t key);

/**
 * @brief Appends @p value at the next index of a DENSE trie: the last key of
 * the snapshot it commits on, plus one (0 when empty).
 *
 * A dense trie holds keys 0..n-1 (a `shared List`): built by appends and
 * pops only, its last key + 1 is its length in every snapshot, so no
 * length word is stored and none is contended. The index is decided
 * against the snapshot the commit publishes on: a lost root CAS decides it
 * again, and a combined batch's appends take consecutive indices. Safe to
 * call concurrently with any other write or read; a plain trie only.
 *
 * @param trie  Target trie: a plain (not keyed) trie, else an error (as
 *              in a K-bucket study build, VELO_PTRIE_KB).
 * @param value Value word to store.
 * @param index Receives the index the value took; may be NULL.
 * @return 0 on success, a negative value on allocation failure, a keyed
 *         trie, or a trie whose last key is UINT64_MAX (no next index).
 */
int velo_ptrie_append(velo_ptrie_t *trie, uintptr_t value, uint64_t *index);

/**
 * @brief Appends the @p n values of @p values to a DENSE trie in ONE commit,
 * at consecutive indices after the last key of the root it publishes on.
 *
 * A reader sees all of them or none, and no other append lands between two
 * of them. Like @ref velo_ptrie_append it reads nothing, so a lost root CAS
 * decides the indices again on the new root. Refused, as a bulk op is, on a
 * thread that holds a trie through an open attempt.
 *
 * @param trie   Target trie: a plain (not keyed) trie, else an error.
 * @param values The value words, in index order; may be NULL when @p n is 0.
 * @param n      How many; 0 commits nothing.
 * @return 0 on success, a negative value on allocation failure, a keyed
 *         trie, a NULL argument, or no room for @p n more indices (nothing
 *         is written).
 */
int velo_ptrie_append_many(velo_ptrie_t *trie, const uintptr_t *values,
                           size_t n);

/**
 * @brief Removes the last key of a dense trie (see @ref velo_ptrie_append),
 * decided against the snapshot the commit publishes on.
 *
 * On a trie with value ops the caller receives a reference of its own to
 * the removed word (the trie drops its reference after a grace period, as
 * for any removal) and releases it when done. Safe to call concurrently
 * with any other write or read; a plain trie only.
 *
 * @param trie  Target trie: a plain (not keyed) trie, else an error (as
 *              in a K-bucket study build).
 * @param value Receives the removed value word and, with value ops, its
 *              reference; NULL takes neither.
 * @return 1 when a key was removed, 0 when the trie was empty, a negative
 *         value on allocation failure or a keyed trie.
 */
int velo_ptrie_pop(velo_ptrie_t *trie, uintptr_t *value);

/**
 * @brief The last (greatest) key of ONE snapshot of a plain trie, and its
 * value: a dense trie's length is that key + 1.
 *
 * Lock-free, as @ref velo_ptrie_find, under the same reclamation contract
 * (@p value is BORROWED).
 *
 * @param trie  Trie to inspect; false if NULL or keyed (or in a K-bucket
 *              study build).
 * @param key   Receives the last key; untouched when empty. Not NULL.
 * @param value Receives its value word; untouched when empty. Not NULL.
 * @return true when the trie holds a key.
 */
bool velo_ptrie_last(const velo_ptrie_t *trie, uint64_t *key, uintptr_t *value);

/**
 * @brief The value at @p index of ONE snapshot of a DENSE trie (see
 * @ref velo_ptrie_append): a negative index counts back from the end
 * (-1 the last), against the same snapshot's length.
 *
 * Lock-free, as @ref velo_ptrie_find, under the same reclamation contract
 * (@p value is BORROWED).
 *
 * @param trie  A plain trie; false if NULL or keyed (or in a K-bucket
 *              study build).
 * @param index The index; out of range answers false.
 * @param value Receives the value word when in range. Not NULL.
 * @return true when @p index is in range.
 */
bool velo_ptrie_at(const velo_ptrie_t *trie, int64_t index, uintptr_t *value);

/**
 * @brief Replaces the value at @p index of a DENSE trie, never inserting:
 * the range is decided against the snapshot the commit publishes on, and a
 * negative index counts back from that snapshot's end (-1 the last).
 *
 * Safe to call concurrently with any other write or read; a plain trie
 * only. With value ops the trie takes its own reference to @p value, as
 * @ref velo_ptrie_insert does.
 *
 * @param trie  Target trie: a plain (not keyed) trie, else an error.
 * @param index The index to replace.
 * @param value The new value word.
 * @return 1 when @p index was in range (stored, or it already held
 *         @p value), 0 when it was out of range (nothing written), a
 *         negative value on allocation failure or a keyed trie.
 */
int velo_ptrie_store_at(velo_ptrie_t *trie, int64_t index, uintptr_t value);

/**
 * @brief Atomically replaces the value at @p index of a DENSE trie with one
 * computed from it, never inserting: @ref velo_ptrie_update at an index, its
 * range decided against the snapshot the commit publishes on, as
 * @ref velo_ptrie_store_at decides it (a negative index counts back from
 * that snapshot's end).
 *
 * @p fn runs only on a present element (its @p present is always true), at
 * most once per lost race, and may decline the write. Safe to call
 * concurrently with any other write or read; a plain trie only.
 *
 * @param trie  Target trie: a plain (not keyed) trie, else an error.
 * @param index The index to update.
 * @param fn    The new value from the current one. Not NULL.
 * @param ctx   Passed to @p fn.
 * @return 1 when @p index was in range (@p fn ran on it; stored unless it
 *         declined), 0 when it was out of range (@p fn did not run on it,
 *         nothing written), a negative value on allocation failure, a NULL
 *         argument or a keyed trie.
 */
int velo_ptrie_update_at(velo_ptrie_t *trie, int64_t index,
                         velo_ptrie_update_fn fn, void *ctx);

/**
 * @brief Looks up @p key.
 *
 * Lock-free: safe to call from any number of threads concurrently with the
 * writers and with other reads.
 *
 * @param trie      Trie to query.
 * @param key       The 64-bit key, or a keyed trie's key word.
 * @param not_found Value returned when @p key is absent (or @p trie is NULL).
 * @return The stored value, or @p not_found if the key is not present.
 */
uintptr_t velo_ptrie_find(const velo_ptrie_t *trie, uint64_t key,
                          uintptr_t not_found);

/**
 * @brief Looks up @p key, telling a stored value from an absent key.
 *
 * One snapshot answers both: unlike @ref velo_ptrie_find, no stored word is
 * mistaken for absence. Lock-free, as @ref velo_ptrie_find.
 *
 * @param trie Trie to query; false if NULL.
 * @param key  The 64-bit key, or a keyed trie's key word.
 * @param out  Receives the value (1 for a present key of a set); untouched
 *             when the key is absent.
 * @return true if @p key is present.
 */
bool velo_ptrie_lookup(const velo_ptrie_t *trie, uint64_t key, uintptr_t *out);

/**
 * @brief Reports whether @p key is present (map or set).
 *
 * Lock-free, as @ref velo_ptrie_find.
 *
 * @param trie Trie to query; false if NULL.
 * @param key  The 64-bit key, or a keyed trie's key word.
 * @return true if @p key is present.
 */
bool velo_ptrie_contains(const velo_ptrie_t *trie, uint64_t key);

/**
 * @brief A walk's visit of one entry (@ref velo_ptrie_walk): its key word
 * and value word (1 in a set). Returns false to stop the walk.
 */
typedef bool (*velo_ptrie_walk_fn)(uint64_t key, uintptr_t value, void *ctx);

/**
 * @brief Visits every entry of ONE snapshot of @p trie, in path order.
 *
 * Loads the published root once and visits each entry of that snapshot
 * exactly once: a write published after the load is not seen, and a write
 * is never seen in part. A plain trie's entries come in ascending key
 * order; a keyed trie's in ascending order of their hash, the keys of one
 * collision bucket together in no set order. Lock-free, as
 * @ref velo_ptrie_find, under the same reclamation contract: the key and
 * value words passed are BORROWED, valid until the calling thread next
 * reports a quiescent state; a word kept longer is retained by the caller.
 *
 * Nothing the walk is reading may be reclaimed meanwhile, so @p fn must not
 * park or yield, report a quiescent state or go offline (velo/qsbr.h),
 * write any ptrie, or begin or commit an attempt (a write may report its
 * scheduler quiescent). It may read any trie, @p trie included.
 *
 * @param trie Trie to walk.
 * @param fn   Called once per entry; false stops the walk.
 * @param ctx  Passed to @p fn.
 * @return 0 when every entry was visited, 1 when @p fn stopped the walk,
 *         a negative value for a NULL @p trie or @p fn.
 */
int velo_ptrie_walk(const velo_ptrie_t *trie, velo_ptrie_walk_fn fn, void *ctx);

/**
 * @brief Walks the entries of a DENSE (list-shaped, keys 0..n-1) plain trie
 * whose index lies in a Python-style slice window, in ascending order, from
 * ONE root load.
 *
 * The window is resolved against the length of that same root: a missing
 * bound is the start or the end, a negative bound counts back from the end,
 * and both are clamped (@c xs[lo:hi] with step 1). Subtrees wholly below the
 * window are not entered. The walk's contract is velo_ptrie_walk's.
 *
 * @param trie   A plain (not keyed) trie.
 * @param has_lo Whether @p lo is given.
 * @param lo     The start bound.
 * @param has_hi Whether @p hi is given.
 * @param hi     The stop bound.
 * @param fn     Called once per entry in the window; false stops the walk.
 * @param ctx    Passed to @p fn.
 * @return 0 when the whole window was visited, 1 when @p fn stopped the
 *         walk, a negative value for a NULL @p trie or @p fn, a keyed trie or a
 *         K-bucket study build.
 */
int velo_ptrie_walk_slice(const velo_ptrie_t *trie, bool has_lo, int64_t lo,
                          bool has_hi, int64_t hi, velo_ptrie_walk_fn fn,
                          void *ctx);

/**
 * @brief Returns the number of distinct keys stored in the trie.
 *
 * Exact for the snapshot it reads (the published root's): every commit
 * publishes its count with its root, so concurrent writes never make it
 * lag or overshoot the keys that snapshot holds. A read like
 * @ref velo_ptrie_find: on a trie written on a scheduler thread, call it
 * only from a QSBR participant.
 *
 * @param trie Trie to inspect. Returns 0 if NULL.
 */
size_t velo_ptrie_count(const velo_ptrie_t *trie);

/**
 * @brief Frees one bounded batch of displaced nodes (and deferred key
 * releases) whose grace period has elapsed.
 *
 * Drives QSBR reclamation for this trie's OWN domain (nodes retired by a
 * writer with no owned scheduler), at most
 * @c VELO_QSBR_RECLAIM_BATCH (velo/qsbr.h) per call. Call periodically from
 * the owner thread (e.g. a GC task); a caller that must drain goes offline
 * and loops while @ref velo_ptrie_pending is non-zero. Progress depends on
 * reader/writer threads reporting quiescent states via the QSBR registry.
 *
 * Safe to call concurrently with writes and reads. A call that leaves the
 * domain empty also frees its record array (@ref velo_qsbr_trim).
 *
 * LOCK ORDER: a bare-thread writer holds the trie's own-domain lock while it
 * waits for a commit gate, so a thread that holds a trie's gate or lock (a
 * gated or bare-thread attempt, a combining commit, an update callback a
 * bare-thread write runs, which still may not call it:
 * @ref velo_ptrie_update_fn) never waits for that lock: unless its own attempt
 * holds this trie's lock, the call takes it only when it is free, and
 * otherwise frees nothing and returns 0.
 *
 * @param trie Trie to reclaim. Returns 0 if NULL.
 * @return Number of displaced nodes and replaced root records freed, plus
 *         deferred key releases run.
 */
size_t velo_ptrie_reclaim(velo_ptrie_t *trie);

/**
 * @brief Returns the number of displaced nodes, replaced root records and
 * deferred key releases awaiting reclamation in the trie's own domain (a
 * scheduler's limbo is counted by its domain).
 *
 * Like @ref velo_ptrie_reclaim, on a thread that holds a trie's gate or
 * lock it does not wait for this trie's own-domain lock (unless its attempt
 * holds it) and returns 0 while another thread has it.
 * @param trie Trie to inspect. Returns 0 if NULL.
 */
size_t velo_ptrie_pending(const velo_ptrie_t *trie);

/* -------------------------------------------------------------------------- */
/*                                 ATTEMPTS */
/* -------------------------------------------------------------------------- */

/**
 * @brief A multi-key transaction on one trie: a snapshot read set and a
 * buffered write set, committed atomically.
 *
 * The caller's loop:
 * @code
 *   velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(trie);
 *   do {
 *       velo_ptrie_attempt_begin(a);
 *       ... velo_ptrie_attempt_find / _insert / _remove ...
 *   } while (velo_ptrie_attempt_commit(a) == VELO_PTRIE_CONFLICT);
 *   velo_ptrie_attempt_destroy(a);
 * @endcode
 * Every read, an absent key included, is validated at commit
 * (serializable). A commit whose root CAS loses REBASES onto the new root
 * when nothing it read has changed, and otherwise answers
 * @ref VELO_PTRIE_CONFLICT: the caller re-runs its body. After one conflict
 * the next @ref velo_ptrie_attempt_begin takes the trie's COMMIT GATE in
 * ticket order, which holds every other commit back until it commits or
 * aborts, so the re-run cannot lose again.
 *
 * QUIESCENCE: @ref velo_ptrie_attempt_begin and @ref velo_ptrie_attempt_commit
 * may report the calling scheduler quiescent (velo/qsbr.h), so the caller
 * holds no QSBR-protected pointer across them, as at a yield. Between begin
 * and commit (or abort) the caller must not park or yield, must not write any
 * ptrie and must not begin another attempt: a thread holds at most one trie's
 * gate or lock at a time, so those calls are refused meanwhile. An attempt
 * on a thread without an owned scheduler holds the trie's own-domain lock
 * from begin to its end; that thread's @ref velo_ptrie_reclaim and
 * @ref velo_ptrie_pending of the trie still work. While an attempt is
 * open, reclaim and pending of a trie whose lock it does not hold never
 * wait: a taken lock makes them answer 0. As for every writer, a
 * trie written on a scheduler thread is attempted only by QSBR participants.
 *
 * On a keyed trie (@ref velo_ptrie_create_keyed) the read and write sets
 * hold one entry per KEY (equal key words share it), and a read is validated
 * by key equality inside its collision bucket, so another key's write to the
 * same bucket does not conflict. Every key word passed to an attempt must
 * stay valid until its commit or abort returns.
 *
 * One attempt is used by one thread at a time.
 */
typedef struct velo_ptrie_attempt velo_ptrie_attempt_t;

/** @brief @ref velo_ptrie_attempt_commit published the write set. */
#define VELO_PTRIE_COMMITTED 0

/** @brief @ref velo_ptrie_attempt_commit lost: re-run the body from
 *  @ref velo_ptrie_attempt_begin. */
#define VELO_PTRIE_CONFLICT 1

/**
 * @brief Allocates an attempt on @p trie, reusable across re-runs.
 * @return New attempt (caller owns; release with
 *         @ref velo_ptrie_attempt_destroy, before its trie), or NULL on
 *         allocation failure or a NULL @p trie.
 */
velo_ptrie_attempt_t *velo_ptrie_attempt_create(velo_ptrie_t *trie);

/**
 * @brief Aborts any open attempt (releasing the gate) and frees it.
 * NULL-safe.
 */
void velo_ptrie_attempt_destroy(velo_ptrie_attempt_t *attempt);

/**
 * @brief Opens the attempt on a snapshot of the trie's root.
 *
 * After a conflict it first takes the commit gate in ticket order, waiting
 * (spinning, then yielding the OS thread) for its turn.
 *
 * @return 0, or a negative value if @p attempt is NULL or already open, or
 *         this thread holds a trie's gate or lock through an open attempt.
 */
int velo_ptrie_attempt_begin(velo_ptrie_attempt_t *attempt);

/**
 * @brief Looks up @p key as the attempt sees it: its own buffered write,
 * else the snapshot, recording the read (present or absent) for validation.
 * @return The value (1 for a present key of a set), or @p not_found.
 */
uintptr_t velo_ptrie_attempt_find(velo_ptrie_attempt_t *attempt, uint64_t key,
                                  uintptr_t not_found);

/**
 * @brief Looks up @p key as @ref velo_ptrie_attempt_find does, telling a
 * stored value from an absent key (as @ref velo_ptrie_lookup does).
 * @param out Receives the value (1 for a present key of a set); untouched
 *            when the key is absent.
 * @return 1 when present, 0 when absent, a negative value on allocation
 *         failure or a NULL or closed attempt.
 */
int velo_ptrie_attempt_lookup(velo_ptrie_attempt_t *attempt, uint64_t key,
                              uintptr_t *out);

/**
 * @brief Buffers @p key -> @p value in the write set (read nothing).
 * @return 0, or a negative value on allocation failure or a closed attempt.
 */
int velo_ptrie_attempt_insert(velo_ptrie_attempt_t *attempt, uint64_t key,
                              uintptr_t value);

/**
 * @brief Buffers the removal of @p key, reading it (present or absent) as
 * @ref velo_ptrie_attempt_find does.
 * @return 1 when the key is present to the attempt (its removal is
 *         buffered), 0 when absent, a negative value on allocation failure
 *         or a closed attempt.
 */
int velo_ptrie_attempt_remove(velo_ptrie_attempt_t *attempt, uint64_t key);

/**
 * @brief Buffers the removal of @p key BLINDLY: it reads nothing, so a
 * concurrent write of @p key does not fail the commit, and the key is absent
 * after the commit whether or not it was present (a set difference). The
 * attempt's own later reads see it absent.
 * @return 0, or a negative value on allocation failure or a NULL or closed
 *         attempt.
 */
int velo_ptrie_attempt_discard(velo_ptrie_attempt_t *attempt, uint64_t key);

/**
 * @brief Buffers an append to a DENSE trie (see @ref velo_ptrie_append): a
 * deferred, commutative op that reads nothing. At the commit the attempt's
 * appends take consecutive indices after the last key of the root it
 * publishes on, in the order they were buffered, so concurrent appending
 * attempts never conflict on the tail. The attempt cannot read an appended
 * element back: its own reads see the snapshot and its keyed writes.
 * @return 0, or a negative value on allocation failure, a closed attempt or
 *         a keyed trie.
 */
int velo_ptrie_attempt_append(velo_ptrie_attempt_t *attempt, uintptr_t value);

/**
 * @brief Validates the read set and publishes the write set in one root CAS.
 *
 * Closes the attempt either way.
 *
 * @return @ref VELO_PTRIE_COMMITTED, @ref VELO_PTRIE_CONFLICT (nothing was
 *         written; re-run from @ref velo_ptrie_attempt_begin), or a negative
 *         value on allocation failure (nothing was written; the gate is
 *         released) or for a NULL or closed attempt.
 */
int velo_ptrie_attempt_commit(velo_ptrie_attempt_t *attempt);

/**
 * @brief Discards the attempt's reads and writes and releases the gate if it
 * holds it. NULL-safe; a closed attempt is left as it is.
 */
void velo_ptrie_attempt_abort(velo_ptrie_attempt_t *attempt);

/*
 * ### Bulk operations
 * Each is ONE commit on its destination, as an attempt's is: one build and
 * one root CAS, so a reader sees all of its writes or none, and a reader
 * holding the old root is unaffected. @p src is read from one snapshot (as
 * @ref velo_ptrie_find reads, with the same reclamation contract); it may be
 * @p dst itself, and the op is atomic on @p dst only. A bulk op whose CAS
 * loses re-runs once behind the commit gate (as an attempt's re-run does),
 * so steady single-op traffic cannot starve it; while it holds the gate,
 * every other commit to @p dst waits for its build. On a thread without an
 * owned scheduler it holds @p dst's own-domain lock for the whole build.
 * The op chooses its build itself: a small op on a large trie (and every op
 * on a keyed or value-referencing trie) builds its writes in place in one
 * attempt; a large op on a plain trie walks or rebuilds dst, and a REBUILD
 * displaces every node of @p dst into limbo at once (about the trie's size
 * again until a grace period passes). Each returns 0, or a negative value
 * on allocation failure, NULL arguments, incompatible tries, or when this
 * thread holds a trie through an open attempt (as a single op is refused).
 * @p src and @p dst must both be plain or both keyed with the same @c eq
 * function and context;
 * a keyed @p src's key words must stay valid until the call returns.
 */

/**
 * @brief Inserts or replaces @p n keys in one commit: @p keys[i] ->
 * @p values[i] (every value 1 when @p values is NULL, as a set takes it).
 * A later duplicate key wins.
 */
int velo_ptrie_insert_many(velo_ptrie_t *trie, const uint64_t *keys,
                           const uintptr_t *values, size_t n);

/**
 * @brief Stores every key of @p src in @p dst with @p src's value, in one
 * commit: a dict update, or a set union. Both must be maps or both sets.
 */
int velo_ptrie_update_from(velo_ptrie_t *dst, const velo_ptrie_t *src);

/**
 * @brief Removes from @p dst every key @p src does not hold, in one commit
 * (a set intersection; dst keeps its values).
 */
int velo_ptrie_intersect_from(velo_ptrie_t *dst, const velo_ptrie_t *src);

/**
 * @brief Removes from @p dst every key @p src holds, in one commit (a set
 * difference).
 */
int velo_ptrie_difference_from(velo_ptrie_t *dst, const velo_ptrie_t *src);

/* -------------------------------------------------------------------------- */
/*                             COMMIT STATISTICS */
/* -------------------------------------------------------------------------- */

/** @brief Buckets of @ref velo_ptrie_commit_stats_t::retries: a commit that
 *  lost 0, 1, 2 or 3 root CASes, then 4-7, 8-15, 16-31 and 32 or more. */
#define VELO_PTRIE_RETRY_BUCKETS 8

/** @brief Buckets of @ref velo_ptrie_commit_stats_t::batch_sizes. */
#define VELO_PTRIE_BATCH_BUCKETS 6

/**
 * @brief How the calling thread's commits went: what a lost root CAS costs
 * under contention. Every count is cumulative since the thread's last
 * @ref velo_ptrie_commit_stats_reset, over every trie it wrote; a thread
 * counts only its own commits, so a multi-writer total is the sum of each
 * writer's (no shared counter is touched).
 */
typedef struct velo_ptrie_commit_stats {
    /** Published commits (single ops, attempts, bulk ops), by how many
     *  root CASes each lost before it published. */
    uint64_t retries[VELO_PTRIE_RETRY_BUCKETS];
    uint64_t commits; /**< the sum of @c retries */
    /** Root CASes lost, including those of a commit that then found
     *  nothing to write or whose attempt answered CONFLICT. */
    uint64_t lost_cas;
    uint64_t max_retries; /**< the most CASes one commit lost */
    /** Node blocks and bytes built after a lost CAS (the retries' work). */
    uint64_t retry_blocks;
    uint64_t retry_bytes;
    /** Single-op retries that REBASED: kept their build below the first node
     *  the winner's path shares, copying only the nodes above it again. */
    uint64_t rebased;
    /** Single-op retries that decided and built their path again. */
    uint64_t rebuilt;
    /** Looks at the root that found it gated, by a write or a gate taker
     *  (per look; a wait queued on the gate's ticket is not counted). */
    uint64_t gate_waits;
    uint64_t gate_takes; /**< attempts and bulk ops that took the gate */
    uint64_t conflicts;  /**< attempt commits answered CONFLICT */
    /** Single ops published to a combiner (after a lost CAS, or at a gated
     *  root); counted in @c retries once applied, by the CASes lost first. */
    uint64_t published;
    /** ... of which another thread's combiner applied (the op waited) */
    uint64_t combine_waits;
    uint64_t combine_yields; /**< OS yields while an op waited */
    /** Times the thread held a lane's combiner role, the batches it applied
     *  (each one root publish), their ops, and the most batches one hold
     *  applied. */
    uint64_t combine_holds;
    uint64_t combine_batches;
    uint64_t combine_ops;
    uint64_t combine_max_tenure;
    /** Batch CASes lost to another lane's batch that MERGED at the root
     *  (only branches the batch never read changed), and ones that built
     *  the batch again. */
    uint64_t combine_merged;
    uint64_t combine_rebuilt;
    /** Times the thread ENGAGED a trie (every single op of it publishes:
     *  its own direct commits had lost enough CASes) and disengaged one
     *  (its tenures voted so). */
    uint64_t combine_engages;
    uint64_t combine_disengages;
    /** An engaged trie's censuses (one per tenure) and the writers with an
     *  op in flight they counted, summed: their mean is the concurrency. */
    uint64_t combine_censuses;
    uint64_t combine_census_writers;
    /** Times the thread moved a trie's combining home to the L3 domain most
     *  of its combined ops came from. */
    uint64_t combine_home_moves;
    /** The batches by size: 1, 2-3, 4-7, 8-15, 16-31, 32 or more ops. */
    uint64_t batch_sizes[VELO_PTRIE_BATCH_BUCKETS];
} velo_ptrie_commit_stats_t;

/**
 * @brief Copies the calling thread's commit statistics into @p out
 * (NULL-safe).
 */
void velo_ptrie_commit_stats(velo_ptrie_commit_stats_t *out);

/** @brief Zeroes the calling thread's commit statistics. */
void velo_ptrie_commit_stats_reset(void);

#endif /* VELO_COLLECTIONS_PTRIE_H */
