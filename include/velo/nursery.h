/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file nursery.h
 * @brief Structured concurrency: spawn child tasks and block until they finish.
 *
 * A @ref velo_nursery_t lets a parent task spawn N child tasks and then
 * **block** until all of them complete — a join barrier — instead of polling
 * each child's done-flag every scheduler slice. It is a thin layer over the
 * existing task and messaging primitives: a child reports completion by
 * **sending a message** to its parent (@ref velo_subtask_complete), and the
 * parent — a messaging-tier task — joins by draining those messages and parking
 * with @c VELO_TASK_BLOCK_RECEIVE (the canonical mailbox-consumer pattern, see
 * docs/mailbox-consumer.md and docs/structured-concurrency.md).
 *
 * Ownership: @ref VELO_NURSERY_SPAWN takes ownership of the child (queues it
 * and drops the creation reference), so a child **frees itself** when it
 * returns
 * @c VELO_TASK_SUCCEED after reporting completion. The parent keeps no child
 * pointers — each child's result travels in its completion-message payload.
 *
 * Cooperative cancellation (@ref velo_nursery_cancel) terminates outstanding
 * children when the scope closes — it still joins their unwinding. **Failure
 * propagation** is built in: a child that fails — cooperatively
 * (@ref velo_subtask_fail) or by simply returning @c VELO_TASK_FAIL —
 * auto-cancels its siblings and latches @ref velo_nursery_failed, and the
 * runtime reports a child to its owner *however* it ends (via the @c report_to
 * back-link), so an uncaught failure can neither hang the join nor leak its
 * registry slot.
 */

#ifndef VELO_NURSERY_H
#define VELO_NURSERY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/macros.h" /* VELO_MUST_CHECK */
#include "velo/task.h"   /* VELO_TASK_BLOCK_RECEIVE */
#include "velo/types.h" /* velo_task_header_t, velo_scheduler_t, velo_credit_* */

/**
 * @struct velo_nursery_t
 * @brief Parent-side join state for a set of spawned child tasks.
 *
 * Embed it in the parent task's struct (or hold it on its stack frame across
 * yields). Bind it with @ref velo_nursery_init.
 *
 * @warning A LIVE nursery — one between @ref velo_nursery_init and
 *          @ref velo_nursery_fini — needs a STABLE ADDRESS and must never be
 *          copied, moved or realloc'd. It is not passive data: init
 *          links it intrusively into its owner's nursery stack (@c enclosing,
 *          and the owner's head slot), so a relocated one leaves the owner's
 *          chain pointing at where it was, and every later drain walks
 *          into freed memory. Between fini and the next init it is inert and
 *          may be moved freely. Every holder today complies (the two backends
 *          and the shell's nursery job embed one in a heap task struct that
 *          outlives the scope).
 */
