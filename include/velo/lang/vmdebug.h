/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file vmdebug.h
 * @brief The debugger core's EXECUTION-CONTROL surface: stop and continue a
 *        VM task (D0 slice 2).
 *
 * Slice 1 (velo/debug.h) answered "name a task and look at it"; this answers
 * "control whether it runs". The design of record is `docs/debugger-core.md`;
 * the four rulings this file implements are worth having in front of you:
 *
 * - **DEC-D0-BACKEND (a): VM-ONLY.** Nothing here affects the C backend, which
 *   has no dispatch loop to hang a check on. A `--emit-c` binary is debugged
 *   with gdb; `--emit-c --debug` is the recorded future shape (§1.3). So this
 *   header lives in `velo_lang` beside the VM, NOT in core beside
 *   velo/debug.h: every type it names — a chunk, a program, a vm_state — is
 *   the VM's, and core cannot see any of them.
 * - **DEC-D0-STOP (b): BYTECODE PATCHING.** @ref velo_lang_debug_break_set
 *   replaces the instruction at the resolved pc with @ref VELO_OP_BREAK,
 *   keeping the original in a side table. The dispatch switch is the check, so
 *   an unset breakpoint costs NOTHING — the measured alternative, a loop-top
 *   gate, was +2.3 % to +4.6 % on all VM dispatch, forever, for a debugger
 *   nobody has attached (§1.2).
 * - **DEC-D0-SCOPE (a): PAUSE ONE TASK.** The debugger runs in the debuggee's
 *   own engine, so stopping the world would stop the debugger (§0, §4.1).
 *   @ref velo_lang_debug_targets_set therefore takes a SET of ids even though
 *   v1 only ever stops one, so a Domain/nursery subtree pause stays open.
 * - **DEC-D0-TIME (a): WALL TIME PASSES.** A `with Domain(50ms)` deadline is
 *   absolute and is checked only at park sites, so it does not fire while a
 *   task is paused — and then blows at the very next park after the continue
 *   (§4.4). Pausing inside a bounded block CHANGES what the program does, in
 *   the direction of "the deadline expired". That is documented behaviour, not
 *   a defect, and nothing here suppresses it.
 *
 * HOW A STOP HAPPENS, end to end. The patched instruction dispatches to the
 * VM's `VELO_OP_BREAK` arm, which asks @ref velo_lang_debug_should_stop
 * whether THIS task is a target (a chunk is shared by every task running that
 * function, so a breakpoint is per-PROGRAM and the filter is per-task). If it
 * is, the VM saves its resume point and returns a PAUSE outcome; the run_fn
 * calls @ref velo_lang_debug_stop_record — which latches the stop event and
 * mints the debugger-owned future — and parks the task on it with the ordinary
 * @ref velo_future_await.
 *
 * THAT PARK IS THE WHOLE MECHANISM, and it is why this slice adds no runtime
 * machinery at all: a future park is ALREADY in @ref velo_task_apply_signal's
 * cancel set and in all three scheduler finalizers, so `kill` on a paused task
 * works and teardown reclaims one with no new code. The rule "wire a new
 * per-task scheduler-side registration into both the cancel set and the
 * finalizer" (velo/task.h) is satisfied here by NOT ADDING ONE.
 *
 * WHAT PAUSING CANNOT DO, stated because the first person to hit it will
 * assume it is a bug:
 *
 * - **A no-park context cannot stop.** The `__str__`/dunder sub-VMs and
 *   generator instances reject every park outcome by construction.
 *   @ref velo_lang_debug_break_set refuses a breakpoint in such a body at SET
 *   time — but that fence CANNOT BE COMPLETE, because `no_park` is a property
 *   of the execution CONTEXT and not of the function: an ordinary helper called
 *   from `__str__` runs inside the no-park sub-VM. So the run-time belt is
 *   required, not redundant: the BREAK arm skips the stop and counts it in
 *   @ref velo_lang_debug_unpausable_hits, which is why that counter exists
 *   rather than the miss being silent.
 * - **Only one task stops at a time.** A second target reaching a breakpoint
 *   while one is stopped runs straight through and is counted the same way.
 *   That is DEC-D0-SCOPE's "pause one task" taken literally; a stop QUEUE is a
 *   later question, and inventing one here would make the v1 surface promise
 *   something the debugger cannot yet drive.
 *
 * THREADING, v1: ONE session, ONE engine, and the controller is a task IN that
 * engine (DEC-D0-ATTACH (a)). @ref velo_lang_debug_attach installs the hooks;
 * `velo_lang_vm_run` queues the controller task AHEAD of the entry task and
 * calls the arm hook before either runs, so a breakpoint is always installed
 * before the debuggee's first instruction. A runnable controller is also what
 * CLOSES §4.3's engine-exit hazard: `velo_scheduler_has_tasks` counts only
 * ready bands, so an engine whose only task is paused on an unresolved future
 * reads as idle and a pairless engine — which is exactly what `velo prog.velo`
 * boots — would tear down under the debugger. The controller keeps the count
 * non-zero for as long as the session is attached.
 */
#ifndef VELO_LANG_VMDEBUG_H
#define VELO_LANG_VMDEBUG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/future.h" /* velo_future_t */
/* velo_lang_array_stats_t — a stopped local's Array described by VALUE, which
 * is what lets the one compound a debugger may look inside cross without a
 * pointer into the paused task's pools (see the locals block below). */
#include "velo/lang/array.h"
#include "velo/lang/bytecode.h"      /* velo_instr_t */
#include "velo/lang/debug_session.h" /* the session's vocabulary */
#include "velo/lang/type.h"  /* velo_lang_type_t (a local's static type) */
#include "velo/lang/value.h" /* velo_lang_value_kind_t (a local's tag) */
#include "velo/lang/vm.h"    /* velo_lang_program_t */
#include "velo/scheduler.h"  /* velo_scheduler_t */
#include "velo/task.h"       /* velo_task_header_t */

/**
 * @brief How many breakpoints one session may hold.
 *
 * A FIXED ARRAY, not an allocation, for the reason velo/lang/debuglang.c's
 * latch gives: a debug session has no destructor a process is guaranteed to
 * run, and the table must outlive every path that could free it (a paused task
 * being killed, an engine tearing down under a fault). 32 patched sites is far
 * past what a REPL user sets by hand, and @ref velo_lang_debug_break_set says
 * so rather than silently dropping one.
 */
