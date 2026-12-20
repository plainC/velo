<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Waiting During Termination — Design Notes

## Current state (2026-10-10): SHIPPED; the gate rule and defer+await are RESOLVED by gitea #154

Status: the epic (terminate: may suspend) is complete per the doc's own
header. Sections 1-4 are the investigation as it happened; sections 5 and 7
hold corrections to earlier sections. Treat 6/7/8 as the map of what landed.

Landed (hashes seen in git log):
- 1c090faa guard reference: a cancel releases the task it re-queues (item 1)
- 1038d160 fault-join edge: owner's fault path joins children (item 2)
- dd47f35d unwinding flag: parked-in-terminate not re-terminated (item 4)
- 7db3fe6d unwinding reference held across a suspending cleanup (5.4)
- 9344897b join moves into terminate:, serves every exit edge (7)
- a4af9e16 VM join on both exit edges
- 54e4d0ae runtime pin: a signalled owner cancels its children (item 9)
- 03dd4868 cleanup-wait budget / shutdown deadline (section 8, item 5)

Release after the settle (gitea #1025): section 9.1. Once a deadlock settle
has proved nothing can run again, a task torn down unfinished frees its frame
arena, region pool and futures; the give-up leak below still holds otherwise.
A signal reaches the stop path: section 10 (gitea #880). A program takes
Ctrl-C or SIGTERM as a channel value instead: section 11 (gitea #936 item 3;
SIGTERM since #1537 S1, reversing its "only SIGINT", DEC-OS-5).

Doc says "still open" (verify against code before acting):
- Item 6, the gate rule ("wait only on what you arranged and can cancel"):
  moot since gitea #154 S0: a defer body cannot wait, so nothing a user
  can write suspends cleanup.
- Item 12, `defer` + await: RESOLVED by gitea #154 S0 — a defer body may not
  wait (checker ban); cancel-time defers now run (see item 12 below).
- Item 10, native Domain escape-join: the doc says the C backend still
  declines. THIS IS STALE (the "declines" lines in item 10 and in the
  escape-join section below are history; both backends join on every escape
  edge): git log shows native commits d36b7d0d (return may
  leave a Domain body and joins), 153e17e9 (`!` leaving a Domain joins),
  17a9577c (fallible owner's return wraps result), plus 90d64176 / acba8989
  (buried escapes, labelled break/continue). Remaining native gaps beyond
  those: status unverified.
- Nested Domain: the doc says the restriction was lifted (#60 slice 4b);
  docs/lang/README.md still says the C backend declines a nested Domain.
  Status unverified.
- Section 8 residue: the VM's join parks through `velo_task_unwind_park`, so
  the deadline bounds a `velo prog.velo` run; a signal reaches it (section 10).
- Deadline semantics worth remembering: per task (deadline x depth for
  nested owners), stamped on first suspension; bounds waiting, not cleanup
  time; on expiry pools and arena are leaked deliberately (unless the
  owner is torn down after a proved settle, section 9.1).
- No DEC-numbered items; decisions are in section 4b (user, 2026-08-09).

**Next slice reads:** "4b. Decisions (user, 2026-08-09)"; "6. Staging" (items
6, 10, 12); "7. The two joins are not the same kind of thing"; "8. The
cleanup-wait budget (item 5)"; and "5.4 The unwinding reference" if touching
VELO_TASK_UNWIND_BEGIN or the scheduler finalizers.


Status: **SHIPPED**, and this doc is now both the design record and the map of
what landed. It still reads as an exploration — §1-§4 are the investigation as
it happened, and are left that way deliberately, because the two corrections
this doc contains (§5, §7) are only legible against the reasoning they
overturned.

| What | Where |
|---|---|
| A task parked inside its own terminate is not re-terminated | `dd47f35` (§5.3) |
| A suspending cleanup holds the task it is cleaning up | `7db3fe6` (§5.4) |
| The join moves into `terminate:`, serving every exit edge | `9344897` (§7) |
| A runtime pin: a signalled owner cancels its children | `54e4d0a` (§6 item 9) |
| The cleanup-wait budget | `03dd486` (§8) |

**Two corrections this doc records, because both were acted on before being
caught.** §3 estimated shape B (a resumable terminate) as expensive; §5.2 found
the resume machinery already existed and most of that cost was imaginary. And
§6 item 8 once read "hoist the drain/fault joins" — hoisting the *drain*-join
would have been a structured-concurrency bug, since code after a `with Domain()`
block may not run until its children finish (§7).

**Still open:** nothing of this list. The gate rule (item 6, folded into
item 12) is moot — a user `defer` body cannot wait (gitea #154 S0), so there is
no suspending user cleanup to reject; the NATIVE half of the Domain
escape-join (item 10) landed (see the stale-items note above); and
`defer` + await (item 12) is resolved by #154 (item 12 below). The text of
those items below is the record as it stood, not the current state.

The ask (user, 2026-08-09): *"we must be able to wait also in termination.
full async in task, we should be able to wait there."*

It arrived out of a concrete failure. A Domain owner whose awaited child
FAULTS jumps `goto velo__terminate`, skipping the drain-join — the only place
an owner frees its future pool — so the pool leaks (224 B, reproduced;
`docs/release-0.1.0.md`). The obvious repair is "join the children first, then
free", and that is precisely the thing termination cannot express today: an
exit edge cannot wait.

This doc separates three things that kept getting conflated in that
investigation: what termination *is* today, what specifically blocks waiting
in it, and whether making `terminate` resumable is actually the right answer
or whether the cheaper shape already in the codebase suffices.

## 1. Where termination stands today (facts)

Every claim here was read or measured on 2026-08-09 at `4d3e86f`.

- **The contract** (`include/velo/task.h`, CLAUDE.md "Termination Cleanup
  Invariant"): every task has a `terminate:` label. The TASK releases only
  what it owns; the RUNTIME auto-cancels the per-scheduler, per-task
  registrations it was parked on (io waiter, timer, future) before the label
  runs.
- **`terminate:` is straight-line, and structurally so.** The emitted entry
  switch routes a re-entering task like this:

  ```c
  switch (velo__self->sched_state) {
    case VELO_TASK_STATUS_TERMINATING:
      goto velo__terminate;          /* ← the TOP of terminate */
    ...
  }
  int64_t r = velo__t->r; ...        /* ← persisted locals restored HERE */
  switch (velo__self->user_state) {  /* ← resume dispatch, never reached */
  ```

  So a `TERMINATING` task re-enters at the *top* of terminate, bypassing both
  the `user_state` resume dispatch and the locals restore. If terminate
  parked, waking would re-run it from the beginning.
- **A returned status is terminal.** `velo_scheduler_coroutine_callback`
  (`scheduler.c:560-575`) treats SUCCESS/FAILURE as "done": it calls
  `velo_task_notify_owner` and then `velo_task_destroy`. There is no status a
  task can return *from* terminate that means "not finished, wake me".
- **The report ordering is already right.** `notify_owner` runs AFTER the
  `run_fn` returns, and the emitted terminate settles the task's future
  before returning — so *settle → return → report* holds, and a parent's
  drain reaching zero does imply every child settled. (This was the ordering
  the 0.2.0 deferral suspected; it is sound.)
- **Registries hold references.** A parked task is off every ready band; the
  registry it parked on holds the reference keeping it alive. Dropping that
  while still using the task is a live bug class — `velo_task_apply_signal`
  did exactly this until the guard reference landed. Any design that adds a
  new park point inherits this discipline.
- **`velo_task_apply_signal` is idempotent on a terminating task**: it returns
  early for TERMINATING / SUCCESS / FAILURE. A task already unwinding is left
  alone — which today is safe *because* unwinding cannot suspend.
- **"Wait before terminating" already exists — twice.** The Domain drain-join
  is a park loop emitted *before* terminate, and it is where an owner frees
  its future and channel pools precisely because every child has joined by
  then. The fault-join slice adds a second instance on the fault edge. Both
  are ordinary resume states in the normal `user_state` machine.
- **`defer` / `errdefer` are straight-line.** They lower to inlined code at
  each exit edge; nothing in them can suspend.
- **The sync driver refuses to block.** `velo_task_drive` raises
  `VELO_ERROR_TASK_BLOCKED` on a non-terminal status — "a driven task must not
  block". A terminate that parks would have to answer to this too.

## 2. The gaps

1. **Terminate cannot suspend** (§1, bullets 2 and 3): no resume point, no
   locals restore, and no non-terminal status it may return.
2. **Cleanup that must outlive a suspension has nowhere to live.** Joining
   children, draining a channel before closing it, flushing a writer — each
   must currently be hoisted to a park point *before* the exit edge, by hand,
   at every edge that needs it. The future-pool leak is what happens when one
   edge is missed.
3. **Re-entrancy is undefined.** What does a TERMINATE signal mean for a task
   already parked inside its own terminate? The idempotence guard makes it a
   no-op today, which is correct only while terminate cannot park.
4. **An unbounded terminate hangs shutdown.** A cleanup that waits forever
   currently cannot exist; if it can, the engine needs a policy (a budget, a
   second signal that forces the straight-line path, or an explicit "cleanup
   may not wait on anything it does not itself cancel" rule).
5. **The status vocabulary is thin.** SUCCESS/FAILURE mean "finished". A
   parking terminate needs a state the scheduler recognises as "unwinding,
   not done" so `notify_owner`/`destroy` do not fire early — the same
   released-while-in-use shape as the guard-ref bug, one layer up.

## 3. Three shapes, honestly compared

### A. Pre-terminate park points only (what exists)

Keep terminate straight-line. Any waiting cleanup is emitted as a park loop
*before* the exit edge, with its own resume state in the normal machine.

- **Cost**: none — this is the status quo. The drain-join and the fault-join
  are both this.
- **Buys**: closes the leak. Fits the existing state machine exactly; no new
  runtime concepts, no new status, no re-entrancy question.
- **Costs**: every exit edge that needs waiting cleanup must be found and
  emitted individually. That is a *codegen completeness* obligation, and the
  leak is proof it can be missed. It also cannot express cleanup owned by the
  TASK rather than by an edge — a `defer` that wants to await, say.

### B. Terminate as a resumable phase

Give the terminate path its own phase counter and dispatch, so a task can park
inside it and resume where it left off.

- **Needs**: a `terminate_state` field (or a reserved band of `user_state`); a
  TERMINATING entry that consults it instead of jumping to the top; locals
  restored on that path; a non-terminal status the scheduler honours while
  TERMINATING; a re-entrancy rule for gap 3; and a bounding policy for gap 4.
- **Buys**: cleanup becomes expressible wherever it belongs, once, instead of
  being hoisted to each edge. `defer` could gain the ability to await.
- **Costs**: touches the scheduler's terminal-status handling — the highest-
  blast-radius code in the runtime — plus every emitted task's prologue. Per-
  task memory for the phase field (the header budget is asserted to the byte
  in `limits.h`).

### C. Fold terminate into the main state machine

Terminate stops being a special label and becomes ordinary states the
`user_state` dispatch already reaches.

- **Buys**: no second dispatch, no new field; parks in cleanup are just parks.
- **Costs**: the TERMINATING entry must still *route* to the cleanup entry
  state rather than resuming an arbitrary one, so it is B's dispatch problem
  wearing different clothes. It also erases a distinction the runtime relies
  on (a terminating task must not start new work), so the "may not park on
  something it did not itself arrange" rule becomes load-bearing rather than
  advisory.

## 4. Recommendation

**Do A now (it is the fault-join slice), then decide B against a working
instance.** Two reasons.

First, A closes the concrete defect, and the arc's own precedent is to ship
the narrow lowering and let the general primitive be pulled out of two or
three real instances rather than designed up front — the way the region slot
and the future recycle both arrived.

Second, the interesting design questions in B are ones I cannot answer well
from one example. Specifically:

- **Should `defer` be able to await?** That is a language-visible semantic
  choice, not a codegen one, and it interacts with the error model (`defer`
  and `errdefer` run on the fault edge — a defer that parks there is parking
  during unwinding).
- **What may a terminating task wait ON?** The safe-looking rule is "only on
  something it itself arranged and can cancel" (its own children, its own
  writer), which keeps gap 4 bounded by construction. Whether that rule is
  expressible in the gate is the open question.
- **Is a budget needed anyway?** Even under that rule, a cancelled child that
  itself waits gives an unbounded chain. The engine may need a shutdown
  deadline after which cleanup is skipped and the leak-over-hang trade is
  taken deliberately.

After the fault-join lands there will be **three** in-tree instances of
"wait, then exit" (drain-join, fault-join, and whatever the next decline
needs). That is the point to look at them together and ask whether they are
the same primitive.

## 4b. Decisions (user, 2026-08-09)

Answers to the three open questions above, so the staging list (§6) can be a
build plan rather than a comparison.

- **`defer` may NOT await — for now, but the design must not preclude it
  later.** So the first cut makes terminate resumable for COMPILER-GENERATED
  cleanup only (the drain-join, the fault-join, a future channel-drain), and
  user `defer` stays straight-line. Concretely that means the resumable
  terminate must not be built as a special case of "the last defer" — it needs
  its own phase the defer lowering can later opt into.
- **A terminating task may wait only on something it arranged and can itself
  cancel** (its own children, its own writer). This bounds the hang risk by
  construction rather than by policy, and it is the rule the gate should
  enforce.
- **A shutdown DEADLINE is in, configurable from the CLI.** After it expires,
  cleanup is abandoned and the engine proceeds — the leak-over-hang trade,
  taken deliberately and visibly rather than by accident.

**Architectural constraint the deadline carries.** CLAUDE.md is explicit that
the engine does not parse the CLI: `velo_init(void)` does core-only init, and
the executable configures policy through a string-driven seam (the precedent
is `velo_log_set_level_from_string` / `velo_log_set_destination`). So the
deadline is TWO pieces, and they must not be collapsed: a core setter
(`velo_engine_set_shutdown_deadline_ms` or similar, defaulting to "no
deadline" so embedders are unaffected), plus a row in `cli_options.spec`
(X-macro driven, so the CLI half is a row, not a parser change) that calls it
before `velo_init`. Putting the option name anywhere in `velo_core` would be
the layering violation the linkage flags exist to catch.

**Expiry semantics — SKIP + WARN (user, 2026-08-09).** On expiry the remaining
cleanup is ABANDONED and the engine proceeds, logging a warning through the log
module. The task is **not** failed: the deadline exists precisely for the case
where waiting is worse than leaking, so failing would be louder but less
honest — it would report a cleanup problem as a task error. This was the last
open question in this section; nothing here is unsettled.

## 5. The step-3 re-read (2026-08-09, at `53f53cd`)

§4 staged a re-read of this doc "with three instances in hand". They are
in hand — drain-join (`emit_async_domain_block`), fault-join (`1038d16`), recv
park (`662b313` / `4d3e86f`) — and the re-read changes the answer. Two findings,
both read off the tree rather than recalled.

### 5.1 The two joins are not merely similar; they wait on the same thing

The test this doc set itself was "if they differ only in *what they wait for*,
extract the primitive". They do not even differ in that. Both emit, verbatim:

```c
velo__<task>_sN_label:;
  if (velo_nursery_drain(&velo__t->velo__nursery, velo__self, NULL, NULL) > 0) {
      <persist locals>
      velo__self->user_state = N;
      VELO_TASK_BLOCK_RECEIVE(velo__self);
  }
  <free the pools now safe to free>
```

Same wait (`velo_nursery_drain`), same park, same resume. The fault-join differs
only by a preceding `velo_nursery_cancel`, by freeing the future pool
unconditionally where the drain-join is conditional on `native_has_futures`, and
by a `goto velo__terminate` fence. The recv park is a *different* primitive (it
waits on a channel, not on children) and is not a terminate-adjacent instance at
all — so the census is really **two** instances of one shape, plus a bystander.

By this doc's own criterion, that is an extract verdict.

### 5.2 The resume machinery already exists — gaps 1 and 5 largely dissolve

This is the finding that changes the cost of shape B, and it was verified in
emitted C (`./build/src/velo --emit-c examples/async_await_scalar.velo`), not
inferred:

```c
switch (velo__self->sched_state) {
case VELO_TASK_STATUS_INIT:
case VELO_TASK_STATUS_READY:
  break;                        /* ← falls through to restore + dispatch */
case VELO_TASK_STATUS_TERMINATING:
  goto velo__terminate;
```

Now trace a terminate that parks:

1. `VELO_TASK_BLOCK_RECEIVE` (`task.h:405`) sets `sched_state =
   BLOCKED_RECEIVE` — **overwriting TERMINATING** — and returns it.
2. The scheduler's `BLOCKED_RECEIVE` arm (`scheduler.c:544`) drops only the pop
   reference, and returns without `notify_owner` / `destroy`. So **gap 5 is
   wrong**: a non-terminal status the scheduler honours mid-unwind already
   exists.

   **But the task survives only if something else holds a reference, and for a
   terminate-phase park nothing did.** A timer/io/future park is safe because
   the registry it parked on takes one (`io.c:70`, `timer.c:190`,
   `future.c:359`; `1c090fa` is about the CANCEL releasing that reference, not
   about taking it). A bare
   `VELO_TASK_BLOCK_RECEIVE` registers with nobody, and `velo_nursery_spawn`
   (`nursery.c:220-225`) queues a child and then drops the creation reference,
   so the queue's is the only one and the pop drop takes it to zero: the task
   is **freed the instant its cleanup suspends**. Confirmed with ASan
   (heap-use-after-free, freed at the park, read on the wake), not inferred.
   **Closed by the unwinding reference** — see §5.4.
3. `velo_task_wake_on_message` (`task_pipeline.c:92`) sets `sched_state = READY`
   and re-queues.
4. Re-entry therefore takes the `READY` arm — **`break`** — which restores the
   persisted locals and dispatches on `user_state`, landing back at the park
   label inside the terminate phase. So **gap 1's "no resume point, no locals
   restore" dissolves too**: precisely *because* parking clobbers TERMINATING,
   the task comes back through the normal path, which is the path that restores.

The `goto velo__terminate` entry arm is not a barrier to resuming; it is only
the *first* entry into cleanup. Nothing needs a `terminate_state` field, a
second dispatch, or a new status. Shape B's listed cost in §3 was over-estimated
on every line except one.

Two things this does NOT make free, so that "largely" is doing real work:
the emitter must still allocate a `user_state` case for each terminate-phase
park (that dispatch's `default:` is `VELO_TASK_FAIL`, so an unallocated resume
state fails the task rather than resuming it), and the park needs a reference
holder per step 2. Both are ordinary emitter work — the drain-join's own
`s3`/`s4` labels are the existence proof — but neither is zero.

### 5.3 What actually blocks it: re-entrancy (gap 3), and it is a live double-free

At step 2 above the task's `sched_state` is `BLOCKED_RECEIVE`, so
`velo_task_apply_signal`'s idempotence guard —

```c
if (st == VELO_TASK_STATUS_TERMINATING || st == VELO_TASK_STATUS_SUCCESS ||
    st == VELO_TASK_STATUS_FAILURE) {
    return;
}
```

— **does not fire**. A second TERMINATE signal reaching a task parked inside its
own terminate sets `sched_state = TERMINATING`, cancels the waits it is parked
on, and re-queues it → the entry switch jumps to the **top** of `velo__terminate`
→ cleanup re-runs from the beginning, freeing pools it already freed. §1 recorded
that this guard "is safe *because* unwinding cannot suspend"; making unwinding
suspend is exactly what invalidates it.

That is the one hard blocker, and it is the same released-while-in-use family as
the guard reference (`1c090fa`) — which is the precedent for how to sequence
this: the core fix lands first, alone, with its own teeth.

Gap 4 (unbounded terminate) survives untouched and is answered by §4b's
deadline. `velo_task_drive`'s refusal to block (§1, last bullet) also survives.

## 5.4 The unwinding reference (slice 2)

§5.2 step 2 leaves a suspending cleanup able to free the task it is cleaning up.
Two facts make that less urgent than it looks, and both are accidents rather
than design — which is exactly why it was worth closing now:

- **Only `main` can own a nursery today.** A spawned task that is itself a
  Domain owner is DECLINED by the gate (measured: a nested owner declines with
  and without an await of its own child, while a fire-and-forget spawn from
  `main` lowers natively). So the only task that reaches a drain-join is `main`.

  **This is now a statement about the C BACKEND only.** Backlog #60 slice 2 gave
  the *VM* owner-children: a spawned VM child opens its own Domain and runs the
  same suspending cancel-and-join cleanup. That is precisely the change this
  section predicted ("admitting nested Domains"), and it is safe for the reason
  below rather than by accident — the unwinding reference, plus the JOIN PIN of
  #60 slice 1, keep an owner-child alive across both its body's join park and its
  cleanup's. The native gate (`native_spawn_ok`'s `task_has_domain`) still holds,
  so the paragraph above remains true where it is written: of the *natively
  lowered* tasks, only `main` owns a nursery.
- **`main` is held by the host.** The codegen host driver
  (`tests/system/codegen_driver.c`) callocs the main task and keeps its
  reference for the whole run. That, not anything the join arranges, is why the
  drain-join's park is safe today.

Either accident could change without anyone noticing the coupling — admitting
nested Domains, or giving a spawned producer a channel-drain cleanup — and the
failure mode is a use-after-free, not a decline.

**The scheduler now ASSERTS this rather than trusting each parking site.** The
BLOCKED/BLOCKED_RECEIVE arm checks, in debug builds, that the task is held by more
than the ready queue's reference before dropping it — so a park that has arranged
no keeper aborts by name instead of surfacing later as plausible-looking reads of
freed memory. That matters because this exact class was diagnosed wrong twice in
backlog #60 (both times as "the wake path") before a refcount probe named it in one
run. The rule is uniform: every park either enrols in a per-scheduler registry
that takes a reference (`velo_io_wait`, `velo_task_sleep_ms`, `velo_future_await`)
or must hold a pin — the nursery's, or the unwinding one below.

So `VELO_TASK_UNWIND_BEGIN` now takes an **unwinding reference**: the cleanup
phase holds the task alive for its own duration, released by
`velo_task_release_unwinding`. Three properties worth stating, because each was
a choice:

- **Per-phase, not per-park.** Holding it for the whole cleanup covers every
  wait — nursery drain, channel drain, writer flush — instead of obliging each
  park primitive to take its own, which is the rule new code most easily
  forgets.
- **Idempotent.** Cleanup can be entered from several exit edges; the macro
  takes one reference, not one per edge.
- **Released by `velo_task_release_unwinding`, clearing the flag as it goes.**
  `velo_task_destroy` is emphatically NOT the single funnel every teardown path
  reaches, and assuming it was is how the first cut of this slice LEAKED: a
  PARKED task is in no ready band, so `velo_scheduler_destroy`'s drain loop
  never sees it and destroy is never called on it. Its only release path is the
  scheduler finalizer it is parked on (`velo_scheduler_timer_fini` / `_io_fini`
  / `_future_fini`), each of which drops the parked reference (since the
  must-check `velo_ref_dec` landed, through `velo_task_release`, which frees
  fully at the last reference). So the helper is called from BOTH — which is the
  termination-cleanup invariant (`task.h`) applied to a reference instead of a
  registration: the same rule that a new per-task REGISTRATION must be wired
  into both `velo_task_apply_signal`'s cancel set and the teardown finalizer.

  The flag-clear is what makes the release exactly-once, and two distinct paths
  need it: `velo_task_destroy` is legitimately called TWICE on a task whose
  creator keeps a reference (the scheduler's terminal arm, then the host, for
  `main`), and a task parked on BOTH a timer and an fd waiter is reached by two
  finalizers. A second decrement would free the task a reference early.

  **Known residue, deliberately accepted** *(since narrowed twice — see the
  bracket below)*: a task parked on a bare `VELO_TASK_BLOCK_RECEIVE` inside its
  cleanup when the scheduler is torn down is registered with nobody, so no
  finalizer reaches it and it leaks. Before this slice that same case was a
  use-after-free, so a leak is a strict improvement — but it is a leak, not a
  solved case. *(Backlog #64b later gave `velo_scheduler_destroy` a home-keyed
  registry sweep that unregisters such a task and releases its unwinding
  reference, and the join-pin cut — `velo_nursery_teardown_scopes` — now also
  drops any nursery pins it holds on itself. The last sliver — the mailbox
  ring and task storage a bare `free()` could not release — closed when
  `velo_ref_dec` became must-check and the final drop started running the one
  teardown path, `velo_task_free` behind `velo_task_release`. What remains is
  only the case where an EXTERNAL holder keeps the task alive past teardown,
  which is that holder's to release — not a leak.)*

Consequence for the emitter (§6 item 8): a hoisted join needs no reference
bookkeeping of its own. Emitting `VELO_TASK_UNWIND_BEGIN` at the top of
`terminate:` is sufficient, and is the only thing that must not be forgotten.

## 6. Staging

1. ~~**The core reference fix** — `velo_task_apply_signal`'s guard reference.~~
   **Landed `1c090fa`.** Precondition for everything here: without it a
   cancelled, timer-parked child never reaches its terminate at all.
2. ~~**The fault-join edge** (shape A) — the owner's fault path becomes
   cancel → drain → free → terminate.~~ **Landed `1038d16`.** Closed the 0.2.0
   future-pool leak.
3. ~~**Re-read this doc** with three instances in hand.~~ **Done — §5.** Verdict:
   the two joins are one shape (§5.1), shape B is far cheaper than §3 estimated
   (§5.2), and one blocker stands (§5.3). Proceed to B.
4. ~~**The unwinding flag**~~ — **landed `dd47f35`** (core only) — a 1-bit `unwinding` field in the task
   header, set on entry to the terminate phase and consulted by
   `velo_task_apply_signal`, so a TERMINATE signal to a task already unwinding
   is a no-op *across a park*. Spare bits remain in the header's shared state
   word, so it costs no header bytes (`VELO_LIMIT_TASK_HEADER_STRUCT_BYTES`
   stays 64). Teeth: a hand-written C task that parks in its terminate and is
   signalled while parked must run its cleanup exactly once — this is testable
   in core today, with no codegen change.
5. ~~**The shutdown deadline**~~ — **done, §8.** Core setter +
   `cli_options.spec` row, never collapsed; expiry is skip + warn (§4b).
6. **The gate rule** — "may wait only on what it arranged and can itself
   cancel", enforced rather than advisory.
7. ~~**The reference holder for a terminate-phase park**~~ — **done, §5.4.**
   `VELO_TASK_UNWIND_BEGIN` takes an unwinding reference held for the whole
   cleanup phase, released by `velo_task_release_unwinding` — which
   `velo_task_destroy` calls AND each scheduler-teardown finalizer calls, since
   a parked task never reaches destroy. Item 8 needs no reference bookkeeping of
   its own.
8. ~~**The emitter**~~ — **done.** The join is emitted at the terminate label
   (`VELO_TASK_UNWIND_BEGIN` → cancel → drain-park → free pool), the six fault
   bails are plain `goto velo__terminate`, and the `_faultjoin` label and its
   fence are gone. See §7 for why this is the fault-join only — an earlier
   version of this item said "the drain/fault joins", and hoisting the
   drain-join would have been a structured-concurrency bug.

   The behaviour was MEASURED during review, not merely reasoned about: with a
   driver that signals the generated `main` mid-await, the pre-slice emitter
   runs 3.001 s and leaks 224 B / 2 allocations under ASan (both children
   abandoned, future pool leaked); the post-slice emitter runs 0.001 s and is
   ASan-clean.

   **Still open:** that measurement lives in nobody's suite. The in-tree case
   pins the emitted SHAPE and that the TERMINATING entry reaches it, which is
   the limit of an emission test. The existing codegen harness cannot signal a
   running program — but a driver that can is roughly 70 lines (queue the
   generated `main` alongside a killer task that reads
   `velo__t->velo__nursery.owner_id` and signals it), and the observable is
   unambiguous: wall-clock, or `nursery.outstanding` after the run. See item 9.
9. ~~**A runtime pin for the signalled owner**~~ — **landed `54e4d0a`** — a codegen-harness driver that
   queues the generated `main` alongside a killer task and signals it mid-flight
   (item 8's "still open"). Cheap, and it is the only kind of test that can see
   the behaviour this epic exists for.
10. **`return` / `fail` / `!` inside a Domain body** — **VM half landed**; the
    native half WAS open (since landed). It was scoped here as a two-backend *acceptance*
    change, and that framing was wrong twice over: the gates were the symptom,
    the missing piece was EMITTING the block's join at each escape edge; and the
    ban was never the whole rule, since `break`/`continue` escaped a Domain
    unjoined and unbanned. The VM now joins at every edge (`emit_exit_defers` in
    `compiler.c`), which closed that hole as well. (HISTORY: the native gate
    then declined every escape; the native escape-join has since landed on
    both backends, with parity cases.) See §7.
11. ~~**The deadline's scope grew.**~~ **Answered by §8** — the escape now exists, opt-in per process.
    Original note: `VELO_TASK_UNWIND_BEGIN` now runs in every
    generated Domain owner, not just hand-written core tasks — so item 5's
    "no escape from a stuck cleanup until the deadline lands" applies to every
    native Velo program with a `with Domain()`. The join waits only on its own
    cancellable children, so obligation (c) holds; it is the missing deadline,
    not this slice, that carries the risk.
12. Only then: the language question (`defer` + await). RULED by gitea #154
    S0: a defer body may not WAIT at all (a compile error naming the wait;
    file I/O stays legal), so a user `defer` stays straight-line; what #154
    built instead is the cancel-time chain (`docs/defer-on-cancel-design.md`):
    a cancelled task runs its armed defers and cancel-joins its Domain scopes
    from `terminate:`, using this document's resumable-cleanup phase for the
    joins. Rationale in `docs/lang/error-model.md`.

## 7. The two joins are not the same kind of thing (correction to item 8)

§5.1 established that the drain-join and the fault-join emit byte-identical C.
That is true, and it made "extract the primitive" the right call — but it is not
a licence to put them in the same PLACE. They differ in scope, and only one of
them is an exit-edge join:

- **The drain-join is BLOCK-scoped.** It is emitted at the end of the
  `with Domain()` block, and whatever follows the block — including the rest of
  the task body — must not run until every child has finished. That is the
  structured-concurrency guarantee the block exists to provide. Moving it into
  `terminate:` would defer the join past the code that depends on it: the task
  would run its post-block statements with children still outstanding and only
  join on the way out. **It stays where it is.**
- **The fault-join IS exit-edge.** It exists only because a fault bail jumps
  straight to `terminate:` and would otherwise skip the block's join entirely.
  Every exit edge needs one, which is exactly the per-edge obligation §3 shape A
  warned about and the future-pool leak proved can be missed. That is the one
  that belongs in the terminate phase, emitted once.

So item 8 is: emit `VELO_TASK_UNWIND_BEGIN` at the top of `terminate:` for owner
tasks, and move the fault-join's cancel → drain → free there. Since §5.4 the
reference bookkeeping is automatic, so `VELO_TASK_UNWIND_BEGIN` is the only
thing the emitter must not forget.

**The capability this UNBLOCKS — but does not itself deliver.** `return` inside
a `with Domain()` body is rejected today, and its stated reason is precisely
this: *"a `return` would skip the drain-join and orphan children"*. Once
`terminate:` itself cancels, drains and frees, that reason stops holding — a
`return` becomes just another exit edge, served by the same join as the fault
bail.

Lifting it is a **separate slice**, and the VM half has now landed — but not in
the shape predicted here. Two things came out differently, both worth keeping.

**The ban was never the whole rule.** `domain_body_escapes` covered `return`,
`fail` and `!`, but NOT `break`/`continue` — which escape a Domain body exactly
the same way and were accepted. The VM simply left the nursery open, so the next
`with Domain()` died with "nested Domain is not supported" (reproduced; harmless
since the task-exit join added in `a4af9e1` still collects the children, but a
wrong error for a legal-looking program). So the ban and that hole were one
missing mechanism, not two problems: **every exit edge from the block must
join.**

**The fix is emission, not gating.** `emit_exit_defers` (`compiler.c`) puts the
block's `DOMAIN_JOIN` where the fall-through edge puts it — after the Domain
body's own defers, before the outer scopes' — at each escape. That works at an
arbitrary edge because `DOMAIN_JOIN` is position-independent: it drains, and
parks by re-running ITSELF (`pc - 1`) off a heap-resident operand stack, so a
pending return value survives the park. `domain_body_escapes` then shrank to its
one real member, a nested Domain, and was renamed
`domain_body_has_nested_domain` to say so. That predicate is now GONE too
(backlog #60 slice 4b lifted the nesting restriction), so a Domain body has no
restrictions left at all; the escape edges below are the whole mechanism, and
they emit one join per scope they leave.

**Semantics worth stating**: an escape WAITS for the children, it does not
cancel them — identical to falling off the end. Cancel-on-escape would be a
different language decision, not an implementation detail.

(HISTORY: when this was written the C backend **declined** a program that
escaped a Domain, so such a program lowered on the VM. That is no longer so:
the native escape-join landed — `return`, `fail`, `!`, `break`/`continue` all
join on both backends.)

**The backend asymmetry this introduced is now CLOSED.** It is recorded because
the shape recurs: the two backends always agreed on what is ACCEPTED, which is
the rule, but for several commits they differed in external-cancel BEHAVIOUR —
`vm_state_fini` (`vm.c`) cancelled and then fini'd without joining, under a
comment claiming it joined, so a signalled owner joined its children natively
and abandoned them on the VM. No parity case could see it (a parity case cannot
signal), which is exactly why it survived.

The VM now joins too. The join could not live in `vm_state_fini` — that is plain
C teardown and cannot park — so it moved into `lang_vm_unwind`, reached from the
two edges of `lang_vm_run_fn` that can still hold a live nursery: the
TERMINATING arm, and the DONE path when the body left a Domain without reaching
`DOMAIN_JOIN`. That relocation is safe because of a census fact worth keeping:
`vm->owner` has exactly one writer, `DOMAIN_OPEN` refuses without it, and
`vm_state_init` memsets — so of the 15 `vm_state_fini` call sites, only those
two can ever observe `nursery_active`, and the residual branch in
`vm_state_fini` is dead (an `abort()` in it survives the whole suite).

Two VM-specific consequences the C backend has no analogue for. A VM child holds
`result_pools` — a pointer INTO the owner's task struct, not merely to
separately-allocated cells — so the give-up edge must additionally PIN the task
with a reference nobody drops, or `velo_task_destroy` frees it under live
children. And `velo_lang_vm_run`'s belt-and-braces `vm_state_fini` after the
engine stops has to honour that same edge, or it undoes the deliberate leak.

## 8. The cleanup-wait budget (item 5)

`velo_engine_set_shutdown_deadline_ms(ms)` bounds how long a task's cleanup may
WAIT; 0 (the default) means unbounded and arms nothing. The CLI half is one row
in `cli_options.spec` calling it before `velo_init` — never collapsed, because
the engine does not parse the CLI.

**Why the park had to become a core function.** The check lives in the join's
park, and a plain `VELO_TASK_BLOCK_RECEIVE` only wakes when a child reports —
so in exactly the case the budget exists for (a child that never finishes) the
task would never wake to check it. The bounded park is therefore
`velo_task_receive_timeout`. But the budget is a RUNTIME setting the emitter
cannot branch on, and the default must arm no timer, so the decision cannot be
compiled in: `velo_task_unwind_park` makes it at runtime and codegen emits one
unconditional call, never learning what a deadline is.

**The stamp point is a decision, and a new one** — §4b did not settle it. The
budget is stamped on the FIRST SUSPENSION, not at `VELO_TASK_UNWIND_BEGIN`, so a
long straight-line release cannot eat the budget meant for the wait that follows
it. Two consequences follow and are easy to misread later: the flag bounds
**waiting**, not cleanup wall-time; and the budget is **per task**, so a
nested-owner chain can cost `deadline × depth`. `--shutdown-deadline-ms` reads
like a process-wide shutdown bound and is not one.

**On expiry the owner releases NOTHING a live child can reach** (the one
exception, after a proved settle, is section 9.1). This is where
§4b's "leak-over-hang trade" stops being a policy statement and becomes literal
code. The wait is abandoned with children still running, and those children
borrow the owner's memory: a pool future is handed over as a BARE pointer (the
pool holds the only reference; the child fulfils it at its own terminate), a
`str` spawn arg points into the owner's arena — shared rather than copied
precisely because "the parent outlives the joined child" — and region bodies are
the same story, as is a TlsConn a child was handed: it rides one of the
owner's Sockets, or sits on the list the owner's socket pool keeps for a
Socket it moved into a spawn. So the future pool, the channel pool, the region
pool, the socket and file pools (a hidden sync-call child borrows a File
that stays in its caller's pool) and the arena are all conditioned on
`velo__joined`, a snapshot of `outstanding == 0` taken BEFORE
`velo_nursery_fini` zeroes that counter. The give-up arm only unlinks the kept sessions
(`velo_lang_socket_pool_abandon_kept`), because that list's head lives in the
task struct. `codegen_parity_asan` drives this edge under a 50 ms deadline
(the `tls_giveup_*` cases).

That is safe rather than merely tolerable, and the reason is worth stating
precisely because it is not obvious: every pool is an array of SEPARATELY
allocated cells (`future_pool.h`, `region_pool.h`, `chan.h` all hold `**items`)
and the arena is a chain of malloc'd chunks. The pool and arena STRUCTS live
inside `velo__t`, which the runtime frees the moment the owner returns SUCCESS —
so the leak only works because what a live child holds is a pointer into
separately-allocated memory, never into the owner's task struct. A future
pool that inlined its cells would silently turn this posture back into a
use-after-free. Freeing them instead would trade a hang for heap corruption, which is a
strictly worse deal than the one this feature exists to make. **The promise is
bounded SHUTDOWN, not bounded cleanup** — it stops waiting; it does not reclaim
early.

**Which process consults it.** The setter configures THIS process. `velo
prog.velo` runs the program on the **VM**, whose join still parks with a plain
`VELO_TASK_BLOCK_RECEIVE` and is not bounded — so the flag does not yet bound a
`.velo` run through the CLI. `--emit-c` emits a translation unit with no `main`;
the embedder supplies one, and must call the setter itself to get a bound. The
two-piece design is right, but the reachable consumer today is an embedder, not
the `velo` binary. Closing that means either bounding the VM's join through the
same seam or having the codegen host runner surface the setting.

**Residue, deliberately accepted** (now two, and they are different in kind):
a task parked on a bare `VELO_TASK_BLOCK_RECEIVE` inside cleanup when the
scheduler is torn down is registered with nobody and leaks (§5.4 — since
narrowed by #64b's sweep and the join-pin cut, and finally CLOSED by the
must-check `velo_ref_dec` running the full task teardown at the last
reference; see the bracket there); and an expired budget leaks the owner's
pools and arena, above. Both were leaks chosen over a worse failure — a
use-after-free in the first case, a hang in the second.

**Item 6 is still open and now carries more weight.** The gate rule — wait only
on what you arranged and can yourself cancel — is still advisory rather than
enforced, and the budget is opt-in, so nothing yet *makes* obligation (c) true.
The budget bounds the damage; it does not license waiting on something you
cannot cancel.

## 9. The stop path runs the cancel chain (gitea #425)

A STOPPED engine (`velo_engine_request_shutdown`, or the global request) runs
its tasks' cleanup before `velo_engine_run` returns, rather than leaving them
to the teardown finalizers. It sends TERMINATE to every task its scheduler
holds (`velo_scheduler_terminate_tasks`): a queued task is marked TERMINATING
under the queue lock (a thief reads the state there), a parked one is
collected under a reference first and then signalled, because a TERMINATE
mutates the registries being walked. The scheduler is then driven while a
task is still owed its cleanup (`velo_scheduler_cleanup_census`: queued
TERMINATING or unwinding, or a cleanup parked on a timer).

- **What is waited for.** A cleanup that parks under a shutdown deadline
  parks on a timer (`velo_task_unwind_park`), so the drain waits it out and
  the task reaches its give-up edge inside the run. A cleanup parked with no
  timer (a join on a child elsewhere) ends the drain and is released at
  teardown. Inbound is polled each pass, so a child on another core can still
  report to a cleanup parked here.
- **The bound.** The whole drain is bounded by the shutdown deadline plus
  `VELO_CONFIG_STOP_DRAIN_GRACE_MS` (default 1000): a cleanup that never
  settles (a run_fn that yields on, a cleanup that sleeps) delays the stop by
  that much and is released at teardown with a warning. Bounded shutdown,
  never a hang.
- **An IDLE exit runs no chain.** An engine that drains on its own with tasks
  parked is a deadlock, and the language drivers own that edge (single-core:
  cancel the entry and re-run; `--cores N`: the termination group's
  detection).
- **A lone engine sleeping on a timer** (no io, no peer) sleeps to the timer
  before it sees a stop request: the stop's latency, not its cleanup, is
  bounded by the next timer.
- Pinned by `tests/integration/test_engine_stop_cancel.c` (one task per
  source under a per-engine and a global stop; a bounded and an unbounded
  cleanup park; a long-yielding cleanup finishing; a never-settling one
  bounded; the idle exit).

### 9.1 Release after the settle (gitea #1025)

The deadlock settle (`velo_lang_cluster_settle_deadlock`, or the termination
group's detection with `--cores N`) cancels the entry and drains its tree. A
task that cannot finish that cleanup stays where it is. That is either an owner
parked in its cleanup join on a child that is gated or stuck, or a task gated in
a disabled band that never runs its TERMINATE. The scheduler teardown then
releases those tasks without running them. Until this section, what they owned
outside the task struct leaked: the frame arena's chunks, the region pool, and
the future pool together with the child's own reference on its result future.
`frame_giveup_never_reopened` lost 65832 B natively and 67761 B on the VM.

**The rule.** CLEANUP MAY SUSPEND keeps "an owner that gives up releases
NOTHING a live child can reach", with one exception. Once the settle has PROVED
that no task of the run can ever run again, a task torn down without finishing
frees that owner-private memory.

**The proof obligation.** The cluster sets the SETTLE PROOF
(`velo_task_settle_set_proved`) in `velo_lang_cluster_shutdown_join` only when
both of these hold:

- (a) the run ended on its own, not on a stop (`cluster_drained`). That is the
  settle's own precondition, and it holds whether or not the settle then found
  the entry parked;
- (b) every member thread of the run has been joined;
- (c) no `runtime="noreturn"` extern job started during the run. Such a job's
  tier thread is never joined and runs against live memory, so the cluster
  compares `velo_extern_pool_noreturn_claims()` with its value at boot, the
  rule `velo_lang_vm_run` uses to retain the program.

(a) is not narrowed to a proved deadlock (`entry_stuck`). The case it would
miss is real: under a shutdown deadline, `frame_giveup_never_reopened`'s owner
gives up and the entry FINISHES, so the run drains with no deadlock. The gated
borrower is still stranded for good, and its keepalive keeps the owner until
the teardown.

From that point nothing dispatches a task of the run again, because no engine is
left to run it. So no child, gated or parked, can read what its owner frees.

The proof is SCOPED to the run's cores. It is a mask of their scheduler ids, and
a release fires only for a task homed on one of them. The process may run other
engines beside the run: the shell's `dbg run` drives a debuggee VM while vsh's
emitted tasks keep running. Their tasks get no release. The host clears the
proof after its own teardown (`velo_cg_run_task`, `velo_lang_vm_run`), and the
next `velo_lang_cluster_boot` clears it again.

The release has a second obligation. What it frees must also be unreachable by
the teardown that follows. So it frees only owner-private chains of
separately-allocated cells that no registry and no other task's teardown
dereferences, and every free is idempotent (a task whose terminate already freed
them frees nothing twice). It does not release:

- channels: a channel's waiter list is walked when a parked task is torn down;
- sockets, files and the emit host: they may still be in an io registry;
- the scopes;
- the reply obligations: failing an ask reaches another task.

A stop that is not a proved settle keeps the old leak.

**The mechanism: route (ii), a per-task release at the last reference.**
`velo_task_release`'s last-reference arm is where every teardown path converges:
the five `velo_nursery_teardown_scopes` sites, the ready-band drain, a host's
own release. The keepalive drop already runs there. While the proof is set, that
arm first calls the release registered for the task's run_fn
(`velo_task_settle_register`). It runs before the keepalive drop, because that
drop may free the owner whose frame this task borrowed. The five sites are
untouched and keep their contract. The table is keyed by run_fn rather than by
task type because type ids are not guaranteed unique. Each backend registers its own releases:

- **Native.** Each async task gets `velo_user_<t>_run___I___settle`, beside its
  run_fn. The reserved internal joint means no source name can spell it.
  It frees the arena (if started), the region pool, an owner's future pool and a
  child's reference on its result future. A child's terminate now clears that
  reference after dropping it. The task registers the release at its first entry,
  guarded by a function-local atomic flag, so a task start pays one load.
- **VM.** `lang_vm_child_settle` is registered once per `velo_lang_vm_run`. It
  frees the owner-private half of `vm_state_fini` (frames, stack, locals arena,
  future pool, value pools) and the child's result-future reference. The entry
  task needs no release, because the host already finis it after the run.

**Why not route (i)** (the emitted give-up edge reads a settled predicate and
frees). It has three problems:

- Without a deadline, the parked owner never reaches its give-up edge.
- Getting it there means dispatching it again after the settle. Its completion
  then wakes its own owner, whose cleanup goes on running user code: a defer may
  reopen a gated band or send on a channel. That can wake the very borrower the
  release just freed memory under. The proof stops holding as soon as anything
  runs.
- On the VM there is no give-up edge to read the predicate: the stuck task is
  gated before its TERMINATE, not parked in cleanup.

Route (ii) runs nothing. It keeps ONE teardown path, the last reference, and
frees from it only after the run is over.

**What still leaks deliberately.** The case is an owner whose cleanup gave up
while a child was LIVE, and that child later finished on its own (the
`borrow_giveup_*` and `tls_giveup_*` corpus under a shutdown deadline). That
owner returned during the run, before any proof. Its leaked memory is reachable
from no task struct the release could reach, or its last reference drops while
the run is live. So `lsan_giveup.supp` still fires once per case, and
`codegen_parity_asan` counts it. An owner that gave up on a child that then
never ran again (`frame_giveup_never_reopened` under the 50 ms deadline) is kept
alive by that child's keepalive until the teardown. So it IS released after the
proof, and that case runs with no suppression.

**Pins.**

- `frame_giveup_*`: LSan-clean with no suppression, with and without the
  deadline. The native half runs in `codegen_parity_asan`; the in-process VM
  half runs in `asan_runtime_tier` (`test_codegen_frame_giveup_settle`).
- The give-up corpus: its suppression count is unchanged.
- `test_settle_release_runs_only_under_the_proof` (test_parked_task_teardown.c):
  no release without the proof, before the last reference, or for a task homed
  on an unproved scheduler, and exactly one for a registered run_fn.
- `test_cluster_settle_proof_only_on_a_drained_run` (test_lang_cluster.c): a
  drained run sets the proof, a stopped run does not, and a boot clears it.

## 10. A signal reaches the stop path (gitea #880)

`velo_stop_signal_install` (`velo/stop_signal.h`, `core/stop_signal.c`) is what
turns SIGINT, SIGTERM and SIGHUP, or Windows' Ctrl-C, Ctrl-Break and console
close, into section 9's stop. The `velo` driver and the native `main` call it
around the run; `velo_stop_signal_finish` after the run gives the exit status,
128 plus the signal. An `--emit-lib` host, `--debug`, `--dap` and an embedded
`velo_lang_run_vm` never install it; the shell does so itself (`docs/shell.md`).

- **The handler.** It reads one atomic and writes one byte to a self-pipe. If the
  atomic says a stop is under way, it calls `_exit` with that stop's status: the
  second signal.
- **The watcher thread** reads the pipe, offers the signal to the host's taker,
  and otherwise requests the global stop. A thread and not a scheduler, because
  any scheduler may be the thing that is stuck, and a thread because the deadline
  needs a clock nothing else can hold up. On Windows the control handler already
  runs on a thread of its own and posts to the same watcher through an event;
  it stays in the close event, whose return would end the process.
- **The deadline, in three parts.** With no `--shutdown-deadline-ms`, the stop
  sets the cleanup budget to `VELO_CONFIG_STOP_SIGNAL_DRAIN_MS` less the grace,
  when the stop begins and not at install, so a run that is never signalled keeps
  its unbounded joins. Section 9's drain then ends within budget plus grace, 5 s
  by default. `VELO_CONFIG_STOP_SIGNAL_EXIT_MARGIN_MS` later the watcher ends the
  process. That last exit is the only end for what TERMINATE cannot reach, since
  a TERMINATE lands at a task's next park: a thread in a blocking `@extern`, a
  print waiting in place on a full pipe (gitea #930), a loop that never parks. It
  flushes stdout on a helper thread for at most 200 ms, since a stuck writer holds
  the stream's lock.
- **A loop that must stop on one signal is a `coop` loop.** Its budget yields, and
  a yield is where a stop lands. A poll on every back edge is measured out, not
  overlooked (gitea #936): free on the VM, but a relaxed load per iteration costs
  native code 12 to 28% on a `while` over a list and up to 48% with `for` included
  (it blocks vectorisation), and native code would owe an exit edge from every
  sync function with a loop.
- **The cores leave together.** Under a global stop a core with nothing owed stays
  in its drain until every member of the termination group has seen the stop and
  all are passive with nothing in flight (`velo_termination_stop_settled`): a core
  gone early strands what a peer still running places on it, a spawned child or
  the cancel of one, and that join waits out the deadline. A task placed during
  the drain gets a sweep of its own. The wait is under the drain's budget.
- **A running engine, or none.** Before the watcher a signal has its default
  action: the front end owes no cleanup. A signal between the watcher and the
  first task leaves the request set, and each core's first check drains. The
  cluster teardown calls `velo_stop_signal_engines_gone` before a scheduler dies,
  because the stop's wake walks the registry; after it a signal sets the status
  and touches nothing.
- **The watcher starts late.** Install starts no thread and changes no signal.
  The cluster boot calls `velo_stop_signal_watch` just before ignition, which
  starts the thread and sets the handlers. Sooner fails three ways: a fd table
  grown with a second thread alive waits an RCU grace period (12 ms measured on
  every start), a launcher forked beside one hangs under TSan, and a wake during
  the boot races what the boot is building. A failed spawn leaves the default
  actions.
- **SA_RESTART**, so that a taken signal fails no blocking call. `poll` and
  `nanosleep` still return EINTR; the runtime's loops retry them or take the short
  nap.
- **The launcher** ignores all of these. A stopped task's cleanup closes its
  reply socket, which sends the tree SIGTERM and later SIGKILL; the process's end
  is an EOF that does the same to whatever is left. `velo_stop_signal_finish` waits
  for that with `velo_launcher_stop`, moving the watcher's exit out by the grace
  first, so a subprocess does not outlive a graceful stop. After a second signal or the hard exit the EOF still does it, within the
  grace, with the program already gone. On Windows the job object ends the tree.
- **The seam.** `velo_stop_signal_set_taker` installs a function called on the
  watcher thread, which may lock but must not block. Returning true means the host
  took the signal: no stop, and not a first signal. A shell uses it for a
  foreground job's Ctrl-C. A program's own override is section 11, asked before
  the taker. A taker does not guard a stop already under way.
- Pinned by `tools/stop_signals.sh` (ctest `stop_signals`), the `stop_signals`
  group in `tests/system/run_tests.py` (it runs under wine, where SIGINT arrives
  as the console's Ctrl-C), `tests/unit/test_stop_signal.c`, and the SIGTERM rows
  of `tools/tsan_cores.sh`.
  `tools/stop_row_selftest.sh` (ctest `stop_row_tooling`) pins the harness: a
  planted hang leaves no process however the row ends.

## 11. A program takes Ctrl-C or SIGTERM (gitea #936 item 3, #1537 S1)

Section 10 makes Ctrl-C a stop. The user ruled with #880 that a program may
later decide for itself what Ctrl-C means, through the stdlib. This is that
API. #1537 (`docs/os-api-design.md` section 4.2, DEC-OS-2..-5, ruled
2026-11-27) widened it to SIGTERM, reversing this section's first rule as it
stood ("only SIGINT"); the reason is under that rule below.

**The shape: a channel.** `signals.channel(sig) -> Chan[int]` (stdlib
`signals.velo`) returns a channel that receives `int(sig)` for each `sig`, a
`Signal` member (`INT` 2, `TERM` 15, the Linux numbers on every platform),
which then stops nothing; `interrupts()` is `channel(Signal.INT)`.
The program waits for it the way it waits for anything: `recv`,
a `for` over the channel, a `recv` in any block a receive may sit in. It needs
no new statement, no new park and no gate or emitter arm in either backend: the
receive is the channel receive both backends already lower in every context,
and taking the channel is two `@native` rows (`catch`, `release`, each
`(ch, int(sig))`) over `velo_stop_signal_listen` / `_unlisten`
(`velo/stop_signal.h`), the one C function both backends call. The row's
argument kind `VELO_NAT_ARG_CHAN_INT` passes the `struct velo_chan *` both
backends already hold, and the signal's number as an `int`; the checker admits
the channel only for a plain `Chan[int]`. `catch(ch, sig)` takes a channel the
program made and returns whether it took: False with no stop-signal
arrangement installed (an embedder, `--emit-lib`, `--debug`), where the signal
is the host's. `catch_interrupts` / `release_interrupts` are its INT forms.

**The rules, each with its reason.**

- **SIGINT and SIGTERM** (Windows' Ctrl-C and Ctrl-Break). SIGHUP and the
  console's close stay stops for now (HUP is `docs/os-api-design.md`'s S8; a
  close ends the process about 5 s later whatever is done with it). This rule
  once read "only SIGINT", because SIGTERM is how a supervisor or `kill` ends a
  program. DEC-OS-5 reverses it: a supervisor sends SIGTERM to ASK for a stop
  and holds SIGKILL for the end, so a server that drains before it goes is
  what the supervisor wants, and the next rules keep a program that does not
  answer stoppable.
- **To every channel taking it that holds no value.** A program that has
  received the last Ctrl-C is listening; each channel, so each task that took
  one, hears every Ctrl-C. Several receivers on ONE channel share it as any
  channel's receivers do: one takes each value.
- **A SIGTERM that finds every channel taking it still holding the last one
  is the default stop** (TERMINATE, defers, the drain budget, 143), not an
  instant exit: TERM means "stop gracefully", and a deaf program still gets its
  defers. No runtime timer bounds a taken SIGTERM: the sender holds the bound
  (systemd `TimeoutStopSec`, Kubernetes `terminationGracePeriodSeconds`,
  Docker `--stop-timeout`) and follows with SIGKILL; a program that wants its
  own wraps its drain in `with Domain(25s)`.
- **A Ctrl-C that finds every channel still holding the last one ends the
  process at once, status 130**, printing nothing, as #880's second signal
  does. A program that is not receiving is stuck or was never going to
  answer, and must stay killable. The runtime cannot see a task parked on a
  channel (no park kind records it, and a cancelled receiver leaves the
  channel's wake future pending), so the channel's length is the observable
  answer: a program that never received the first is killed by the second; one
  that received it and then stopped receiving, by the third. A receiver that
  has been woken but has not taken the value yet still holds it, so two
  Ctrl-Cs in quick succession end the process at once, as section 10's second
  signal does. A channel that carries other values besides is judged the same
  way: anything queued counts as unreceived.
- **The channel goes with its task.** A channel is freed with the pool of the
  task that minted it (`interrupts()` mints in the caller's), and
  `chan_free_one` withdraws it first. When the last one is gone, Ctrl-C is the
  default stop again. `release_interrupts` withdraws one sooner, and so does
  closing it (`velo_chan_close` withdraws it at its last endpoint).
- **A stop under way is not interrupted.** Once a stop runs, the handler's
  second-signal exit (section 10) comes first, and `velo_stop_signal_listening`
  answers false, so the engines leave as a stop says.

**SIGUSR1 (POSIX; `Signal.USR1`, gitea #2215).** The conventional "reopen
your log" of a server under logrotate. It is never a stop, so its rules are
simpler. Its handler (`stop_signal_on_usr1`, which posts the Linux number 10
whatever the platform calls it: 30 on macOS) is set only while a channel
takes it, from the first `velo_stop_signal_listen` to the last withdrawal or
the end of the run, and only over the default action; a program that takes
none keeps that default, which ends the process. So a program must take it
before anything may send it (first thing in `main`, before a server opens
its log). Heard, it goes to its channels like the others; one no
channel hears (each still holds the last) is dropped, since a reopen is
already pending; during a stop it is neither a second signal nor anything
else. Windows has no SIGUSR1: `catch` answers False there.

**The mechanism, and what it does not do.** The handler is unchanged: one byte
to the self-pipe. The listener table is keyed by signal, one entry per
(channel, signal) pair, so one channel may take both. The watcher, before the
taker, offers a signal to the channels taking it under the listeners' lock
and `g_engine_lock` (so no send reaches a
torn-down scheduler) with `velo_chan_send_raw`, which is safe from a thread
outside the runtime: the ring is spinlocked and the receiver's wake is a
remote future resolve, which signals the receiver's home. A channel's free
takes the same lock (`velo_stop_signal_unlisten_all`, every signal the
channel takes), so a send never meets a freed cell.

A program parked on nothing but that receive must not take the idle exit, and
must not poll either. While a channel listens (`velo_stop_signal_listening`):

- the pairless engine with a task parked on a future blocks in
  `velo_scheduler_io_wait_wakeup`, a poll of its wakeup pipe alone, which the
  remote resolve writes; its timer nap does the same, bounded by the timer, so
  a Ctrl-C does not wait out a `sleep` beside it;
- a termination group is not declared quiescent (`velo_termination_detect`):
  its members stay passive, and the resolve's `velo_termination_notify` wakes
  the receiver's member;
- a dedicated engine's cond wait is already broadcast by the resolve.

This holds whatever the parked tasks wait on, not only the interrupt
channel: while a channel listens, no run is reported deadlocked and the
quiescence hook does not fail the calls queued on a returned resource. A
program stuck elsewhere then waits for a signal: its first Ctrl-C lands
unread, the second exits 130, and SIGTERM stops it. Narrowing the keep-alive
to a channel with a receiver parked on it needs the runtime to see that park,
which it cannot (above).

No loop polls for a Ctrl-C anywhere; the one bounded nap left is the existing
fallback of a scheduler whose wakeup pipe failed to open.

**Pins.** `tools/stop_signals.sh` (ctest `stop_signals`), both backends: a
program answers Ctrl-C with status 3 with only its receive parked (signal to the
process, and to its group as a terminal sends it); SIGTERM and SIGHUP still
stop it; the second unreceived Ctrl-C exits 130 at once with no defer run
(`stop_int_deaf`); the listening task ends and the next Ctrl-C is the default
stop (`stop_int_gone`); eight listeners on four schedulers all hear one Ctrl-C
(`stop_int_cores`, also a `tools/tsan_cores.sh` row on both backends). A
program that takes SIGTERM drains and returns 0 with only its receive parked,
and an untaken Ctrl-C still stops it (`stop_term_take`); a second unread
SIGTERM is the default stop, its defer run, 143 (`stop_term_deaf`); eight
channels on four schedulers, each taking INT and TERM, all hear one SIGTERM
(`stop_term_cores`, also a `tools/tsan_cores.sh` row on both backends);
an untaken SIGUSR1 keeps its default action (138), a taken one arrives twice
by its number and stops nothing, SIGTERM still stops a program that takes it,
and a released one is the default again (`stop_usr1_*`, `stop_sleep USR1`);
`tests/unit/test_stop_signal.c` holds the table's per-signal entries and
release. The `stop_signals` group of `tests/system/run_tests.py` runs the
first Ctrl-C row under wine, the Windows console Ctrl-C arm, and on Windows
itself sends Ctrl-Break (velo's SIGTERM) to a fixture's own process group:
untaken it is the stop, 143, taken it is `stop_term_take`'s 0.
`tests/lang_cases/codegen/46_signals.velo` takes, parks on and releases the
channels in every block context on both backends.

