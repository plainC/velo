/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file shared_coll.h
 * @brief `shared Dict[K, V]` / `shared Set[T]`: the ONE runtime library both
 *        backends call (docs/shared-collections-values.md §6).
 *
 * A shared collection is a HANDLE onto a many-writer, lock-free-read trie
 * (velo/collections/ptrie.h). Every holder of the handle sees the same
 * collection; each operation below is atomic by itself. The VM's opcodes and
 * the C backend's emitted calls are thin calls into these functions, so the
 * collection's semantics (the key path, the missing-key and arithmetic
 * faults, the read-modify-write) have one copy.
 *
 * Keys and values are 8-byte slot WORDS, the two backends' own: an int-like
 * key (int, enum, char, bool) is its int64 value, a str or bytes key a
 * `const velo_cgstr *` (velo/lang/cgstr.h; the VM's string slot is its
 * embedded body); a value is an int's int64, a float's IEEE bits, a bool's
 * 0/1 or a str's `const velo_cgstr *`. A str key or value is only READ for
 * the call: the collection stores a copy of its own (velo_lang_shared_store),
 * so the caller's string may die at once.
 * Every read copies the word out (a str value's word the caller copies out
 * at once), so nothing a caller holds points into the trie across a yield
 * (§3.1), nor across its next single-op read: outside a transaction block, a
 * read on a scheduler the caller owns may first report that scheduler
 * quiescent (once per 64 reads), so a reader that never yields cannot hold
 * the writers' grace periods open. A caller holds no QSBR-protected pointer
 * across a single-op read or write, as at a yield.
 *
 * Lifetime: the minting task's channel pool owns the handle
 * (velo_chan_pool_hold), with a channel's contract: a borrower (a spawned
 * child, a placed child on another scheduler) joins before the pool frees.
 * Every caller is a QSBR participant (a scheduler thread), as ptrie.h asks.
 */
#ifndef VELO_LANG_SHARED_COLL_H
#define VELO_LANG_SHARED_COLL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/chan.h" /* velo_chan_pool_t: the owning pool */

/** A shared collection handle (opaque; shared_coll.c). */
typedef struct velo_lang_shared velo_lang_shared_t;

/** The operator of an augmented assignment `d[k] op= v`
 *  (velo_lang_shared_update): the language's augmented operators. */
typedef enum velo_lang_shared_op {
    VELO_LANG_SHARED_OP_ADD,
    VELO_LANG_SHARED_OP_SUB,
    VELO_LANG_SHARED_OP_MUL,
    VELO_LANG_SHARED_OP_DIV, /* float only */
    VELO_LANG_SHARED_OP_FLOORDIV,
    VELO_LANG_SHARED_OP_MOD,
    VELO_LANG_SHARED_OP_POW,
    VELO_LANG_SHARED_OP_BITOR,  /* int only */
    VELO_LANG_SHARED_OP_BITAND, /* int only */
    VELO_LANG_SHARED_OP_BITXOR, /* int only */
    VELO_LANG_SHARED_OP_SHL,    /* int only */
    VELO_LANG_SHARED_OP_SHR,    /* int only */
} velo_lang_shared_op_t;

/** How a collection's key words reach its trie (§5.1), fixed at
 *  velo_lang_shared_new from the key's static type. */
typedef enum velo_lang_shared_keys {
    /** int, enum, char, bool: the int64 word is the path (no key stored). */
    VELO_LANG_SHARED_KEYS_WORD,
    /** str, bytes: a `const velo_cgstr *` word, hashed onto the path with a
     *  per-collection seed and compared by bytes. */
    VELO_LANG_SHARED_KEYS_STR,
} velo_lang_shared_keys_t;

/** How a shared Dict's value words are held, fixed at velo_lang_shared_new
 *  from the value's static type. */
typedef enum velo_lang_shared_values {
    /** int, float, bool, enum, char: the word is the value. */
    VELO_LANG_SHARED_VALUES_WORD,
    /** str, bytes: a `const velo_cgstr *` word. A store copies the string
     *  into the collection; a read (velo_lang_shared_find / _get_or) answers
     *  the collection's copy, valid only until the caller next passes a
     *  quiescent state (a yield, a park, or its next single-op read or
     *  write), so the caller copies it out at once (§3.1). */
    VELO_LANG_SHARED_VALUES_STR,
} velo_lang_shared_values_t;