#define VELO_LANG_DEBUG_MAX_BREAKPOINTS 32

/** @brief How many task ids one session may target. v1 passes one. */
#define VELO_LANG_DEBUG_MAX_TARGETS 16

/**
 * @brief A debug session's two callbacks into the debugger.
 *
 * BOTH RUN ON THE DEBUGGEE'S OWN THREAD, which is what makes this safe without
 * a lock: @c arm runs before any task does, and @c poll runs as an ordinary
 * task dispatch inside the same engine.
 */
typedef struct {
    /**
     * Called ONCE, after the program is compiled and BEFORE the entry task is
     * queued. Set breakpoints here: it is the only point at which the debugger
     * is guaranteed to see the program before the debuggee's first
     * instruction. May be NULL.
     */
    void (*arm)(const velo_lang_program_t *program, void *ctx);
    /**
     * Called on every dispatch of the debug controller task. Return true to
     * keep polling, false to retire the controller — after which the engine
     * idles normally again, so a session that has nothing left to do MUST
     * return false or the program will never exit.
     */
    bool (*poll)(void *ctx);
    void *ctx; /**< Passed to both, untouched. */
} velo_lang_debug_hooks_t;

/**
 * @brief Attach @p hooks as THE debug session. Replaces any previous one.
 *
 * Detaches first, so breakpoints, the outstanding stop, the target set and the
 * unpausable tally all start clean. The one thing it does NOT reset is the
 * CONTROLLER task and the registration hold — those belong to a RUN and are
 * dropped by @ref velo_lang_debug_disarm, because a debugger detaches from
 * inside its own poll hook, with the controller on the stack above the call.
 *
 * @param hooks Borrowed; the caller keeps it alive for the session. NULL
 *              detaches, exactly as @ref velo_lang_debug_detach.
 */
void velo_lang_debug_attach(const velo_lang_debug_hooks_t *hooks);

/**
 * @brief Detach the session: clear every breakpoint, drop any outstanding stop.
 *
 * Also releases the debugger's reference to a stopped task's future WITHOUT
 * fulfilling it — a task still parked there stays parked until it is killed or
 * the engine tears down, both of which the cancel set already covers, and its
 * REGISTRY SLOT is cleared here so that teardown's stray sweep cannot release a
 * header the future finalizer already freed. Resume
 * first if you want the program to finish: **a run whose engine stops with a
 * task still paused FAILS** with "the debugger detached while the task was
 * stopped", rather than reporting success with a result the program never
 * computed. The same holds when @c poll returns false while a task is stopped
 * — the controller retires and the engine idles out from under the parked
 * task.
 */
void velo_lang_debug_detach(void);

/** @brief Whether a session is attached. */
bool velo_lang_debug_attached(void);

/**
 * @brief Patch a breakpoint at the first statement at or after @p line.
 *
 * Resolution rides the chunk position table T2b already records
 * UNCONDITIONALLY on every compile (velo/lang/bytecode.h), so this slice adds
 * no debug info: a row exists per statement whose position changed, and the
 * standard "breakpoint moved to line N" behaviour falls out of that rule
 * rather than being a compromise.
 *
 * @param program  The compiled program. Its chunk is PATCHED — that is the one
 *                 writer of bytecode outside the compiler, and the whole of
 *                 what DEC-D0-STOP means by "chunks become mutable".
 * @param path     Module path to match exactly, or NULL for "any user
 *                 module" (not a standard-library one, the prelude
 *                 included), which is what a single-file program wants.
 * @param line     1-based source line.
 * @param out_line Receives the line actually resolved to (>= @p line); may be
 *                 NULL. Written only on @ref VELO_LANG_DEBUG_BREAK_OK.
 */
velo_lang_debug_break_t
velo_lang_debug_break_set(const velo_lang_program_t *program, const char *path,
                          uint32_t line, uint32_t *out_line);

/**
 * @brief Forget every breakpoint, restoring the displaced instructions.
 *
 * "RESTORING" IS THE COMMON CASE, NOT THE ONLY ONE, once stepping has armed
 * the statement sites (@ref velo_lang_debug_step). Two rows behave otherwise,
 * and both are about not leaving a hole in the step walk:
 *
 * - A breakpoint set AFTER the first step SHADOWS a step site rather than
 *   owning its patch, so clearing it writes no bytecode at all — the step
 *   table's own teardown restores that site.
 * - A breakpoint set BEFORE the first step DOES own its patch, and the step
 *   walk skipped the site for exactly that reason. Clearing it therefore hands
 *   the site TO the step table instead of restoring it; otherwise the statement
 *   would be neither a breakpoint nor a step site, and stepping would silently
 *   skip it for the rest of the session.
 *
 * Either way the site stops being a breakpoint, which is all a caller asked
 * for; @ref velo_lang_debug_break_count returns 0 afterwards.
 *
 * @return false — changing nothing — while a task is STOPPED. A paused task
 *         resumes by re-executing the very instruction it stopped at, and it
 *         tells "stop again" from "run through" by the pc it recorded at the
 *         pause; un-patching under it would strand that record and silently
 *         swallow the NEXT stop at the same pc. Refusing is the whole of the
 *         fix, and it costs a debugger nothing: resume, then clear.
 */
bool velo_lang_debug_break_clear_all(void);

/** @brief How many breakpoints are installed. */
size_t velo_lang_debug_break_count(void);

/**
 * @brief Restrict stops to @p ids (registry indices), replacing the previous
 *        set.
 *
 * A SET even though v1 stops one task, per DEC-D0-SCOPE: pausing a Domain or
 * nursery subtree is the recorded v2 idea, and it is built by pausing each
 * task in the scope. Passing @p n 0 restores the default, which is the ENTRY
 * task alone — never "every task", because a breakpoint is per-program and
 * every-task is not a thing this v1 can drive.
 *
 * SURVIVES A RESUME, and that is the contrast with the SELECTED FRAME (@ref
 * velo_lang_debug_set_frame), which every resume clears. A target is a
 * session-level preference like a breakpoint — "keep stopping this task" — and
 * a set that evaporated at the first `continue` would be useless for the loop
 * it exists to serve. Only @ref velo_lang_debug_detach (and the detach @ref
 * velo_lang_debug_attach does first) clears it.
 *
 * READ BACK through the session table's `targets_count` / `target_id` entries
 * (velo/lang/debug_session.h), and asked about through @ref
 * velo_lang_debug_is_target — a REPL's `target` verb (D2 slice 5) reports the
 * set as well as replacing it, and a picker whose state cannot be read is the
 * thing `docs/debugger-repl.md` §1.4 predicted would need a getter.
 *
 * @return false if @p n exceeds @ref VELO_LANG_DEBUG_MAX_TARGETS.
 */
