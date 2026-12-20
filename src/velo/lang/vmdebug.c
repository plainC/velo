/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

#include "velo/lang/vmdebug.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/config.h" /* VELO_CONFIG_MAX_TASKS (registry bound) */
#include "velo/future.h"
#include "velo/lang/bytecode.h"
#include "velo/lang/vm.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h" /* velo_task_registration_acquire/_release */
#include "velo/types.h"

/* One patched site. The DISPLACED instruction is kept by value rather than
 * re-read from anywhere, because it is the only surviving copy: the patch
 * overwrote the chunk's. */
typedef struct {
    velo_chunk_t *chunk;    /* the patched chunk (see the const note below) */
    size_t at;              /* instruction index that now holds OP_BREAK */
    velo_instr_t displaced; /* the original instruction — only when `patched` */
    const char *path;       /* borrowed module path of the resolved row */
    uint32_t line;
    uint32_t col;
    bool used;
    /* WHETHER THIS ROW OWNS THE BYTECODE WRITE. False when the site was
     * ALREADY patched as a STEP site (slice 3), which happens whenever a
     * breakpoint is set after the first step of a session: patching over a
     * VELO_OP_BREAK would displace the breakpoint itself and lose the original
     * for good — the same accident the ALREADY answer prevents between two
     * breakpoints. Such a row is still a real breakpoint; it is just recognised
     * by SITE rather than by index (see patch_is_breakpoint), and the step
     * table's own teardown is what restores the instruction. */
    bool patched;
} debug_bp_t;

/* One statement site patched for STEPPING (slice 3). Deliberately NOT a
 * debug_bp_t: it carries no line/col (the stop reads those from the position
 * table, exactly as a breakpoint stop does), it is allocated rather than a
 * fixed array (there is one per statement in the program, not 32), and its
 * lifetime rule is the opposite one — a breakpoint is cleared on request, a
 * step site lives until the session detaches. */
typedef struct {
    velo_chunk_t *chunk;
    size_t at;
    velo_instr_t displaced;
} debug_step_site_t;

/*
 * THE SESSION. One per process, because v1 is one debugger in one engine
 * (DEC-D0-ATTACH (a)) and every callback here runs on the debuggee's own
 * thread — the arm hook before any task is queued, the poll hook as an
 * ordinary task dispatch. That is what lets this be plain memory instead of a
 * lock: there is no second thread with a reason to touch it.
 *
 * NOT thread-local, unlike debuglang.c's enumeration latch, and the difference
 * is not an inconsistency: a cursor answers a question for whoever asked, while
 * a session OWNS a patched program that every thread running it must see.
 *
 * THE FLAGS ARE ALL AT THE BOTTOM, together, rather than each beside the state
 * it describes. Slice 3 added a fourth `bool` and an enum, and one-byte fields
 * interleaved with pointers cost seven bytes of hole apiece — 32 wasted bytes,
 * which the padding analyzer is a tidy ERROR about. Grouping them is the fix
 * that keeps every explanatory comment attached to its own field; the
 * alternative, the analyzer's own optimal order, would have separated `nbps`
 * from `bps` and `stopped` from `stop`.
 */
static struct {
    velo_lang_debug_hooks_t hooks;
    /* THE PROGRAM THIS SESSION IS ARMED ON. A breakpoint row holds a raw
     * borrowed chunk pointer with no lifetime link to the program it points
     * into, and detach/disarm WRITE through it to restore the displaced
     * instruction. Inside the intended flow (set from the arm hook, cleared by
     * disarm at the end of every run) that is safe — but nothing enforced it,
     * and break_set is public and took any program at all, so a row set outside
     * a run would outlive its chunk. Recording the armed program turns the
     * convention into a fence. */
    const velo_lang_program_t *program;

    debug_bp_t bps[VELO_LANG_DEBUG_MAX_BREAKPOINTS];
    size_t nbps;

    /* THE STEP SITES (slice 3): every statement of the armed program, patched
     * on the first step and un-patched only at detach/disarm. Armed once —
     * `step_armed` and not `steps != NULL`, because a program with no position
     * rows at all arms zero sites and must not be re-scanned on every step. */
    debug_step_site_t *steps;
    size_t nsteps;

    /* THE OUTSTANDING STEP REQUEST. `base_frames` is the call depth the step
     * was issued AT, which is the only thing OVER and OUT need: the frame stack
     * answers "am I back at or above where the user pressed the key" directly
     * (§3.2). Consumed by the stop that satisfies it. */
    struct {
        uint64_t task_id;
        int base_frames;
        velo_lang_debug_step_kind_t kind;
        bool active;
        /* A PAUSE, not a step (D3-S2). Set by velo_lang_debug_interrupt, which
         * arms the same statement sites but from a RUNNING state and with no
         * depth filter — step_wants lands it at the very next statement, and
         * should_stop reports VELO_LANG_DEBUG_STOP_PAUSE. Read only under
         * `active`; velo_lang_debug_step clears it, so a real step can never be
         * misread as a pause. */
        bool is_pause;
    } step;

    uint64_t targets[VELO_LANG_DEBUG_MAX_TARGETS];
    size_t ntargets;
    /* WHICH SCHEDULER THE DEBUGGEE RUNS ON, stamped by
     * velo_lang_debug_controller_queue — the one point that is handed it. -1
     * until then, which is the honest answer at the `arm` hook: no scheduler
     * exists yet. See velo_lang_debug_debuggee_scheduler for why this is
     * recorded rather than derived from the entry header (never dereferenced)
     * or from velo_scheduler_self (the CALLING thread, which is the debuggee's
     * only under DEC-D2-TOPOLOGY (a)). */
    int64_t debuggee_sched;
    /* The default target when ntargets == 0, plus the registration this
     * session HOLDS to make that id addressable at all (see
     * velo_lang_debug_arm). */
    uint64_t entry_task_id;
    velo_task_header_t *entry_task;
    /* THE (id, generation) PAIR AS THE REGISTRY'S OWN slot TYPE, which is what
     * makes velo_lang_debug_debuggee_alive's pointer comparison ABA-proof: a
     * header freed and a NEW task malloc'd at the same address, registered into
     * the same recycled index, would otherwise read as "still alive". The
     * registry already carries this exact mechanism for exactly that class
     * (velo_task_slot_record / _is_current, and velo_task_notify_owner's
     * owner_gen check), so closing it reuses a predicate rather than
     * open-coding a second comparison. */
    velo_task_slot_t entry_slot;

    /* The outstanding stop. `future` is the debugger's OWN reference to the
     * cell the paused task awaits; the awaiting task holds its own, so
     * releasing this one never frees a cell a parked task still names. */
    velo_lang_debug_stop_t stop;
    velo_future_t *future;
    /* THE PATCH INDEX THE STOPPED TASK WILL RESUME THROUGH (D3-S2). It is the
     * BREAK site's `arg` at the pc the pause recorded — the same index the VM's
     * dbg_resume_at1 points at — committed here by velo_lang_debug_stop_record
     * from `pending_patch`, exactly as `stop.reason` is committed from
     * `pending_reason`. velo_lang_debug_break_clear_others reads it to find the
     * ONE site it must not un-patch: a value below
     * VELO_LANG_DEBUG_MAX_BREAKPOINTS (with reason BREAKPOINT) names the active
     * OWNING breakpoint; anything else means the resume site is a step-table
     * patch, so no breakpoint is active and all may clear. Meaningful only
     * under `stopped`. */
    int32_t stop_patch;

    uint64_t unpausable;

    velo_task_header_t *controller;

    /* Decided by velo_lang_debug_should_stop, committed by
     * velo_lang_debug_stop_record — the two are a contract-bound pair, and
     * carrying the verdict between them is cheaper and less fragile than
     * re-deriving it from a step request the record is about to consume. */
    velo_lang_debug_stop_reason_t pending_reason;
    /* The BREAK site index should_stop just decided to stop at, committed into
     * `stop_patch` by stop_record — the pair that carries the active site from
     * the decision to the record, the same shape `pending_reason` uses. */
    int32_t pending_patch;

