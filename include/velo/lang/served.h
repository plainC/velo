/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file served.h
 * @brief `served Dict[K, V]` (docs/owner-dict-design.md): a plain Dict held
 *        by ONE owner task and reached by messages, the ONE runtime library
 *        both backends call.
 *
 * Every op is one request and one reply. A caller posts a request
 * (@ref velo_lang_served_post), which hands it a fresh future, PARKS on that
 * future, and reads the answer with @ref velo_lang_served_take. The owner
 * applies the requests in arrival order, so every op is atomic, ops from one
 * task apply in its order, and a writer never retries.
 *
 * Keys and values are 8-byte slot words, as in velo/lang/shared_coll.h: an
 * int-like key or a word value is its int64 / IEEE bits, a str or bytes one
 * a `const velo_cgstr *`. A posted str is copied at once, so the caller's
 * string may die while it is parked.
 *
 * ### Memory (the write-heavy contract)
 * The Dict OWNS its entry storage: one malloc'd copy per stored str key and
 * per stored str value, outside every task's arena and region. An overwrite
 * frees the value it replaces, a delete frees the key and the value, and a
 * request leaves nothing behind once answered, so a Dict that is overwritten
 * or churned forever stays the size of its live entries. The table halves
 * when its live entries fall below an eighth of its slots (never below
 * @ref VELO_LANG_SERVED_MIN_SLOTS), and a rehash at the same size clears the
 * tombstones once they pass a quarter of the slots, so a Dict grown large
 * and emptied gives its table back and a refill reuses it. Only the owner
 * touches the table: no lock, no QSBR.
 *
 * ### Lifetime
 * The minting task's channel pool owns the handle
 * (@ref velo_chan_pool_hold), with a channel's contract: a borrower joins
 * before the pool frees, so NO post may follow the pool's release (the owner
 * may free the handle at any moment after it). The release CLOSES the Dict:
 * a request still queued fails and the owner ends. An owner the run
 * TERMINATES closes it the same way while the pool still holds it, so a
 * waiting caller never parks forever and every later post fails: a take
 * answers @ref VELO_LANG_FAULT_SERVED_STOPPED. An owner still parked when
 * its scheduler is FINALIZED is released without running its cleanup, so its
 * Dict is not freed, as for any task torn down parked.
 */
#ifndef VELO_LANG_SERVED_H
#define VELO_LANG_SERVED_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/chan.h"             /* velo_chan_pool_t: the owning pool */
#include "velo/lang/shared_coll.h" /* the key / value modes, the operators */
#include "velo/types.h"            /* velo_future_t */

/** The smallest table a served Dict shrinks to. */
#define VELO_LANG_SERVED_MIN_SLOTS 16u

/** A served Dict handle (opaque; served.c). */
typedef struct velo_lang_served velo_lang_served_t;

/** One op, the request's verb. */
typedef enum velo_lang_served_op {
    VELO_LANG_SERVED_GET,    /**< `d[k]`: KEY_NOT_FOUND when absent. */
    VELO_LANG_SERVED_GET_OR, /**< `d.get(k, v)`: v when absent. */
    VELO_LANG_SERVED_HAS,    /**< `k in d`: 0 or 1. */
    VELO_LANG_SERVED_LEN,    /**< `len(d)`. */
    VELO_LANG_SERVED_SET,    /**< `d[k] = v`. */
    VELO_LANG_SERVED_DEL,    /**< `del d[k]`: KEY_NOT_FOUND when absent. */
    VELO_LANG_SERVED_UPDATE, /**< `d[k] op= v`, one op: KEY_NOT_FOUND when
                                  absent, or the operator's own fault. */
} velo_lang_served_op_t;

/** How many operands an op of verb @p op takes, the handle included: 1 for
 *  LEN, 3 for SET, GET_OR and UPDATE (the value), else 2 (the key). Read by
 *  both backends' lowering. */
int velo_lang_served_operands(velo_lang_served_op_t op);

/** A new served Dict, NOT yet served: the caller owns it, may seed it
 *  (@ref velo_lang_served_seed) and then starts it
 *  (@ref velo_lang_served_start) or destroys it. NULL on OOM. */
velo_lang_served_t *velo_lang_served_create(velo_lang_shared_keys_t keys,
                                            velo_lang_shared_values_t values);