bool velo_lang_debug_targets_set(const uint64_t *ids, size_t n);

/**
 * @brief The outstanding stop, if a task is paused.
 *
 * @param out Receives the event; may be NULL to test only.
 * @return true if a task is stopped right now.
 */
bool velo_lang_debug_stopped(velo_lang_debug_stop_t *out);

/**
 * @brief Continue the stopped task @p task_id: fulfil its future.
 *
 * The task is re-queued and re-enters the VM at the instruction it stopped at,
 * which is still patched — the BREAK arm recognises the resume by the pc the
 * pause recorded and runs the DISPLACED instruction instead of stopping again.
 *
 * @return false if no task is stopped, or a different one is.
 */
bool velo_lang_debug_resume(uint64_t task_id);

/**
 * @brief Resume the stopped task @p task_id and stop again at the next
 *        statement @p kind admits (D0 slice 3).
 *
 * ONE MECHANISM, NOT TWO. A step is expressed in the same currency as a
 * breakpoint — @ref VELO_OP_BREAK patched over an instruction — and the sites
 * it patches are exactly the chunk position rows the compiler already records
 * per STATEMENT. So there is no per-instruction flag at the dispatch loop top,
 * whose measured cost was +2.3 % to +4.6 % on ALL VM dispatch (§1.2), and no
 * second notion of "where a program is".
 *
 * WHAT IT PATCHES: every position row of every function in the armed program,
 * EXCEPT a body that cannot park (a generator or a dunder — the same fence
 * @ref velo_lang_debug_break_set applies at set time) and except a site that
 * already holds a breakpoint. First step in a session arms them; they stay
 * armed until the session detaches. **That is a deliberate cost:** after a
 * step, every statement of the program dispatches through the BREAK arm for the
 * rest of the session — plus, if any breakpoint is set, a 32-row site scan per
 * hit — so a subsequent `continue` runs slower than an un-stepped one.
 * Un-patching them mid-session is what is NOT safe — a paused
 * task tells "stop again" from "run through" by the pc it recorded at the
 * pause, and restoring instructions under it strands that record and swallows
 * the next stop at the same site (the same hazard
 * @ref velo_lang_debug_break_clear_all refuses for). A debug session is not a
 * throughput context; a swallowed stop is a wrong answer.
 *
 * WHAT IT DOES AT THE EDGES, all conservative and all consequences of riding
 * the position table rather than policy invented here:
 *
 * - **A `return` lands in the CALLER.** The next statement after a returning
 *   frame is the caller's, whose depth is one lower — which every kind admits.
 *   A `return` from the ENTRY frame has no next statement at all, so the step
 *   never completes and the program runs to its end. So does a
 *   @ref VELO_LANG_DEBUG_STEP_OUT issued at depth 1.
 * - **A step never stops in a no-park context.** The run-time belt refuses the
 *   stop there (it would be a park a sub-VM rejects, which is a use-after-free
 *   — the reason `no_park` exists), so a step that reaches a dunder or
 *   generator body CONTINUES to the next statement that can stop. Unlike a
 *   breakpoint hit, such a pass is NOT counted in
 *   @ref velo_lang_debug_unpausable_hits: that counter answers "the breakpoint
 *   you set was reached somewhere nothing can stop", and a step patch is not a
 *   breakpoint anyone set.
 * - **A statement can own more than one position row**, so a line can be
 *   visited twice for one execution of it. MEASURED: an `if`/`else` emits its
 *   jump-over-the-else at the `if`'s own restored position, so stepping through
 *   the taken branch shows `if` -> body -> `if` -> the statement after. (A bare
 *   `if` with no `else` emits no such instruction and shows the line once.)
 *   That is the position table's shape, reported honestly rather than
 *   second-guessed by a same-line filter, which would also swallow the second
 *   iteration of a loop — a stop a user very much wants.
 *
 * @param task_id The stopped task, as reported by @ref velo_lang_debug_stopped.
 * @return @ref VELO_LANG_DEBUG_STEP_OK when the task was resumed.
 */
velo_lang_debug_step_t velo_lang_debug_step(uint64_t task_id,
                                            velo_lang_debug_step_kind_t kind);

/**
 * @brief How many statement sites the session has patched for stepping.
 *
 * 0 until the first @ref velo_lang_debug_step of a session — and 0 afterwards
 * too for a program that arms no sites at all (one that records no position
 * rows, or whose every statement already holds a breakpoint).
 */
size_t velo_lang_debug_step_site_count(void);

/**
 * @brief Whether a step is outstanding — issued and not yet landed.
 *
 * Cleared by the stop that satisfies it, and by a `kill` of the task it was
 * issued against.
 */
bool velo_lang_debug_step_pending(void);

/**
 * @brief The module path of installed breakpoint @p index, or NULL.
 *
 * BORROWED from the chunk's position table, which outlives the run — the same
 * discipline @ref velo_lang_debug_stop_t::path follows. NULL is the FILE BEING
 * COMPILED (a single-file program's every breakpoint) and an out-of-range
 * @p index alike; @p out_len (which may be NULL) receives the byte length.
 */
const char *velo_lang_debug_break_path(size_t index, size_t *out_len);