    bool attached;
    /* Whether the statement sites are patched — `step_armed` and not
     * `steps != NULL`, because a program with no position rows at all arms
     * zero sites and must not be re-scanned on every step. */
    bool step_armed;
    /* Whether a task is stopped right now: the flag `stop` and `future` above
     * are only meaningful under. */
    bool stopped;
    /* A STOP THE DEBUGGER WALKED AWAY FROM. Latched by
     * @ref velo_lang_debug_detach when a task is still stopped, cleared by
     * @ref velo_lang_debug_attach — and it lives on the SESSION rather than on
     * the task for a reason a first attempt got wrong: the per-task record
     * (`vm_state_t::dbg_resume_at1`) is cleared only by the BREAK arm on the
     * resume, and the documented "resume, then clear" order un-patches the site
     * BEFORE the woken task gets there, so the task never re-enters the arm and
     * the field stays set. A guard keyed on it therefore condemned a perfectly
     * correct run (measured: rc 1304 with the full correct output). Abandonment
     * is a property of the DEBUGGER's behaviour, so it is recorded where that
     * behaviour happens. */
    bool abandoned;
} g_dbg;

/* Defined with the rest of the step machinery, below the breakpoint fence it
 * shares; declared here because both session teardowns run it. */
static void step_disarm(void);
/* …and this one because velo_lang_debug_break_clear_all hands its sites over
 * rather than restoring them while stepping is armed. */
static bool step_adopt_site(velo_chunk_t *chunk, size_t at,
                            velo_instr_t displaced);

/*
 * DROP AN OUTSTANDING STOP WITHOUT FULFILLING IT — the one teardown both
 * @ref velo_lang_debug_detach and @ref velo_lang_debug_disarm perform, factored
 * so the two cannot drift.
 *
 * IT UNREGISTERS THE STOPPED TASK, and that is not hygiene — it is the
 * CLAUDE.md contract "a task's registry slot must be cleared before its last
 * release", which the abandoned CHILD path broke and which cost a heap
 * use-after-free. An abandoned task stays parked on the released future until
 * `velo_scheduler_destroy`, where the future finalizer drops the park reference
 * — its last — and frees the header. The mailbox-park stray sweep that runs
 * afterwards walks `g_velo_task_registry` and releases whatever it finds homed
 * on the dying scheduler, so a populated slot naming a freed header is a second
 * release of it (ASan: velo_task_mailbox_of <- velo_task_free <- task_gc_free).
 *
 * THE ENTRY TASK NEEDS THE SAME FORCE-CLEAR, and this is DEC-D0-ABANDON part 1
 * (docs/debugger-core.md §7): the earlier comment here assumed
 * @ref velo_lang_debug_disarm's `velo_task_registration_release` always drops
 * the entry's slot on the way out, which is true only when the session is its
 * ONLY holder. Abandoning a stopped SPAWNED CHILD leaves the entry's own
 * `with Domain()` blocked forever on the nursery drain, and `velo_nursery_init`
 * had ALREADY acquired a registration for that same entry task as its owner —
 * sharing the one index (registration is reference-counted per task, not
 * per-holder) — so disarm's release only decrements it; the nursery's own share
 * is dropped at scope fini, which never runs for a Domain whose child was
 * abandoned. The slot then outlives the entry task's last
 * `velo_task_release` exactly as the child's did, and
 * `velo_scheduler_destroy`'s stray sweep double-frees it. Force-clearing it
 * here — unconditionally, the same way the stopped task above is force-cleared
 * regardless of who else holds it — closes that second copy of the identical
 * defect. Skipped when the stopped task IS the entry (no spawned child
 * involved): the unregister above already cleared this exact slot.
 */
static void
abandon_stop(bool latch)
{
    if (g_dbg.stopped) {
        /* Resolved the way `kill` resolves a header — through the registry,
         * from a thread that is a QSBR participant, so a retired header cannot
         * be observed mid-slice. NULL means the slot was already cleared, which
         * is exactly what we are about to ensure. */
        velo_task_header_t *stopped_task =
            g_dbg.stop.task_id < (uint64_t)VELO_CONFIG_MAX_TASKS
                ? g_velo_task_registry[g_dbg.stop.task_id]
                : NULL;
        if (stopped_task != NULL) {
            velo_task_unregister_task(stopped_task);
        }
        if (latch) {
            g_dbg.abandoned = true;
            if (g_dbg.stop.task_id != g_dbg.entry_task_id &&
                g_dbg.entry_task_id != 0 &&
                g_dbg.entry_task_id < (uint64_t)VELO_CONFIG_MAX_TASKS &&
                velo_task_slot_is_current(g_dbg.entry_slot)) {
                velo_task_header_t *entry_task =
                    g_velo_task_registry[g_dbg.entry_task_id];
                if (entry_task == g_dbg.entry_task) {
                    velo_task_unregister_task(entry_task);
                }
            }
        }
    }
    if (g_dbg.future != NULL) {
        velo_future_release(g_dbg.future);
        g_dbg.future = NULL;
    }
    g_dbg.stopped = false;
}

/* The session-table entries only the table reaches. */
static uint32_t velo_lang_debug_break_line(size_t index);
static velo_lang_debug_interrupt_t velo_lang_debug_interrupt(void);
static uint64_t velo_lang_debug_target_id(size_t index);
static size_t velo_lang_debug_targets_count(void);

/* What the `debug` rows reach; see velo/lang/debug_session.h. */
static const velo_lang_debug_session_ops_t g_session_ops = {
    .attached = velo_lang_debug_attached,
    .break_at = velo_lang_debug_break_at,
    .break_clear_all = velo_lang_debug_break_clear_all,
    .break_count = velo_lang_debug_break_count,
    .break_line = velo_lang_debug_break_line,
    .break_path = velo_lang_debug_break_path,
    .break_clear_others = velo_lang_debug_break_clear_others,
    .interrupt = velo_lang_debug_interrupt,
    .stopped = velo_lang_debug_stopped,
    .resume = velo_lang_debug_resume,
    .step = velo_lang_debug_step,
    .quit_check = velo_lang_debug_quit_check,
    .unpausable_hits = velo_lang_debug_unpausable_hits,
    .debuggee_scheduler = velo_lang_debug_debuggee_scheduler,
    .targets_set = velo_lang_debug_targets_set,
    .targets_count = velo_lang_debug_targets_count,
    .target_id = velo_lang_debug_target_id,
    .is_target = velo_lang_debug_is_target,
    .stopped_vm = velo_lang_debug_stopped_vm,
    .frame_locals = velo_lang_debug_frame_locals,
    .frame_name = velo_lang_debug_frame_name,
    .frame_position = velo_lang_debug_frame_position,
    .local_name = velo_lang_debug_local_name,
    .local_defined = velo_lang_debug_local_defined,
    .local_kind = velo_lang_debug_local_kind,
    .local_int = velo_lang_debug_local_int,
    .local_float = velo_lang_debug_local_float,
    .local_bool = velo_lang_debug_local_bool,
    .local_str = velo_lang_debug_local_str,
    .local_array_stats = velo_lang_debug_local_array_stats,
};

/* ------------------------------------------------------------------ session
 */

void
velo_lang_debug_attach(const velo_lang_debug_hooks_t *hooks)
{
    velo_lang_debug_detach();
    if (hooks == NULL) {
        return;
    }
    velo_lang_debug_session_install(&g_session_ops);
    g_dbg.hooks = *hooks;
    g_dbg.unpausable = 0;
    g_dbg.abandoned = false;
    g_dbg.attached = true;
    g_dbg.pending_reason = VELO_LANG_DEBUG_STOP_BREAKPOINT;
}