/** A new, empty shared dict (@p is_set false) or set (true) whose keys are
 *  @p keys and values @p values (ignored for a set), owned by @p pool. NULL
 *  on OOM. */
velo_lang_shared_t *velo_lang_shared_new(velo_chan_pool_t *pool, bool is_set,
                                         velo_lang_shared_keys_t keys,
                                         velo_lang_shared_values_t values);

/** `d[k]`: store @p k's value in @p *out and return true, or return false
 *  when @p k is absent (the caller faults "key not found"). */
bool velo_lang_shared_find(const velo_lang_shared_t *s, int64_t k,
                           uint64_t *out);

/** `d.get(k, dflt)`: @p k's value, or @p dflt when it is absent. */
uint64_t velo_lang_shared_get_or(const velo_lang_shared_t *s, int64_t k,
                                 uint64_t dflt);

/** `d.setdefault(k, v)`: store @p k's value in @p *out, after storing @p v
 *  under @p k when it is absent, in ONE commit (in the collection's
 *  transaction block, a snapshot read and a buffered write). false on OOM
 *  (nothing written). */
bool velo_lang_shared_setdefault(velo_lang_shared_t *s, int64_t k, uint64_t v,
                                 uint64_t *out);

/** `k in d` / `x in s`. */
bool velo_lang_shared_contains(const velo_lang_shared_t *s, int64_t k);

/** `len(d)` / `len(s)` / `len(xs)` (a shared List's: its last index + 1, of
 *  one snapshot). */
int64_t velo_lang_shared_len(const velo_lang_shared_t *s);

/** `d[k] = v` (one acked commit; read-your-write) or `s.add(x)` (@p v is
 *  ignored). false on OOM. */
bool velo_lang_shared_store(velo_lang_shared_t *s, int64_t k, uint64_t v);

/** `del d[k]` / `s.remove(x)`: 1 when @p k was present and is removed, 0 when
 *  it was absent (the caller faults), -1 on OOM. */
int velo_lang_shared_remove(velo_lang_shared_t *s, int64_t k);

/** `d[k] op= v`: ONE atomic read-modify-write of @p k's value with the
 *  operand @p v (an int's word, or a float's when @p is_float), against the
 *  live root (DEC-68-6): no concurrent write is lost between the read and the
 *  store. The arithmetic is the language's (velo/lang/int_ops.h,
 *  float_ops.h), so it agrees with `x op= v` on a local.
 *  @return 0, or the velo_lang_fault_kind (velo/lang/faultmsg.h) the caller
 *          raises: KEY_NOT_FOUND (@p k absent), DIV_ZERO, MOD_ZERO,
 *          POW_NEG_EXP, OOM. A fault stores nothing. */
int velo_lang_shared_update(velo_lang_shared_t *s, int64_t k,
                            velo_lang_shared_op_t op, bool is_float,
                            uint64_t v);

/** `old op operand` on two value words (an int's, or a float's IEEE bits
 *  when @p is_float), the language's arithmetic: the one copy
 *  velo_lang_shared_update and a served Dict's owner (velo/lang/served.h)
 *  apply. @return 0 with the result in @p *out, or the fault kind: DIV_ZERO,
 *  MOD_ZERO, POW_NEG_EXP, SHIFT_RANGE. */
int velo_lang_shared_apply_word(velo_lang_shared_op_t op, bool is_float,
                                uint64_t old, uint64_t operand, uint64_t *out);

/* ---- bulk operations (docs/bulk-ops-dream.md) ---------------------------
 *
 * `s |= t`, `d.update(o)`, `s -= t`, `s &= t` with a PLAIN source, whose
 * entries the caller passes as word arrays (only read for the call). Each is
 * ONE commit on @p s (velo/collections/ptrie.h, "Bulk operations"): a reader
 * sees all of it or none. Inside the thread's open transaction on @p s the
 * store and the remove are buffered per key instead; the checker refuses the
 * intersection there (it reads every key of @p s). Each returns 0 or
 * VELO_LANG_FAULT_OOM, which writes nothing. */

/** `d |= o` / `d.update(o)` (@p values: each key's value word) or
 *  `s |= t` / `s.update(xs)` (@p values NULL): stores the @p n keys; a later
 *  duplicate key wins. */
int velo_lang_shared_store_many(velo_lang_shared_t *s, const int64_t *keys,
                                const uint64_t *values, size_t n);

/** `s -= t`: removes each of the @p n keys that is present. */
int velo_lang_shared_remove_many(velo_lang_shared_t *s, const int64_t *keys,
                                 size_t n);

