/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file debug.h
 * @brief The debugger core's TASK-ENUMERATION surface (D0 slice 1).
 *
 * "Name a task, look inside it safely, and control whether it runs" is what
 * `ps`, the debug REPL (D2) and a DAP server (D3) all want, and ENUMERATE is
 * the piece all three need identically (`docs/debugger-core.md` §6). This
 * header is that piece, and it is deliberately named for the DEBUGGER rather
 * than for `ps`: the columns `ps` prints are a subset of what a thread list
 * wants, so shaping the surface around one command's output is exactly the
 * mistake waiting for D0 avoided.
 *
 * IT IS A WRAPPER, NOT A NEW PROTOCOL. Everything here delegates to
 * @ref velo_scheduler_request_report — the one-slot CAS handshake serviced at
 * the owning scheduler's quiescent slice boundary — and adds only a CURSOR: a
 * caller-owned record buffer plus indexed per-column accessors, which is the
 * shape a language binding needs (a native cannot return an array of structs).
 * Every arm of the report protocol survives unchanged and is reachable through
 * @ref velo_debug_tasks_request: own-scheduler inline collection, the
 * driverless fast-fail, the busy refusal, and the timeout withdraw. Nothing
 * here relaxes the protocol's safety argument, and nothing here may: that
 * argument is what makes an enumeration safe at all.
 *
 * THREAD SAFETY, quoted from @ref velo_scheduler_collect_report because it
 * carries over verbatim and is the reason this surface has the shape it has:
 *
 * > "Snapshot consistency, not memory safety, is the reason this stays
 * > own-thread."
 *
 * So a record is a COPY of six scalars taken by the task's OWN scheduler at a
 * boundary where no `run_fn` is on the stack, holding no pointer back to the
 * task. A task that dies before the caller reads its row costs the reader
 * nothing, and no field here was ever read from another thread.
 *
 * WHY THIS LIVES IN CORE. It names only core's own surface
 * (velo/scheduler.h's report protocol and velo/types.h's record), and BOTH of
 * its consumers sit above core — the language binding in `velo_lang`
 * (velo/lang/debuglang.h) and the shell's `proc` in `velo_apps`. Putting it in
 * either would make the other's edge point sideways or up, which the
 * per-target `-Werror=missing-prototypes`/link rules turn into a link failure
 * rather than a convention. It is not in `velo/scheduler.h` itself because a
 * cursor is a CONSUMER's data structure, not the scheduler's.
 *
 * NOT HERE YET, and on purpose: a task's NAME (DEC-D0-ENUM ruled (c) — a name
 * is a later per-id request through the existing @ref velo_task_request_info
 * path, not a seventh report column, because the report protocol's whole
 * safety argument is "six scalars and no pointer"); and everything in D0
 * slices 2-4 (stop/continue, step, locals).
 */
#ifndef VELO_DEBUG_H
#define VELO_DEBUG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/types.h" /* velo_task_report_t */

/**
 * @brief How many task rows ONE enumeration request holds per scheduler.
 *
 * THE ONE HOME OF THE THREE POLICY NUMBERS, and it moved here from a file-local
 * `#define` in src/velo/apps/builtins.c for a reason that only appeared when
 * `ps` was ported to velo: `cmd_proc` reads two of them and the velo `ps` reads
 * all three, so leaving them in the C command file would fork three numbers
 * across two languages. They are reachable from velo through the `debug`
 * stdlib module (`debug.tasks_capacity()`, `debug.tasks_timeout_ms()`,
 * `debug.unanswered_shown()`), which is the same bridge `velo.version()` is —
 * a velo program cannot read a C macro.
 *
 * THIS ONE ALSO SIZES PER-THREAD STORAGE, which is the non-obvious cost of
 * raising it: `src/velo/lang/debuglang.c` keeps ONE latch per thread, a
 * `velo_task_report_t[VELO_DEBUG_REPORT_CAP]` (~24 bytes a row), on every
 * thread that links `velo_lang` whether or not it ever enumerates. A cap of
 * 1024 for `proc`'s benefit is 24 KiB of TLS per thread. That file carries a
 * `_Static_assert` on the product so the cost cannot move silently.
 *
 * THEY ARE DEFAULTS, NOT THE API'S POLICY. @ref velo_debug_tasks_init takes a
 * capacity and @ref velo_debug_tasks_request takes a deadline, exactly as the
 * report protocol underneath does, precisely so a different consumer (a
 * profiler, a latency probe, a debugger sweeping a big cluster) can choose
 * differently. What is fixed here is what the SHELL and the language binding
 * ask for.
 */
#define VELO_DEBUG_REPORT_CAP 64