void
velo_lang_debug_detach(void)
{
    /* Order matters: drop the stop FIRST so the clear below is not refused by
     * its own stopped-task guard. Detaching is the debugger going away, and a
     * task still parked on the released future stays parked — the cancel set
     * (terminate) and the scheduler's future finalizer (teardown) are what
     * reclaim it, exactly as they would for any other future park. LATCHING,
     * because a detach is the shape a debugger abandons a debuggee in. */
    abandon_stop(true);
    (void)velo_lang_debug_break_clear_all();
    /* AFTER the breakpoints, and the order is what keeps a SHADOWED row
     * consistent: a breakpoint set over an existing step site does not own the
     * bytecode write, so the clear above leaves that site patched and this
     * restores the true original exactly once. */
    step_disarm();
    memset(&g_dbg.hooks, 0, sizeof(g_dbg.hooks));
    memset(&g_dbg.stop, 0, sizeof(g_dbg.stop));
    memset(&g_dbg.step, 0, sizeof(g_dbg.step));
    memset(g_dbg.targets, 0, sizeof(g_dbg.targets));
    g_dbg.ntargets = 0;
    g_dbg.entry_task_id = 0;
    /* Cleared here AND in velo_lang_debug_disarm, which is the other end of a
     * RUN — a session outlives a disarm, so both are needed. Here it is what
     * makes a detached session answer like a zero-initialised one: a bare 0 is
     * a REAL scheduler id and would let a pre-run `tasks` enumerate whatever
     * else the process is running. */
    g_dbg.debuggee_sched = -1;
    g_dbg.attached = false;
    /* THE UNPAUSABLE TALLY SURVIVES A DETACH, and zeroing it here was a real
     * defect: a debugger that gives up ends its session BY detaching, so the
     * count of "your breakpoint was reached somewhere nothing can stop" — the
     * only thing that distinguishes that from "your line never ran" — was
     * wiped by the very act of asking. @ref velo_lang_debug_attach zeroes it
     * for the next session instead. */
    /* THE CONTROLLER IS NOT CLEARED HERE, and a blanket memset over the whole
     * session — the first spelling of this — LEAKED it: a debugger detaches
     * from INSIDE its own poll hook (that is how a session ends), so the
     * controller is on the C stack above this call and its creation reference
     * is still outstanding. @ref velo_lang_debug_disarm drops it, after the
     * engine has stopped. */
}

bool
velo_lang_debug_attached(void)
{
    return g_dbg.attached;
}

bool
velo_lang_debug_abandoned(void)
{
    return g_dbg.abandoned;
}

uint64_t
velo_lang_debug_unpausable_hits(void)
{
    return g_dbg.unpausable;
}

bool
velo_lang_debug_debuggee_alive(void)
{
    if (!g_dbg.attached || g_dbg.entry_task == NULL ||
        g_dbg.entry_task_id == 0 ||
        g_dbg.entry_task_id >= (uint64_t)VELO_CONFIG_MAX_TASKS) {
        return false;
    }
    /* COMPARED, never dereferenced. The slot is cleared by the entry task's own
     * terminal dispatch (velo_task_notify_owner -> velo_task_unregister, which
     * is unconditional and zeroes the holder count with it), so a match means
     * the task can still run and a mismatch means it cannot — with no read of
     * memory the run may already have retired.
     *
     * THE GENERATION IS THE OTHER HALF (review): the pointer alone is an ABA
     * test, and a header freed and re-allocated at the same address into the
     * same recycled index would answer "alive" for a task this session never
     * armed on. velo_task_unregister bumps the generation BEFORE clearing the
     * slot, so observing the armed occupant implies the armed generation. */
    return velo_task_slot_is_current(g_dbg.entry_slot) &&
           g_velo_task_registry[g_dbg.entry_task_id] == g_dbg.entry_task;
}

int64_t
velo_lang_debug_debuggee_scheduler(void)
{
    /* THE `attached` TERM IS NOT REDUNDANT with the -1 detach clears: a session
     * that has never been attached is the zero-initialised aggregate, whose
     * field is 0 — a real scheduler id. */
    return g_dbg.attached ? g_dbg.debuggee_sched : -1;
}

velo_lang_debug_quit_t
velo_lang_debug_quit_check(void)
{
    if (!g_dbg.attached) {
        return VELO_LANG_DEBUG_QUIT_NO_SESSION;
    }
    /* THE OPEN DEFECT'S SHAPE, refused rather than answered — see the header.
     * Conservative on purpose: any stopped task that is not the entry task is
     * one the program spawned, and the ruling this would need (DEC-D0-ABANDON)
     * is not D2's to make. */
    if (g_dbg.stopped && g_dbg.stop.task_id != g_dbg.entry_task_id) {
        return VELO_LANG_DEBUG_QUIT_SPAWNED_CHILD;
    }
    return VELO_LANG_DEBUG_QUIT_OK;
}

bool
velo_lang_debug_kill_debuggee(void)
{
    if (!g_dbg.attached || g_dbg.entry_task_id == 0) {
        return false;
    }
    /* Works on a PAUSED task for free: velo_task_apply_signal's cancel set
     * already covers a future park, which is what a debugger stop IS. The task
     * unwinds, runs its `terminate:`, and clears its own stop through
     * velo_lang_debug_stop_clear — so by the time the debuggee is gone there is
     * nothing left for a detach to latch as abandonment. */
    return velo_task_signal((int)g_dbg.entry_task_id,
                            VELO_TASK_SIGNAL_TERMINATE);
}

struct vm_state_s *
velo_lang_debug_stopped_vm(void)
{
    if (!g_dbg.stopped || g_dbg.stop.task_id == 0 ||
        g_dbg.stop.task_id >= (uint64_t)VELO_CONFIG_MAX_TASKS) {
        return NULL;
    }
    velo_task_header_t *hdr = g_velo_task_registry[g_dbg.stop.task_id];
    if (hdr == NULL) {
        return NULL;
    }
    /* The run_fn identity test inside answers NULL for anything that is not a
     * VM task, so a recycled slot cannot be read as the stopped task's frames.
     */
    return velo_lang_debug_vm_state_of(hdr);
}

/* -------------------------------------------------------------- breakpoints
 */

/*
 * A function whose body can never park, so a breakpoint in it could only fault
 * (docs/debugger-core.md §3.3 — the `no_park` flag exists because REJECTING a
 * park after the fact was a use-after-free).
 *
 * INCOMPLETE BY CONSTRUCTION, and that is why the VM keeps a run-time belt:
 * `no_park` is a property of the execution CONTEXT, not of the function, so an
 * ordinary helper called from `__str__` runs inside the no-park sub-VM and this
 * predicate cannot know it. What this closes is the case a user will actually
 * hit — "stop on the line inside my `__str__`" — at the moment they ask, with
 * an answer instead of a runtime surprise.
 */
static bool
fn_cannot_park(const velo_lang_function_t *fn)
{
    if (fn->chunk.is_generator) {
        return true;
    }
    if (fn->method_of == NULL) {
        return false;
    }
    /* A dunder (`__str__`, `__eq__`, `__hash__`, …) is invoked through a
     * sub-VM that rejects every park. Tested on the SPELLING rather than
     * against typecheck_decl_struct.c's own `method_is_dunder`, which is
     * file-static there; the spelling is the language's frozen convention
     * (docs/lang/ naming.md) and a false positive here costs a refused
     * breakpoint, not a crash. */
    return fn->name_len >= 5 && fn->name[0] == '_' && fn->name[1] == '_' &&
           fn->name[fn->name_len - 1] == '_' &&
           fn->name[fn->name_len - 2] == '_';
}

/* Does position row @p row belong to the module @p path names? NULL @p path
 * means "any user module of the program": the main module and the user's
 * imports, which a single-file program wants and the header documents. A
 * standard-library module (the prelude included) has the synthetic path
 * "<name>" and executable lines of its own in every program that imports it,
 * so only an explicit path reaches it. */
static bool
row_path_matches(const velo_pos_entry_t *row, const char *path)
{
    if (path == NULL) {
        size_t n = row->path != NULL ? strlen(row->path) : 0;
        return n < 2 || row->path[0] != '<' || row->path[n - 1] != '>';
    }
    return row->path != NULL && strcmp(row->path, path) == 0;
}