typedef struct velo_nursery {
    int owner_id; /**< Parent's registry index; children send completions here.
                   */
    /** The owner header, pinned (ref held) for the nursery's lifetime so an
     *  owner whose only other reference is the ready queue's — every
     *  nursery-spawned CHILD — survives parking its join. Taken by
     *  @ref velo_nursery_init, released by @ref velo_nursery_fini. Kept as a
     *  pointer (not re-derived from owner_id) because an owner-child that
     *  reports before fini has already unregistered its id — a recycled slot
     *  must never receive this release. */
    velo_task_header_t *owner;
    int outstanding; /**< Children spawned but not yet joined. */
    /** Slots (@ref velo_task_slot_t: registry id + its generation at spawn)
     *  of **running** children — who to signal on cancellation, and (since
     *  the drain credits only what a scope lists) who this scope may be
     *  credited FOR. A completion is forgotten the moment any of the owner's
     *  scopes pops it off the shared mailbox, whether that drain credits it
     *  or hands it over here. Distinct from @c outstanding, which is
     *  "completions not yet ACCOUNTED" and so outlives it across a handover.
     *
     *  "Running" is the INTENT, not a guarantee: an id can outlive its child
     *  past a full mailbox, and the registry recycles ids — which is why the
     *  slot carries its GENERATION (the child-direction half of the
     *  delivery-generation model, types.h owner_gen): cancel/abandon act on
     *  a recorded id only while @ref velo_task_slot_is_current, so a
     *  recycled child slot — even one whose new occupant reports to this
     *  same owner — is refused structurally rather than by the report_to
     *  back-link's partial identity test.
     *  GROWN ON DEMAND, NULL until the first spawn: the first allocation takes
     * @ref VELO_CONFIG_NURSERY_INITIAL_CHILD_CAP slots and doubles beyond, so a
     * typical Domain never reallocs but that constant is not a hard
     * ceiling — the only failure left is an allocation failure. Mirrors the
     * per-scheduler registries (io_waiters / timers / future_waiters).
     *
     *  Single-owner, no lock: only the owner's thread touches a nursery. Freed
     * by @ref velo_nursery_fini, which must be paired with each
     * @ref velo_nursery_init (as every caller already does) — init does not
     * free, so re-initialising a live nursery would leak the array.
     */
    velo_task_slot_t *children;
    int child_count; /**< Live entries of @c children (0 .. child_cap). */
    int child_cap;   /**< Allocated slots of @c children (0 until the first
                          spawn); grows only through velo_nursery_reserve. */
    /** Set once any child reports (or ends in) failure; latched until @ref
     *  velo_nursery_fini. A failing child also auto-cancels its siblings (see
     *  @ref velo_nursery_drain) — all but an in-flight @c sync_call. Read
     *  it with @ref velo_nursery_failed. Never set for an @c isolate scope —
     *  see that field. */
    bool failed;
    /** The FIRST failing child's note,
     *  latched with @c failed: the first child CREDITED by the owner's settle
     * walk (children settled at one wake are credited in spawn order) and owned
     * by the nursery until
     *  @ref velo_nursery_fini. NULL when that child set none. Read it with
     *  @ref velo_nursery_fail_note. */
    char *fail_note;
    bool fail_note_weak; /**< It yields to any later child's. */
    /** Containment mode: when true, @ref velo_nursery_credit
     *  neither latches @c failed nor cancels the siblings of a faulting
     *  child — it only bumps @ref contained_faults. Default @c false
     *  (today's behaviour) after @ref velo_nursery_init; a backend that
     *  opened an isolated scope sets it right after init, through @ref
     *  velo_nursery_set_isolate — never poked directly. Read by exactly
     *  three sites: @ref velo_nursery_credit (the branch this field
     *  exists for), the VM's `DOMAIN_ENTER` handler (@c vm_scope_push in
     *  vm.c), and the native emitter's post-init setter call
     *  (codegen_async_domain.c). */
    bool isolate;
    /** Count of children this scope has credited as faulted while @c
     *  isolate is set — never latched, never cancels anything; the
     *  tooling observable for a contained scope (a future `ps`/`proc`
     *  column, #162/#98 residue). Zeroed by @ref velo_nursery_init. Read
     *  it with @ref velo_nursery_contained_faults. */
    uint32_t contained_faults;
    /** The memory budget (velo/memory_budget.h) the scope's children are
     *  charged to, a reference or NULL: the owner's current one at
     *  @ref velo_nursery_init, replaced by the scope's own through
     *  @ref velo_nursery_set_memory_budget. Released by
     *  @ref velo_nursery_fini. */
    struct velo_memory_budget *budget;
    /** The owner's budget the scope's own replaced while it is open, put back
     *  by @ref velo_nursery_fini (a reference, or NULL); meaningful only
     *  while @c budget_installed. */
    struct velo_memory_budget *budget_saved;
    /** The owner's session binding (velo/session.h) the scope's own
     *  replaced while it is open, put back by @ref velo_nursery_fini (a
     *  reference, or NULL); meaningful only while @c session_installed. */
    struct velo_session *session_saved;
    bool budget_installed;  /**< The owner runs under @c budget. */
    bool session_installed; /**< @ref velo_nursery_set_session bound one. */
    /** The SYNC-CALL child: the slot of the child the owner is
     *  suspended in a synchronous call to — the implicit spawn behind the C
     *  backend's sync-call-to-async root, recorded by
     *  @ref velo__nursery_spawn_sync_call. @c {0, 0} = none (registry id 0 is
     *  never a child). At most one is in flight: the owner parks on it at
     *  once, so a later sync call simply overwrites a finished one.
     *
     *  A sibling's fault does NOT cut a sync call in flight (DEC-FP-3's one
     *  exception, ruled 2026-10-12): @ref velo_nursery_credit's first-fault
     *  cancel spares this child, and the fault surfaces at the owner's next
     *  await of that sibling or at the block join — exactly where the VM,
     *  whose callee is frames of the caller and never a child, reports it.
     *  A Domain deadline (velo_cgdomain_expire) and a cancel of the owner
     *  itself still reach it, through @ref velo_nursery_cancel.
     *  Read only through velo_nursery_is_sync_call (nursery.c). Reset by
     *  @ref velo_nursery_init. */
    velo_task_slot_t sync_call;
    /** The scope enclosing this one on the owner's NURSERY STACK, or NULL if
     *  this is the outermost. Pushed by @ref velo_nursery_init onto the owner's
     *  head slot (@ref velo_task_nurseries_of) and unlinked by
     *  @ref velo_nursery_fini — BY POINTER, so scopes may close in any order,
     *  not only innermost-first.
     *
     *  This is what makes the drain STACK-AWARE. All of one task's scopes share
     *  one mailbox (they share one registry id — @ref velo_nursery_init reuses
     *  the owner's registration), so a drain pops completions belonging to
     *  scopes other than its own; the chain is how it finds the scope that owns
     *  a given sender. */
    struct velo_nursery *enclosing;
    /** Completions this scope owns that a SIBLING scope's drain popped off the
     *  shared mailbox — deferred here, envelope and all, until this scope's own
     *  drain credits them through its @c on_done. Grown on demand like
     *  @c children, NULL until the first deferral (so a task with one scope
     *  never allocates it). Owned: @ref velo_nursery_fini frees both the array
     *  and any envelopes still in it.
     *
     *  The mailbox is a FIFO ring with peek/pop_discard, so whoever pops an
     *  envelope OWNS it — a drain cannot leave a foreign completion in place
     *  for its rightful scope, it has to hand it over. That is this array. */
    velo_message_envelope_t **pending;
    int pending_count; /**< Envelopes held in @c pending (0 .. pending_cap). */
    int pending_cap;   /**< Allocated slots of @c pending (0 until the first
                            deferral). */
    /** THE COMPLETION CREDIT: the atomic
     *  done/failed counters every child's terminal path bumps from whatever
     *  core it ends on, plus the owner's coalesced wake hint. Allocated on
     *  the first spawn (a scope with no children costs nothing), one
     *  reference held here and dropped by @ref velo_nursery_fini; each
     *  record below holds its own, so the block outlives the scope for as
     *  long as any child can still touch it. NULL for an UNUSABLE nursery
     *  (@c owner_id <= 0): its children carry no record and never report,
     *  exactly as before. Read by the drain through @c done_seen /
     *  @c failed_seen; never written by the owner. */
    velo_credit_block_t *credit;
    /** The per-child completion records, PARALLEL to @c children (same
     *  index, same swap-remove, same capacity — @ref velo_nursery_reserve
     *  grows both). @c records[i] is the owner's reference on the record of
     *  @c children[i]; the child's terminal path writes its state through
     *  the registry-indexed side table (task_pipeline.h @c g_velo_task_credit),
     *  and the drain reads it here. NULL entries for an unusable nursery.
     *  Released by @ref velo_nursery_forget_child "forget" (credited),
     *  @ref velo_nursery_abandon (disowned) and @ref velo_nursery_fini. */
    velo_credit_record_t **records;
    /** The counter values the last drain settled against: a drain re-walks
     *  @c records only when @c credit->done / @c credit->failed have moved
     *  past these, so a wake that brought nothing new costs two loads. */
    uint32_t done_seen;
    uint32_t failed_seen;
    /** A cancel the bus REFUSED is owed: set by the signal
     *  walk when velo_task_signal to a placed child answered false (its
     *  64-slot lane was full), cleared when a later re-walk from
     *  @ref velo_nursery_drain finds no PENDING record left. The record of
     *  each unsent child remembers which (types.h @c signal_state), so a
     *  re-walk sends to those alone. Owner-thread only, like the rest. */
    bool signal_pending;
    /** The @c spare_sync_call of the cancel being retried (a first-fault
     *  cancel spares the sync-call child; a deadline / `d.cancel()` does
     *  not — the later request wins). */
    bool signal_spare_sync_call;
    /** TRANSIENT link of the NESTED-CANCEL sweep: while
     *  @ref velo_nursery_cancel descends a chain of in-flight sync calls,
     *  each callee's innermost scope points here at the level above it, so
     *  the sweep can signal the levels back innermost-first without
     *  recursion. Written and read inside one cancel call, on the owner's
     *  thread (a sync-call child is never placed); meaningless outside it.
     *  NULL after @ref velo_nursery_init. */
    struct velo_nursery *sweep_parent;
} velo_nursery_t;