/**
 * @brief Clear every breakpoint EXCEPT the stopped task's ACTIVE site,
 * returning how many remain (D3-S2, what DAP's `setBreakpoints` replace-set
 * needs).
 *
 * THE S2 HAZARD BOUNDARY, RE-ARGUED. @ref velo_lang_debug_break_clear_all
 * refuses outright while a task is stopped because un-patching a site the
 * paused task will resume THROUGH strands the pc it recorded (`vm_state_t` ::
 * dbg_resume_at1) and swallows the next stop there. But that hazard is specific
 * to ONE site — the one the stopped task is currently at, whose BREAK the
 * resume re-executes. Every OTHER breakpoint is at a site the stopped task
 * holds no resume record for, so restoring it (or, while stepping is armed,
 * handing it to the step table) is exactly as safe as it is when nothing is
 * stopped. So this clears them all and leaves the active site alone — a DAP
 * client may replace a source's breakpoints while stopped, which is the
 * commonest gesture, and the one site it may not touch stays patched until the
 * resume consumes it.
 *
 * The active site is the breakpoint the stopped task stopped AT and OWNS the
 * patch of. A step/pause stop, or a breakpoint that merely SHADOWS a step site
 * (set after the first step — it owns no bytecode write), leaves no breakpoint
 * as the active site: the resume runs through a STEP-table patch this never
 * touches, so every breakpoint is cleared and 0 remains.
 *
 * @return the breakpoints still installed afterwards — 1 when a stopped task's
 *         own breakpoint was kept, else 0. Unlike @ref
 *         velo_lang_debug_break_clear_all it never refuses; with nothing
 * stopped it clears everything and is equivalent to it (returning 0).
 */
size_t velo_lang_debug_break_clear_others(void);

/**
 * @brief Breakpoints reached in a context that could not stop.
 *
 * Two causes, deliberately counted together because a debugger tells a user
 * the same thing about both: the hit was inside a no-park context (a dunder or
 * generator body, or an ordinary helper CALLED from one — which the set-time
 * fence cannot see), or another task was already stopped. Monotonic for the
 * life of the session; reset by @ref velo_lang_debug_attach.
 */
uint64_t velo_lang_debug_unpausable_hits(void);

/**
 * @brief Whether a session was detached with a task still STOPPED.
 *
 * Latched by @ref velo_lang_debug_detach, cleared by
 * @ref velo_lang_debug_attach. `velo_lang_vm_run` reads it (together with
 * @ref velo_lang_debug_stopped) to fail a run whose debuggee never finished,
 * rather than report success with a result the program never computed.
 *
 * ON THE SESSION, NOT ON THE TASK, and the first attempt got that wrong: the
 * VM's per-task record of an unresumed breakpoint is cleared only when the
 * BREAK arm runs again, and the documented "resume, then clear" order
 * un-patches the site before the woken task reaches it — so a correct run kept
 * the field set and was condemned by it. Abandonment is a property of what the
 * DEBUGGER did, and is recorded there.
 *
 * NOT set by @ref velo_lang_debug_stop_clear: a task killed at a stop unwinds
 * and cleans up properly, which is not abandonment.
 */
bool velo_lang_debug_abandoned(void);

/**
 * @brief Is the DEBUGGEE still running? (D2 slice 1.)
 *
 * NOT OPTIONAL FOR A DRIVER, which is why it is a named accessor rather than
 * something a poll hook works out for itself. @ref velo_lang_debug_hooks_t's
 * `poll` must return false once the session has nothing left to do, and a
 * REPL's "nothing left to do" is "the program finished" — but the controller
 * is what keeps @c velo_scheduler_has_tasks true, so a hook that cannot see
 * the end returns true forever and `velo_engine_run` never returns. Without
 * this, slice 1 cannot terminate.
 *
 * ANSWERED FROM THE REGISTRY SLOT the session already holds from
 * @ref velo_lang_debug_arm, which is exact rather than approximate: a task's
 * terminal dispatch runs `velo_task_notify_owner`, whose UNCONDITIONAL
 * `velo_task_unregister` clears the slot whatever holders remain
 * (velo/task_pipeline.h). So the slot names the entry task for exactly as long
 * as the entry task can still run, and the header the session borrows is never
 * dereferenced — only compared.
 *
 * @return false with no session attached, and false when @ref
 *         velo_lang_debug_arm could not register the debuggee (a full
 *         registry). The second is the conservative answer on purpose: a
 *         driver that cannot address its debuggee retires its controller and
 *         the program runs to completion UNDEBUGGED, rather than hanging.
 */
bool velo_lang_debug_debuggee_alive(void);

/**
 * @brief WHICH SCHEDULER the debuggee runs on, or -1 before it has one
 *        (D2 slice 5).
 *
 * The locator a task ENUMERATION needs. `velo/debug.h`'s cursor answers
 * PER-SCHEDULER (@ref velo_debug_tasks_request takes an id), and a debug REPL
 * asking "which tasks could I stop instead" means the debuggee engine's — so
 * something has to name it. Nothing else can: `debug.num_schedulers()` reports
 * the count a shell DISPATCHER installed and is 0 in a `velo --debug` line
 * (`velo/lang/command_ctx.h`), and sweeping ids from 0 would enumerate whatever
 * else the process is running.
 *
 * RECORDED WHERE IT IS KNOWN, not derived. @ref
 * velo_lang_debug_controller_queue is handed the scheduler the entry task is
 * queued on in the same breath, so the session stamps it there. The alternative
 * — reading the entry task's home bits — would DEREFERENCE the header this
 * session only ever compares (see
 * @ref velo_lang_debug_debuggee_alive), and `velo_scheduler_self()` would
 * answer about the CALLING thread, which is the debuggee's only while the
 * topology is DEC-D2-TOPOLOGY (a)'s one-thread one — exactly the assumption the
 * S6 shell arm removes.
 *
 * @return -1 with no session, and -1 before the controller is queued: the `arm`
 *         hook runs before any scheduler exists, so a pre-run prompt has no
 *         cluster to enumerate and is owed that answer rather than a plausible
 *         0. Otherwise the scheduler's id, valid for as long as the run is.
 *
 * @note ONE SCHEDULER, because a v1 debuggee has one: `velo_lang_vm_run` boots
 * a single-core engine. A task work-stolen onto another scheduler would not be
 * listed — unreachable today (core 0 is pairless, and an `@extern` tier runs
 * its own tasks, not the VM's), and named rather than assumed away.
 */
int64_t velo_lang_debug_debuggee_scheduler(void);