velo_lang_debug_break_t
velo_lang_debug_break_set(const velo_lang_program_t *program, const char *path,
                          uint32_t line, uint32_t *out_line)
{
    if (!g_dbg.attached) {
        return VELO_LANG_DEBUG_BREAK_NO_SESSION;
    }
    /* Only the program this session was ARMED on: see the `program` field. */
    if (program == NULL || program != g_dbg.program) {
        return VELO_LANG_DEBUG_BREAK_NO_SESSION;
    }

    const velo_lang_function_t *best_fn = NULL;
    const velo_pos_entry_t *best_row = NULL;
    bool best_fenced = false;
    for (size_t i = 0; i < program->count; i++) {
        const velo_lang_function_t *fn = &program->functions[i];
        bool fenced = fn_cannot_park(fn);
        for (size_t r = 0; r < fn->chunk.npositions; r++) {
            const velo_pos_entry_t *row = &fn->chunk.positions[r];
            if (row->line < line || !row_path_matches(row, path)) {
                continue;
            }
            /* Nearest line wins; on a tie a body that CAN park beats one that
             * cannot, so a fenced function never shadows a usable site at the
             * same line. */
            if (best_row == NULL || row->line < best_row->line ||
                (row->line == best_row->line && best_fenced && !fenced)) {
                best_fn = fn;
                best_row = row;
                best_fenced = fenced;
            }
        }
    }
    /* Both terms, though they move together: the analyzer cannot see that a
     * non-NULL row implies a non-NULL function, and the deref below is a
     * cast-away-const that is worth being unambiguously guarded. */
    if (best_row == NULL || best_fn == NULL) {
        return VELO_LANG_DEBUG_BREAK_NO_LINE;
    }
    if (best_fenced) {
        return VELO_LANG_DEBUG_BREAK_NO_PARK;
    }

    /* CASTING AWAY const IS THE POINT, not a workaround: DEC-D0-STOP's cost is
     * "chunks become mutable", and this is the one writer. The VM holds a
     * program const because EXECUTION never writes it; the program's owner
     * (velo_lang_run_vm's local, a test's compile result) holds it mutable, and
     * a chunk's `code` is a plain malloc'd array. Nothing else in the tree
     * writes bytecode after the compiler. */
    velo_chunk_t *chunk = (velo_chunk_t *)&best_fn->chunk;
    size_t at = best_row->at;
    if (at >= chunk->count) {
        return VELO_LANG_DEBUG_BREAK_NO_LINE;
    }
    for (size_t i = 0; i < VELO_LANG_DEBUG_MAX_BREAKPOINTS; i++) {
        if (g_dbg.bps[i].used && g_dbg.bps[i].chunk == chunk &&
            g_dbg.bps[i].at == at) {
            return VELO_LANG_DEBUG_BREAK_ALREADY;
        }
    }
    size_t slot = VELO_LANG_DEBUG_MAX_BREAKPOINTS;
    for (size_t i = 0; i < VELO_LANG_DEBUG_MAX_BREAKPOINTS; i++) {
        if (!g_dbg.bps[i].used) {
            slot = i;
            break;
        }
    }
    if (slot == VELO_LANG_DEBUG_MAX_BREAKPOINTS) {
        return VELO_LANG_DEBUG_BREAK_FULL;
    }

    /* ALREADY A STEP SITE? Then this row does NOT patch. The loop above already
     * ruled out another BREAKPOINT at this site, so the only way the site can
     * hold a VELO_OP_BREAK is the step table (slice 3), whose displaced copy is
     * the true original — overwriting it here would save the BREAK itself as
     * "the original" and lose the instruction for good. The row is a real
     * breakpoint either way: patch_is_breakpoint recognises it by SITE. */
    bool already_break = chunk->code[at].op == (uint8_t)VELO_OP_BREAK;

    g_dbg.bps[slot].chunk = chunk;
    g_dbg.bps[slot].at = at;
    g_dbg.bps[slot].displaced =
        already_break ? (velo_instr_t){0} : chunk->code[at];
    g_dbg.bps[slot].path = best_row->path;
    g_dbg.bps[slot].line = best_row->line;
    g_dbg.bps[slot].col = best_row->col;
    g_dbg.bps[slot].used = true;
    g_dbg.bps[slot].patched = !already_break;
    g_dbg.nbps++;
    if (!already_break) {
        /* THE PATCH. `arg` carries the table index, so the BREAK arm finds the
         * displaced instruction with an array read rather than a search — the
         * handler runs at every hit, including the ones it decides not to stop
         * for. */
        chunk->code[at].op = (uint8_t)VELO_OP_BREAK;
        chunk->code[at].arg = (int32_t)slot;
    }

    if (out_line != NULL) {
        *out_line = best_row->line;
    }
    return VELO_LANG_DEBUG_BREAK_OK;
}

velo_lang_debug_break_t
velo_lang_debug_break_at(const char *path, uint32_t line, uint32_t *out_line)
{
    /* The armed program IS the session's, so the wrong-program refusal above
     * cannot be reached through here — which is the point of the shim rather
     * than a side effect of it (docs/debugger-repl.md §2.4). A detached
     * session has no program either, and break_set's own NULL arm answers
     * NO_SESSION for it, so there is nothing to test twice. */
    return velo_lang_debug_break_set(g_dbg.program, path, line, out_line);
}

bool
velo_lang_debug_break_clear_all(void)
{
    if (g_dbg.stopped) {
        return false;
    }
    for (size_t i = 0; i < VELO_LANG_DEBUG_MAX_BREAKPOINTS; i++) {
        if (!g_dbg.bps[i].used) {
            continue;
        }
        /* THREE OUTCOMES, not two, and the middle one is a defect a review
         * MEASURED. A row that does NOT own its write leaves the patch alone —
         * it shadows a live step site, which still needs its BREAK. A row that
         * DOES own it, while stepping is armed, hands the site to the step
         * table instead of restoring it: `step_walk_sites` skipped this site
         * precisely because a breakpoint held it, and `step_armed` is one-way,
         * so restoring here would leave the statement neither a breakpoint nor
         * a step site — and stepping would SILENTLY SKIP it for the rest of the
         * session (reproduced: a loop body cleared this way was never visited
         * again although it ran three times). That is the same swallowed-stop
         * class this file refuses elsewhere, arriving from the other
         * direction. Only when there is no step table does the row restore.
         *
         * This is the SAFE half of the un-patch problem: the guard above
         * already refuses while a task is stopped, so there is no paused task
         * whose recorded pc an adoption could strand. */
        if (g_dbg.bps[i].patched &&
            !(g_dbg.step_armed &&
              step_adopt_site(g_dbg.bps[i].chunk, g_dbg.bps[i].at,
                              g_dbg.bps[i].displaced))) {
            g_dbg.bps[i].chunk->code[g_dbg.bps[i].at] = g_dbg.bps[i].displaced;
        }
        g_dbg.bps[i].used = false;
        g_dbg.bps[i].patched = false;
        g_dbg.bps[i].chunk = NULL;
    }
    g_dbg.nbps = 0;
    return true;
}

size_t
velo_lang_debug_break_count(void)
{
    return g_dbg.nbps;
}

/* The @p index-th USED breakpoint row, in slot order — the dense enumeration
 * break_count bounds. The bps array has holes (a cleared slot leaves `used`
 * false), so a caller's index is not a slot index; this maps it. NULL out of
 * range, which is what keeps break_line/break_path total. */
static const debug_bp_t *
nth_used_bp(size_t index)
{
    size_t seen = 0;
    for (size_t i = 0; i < VELO_LANG_DEBUG_MAX_BREAKPOINTS; i++) {
        if (!g_dbg.bps[i].used) {
            continue;
        }
        if (seen == index) {
            return &g_dbg.bps[i];
        }
        seen++;
    }
    return NULL;
}

/**
 * @brief The 1-based source line of installed breakpoint @p index, or 0.
 *
 * @p index runs 0 .. @ref velo_lang_debug_break_count - 1 over the installed
 * breakpoints in slot order — the same DENSE enumeration DAP's `setBreakpoints`
 * needs to read the current set before replacing it. Total: an out-of-range
 * index answers 0, so a caller may walk a count it read a moment ago.
 */
static uint32_t
velo_lang_debug_break_line(size_t index)
{
    const debug_bp_t *bp = nth_used_bp(index);
    return bp != NULL ? bp->line : 0;
}

const char *
velo_lang_debug_break_path(size_t index, size_t *out_len)
{
    const debug_bp_t *bp = nth_used_bp(index);
    const char *path = bp != NULL ? bp->path : NULL;
    if (out_len != NULL) {
        *out_len = path != NULL ? strlen(path) : 0;
    }
    return path;
}