/** Callback invoked by @ref velo_nursery_drain for each child completion.
 * @p ok is false for a child that failed; @p payload / @p size are the result
 * the child reported cooperatively (@ref velo_subtask_complete /
 * @ref velo_subtask_fail), and empty for a runtime-synthesised terminal
 * report (a child that simply returned @c VELO_TASK_SUCCEED / @c FAIL).
 *
 * ORDER: cooperative completions arrive in mailbox (delivery) order, as they
 * always have. Terminal reports are credited from the nursery's completion
 * records in TRACKING order — the order of @c children[] at
 * the drain, not the order the children ended in. Both language backends
 * pass a NULL callback (results ride futures), so nothing in the tree reads
 * the terminal order; a C caller that needs it carries a payload. */
typedef void (*velo_nursery_on_done_t)(void *ctx, bool ok, const void *payload,
                                       size_t size);

/**
 * @brief Bind a nursery to its owning parent task.
 *
 * The @p owner must be a messaging-tier task (it receives completions) — and
 * this is now ENFORCED rather than merely stated: a light owner is rejected
 * with a warning and an unusable nursery (@c owner_id <= 0), because its join
 * would park on a mailbox it does not have and nothing could ever wake it.
 * Checked here, at the point the contract lives, so a hand-rolled drain+park
 * loop is covered too.
 *
 * ACQUIRES a hold on the owner's registration (@ref
 * velo_task_registration_acquire), registering it if it is not registered yet
 * and otherwise reusing the same index, so children can address it. Refcounted
 * because one task may hold SEVERAL nurseries at once: an inner scope closing
 * must not unregister the owner an outer scope's children still address.
 *
 * PUSHES the nursery onto the owner's NURSERY STACK (@ref
 * velo_task_nurseries_of), making it the innermost scope, which is what lets
 * @ref velo_nursery_drain tell this scope's completions from a sibling's. An
 * unusable nursery (@c owner_id <= 0) is NOT pushed. It can still HAVE children
 * — @ref velo__nursery_spawn queues and counts them regardless — but they carry
 * @c report_to = 0 and never send, so there is nothing to demux for it.
 *
 * @warning Init does NOT free — it resets the child-tracking array to empty.
 *          So it must be reached either on a zeroed nursery or on one a
 *          @ref velo_nursery_fini has already released; re-initialising a LIVE
 *          nursery strands its array and leaks the owner pin (init takes a
 *          reference on @p owner that only fini releases — a missed fini now
 *          leaks the owner task, not just the array). This matters wherever
 *          one task opens more than one scope (a second `with Domain()` block
 *          re-inits the same nursery), and it is why both language backends
 *          fini at their join rather than only at teardown.
 *          Init does UNLINK a still-linked nursery from the owner's stack
 *          before pushing it, so the double init cannot splice a scope in
 *          front of itself and hang the demux walk on a self-cycle — but that
 *          is a guard against a known-real mistake, not a licence: everything
 *          above still leaks.
 *
 * @param nursery Nursery to initialise. No-op if NULL.
 * @param owner   The parent task that will join. No-op if NULL.
 */
void velo_nursery_init(velo_nursery_t *nursery, velo_task_header_t *owner);

/**
 * @brief Release a nursery: unlink it from the owner's nursery stack, free its
 *        child-tracking array and any deferred completions, RELEASE one hold on
 *        its owner's registration, and release the owner pin.
 *
 * Symmetric counterpart to @ref velo_nursery_init (which ACQUIRES a hold on the
 * owner's registration and takes a reference on it). The registration is
 * refcounted (@ref velo_task_registration_acquire, backlog #62), so this clears
 * the owner's registry slot only when it is the LAST hold: a task that has
 * another scope still open keeps its children addressable. Call it when the
 * parent task is torn down so the slot is eventually reclaimed, and **after
 * each scope**, since this is the array's only free point (see the @c \@warning
 * on init).
 *
 * A task that never runs its `terminate:` at all — parked or queued when its
 * scheduler is torn down — cannot meet the contract above itself, and for a
 * long time nothing met it FOR the task: its slot, its child array and the
 * whole task (the pin never dropped) lived until process exit, the #60/#64
 * join-pin residue. That release path now exists:
 * @ref velo_nursery_teardown_scopes, called by every teardown site that
 * decides nothing can ever run the task again, abandons and finis each scope
 * on the owner's nursery stack.
 *
 * @warning Fini releases init's reference on the owner, which **may free it**:
 *          the caller must itself hold a reference across this call. Every
 *          in-`run_fn` site is covered by the scheduler's pop reference (held
 *          for the whole `run_fn`); an off-thread caller must hold its own
 *          (e.g. the creation reference). And the converse: an exit path that
 *          skips fini now leaks the **whole owner task** — the pin keeps its
 *          refcount above zero forever — not just the child array. A nursery
 *          owner's `terminate:` label must reach fini (after cancelling and
 *          joining, or abandoning, its outstanding children).
 *
 * Leaves the nursery zeroed and reusable, so a later init is safe. NULL-safe
 * and idempotent: finishing an already-released or never-used nursery frees
 * nothing, releases no hold, and releases no reference. A hand-built nursery
 * that never went through init (owner unset, @c owner_id filled in by hand)
 * acquired nothing, so it releases nothing and stays responsible for its own
 * id.
 *
 * @param nursery Nursery to release. No-op if NULL.
 */