/** `s &= t`: removes every key that is not among the @p n keys. */
int velo_lang_shared_intersect_many(velo_lang_shared_t *s, const int64_t *keys,
                                    size_t n);

/* ---- the snapshot walk (docs/bulk-ops-dream.md, B9 and B12) -------------
 *
 * `s.copy()`, and every non-mutating op, subset test or bulk source with a
 * shared operand, read the collection through ONE snapshot: a commit is seen
 * whole or not at all, however many keys it wrote. The caller copies each
 * entry into its own plain collection as it is visited. */

/** A walk's visit of one entry: its key word (an int-like key's int64, a str
 *  key's `const velo_cgstr *`) and a Dict's value word (a Set's is
 *  unspecified). A str word is the collection's copy, valid only for the
 *  visit, so the visitor copies it out. Returns false to stop the walk (the
 *  visitor's copy ran out of memory). */
typedef bool (*velo_lang_shared_visit_fn)(int64_t key, uint64_t value,
                                          void *ctx);

/** Visits every entry of one snapshot of @p s, int-like keys in ascending
 *  order, str keys in an order of their own. @p fn must not park, yield,
 *  read (a single-op read may report a quiescent state), write or walk a
 *  shared collection, or open a transaction; the checker
 *  refuses a walk inside a transaction block.
 *  @return 0, or VELO_LANG_FAULT_OOM when @p fn stopped the walk. */
int velo_lang_shared_walk(const velo_lang_shared_t *s,
                          velo_lang_shared_visit_fn fn, void *ctx);

/** How a shared List's element words are compared by velo_lang_shared_list_has.
 */
typedef enum velo_lang_shared_needle {
    /** int, bool, char, enum: the words are equal. */
    VELO_LANG_SHARED_NEEDLE_WORD,
    /** float: the words are doubles, compared with IEEE `==`. */
    VELO_LANG_SHARED_NEEDLE_FLOAT,
    /** str, bytes: the needle is a `const velo_cgstr *`, compared by bytes. */
    VELO_LANG_SHARED_NEEDLE_STR,
} velo_lang_shared_needle_t;

/** `xs[a:b]` on a shared List (step 1): visits the elements of ONE snapshot
 *  of @p s inside the slice window, in index order, as @ref
 *  velo_lang_shared_walk's visitor does (the key is the index). The window
 *  follows List's own slice rule against that snapshot's length: a missing
 *  bound is the start or the end, a negative bound counts back from the end,
 *  both clamp. Elements outside the window are never visited. The visitor's
 *  contract is velo_lang_shared_walk's.
 *  @return 0, or VELO_LANG_FAULT_OOM when @p fn stopped the walk. */
int velo_lang_shared_list_range(const velo_lang_shared_t *s, bool has_lo,
                                int64_t lo, bool has_hi, int64_t hi,
                                velo_lang_shared_visit_fn fn, void *ctx);

/** `v in xs` on a shared List: does ONE snapshot of @p s hold an element equal
 *  to @p needle? Compares in place (a str element is not copied out) and
 *  stops at the first match, in index order. @p visited, when not NULL,
 *  receives how many elements were compared. A negative-free read: the
 *  checker refuses it inside the List's transaction block.
 *  @return 1 when present, 0 when not. */
int velo_lang_shared_list_has(const velo_lang_shared_t *s,
                              velo_lang_shared_needle_t kind, uint64_t needle,
                              size_t *visited);

/* ---- shared List (docs/shared-collections-surface.md §2) ----------------
 *
 * A DENSE trie: the indices 0..n-1 are the keys (velo_ptrie_append), so no
 * length word is stored. Each call is one snapshot read or one commit, its
 * range decided against that snapshot (a negative index counts back from
 * its end, as a List's does); a value word is held as a shared Dict's
 * (velo_lang_shared_values_t): a str element read is valid until the caller
 * next passes a quiescent state, so it copies it out at once, and a popped
 * one is the caller's own reference until velo_lang_shared_list_release.
 * Each returns 0 or the velo_lang_fault_kind (velo/lang/faultmsg.h)
 * the caller raises, with List's own fault: nothing is written on a fault.
 * Inside the List's transaction block (DEC-68-31) `xs[i]`, `xs[i] = v` and
 * `xs[i] op= v` read the block's snapshot (recorded, so validated at the
 * commit) and the writes are buffered; a negative index there faults
 * TXN_NEGATIVE_INDEX (it would read the length); an append is deferred to
 * the commit, where it takes the next index of the root it publishes on;
 * the checker refuses pop and len there. */