/*
 * THE ACTIVE SITE — the ONE breakpoint break_clear_others must not un-patch,
 * and the whole of the S2-hazard re-argument (velo/lang/vmdebug.h).
 *
 * The hazard is un-patching a site a stopped task will resume THROUGH: the task
 * tells "stop again" from "run through" by the pc it recorded (dbg_resume_at1),
 * and restoring the original there strands that record so the NEXT stop at the
 * pc is swallowed. That pc is a SINGLE site — `stop_patch` names it, committed
 * from should_stop's `patch`. It is a hazard for a breakpoint clear only when
 * that site is a breakpoint this table OWNS the write of:
 *
 * - reason != BREAKPOINT (a step or a pause): the resume site is a STEP-table
 *   patch, which break_clear_others never touches — no owning breakpoint.
 * - reason == BREAKPOINT but stop_patch >= MAX (a breakpoint SHADOWING a step
 *   site, set after the first step): it owns no bytecode write, so the resume
 *   runs through the step table's patch — again no owning breakpoint, and
 *   clearing the shadow row writes nothing.
 * - reason == BREAKPOINT and stop_patch is an owning, patched slot: THAT slot
 *   is the active site. Every other breakpoint is at a different pc the stopped
 *   task holds no resume record for, so clearing them is exactly as safe as a
 *   clear with nothing stopped.
 *
 * @return the slot to keep, or -1 when no breakpoint is the active site.
 */
static int32_t
active_owning_bp_slot(void)
{
    if (!g_dbg.stopped ||
        g_dbg.stop.reason != VELO_LANG_DEBUG_STOP_BREAKPOINT) {
        return -1;
    }
    int32_t p = g_dbg.stop_patch;
    if (p < 0 || p >= VELO_LANG_DEBUG_MAX_BREAKPOINTS) {
        return -1; /* a shadowed breakpoint: the step table owns the patch. */
    }
    if (!g_dbg.bps[p].used || !g_dbg.bps[p].patched) {
        return -1;
    }
    return p;
}

size_t
velo_lang_debug_break_clear_others(void)
{
    int32_t keep = active_owning_bp_slot();
    for (size_t i = 0; i < VELO_LANG_DEBUG_MAX_BREAKPOINTS; i++) {
        if (!g_dbg.bps[i].used) {
            continue;
        }
        /* THE ONE SITE THE HAZARD IS ABOUT: leave it exactly as it is — a used,
         * patched breakpoint the resume will consume. Every other row falls
         * through to the same three-outcome clear break_clear_all performs, and
         * is safe under a stopped task because the stopped task holds no resume
         * record at its pc (see active_owning_bp_slot). Adoption keeps the
         * BREAK patch and only re-points `arg`, so it never un-patches either.
         */
        if ((int32_t)i == keep) {
            continue;
        }
        if (g_dbg.bps[i].patched &&
            !(g_dbg.step_armed &&
              step_adopt_site(g_dbg.bps[i].chunk, g_dbg.bps[i].at,
                              g_dbg.bps[i].displaced))) {
            g_dbg.bps[i].chunk->code[g_dbg.bps[i].at] = g_dbg.bps[i].displaced;
        }
        g_dbg.bps[i].used = false;
        g_dbg.bps[i].patched = false;
        g_dbg.bps[i].chunk = NULL;
    }
    g_dbg.nbps = keep >= 0 ? 1 : 0;
    return g_dbg.nbps;
}

const velo_instr_t *
velo_lang_debug_displaced(int32_t index)
{
    if (index < 0) {
        return NULL;
    }
    if (index < VELO_LANG_DEBUG_MAX_BREAKPOINTS) {
        /* A row that does not own its write has no original to hand back —
         * and cannot be asked for one, because the site's `arg` names the step
         * table instead. Answering NULL for it keeps the invariant "the index
         * in the bytecode names the copy of what was there" total. */
        if (!g_dbg.bps[index].used || !g_dbg.bps[index].patched) {
            return NULL;
        }
        return &g_dbg.bps[index].displaced;
    }
    size_t i = (size_t)(index - VELO_LANG_DEBUG_MAX_BREAKPOINTS);
    if (i >= g_dbg.nsteps) {
        return NULL;
    }
    return &g_dbg.steps[i].displaced;
}

/* --------------------------------------------------------------------- step
 */

/*
 * IS THIS SITE A BREAKPOINT? Below the split it is a table index and the answer
 * is a lookup; at or above it the site is a STEP site, and a breakpoint may
 * still be sitting on it — a `break_set` issued after the first step of a
 * session shadows the step site rather than patching over it. Scanning the 32
 * breakpoint rows by (chunk, at) is what makes that shadowing invisible to
 * every caller: a breakpoint installed before or after a step behaves the same.
 */
static bool
patch_is_breakpoint(int32_t patch)
{
    if (patch < 0) {
        return false;
    }
    if (patch < VELO_LANG_DEBUG_MAX_BREAKPOINTS) {
        return g_dbg.bps[patch].used;
    }
    /* THE COMMON CASE IS FREE. Below runs at EVERY statement of the program
     * once stepping is armed, so the 32-row scan would be 32 pointer compares
     * per statement per loop iteration for the rest of the session. `nbps` is
     * exact — incremented in break_set, zeroed in break_clear_all — so with no
     * breakpoint set (or all of them set before the first step, which own their
     * own indices and never reach here) there is nothing to scan for. */
    if (g_dbg.nbps == 0) {
        return false;
    }
    size_t i = (size_t)(patch - VELO_LANG_DEBUG_MAX_BREAKPOINTS);
    if (i >= g_dbg.nsteps) {
        return false;
    }
    const debug_step_site_t *site = &g_dbg.steps[i];
    for (size_t b = 0; b < VELO_LANG_DEBUG_MAX_BREAKPOINTS; b++) {
        if (g_dbg.bps[b].used && g_dbg.bps[b].chunk == site->chunk &&
            g_dbg.bps[b].at == site->at) {
            return true;
        }
    }
    return false;
}

/*
 * Walk every patchable statement site of the armed program, calling @p visit
 * with each. ONE WALK FOR BOTH PASSES — counting and patching — so the two can
 * never disagree about which sites are eligible, which is the only way the
 * allocated table can be exactly the right size.
 *
 * ELIGIBLE means: a position row of a function that CAN park (the same fence
 * velo_lang_debug_break_set applies at set time — a generator or dunder body
 * could only fault), whose `at` is in range, and which is not already patched.
 * The last term is what makes a breakpoint set BEFORE the first step keep
 * ownership of its own site.
 */
static size_t
step_walk_sites(void (*visit)(velo_chunk_t *chunk, size_t at, size_t index))
{
    size_t n = 0;
    const velo_lang_program_t *program = g_dbg.program;
    for (size_t i = 0; i < program->count; i++) {
        const velo_lang_function_t *fn = &program->functions[i];
        if (fn_cannot_park(fn)) {
            continue;
        }
        /* Same cast-away-const as break_set's, for the same reason: DEC-D0-STOP
         * makes the debugger the one writer of bytecode after the compiler. */
        velo_chunk_t *chunk = (velo_chunk_t *)&fn->chunk;
        for (size_t r = 0; r < chunk->npositions; r++) {
            size_t at = chunk->positions[r].at;
            if (at >= chunk->count ||
                chunk->code[at].op == (uint8_t)VELO_OP_BREAK) {
                continue;
            }
            if (visit != NULL) {
                visit(chunk, at, n);
            }
            n++;
        }
    }
    return n;
}

static void
step_patch_site(velo_chunk_t *chunk, size_t at, size_t index)
{
    g_dbg.steps[index].chunk = chunk;
    g_dbg.steps[index].at = at;
    g_dbg.steps[index].displaced = chunk->code[at];
    chunk->code[at].op = (uint8_t)VELO_OP_BREAK;
    chunk->code[at].arg =
        (int32_t)(index + (size_t)VELO_LANG_DEBUG_MAX_BREAKPOINTS);
}