void velo_nursery_fini(velo_nursery_t *nursery);

/**
 * @brief The id a child sends its completion message to (the owner's registry
 *        index). Store this in each child before spawning and pass it to
 *        @ref velo_subtask_complete.
 */
int velo_nursery_owner_id(const velo_nursery_t *nursery);

/**
 * @brief Internal raw spawn — use @ref VELO_NURSERY_SPAWN instead.
 *
 * Spawn @p child under the nursery: queue it on the current scheduler and count
 * it toward the join. Registers the child (so it can be addressed for
 * cancellation), records its id, and takes ownership (drops the creation
 * reference) so the child frees itself on @c VELO_TASK_SUCCEED. The child must
 * be a heap task initialised with @ref velo_task_header_init, with its parent
 * id set to @ref velo_nursery_owner_id beforehand. Call from the parent's
 * @c run_fn.
 *
 * Ownership is taken **unconditionally**: if the spawn is rejected — the
 * child-tracking array could not be grown, the task registry is full, or the
 * caller is not on a scheduler thread — the child is **dropped (freed)**, so
 * the caller never has to clean up after a failed spawn. There is no limit on
 * concurrent children to be rejected BY; the array grows (see
 * @ref velo_nursery_reserve).
 *
 * This is the unchecked primitive; tasks spawn through @ref VELO_NURSERY_SPAWN,
 * which first verifies the child is a declared spawn target (see
 * @ref velo_task_spawn_declared).
 *
 * @param nursery Owning nursery. No-op if NULL.
 * @param child   Heap-allocated child task. No-op if NULL.
 * @return @c true if the child was admitted and queued; @c false if it was
 *         rejected and freed (the child array could not grow, no scheduler,
 *         registry full, or a NULL argument).
 *
 * @note CHECK THE RESULT — @ref VELO_MUST_CHECK makes the compiler insist.
 *       A rejected child is freed here, so there is nothing to free; but there
 *       is also no child, and a caller that assumes otherwise waits for a
 *       result that never comes. Pushing a result future for a rejected child
 *       corrupts the heap, so both language backends check this return. A
 *       rejection comes from the registry or scheduler limits.
 */
VELO_MUST_CHECK bool velo__nursery_spawn(velo_nursery_t *nursery,
                                         velo_task_header_t *child);

/**
 * @brief @ref velo__nursery_spawn with the child PLACED on @p sched instead
 *        of the current scheduler (the placement entry
 *        `parallel for` children take).
 *
 * Everything @ref velo__nursery_spawn promises holds; the one difference is
 * the child's home: it is stamped with @p sched's id and queued READY on
 * @p sched's ready queue (under that scheduler's queue lock — the publish
 * edge for every field written here), from which it never migrates (a READY
 * task is not stealable). Its completion is credited to this nursery through
 * the counters whatever core it ends on, and the owner is woken through the
 * home's hint stack and @ref velo_scheduler_wake — so a burst of completions
 * larger than a bus lane (64) is accounted exactly
 * (tests/integration/test_nursery_cross_core.c pins 3000 over 8 cores). A
 * cancellation still reaches it through @ref velo_task_signal's bus path,
 * whose lane CAN fill.
 *
 * @p sched must be a live, registered scheduler (@c g_velo_schedulers names
 * it); the caller must still be on a scheduler thread (the owner's home). NULL
 * @p sched means "the current scheduler", i.e. @ref velo__nursery_spawn.
 */
VELO_MUST_CHECK bool velo__nursery_spawn_on(velo_nursery_t *nursery,
                                            velo_task_header_t *child,
                                            velo_scheduler_t *sched);

/**
 * @brief @ref velo__nursery_spawn for the implicit child of a SYNC CALL:
 *       spawn @p child exactly as it does, then record it as
 *        the nursery's @c sync_call, which a sibling's fault does not cancel.
 *
 * Used by the C backend's sync-call-to-async root only (a plain `f(...)` of
 * a parking callee is natively a spawn + await; the VM runs the callee as
 * frames of the caller, so it never calls this). Every other cancel —
 * @ref velo_nursery_cancel from a Domain deadline or the owner's own
 * unwinding — still signals the child.
 *
 * ORDER (docs/lang/execution-order.md D2): the child
 * runs as the VM's inline frames would. It takes the owner's band (the
 * callee's own `@priority` names its spawned instances only), and it is
 * queued at the HEAD of that band (@ref velo_scheduler_queue_task_front),
 * ahead of siblings spawned earlier and still queued (a DEFERRED owner's
 * child is queued at the head of BACKGROUND and takes DEFERRED at its first
 * dispatch, so the gate never holds a callee's start: types.h
 * @c velo_credit_record_t::gate_pass); a TERMINATE signal
 * re-queues it there, so its cancel chain precedes a sibling's signalled by the
 * same sweep; and its terminal credit wakes the owner there, so the caller's
 * next statement follows the callee's end. The child's completion record
 * carries the mark (types.h @c velo_credit_record_t::sync_call). Always on the
 * spawner's own scheduler: a sync call is never placed (placement.h answers
 * PINNED).
 *
 * @return Whatever @ref velo__nursery_spawn returns; on @c false nothing is
 *         recorded (the child was rejected and freed).
 */
VELO_MUST_CHECK bool velo__nursery_spawn_sync_call(velo_nursery_t *nursery,
                                                   velo_task_header_t *child);

