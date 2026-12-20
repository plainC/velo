/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file cgdomain.h
 * @brief The C backend's SCOPE-DEADLINE runtime — `with Domain(<deadline>)`.
 *
 * A bounded Domain gives its block a deadline: every wait on a child inside it
 * parks with the remaining budget rather than flat, and on expiry the block's
 * children are CANCELLED and the block keeps draining unbounded — a cancelled
 * child still has to settle, and a block never outlives its children whatever
 * the clock says.
 *
 * A task may hold several scopes at once, so the emitted
 * owner carries one deadline per nursery slot and these two helpers answer the
 * two questions every wait asks: how long may I park, and what do I cancel when
 * that runs out.
 *
 * THESE MIRROR THE VM's `vm_scope_deadline` / `vm_scope_deadline_expire`
 * (src/velo/lang/vm.c) AND MUST KEEP AGREEING WITH THEM. They are a second
 * implementation rather than a shared one only because the shapes cannot be
 * unified — the VM's scopes are individually heap-allocated `vm_scope_t **`
 * (they need stable addresses, since a live nursery is linked into its owner's
 * chain), while the native side has contiguous arrays sized at compile time.
 * A silent disagreement between the two is this project's costliest defect
 * class, so the pins for it are VM/native PAIRS: a codegen-parity case alone
 * cannot see a deadline that never fires, because dropping it changes both
 * backends alike.
 *
 * SPLIT, not header-only. The two loop helpers are DECLARED here and defined in
 * cgdomain.c — they are called once per park rather than in an inner loop, and
 * one of them cancels nurseries, which does not belong in a header. Only
 * velo_cgdomain_remaining_ms stays `static inline`. region_pool is the
 * in-family precedent for that split; cgrt.h's arithmetic is the precedent for
 * what genuinely does belong inline.
 */
#ifndef VELO_LANG_CGDOMAIN_H
#define VELO_LANG_CGDOMAIN_H

#include <stdint.h>

#include "velo/nursery.h" /* velo_nursery_t * in velo_cgdomain_expire */

/**
 * @brief The TIGHTEST enclosing scope deadline: the earliest absolute deadline
 *        among the open scopes, or 0 when none is bounded.
 *
 * TIGHTEST, not innermost, and the distinction is load-bearing. An inner
 * unbounded block inside `with Domain(200ms)` must still be bounded by the
 * outer one — the innermost reading was written first on the VM side and a
 * review MEASURED what it meant: a 200ms scope containing an unbounded inner
 * block ran 3.010s, i.e. the bound was not a bound and could hang. A deadline
 * has to mean what it says whatever the block contains, which is how timeouts
 * compose everywhere else.
 *
 * @param deadlines Per-scope absolute deadlines in ns; 0 = that scope
 * unbounded.
 * @param n         Number of scope slots.
 * @return The earliest non-zero deadline, or 0 if every scope is unbounded.
 */
uint64_t velo_cgdomain_deadline(const uint64_t *deadlines, int n);

/**
 * @brief A deadline has EXPIRED: cancel the children of every scope from the
 *        innermost down to the OUTERMOST expired one, and clear those
 *        deadlines.
 *
 * WHICH scope expired is the question the tightest-enclosing rule forces: the
 * deadline that ran out may belong to an ENCLOSING block, not the one execution
 * is standing in. So this finds the outermost expired scope and cancels
 * everything from the top down to it — an outer block's deadline running out
 * has to stop the work nested inside it too, or the bound means nothing again.
 *
 * CLEARING is what makes expiry fire ONCE per scope; the blocks then keep
 * draining UNBOUNDED from here, because a cancelled child still has to settle.
 *
 * One function because every wait site needs exactly this — the drain-join, an
 * await, a select and a recv. Two inline copies keyed on different scopes is
 * the shape of the nested-nursery epic's worst defect class, and with a stack
 * there are TWO facts to keep consistent rather than one: which deadline was
 * consulted, and which scopes that obliges you to cancel.
 *
 * @param nurseries Per-scope nurseries, outermost first (index = scope depth).
 * @param deadlines Per-scope absolute deadlines in ns; cleared as they expire.
 * @param n         Number of scope slots.
 */
void velo_cgdomain_expire(velo_nursery_t *nurseries, uint64_t *deadlines,
                          int n);

/**
 * @brief Milliseconds remaining until @p deadline, at least 1.
 *
 * The park budget a wait passes to `velo_task_receive_timeout`. Never 0: a
 * zero timeout would park indefinitely on that API, turning an expired deadline
 * into the unbounded wait it exists to prevent. Rounds UP, so a wait never
 * returns fractionally early and re-parks in a spin.
 *
 * @param deadline Absolute deadline in ns (must be non-zero — the caller has
 *                 already established there is one).
 * @param now      The current time in ns, read once by the caller so the
 *                 expiry test and this budget cannot disagree.
 *
 * The one of the three that stays `static inline`: a couple of arithmetic
 * lines, called at every park. Its two siblings are loops called once per park
 * and are defined in cgdomain.c, following region_pool's split rather than
 * putting a nursery-cancelling loop in a header.
 */
static inline uint32_t
velo_cgdomain_remaining_ms(uint64_t deadline, uint64_t now)
{
    if (deadline <= now) {
        return 1;
    }
    uint64_t rem_ns = deadline - now;
    uint64_t ms = (rem_ns + 999999ULL) / 1000000ULL;
    return ms == 0 ? 1 : (uint32_t)ms;
}

#endif /* VELO_LANG_CGDOMAIN_H */