/*
 * ARM ONCE PER SESSION. A second step finds the sites already patched and does
 * nothing — which is also why un-patching between steps is not merely an
 * optimisation this skips: restoring instructions under a stopped task strands
 * the pc it recorded at the pause and swallows the next stop at that site (the
 * hazard velo_lang_debug_break_clear_all refuses for). The cost of keeping them
 * is that every statement dispatches through the BREAK arm for the rest of the
 * session; the cost of dropping them would be a missed stop.
 */
static bool
step_arm(void)
{
    if (g_dbg.step_armed) {
        return true;
    }
    if (g_dbg.program == NULL) {
        return false;
    }
    size_t n = step_walk_sites(NULL);
    if (n == 0) {
        /* A program whose every statement is already patched, or which records
         * no positions at all. Armed, with nothing to arm — a step then simply
         * never lands, and the program runs on. */
        g_dbg.step_armed = true;
        return true;
    }
    g_dbg.steps = calloc(n, sizeof(*g_dbg.steps));
    if (g_dbg.steps == NULL) {
        return false;
    }
    g_dbg.nsteps = n;
    (void)step_walk_sites(step_patch_site);
    g_dbg.step_armed = true;
    return true;
}

/*
 * TAKE OVER AN ALREADY-PATCHED SITE, keeping its VELO_OP_BREAK and re-pointing
 * only the `arg`. The one caller is velo_lang_debug_break_clear_all, whose
 * comment carries the argument; grows the table by one because a cleared
 * breakpoint is a rare, user-driven event, not a walk.
 *
 * @return false on a growth failure, which the caller answers by restoring the
 *         instruction — the pre-fix behaviour, i.e. a degraded step walk rather
 *         than a corrupted chunk.
 */
static bool
step_adopt_site(velo_chunk_t *chunk, size_t at, velo_instr_t displaced)
{
    debug_step_site_t *grown =
        realloc(g_dbg.steps, (g_dbg.nsteps + 1) * sizeof(*grown));
    if (grown == NULL) {
        return false;
    }
    g_dbg.steps = grown;
    grown[g_dbg.nsteps].chunk = chunk;
    grown[g_dbg.nsteps].at = at;
    grown[g_dbg.nsteps].displaced = displaced;
    chunk->code[at].arg =
        (int32_t)(g_dbg.nsteps + (size_t)VELO_LANG_DEBUG_MAX_BREAKPOINTS);
    g_dbg.nsteps++;
    return true;
}

static void
step_disarm(void)
{
    for (size_t i = 0; i < g_dbg.nsteps; i++) {
        g_dbg.steps[i].chunk->code[g_dbg.steps[i].at] =
            g_dbg.steps[i].displaced;
    }
    free(g_dbg.steps);
    g_dbg.steps = NULL;
    g_dbg.nsteps = 0;
    g_dbg.step_armed = false;
}

/* Does the outstanding step want to land HERE? The whole of over/out is this
 * comparison — @c base_frames is the depth the step was issued at (§3.2). */
static bool
step_wants(uint64_t task_id, int nframes)
{
    if (!g_dbg.step.active) {
        return false;
    }
    /* A PAUSE lands at the VERY NEXT statement of ANY target, no depth filter
     * and no task filter (D3-S2): should_stop already gated the hit through
     * velo_lang_debug_is_target, and a v1 session has one target, so the first
     * target to reach a statement is the debuggee. A real step, by contrast, is
     * bound to the specific task it was issued against. */
    if (g_dbg.step.is_pause) {
        return true;
    }
    if (g_dbg.step.task_id != task_id) {
        return false;
    }
    switch (g_dbg.step.kind) {
    case VELO_LANG_DEBUG_STEP_OVER:
        return nframes <= g_dbg.step.base_frames;
    case VELO_LANG_DEBUG_STEP_OUT:
        return nframes < g_dbg.step.base_frames;
    case VELO_LANG_DEBUG_STEP_INTO:
    default:
        return true;
    }
}

velo_lang_debug_step_t
velo_lang_debug_step(uint64_t task_id, velo_lang_debug_step_kind_t kind)
{
    if (!g_dbg.attached) {
        return VELO_LANG_DEBUG_STEP_NO_SESSION;
    }
    /* A step is a RESUME with a landing condition, so it needs a stopped task
     * to resume — and it must be the one the caller named, for the reason
     * velo_lang_debug_resume refuses a mismatch: a debugger that has lost track
     * of which task it is driving must not silently drive the other one. */
    if (!g_dbg.stopped || g_dbg.stop.task_id != task_id) {
        return VELO_LANG_DEBUG_STEP_NOT_STOPPED;
    }
    if (!step_arm()) {
        return VELO_LANG_DEBUG_STEP_NO_MEMORY;
    }
    g_dbg.step.active = true;
    g_dbg.step.task_id = task_id;
    g_dbg.step.base_frames = g_dbg.stop.nframes;
    g_dbg.step.kind = kind;
    g_dbg.step.is_pause = false; /* a real step, not a pause (D3-S2). */
    /* Cannot fail: the guard above is velo_lang_debug_resume's own. */
    (void)velo_lang_debug_resume(task_id);
    return VELO_LANG_DEBUG_STEP_OK;
}

/**
 * @brief Stop the running debuggee at its next statement (D3-S2, the DAP
 *        `pause`).
 *
 * THE STEP MACHINERY'S PATCH-ALL WITH NO DEPTH FILTER, ARMED FROM A RUNNING
 * STATE. @ref velo_lang_debug_step patches every statement site and resumes a
 * STOPPED task with a landing condition on its call depth; a pause patches the
 * same sites (that step's fence and cost apply unchanged — the sites stay
 * patched until detach) but there is nothing to resume, and its landing
 * condition is "the very next statement", @ref VELO_LANG_DEBUG_STEP_INTO with
 * the depth comparison dropped. The stop it produces carries reason
 * @ref VELO_LANG_DEBUG_STOP_PAUSE.
 *
 * NO TASK ID, because a v1 session controls ONE target (DEC-D0-SCOPE, and
 * DEC-D3-THREADS: a control request naming a non-target thread answers
 * `success:false` at the DAP layer). A pause stops whichever TARGET reaches a
 * statement first — the entry task by default, or the task the target set names
 * — which for a one-target session is exactly "pause the debuggee". The target
 * filter is @ref velo_lang_debug_should_stop's own, so this reuses the one copy
 * of the rule rather than taking an id it would have to re-validate.
 *
 * WHY IT IS SAFE TO ARM WHILE THE TARGET RUNS: this is called from the poll
 * hook — an ordinary task dispatch on the debuggee's own thread — so the target
 * task is suspended (ready, or parked on a sleep/await/fd), never on the C
 * stack. Patching its chunk is the same write @ref velo_lang_debug_step makes,
 * from the one difference that no task is stopped. The swallowed-stop rules are
 * honoured for free: a pause never UN-patches a site (only detach does), so no
 * paused task's recorded resume pc is ever stranded.
 *
 * @return @ref VELO_LANG_DEBUG_INTERRUPT_OK when armed; see the enum for the
 *         defined no-ops. A pause while a task is stopped, or a second pause
 *         while one is already outstanding, changes nothing and is not an
 * error. A pause overrides an outstanding STEP, dropping its depth filter —
 *         which is what "stop now" means.
 */