/** A new, empty shared List whose elements are held as @p values, owned by
 *  @p pool. NULL on OOM. */
velo_lang_shared_t *velo_lang_shared_list_new(velo_chan_pool_t *pool,
                                              velo_lang_shared_values_t values);

/** `xs[i]`: the element in @p *out, or INDEX_RANGE. */
int velo_lang_shared_list_get(const velo_lang_shared_t *s, int64_t i,
                              uint64_t *out);

/** `xs[i] = v`: replaces the element (never inserts), or
 *  LIST_SETINDEX_RANGE; OOM. */
int velo_lang_shared_list_set(velo_lang_shared_t *s, int64_t i, uint64_t v);

/** `xs.append(v)`: @p v at the next index; OOM. */
int velo_lang_shared_list_append(velo_lang_shared_t *s, uint64_t v);

/** `xs[i] op= v` on a List of int or float: ONE atomic read-modify-write
 *  of the element at @p i, as velo_lang_shared_update computes it, the
 *  range decided against the root it commits on (never an insert); in the
 *  block, a validated read of index @p i and a buffered replace.
 *  @return 0, or INDEX_RANGE, TXN_NEGATIVE_INDEX (in the block), DIV_ZERO,
 *          MOD_ZERO, POW_NEG_EXP, SHIFT_RANGE, OOM. A fault stores
 *          nothing. */
int velo_lang_shared_list_update(velo_lang_shared_t *s, int64_t i,
                                 velo_lang_shared_op_t op, bool is_float,
                                 uint64_t v);

/** `xs.extend(ys)`: the @p n element words of @p values at consecutive
 *  indices after the last, in ONE commit (velo_ptrie_append_many); in the
 *  block, deferred like @p n appends. OOM, which writes nothing. */
int velo_lang_shared_list_extend(velo_lang_shared_t *s, const uint64_t *values,
                                 size_t n);

/** `xs.pop()`: removes the last element into @p *out, or LIST_POP_EMPTY;
 *  OOM. A str element's word is the caller's own reference: the caller
 *  copies it out, then releases it with velo_lang_shared_list_release. */
int velo_lang_shared_list_pop(velo_lang_shared_t *s, uint64_t *out);

/** Drops the reference a popped element's word @p word holds (a no-op for a
 *  List of scalars). */
void velo_lang_shared_list_release(const velo_lang_shared_t *s, uint64_t word);

/* ---- the transaction block (§4) ---------------------------------------
 *
 * `with d.transaction():` runs its body between velo_lang_shared_txn_begin
 * and velo_lang_shared_txn_commit, on one THREAD: the checker refuses a body
 * that can park or yield (§4.2 rule 1), so the thread's open transaction is
 * the running task's. While it is open, every operation above on ITS
 * collection reads the block's snapshot (its own writes first) and buffers
 * its writes, recording every read for validation, an absent key included
 * (§4.1, DEC-68-18); `d[k] op= v` is such a read plus a buffered write. The
 * checker refuses an operation on any other collection in the body, and
 * `len`. Nothing is published until the commit. */

/** Opens the calling thread's transaction on @p s, or re-opens the one a
 *  conflicting commit left (the re-run; after one conflict it holds the
 *  collection's commit gate, §7.1, so it cannot lose again). Opening may
 *  report the thread quiescent (velo/qsbr.h): the caller holds nothing read
 *  from a shared collection across it.
 *  @return 0, or the velo_lang_fault_kind to raise (OOM). */
int velo_lang_shared_txn_begin(velo_lang_shared_t *s);

/** Validates every read of the open transaction and publishes its writes
 *  in one commit. @p *committed false: something it read has changed;
 *  nothing was written and the caller re-runs the body from
 *  velo_lang_shared_txn_begin.
 *  @return 0, or the velo_lang_fault_kind to raise (OOM: nothing was
 *          written and the transaction is closed). */
int velo_lang_shared_txn_commit(bool *committed);

/** Discards the calling thread's transaction, open or left for a re-run,
 *  releasing the commit gate if it holds it: the ABORT of a body left by
 *  `!`, `fail` or a fault. A no-op when there is none. */
void velo_lang_shared_txn_abort(void);

#endif /* VELO_LANG_SHARED_COLL_H */