/**
 * @brief Ensure @p nursery has room to track one more child, growing if needed.
 *
 * @ref velo__nursery_spawn calls this itself, so a caller never has to — except
 * to PRE-FLIGHT, which is why it is public. Spawn takes ownership of the child
 * and FREES a rejected one, so a caller that learns of the refusal only from
 * spawn's return has already built, and lost, everything it prepared for that
 * child. Reserving first turns "build it, then find out" into "find out, then
 * build it". Both language backends do exactly that.
 *
 * Idempotent, and cheap when there is already room (one comparison, no
 * allocator call).
 *
 * @param nursery Nursery to reserve in. @c false if NULL.
 * @return @c true if one more child can be tracked; @c false only on an
 *         allocation failure.
 */
VELO_MUST_CHECK bool velo_nursery_reserve(velo_nursery_t *nursery);

/**
 * @brief Checked spawn backing @ref VELO_NURSERY_SPAWN — verifies @p child is a
 *        declared spawn target of @p info, then delegates to
 *        @ref velo__nursery_spawn.
 *
 * If @p child's @c run_fn is not in @p info's spawn manifest it logs a warning
 * (and asserts in debug builds); ownership and queueing are otherwise identical
 * to @ref velo__nursery_spawn. Prefer the @ref VELO_NURSERY_SPAWN macro, which
 * supplies @p info from the calling task's @ref VELO_TASK_INFO record.
 *
 * @param info    The spawning task's self-description (its @c spawns manifest).
 * @param nursery Owning nursery. No-op if NULL.
 * @param child   Heap-allocated child task. No-op if NULL.
 * @return Whatever @ref velo__nursery_spawn returns — see its @c \@note: check
 *         it. A manifest violation does not by itself reject the child (it
 *         warns and asserts, then spawns as usual).
 */
VELO_MUST_CHECK bool velo__nursery_spawn_checked(const velo_task_info_t *info,
                                                 velo_nursery_t *nursery,
                                                 velo_task_header_t *child);

/**
 * @brief Spawn @p child under @p nursery, enforcing the spawn manifest.
 *
 * The sanctioned way for a task to spawn: verifies @p child's @c run_fn is a
 * spawn target the task declared in its @ref VELO_TASK_INFO (via
 * @ref velo_task_spawn_declared) before delegating to @ref velo__nursery_spawn.
 * The target may be chosen dynamically among the declared kinds. Expands to use
 * the in-scope @c velo__task_info, so the enclosing @c run_fn must declare one
 * (with a @c .spawns manifest). Pairs with @ref VELO_NURSERY_JOIN.
 *
 * @param nursery Owning @ref velo_nursery_t.
 * @param child   Heap-allocated child task header.
 * @return @c true if the child was admitted and queued, @c false if it was
 *         rejected and freed — an expression, so it can be tested directly.
 */
#define VELO_NURSERY_SPAWN(nursery, child)                                     \
    velo__nursery_spawn_checked(&velo__task_info, (nursery), (child))

/**
 * @brief Drain the owner's mailbox, accounting completed children.
 *
 * Follows the mailbox-consumer contract: for every envelope, copy the payload
 * out (via @p on_done) when it is a completion, advance, and free the envelope.
 * Each completion — a cooperative envelope (success
 * @ref VELO_TASK_DONE_MSG_TYPE or failure @ref VELO_TASK_FAIL_MSG_TYPE) or a
 * settled credit record — decrements @c outstanding. **Failure
 * propagation:** the first failed child latches @c failed (see
 * @ref velo_nursery_failed) and **cancels the remaining siblings**
 * (@ref velo_nursery_cancel) — a failure aborts the scope, and the join still
 * completes once the cancelled siblings unwind. Call from the owner's @c run_fn
 * before parking; if it returns > 0, park with @c VELO_TASK_BLOCK_RECEIVE
 * (or use @ref VELO_NURSERY_JOIN).
 *
 * **TWO CARRIERS, ONE ACCOUNTING**. Only a COOPERATIVE
 * report (@ref velo_subtask_complete / @ref velo_subtask_fail) is an envelope
 * in the mailbox. A child that simply ends — SUCCEED, FAIL, an illegal
 * status, a cancelled child reaching its terminate — is credited through the
 * nursery's completion counters (@c credit, @c records): its terminal path
 * moves its record and bumps the counter from whatever core it ran on, and
 * the owner is woken from its park without any envelope (locally, a direct
 * wake; remotely, a hint on the home's stack plus @ref velo_scheduler_wake).
 * After the mailbox walk this drain settles against the counters: every
 * record whose state moved is credited exactly as an envelope would have
 * been — @p on_done with an empty payload, @c outstanding decremented, the
 * child forgotten, a failure latched and propagated. The counters cannot be
 * refused the way a full cross-core bus lane refused a report (the
 * join-hang of docs/multicore-runtime-design.md §2.4), so a completion is
 * never lost; and the same path serves the single-scheduler case.
 *
 * **STACK-AWARE.** One task may hold several live nurseries (nested
 * `with Domain()` scopes), and they share ONE mailbox — @ref velo_nursery_init
 * reuses the owner's registration, so every child of every scope reports to the
 * same id. So this does not credit itself with every completion it pops: it
 * resolves each envelope's @c sender_task_id against the @c children slots of
 * every scope on the owner's nursery stack, credits its own, and DEFERS a
 * sibling's into that sibling's @c pending queue (see @ref
 * velo_nursery_t::pending), where the sibling's own drain picks it up —
 * payload, @c outstanding, failure latch and all.
 *
 * A completion NO live scope tracks is DROPPED — unconditionally, single-scope
 * owners included. **A scope credits only what its @c children lists**, which
 * makes that array load-bearing for ACCOUNTING and not just for cancellation:
 * anything that bumps @c outstanding without listing the child will now hang
 * rather than be credited. (Every spawn path lists it; the fields are public,
 * so a hand-built nursery must too.)
 *
 * Crediting it to whichever scope happens to be draining would be a defect,
 * not an untidiness — the shape that reaches it is giving a
 * scope up with @ref velo_nursery_cancel + @ref velo_nursery_fini while a child
 * still runs, which does NOT disown it (@ref velo_nursery_abandon is the call
 * that clears back-links), so its terminal report lands after its scope has
 * gone and satisfies some LIVE scope's join with a stranger's payload, closing
 * it early and stranding its own child. Safe to drop instead because a tracked
 * child is the only thing that can address a completion here: both report paths
 * stamp the sender as the child's registry index, which is exactly what
 * @ref velo__nursery_spawn recorded.
 *
 * The drop logs at @c VELO_DEBUG — the give-up shape is legitimate and would
 * otherwise be noisy — but it is also the one arm whose misfire is an unbounded
 * hang, so it is the first log to enable when a join will not close.
 *
 * Deferring rather than skipping is forced by the mailbox being a FIFO ring
 * with peek/pop_discard: whoever pops an envelope owns it. And crediting the
 * sibling's COUNTER eagerly would be wrong for the same reason the payload
 * cannot be dropped — its @c on_done belongs to its own join, which has not run
 * yet.
 *
 * @warning The owner's mailbox must be **nursery-dedicated**: this drains and
 *          frees every envelope but only counts DONE/FAIL completions, so any
 *          other protocol multiplexed onto the same task's mailbox is silently
 *          discarded (a debug log flags the unexpected type).
 *
 * @param nursery Owning nursery. Returns 0 if NULL.
 * @param owner   The parent task whose mailbox to drain.
 * @param on_done Per-completion callback (may be NULL to discard results).
 * @param ctx     Opaque context forwarded to @p on_done.
 * @return Remaining outstanding children (0 once all have completed).
 */
