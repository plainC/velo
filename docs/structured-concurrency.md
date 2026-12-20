<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Structured Concurrency: Spawn / Join (Nurseries)

How a parent task spawns child tasks and **blocks** until they all finish — a join
barrier — instead of polling each child's done-flag every scheduler slice. This is
the sanctioned spawn/join pattern; it is a thin layer over the existing task,
messaging, and reference-counting primitives.

- **Public API:** [`include/velo/nursery.h`](../include/velo/nursery.h)
- **Implementation:** [`src/velo/core/nursery.c`](../src/velo/core/nursery.c)
- **Worked example:** [`tests/integration/test_nursery.c`](../tests/integration/test_nursery.c)
- **Builds on:** the mailbox-consumer pattern ([`docs/mailbox-consumer.md`](mailbox-consumer.md)).

> **Scope.** Blocking **spawn/join** (Phase 1) and cooperative **cancellation**
> (Phase 2 — terminating outstanding children when the scope closes, the defining
> "nursery" guarantee and the basis for `domain.velo`'s `with Domain()`) are both
> in. **Failure propagation** (a child failing auto-cancelling its siblings) has
> always been in the C runtime (see [Failure](#failure)); as of 2026-09-06 it is
> also live at the LANGUAGE layer — a `domain.velo` child that faults with no
> explicit `await` now faults the enclosing `with Domain()` at its drain on both
> backends (see `docs/fault-propagation-design.md`). Still deferred: a
> `with`-style scope macro.

## Model

A parent owns a `velo_nursery_t`. It spawns child tasks; each child, when finished,
**sends a completion message** to the parent. The parent — a messaging-tier task —
joins by draining those messages and parking with `VELO_TASK_BLOCK_RECEIVE` until
none are outstanding. Results travel in the completion-message payload, so the
parent keeps no pointers to its children.

The key reuse is **ownership**: `VELO_NURSERY_SPAWN` takes ownership of the child
(queues it, then drops the creation reference), so the child **frees itself** when
it returns `VELO_TASK_SUCCEED` after reporting completion — the scheduler's terminal
`velo_task_destroy` takes the refcount to zero. No parent-side bookkeeping, no leak.

## Roles

- **Parent** — a **messaging-tier** task (`velo_messaging_task_header_t`, so it owns
  a mailbox). It holds a `velo_nursery_t`, spawns children, and runs the join loop.
- **Child** — an ordinary heap task; the **light tier is enough** since children only
  *send*. Each child carries the parent's id (set at spawn) and, as its last act,
  reports its result and succeeds.

## The child

```c
typedef struct {
    velo_task_header_t header;  /* light tier */
    int parent_id;              /* set to velo_nursery_owner_id() before spawn */
    int result;
} child_task_t;

static velo_task_status_t
child_run(velo_task_header_t *self)
{
    child_task_t *c = VELO_CONTAINER_OF(self, child_task_t, header);
    VELO_TASK_ENTRY_2(self, READY, YIELD);
READY:
YIELD:
    /* ... do the work, yielding cooperatively ... */

    /* Report completion (retry on a yield if the parent mailbox is transiently
     * full — rare). Then succeed; the runtime frees this task. The return value
     * is join-critical: dropping a false leaves the parent parked forever. */
    if (!velo_subtask_complete(self, c->parent_id, &c->result, sizeof c->result))
        VELO_TASK_YIELD(self);
    VELO_TASK_SUCCEED(self);
terminate:
    /* Cancelled (see "Cancellation"): the runtime routes us here. Report a final
     * (cancelled) completion so the parent's join still accounts for us, then
     * succeed. The terminate: phase cannot yield-retry, so this send is
     * best-effort — keep outstanding ≤ mailbox capacity. */
    {
        int cancelled = -1;  /* a marker your collect callback recognises */
        velo_subtask_complete(self, c->parent_id, &cancelled, sizeof cancelled);
    }
    return VELO_TASK_STATUS_SUCCESS;
}
```

## The parent

Bind the nursery once (this also registers the parent so children can address it),
spawn the children, then run the join loop. The join is the standard
mailbox-consumer drain + `BLOCKED_RECEIVE` park, sequenced with `user_state`:

```c
typedef struct {
    velo_messaging_task_header_t header;  /* messaging tier — owns a mailbox */
    velo_nursery_t nursery;
    /* ... children to spawn, result accumulators ... */
} parent_task_t;

VELO_TASK_STATES_2(P_SPAWN, P_JOIN);

static velo_task_status_t
parent_run(velo_task_header_t *self)
{
    parent_task_t *p = VELO_CONTAINER_OF(self, parent_task_t, header.base);
    /* Declare the kinds this task may spawn; VELO_NURSERY_SPAWN enforces it. */
    static const velo_task_spawn_t parent_spawns[] = {
        {"child", child_run, {0, 1, 0}},
    };
    VELO_TASK_INFO(0, 1, 0, "parent", "Nursery owner",
                   .flags = VELO_TASK_FLAG_SPAWNS_TASKS | VELO_TASK_FLAG_MESSAGING,
                   .spawns = parent_spawns, .spawn_count = 1);
    VELO_TASK_ENTRY_1(self, READY);     /* a completion wake re-enters READY */
READY:
    VELO_TASK_READY_ENTER_2(self, P_SPAWN, P_JOIN);

P_SPAWN_label:
    for (each child) {
        child->parent_id = velo_nursery_owner_id(&p->nursery);
        VELO_NURSERY_SPAWN(&p->nursery, &child->header);
    }
    self->user_state = P_JOIN;
    /* fall through */

P_JOIN_label:
    VELO_NURSERY_JOIN(&p->nursery, self, collect_cb, p);  /* drain + park until done */
    VELO_TASK_SUCCEED(self);                               /* all children joined */
terminate:
    return VELO_TASK_STATUS_SUCCESS;
}
```

`VELO_NURSERY_JOIN` is the canonical join barrier: it drains completions (through
your callback) and, while any child is still outstanding, parks with
`VELO_TASK_BLOCK_RECEIVE` — so it **returns from the `run_fn`** like any other
`VELO_TASK_*` suspension macro, and the runtime re-enters `P_JOIN_label` on each
completion until none remain. Use it only at a phase label the coroutine re-enters
(set `user_state` to the join phase first, as above). It wraps the contract you'd
otherwise hand-write:

```c
P_JOIN_label:
    velo_nursery_drain(&p->nursery, self, collect_cb, p);  /* copy results out */
    if (p->nursery.outstanding > 0)
        VELO_TASK_BLOCK_RECEIVE(self);  /* park; the runtime wakes us on a completion */
    /* ...all joined... */
```

Write that loop by hand (rather than the macro) only when you must **interleave**
work between the drain and the park — e.g. inspecting partial results to decide
whether to `velo_nursery_cancel` (see [Cancellation](#cancellation)).

`velo_nursery_init` must run before the spawn phase (the test does it during setup,
right after `velo_messaging_task_header_init`). `velo_nursery_drain` follows the
mailbox-consumer contract exactly — it copies each payload out via your callback,
discards the slot, and frees the heap-owned envelope — so you never alias envelope
memory across the park.

## Cancellation

A nursery can **terminate its outstanding children** — when the scope is aborting,
or simply when the parent decides it has what it needs. Call `velo_nursery_cancel`
from the parent's `run_fn`:

```c
velo_nursery_cancel(&p->nursery);   /* signal every child to unwind */
/* ... then keep running the same drain + BLOCKED_RECEIVE join loop ... */
```

**Cancellation joins — it does not abandon children.** `velo_nursery_cancel` only
*requests* termination; the parent must keep draining and parking until
`outstanding` reaches 0, exactly as for a normal join. A cancelled child runs its
`terminate:` label (its cooperative cleanup point), reports a final completion, and
self-frees — so the existing join loop naturally drains to completion.

How it works, and why it is race-free:

- Children are **light tasks with no mailbox**, so they cannot be addressed by a
  data message (`velo_task_send` rejects a mailbox-less target). Instead the nursery
  uses a **control signal** (`velo_task_signal(child_id, VELO_TASK_SIGNAL_TERMINATE)`),
  which is **applied on the child's home scheduler thread** — flipping its
  (non-atomic) state to `TERMINATING` without a data race. A queued child is routed
  to `terminate:` on its next dispatch; a parked one is re-queued first.
- `VELO_NURSERY_SPAWN` **registers** each child (so it is addressable by id) and
  records the id. `velo_subtask_complete` **unregisters** the child the moment its
  completion is delivered — *before* it self-frees — so a `velo_nursery_cancel` that
  races a just-finished child finds its slot already `NULL` and safely no-ops.
- Children stay on the parent's scheduler (queued `READY`; work-stealing only steals
  `INIT` tasks), so cancellation is always the **local** signal path. The cross-core
  signal path exists and is tested, but the nursery does not depend on it.

A child's `terminate:` label is shown in [The child](#the-child) above: report a
(cancelled) completion, then `return SUCCESS`. Because the terminate phase cannot
yield-retry a full mailbox, keep `outstanding ≤ mailbox capacity` (you already do —
see below).

## Failure

A child that **fails** aborts the scope: the first failure latches
`velo_nursery_failed(&nursery)` and **cancels the remaining siblings** (failure
propagation, like Trio/`errgroup`). The join still completes — the cancelled
siblings unwind through their `terminate:` path as usual — and the owner reacts to
the failure *after* the join:

```c
P_JOIN_label:
    VELO_NURSERY_JOIN(&p->nursery, self, collect_cb, p);
    if (velo_nursery_failed(&p->nursery)) {
        /* a child failed; siblings were cancelled, scope is aborting */
    }
    VELO_TASK_SUCCEED(self);
```

**`domain.velo`'s `with Domain()` is exactly this owner** (2026-09-06): its drain
now snapshots `velo_nursery_failed` and, if set, raises a runtime fault in the
enclosing task — so a language-level child that faults with no explicit `await`
aborts the scope (siblings cancelled) and faults the parent, the same as an
awaited child already did. The seam that lit it up was the child's terminal
status: a faulted, non-cancelled `domain.velo` child now returns
`VELO_TASK_FAIL` (both backends) instead of the unconditional `SUCCESS` that had
kept this whole mechanism dormant for language programs. See
`docs/fault-propagation-design.md`; a `d.cancel()`/deadline-cancelled child stays a
non-failure by design.

A child reports failure in one of two ways:

- **Just return `VELO_TASK_FAIL`** (or fail an illegal-state/abort). You don't have
  to do anything special — the scheduler's terminal path notifies the owner with a
  *failure* completion and unregisters the child. This is the safety net: an
  **uncaught** failure can neither hang the join (the owner is always told) nor leak
  the child's registry slot (it's always unregistered).
- **`velo_subtask_fail(self, parent_id, err, size)`** — the cooperative form, when
  you want to attach an error payload (delivered to the owner's `on_done` with
  `ok == false`). Same join-critical return contract as `velo_subtask_complete`.

How it works: at spawn each child gets a `report_to` back-link (the owner's registry
id). The scheduler's terminal switch calls `velo_task_notify_owner(child, ok)` before
freeing the child — sending a DONE/FAIL completion and unregistering it — *unless* the
child already reported itself (`velo_subtask_complete`/`_fail` clear `report_to`, so
there's no double-report). The link is an **id, not a pointer**, so it stays safe even
if the owner is already gone (the notify just finds an empty registry slot). The
`on_done` callback's `ok` flag distinguishes a successful child from a failed one.
And because the registry recycles ids, the link carries a **generation**: at spawn
the child records the owner slot's generation (`owner_gen`), and delivery checks it —
a report aimed at a slot that has since been recycled to some unrelated task is
refused rather than delivered to the stranger.

## Rules and limits

- **The parent's mailbox is nursery-dedicated** — the join loop treats every
  completion-typed message as a child completion. Don't mix other protocols into the
  same task's mailbox.
- **Outstanding ≤ mailbox capacity** (`VELO_CONFIG_MBOX_CAPACITY`, 1024) so
  completions never drop — including the cancelled completion a child sends from its
  `terminate:` path, which cannot yield-retry. `velo_subtask_complete` returns `false`
  only if the mailbox is momentarily full; on the normal path the child retries on a
  yield.
- **Results are small** — they ride in the message payload (≤ `VELO_CONFIG_PAYLOAD_MAX`,
  128 bytes). Larger results need a different channel (out of scope here).
- **Children are heap tasks owned by the nursery.** Initialise with
  `velo_task_header_init`; do not free a spawned child yourself — it frees itself on
  completion. (Verified leak-free under AddressSanitizer.)
- **Owner cleanup.** A nursery owner is registered in the global task registry;
  call `velo_nursery_fini(&n)` when the parent is torn down so its slot is reclaimed
  (the symmetric counterpart to `velo_nursery_init`).

## Cross-core

`velo_nursery_init` binds the owner's home to the scheduler it is set up on. A
child spawned with `velo__nursery_spawn` stays on that scheduler; one spawned with
`velo__nursery_spawn_on(nursery, child, sched)` (gitea #447 S0) is PLACED on
`sched` — queued READY there, never stolen — and the owner still joins it.

**Completion is a credit, not a message** (gitea #447 S0, DEC-447-3). A child
that simply ends (SUCCEED, FAIL, a cancelled child reaching its terminate) is
accounted through its nursery's atomic `velo_credit_block_t` counters and its
own `velo_credit_record_t` (task_pipeline.h): the child's terminal path moves
the record and bumps the counter from whatever core it ran on, and the owner's
`velo_nursery_drain` settles against the counters after walking its mailbox.
Only a COOPERATIVE report (`velo_subtask_complete`/`_fail`, payload-carrying) is
still an envelope. The old shape — every ending a `velo_task_send` envelope —
LOST completions across cores (a 64-slot bus lane refuses when full; 2000-3000
children measured hundreds of dropped reports and a join that hung forever,
docs/multicore-runtime-design.md §2.4). The owner's wake is a hint: a direct
wake on the local path, and remotely a coalesced node on the home scheduler's
`credit_hints` stack plus `velo_scheduler_wake` — the ONE named wake helper
(work cond + wakeup pipe + `velo_termination_notify`), shared with
`velo_task_send` and `velo_task_signal`. Cancellation across cores stays the
control signal via `velo_task_signal` (stamped onto the home scheduler's inbound
bus, applied by its `dispatch_inbound` — `test_signal_terminate_cross_core_via_bus`
in [`tests/unit/test_pipeline.c`](../tests/unit/test_pipeline.c)); its lane CAN
still fill under a cancel storm (gitea #449 B / #447 S2 own that edge).

The multi-scheduler completion case is pinned by
[`tests/integration/test_nursery_cross_core.c`](../tests/integration/test_nursery_cross_core.c):
3000 placed children over 7 remote cores and over all 8 (local and remote
credits interleaved on one scope), every completion counted and faults exact;
and one placed child faulting cancels six placed sleepers across cores, with
the join closing at the fault rather than at their timers.