/**
 * @brief Would a breakpoint reached by task @p task_id stop it?
 *
 * THE ONE COPY OF THE TARGET RULE. @ref velo_lang_debug_should_stop asks the
 * same question of the same state, and a consumer that rendered "is this task a
 * target" from the session table's `targets_count` and
 * `target_id` entries would be a SECOND spelling of it — one that
 * has to re-derive the empty-set default AND its "never id 0" guard, and that
 * the compiler cannot catch drifting. So the predicate is exported instead.
 *
 * It answers about the TARGET FILTER alone: a target may still fail to stop
 * because its context cannot park (@ref velo_lang_debug_unpausable_hits) or
 * because another task is already stopped.
 */
bool velo_lang_debug_is_target(uint64_t task_id);

/**
 * @brief Set a breakpoint on THE ARMED PROGRAM — the shim a velo binding needs
 *        (D2 slice 1, `docs/debugger-repl.md` §2.4).
 *
 * @ref velo_lang_debug_break_set takes a `const velo_lang_program_t *`, which a
 * velo program has no way to name. Resolving it from the session instead is
 * strictly SAFER than exposing the pointer would be: `break_set` already
 * refuses any program but the armed one, so routing through here makes that
 * refusal UNREACHABLE rather than merely reportable.
 *
 * @return @ref VELO_LANG_DEBUG_BREAK_NO_SESSION when nothing is armed;
 *         otherwise exactly what @ref velo_lang_debug_break_set answers.
 */
velo_lang_debug_break_t
velo_lang_debug_break_at(const char *path, uint32_t line, uint32_t *out_line);

/**
 * @brief May a REPL's `quit` kill this debuggee? DEC-D2-ABANDON-POLICY (c),
 *        with (a) as the fallback. NO SIDE EFFECT — see
 *        @ref velo_lang_debug_kill_debuggee for the act.
 *
 * THE REFUSAL IS THE WHOLE OF WHAT THIS EPIC DOES ABOUT THE OPEN DEFECT, and
 * it must stay that way: abandoning a stopped task the program spawned is a
 * heap use-after-free under ASan, and force-clearing the slot trades it for a
 * 67 KB leak. DEC-D0-ABANDON is unruled, so D2 routes AROUND the defect rather
 * than answering it. The test is "the stopped task is not the ENTRY task",
 * which is CONSERVATIVE: it refuses every spawned task, not only one inside a
 * `with Domain()`. Deliberately — the session cannot see a nursery scope, and
 * refusing too much is the safe direction for a defect whose other arm corrupts
 * the heap.
 *
 * THE "COSTS A USER NOTHING THEY CAN REACH" HALF OF THAT ARGUMENT EXPIRED IN D2
 * SLICE 5, and it is narrowed here rather than left to read as still true.
 * @ref velo_lang_debug_targets_set now has a verb (`target <id>`), so a user
 * can deliberately stop a task the program spawned and then be refused a
 * `quit`. The refusal stands — DEC-D0-ABANDON is still unruled and the other
 * arm is a heap use-after-free — but it is now a limitation a user MEETS rather
 * than one fenced out of reach, so the REPL says what to do about it
 * (`continue`, then quit) and `docs/lang/README.md` documents the pairing.
 *
 * SPLIT FROM THE ACT because the two want different MOMENTS. The policy is
 * decided where the user typed `quit` — inside a `dbg` line, so the verb can
 * print the refusal — while the kill must happen where a signal can be
 * delivered: `velo_task_signal` routes through the caller's own scheduler id,
 * and a debugger's pre-run prompt (the `arm` hook) runs before any scheduler
 * is attached, so a kill issued there would silently fail and the program
 * would run anyway. The driver therefore latches the verdict and kills from
 * its poll hook, which is an ordinary task dispatch.
 */
velo_lang_debug_quit_t velo_lang_debug_quit_check(void);

/**
 * @brief Kill the debuggee: `VELO_TASK_SIGNAL_TERMINATE` on the entry task.
 *
 * Works on a PAUSED task for free — a future park is already in
 * @c velo_task_apply_signal's cancel set — so the task unwinds, runs its
 * `terminate:`, and clears its own stop through
 * @ref velo_lang_debug_stop_clear. That is why this does NOT detach: detaching
 * while a task is still stopped LATCHES abandonment
 * (@ref velo_lang_debug_abandoned) and would fail a run the user deliberately
 * ended. A caller waits for @ref velo_lang_debug_debuggee_alive to go false and
 * detaches then, when there is no stop left to latch.
 *
 * CALL IT FROM A TASK DISPATCH (the poll hook), never from the arm hook — see
 * @ref velo_lang_debug_quit_check. Idempotent in the way that matters: a second
 * TERMINATE on a task already unwinding is the runtime's documented no-op.
 *
 * @return whether the signal was accepted. False means the debuggee is already
 *         gone, or that there was no addressable one to begin with.
 */
bool velo_lang_debug_kill_debuggee(void);

/* Forward-declared EXPLICITLY rather than left to the first prototype that
 * names it: without this the tag would enter scope from
 * velo_lang_debug_vm_state_of's RETURN type, so reordering the two
 * declarations below would put it in parameter scope instead and the two
 * pointers would stop being the same type. */
struct vm_state_s;

/**
 * @brief The VM execution state behind @p hdr, or NULL if it is not a VM task.
 *
 * IDENTITY BY @c run_fn, which is the whole of the "is this debuggable" test
 * (§2.4): a C task, an emitted native task or a shell task answers NULL rather
 * than being misread, and no new field is needed on a 64-byte header that has
 * no spare bits. The returned state is OPAQUE here — its definition is private
 * to the VM — and is valid only while @p hdr is alive.
 */
struct vm_state_s *velo_lang_debug_vm_state_of(velo_task_header_t *hdr);

/** @brief Call depth of @p vm, or 0 for NULL. 1 = the entry body itself. */
int velo_lang_debug_vm_nframes(const struct vm_state_s *vm);

/**
 * @brief The STOPPED task's VM state, or NULL when nothing is stopped — the
 *        second shim of `docs/debugger-repl.md` §2.4 (D2 slice 1).
 *
 * The frame accessors below all take a `struct vm_state_s *`, which — like the
 * program pointer @ref velo_lang_debug_break_at hides — a velo program cannot
 * name. There is exactly one state a debugger may read them on (the block
 * comment below says why: a RUNNING task's innermost frame is a torn
 * snapshot), so resolving it from the session is not a convenience, it is the
 * only correct choice expressed as a function.
 *
 * Resolved through @c g_velo_task_registry the way `kill` resolves a header,
 * and the identity test is @ref velo_lang_debug_vm_state_of's `run_fn` one, so
 * a recycled slot answers NULL rather than a stranger's frames.
 */