int velo_nursery_drain(velo_nursery_t *nursery, velo_task_header_t *owner,
                       velo_nursery_on_done_t on_done, void *ctx);

/**
 * @brief True if any child of @p nursery reported (or ended in) failure.
 *
 * Latched by @ref velo_nursery_drain and stable until @ref velo_nursery_fini.
 * Read it after the join (@ref VELO_NURSERY_JOIN returns) to react to a failed
 * scope. NULL-safe (returns false).
 */
bool velo_nursery_failed(const velo_nursery_t *nursery);

/**
 * @brief The note the FIRST failing child of @p nursery attached to its
 *        completion, or NULL.
 *
 * "First" is arrival order of the terminal credits (the same order that
 * latches @ref velo_nursery_failed). Borrowed: valid until @ref
 * velo_nursery_fini, so copy it out before closing the scope. NULL-safe, and
 * NULL for an @c isolate scope (it latches nothing) or a failed child that set
 * no note.
 */
const char *velo_nursery_fail_note(const velo_nursery_t *nursery);

/**
 * @brief Turn containment mode on or off for @p nursery.
 *
 * The ONE writer of @ref velo_nursery_t::isolate — a backend that opened an
 * isolated `with Domain(isolate=True)` scope calls this right after @ref
 * velo_nursery_init, so no backend pokes the field directly. Once set, a
 * faulting child @ref velo_nursery_credit "credits" is counted in @ref
 * velo_nursery_contained_faults instead of latching @ref velo_nursery_failed
 * and cancelling its siblings. Cheap to call again later (e.g. to turn it
 * back off) — it is a plain field write, no allocation, no side effect on
 * already-credited children.
 *
 * @param nursery Nursery to configure. No-op if NULL.
 * @param isolate The new containment mode.
 */
void velo_nursery_set_isolate(velo_nursery_t *nursery, bool isolate);

/**
 * @brief Gives the scope a memory budget of @p limit bytes, inside the one it
 *        was opened under (a `with Domain(memory=...)`).
 *
 * Called right after @ref velo_nursery_init by both backends. From here until
 * @ref velo_nursery_fini the owner's own counted storage and every child
 * spawned into the scope are charged to it; fini gives the owner back the
 * budget it had, on every edge that closes the scope. @p limit <= 0 (an
 * unbounded `memory=0`) is a no-op, and so is a second call on a scope with
 * an owner (a backend calls it once per open).
 *
 * @return false on OOM, the scope unchanged.
 */
bool velo_nursery_set_memory_budget(velo_nursery_t *nursery, int64_t limit);

/**
 * @brief Binds @p session (velo/session.h) to the scope's owner for the
 * scope's length, and so to every child spawned inside it, which copies the
 * owner's binding (`with Domain(session=s)`, docs/os-api-design.md 7.1).
 * @ref velo_nursery_fini puts back the binding it replaced, on every edge
 * that closes the scope. A second call on one scope, and a call on a scope
 * whose owner could not be registered (an unusable nursery), are no-ops.
 * @return false on OOM, the binding unchanged.
 */
bool velo_nursery_set_session(velo_nursery_t *nursery,
                              struct velo_session *session);

/**
 * @brief Count of children @p nursery has credited as faulted while in
 *        containment mode.
 *
 * Only ever incremented by @ref velo_nursery_credit, only while @ref
 * velo_nursery_set_isolate has turned @c isolate on. Zero for a scope that
 * was never isolated, or one that was isolated but saw no faulting child.
 * NULL-safe (returns 0).
 */
uint32_t velo_nursery_contained_faults(const velo_nursery_t *nursery);