/** @brief How long an enumeration request waits for one scheduler to answer.
 *  See @ref VELO_DEBUG_REPORT_CAP for why the three live together. */
#define VELO_DEBUG_REPORT_TIMEOUT_MS 200

/**
 * @brief How many unanswered schedulers a report NAMES before the rest are
 *        merely counted.
 *
 * THE ODD ONE OUT, said plainly so nobody infers that core owns shell
 * formatting: the two above are honest defaults of the API this header wraps,
 * while this is a DISPLAY policy of the commands that print a report, and no
 * core source reads it. It lives here anyway because splitting the trio is
 * worse than the smell — the whole point of moving them was that `proc` (C) and
 * `ps` (velo) read one set of numbers, and the only home both can see without
 * an upward edge is this one. See @ref VELO_DEBUG_REPORT_CAP.
 */
#define VELO_DEBUG_UNANSWERED_SHOWN 8

/**
 * @brief A latched enumeration of one scheduler's tasks: where the records
 *        live, and what the last request put in them.
 *
 * CALLER-OWNED, RECORDS AND ALL. @ref velo_debug_tasks_init takes the array;
 * this module never allocates and never frees, so there is no lifetime to get
 * wrong and nothing to leak. A caller's array on the stack, in a struct, or in
 * thread-local storage all work identically.
 *
 * LATCHED means the counts belong to the LAST answered request: read the
 * columns after a request that returned true, and they describe that
 * scheduler's tasks as of when it looked. A request that returns false leaves
 * the cursor EMPTY (count 0) rather than showing the previous answer's rows —
 * stale rows presented as fresh ones is the one failure this shape could have,
 * and it is the failure a consumer cannot detect from the outside.
 *
 * The fields are readable but the accessors below are the supported way in:
 * they are total (an out-of-range index is 0, never an out-of-bounds read),
 * which is what lets a language binding hand them an unvalidated index.
 */
typedef struct {
    velo_task_report_t *records; /**< Caller-owned array; never freed here. */
    size_t capacity;             /**< Records @c records can hold. */
    size_t count;                /**< Rows the last answered request wrote. */
    size_t truncated;            /**< Tasks that did NOT fit in that answer. */
    bool answered;               /**< Whether the last request was answered. */
} velo_debug_tasks_t;

/**
 * @brief Point @p cursor at @p records, holding @p capacity rows. No request.
 *
 * `init`, not `create`: nothing is allocated, the caller owns @p cursor and
 * @p records before and after, and there is no matching destroy.
 *
 * @param cursor   The cursor to initialise. NULL is a no-op.
 * @param records  Caller-owned array (may be NULL only if @p capacity is 0).
 * @param capacity Rows @p records holds.
 */
void velo_debug_tasks_init(velo_debug_tasks_t *cursor,
                           velo_task_report_t *records, size_t capacity);

/**
 * @brief Ask scheduler @p sched_id for its tasks and latch the answer.
 *
 * A THIN WRAPPER over @ref velo_scheduler_request_report: it builds that
 * function's request out of @p cursor, waits, and copies the resulting counts
 * back. Every arm of the protocol reaches the caller unchanged —
 * own-scheduler-inline collection (required, not an optimisation: a task
 * waiting for its OWN scheduler's next slice boundary waits for something that
 * cannot happen until it returns), the immediate false for an unknown,
 * unoccupied or driverless id, the busy refusal when another requester holds
 * the slot, and the timeout withdraw.
 *
 * BLOCKS THE CALLING THREAD by spinning, exactly as the protocol underneath
 * does; @p timeout_ms bounds it.
 *
 * @param cursor     An initialised cursor. Emptied first, so a false return
 *                   never leaves the previous answer's rows readable.
 * @param sched_id   The scheduler to ask.
 * @param timeout_ms How long to wait (@ref VELO_DEBUG_REPORT_TIMEOUT_MS is the
 *                   shell's and the language binding's choice).
 * @return true if the scheduler answered; false for a bad cursor, an unknown
 *         or driverless scheduler, a busy slot, or a timeout. The caller
 *         cannot tell those apart HERE — @ref velo_debug_scheduler_ready_count
 *         answers "does this scheduler exist" separately, which is the split
 *         `ps` needs to skip an empty id silently and NAME a wedged one.
 */
bool velo_debug_tasks_request(velo_debug_tasks_t *cursor, uint32_t sched_id,
                              uint32_t timeout_ms);

/** @brief Rows the last answered request latched. 0 for an unanswered one. */
size_t velo_debug_tasks_count(const velo_debug_tasks_t *cursor);

/** @brief Tasks that did NOT fit in the last answer. A count, never a silent
 *  drop — "and 12 more" is an answer. */