static velo_lang_debug_interrupt_t
velo_lang_debug_interrupt(void)
{
    if (!g_dbg.attached) {
        return VELO_LANG_DEBUG_INTERRUPT_NO_SESSION;
    }
    /* A PAUSE HAS NOTHING TO DO WHILE A TASK IS STOPPED. Unlike a step, it does
     * not resume anything — it arms a landing for a RUNNING task — so a stopped
     * session is the defined no-op (a debugger resumes or steps instead). This
     * also keeps the one-stop invariant: arming a pause here would race the
     * outstanding stop for the single stop slot. */
    if (g_dbg.stopped) {
        return VELO_LANG_DEBUG_INTERRUPT_STOPPED;
    }
    /* A PAUSE IS ALREADY OUTSTANDING: idempotent no-op. A PENDING STEP
     * (active but is_pause false) is deliberately NOT this case — the arm below
     * overrides it, dropping the step's depth filter, which is what a DAP
     * client asking to stop NOW means. */
    if (g_dbg.step.active && g_dbg.step.is_pause) {
        return VELO_LANG_DEBUG_INTERRUPT_PENDING;
    }
    /* Patch every statement site, exactly as a step does — armed once per
     * session and never un-patched until detach, so no swallowed-stop hazard.
     * The target is RUNNING (this is the poll hook, an ordinary dispatch on the
     * debuggee's thread), so it is suspended off the C stack and the patch is
     * safe. */
    if (!step_arm()) {
        return VELO_LANG_DEBUG_INTERRUPT_NO_MEMORY;
    }
    g_dbg.step.active = true;
    g_dbg.step.task_id =
        0; /* unused: a pause is target-agnostic (step_wants). */
    g_dbg.step.base_frames = 0; /* unused: is_pause drops the depth filter. */
    g_dbg.step.kind = VELO_LANG_DEBUG_STEP_INTO; /* the no-depth-filter kind. */
    g_dbg.step.is_pause = true;
    return VELO_LANG_DEBUG_INTERRUPT_OK;
}

size_t
velo_lang_debug_step_site_count(void)
{
    return g_dbg.nsteps;
}

bool
velo_lang_debug_step_pending(void)
{
    return g_dbg.step.active;
}

/* ------------------------------------------------------------------ targets
 */

bool
velo_lang_debug_targets_set(const uint64_t *ids, size_t n)
{
    if (n > VELO_LANG_DEBUG_MAX_TARGETS) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        g_dbg.targets[i] = ids[i];
    }
    g_dbg.ntargets = n;
    return true;
}

/**
 * @brief How many ids @ref velo_lang_debug_targets_set installed.
 *
 * 0 IS "THE DEFAULT", NEVER "NOTHING STOPS" — the entry task alone, as
 * @ref velo_lang_debug_targets_set documents. A caller rendering the set must
 * say so; @ref velo_lang_debug_is_target is what answers about one id without
 * having to know that rule.
 */
static size_t
velo_lang_debug_targets_count(void)
{
    return g_dbg.ntargets;
}

/**
 * @brief Installed target @p index's task id — a REGISTRY INDEX, the same
 *        number @ref velo_lang_debug_stop_t::task_id and
 *        @ref velo_debug_tasks_id report.
 *
 * @return 0 for an out-of-range @p index. Total by design, so a language
 *         binding may pass an unvalidated one; 0 is not a live task id.
 */
static uint64_t
velo_lang_debug_target_id(size_t index)
{
    if (index >= g_dbg.ntargets) {
        return 0;
    }
    return g_dbg.targets[index];
}

/* THE ONE COPY OF THE TARGET RULE, and the exported spelling IS the one
 * velo_lang_debug_should_stop consults — a second, consumer-side derivation
 * from the count and the ids would have to re-state the empty-set default and
 * the "never id 0" guard below, with nothing to make a drift fail. */
bool
velo_lang_debug_is_target(uint64_t task_id)
{
    if (g_dbg.ntargets == 0) {
        /* NEVER id 0. A registry acquire can fail (a full registry), leaving
         * entry_task_id at 0 — which is the index EVERY unregistered VM task
         * reads, so the default target would silently become "all of them". */
        if (g_dbg.entry_task_id == 0) {
            return false;
        }
        /* The default is the ENTRY task alone, never "every task": a
         * breakpoint is per-PROGRAM (the chunk is shared by every task running
         * that function), so an unfiltered stop would fire in whichever child
         * happened to reach the line first. */
        return task_id == g_dbg.entry_task_id;
    }
    for (size_t i = 0; i < g_dbg.ntargets; i++) {
        if (g_dbg.targets[i] == task_id) {
            return true;
        }
    }
    return false;
}

bool
velo_lang_debug_should_stop(int32_t patch, uint64_t task_id, bool pausable,
                            int nframes)
{
    if (!g_dbg.attached) {
        return false;
    }
    /* A BREAKPOINT'S MISSES ARE COUNTED; A STEP SITE'S ARE NOT. The tally
     * answers one question — "the breakpoint you set was reached somewhere
     * nothing could stop" — and a step patches EVERY statement of the program,
     * so counting its passes would bury that answer under thousands of hits
     * that mean nothing to a user (a single `print(p)` walks a `__str__`
     * sub-VM). The refusal itself is identical for both. */
    bool is_bp = patch_is_breakpoint(patch);
    /* THE NO-PARK REFUSAL IS TESTED BEFORE THE TARGET FILTER, and it has to
     * be: in a no-park context there is no owning task to name, so @p task_id
     * is not an answer and filtering on it would drop the hit uncounted — the
     * exact silence the counter exists to prevent. A user who set a breakpoint
     * and never saw it hit is owed the difference between "the line never ran"
     * and "it ran somewhere nothing can stop". */
    if (!pausable) {
        if (is_bp) {
            g_dbg.unpausable++;
        }
        return false;
    }
    if (!velo_lang_debug_is_target(task_id)) {
        return false;
    }
    if (g_dbg.stopped) {
        if (is_bp) {
            g_dbg.unpausable++; /* v1 stops one task; a second runs through. */
        }
        return false;
    }
    /* A bare step site stops only for the step that armed it — and only in the
     * task that step was issued against, at a depth its kind admits. Every
     * other task running the same shared chunk passes straight through. */
    if (!is_bp && !step_wants(task_id, nframes)) {
        return false;
    }
    /* WHO WINS WHEN BOTH WOULD STOP: there is one stop, and the breakpoint
     * names it. A step (or a pause) that landed on a breakpoint has arrived
     * where the user was already waiting; reporting it as anything but the
     * breakpoint would hide that. The step/pause is consumed either way, in
     * stop_record. A non-breakpoint landing is a PAUSE when the outstanding
     * request is one (D3-S2) and a STEP otherwise — `is_pause` is valid to read
     * because a landing here means step_wants matched, i.e. the request is
     * active. */
    g_dbg.pending_reason =
        is_bp ? VELO_LANG_DEBUG_STOP_BREAKPOINT
              : (g_dbg.step.is_pause ? VELO_LANG_DEBUG_STOP_PAUSE
                                     : VELO_LANG_DEBUG_STOP_STEP);
    /* THE ACTIVE SITE, carried to the record. `patch` is the BREAK site's
     * `arg`, which is exactly what the VM writes into dbg_resume_at1's site —
     * so break_clear_others can find the one site a stopped task will resume
     * through without re-deriving it from the chunk. */
    g_dbg.pending_patch = patch;
    return true;
}

/* -------------------------------------------------------------------- stops
 */

velo_future_t *
velo_lang_debug_stop_record(uint64_t task_id, const char *path, uint32_t line,
                            uint32_t col, int nframes)
{
    if (g_dbg.stopped) {
        /* UNREACHABLE through the VM, which records only after
         * @ref velo_lang_debug_should_stop has already refused a second stop —
         * and refusing here rather than overwriting is why it stays that way:
         * an overwrite would silently LEAK the previous cell and hand the
         * debugger one task's stop under another's id. The VM turns a NULL into
         * a failed park, which is loud. */
        return NULL;
    }
    velo_future_t *f = velo_future_create();
    if (f == NULL) {
        return NULL;
    }
    g_dbg.stop.task_id = task_id;
    g_dbg.stop.path = path;
    g_dbg.stop.line = line;
    g_dbg.stop.col = col;
    g_dbg.stop.nframes = nframes;
    g_dbg.stop.reason = g_dbg.pending_reason;
    g_dbg.stop_patch = g_dbg.pending_patch; /* the active site (D3-S2). */
    g_dbg.future = f;
    g_dbg.stopped = true;
    /* THE STEP OR PAUSE IS CONSUMED BY THE STOP IT PRODUCED — whether a
     * breakpoint or the request itself named that stop, because a request that
     * landed on a breakpoint has still landed and leaving it active would make
     * the next continue behave like a step nobody asked for. A PAUSE is
     * target-agnostic (task_id 0) and "stop ASAP", so ANY stop satisfies it. A
     * step is guarded on the TASK, like velo_lang_debug_stop_clear's: with a
     * widened target set another task's breakpoint stop would otherwise eat an
     * outstanding step that was issued against this one. */
    if (g_dbg.step.is_pause || g_dbg.step.task_id == task_id) {
        g_dbg.step.active = false;
    }
    return f;
}

