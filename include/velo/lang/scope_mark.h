/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file scope_mark.h
 * @brief Scoped-pool marks for the bytecode VM (design in
 *        docs/scoped-pools-design.md §2.1).
 *
 * Every VM value pool is bump-discipline with a `count`, so a MARK is just
 * each pool's `count` and a REWIND frees what was minted after it
 * (`velo_lang_<kind>_pool_rewind`). For the other seven pools `count` is the
 * length of an `{items, count, cap}` array; the struct pool is an ARENA
 * whose `count` is its byte POSITION -- the same contract below, read
 * with "position" for "count". This header bundles the eight pools a
 * scope reclaims — the seven value pools (string, list, struct, dict, set,
 * range, array) plus the future pool — into one mark, and provides the
 * per-FRAME, depth-indexed slot table the VM's `SCOPE_MARK d` /
 * `SCOPE_REWIND d` will read and write.
 *
 * THE MARK/REWIND CONTRACT, stated once for every pool rewind:
 * - A mark is a `count` read earlier from the SAME pool; a rewind to it frees
 *   positions `[mark, count)` and keeps everything below it untouched. Nothing
 *   is allocated or freed by taking a mark.
 * - A rewind is a no-op when `mark >= count`. In particular a pool that was
 *   FREED (count reset to 0) since the mark — a Domain's drain-join frees the
 *   future pool — turns a later rewind into a no-op, or (once count has grown
 *   past the stale mark again) a release confined to objects minted after the
 *   free, still inside the scope: never a wrong free.
 * - The rewind checks nothing about reachability. The CALLER proves that no
 *   value minted past the mark is reachable after the rewind (the scope
 *   predicate, S1); the future pool alone adds a RUNTIME half — it releases
 *   only SETTLED cells (velo_lang_future_pool_rewind).
 * - The handle pools (file, socket, chan, closure, emit) are deliberately NOT
 *   part of a mark: a File or Socket a scope mints outlives the rewind with
 *   the task, and a scope that mints a channel or closure is declined.
 *
 * THE SLOT TABLE. A scope mark lives in a slot indexed by the loop's STATIC
 * nesting depth within its FRAME. `mark` OVERWRITES slot d, `rewind` reads
 * it, and NOTHING IS EVER POPPED — a frame exit discards the frame's slots
 * with the frame. (A dynamic push/pop stack was unbalanced by `continue`'s
 * jump back to the re-marking loop top and by a sync callee's `return`: the
 * design review's S4.) The table does not own its storage: the VM carves it
 * out of the frame's locals arena beside the frame's locals, so it is freed
 * by the same `locals_mark` rewind that ends the frame. A slot that has never
 * been marked holds the UNSET mark (every count `SIZE_MAX`), so rewinding it
 * is a no-op by the `mark >= count` rule rather than a rewind to zero.
 *
 * No consumer yet: S2 wires the VM opcodes, S3 the native backend (which uses
 * a velo_arena_mark_t plus one future-pool count instead of this bundle).
 */
#ifndef VELO_LANG_SCOPE_MARK_H
#define VELO_LANG_SCOPE_MARK_H

#include <stdbool.h>
#include <stddef.h>

/* The pools are only POINTED AT here, so their tags are forward-declared
 * rather than pulling eight value headers into every includer; scope_mark.c
 * includes the full definitions. */
struct velo_lang_array_pool;
struct velo_lang_dict_pool;
struct velo_lang_future_pool;
struct velo_lang_list_pool;
struct velo_lang_range_pool;
struct velo_lang_set_pool;
struct velo_lang_string_pool;
struct velo_lang_struct_pool;

/** One scope mark: each scoped pool's `count` when the scope was entered. */
typedef struct velo_lang_scope_mark {
    size_t string;
    size_t list;
    size_t structs; /* `struct` is a keyword */
    size_t dict;
    size_t set;
    size_t range;
    size_t array;
    size_t futures;
} velo_lang_scope_mark_t;

/**
 * The pools a scope mark covers, BORROWED (the VM's vm_state_t owns them).
 * A NULL member is skipped by both mark and rewind.
 */
typedef struct velo_lang_scope_pools {
    struct velo_lang_string_pool *string;
    struct velo_lang_list_pool *list;
    struct velo_lang_struct_pool *structs;
    struct velo_lang_dict_pool *dict;
    struct velo_lang_set_pool *set;
    struct velo_lang_range_pool *range;
    struct velo_lang_array_pool *array;
    struct velo_lang_future_pool *futures;
} velo_lang_scope_pools_t;

/**
 * Per-frame, depth-indexed scope-mark slots over CALLER-OWNED storage (see
 * the file comment). @c count is the number of slots — the frame's maximum
 * static loop-nesting depth.
 */
typedef struct velo_lang_scope_slots {
    velo_lang_scope_mark_t *slots;
    size_t count;
} velo_lang_scope_slots_t;

/** @brief The mark a never-marked slot holds: every count `SIZE_MAX`, so a
 *         rewind to it is a no-op. */
velo_lang_scope_mark_t velo_lang_scope_mark_unset(void);

/**
 * @brief Capture every pool's current `count` (no allocation). A NULL @p pools
 *        or a NULL member yields `SIZE_MAX` for that pool (a rewind to it is a
 *        no-op).
 */
velo_lang_scope_mark_t
velo_lang_scope_mark(const velo_lang_scope_pools_t *pools);

/**
 * @brief Rewind every pool to @p mark: the seven value pools free everything
 *        minted after their count, the future pool releases only its SETTLED
 *        cells past its count (velo_lang_future_pool_rewind). NULL-safe on
 *        both arguments and on every pool member.
 */
void velo_lang_scope_rewind(const velo_lang_scope_pools_t *pools,
                            const velo_lang_scope_mark_t *mark);

/**
 * @brief Initialise @p slots over @p storage (@p count marks, caller-owned;
 *        no allocation) and set every slot UNSET. NULL-safe; a NULL @p storage
 *        gives an empty table.
 */
void velo_lang_scope_slots_init(velo_lang_scope_slots_t *slots,
                                velo_lang_scope_mark_t *storage, size_t count);

/**
 * @brief `SCOPE_MARK depth`: overwrite slot @p depth with the pools' current
 *        mark.
 * @return false (and nothing written) when @p depth is outside the table or
 *         @p slots is NULL.
 */
bool velo_lang_scope_slots_mark(velo_lang_scope_slots_t *slots, size_t depth,
                                const velo_lang_scope_pools_t *pools);

/**
 * @brief `SCOPE_REWIND depth`: rewind the pools to slot @p depth's mark. The
 *        slot is NOT cleared — every later pass of the same loop rewinds to
 *        the same loop-entry mark, which is what re-examines a still-pending
 *        future (§2.1). An UNSET slot rewinds nothing.
 * @return false (and nothing rewound) when @p depth is outside the table or
 *         @p slots is NULL.
 */
bool velo_lang_scope_slots_rewind(const velo_lang_scope_slots_t *slots,
                                  size_t depth,
                                  const velo_lang_scope_pools_t *pools);

#endif /* VELO_LANG_SCOPE_MARK_H */