size_t velo_debug_tasks_truncated(const velo_debug_tasks_t *cursor);

/**
 * @brief Row @p index's task id — THE REGISTRY INDEX, not the composite id.
 *
 * `VELO_TASK_INDEX(task_id)` is the number `proc <id>` accepts, and therefore
 * the id a debugger's "pause this one" will accept too. The raw `task_id` packs
 * the owning scheduler into its high bits and names a task nobody can act on,
 * so it is not what this column reports; the scheduler is implied by WHICH
 * request was filled, as the record type itself documents.
 *
 * @return 0 for an out-of-range @p index — total by design, so a language
 *         binding may pass an unvalidated index. 0 is not a live task id.
 */
uint64_t velo_debug_tasks_id(const velo_debug_tasks_t *cursor, size_t index);

/** @brief Row @p index's park state, a @ref velo_task_report_state_t value.
 *  @return 0 (READY) for an out-of-range @p index. */
uint8_t velo_debug_tasks_state(const velo_debug_tasks_t *cursor, size_t index);

/** @brief Row @p index's accumulated on-CPU nanoseconds.
 *  @return 0 for an out-of-range @p index. */
uint64_t velo_debug_tasks_cpu_ns(const velo_debug_tasks_t *cursor,
                                 size_t index);

/** @brief Row @p index's bytes held on its Domain memory budget, 0 outside
 *  one (approximate per backend: docs/domain-memory-budget-design.md 4.9).
 *  @return 0 for an out-of-range @p index. */
uint64_t velo_debug_tasks_mem_bytes(const velo_debug_tasks_t *cursor,
                                    size_t index);

/** @brief Row @p index's task-type byte (printable or not; caller decides).
 *  @return 0 for an out-of-range @p index. */
uint8_t velo_debug_tasks_type(const velo_debug_tasks_t *cursor, size_t index);

/**
 * @brief Row @p index's scheduling band, DECODED.
 *
 * The record carries the ENCODED priority word; this returns the signed
 * @ref velo_task_priority_t band (`VELO_PRIORITY_DECODE`), because that is the
 * value the language already names — `velo.core.TaskPriority`'s members ARE
 * these numbers — and a consumer cannot apply a C macro to the encoded word.
 * The decode lives here, once, rather than in each consumer.
 *
 * @return @c VELO_PRIORITY_NORMAL (0) for an out-of-range @p index.
 */
int8_t velo_debug_tasks_priority(const velo_debug_tasks_t *cursor,
                                 size_t index);

/** @brief Row @p index's saturating slice-overrun count.
 *  @return 0 for an out-of-range @p index. */
uint8_t velo_debug_tasks_overruns(const velo_debug_tasks_t *cursor,
                                  size_t index);

/**
 * @brief Scheduler @p sched_id's ready-queue depth, or -1 if there is no such
 *        scheduler.
 *
 * The scheduler-level half of enumeration, and the reason it is a SIGNED
 * answer rather than a size plus a separate predicate: an absent id and an
 * idle one are different things and a depth of 0 cannot say which. An
 * enumerating caller SKIPS a -1 (ids are not dense while a cluster starts or
 * shuts down) and reports a >= 0 — which is exactly `ps`'s first block.
 *
 * The depth is a relaxed load of the owner's published `ready_count`, never a
 * walk of its queue: walking another scheduler's intrusive list from this
 * thread would race its unlocked front pops.
 */
int64_t velo_debug_scheduler_ready_count(uint32_t sched_id);

/**
 * @brief The engine's uptime in nanoseconds — how long since this runtime
 * generation's epoch, @ref velo_init's start if it ran, else the first call
 * to this accessor.
 *
 * A THIN WRAPPER over @ref velo_engine_uptime_ns (velo/engine.h), the same
 * shape as @ref velo_debug_scheduler_ready_count above: this header names
 * only core's own surface, so a consumer above core (the language binding,
 * `modules/uptime/uptime.velo`) reaches the engine through here rather than a
 * second, sideways edge into velo/engine.h.
 *
 * NANOSECONDS, matching @ref velo_task_report_t's `cpu_ns` field — the caller
 * divides for a coarser display, exactly as `ps.velo` already does for CPU
 * time, rather than this header picking a display unit for every consumer.
 *
 * Monotonically increasing from the second call in a generation onward, on
 * both the VM (which always runs @ref velo_init first) and a natively
 * compiled program (whose entry never calls @ref velo_init, and which now
 * claims the epoch itself on first read rather than reading a permanent 0).
 */
uint64_t velo_debug_uptime_ns(void);

#endif /* VELO_DEBUG_H */