struct vm_state_s *velo_lang_debug_stopped_vm(void);

/* ---------------------------------------------------------------------------
 * A STOPPED FRAME's LOCALS (D0 slice 4).
 *
 * FRAME INDEXING IS 0-BASED FROM THE ENTRY BODY: 0 is the outermost frame and
 * `velo_lang_debug_vm_nframes(vm) - 1` is the innermost — the one the task
 * stopped in. Every accessor below answers a neutral value (0 / NULL / false)
 * for an out-of-range frame or slot rather than trapping, so a debugger may
 * walk a depth it read a moment ago without re-checking.
 *
 * READ THEM ONLY WHILE THE TASK IS STOPPED. Nothing here parks, allocates or
 * mutates, so reading a *running* task's frame is memory-safe — but the answer
 * is a torn snapshot: the innermost frame's `pc` is written back only at a
 * suspend, so @ref velo_lang_debug_local_defined would be answering about a
 * position the task has long left. The values themselves belong to the paused
 * task's pools and are freed when it finishes.
 *
 * THE VALUE COLUMNS ARE FIXED SCALARS, which is DEC-D0-VALUE (b) taken
 * literally and the same idiom the slice-1 task cursor uses (velo/debug.h). No
 * accessor hands back a pointer INTO the paused task — @ref
 * velo_lang_debug_local_str copies — for the reason
 * @ref velo_lang_debug_stop_t states about itself: a borrowed pointer into
 * another task's pools is a lifetime rule this v1 does not have, and inventing
 * one is what DEC-D0-VALUE (c) defers until a consumer needs it. A local of a
 * compound kind (list, dict, struct, Array, …) therefore reports its KIND and
 * its static TYPE and no contents; rendering one is D2's question, and the
 * tensor statistics DEC-D0-VALUE names ride there with it.
 *
 * NO VELO BINDING, per the fence slices 2 and 3 both held: the `debug` stdlib
 * module's rows are pinned by a codegen-parity case asserting both backends
 * answer identically, and every answer here is VM-only (DEC-D0-BACKEND (a)).
 * The `debug.locals_*` naming room stays reserved for D2, which is the consumer
 * that decides the velo-visible verb set.
 * ------------------------------------------------------------------------ */

/**
 * @brief How many local slots frame @p frame of @p vm has.
 *
 * This is the frame's whole slot table, temporaries included — the compiler
 * allocates anonymous slots for a `match` subject, a comprehension collector
 * and so on, and they are rows like any other. @ref velo_lang_debug_local_name
 * answers NULL for them, which is how a debugger tells them apart.
 */
int velo_lang_debug_frame_locals(const struct vm_state_s *vm, int frame);

/**
 * @brief The source name of local @p index, or NULL for a compiler temporary.
 *
 * BORROWED AND NOT NUL-TERMINATED — it is a slice of the program's source text,
 * which outlives the run (the same discipline as @ref velo_lang_debug_stop_t's
 * @c path). @p out_len receives the length; it may be NULL only if the caller
 * has no use for the name, since the pointer alone cannot be printed.
 */
const char *velo_lang_debug_local_name(const struct vm_state_s *vm, int frame,
                                       int index, uint32_t *out_len);

/**
 * @brief Whether local @p index has been bound yet at the frame's position.
 *
 * THE ANSWER TO "why is `x` None". A frame's slot table is flat and
 * function-wide — the compiler never pops or rewinds a slot — so a variable
 * declared at the bottom of a body exists as a zeroed (i.e. `None`) slot from
 * the frame's first instruction. Showing every slot at every stop would report
 * a body's whole vocabulary as `None`, so each row records the pc its binding
 * was created at and this compares the frame's own pc against it.
 *
 * A slot first bound inside a loop body stays defined across the back edge:
 * the frame keeps a WRITTEN bit per slot, set by `STORE` (DEC-72-R4 (a)),
 * so a slot written with None is defined too.
 *
 * False is NOT "no such slot": an out-of-range index also answers false, as
 * does a slot the execution has not reached. A debugger that wants the
 * difference asks @ref velo_lang_debug_frame_locals first.
 */
bool velo_lang_debug_local_defined(const struct vm_state_s *vm, int frame,
                                   int index);

/**
 * @brief The STATIC type of local @p index, or NULL when it has none.
 *
 * Borrowed from the checker's type arena, which the run keeps alive — the same
 * pointers the chunk's `print_types` and `param_types` tables already hold, so
 * this adds no lifetime rule. NULL for a compiler temporary, for a binding the
 * checker records no type on (a comprehension binder, a `select` capture), and
 * for every slot of a program compiled below the checker.
 *
 * A POINTER HERE AND A COPY FOR VALUES, deliberately: a type is compile-time
 * data with the chunk's lifetime, whereas a value lives in the paused task's
 * pools. This is what lets a debugger see `Array[F32]` — element format and
 * shape and all — before it asks anything about the storage block.
 */
const velo_lang_type_t *velo_lang_debug_local_type(const struct vm_state_s *vm,
                                                   int frame, int index);

/**
 * @brief The value kind of local @p index; @ref VELO_LANG_NONE when unset.
 *
 * A slot no `STORE` has written yet (and that is not a parameter) answers
 * None, so enumerating every slot needs no liveness analysis. A written slot
 * answers by its STATIC kind: the tag every value of that
 * kind carries (an enum or char is INT, a tuple LIST, bytes STRING, an
 * `@extern` handle EXTERN -- its SLOT kind, never the STRUCT of its static
 * type), None for a struct slot holding a nullable struct's None
 * or a handle slot holding a NULL pointer. A sum, protocol, error
 * union or untyped slot (a comprehension binder) answers its value's own tag,
 * and so does a name rebound at another kind in the same function (the slot
 * records its FIRST binding's type). Distinct from
 * @ref velo_lang_debug_local_type, which is what the CHECKER proved for that
 * first binding: the two disagree where a slot is not yet bound and where a
 * name was rebound at another kind.
 */
velo_lang_value_kind_t velo_lang_debug_local_kind(const struct vm_state_s *vm,
                                                  int frame, int index);

