/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/debug.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/engine.h"    /* velo_engine_uptime_ns */
#include "velo/macros.h"    /* VELO_TASK_INDEX */
#include "velo/scheduler.h" /* velo_scheduler_by_id, _request_report */
#include "velo/types.h"

/* THE COLUMN VALUES ARE READ AS BARE NUMBERS IN VELO, so their numbering is
 * surface rather than an implementation detail, and these asserts are the net.
 *
 * `src/velo/lang/stdlib/debug.velo` documents `tasks_state` as "0 = ready …
 * 4 = timer" and `tasks_priority` as the signed band, and
 * `modules/ps/ps.velo`'s `state_letter`/`priority_name` switch on those exact
 * numbers to print the STAT and PRIO columns. A velo program cannot name a C
 * enumerator, so renumbering either enum here would leave both files silently
 * decoding the wrong thing -- and no test would see it: the report states that
 * a controlled task set can produce are effectively READY alone, so `ps` would
 * keep printing 'R' correctly while every other letter moved.
 *
 * The bands additionally have a three-spellings drift test
 * (`test_meta_priority_names_match_the_engine`, tests/unit/test_lang_meta.c),
 * which `ps.velo` is now a FOURTH reader of and which does not name it. The
 * report states have no other net at all. */
_Static_assert(VELO_TASK_REPORT_READY == 0 && VELO_TASK_REPORT_MAILBOX == 1 &&
                   VELO_TASK_REPORT_IO == 2 && VELO_TASK_REPORT_FUTURE == 3 &&
                   VELO_TASK_REPORT_TIMER == 4,
               "velo_task_report_state_t renumbered: src/velo/lang/stdlib/"
               "debug.velo and modules/ps/ps.velo decode these values as bare "
               "numbers and must move with them");
_Static_assert(VELO_PRIORITY_CRITICAL == -4 && VELO_PRIORITY_URGENT == -3 &&
                   VELO_PRIORITY_HIGH == -2 && VELO_PRIORITY_UTILITY == -1 &&
                   VELO_PRIORITY_NORMAL == 0 && VELO_PRIORITY_LOW == 1 &&
                   VELO_PRIORITY_BACKGROUND == 2 && VELO_PRIORITY_DEFERRED == 3,
               "velo_task_priority_t renumbered: modules/ps/ps.velo's "
               "priority_name switches on these values (a FOURTH spelling the "
               "three-spellings test does not name)");

/* Whether @p index names a latched row. ONE copy of the bounds test, read by
 * every accessor below: an accessor that is total (0 for out of range) is what
 * lets the language binding hand it an unvalidated index, and six inline
 * copies of `index < cursor->count` is the shape that drifts when a seventh
 * column arrives. */
static bool
row_ok(const velo_debug_tasks_t *cursor, size_t index)
{
    return cursor != NULL && cursor->records != NULL && index < cursor->count;
}

void
velo_debug_tasks_init(velo_debug_tasks_t *cursor, velo_task_report_t *records,
                      size_t capacity)
{
    if (cursor == NULL) {
        return;
    }
    cursor->records = records;
    cursor->capacity = (records != NULL) ? capacity : 0;
    cursor->count = 0;
    cursor->truncated = 0;
    cursor->answered = false;
}

bool
velo_debug_tasks_request(velo_debug_tasks_t *cursor, uint32_t sched_id,
                         uint32_t timeout_ms)
{
    if (cursor == NULL || cursor->records == NULL || cursor->capacity == 0) {
        return false;
    }

    /* EMPTIED FIRST, and this is the one line that makes a false return safe:
     * the accessors are bounds-checked against `count`, so leaving the
     * previous answer's count in place would present a wedged scheduler's
     * stale rows as its current ones -- a wrong answer no consumer can detect
     * from the outside, which is the worst class this surface could ship. */
    cursor->count = 0;
    cursor->truncated = 0;
    cursor->answered = false;

    velo_scheduler_report_req_t req = {0};
    req.records = cursor->records;
    req.capacity = cursor->capacity;
    if (!velo_scheduler_request_report(sched_id, &req, timeout_ms)) {
        return false;
    }

    /* Relaxed, matching the protocol's own readers: `done` was release-stored
     * last and the requester's spin acquired it, so these two are already
     * visible by the time this returns. */
    cursor->count = atomic_load_explicit(&req.count, memory_order_relaxed);
    cursor->truncated =
        atomic_load_explicit(&req.truncated, memory_order_relaxed);
    cursor->answered = true;
    return true;
}

size_t
velo_debug_tasks_count(const velo_debug_tasks_t *cursor)
{
    return (cursor != NULL) ? cursor->count : 0;
}

size_t
velo_debug_tasks_truncated(const velo_debug_tasks_t *cursor)
{
    return (cursor != NULL) ? cursor->truncated : 0;
}

uint64_t
velo_debug_tasks_id(const velo_debug_tasks_t *cursor, size_t index)
{
    if (!row_ok(cursor, index)) {
        return 0;
    }
    return VELO_TASK_INDEX(cursor->records[index].task_id);
}

uint8_t
velo_debug_tasks_state(const velo_debug_tasks_t *cursor, size_t index)
{
    if (!row_ok(cursor, index)) {
        return (uint8_t)VELO_TASK_REPORT_READY;
    }
    return cursor->records[index].state;
}

uint64_t
velo_debug_tasks_cpu_ns(const velo_debug_tasks_t *cursor, size_t index)
{
    if (!row_ok(cursor, index)) {
        return 0;
    }
    return cursor->records[index].cpu_ns;
}

uint64_t
velo_debug_tasks_mem_bytes(const velo_debug_tasks_t *cursor, size_t index)
{
    if (!row_ok(cursor, index)) {
        return 0;
    }
    return cursor->records[index].mem_bytes;
}

uint8_t
velo_debug_tasks_type(const velo_debug_tasks_t *cursor, size_t index)
{
    if (!row_ok(cursor, index)) {
        return 0;
    }
    return cursor->records[index].type;
}

int8_t
velo_debug_tasks_priority(const velo_debug_tasks_t *cursor, size_t index)
{
    if (!row_ok(cursor, index)) {
        return (int8_t)VELO_PRIORITY_NORMAL;
    }
    return (int8_t)VELO_PRIORITY_DECODE(cursor->records[index].priority);
}

uint8_t
velo_debug_tasks_overruns(const velo_debug_tasks_t *cursor, size_t index)
{
    if (!row_ok(cursor, index)) {
        return 0;
    }
    return cursor->records[index].overruns;
}

int64_t
velo_debug_scheduler_ready_count(uint32_t sched_id)
{
    velo_scheduler_t *scheduler = velo_scheduler_by_id(sched_id);
    if (scheduler == NULL) {
        return -1;
    }
    return (int64_t)atomic_load_explicit(&scheduler->ready_count,
                                         memory_order_relaxed);
}

uint64_t
velo_debug_uptime_ns(void)
{
    return velo_engine_uptime_ns();
}
