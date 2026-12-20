/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file cgkeyed.h
 * @brief THE ONE keyed-container library both backends call (*
 * docs/vm-native-layouts-design.md §4.5).
 *
 * A keyed container -- a set, or a dict's KEY column -- is a @ref velo_list_i64
 * body: insertion-ordered 8-byte SLOTS (an int, or a pointer cast into the
 * slot), each element's CACHED hash in a parallel array, and an
 * open-addressing INDEX over the two (linear probing, power-of-two capacity,
 * at most 3/4 full, no tombstones -- a remove empties its slot by backward
 * shift; see velo_cgkeyed_remove for the index's stored positions). The C
 * backend emits these bodies directly; the VM's set/dict objects embed one
 * inline behind their own header (set.h, dict.h). Probe, add, remove and the
 * hash-carrying append are the functions below, so the two backends run the
 * SAME probe over the same layout and cannot drift.
 *
 * THE COUNT RULE, held here by construction rather than restated
 * per backend: an element's hash runs EXACTLY ONCE per add / lookup / remove,
 * on the QUERY; equality runs only against a stored element whose cached hash
 * EQUALS the query's, in INSERTION ORDER, stopping at the first match, as
 * `eq(stored, query)`; growth, a remove and the hash-carrying append (a
 * crossing copy) run neither. Equal hashes share a home slot, and linear
 * probing with no tombstones places them along the chain in insertion order
 * (a rebuild re-places the survivors in order; a remove's backward shift
 * moves entries only towards their home, never past one another), so the
 * probe visits them in insertion order whatever the index capacity is.
 *
 * HOW AN ELEMENT IS HASHED AND COMPARED is the caller's, through an explicit
 * @ref velo_cgkeyed_ops record -- the VM passes callbacks that run a struct's
 * `__hash__`/`__eq__` in a sub-VM (or its scalar key rules); the emitted C
 * passes trampolines over the struct's generated dunders. An INT-like key
 * (int/bool/enum/char, or a pointer as identity) has ONE rule set here,
 * velo_cgkeyed_int_ops, which both backends pass. Nothing here
 * is thread-local, and nothing here decides what a failure MEANS: a callback
 * that faults returns false (its ctx holds why) and the operation returns
 * VELO_CGKEYED_FAULTED; an allocation that fails returns VELO_CGKEYED_OOM and
 * leaves the body untouched. Each backend raises those in its own contract:
 * the emitted C through velo_cgerr_latch_kind /
 * velo_cgalloc_die (cgobj.h), the VM as a positioned runtime fault.
 *
 * Allocation is velo_arena_alloc DIRECTLY (never cgobj.h's velo_cgalloc, whose
 * OOM arm needs cgrt.h's thread-local latch). A grown array abandons the old
 * one in the arena, freed when the arena is (the emitted task's arena, or the
 * VM container's own -- DEC-412-4 (b)).
 *
 * Dialect: ISO C11 `static inline`, every identifier `velo__`-prefixed so the
 * header can sit inside an emitted unit; depends on velo/arena.h only -- never
 * cgrt.h (thread-local latches) and never value.h (the VM's tagged slot), both
 * enforced by scripts/check-header-weight.sh.
 */
#ifndef VELO_LANG_CGKEYED_H
#define VELO_LANG_CGKEYED_H

#include <assert.h>    /* velo_cgkeyed__home's VELO_CGKEYED_CHECK */
#include <stdatomic.h> /* velo_hash_keyed_seen's relaxed load and store */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "velo/arena.h" /* velo_arena_t + velo_arena_alloc */
#include "velo/hashkey.h" /* velo_hash_state, velo_hash_container_key, velo_hash_siphash13_i64 */
#include "velo/lang/int_ops.h" /* islice_at, iadd, fsum_step/_done, the int hash */

/** A list of 8-byte slots -- the native `List[int]`/`List[<ptr>]` and, with
 *  its hash and index columns, the body of every keyed container. */
typedef struct velo_list_i64 {
    /** The slots (native: the task arena; the VM: the heap): positions
     *  [0, velo__len) are live. */
    int64_t *velo__items;
    /** Live slots; at most @c velo__cap. */
    int64_t velo__len;
    /** Allocated slots: a plain append at len == cap grows the body (a keyed
     *  body may reclaim its front slack instead). */
    int64_t velo__cap;
    /** A KEYED body's per-element CACHED hash, parallel to velo__items;
     * NULL for every plain list. Written only by the
     *  functions below. */
    int64_t *velo__hashes;
    /** A KEYED body's open-addressing index (each slot -1 or an element
     *  position plus the index's offset); NULL / 0 for a plain list and for a
     *  keyed body that has never held an element. A body emptied by removes
     *  keeps its index, and with it its version. Maintained by every keyed
     * append and remove (DEC-412-12). Its header (version, front slack, offset)
     * sits just before it, see VELO_CGKEYED_INDEX_HEADER. */
    int64_t *velo__index;
    /** Index slots, a power of two; 0 with a NULL index. */
    int64_t velo__index_cap;
} velo_list_i64;

/* THE KEYED INDEX HEADER: three int64 slots allocated just BEFORE the
 * index's first slot, and nowhere else (only velo_cgkeyed__index_alloc makes
 * an index). Slot -3 is the body's STRUCTURAL VERSION, bumped by every keyed
 * append and remove (never by a value update in place), so a `for` over a
 * Dict or Set compares it with the one it saw at entry (cgobj.h
 * velo_cgiter_same); slot -2 is the body's front SLACK, whose top bit
 * (VELO_CGKEYED_KEYED_BIT) says the index is KEYED, and slot -1 the OFFSET
 * added to every stored position (see velo_cgkeyed_remove). A keyed index
 * (the CONTAINER level, or a body the probe guard re-keyed) has three more
 * slots before those: -6 the guard's last re-key length, -5 and -4 the
 * PLACEMENT KEY (velo_cgkeyed__home); an unkeyed one pays for none of them,
 * nor does a plain list, which has no index. Reach a field only through its
 * accessor. */
enum { VELO_CGKEYED_INDEX_HEADER = 3, VELO_CGKEYED_KEY_HEADER = 3 };

/** The slack word's KEYED flag; the slack itself is far below it. */
#define VELO_CGKEYED_KEYED_BIT ((int64_t)1 << 62)

/** The version slot of a non-NULL keyed index. */
static inline int64_t *
velo_cgkeyed_ver_at(int64_t *velo__index)
{
    return &velo__index[-3];
}

/** The front slack of a non-NULL keyed index. */
static inline int64_t
velo_cgkeyed_slack(const int64_t *velo__index)
{
    return velo__index[-2] & ~VELO_CGKEYED_KEYED_BIT;
}

/** Set the front slack of a non-NULL keyed index, keeping its KEYED flag. */
static inline void
velo_cgkeyed_set_slack(int64_t *velo__index, int64_t velo__slack)
{
    velo__index[-2] = (velo__index[-2] & VELO_CGKEYED_KEYED_BIT) | velo__slack;
}

/** Whether a non-NULL index carries a placement key. */
static inline bool
velo_cgkeyed_keyed(const int64_t *velo__index)
{
    return (velo__index[-2] & VELO_CGKEYED_KEYED_BIT) != 0;
}

/* Whether a keyed index may exist (velo_hash_keyed_seen). A relaxed load is
 * enough: the flag is set before the keyed index it announces is stored into
 * its body, and a body reaches another thread only through a synchronising
 * handoff (a channel, a spawn, a join), which carries the flag with it. A
 * re-key happens only on an insert, never under a concurrent reader. */
static inline bool
velo_cgkeyed__seen(void)
{
    return atomic_load_explicit(&velo_hash_keyed_seen, memory_order_relaxed);
}

/* Announce a keyed index, before it is stored into its body. Written once:
 * later calls only read, so the line stays shared between threads. */
static inline void
velo_cgkeyed__mark_seen(void)
{
    if (!velo_cgkeyed__seen()) {
        atomic_store_explicit(&velo_hash_keyed_seen, true,
                              memory_order_relaxed);
    }
}

/** The placement-key words (two) of a KEYED index. */
static inline int64_t *
velo_cgkeyed_pkey_at(int64_t *velo__index)
{
    return &velo__index[-5];
}

/** The placement-key words of a KEYED index, to read. */
static inline const int64_t *
velo_cgkeyed_pkey(const int64_t *velo__index)
{
    return &velo__index[-5];
}

/** The probe guard's last re-key length of a KEYED index, to read. */
static inline int64_t
velo_cgkeyed_guard_len(const int64_t *velo__index)
{
    return velo__index[-6];
}

/** The probe guard's last re-key length (0: never) of a KEYED index. */
static inline int64_t *
velo_cgkeyed_guard_at(int64_t *velo__index)
{
    return &velo__index[-6];
}

/** The position-offset slot of a non-NULL keyed index. */
static inline int64_t *
velo_cgkeyed_off_at(int64_t *velo__index)
{
    return &velo__index[-1];
}

/** The version a reader compares: @p velo__index must be NULL (0 is
 *  returned: an empty body) or an index velo_cgkeyed__index_alloc made. */
static inline uint64_t
velo_cgkeyed_ver(const int64_t *velo__index)
{
    return velo__index != NULL ? (uint64_t)velo__index[-3] : 0;
}

/* One more structural change to the body owning @p velo__index. */
static inline void
velo_cgkeyed__bump(int64_t *velo__index)
{
    int64_t *velo__v = velo_cgkeyed_ver_at(velo__index);
    *velo__v = (int64_t)((uint64_t)*velo__v + 1);
}

/* The ONE place an index is allocated: @p velo__cap slots behind a header
 * (VELO_CGKEYED_INDEX_HEADER), the version carried over from @p velo__old
 * (the index it replaces, or NULL), slack and offset zero. It is KEYED, with
 * the key header before it, when @p velo__rekey (the probe guard) or at the
 * CONTAINER level (a fresh key: a copy, a merge or a crossing builds its own
 * index, so it places under its own key), or when @p velo__old is keyed (its
 * key and guard length carried: growth keeps keyedness). NULL on OOM. */
static inline int64_t *
velo_cgkeyed__index_alloc(velo_arena_t *velo__arena, int64_t velo__cap,
                          const int64_t *velo__old, bool velo__rekey)
{
    bool velo__fresh =
        velo__rekey || velo_hash_state.level == VELO_HASH_CONTAINER;
    bool velo__carry =
        !velo__fresh && velo__old != NULL && velo_cgkeyed_keyed(velo__old);
    size_t velo__head =
        VELO_CGKEYED_INDEX_HEADER +
        (velo__fresh || velo__carry ? VELO_CGKEYED_KEY_HEADER : 0);
    int64_t *velo__a = (int64_t *)velo_arena_alloc(
        velo__arena, ((size_t)velo__cap + velo__head) * sizeof(int64_t));
    if (velo__a == NULL) {
        return NULL;
    }
    int64_t *velo__x = velo__a + velo__head;
    velo__x[-2] = 0;
    if (velo__fresh) {
        velo_cgkeyed__mark_seen();
        uint64_t velo__k0 = 0;
        uint64_t velo__k1 = 0;
        velo_hash_container_key(velo__x, &velo__k0, &velo__k1);
        velo_cgkeyed_pkey_at(velo__x)[0] = (int64_t)velo__k0;
        velo_cgkeyed_pkey_at(velo__x)[1] = (int64_t)velo__k1;
        *velo_cgkeyed_guard_at(velo__x) =
            velo__old != NULL && velo_cgkeyed_keyed(velo__old)
                ? velo_cgkeyed_guard_len(velo__old)
                : 0;
        velo__x[-2] = VELO_CGKEYED_KEYED_BIT;
    } else if (velo__carry) {
        *velo_cgkeyed_guard_at(velo__x) = velo_cgkeyed_guard_len(velo__old);
        velo_cgkeyed_pkey_at(velo__x)[0] = velo_cgkeyed_pkey(velo__old)[0];
        velo_cgkeyed_pkey_at(velo__x)[1] = velo_cgkeyed_pkey(velo__old)[1];
        velo__x[-2] = VELO_CGKEYED_KEYED_BIT;
    }
    *velo_cgkeyed_ver_at(velo__x) = (int64_t)velo_cgkeyed_ver(velo__old);
    *velo_cgkeyed_off_at(velo__x) = 0;
    return velo__x;
}

/* THE HOME SLOT of cached hash @p velo__h in @p velo__index (masked by the
 * caller): the hash itself while the index is unkeyed, else SipHash-1-3 of
 * it under the index's placement key, so the slot a key lands on depends on
 * a key that never leaves this container. Every probe and placement starts
 * here; iteration never reads it (insertion order). Until the process has a
 * keyed index (velo_cgkeyed__seen) the index's header is not read at all.
 * Under VELO_CGKEYED_CHECK (a Debug build of the tree, the codegen-parity
 * flags) an index keyed while the flag is clear, born anywhere but
 * velo_cgkeyed__index_alloc, fails an assert. */
static inline uint64_t
velo_cgkeyed__home(const int64_t *velo__index, int64_t velo__h)
{
#if defined(VELO_CGKEYED_CHECK)
    assert(velo_cgkeyed__seen() || !velo_cgkeyed_keyed(velo__index));
#endif
#if defined(__GNUC__) || defined(__clang__)
    if (__builtin_expect(!velo_cgkeyed__seen(), 1) ||
        __builtin_expect(!velo_cgkeyed_keyed(velo__index), 1)) {
#else
    if (!velo_cgkeyed__seen() || !velo_cgkeyed_keyed(velo__index)) {
#endif
        return (uint64_t)velo__h;
    }
    return (uint64_t)velo_hash_siphash13_i64(
        (uint64_t)velo_cgkeyed_pkey(velo__index)[0],
        (uint64_t)velo_cgkeyed_pkey(velo__index)[1], velo__h);
}

/** The list header's size: a plain list pays for no version. */
_Static_assert(sizeof(velo_list_i64) == 6 * sizeof(int64_t),
               "velo_list_i64 grew: the keyed version lives in the index "
               "allocation, not the header");

/** A float's 8-byte SLOT: its IEEE-754 bits, reinterpreted (never converted),
 *  so -0.0, NaN payloads and infinities round-trip exactly. THE ONE copy both
 *  backends use: the emitted C's float list element / dict value, and the VM
 *  dict's value column (dict.h). */
static inline int64_t
velo_cg_f64_to_slot(double velo__v)
{
    union {
        double velo__d;
        int64_t velo__i;
    } velo__u;
    velo__u.velo__d = velo__v;
    return velo__u.velo__i;
}

/** The inverse of velo_cg_f64_to_slot. */
static inline double
velo_cg_slot_to_f64(int64_t velo__s)
{
    union {
        double velo__d;
        int64_t velo__i;
    } velo__u;
    velo__u.velo__i = velo__s;
    return velo__u.velo__d;
}

/** `sum(xs, start)` over an int body (a List[int] or a Set[int]): left to
 *  right from @p velo__start with the int `+`'s wrap (velo_lang_iadd). THE
 *  ONE copy both backends call on the same slot layout. */
static inline int64_t
velo_cglist_sum_i64(const velo_list_i64 *velo__l, int64_t velo__start)
{
    int64_t velo__acc = velo__start;
    for (int64_t velo__k = 0; velo__k < velo__l->velo__len; velo__k++) {
        velo__acc = velo_lang_iadd(velo__acc, velo__l->velo__items[velo__k]);
    }
    return velo__acc;
}

/** velo_cglist_sum_i64 over a float body: left to right from @p velo__start,
 *  compensated by the Neumaier step (velo_lang_fsum_step, int_ops.h), so both
 *  backends agree bit for bit and `[1e16, 1.0, -1e16]` sums to 1.0. */
static inline double
velo_cglist_sum_f64(const velo_list_i64 *velo__l, double velo__start)
{
    double velo__acc = velo__start;
    double velo__comp = 0.0;
    for (int64_t velo__k = 0; velo__k < velo__l->velo__len; velo__k++) {
        velo_lang_fsum_step(&velo__acc, &velo__comp,
                            velo_cg_slot_to_f64(velo__l->velo__items[velo__k]));
    }
    return velo_lang_fsum_done(velo__acc, velo__comp);
}

/** `sum(xs, start)` over an int body (a List[int] or a Set[int]) with a
 *  FLOAT @p velo__start: each int converted to double, folded as
 *  velo_cglist_sum_f64 does. */
static inline double
velo_cglist_sum_i64_f64(const velo_list_i64 *velo__l, double velo__start)
{
    double velo__acc = velo__start;
    double velo__comp = 0.0;
    for (int64_t velo__k = 0; velo__k < velo__l->velo__len; velo__k++) {
        velo_lang_fsum_step(&velo__acc, &velo__comp,
                            (double)velo__l->velo__items[velo__k]);
    }
    return velo_lang_fsum_done(velo__acc, velo__comp);
}

/* --- the non-allocating LIST core (§12.3) ---
 *
 * Every line of a plain list operation that DECIDES AN ANSWER and allocates
 * nothing: the index rule, get/set/pop over a body, the element compares
 * behind `==`, the slice walk into a caller-sized destination, and the
 * growth-capacity rule. Growth itself stays each backend's thin wrapper
 * (native: velo_cgalloc from the task arena, cgobj.h; the VM: realloc), and
 * no function here reports a failure's MEANING -- a bound miss or an empty
 * pop returns false and the caller raises it in its own contract,
 * exactly as the keyed functions below do. */

/** The capacity a full body of capacity @p velo__cap grows to: 4 from empty,
 *  else doubling. THE one growth rule for a list body and a keyed body. */
static inline int64_t
velo_cglist_next_cap(int64_t velo__cap)
{
    return velo__cap > 0 ? velo__cap * 2 : 4;
}

/** Resolve the (possibly negative, Python-style) index @p velo__i against a
 *  body of length @p velo__len into @p velo__at. false (nothing written) when
 *  it is out of range. */
static inline bool
velo_cglist_index(int64_t velo__len, int64_t velo__i, int64_t *velo__at)
{
    if (velo__i < 0) {
        velo__i += velo__len;
    }
    if (velo__i < 0 || velo__i >= velo__len) {
        return false;
    }
    *velo__at = velo__i;
    return true;
}

/** `xs[i]`: slot @p velo__i (index rule above) of @p velo__l into
 *  @p velo__out. false (nothing written) when out of range. */
static inline bool
velo_cglist_get_slot(const velo_list_i64 *velo__l, int64_t velo__i,
                     int64_t *velo__out)
{
    int64_t velo__at;
    if (!velo_cglist_index(velo__l->velo__len, velo__i, &velo__at)) {
        return false;
    }
    *velo__out = velo__l->velo__items[velo__at];
    return true;
}

/** `xs[i] = v`: store slot @p velo__v at @p velo__i (index rule above) of
 *  @p velo__l. false (nothing written) when out of range. */
static inline bool
velo_cglist_set_slot(velo_list_i64 *velo__l, int64_t velo__i, int64_t velo__v)
{
    int64_t velo__at;
    if (!velo_cglist_index(velo__l->velo__len, velo__i, &velo__at)) {
        return false;
    }
    velo__l->velo__items[velo__at] = velo__v;
    return true;
}

/** `xs.pop()`: the last slot into @p velo__out, shrinking @p velo__l. false
 *  (nothing written, nothing shrunk) on an empty body. */
static inline bool
velo_cglist_pop_slot(velo_list_i64 *velo__l, int64_t *velo__out)
{
    if (velo__l->velo__len == 0) {
        return false;
    }
    velo__l->velo__len--;
    *velo__out = velo__l->velo__items[velo__l->velo__len];
    return true;
}

/** `xs.pop(i)`'s position (Python's rule): @p velo__i counts from the end when
 *  negative; true and the index in @p velo__at when it is in [0, @p velo__len),
 *  false when it misses. */
static inline bool
velo_cglist_pop_pos(int64_t velo__len, int64_t velo__i, int64_t *velo__at)
{
    if (velo__i < 0) {
        velo__i += velo__len; /* no overflow: velo__len >= 0 > velo__i */
    }
    if (velo__i < 0 || velo__i >= velo__len) {
        return false;
    }
    *velo__at = velo__i;
    return true;
}

/** `xs.pop(i)`: slot @p velo__at into @p velo__out and the later slots one
 *  place down; the removed slot's value is left in the vacated last slot, so
 *  a cell-kind body keeps one distinct cell per slot (pop_slot's dead cell).
 *  @p velo__at must come from velo_cglist_pop_pos. */
static inline void
velo_cglist_pop_at_slot(velo_list_i64 *velo__l, int64_t velo__at,
                        int64_t *velo__out)
{
    int64_t velo__v = velo__l->velo__items[velo__at];
    for (int64_t velo__k = velo__at; velo__k + 1 < velo__l->velo__len;
         velo__k++) {
        velo__l->velo__items[velo__k] = velo__l->velo__items[velo__k + 1];
    }
    velo__l->velo__len--;
    velo__l->velo__items[velo__l->velo__len] = velo__v;
    *velo__out = velo__v;
}

/** `xs.reverse()`: the slots in place. A pure slot permutation, so a cell-kind
 *  body keeps one distinct cell per slot. */
static inline void
velo_cglist_reverse(velo_list_i64 *velo__l)
{
    for (int64_t velo__a = 0, velo__b = velo__l->velo__len - 1;
         velo__a < velo__b; velo__a++, velo__b--) {
        int64_t velo__t = velo__l->velo__items[velo__a];
        velo__l->velo__items[velo__a] = velo__l->velo__items[velo__b];
        velo__l->velo__items[velo__b] = velo__t;
    }
}

/** `xs.clear()`: the length to zero. The slots stay as dead cells for the next
 *  store (pop_slot's rule). */
static inline void
velo_cglist_clear(velo_list_i64 *velo__l)
{
    velo__l->velo__len = 0;
}

/** `xs.index(x)` / `xs.count(x)` / `xs.remove(x)`'s element equality over the
 *  slots: true when slot @p velo__x equals the key slot @p velo__key. A scalar
 *  element compares by its raw slot, a float by IEEE value (NaN equals
 *  nothing), a str by bytes. */
typedef bool (*velo_cglist_eq_fn)(int64_t velo__x, int64_t velo__key);

/** The first position of @p velo__key in @p velo__l by @p velo__eq, or -1. */
static inline int64_t
velo_cglist_index_of(const velo_list_i64 *velo__l, velo_cglist_eq_fn velo__eq,
                     int64_t velo__key)
{
    for (int64_t velo__k = 0; velo__k < velo__l->velo__len; velo__k++) {
        if (velo__eq(velo__l->velo__items[velo__k], velo__key)) {
            return velo__k;
        }
    }
    return -1;
}

/** How many slots of @p velo__l equal @p velo__key by @p velo__eq. */
static inline int64_t
velo_cglist_count_of(const velo_list_i64 *velo__l, velo_cglist_eq_fn velo__eq,
                     int64_t velo__key)
{
    int64_t velo__n = 0;
    for (int64_t velo__k = 0; velo__k < velo__l->velo__len; velo__k++) {
        velo__n += velo__eq(velo__l->velo__items[velo__k], velo__key) ? 1 : 0;
    }
    return velo__n;
}

/** `xs.sort()`'s order: true when slot @p velo__x sorts strictly before slot
 *  @p velo__y. Only `<` is asked (as Python's sort does), so a NaN float
 *  compares as neither. */
typedef bool (*velo_cglist_less_fn)(int64_t velo__x, int64_t velo__y);

/** `xs.sort(reverse=...)`: a STABLE bottom-up merge sort of the slots by
 *  @p velo__less, using @p velo__tmp (at least len slots) as scratch. A
 *  reverse sort swaps the comparison's operands, so equal elements keep their
 *  original order (Python's rule). A pure slot permutation. */
static inline void
velo_cglist_sort_slots(velo_list_i64 *velo__l, velo_cglist_less_fn velo__less,
                       bool velo__rev, int64_t *velo__tmp)
{
    int64_t velo__n = velo__l->velo__len;
    int64_t *velo__src = velo__l->velo__items;
    int64_t *velo__dst = velo__tmp;
    for (int64_t velo__w = 1; velo__w < velo__n; velo__w *= 2) {
        for (int64_t velo__lo = 0; velo__lo < velo__n;
             velo__lo += 2 * velo__w) {
            int64_t velo__mid =
                velo__lo + velo__w < velo__n ? velo__lo + velo__w : velo__n;
            int64_t velo__hi = velo__lo + 2 * velo__w < velo__n
                                   ? velo__lo + 2 * velo__w
                                   : velo__n;
            int64_t velo__i = velo__lo;
            int64_t velo__j = velo__mid;
            for (int64_t velo__k = velo__lo; velo__k < velo__hi; velo__k++) {
                bool velo__take_right =
                    velo__j < velo__hi &&
                    (velo__i >= velo__mid ||
                     (velo__rev
                          ? velo__less(velo__src[velo__i], velo__src[velo__j])
                          : velo__less(velo__src[velo__j],
                                       velo__src[velo__i])));
                velo__dst[velo__k] = velo__take_right ? velo__src[velo__j++]
                                                      : velo__src[velo__i++];
            }
        }
        int64_t *velo__sw = velo__src;
        velo__src = velo__dst;
        velo__dst = velo__sw;
    }
    if (velo__src != velo__l->velo__items) {
        memcpy(velo__l->velo__items, velo__src,
               (size_t)velo__n * sizeof(int64_t));
    }
}

/** `xs.insert(i, v)`'s position (Python's rule): @p velo__i counts from the
 *  end when negative, then clamps into [0, @p velo__len], so an insert never
 *  misses. */
static inline int64_t
velo_cglist_insert_pos(int64_t velo__len, int64_t velo__i)
{
    if (velo__i < 0) {
        velo__i += velo__len; /* no overflow: velo__len >= 0 > velo__i */
        if (velo__i < 0) {
            return 0;
        }
    }
    return velo__i > velo__len ? velo__len : velo__i;
}

/** The second half of an insert: the slot just appended (the last of
 *  @p velo__l) moves to @p velo__at, shifting the slots from there up by
 *  one. A pure slot rotation, so a cell-kind body keeps one distinct cell per
 *  slot. */
static inline void
velo_cglist_rotate_last_to(velo_list_i64 *velo__l, int64_t velo__at)
{
    int64_t velo__last = velo__l->velo__items[velo__l->velo__len - 1];
    for (int64_t velo__k = velo__l->velo__len - 1; velo__k > velo__at;
         velo__k--) {
        velo__l->velo__items[velo__k] = velo__l->velo__items[velo__k - 1];
    }
    velo__l->velo__items[velo__at] = velo__last;
}

/** Structural equality by the RAW slot -- an int-represented element (int,
 *  bool 0/1, enum, char) or a pointer as identity: same length, element-wise
 *  equal slots. */
static inline bool
velo_cglist_slots_eq(const velo_list_i64 *velo__a, const velo_list_i64 *velo__b)
{
    if (velo__a->velo__len != velo__b->velo__len) {
        return false;
    }
    for (int64_t velo__k = 0; velo__k < velo__a->velo__len; velo__k++) {
        if (velo__a->velo__items[velo__k] != velo__b->velo__items[velo__k]) {
            return false;
        }
    }
    return true;
}

/** Structural equality of FLOAT slots by DOUBLE VALUE, never by bits: a raw
 *  slot compare is bit equality, which diverges from IEEE equality on -0.0
 *  vs +0.0 (different bits, equal doubles) and NaN (equal bits, unequal
 *  doubles). The VM is the spec: [nan] != [nan], [-0.0] == [0.0]. */
static inline bool
velo_cglist_f64_slots_eq(const velo_list_i64 *velo__a,
                         const velo_list_i64 *velo__b)
{
    if (velo__a->velo__len != velo__b->velo__len) {
        return false;
    }
    for (int64_t velo__k = 0; velo__k < velo__a->velo__len; velo__k++) {
        if (velo_cg_slot_to_f64(velo__a->velo__items[velo__k]) !=
            velo_cg_slot_to_f64(velo__b->velo__items[velo__k])) {
            return false;
        }
    }
    return true;
}

/** `v in xs` by the RAW slot (an int-represented element: int, bool 0/1,
 *  enum, char): a linear scan, exact int64 compare. */
static inline bool
velo_cglist_contains_slot(const velo_list_i64 *velo__l, int64_t velo__v)
{
    for (int64_t velo__k = 0; velo__k < velo__l->velo__len; velo__k++) {
        if (velo__l->velo__items[velo__k] == velo__v) {
            return true;
        }
    }
    return false;
}

/** `v in xs` over FLOAT slots by DOUBLE VALUE (IEEE ==, as
 *  velo_cglist_f64_slots_eq): +0.0 matches -0.0, NaN matches nothing. */
static inline bool
velo_cglist_f64_contains(const velo_list_i64 *velo__l, double velo__v)
{
    for (int64_t velo__k = 0; velo__k < velo__l->velo__len; velo__k++) {
        if (velo_cg_slot_to_f64(velo__l->velo__items[velo__k]) == velo__v) {
            return true;
        }
    }
    return false;
}

/** The slice/copy walk: @p velo__n slots of @p velo__src, starting at
 *  @p velo__lo and stepping by @p velo__step (already normalised by
 *  velo_lang_slice_bounds / _count, int_ops.h), into the caller-sized
 *  @p velo__dst. A shallow slot copy -- an element's value, or a by-pointer
 *  element's pointer. */
static inline void
velo_cglist_walk(int64_t *velo__dst, const int64_t *velo__src, int64_t velo__lo,
                 int64_t velo__n, int64_t velo__step)
{
    /* The index per element (velo_lang_islice_at, int_ops.h),
     * never a trailing `k += step`: that advanced k once past the last
     * element, `1 + INT64_MAX` for xs[1::INT64_MAX] -- signed overflow. */
    for (int64_t velo__j = 0; velo__j < velo__n; velo__j++) {
        velo__dst[velo__j] =
            velo__src[velo_lang_islice_at(velo__lo, velo__step, velo__j)];
    }
}

/** The native `Dict[<int-slot key>, <slot>]`; a STRUCT-keyed dict uses the
 *  same storage with the keyed columns (velo__hashes, velo__index) live --
 *  its key column is a keyed body, viewed as a @ref velo_list_i64 through
 *  velo_cgkeyed_dict_view / velo_cgkeyed_dict_store. */
typedef struct velo_cgdict_ii {
    /** The key column, in insertion order: the @c velo__items of the keyed body
     *  velo_cgkeyed_dict_view hands the keyed operations. */
    int64_t *velo__keys;
    /** The value column, PARALLEL to the keys: same length and capacity, grown
     *  and compacted with them, so a key's position indexes it. */
    int64_t *velo__values;
    /** Entries (keys and values alike). */
    int64_t velo__len;
    /** Allocated entries of each column. */
    int64_t velo__cap;
    /** The keys' cached hashes, as @ref velo_list_i64 keeps them. */
    int64_t *velo__hashes;
    /** The open-addressing index over the keys, as @ref velo_list_i64 keeps
     *  it (header before slot 0). */
    int64_t *velo__index;
    /** Index slots, a power of two; 0 for a dict that never held a key. */
    int64_t velo__index_cap;
} velo_cgdict_ii;

/** What a keyed operation reports; the caller raises it in its own contract.
 */
typedef enum velo_cgkeyed_rc {
    VELO_CGKEYED_OK = 0,
    VELO_CGKEYED_FAULTED, /**< a hash/eq callback failed; its ctx says why */
    VELO_CGKEYED_MISSING, /**< remove: the query is not a member */
    VELO_CGKEYED_OOM      /**< an allocation failed; the body is untouched */
} velo_cgkeyed_rc;

/** How an element is hashed and compared: the executor's own record, the same
 *  shape on both backends (DEC-412-3). @c velo__hash writes the hash of the
 *  element in @p slot; @c velo__eq answers `stored == query` (in that argument
 *  order -- a user `__eq__` runs as `stored.__eq__(query)`). Each returns
 *  false when the element's dunder faulted, the detail kept in @c velo__ctx.
 *  A NULL record or NULL function is a fault, never a crash. */
typedef struct velo_cgkeyed_ops {
    bool (*velo__hash)(void *velo__ctx, int64_t velo__slot, int64_t *velo__out);
    bool (*velo__eq)(void *velo__ctx, int64_t velo__stored, int64_t velo__query,
                     bool *velo__out);
    void *velo__ctx;
} velo_cgkeyed_ops;

/** An optional column kept parallel to a keyed body's elements (a dict's
 *  values: the emitted C's int64 slots, the VM's 16-byte values). The body's
 *  grower grows it in the same arena and a remove compacts it; @c velo__base
 *  is updated in place, and the caller stores it back into its own typed
 *  field. */
typedef struct velo_cgkeyed_col {
    void *velo__base;
    size_t velo__size; /**< bytes per element */
} velo_cgkeyed_col;

/** THE INT-LIKE KEY HASH both backends use (velo_lang_hash_i64, the
 *  keyed-hash seam's int hash). An int-like key is every scalar that lives in
 * its slot as an integer -- int, bool (0/1), enum (its value), char (its code
 * point) -- and a pointer used as an identity key (the copy helpers' `seen`
 * maps). */
static inline int64_t
velo_cgkeyed_int_hash(int64_t velo__v)
{
    return velo_lang_hash_i64(velo__v);
}

/** A STRUCT key's TABLE hash on both backends: its `__hash__` result
 *  @p velo__dunder through the int-like hash at every keyed level, so a
 *  hand-written one (`return self.id`) is keyed like any int. At FAST, which
 *  has no key to hide it under, the result is the dunder's own value (no
 *  finaliser). `x.__hash__()` stays its own value. */
static inline int64_t
velo_cgkeyed_struct_hash(int64_t velo__dunder)
{
    if (velo_hash_state.level == VELO_HASH_FAST) {
        return velo__dunder;
    }
    return velo_cgkeyed_int_hash(velo__dunder);
}

/** THE COMPOSITE KEY combine both backends use
 *  (docs/composite-keys-design.md): fold position hash @p velo__h into the
 *  running @p velo__acc (start at VELO_CGKEYED_COMPOSITE_SEED), finished
 *  with velo_cgkeyed_int_hash. */
#define VELO_CGKEYED_COMPOSITE_SEED ((int64_t)0x2545F4914F6CDD1DLL)
static inline int64_t
velo_cgkeyed_combine(int64_t velo__acc, int64_t velo__h)
{
    return (int64_t)(((uint64_t)velo__acc ^ (uint64_t)velo__h) *
                     0x100000001b3ULL);
}

static inline bool
velo_cgkeyed__int_hash_cb(void *velo__ctx, int64_t velo__slot,
                          int64_t *velo__out)
{
    (void)velo__ctx;
    *velo__out = velo_cgkeyed_int_hash(velo__slot);
    return true;
}

static inline bool
velo_cgkeyed__int_eq_cb(void *velo__ctx, int64_t velo__stored,
                        int64_t velo__query, bool *velo__out)
{
    (void)velo__ctx;
    *velo__out = velo__stored == velo__query;
    return true;
}

/** The int-like key rules as an ops record (never faults; no ctx): the VM's
 *  record for every non-str scalar key kind and the emitted C's
 *  `Set[int]`/`Dict[int, V]` record alike (DEC-412-S2-2), so one hash and
 *  one probe serve both. Static storage, never NULL. */
static inline const velo_cgkeyed_ops *
velo_cgkeyed_int_ops(void)
{
    static const velo_cgkeyed_ops velo__ops = {
        velo_cgkeyed__int_hash_cb, velo_cgkeyed__int_eq_cb, (void *)0};
    return &velo__ops;
}

/** Hash @p velo__q once through @p velo__o. */
static inline velo_cgkeyed_rc
velo_cgkeyed_hash(const velo_cgkeyed_ops *velo__o, int64_t velo__q,
                  int64_t *velo__h)
{
    if (velo__o == NULL || velo__o->velo__hash == NULL ||
        !velo__o->velo__hash(velo__o->velo__ctx, velo__q, velo__h)) {
        return VELO_CGKEYED_FAULTED;
    }
    return VELO_CGKEYED_OK;
}

/** THE ONE PROBE: the position of @p velo__q (whose hash is @p velo__h) in
 *  @p velo__k, or -1, in @p velo__at. Runs @c velo__eq only against an element
 *  whose cached hash equals @p velo__h, in insertion order, first match wins
 *  (see the file comment). */
static inline velo_cgkeyed_rc
velo_cgkeyed_find_h(const velo_list_i64 *velo__k, int64_t velo__q,
                    int64_t velo__h, const velo_cgkeyed_ops *velo__o,
                    int64_t *velo__at)
{
    *velo__at = -1;
    if (velo__k->velo__index_cap == 0) {
        return VELO_CGKEYED_OK; /* never appended to: empty */
    }
    uint64_t velo__mask = (uint64_t)velo__k->velo__index_cap - 1;
    uint64_t velo__slot =
        velo_cgkeyed__home(velo__k->velo__index, velo__h) & velo__mask;
    int64_t velo__off = *velo_cgkeyed_off_at(velo__k->velo__index);
    while (velo__k->velo__index[velo__slot] != -1) {
        int64_t velo__ei = velo__k->velo__index[velo__slot] - velo__off;
        if (velo__k->velo__hashes[velo__ei] == velo__h) {
            bool velo__same = false;
            if (velo__o == NULL || velo__o->velo__eq == NULL ||
                !velo__o->velo__eq(velo__o->velo__ctx,
                                   velo__k->velo__items[velo__ei], velo__q,
                                   &velo__same)) {
                return VELO_CGKEYED_FAULTED;
            }
            if (velo__same) {
                *velo__at = velo__ei;
                return VELO_CGKEYED_OK;
            }
        }
        velo__slot = (velo__slot + 1) & velo__mask;
    }
    return VELO_CGKEYED_OK;
}

/** Hash @p velo__q ONCE, then probe (velo_cgkeyed_find_h). */
static inline velo_cgkeyed_rc
velo_cgkeyed_find(const velo_list_i64 *velo__k, int64_t velo__q,
                  const velo_cgkeyed_ops *velo__o, int64_t *velo__at)
{
    int64_t velo__h = 0;
    *velo__at = -1;
    velo_cgkeyed_rc velo__rc = velo_cgkeyed_hash(velo__o, velo__q, &velo__h);
    if (velo__rc != VELO_CGKEYED_OK) {
        return velo__rc;
    }
    return velo_cgkeyed_find_h(velo__k, velo__q, velo__h, velo__o, velo__at);
}

/* Place element @p velo__i into @p velo__index (capacity @p velo__cap, a
 * power of two with room) by its cached hash, stored as velo__i plus the
 * index's offset (velo_cgkeyed_off_at, see velo_cgkeyed_remove). Returns the
 * occupied slots it stepped over (the probe guard reads it). */
static inline int64_t
velo_cgkeyed__place(int64_t *velo__index, int64_t velo__cap,
                    const int64_t *velo__hashes, int64_t velo__i)
{
    uint64_t velo__mask = (uint64_t)velo__cap - 1;
    uint64_t velo__slot =
        velo_cgkeyed__home(velo__index, velo__hashes[velo__i]) & velo__mask;
    int64_t velo__steps = 0;
    while (velo__index[velo__slot] != -1) {
        velo__slot = (velo__slot + 1) & velo__mask;
        velo__steps++;
    }
    velo__index[velo__slot] = velo__i + *velo_cgkeyed_off_at(velo__index);
    return velo__steps;
}

/* Clear @p velo__index, zero its offset (its slack is the caller's) and
 * re-place elements [0, @p velo__n) in insertion order from their cached
 * hashes -- runs no callback. */
static inline void
velo_cgkeyed__reindex(int64_t *velo__index, int64_t velo__cap,
                      const int64_t *velo__hashes, int64_t velo__n)
{
    *velo_cgkeyed_off_at(velo__index) = 0;
    for (int64_t velo__s = 0; velo__s < velo__cap; velo__s++) {
        velo__index[velo__s] = -1;
    }
    for (int64_t velo__i = 0; velo__i < velo__n; velo__i++) {
        (void)velo_cgkeyed__place(velo__index, velo__cap, velo__hashes,
                                  velo__i);
    }
}

/* THE PROBE GUARD (docs/hash-flooding-design.md section 6): an insert
 * that stepped over more than this many occupied slots re-keys its body. */
enum { VELO_CGKEYED_PROBE_GUARD = 64, VELO_CGKEYED_PROBE_GUARD_PER_BIT = 16 };

/* The guard's limit for an index of @p velo__cap slots (a power of two):
 * VELO_CGKEYED_PROBE_GUARD plus VELO_CGKEYED_PROBE_GUARD_PER_BIT per bit of
 * the capacity, so it stays well above the longest run random keys build at
 * 3/4 load (it grows with log n: about 170 at 1.5M elements), and a body of
 * ordinary keys is practically never re-keyed (well under 1 in 10^4 bodies,
 * and then it only pays a SipHash per probe; 464 at 2^25 slots). */
static inline int64_t
velo_cgkeyed__guard_limit(int64_t velo__cap)
{
    int64_t velo__bits = 0;
    while (((int64_t)1 << velo__bits) < velo__cap) {
        velo__bits++;
    }
    return VELO_CGKEYED_PROBE_GUARD +
           VELO_CGKEYED_PROBE_GUARD_PER_BIT * velo__bits;
}

/* The guard's step, at any level: give @p velo__k a fresh KEYED index of
 * the same capacity and re-place its @p velo__n elements from their cached
 * hashes (no callback). A clustered run that came from the key breaks up; one
 * that came from EQUAL hashes (a program's constant `__hash__`) cannot, so a
 * keyed body re-keys again only once it has doubled since the last re-key
 * (slot -6), keeping the guard's work O(n) over the body's life. An OOM
 * leaves the body as it is: the insert already succeeded. */
static inline void
velo_cgkeyed__guard(velo_arena_t *velo__arena, velo_list_i64 *velo__k,
                    int64_t velo__n)
{
    int64_t *velo__old = velo__k->velo__index;
    int64_t velo__last =
        velo_cgkeyed_keyed(velo__old) ? velo_cgkeyed_guard_len(velo__old) : 0;
    if (velo__last != 0 && velo__n < 2 * velo__last) {
        return;
    }
    int64_t *velo__x = velo_cgkeyed__index_alloc(
        velo__arena, velo__k->velo__index_cap, velo__old, true);
    if (velo__x == NULL) {
        return;
    }
    *velo_cgkeyed_guard_at(velo__x) = velo__n;
    velo_cgkeyed_set_slack(velo__x, velo_cgkeyed_slack(velo__old));
    velo_cgkeyed__reindex(velo__x, velo__k->velo__index_cap,
                          velo__k->velo__hashes, velo__n);
    velo__k->velo__index = velo__x;
}

/** Append @p velo__slot with its KNOWN hash @p velo__h WITHOUT a probe -- for
 *  a new member the caller's own probe missed, or a copy of another body's
 *  (already distinct) members, which carries each cached hash and so runs no
 *  callback. Grows the element, hash, index and optional @p velo__col arrays
 *  together (elements from 4, doubling; the index from 8, kept <= 3/4 full,
 *  rebuilt from the cached hashes), or first moves a full body back over
 *  the front slack a remove left (see velo_cgkeyed_remove). Every allocation
 * happens before any write, so an OOM leaves the body and the column exactly as
 * they were. A body whose hashes are missing at len > 0 (never one these
 * functions built) is treated as hash 0 -- a total-function guard, not a
 * contract. */
static inline velo_cgkeyed_rc
velo_cgkeyed_append_hashed(velo_arena_t *velo__arena, velo_list_i64 *velo__k,
                           int64_t velo__slot, int64_t velo__h,
                           velo_cgkeyed_col *velo__col)
{
    int64_t velo__len = velo__k->velo__len;
    /* A full body with room freed at its front (velo_cgkeyed_remove) moves
     * back into it instead of growing, when that room is at least half its
     * length: a queue-like add-at-back, remove-at-front keeps one block. */
    int64_t velo__slack = velo__k->velo__index_cap > 0
                              ? velo_cgkeyed_slack(velo__k->velo__index)
                              : 0;
    bool velo__reclaim = velo__len >= velo__k->velo__cap && velo__slack > 0 &&
                         velo__slack * 2 >= velo__len;
    bool velo__grow = !velo__reclaim && (velo__len >= velo__k->velo__cap ||
                                         velo__k->velo__hashes == NULL);
    int64_t velo__nc = velo_cglist_next_cap(velo__k->velo__cap);
    while (velo__nc <= velo__len) {
        velo__nc *= 2;
    }
    int64_t velo__need = velo__len + 1;
    bool velo__reidx = velo__k->velo__index_cap == 0 ||
                       velo__need * 4 > velo__k->velo__index_cap * 3;
    int64_t velo__ic =
        velo__k->velo__index_cap == 0 ? 8 : velo__k->velo__index_cap * 2;
    while (velo__need * 4 > velo__ic * 3) {
        velo__ic *= 2;
    }
    int64_t *velo__ni = (int64_t *)0;
    int64_t *velo__nh = (int64_t *)0;
    void *velo__ncol = (void *)0;
    int64_t *velo__nx = (int64_t *)0;
    if (velo__grow) {
        velo__ni = (int64_t *)velo_arena_alloc(
            velo__arena, (size_t)velo__nc * sizeof(int64_t));
        velo__nh = (int64_t *)velo_arena_alloc(
            velo__arena, (size_t)velo__nc * sizeof(int64_t));
        if (velo__ni == NULL || velo__nh == NULL) {
            return VELO_CGKEYED_OOM;
        }
        if (velo__col != NULL) {
            velo__ncol = velo_arena_alloc(
                velo__arena, (size_t)velo__nc * velo__col->velo__size);
            if (velo__ncol == NULL) {
                return VELO_CGKEYED_OOM;
            }
        }
    }
    if (velo__reidx) {
        velo__nx = velo_cgkeyed__index_alloc(velo__arena, velo__ic,
                                             velo__k->velo__index, false);
        if (velo__nx == NULL) {
            return VELO_CGKEYED_OOM;
        }
    }
    /* Every allocation succeeded: commit. */
    if (velo__reclaim) {
        /* Elements keep their positions, so the index stays valid. */
        size_t velo__n = (size_t)velo__len;
        velo__k->velo__items -= velo__slack;
        velo__k->velo__hashes -= velo__slack;
        memmove(velo__k->velo__items, velo__k->velo__items + velo__slack,
                velo__n * sizeof(int64_t));
        memmove(velo__k->velo__hashes, velo__k->velo__hashes + velo__slack,
                velo__n * sizeof(int64_t));
        if (velo__col != NULL) {
            size_t velo__sz = velo__col->velo__size;
            char *velo__b =
                (char *)velo__col->velo__base - (size_t)velo__slack * velo__sz;
            memmove(velo__b, velo__b + (size_t)velo__slack * velo__sz,
                    velo__n * velo__sz);
            velo__col->velo__base = velo__b;
        }
        velo__k->velo__cap += velo__slack;
    }
    if (velo__grow || velo__reclaim) {
        velo__slack = 0;
    }
    if (velo__grow) {
        for (int64_t velo__j = 0; velo__j < velo__len; velo__j++) {
            velo__ni[velo__j] = velo__k->velo__items[velo__j];
            velo__nh[velo__j] = velo__k->velo__hashes != NULL
                                    ? velo__k->velo__hashes[velo__j]
                                    : 0;
        }
        if (velo__col != NULL) {
            if (velo__len > 0) {
                memcpy(velo__ncol, velo__col->velo__base,
                       (size_t)velo__len * velo__col->velo__size);
            }
            velo__col->velo__base = velo__ncol;
        }
        velo__k->velo__items = velo__ni;
        velo__k->velo__hashes = velo__nh;
        velo__k->velo__cap = velo__nc;
    }
    velo__k->velo__items[velo__len] = velo__slot;
    velo__k->velo__hashes[velo__len] = velo__h;
    velo__k->velo__len = velo__len + 1;
    if (velo__reidx) {
        velo__k->velo__index = velo__nx;
        velo__k->velo__index_cap = velo__ic;
        velo_cgkeyed_set_slack(velo__nx, velo__slack);
        velo_cgkeyed__reindex(velo__nx, velo__ic, velo__k->velo__hashes,
                              velo__len + 1);
    } else {
        velo_cgkeyed_set_slack(velo__k->velo__index, velo__slack);
        int64_t velo__steps =
            velo_cgkeyed__place(velo__k->velo__index, velo__k->velo__index_cap,
                                velo__k->velo__hashes, velo__len);
        if (velo__steps > VELO_CGKEYED_PROBE_GUARD &&
            velo__steps > velo_cgkeyed__guard_limit(velo__k->velo__index_cap)) {
            velo_cgkeyed__guard(velo__arena, velo__k, velo__len + 1);
        }
    }
    velo_cgkeyed__bump(velo__k->velo__index);
    return VELO_CGKEYED_OK;
}

/** Add @p velo__q: hash it ONCE, probe, and append it when absent. The
 *  member's position (existing or new) is written to @p velo__at, so a dict
 *  wrapper stores its value there. */
static inline velo_cgkeyed_rc
velo_cgkeyed_add(velo_arena_t *velo__arena, velo_list_i64 *velo__k,
                 int64_t velo__q, const velo_cgkeyed_ops *velo__o,
                 velo_cgkeyed_col *velo__col, int64_t *velo__at)
{
    int64_t velo__h = 0;
    *velo__at = -1;
    velo_cgkeyed_rc velo__rc = velo_cgkeyed_hash(velo__o, velo__q, &velo__h);
    if (velo__rc != VELO_CGKEYED_OK) {
        return velo__rc;
    }
    velo__rc =
        velo_cgkeyed_find_h(velo__k, velo__q, velo__h, velo__o, velo__at);
    if (velo__rc != VELO_CGKEYED_OK || *velo__at >= 0) {
        return velo__rc;
    }
    velo__rc = velo_cgkeyed_append_hashed(velo__arena, velo__k, velo__q,
                                          velo__h, velo__col);
    if (velo__rc == VELO_CGKEYED_OK) {
        *velo__at = velo__k->velo__len - 1;
    }
    return velo__rc;
}

/* The index slot that stores @p velo__pos for an element of hash
 * @p velo__h; the element is in the index. */
static inline uint64_t
velo_cgkeyed__slot_of(const velo_list_i64 *velo__k, int64_t velo__h,
                      int64_t velo__pos)
{
    uint64_t velo__mask = (uint64_t)velo__k->velo__index_cap - 1;
    uint64_t velo__slot =
        velo_cgkeyed__home(velo__k->velo__index, velo__h) & velo__mask;
    while (velo__k->velo__index[velo__slot] != velo__pos) {
        velo__slot = (velo__slot + 1) & velo__mask;
    }
    return velo__slot;
}

/* Empty index slot @p velo__s by BACKWARD SHIFT: each later entry of the run
 * whose home is not in (s, j] moves back into the hole, so every chain stays
 * gap-free (a probe still stops only at its end) and keeps its order. Reads
 * the cached hashes, so it runs before the element arrays move. */
static inline void
velo_cgkeyed__unplace(velo_list_i64 *velo__k, uint64_t velo__s)
{
    int64_t *velo__index = velo__k->velo__index;
    uint64_t velo__mask = (uint64_t)velo__k->velo__index_cap - 1;
    int64_t velo__off = *velo_cgkeyed_off_at(velo__index);
    uint64_t velo__j = velo__s;
    for (;;) {
        velo__j = (velo__j + 1) & velo__mask;
        int64_t velo__v = velo__index[velo__j];
        if (velo__v == -1) {
            break;
        }
        uint64_t velo__home =
            velo_cgkeyed__home(velo__index,
                               velo__k->velo__hashes[velo__v - velo__off]) &
            velo__mask;
        bool velo__stays = velo__s < velo__j
                               ? velo__home > velo__s && velo__home <= velo__j
                               : velo__home > velo__s || velo__home <= velo__j;
        if (!velo__stays) {
            velo__index[velo__s] = velo__v;
            velo__s = velo__j;
        }
    }
    velo__index[velo__s] = -1;
}

/* Re-store the index entries of elements [@p velo__lo, @p velo__hi), each
 * shifted by @p velo__d (+1 or -1) -- positions as stored, offset included.
 * Few elements are found by probing, in the order that never stores a
 * position another entry still holds (descending for +1; ascending for -1,
 * the safe convention); many by one pass over the index. */
static inline void
velo_cgkeyed__shift_entries(velo_list_i64 *velo__k, int64_t velo__lo,
                            int64_t velo__hi, int64_t velo__d)
{
    int64_t *velo__index = velo__k->velo__index;
    int64_t velo__off = *velo_cgkeyed_off_at(velo__index);
    int64_t velo__m = velo__hi - velo__lo;
    if (velo__m * 8 > velo__k->velo__index_cap) {
        for (int64_t velo__s = 0; velo__s < velo__k->velo__index_cap;
             velo__s++) {
            int64_t velo__v = velo__index[velo__s] - velo__off;
            if (velo__index[velo__s] != -1 && velo__v >= velo__lo &&
                velo__v < velo__hi) {
                velo__index[velo__s] += velo__d;
            }
        }
        return;
    }
    for (int64_t velo__n = 0; velo__n < velo__m; velo__n++) {
        int64_t velo__e =
            velo__d > 0 ? velo__hi - 1 - velo__n : velo__lo + velo__n;
        uint64_t velo__slot = velo_cgkeyed__slot_of(
            velo__k, velo__k->velo__hashes[velo__e], velo__e + velo__off);
        velo__index[velo__slot] += velo__d;
    }
}

/* Close the gap at element @p velo__at of cached hash @p velo__h (the element
 * is in the index): velo_cgkeyed_remove's mechanism, past its probe. Runs no
 * callback and allocates nothing. */
static inline void
velo_cgkeyed__remove_at(velo_list_i64 *velo__k, int64_t velo__at,
                        int64_t velo__h, velo_cgkeyed_col *velo__col)
{
    int64_t velo__off = *velo_cgkeyed_off_at(velo__k->velo__index);
    velo_cgkeyed__unplace(
        velo__k, velo_cgkeyed__slot_of(velo__k, velo__h, velo__at + velo__off));
    int64_t velo__head = velo__at;
    int64_t velo__tail = velo__k->velo__len - velo__at - 1;
    size_t velo__sz = velo__col != NULL ? velo__col->velo__size : 0;
    if (velo__head < velo__tail) {
        velo_cgkeyed__shift_entries(velo__k, 0, velo__at, 1);
        memmove(&velo__k->velo__items[1], &velo__k->velo__items[0],
                (size_t)velo__head * sizeof(int64_t));
        memmove(&velo__k->velo__hashes[1], &velo__k->velo__hashes[0],
                (size_t)velo__head * sizeof(int64_t));
        velo__k->velo__items++;
        velo__k->velo__hashes++;
        velo__k->velo__cap--;
        *velo_cgkeyed_off_at(velo__k->velo__index) = velo__off + 1;
        velo_cgkeyed_set_slack(velo__k->velo__index,
                               velo_cgkeyed_slack(velo__k->velo__index) + 1);
        if (velo__col != NULL) {
            char *velo__b = (char *)velo__col->velo__base;
            memmove(velo__b + velo__sz, velo__b, (size_t)velo__head * velo__sz);
            velo__col->velo__base = velo__b + velo__sz;
        }
    } else {
        velo_cgkeyed__shift_entries(velo__k, velo__at + 1, velo__k->velo__len,
                                    -1);
        memmove(&velo__k->velo__items[velo__at],
                &velo__k->velo__items[velo__at + 1],
                (size_t)velo__tail * sizeof(int64_t));
        memmove(&velo__k->velo__hashes[velo__at],
                &velo__k->velo__hashes[velo__at + 1],
                (size_t)velo__tail * sizeof(int64_t));
        if (velo__col != NULL && velo__tail > 0) {
            char *velo__b = (char *)velo__col->velo__base;
            memmove(velo__b + (size_t)velo__at * velo__sz,
                    velo__b + (size_t)(velo__at + 1) * velo__sz,
                    (size_t)velo__tail * velo__sz);
        }
    }
    velo__k->velo__len--;
    velo_cgkeyed__bump(velo__k->velo__index);
}

/** Remove @p velo__q: hash it ONCE, probe, then close the gap preserving
 *  insertion order (elements, hashes and @p velo__col together) -- no
 *  callback, no allocation, O(the shorter side of the gap).
 *
 *  The index has a header (VELO_CGKEYED_INDEX_HEADER): the OFFSET, added to
 *  every position it stores, and the body's front SLACK. A
 *  gap nearer the front closes by moving the elements before it up one and
 *  advancing the body's arrays (velo__items, velo__hashes, the column's
 *  base; velo__cap shrinks by one) and the offset and the slack by one, so
 *  the elements after it keep their stored positions; the next append that
 *  finds the body full moves it back over its slack when that is at least
 *  half its length. A gap nearer the back closes by moving the later
 *  elements down one. Either way only the moved side's index entries are
 *  re-stored, so draining in insertion order or in reverse costs O(1) per
 *  remove. The caller stores @p velo__col's base back (it may move). */
static inline velo_cgkeyed_rc
velo_cgkeyed_remove(velo_list_i64 *velo__k, int64_t velo__q,
                    const velo_cgkeyed_ops *velo__o,
                    velo_cgkeyed_col *velo__col)
{
    int64_t velo__at = -1;
    int64_t velo__h = 0;
    velo_cgkeyed_rc velo__rc = velo_cgkeyed_hash(velo__o, velo__q, &velo__h);
    if (velo__rc != VELO_CGKEYED_OK) {
        return velo__rc;
    }
    velo__rc =
        velo_cgkeyed_find_h(velo__k, velo__q, velo__h, velo__o, &velo__at);
    if (velo__rc != VELO_CGKEYED_OK) {
        return velo__rc;
    }
    if (velo__at < 0) {
        return VELO_CGKEYED_MISSING;
    }
    velo_cgkeyed__remove_at(velo__k, velo__at, velo__h, velo__col);
    return VELO_CGKEYED_OK;
}

/** `d.pop(k)`: hash @p velo__q once, probe, and on a hit take the entry out
 *  as velo_cgkeyed_remove does, giving the value slot of column @p velo__col
 *  (int64 slots) in *@p velo__val. MISSING leaves the body untouched. */
static inline velo_cgkeyed_rc
velo_cgkeyed_pop_key(velo_list_i64 *velo__k, int64_t velo__q,
                     const velo_cgkeyed_ops *velo__o,
                     velo_cgkeyed_col *velo__col, int64_t *velo__val)
{
    int64_t velo__at = -1;
    int64_t velo__h = 0;
    velo_cgkeyed_rc velo__rc = velo_cgkeyed_hash(velo__o, velo__q, &velo__h);
    if (velo__rc != VELO_CGKEYED_OK) {
        return velo__rc;
    }
    velo__rc =
        velo_cgkeyed_find_h(velo__k, velo__q, velo__h, velo__o, &velo__at);
    if (velo__rc != VELO_CGKEYED_OK) {
        return velo__rc;
    }
    if (velo__at < 0) {
        return VELO_CGKEYED_MISSING;
    }
    if (velo__col != NULL) {
        memcpy(velo__val,
               (const char *)velo__col->velo__base +
                   (size_t)velo__at * velo__col->velo__size,
               sizeof *velo__val);
    }
    velo_cgkeyed__remove_at(velo__k, velo__at, velo__h, velo__col);
    return VELO_CGKEYED_OK;
}

/** `s.pop()` / `d.popitem()`: take the LAST element (insertion order) out of
 *  the body: its slot in *@p velo__key and, with a column, its value slot in
 *  *@p velo__val (int64 slots). An empty body is MISSING. Runs no hash or eq
 *  callback and allocates nothing (the cached hash finds its index slot). */
static inline velo_cgkeyed_rc
velo_cgkeyed_pop_last(velo_list_i64 *velo__k, velo_cgkeyed_col *velo__col,
                      int64_t *velo__key, int64_t *velo__val)
{
    int64_t velo__at = velo__k->velo__len - 1;
    if (velo__at < 0) {
        return VELO_CGKEYED_MISSING;
    }
    *velo__key = velo__k->velo__items[velo__at];
    if (velo__col != NULL) {
        memcpy(velo__val,
               (const char *)velo__col->velo__base +
                   (size_t)velo__at * velo__col->velo__size,
               sizeof *velo__val);
    }
    velo_cgkeyed__remove_at(velo__k, velo__at, velo__k->velo__hashes[velo__at],
                            velo__col);
    return VELO_CGKEYED_OK;
}

/** `s.clear()` / `d.clear()`: every element out at once. The index is
 *  emptied (its version bumped, so a `for` over the body ends on the fault);
 *  the element, hash and value arrays stay allocated for the next appends.
 *  The index is emptied through the live entries when they are few against
 *  its capacity, so a clear costs what the container holds. */
static inline void
velo_cgkeyed_clear(velo_list_i64 *velo__k)
{
    if (velo__k->velo__len == 0) {
        return; /* nothing to clear: the shared OOM bodies are never written */
    }
    if (velo__k->velo__index != NULL) {
        if (velo__k->velo__len * 8 <= velo__k->velo__index_cap) {
            /* Few entries in a grown index: empty only their slots, so a
             * container reused for many small groups after one huge one
             * costs the live entries, not the capacity (no tombstones: the
             * live entries are the only occupied slots). */
            int64_t velo__off = *velo_cgkeyed_off_at(velo__k->velo__index);
            for (int64_t velo__e = 0; velo__e < velo__k->velo__len; velo__e++) {
                velo__k->velo__index[velo_cgkeyed__slot_of(
                    velo__k, velo__k->velo__hashes[velo__e],
                    velo__e + velo__off)] = -1;
            }
        } else {
            for (int64_t velo__s = 0; velo__s < velo__k->velo__index_cap;
                 velo__s++) {
                velo__k->velo__index[velo__s] = -1;
            }
        }
        velo_cgkeyed__bump(velo__k->velo__index);
    }
    velo__k->velo__len = 0;
}

/** A native dict's (velo_cgdict_ii) key column as a keyed body (by value). */
static inline velo_list_i64
velo_cgkeyed_dict_view(const velo_cgdict_ii *velo__d)
{
    velo_list_i64 velo__k;
    velo__k.velo__items = velo__d->velo__keys;
    velo__k.velo__len = velo__d->velo__len;
    velo__k.velo__cap = velo__d->velo__cap;
    velo__k.velo__hashes = velo__d->velo__hashes;
    velo__k.velo__index = velo__d->velo__index;
    velo__k.velo__index_cap = velo__d->velo__index_cap;
    return velo__k;
}

/** Store a (possibly grown) key-column view back into @p velo__d, with the
 *  value column @p velo__col it was grown together with. */
static inline void
velo_cgkeyed_dict_store(velo_cgdict_ii *velo__d, const velo_list_i64 *velo__k,
                        const velo_cgkeyed_col *velo__col)
{
    velo__d->velo__keys = velo__k->velo__items;
    velo__d->velo__len = velo__k->velo__len;
    velo__d->velo__cap = velo__k->velo__cap;
    velo__d->velo__hashes = velo__k->velo__hashes;
    velo__d->velo__index = velo__k->velo__index;
    velo__d->velo__index_cap = velo__k->velo__index_cap;
    velo__d->velo__values = (int64_t *)velo__col->velo__base;
}

#endif /* VELO_LANG_CGKEYED_H */