/** @brief Local @p index as an int; 0 unless its kind is @ref VELO_LANG_INT. */
int64_t velo_lang_debug_local_int(const struct vm_state_s *vm, int frame,
                                  int index);

/** @brief Local @p index as a float; 0 unless @ref VELO_LANG_FLOAT. */
double velo_lang_debug_local_float(const struct vm_state_s *vm, int frame,
                                   int index);

/** @brief Local @p index as a bool; false unless @ref VELO_LANG_BOOL. */
bool velo_lang_debug_local_bool(const struct vm_state_s *vm, int frame,
                                int index);

/**
 * @brief Copy local @p index's string bytes into @p buf.
 *
 * COPIES rather than borrowing: the string object belongs to the paused task's
 * pool and dies with it, and this surface holds no pointer into a task it does
 * not control (see the block comment above).
 *
 * @param buf   Receives up to @p bufsz - 1 bytes plus a NUL; untouched when
 *              @p bufsz is 0, and may be NULL to ask only for the length. A
 *              velo string may contain embedded NULs, so a caller wanting them
 *              uses the returned length rather than @c strlen.
 * @return The string's FULL byte length — which may exceed what was copied, as
 *         @c snprintf reports — or 0 when the local is not a string.
 */
size_t velo_lang_debug_local_str(const struct vm_state_s *vm, int frame,
                                 int index, char *buf, size_t bufsz);

/**
 * @brief Describe local @p index's `Array`/`Tensor` storage — dtype, shape and
 *        the five DEC-D2-STATS columns — in ONE strided pass (D2 slice 4).
 *
 * THE ONE COMPOUND A DEBUGGER MAY LOOK INSIDE, and it is a reduction rather
 * than an exception to the block comment above: nothing here hands back a
 * pointer into the paused task, so the lifetime rule is unchanged. What
 * crosses is a value struct the caller owns. A list, dict or struct local
 * still reports its kind and nothing else, because there is no fixed-size
 * summary of one that would be worth the surface.
 *
 * THE ANSWER IS THE OBJECT's, NOT THE ANNOTATION's. dtype and shape are read
 * from the storage block, not from @ref velo_lang_debug_local_type — so a
 * DYNAMIC `Array[F32]` local, whose static type carries no extent at all,
 * still reports the shape it actually has, and a VIEW reports its own rather
 * than its base's. (A static type's extents cannot be symbolic here either
 * way: monomorphization erases every dimension variable before a backend runs,
 * so a live array's shape is always concrete.)
 *
 * @param out Receives the description; must not be NULL. On every false answer
 *            it is the neutral one @ref velo_lang_array_stats writes — a zero
 *            count with NaN statistics — never untouched.
 * @return false when there is no such frame or slot, when the slot is not
 *         bound yet, or when it is not an Array. A caller that needs the three
 *         apart asks @ref velo_lang_debug_frame_locals,
 *         @ref velo_lang_debug_local_defined and
 *         @ref velo_lang_debug_local_kind, exactly as it already does to tell
 *         an out-of-range slot from an unreached binding.
 */
bool velo_lang_debug_local_array_stats(const struct vm_state_s *vm, int frame,
                                       int index, velo_lang_array_stats_t *out);

/* ---------------------------------------------------------------------------
 * WHICH FUNCTION, AND WHERE (D2 slice 3, DEC-D2-FRAMES (a)).
 *
 * D0 slice 4 filed these under `stackTrace`/`scopes` — the DAP SPELLING — and
 * left frame *k* anonymous: a debugger could enumerate its locals but not say
 * which function or line it was at, so `bt` was not expressible and `frame 2`
 * was a bare number. The datum is the same one a REPL backtrace needs, so D2
 * pulls it forward. NO NEW DEBUG INFO and NO NEW LIFETIME RULE: the name is the
 * program function table's borrowed source slice (exactly what
 * @ref velo_lang_debug_local_name already hands out) and the position is
 * @ref velo_chunk_position over the T2b table every compile records anyway.
 *
 * SAME FRAME INDEXING as the locals accessors above — 0 is the OUTERMOST frame
 * and `velo_lang_debug_vm_nframes(vm) - 1` the innermost — and the same
 * totality: an out-of-range frame answers NULL / false rather than trapping.
 * ------------------------------------------------------------------------ */

/**
 * @brief The source NAME of the function frame @p frame is running, or NULL.
 *
 * BORROWED AND NOT NUL-TERMINATED, the discipline
 * @ref velo_lang_debug_local_name states: it is a slice of the program's
 * source text, which outlives the run. @p out_len receives the length and may
 * be NULL only if the caller has no use for the name.
 *
 * RESOLVED BY CHUNK IDENTITY against the program's function table, which is
 * total because every frame's chunk comes from it — the entry frame's is the
 * task the run was started on and every CALL arm pushes `&callee->chunk`. NULL
 * therefore means one of: no VM, no such frame, a chunk executed with no
 * program behind it (@ref velo_lang_vm_exec's bare-chunk form), or a function
 * the compiler left unnamed.
 *
 * A METHOD REPORTS ITS BARE NAME (`area`, not `Circle.area`), because that is
 * what the function table holds; the owning struct is `method_of` there, and
 * qualifying the display is a rendering choice a consumer can make later
 * without a second accessor. A `@staticmethod` runs as a task with a minted
 * name and reports its source spelling, `P.make`.
 */
const char *velo_lang_debug_frame_name(const struct vm_state_s *vm, int frame,
                                       uint32_t *out_len);