/** Store @p k -> @p v in a served Dict not yet started (the copy-in
 *  `served Dict[K, V](d)`); a str is copied. false on OOM. */
bool velo_lang_served_seed(velo_lang_served_t *s, uint64_t k, uint64_t v);

/** Hand @p s to @p pool and queue its owner task on the calling thread's
 *  scheduler. false on OOM or off a scheduler thread, and @p s is then
 *  destroyed. */
bool velo_lang_served_start(velo_lang_served_t *s, velo_chan_pool_t *pool);

/** @ref velo_lang_served_create then @ref velo_lang_served_start. NULL on
 *  failure. */
velo_lang_served_t *velo_lang_served_new(velo_chan_pool_t *pool,
                                         velo_lang_shared_keys_t keys,
                                         velo_lang_shared_values_t values);

/** Free a served Dict that was never started. NULL-safe. */
void velo_lang_served_destroy(velo_lang_served_t *s);

/**
 * @brief Post one op and return the future its answer resolves.
 *
 * @p k is the key (ignored by LEN), @p v the value (SET), the default
 * (GET_OR) or the operand (UPDATE, with @p aug and @p is_float; a word,
 * so never on a Dict of str values). A Dict whose owner stopped answers with
 * a failed future (see Lifetime: never after the pool's release). The future is
 * the caller's one reference: park on it, then read it with @ref
 * velo_lang_served_take and release it; a caller that abandons it releases it
 * unread.
 * @return NULL on OOM (nothing was posted).
 */
velo_future_t *velo_lang_served_post(velo_lang_served_t *s,
                                     velo_lang_served_op_t op,
                                     velo_lang_shared_op_t aug, bool is_float,
                                     uint64_t k, uint64_t v);

/**
 * @brief The answer of a RESOLVED future @p f from
 *        @ref velo_lang_served_post.
 *
 * A str answer's word points into storage @p f owns: copy it out before
 * releasing @p f.
 * @return 0 with the answer in @p *out (GET, GET_OR: the value; HAS: 0/1;
 *         LEN: the count; SET, DEL, UPDATE: 0), or the fault kind
 *         (velo/lang/faultmsg.h) the caller raises: KEY_NOT_FOUND, an
 *         operator's fault, OOM, or SERVED_STOPPED.
 */
int velo_lang_served_take(const velo_future_t *f, uint64_t *out);

/** The number of str copies every served Dict of the process holds (keys,
 *  values and unanswered requests): what the memory pins read. */
size_t velo_lang_served_live_strs(void);

/** The owner's table size of @p s, in slots: read only while no op is in
 *  flight (a test's quiet point). */
size_t velo_lang_served_slots(const velo_lang_served_t *s);

/** The longest an owner that found its stack empty polls it before it parks
 *  on the doorbell, in nanoseconds. */
#define VELO_LANG_SERVED_POLL_NS 2000u

/** The largest poll bound @ref velo_lang_served_set_poll_ns takes (10 s):
 *  a poll holds its thread, so an engine's shutdown waits it out. */
#define VELO_LANG_SERVED_POLL_MAX_NS 10000000000ULL

/** Set every owner's poll bound to @p ns (0 turns the poll off; the default
 *  is @ref VELO_LANG_SERVED_POLL_NS), clamped to
 *  @ref VELO_LANG_SERVED_POLL_MAX_NS, from any thread; an owner reads it at
 *  the start of each poll. */
void velo_lang_served_set_poll_ns(uint64_t ns);

/** How the owners' polls of the process ended (relaxed counters, read by
 *  the pins). A poll that found a request is not counted: that is the hot
 *  path. */
typedef struct velo_lang_served_poll_counts {
    uint64_t closed;     /**< The poll saw the Dict closed. */
    uint64_t other_work; /**< Its scheduler had other work: parked at once. */
    uint64_t timed_out;  /**< The bound passed with no request (a miss). */
    uint64_t skipped;    /**< Parked without polling (after misses). */
} velo_lang_served_poll_counts_t;

/** Copy the process's poll counts into @p out. */
void velo_lang_served_poll_counts(velo_lang_served_poll_counts_t *out);

#endif /* VELO_LANG_SERVED_H */