/**
 * @brief Join barrier: drain completions, then block until no children remain.
 *
 * The canonical join, wrapping the drain + conditional-park contract of
 * @ref velo_nursery_drain so callers cannot get it wrong (drain *before*
 * parking; park *only* while children are outstanding). It drains @p owner's
 * mailbox through @p on_done and, if any children are still outstanding, parks
 * with @c VELO_TASK_BLOCK_RECEIVE — which **returns from the @c run_fn**,
 * exactly like the other @c VELO_TASK_* suspension macros. Once every child has
 * reported, it falls through and execution continues past it with all children
 * joined.
 *
 * Usage rules (same as any suspension macro):
 * - Use it **only directly in a nursery owner's @c run_fn**, at a phase label
 * the coroutine re-enters: the owner must route a @c BLOCKED_RECEIVE wake back
 * to this label (set @c user_state to the join phase before reaching it), so
 * each completion re-runs the join until @c outstanding hits 0.
 * - For a join that must interleave other work between the drain and the park
 *   (e.g. deciding to @ref velo_nursery_cancel based on partial results), write
 *   the @c velo_nursery_drain + @c VELO_TASK_BLOCK_RECEIVE loop by hand
 * instead.
 *
 * @param nursery Owning nursery (an lvalue pointer; evaluated more than once).
 * @param self    The owner task header.
 * @param on_done Per-completion callback (may be NULL to discard results).
 * @param ctx     Opaque context forwarded to @p on_done.
 */
#define VELO_NURSERY_JOIN(nursery, self, on_done, ctx)                         \
    do {                                                                       \
        velo_nursery_drain((nursery), (self), (on_done), (ctx));               \
        if ((nursery)->outstanding > 0) {                                      \
            VELO_TASK_BLOCK_RECEIVE(self);                                     \
        }                                                                      \
    } while (0)

/**
 * @brief Request cooperative termination of every spawned child.
 *
 * Signals each outstanding child @ref VELO_TASK_SIGNAL_TERMINATE; they are
 * routed to their @c terminate: label, where they should report a (cancelled)
 * completion via @ref velo_subtask_complete and succeed. Already-completed
 * children are not tracked, so they are never signalled. Cancellation still
 * **joins**: after calling this, keep running the @ref velo_nursery_drain +
 * @c VELO_TASK_BLOCK_RECEIVE loop until @c outstanding reaches 0. Call from the
 * owner's @c run_fn.
 *
 * A PLACED child is signalled through its home core's bus lane,
 * which can be full; such a signal is not lost — it is remembered on the
 * child's record and re-sent by the next @ref velo_nursery_drain (the join
 * loop above IS that retry), until it lands. The retry is WAKE-DRIVEN: the
 * children whose signals did land end and credit, and that credit is the
 * wake. One corner is named, not closed: if EVERY signal of a walk is
 * refused (the lane already full of other traffic — a sibling scope on this
 * core cancelling more than a lane's worth onto the same target), nothing
 * wakes this owner until one of its children ends on its own, and the join
 * waits that long (a bounded park would close it; DEC-447-S2-6). No MUTABLE
 * header field of a child is read or written from here (velo_task_signal
 * reads its immutable task_id to route): the identity is the registry
 * generation plus this scope's record slot — with ONE exception, below.
 *
 * NESTED SCOPES FIRST (docs/lang/README.md "A cancelled task
 * runs its cleanup", rule 1: every open Domain's children are signalled
 * innermost Domain first, through the sync-call chain). A child of the C
 * backend's SYNC CALL (@ref velo__nursery_spawn_sync_call) is the caller's
 * inline frames on the VM, so the scopes IT has open are inner to this one:
 * before signalling this scope's children, the cancel walks down the chain
 * of in-flight sync calls (each callee's nursery stack, read through
 * @ref velo_task_nurseries_of — the exception: the never-placed child
 * shares this thread, so its stack head is read here) and signals the
 * deepest level's scopes first, then each level outward, then this one.
 * The callee's own terminate path later cancels the same scopes again; a
 * signal already SENT is not resent. A first-fault cancel, which spares the
 * sync call, does not descend.
 *
 * @param nursery Owning nursery. No-op if NULL.
 */
void velo_nursery_cancel(velo_nursery_t *nursery);

/**
 * @brief @ref velo_nursery_cancel for a DEADLINE: the same walk, and each
 *        child it signals carries @c VELO_ERROR_DEADLINE as the reason
 *        (@ref velo_task_cancel_code), so its terminal path can fail its result
 *        future with that code rather than break it.
 *
 * A child an earlier cancel already signalled, SENT or PENDING (a `d.cancel()`
 * or a sibling's fault got there first), keeps its plain reason, and a
 * sync-call child gets none: its caller faults at the call. Call from the
 * owner's @c run_fn, as the cancel.
 *
 * @param nursery Owning nursery. No-op if NULL.
 */
void velo_nursery_expire(velo_nursery_t *nursery);

/**
 * @brief Disown every still-outstanding child, for an owner that is giving up
 *        waiting for them.
 *
 * Moves each outstanding child's completion record to ABANDONED (so its
 * terminal credits no counter, wakes nobody and composes no report — the CAS
 * the child's own ending races for, from any core), drops this scope's
 * reference on the record (the NULLed slot is what @ref velo_nursery_cancel
 * reads as "not ours"), then forgets them. The child's own header is
 * NOT written (clearing its @c report_to back-link here would write a word
 * a placed child writes on its core); the child
 * clears its own back-link at its terminal, on its thread. Call this before
 * @ref velo_nursery_fini on any path that abandons the join — today, a
 * cleanup whose shutdown deadline expired (see
 * velo_engine_set_shutdown_deadline_ms).
 *
 * WHY STILL DISOWN, NOW THAT DELIVERY IS GENERATION-CHECKED. The registry's
 * generation counter (@c g_velo_task_registry_gens + the header's @c owner_gen)
 * is what STRUCTURALLY prevents the historical corruption here: a completion
 * aimed at a recycled owner slot is refused at delivery
 * (velo_task_notify_owner), rather than decrementing a stranger's
 * @c outstanding and joining it early. Disowning is kept as the intent-honest
 * fast path — a child this owner has given up on takes the record arm of its
 * terminal outright (an ABANDONED record settles to nobody) instead of
 * composing a report the check would only throw away — and the released
 * record slot is what lets @ref velo_nursery_cancel's disown filter
 * distinguish an abandoned child (never signal) from a still-owned one.
 *
 * The children are NOT cancelled here (@ref velo_nursery_cancel does that, and
 * the give-up edge has already tried); they are merely disowned, and run to
 * completion unobserved.
 *
 * @param nursery The abandoning owner's nursery. NULL-safe.
 */
