/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file cgdomain.c
 * @brief The C backend's scope-deadline runtime (see cgdomain.h).
 */

#include "velo/lang/cgdomain.h"

#include "velo/nursery.h"
#include "velo/timer.h"

uint64_t
velo_cgdomain_deadline(const uint64_t *deadlines, int n)
{
    uint64_t tightest = 0;
    for (int i = 0; i < n; i++) {
        uint64_t deadline = deadlines[i];
        if (deadline != 0 && (tightest == 0 || deadline < tightest)) {
            tightest = deadline;
        }
    }
    return tightest;
}

void
velo_cgdomain_expire(velo_nursery_t *nurseries, uint64_t *deadlines, int n)
{
    /* Its OWN clock read, rather than the caller's `now`. That is deliberate
     * and is not in tension with remaining_ms's single-read rule: THERE the two
     * uses must agree or a budget could be computed from a `now` past the
     * deadline. Here the only question is which scopes have expired, and this
     * read is strictly LATER than the caller's — so a deadline the caller saw
     * as expired is still expired, and one that becomes expired in between is
     * simply fired a little earlier than it would have been on the next pass.
     * The VM's vm_scope_deadline_expire reads the clock the same way. */
    uint64_t now = velo_clock_now_ns();
    int outermost = -1;
    for (int i = 0; i < n; i++) {
        if (deadlines[i] != 0 && now >= deadlines[i]) {
            outermost = i;
            break;
        }
    }
    if (outermost < 0) {
        return;
    }
    for (int i = n - 1; i >= outermost; i--) {
        velo_nursery_expire(&nurseries[i]);
        deadlines[i] = 0;
    }
}