bool
velo_lang_debug_stopped(velo_lang_debug_stop_t *out)
{
    if (!g_dbg.stopped) {
        return false;
    }
    if (out != NULL) {
        *out = g_dbg.stop;
    }
    return true;
}

bool
velo_lang_debug_resume(uint64_t task_id)
{
    if (!g_dbg.stopped || g_dbg.stop.task_id != task_id) {
        return false;
    }
    velo_future_t *f = g_dbg.future;
    g_dbg.future = NULL;
    g_dbg.stopped = false;
    /* Fulfil, THEN drop the producer reference. The awaiting task holds its
     * own, so the cell outlives this release; releasing before the fulfil would
     * be the same order the future API's own doc example warns about. */
    (void)velo_promise_fulfill(f, NULL, 0);
    velo_future_release(f);
    return true;
}

void
velo_lang_debug_stop_clear(uint64_t task_id)
{
    /* id 0 is "unregistered", not a task: every unregistered VM task unwinding
     * would otherwise clear whatever stop was outstanding (the same aliasing
     * is_target guards against). */
    if (task_id == 0 || !g_dbg.stopped || g_dbg.stop.task_id != task_id) {
        return;
    }
    /* A step outstanding against the task that is going away goes with it —
     * otherwise it would sit armed against an id the registry is free to
     * re-issue. */
    if (g_dbg.step.active && g_dbg.step.task_id == task_id) {
        g_dbg.step.active = false;
    }
    velo_future_release(g_dbg.future);
    g_dbg.future = NULL;
    g_dbg.stopped = false;
}

/* --------------------------------------------------------------- controller
 */

/*
 * THE DEBUG CONTROLLER: an ordinary task in the debuggee's own engine
 * (DEC-D0-ATTACH (a)), whose whole body is "call the debugger's poll hook and
 * yield".
 *
 * IT IS ALSO THE FIX FOR §4.3. `velo_scheduler_has_tasks` counts only the ready
 * bands, and none of the engine's idle predicates counts a task parked on an
 * UNRESOLVED future — correct in general (a task awaiting a future nobody can
 * fulfil is a deadlock, and a pairless engine exits rather than spinning), and
 * exactly wrong under a debugger, because `velo prog.velo` boots precisely such
 * a pairless single-core engine. A runnable controller keeps `has_tasks` true,
 * so the engine cannot tear down beneath a paused task. The alternative — a
 * `has_debug_session` term in all three idle predicates — would keep the engine
 * alive but leave nobody to issue the continue.
 *
 * The cost is honest and bounded: while a session is attached the engine never
 * idles. A debugger that has nothing left to do returns false from `poll` and
 * the controller retires, restoring ordinary idling for the rest of the run.
 */
static velo_task_status_t
debug_controller_run(velo_task_header_t *self)
{
    VELO_TASK_INFO(0, 1, 0, "velo-debug-controller",
                   "D0 debug session controller");
    if (self->sched_state == VELO_TASK_STATUS_INFO) {
        tl_velo_task_info = &velo__task_info;
        return VELO_TASK_STATUS_SUCCESS;
    }
    /* Whitelisting the resume states was the WRONG shape here: a yield-resume
     * arrives with whatever the scheduler last stamped, so a `default:` arm
     * would quietly retire the controller and let the engine exit under a
     * paused task. Only the two cleanup entries are special, exactly as
     * lang_vm_run_fn tests them. */
    if (self->sched_state == VELO_TASK_STATUS_TERMINATING ||
        velo_task_is_unwinding(self)) {
        goto terminate;
    }
    if (g_dbg.attached && g_dbg.hooks.poll != NULL &&
        g_dbg.hooks.poll(g_dbg.hooks.ctx)) {
        VELO_TASK_YIELD(self);
    }

terminate:
    /* Owns nothing: the session is static, the hooks are borrowed, and this
     * task carries no storage of its own. */
    return VELO_TASK_STATUS_SUCCESS;
}

void
velo_lang_debug_controller_queue(velo_scheduler_t *sched)
{
    if (!g_dbg.attached || sched == NULL || g_dbg.controller != NULL) {
        return;
    }
    /* STAMP THE DEBUGGEE'S SCHEDULER (D2 slice 5). This is the one point that
     * is handed it — velo_lang_vm_run queues the controller and the entry task
     * on the same scheduler in consecutive statements — and a task ENUMERATION
     * needs it to ask velo/debug.h's per-scheduler cursor about the right one.
     * Before this the answer is -1, which is what a pre-run prompt is owed. */
    g_dbg.debuggee_sched = (int64_t)sched->header.task_id;
    velo_task_header_t *ctl = velo_task_create('D', debug_controller_run);
    if (ctl == NULL) {
        return; /* no controller: the run proceeds undebugged rather than not
                   at all. */
    }
    g_dbg.controller = ctl;
    velo_scheduler_queue_task(sched, ctl); /* +1 ref */
}

/* ---------------------------------------------------------------- run edges
 */

void
velo_lang_debug_arm(const velo_lang_program_t *program,
                    velo_task_header_t *entry)
{
    if (!g_dbg.attached) {
        return;
    }
    /* BECOME A HOLDER OF THE DEBUGGEE'S REGISTRATION. Without this the entry
     * task is unregistered — index 0 — and every id in this slice's surface
     * would name nothing: a task-by-id command on a paused task could not find
     * it, the enumeration row could not be told from another unregistered
     * task's, and the target filter would match every one of them.
     * Holder-counted, so a `with Domain()` acquiring its own later shares this
     * index rather than minting a second. */
    g_dbg.program = program;
    int idx = velo_task_registration_acquire(entry);
    if (idx > 0) {
        g_dbg.entry_task = entry;
        g_dbg.entry_task_id = (uint64_t)idx;
        g_dbg.entry_slot = velo_task_slot_record(idx);
    }
    if (g_dbg.hooks.arm != NULL) {
        g_dbg.hooks.arm(program, g_dbg.hooks.ctx);
    }
}

void
velo_lang_debug_disarm(void)
{
    /* The stop goes first for the same reason detach orders it first: the
     * un-patch refuses while a task is stopped, and by here the engine has
     * stopped so there is nothing left to resume. */
    /* NOT latching: by here the engine has stopped and the guard in
     * velo_lang_vm_run has already been read, so the latch would only leak into
     * a later run. The unregister half still matters — this is the path a run
     * that ended with a stop outstanding takes. */
    abandon_stop(false);
    (void)velo_lang_debug_break_clear_all();
    step_disarm(); /* after the breakpoints — see velo_lang_debug_detach */
    memset(&g_dbg.step, 0, sizeof(g_dbg.step));
    if (g_dbg.controller != NULL) {
        /* Drops the creation reference, mirroring what velo_lang_vm_run does
         * for the entry task. The queue took its own, and the dispatch that
         * completed the controller has already dropped that one. */
        velo_task_destroy(g_dbg.controller);
        g_dbg.controller = NULL;
    }
    if (g_dbg.entry_task != NULL) {
        velo_task_registration_release((int)g_dbg.entry_task_id,
                                       g_dbg.entry_task);
        g_dbg.entry_task = NULL;
    }
    g_dbg.entry_task_id = 0;
    /* THE SCHEDULER IS A PER-RUN FACT, so it is cleared with the rest of them
     * rather than only at the detach. The scheduler this names is destroyed
     * moments from now, and a session SURVIVES a disarm — nothing detaches
     * between runs — so leaving it set would hand a later run's `tasks` a stale
     * id. Unreachable under DEC-D2-TOPOLOGY (a), where the controller is gone
     * by here and nothing can ask; the S6 shell arm is exactly the shape (one
     * session, several runs, a REPL the retired controller does not drive) that
     * would reach it (review). */
    g_dbg.debuggee_sched = -1;
    memset(&g_dbg.entry_slot, 0, sizeof g_dbg.entry_slot);
    g_dbg.program = NULL;
}