void velo_nursery_abandon(velo_nursery_t *nursery);

/**
 * @brief Release every nursery scope of a task that NOTHING CAN EVER RUN
 *        AGAIN: abandon each scope's children, then fini it — dropping the
 *        JOIN PIN each scope holds on the owner.
 *
 * This is the release path for the join-pin cycle (backlog #60/#64 residue,
 * now closed): an owner parked on its own join is kept alive by its own
 * nursery's pin, and only the owner's `terminate:` ever reached
 * @ref velo_nursery_fini — so a task that will never run again (its home
 * scheduler is being torn down) pinned itself forever. The scheduler CAN cut
 * that cycle since the nursery stack moved onto the messaging task header:
 * @ref velo_task_nurseries_of hands teardown the whole stack, and every
 * nursery on it is owned by @p owner by construction (init pushes onto its
 * own owner's head only).
 *
 * ABANDON BEFORE FINI, per scope: fini releases this scope's hold on the
 * owner's registration, and a still-live child on ANOTHER scheduler would
 * otherwise aim its completion at the freed slot — refused by the delivery
 * generation check, but disowning first is the intent-honest ordering (see
 * @ref velo_nursery_abandon). Children are NOT cancelled — the
 * caller is teardown, where signalling would queue work onto a system that is
 * going away; a survivor on a live scheduler runs to completion unobserved,
 * exactly as the give-up edge leaves it.
 *
 * @warning May FREE @p owner: dropping the last pin can be the last reference
 *          (that is the point). The function holds a transient reference
 *          across the walk — the stack head lives INSIDE the owner — and its
 *          final release is its last touch, but the CALLER must not touch
 *          @p owner afterwards unless it holds its own reference.
 *
 * Call sites are the "nothing can run it again" set, and they must stay in
 * step the way the three park finalizers do: velo_scheduler_io_fini /
 * _timer_fini / _future_fini, the ready-band drain in velo_scheduler_destroy,
 * and its mailbox-park sweep. A task's own cleanup is NOT on the list —
 * `terminate:` still owns its join and its fini.
 *
 * The park registries calling upward into nursery inverts the natural layer
 * direction (nursery is built on them), and that is PERMANENT by the nature
 * of the pin, not an interim shape: the one-teardown-path work (the
 * must-check velo_ref_dec + velo_task_release) folded the RESOURCE releases
 * into velo_task_free, but the scope cut cannot join them there — a pinned
 * owner's refcount never reaches zero until its pins drop, so the cut must
 * run at the sites, before the final release, or never.
 *
 * No-op for a light task (no nursery stack) or a task with no open scope.
 *
 * @param owner The task whose scopes are being torn down. NULL-safe.
 */
void velo_nursery_teardown_scopes(velo_task_header_t *owner);

/**
 * @brief A child reports completion to its parent, carrying @p data as its
 *        result. Call this before @c VELO_TASK_SUCCEED in a child's @c run_fn —
 *        including in its @c terminate: path when cancelled.
 *
 * Also **unregisters the child** from the task registry (and clears its
 * @c report_to so the scheduler's terminal path does not report it again), so
 * its slot is reclaimed before it self-frees and a racing cancel finds it
 * already gone.
 *
 * Explicit reporting is **optional**: a child that simply returns
 * @c VELO_TASK_SUCCEED / @c FAIL without calling this is still accounted by the
 * runtime (the scheduler reports its terminal status to the owner). Call this
 * only when you want to carry a result @p payload back.
 *
 * @warning When you *do* call it, the return value is **join-critical**: it is
 * false only when the parent's mailbox is momentarily full, and dropping it
 * (succeeding without a delivered completion) leaves @c outstanding stuck. On
 * false, retry on a yield:
 *          @code
 *            if (!velo_subtask_complete(self, parent_id, &r, sizeof r))
 *                VELO_TASK_YIELD(self);
 *          @endcode
 *
 * @param self      The child task header.
 * @param parent_id The owner id from @ref velo_nursery_owner_id — the nursery
 *                  that SPAWNED @p self. When @p parent_id is the spawning
 *                  nursery (it matches the child's @c report_to back-link) and
 *                  that registration has since been RECYCLED, the completion is
 *                  undeliverable forever: nothing is sent, the child is
 *                  unregistered, and true ("settled") is returned — a
 *                  generation check (@c owner_gen, see types.h), so a stale
 *                  report can never credit a stranger's join.
 * @param data      Pointer to the result payload (<= VELO_CONFIG_PAYLOAD_MAX).
 * @param size      Payload byte count.
 * @return true if the completion was delivered (or is settled forever, per
 *         @p parent_id above); false if the mailbox was full — retry then.
 */
bool velo_subtask_complete(velo_task_header_t *self, int parent_id,
                           const void *data, size_t size);

/**
 * @brief A child reports **failure** to its parent, carrying @p data as an
 *        optional error payload. The failed child latches the nursery's @c
 * failed flag and cancels its siblings (see @ref velo_nursery_drain).
 *
 * The cooperative counterpart of @ref velo_subtask_complete for the failure
 * path — use it when you want to attach an error payload. A child that just
 * returns @c VELO_TASK_FAIL is reported as failed by the runtime anyway (with
 * no payload). Same registry/`report_to` cleanup and the same join-critical
 * return contract as @ref velo_subtask_complete.
 *
 * @param self      The child task header.
 * @param parent_id The owner id from @ref velo_nursery_owner_id.
 * @param data      Optional error payload (<= VELO_CONFIG_PAYLOAD_MAX), or
 * NULL.
 * @param size      Payload byte count (0 if none).
 * @return true if the failure report was delivered; false if the mailbox was
 *         full.
 */
bool velo_subtask_fail(velo_task_header_t *self, int parent_id,
                       const void *data, size_t size);

#endif /* VELO_NURSERY_H */