/**
 * @brief The source position frame @p frame is AT: path, line and column.
 *
 * THE OUTER FRAMES ARE LOOKED UP AT THEIR CALL, not at their resume point. A
 * frame's `pc` is where it RESUMES: the stopping instruction itself for the
 * innermost frame (the BREAK arm writes it back before returning PAUSE — so
 * this agrees with @ref velo_lang_debug_stop_t by construction), but the
 * instruction AFTER the CALL for every outer one. So an outer frame is looked
 * up at `pc - 1` — the CALL — exactly as the VM's fault reporter positions a
 * faulting site.
 *
 * MEASURED INERT TODAY, and recorded rather than claimed as coverage (D2 slice
 * 3). Positions are stamped PER STATEMENT — `compile_stmt` is the one site, and
 * it saves and restores around the statement — and no statement form ends with
 * its CALL: an assignment emits the STORE, a bare call the POP, a `return` the
 * RETURN, all inheriting the same position. So the resume point shares the
 * CALL's row and `pc - 1` answers identically. Probed over nine caller shapes
 * (assignment, bare call, tail call, an `if` body, a `for` body, a `while`
 * body, a multi-line statement, a None-returning callee, a two-call
 * expression), in a build with the adjustment and one without: byte-identical.
 * It is kept because it is the STRUCTURALLY correct lookup — a statement form
 * that did end with a CALL would report its caller one line on — and because
 * the alternative is a second spelling of what the fault path already does.
 *
 * Writes nothing and returns false when there is no such frame, or when the
 * chunk carries no position row for the instruction: a caller must then report
 * WITHOUT a position rather than inventing one, which is
 * @ref velo_chunk_position's own contract. @p out_path may be NULL, meaning
 * "the file being compiled" — the same NULL @ref velo_lang_debug_stop_t's
 * `path` carries, and every stop of a single-file program.
 */
bool velo_lang_debug_frame_position(const struct vm_state_s *vm, int frame,
                                    uint32_t *out_line, uint32_t *out_col,
                                    const char **out_path);

/* ---------------------------------------------------------------------------
 * THE VM's SIDE OF THE SEAM. Everything below is called BY src/velo/lang/vm.c
 * and by nobody else; it is declared here rather than in a private header
 * because `-Werror=missing-prototypes` wants a declaration for each and one
 * home for the session is better than two.
 * ------------------------------------------------------------------------ */

/**
 * @brief Hand the session the program and the entry task, then run the arm
 *        hook. Called once per run, before any task is queued.
 *
 * TAKES THE HEADER, NOT AN ID, and that is a census finding rather than a
 * convenience: registration in `g_velo_task_registry` is ON DEMAND
 * (@ref velo_task_registration_acquire), so a VM entry task that never opens a
 * `with Domain()` is NOT registered and its `VELO_TASK_INDEX` reads 0 — an id
 * `kill` rejects, `proc` cannot resolve, and two such tasks would share. The
 * design's noun ("the id `kill` and `proc` accept", §6) is therefore only real
 * for a REGISTERED task, so a debug session becomes a HOLDER of the debuggee's
 * registration for its lifetime, which is exactly what the holder-counted seam
 * exists for. @ref velo_lang_debug_disarm releases it.
 */
void velo_lang_debug_arm(const velo_lang_program_t *program,
                         velo_task_header_t *entry);

/**
 * @brief Queue the debug controller task on @p sched when a session is
 *        attached; a no-op otherwise.
 *
 * MUST be called before the entry task is queued: the ready band is FIFO, so
 * queueing the controller first is what guarantees a poll before the
 * debuggee's first dispatch.
 */
void velo_lang_debug_controller_queue(velo_scheduler_t *sched);

/**
 * @brief End the run: clear every patch, drop the controller, forget the
 *        program. Called after the engine stops, before the program is freed.
 */
void velo_lang_debug_disarm(void);

/**
 * @brief The instruction patch @p index displaced, or NULL for a stale index.
 *
 * ONE INDEX SPACE OVER TWO TABLES, split at
 * @ref VELO_LANG_DEBUG_MAX_BREAKPOINTS: below it a breakpoint slot, at or above
 * it a step site (slice 3). The VM never needs to know which — it asks for the
 * instruction it must run — and the session, which does need to know, asks
 * itself through @ref velo_lang_debug_should_stop.
 */
const velo_instr_t *velo_lang_debug_displaced(int32_t index);

/**
 * @brief Should the task with registry index @p task_id stop here?
 *
 * @param patch    The patched site's index, i.e. the BREAK instruction's `arg`.
 *                 It is what tells a breakpoint hit from a step site, which the
 *                 unpausable tally and the stop's reason both key on.
 * @param task_id  Meaningful only when @p pausable — a no-park context has no
 *                 owning task to name.
 * @param pausable false in a no-park context — the run-time half of the fence
 *                 the set-time one cannot complete. A false answer is COUNTED
 *                 (@ref velo_lang_debug_unpausable_hits) for a BREAKPOINT,
 *                 never silent, which is why this refusal is tested BEFORE the
 *                 target filter.
 * @param nframes  The stopping VM's call depth, which is what
 *                 @ref VELO_LANG_DEBUG_STEP_OVER and
 *                 @ref VELO_LANG_DEBUG_STEP_OUT compare against the depth their
 *                 step was issued at. Read only on the step path, where
 *                 @p pausable is true — so it is always the TARGET task's own
 *                 top-level VM, never a sub-VM's unrelated count.
 */
bool velo_lang_debug_should_stop(int32_t patch, uint64_t task_id, bool pausable,
                                 int nframes);

/**
 * @brief Latch the stop event and mint the future the task will park on.
 *
 * CALLED ONLY AFTER A TRUE FROM @ref velo_lang_debug_should_stop, which is
 * where the stop's REASON was decided; this is where it is committed, together
 * with consuming any pending step. The pair is a contract the VM already had —
 * `should_stop` refuses a second stop, so recording one is unreachable — and
 * slice 3 relies on the same ordering rather than re-deriving the reason from
 * state that has already moved on.
 *
 * @return The future, BORROWED: the caller `velo_future_await`s it (which takes
 *         the awaiting task's own reference) and must never release it — the
 *         session owns this one, and @ref velo_lang_debug_resume,
 *         @ref velo_lang_debug_stop_clear, @ref velo_lang_debug_detach and
 *         @ref velo_lang_debug_disarm are its four drops. NULL on allocation
 *         failure, or if a task is already stopped, which the VM reports as a
 *         failed park either way.
 */
velo_future_t *velo_lang_debug_stop_record(uint64_t task_id, const char *path,
                                           uint32_t line, uint32_t col,
                                           int nframes);

/**
 * @brief Forget an outstanding stop for @p task_id, releasing the debugger's
 *        future reference WITHOUT fulfilling it. A no-op for any other id.
 *
 * Called when a stopped task starts unwinding — a `kill` on a paused task,
 * which the future park already makes work. Without it the session would go on
 * reporting a stop for a task that is gone, and hold its cell forever.
 */
void velo_lang_debug_stop_clear(uint64_t task_id);

#endif /* VELO_LANG_VMDEBUG_H */
