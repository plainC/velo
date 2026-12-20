/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file range.h
 * @brief domain.velo lazy integer range (see range.c).
 *
 * `range(stop)` / `range(start, stop)` / `range(start, stop, step)` is a fixed,
 * IMMUTABLE, LAZY integer sequence: it stores only its {start, stop, step} and
 * generates each value on demand. `for i in range(1000000000000)` never
 * materialises a list — the loop's index slot counts iterations and each step
 * computes `start + i*step`, so no memory is allocated per element. Owned by a
 * per-run pool (like a list), so a VELO_LANG_RANGE value only borrows the
 * pointer. `len(range)` and `range[i]` are O(1).
 */
#ifndef VELO_LANG_RANGE_H
#define VELO_LANG_RANGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct velo_lang_range {
    const void *owner; /**< Minting pool (ownership/lifetime domain); a
                          deep-copy across a task boundary re-mints it. MUST be
                          first: the shared velo_lang_obj_header prefix
                          (object.h). */
    int64_t start;
    int64_t stop;
    int64_t step; /**< Non-zero. */
    /** A `for` header's own range (VELO_MAKE_RANGE_LOOP): the loop that
     *  runs it out frees it if it is still the pool's newest. */
    bool loop_owned;
};

typedef struct velo_lang_range_pool {
    struct velo_lang_range **items;
    size_t count;
    size_t cap;
} velo_lang_range_pool_t;

/** Allocate a range [start, stop) by @p step (step != 0), owned by @p pool.
 *  NULL on OOM. */
struct velo_lang_range *velo_lang_range_new(velo_lang_range_pool_t *pool,
                                            int64_t start, int64_t stop,
                                            int64_t step);

/** The number of values the range yields (0 if empty). O(1). */
int64_t velo_lang_range_len(const struct velo_lang_range *r);

/** The @p idx-th value (`start + idx*step`) into @p out; true if 0 <= idx < len
 *  (i.e. in range), false otherwise. */
bool velo_lang_range_at(const struct velo_lang_range *r, int64_t idx,
                        int64_t *out);

/** Release every range in the pool. NULL-safe. */
void velo_lang_range_pool_free(velo_lang_range_pool_t *pool);

/**
 * @brief Free every range minted at or after @p mark (pool
 *        positions `[mark, count)`) and set `count = mark`; @c cap and
 *        the pool's own array are KEPT. NULL-safe; a no-op when
 *        `mark >= count`.
 *
 * The scoped-pool rewind (velo/lang/scope_mark.h states the
 * mark/rewind contract once for all seven value pools). @p mark is a
 * `count` read earlier from the same pool; everything below it survives
 * byte-identical. The caller proves nothing minted past the mark is still
 * reachable — the rewind itself checks nothing.
 */
void velo_lang_range_pool_rewind(velo_lang_range_pool_t *pool, size_t mark);

/**
 * @brief Free @p r when a `for` header owns it (loop_owned) and it is still
 *        the pool's newest entry; otherwise leave it for the pool's rewind.
 *
 * A newer range (a generator's, or one made in the body) means the check
 * skips the free: a leak until the pool rewinds, never a wrong free. Called
 * by FOR_ITER at exhaustion and by POP_RANGE on a break or return edge.
 */
void velo_lang_range_release_loop(velo_lang_range_pool_t *pool,
                                  const struct velo_lang_range *r);

#endif /* VELO_LANG_RANGE_H */
