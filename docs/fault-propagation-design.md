<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Fault propagation for structured concurrency — design of record (DEC-FP)

**DESIGN ROUND (2026-09-06). ALL DEC-FP-\* RULED (user, 2026-09-06):
DEC-FP-2 = (i) terminal-status flip; the other eight accepted as
recommended.** (DEC-FP-3 amended 2026-10-12, gitea #407: a sibling's fault
no longer cuts a sync call in flight.) No R-entry needed and no slice 4 (both were DEC-FP-2(ii)-only).
The slice ladder in §5 is authorized, FP-S1 (the core, both backends) first.
The user ruled the DIRECTION earlier (fix it **generally** — a child fault
propagates to the parent scope at the Domain/nursery drain, and parallel-for
inherits it through its desugar; a narrow parallel-for special case was
explicitly rejected). This round designs the general mechanism and surfaced the
semantics decisions.

## 1. The problem (confirmed, measured this round)

A spawned child that FAULTS (a runtime fault: div-by-zero, index
out-of-range, a `!`-propagated failure that reaches the entry) with **no
explicit `await`** has its fault **silently dropped on BOTH backends**: the
parent's `with Domain()` implicit drain joins the child and proceeds as if
nothing happened. Re-measured against HEAD (646403f4) with `tools/parity.sh`:

- **Bare spawn, no await** — `spawn boom(0) inside d` where `boom` divides by
  its argument, then `print("survived")` after the block:
  `PARITY ok (both 'survived\n7', rc=0)`. The fault vanishes on both backends
  identically, so the parity suite is structurally blind to it.
- **Parallel-for body fault** — `out: Array[I64] = parallel for i in
  range(5): 100 // (3 - i)`, then printing `out[0]` and `out[3]`:
  `PARITY ok (both '33\n0\n0', rc=0)`. Slot 3's child faults mid-body, its
  store never runs, and the calloc'd **0 is read as the program's answer** —
  silent wrong data, the sharpest form.
- **Control: the explicit await path is fine** — `y = await h` on the same
  faulting child: `velo: awaited.velo:11:9: runtime error: awaited task
  failed`, exit 1, on both backends. The gap is exactly and only the
  implicit-drain / no-await path.

`docs/structured-concurrency.md` (the scope note, ~line 16) records this as
"Still deferred: failure propagation" — **at the language layer**. The census
below shows that at the C-runtime layer it is NOT deferred: it shipped, and
it has been sitting dormant under the language for the reason in §2.1.

## 2. Census — the argument of record (grounded, file:line)

### 2.1 Where the fault dies: the child's terminal status, both backends

The nursery learns a child's disposition from the scheduler's terminal
switch: `VELO_TASK_STATUS_SUCCESS` → `velo_task_notify_owner(task, true)`;
`VELO_TASK_STATUS_FAILURE` → `velo_task_notify_owner(task, false)`
(`src/velo/core/scheduler.c:1387-1400`). The notify is one payload-less send
of `VELO_TASK_DONE_MSG_TYPE` / `VELO_TASK_FAIL_MSG_TYPE` to the owner
(`src/velo/core/task_pipeline.c:1254-1264`).

**Both backends' spawned children return SUCCESS unconditionally, faulted or
not:**

- **VM**: `lang_vm_child_finish` settles the result future — `velo_promise_fail`
  when `ch->vm.status != VELO_SUCCESS` (`src/velo/lang/vm.c:6326-6327`) —
  and then `return VELO_TASK_STATUS_SUCCESS` always, with the posture stated
  in so many words: *"A spawn child always has a result future, so its
  failure travels through that future (above) and the task itself reports
  SUCCESS"* (`vm.c:6369-6372`; same posture named at `vm.c:6279-6281`).
- **Native**: the emitted child epilogue fails the future when
  `velo__t->velo__status != VELO_SUCCESS`
  (`src/velo/lang/codegen_async.c:7377-7397`) and then emits
  `return VELO_TASK_STATUS_SUCCESS;` (`codegen_async.c:7564`).

So a faulted child's DONE completion arrives at the drain with `ok == true`,
and the fault exists **only in the result future** — which only an explicit
`await`/`select` ever reads. This "future is the failure channel" posture was
a deliberate design for the awaited path; the un-awaited path was simply
never wired.

**And no language drain reads the failure latch.** A repo-wide grep finds
zero `velo_nursery_failed` reads outside `src/velo/core/` and its tests: the
VM's `VELO_OP_DOMAIN_JOIN` drains with `velo_nursery_drain(&closing->nursery,
…, NULL, NULL)` and pops the scope (`vm.c:5201-5245`); the native
`emit_domain_drain_join` emits `velo_nursery_drain(…, NULL, NULL) > 0` and
falls through to the pool frees and `velo_nursery_fini`
(`codegen_async.c:5711-5857`).

### 2.2 How `await` propagates a fault today (the mechanism to generalize)

- Child fault → `velo_promise_fail(future, status)` (VM `vm.c:6327`; native
  `codegen_async.c:7384-7385`).
- Parent await → `velo_future_failed(f)` → **runtime fault in the parent**:
  VM `rc = velo_future_error(f); msg "awaited task failed"; goto done`
  (`vm.c:5062-5066`; the select arm identically at `vm.c:5100-5104`); native
  `if (velo_future_failed(…)) { *velo__err = velo_future_error(…); }` +
  `emit_fault_bail_goto` (`codegen_async.c:3192-3208`).
- A **cancelled** child instead BREAKS its future (`velo_promise_break`,
  VM `vm.c:6325`, native `codegen_async.c:7368-7373`), and a later await on
  it takes the same failed arm — cancellation surfaces only if awaited.

Note the classification that already exists at this seam and that the design
leans on: a **typed `fail e`** from a `-> T ! E` child is an *ordinary return
of the error value* — child status stays `VELO_SUCCESS`, the future is
FULFILLED with the error union, and the awaiting parent handles it as a value
(`vm.c:6285-6303`'s generator note states the predicate; the corpus pins it —
`grandchild_failure_reaches_its_owner`, `tests/lang_cases/vm.velo:744`,
matches `Boom(c)` out of an awaited child). A **runtime fault** is
`status != VELO_SUCCESS` → future FAILED → the awaiting parent faults. The
status field cleanly separates "error as value" from "task-kill" on both
backends already.

### 2.3 The C runtime already HAS failure propagation — dormant

`velo_nursery_drain` → `velo_nursery_credit`: *"the first failed child
latches `failed` and cancels the remaining siblings"* —
`if (!ok && !nursery->failed) { nursery->failed = true;
velo_nursery_cancel(nursery); }` (`src/velo/core/nursery.c:655-661`);
`velo_nursery_failed` is the latched read, stable until fini
(`include/velo/nursery.h:404-410`); the whole contract is documented in
`docs/structured-concurrency.md` §Failure and **pinned at the C level** by
`test_nursery_uncaught_failure_propagates` /
`test_nursery_cooperative_failure_propagates`
(`tests/integration/test_nursery.c:769,791`).

This machinery has never fired for a language program, because §2.1: no
language child ever delivers `ok == false`. **The general fix is therefore
two small seams, not a subsystem**: (a) make a faulted language child's
completion say so; (b) make the language drains read the latch the runtime
already maintains.

### 2.4 What "propagate to the parent scope" means

A runtime fault in Velo is an **uncatchable task-kill**: `try`/`except` were
REMOVED from the language (`docs/lang/ref-08-deriveiter-a-derived-traversal.md:846` — "Exceptions —
REMOVED… parse errors"), and typed errors are values. So "the parent scope
observes the child fault" can only mean: **the parent task itself faults at
the join**, exactly as if a statement of its own had faulted there — which
then propagates transitively: a spawned parent's own fault fails ITS result
future and (with this fix) its own completion, so a grandparent's drain or
await observes it in turn; a top-level `main` prints the positioned runtime
error and exits non-zero (VM: the `done` path, as the awaited repro shows;
native: the driver's `runtime error` + non-zero,
`tests/system/codegen_driver.c:96-107`).

A **non-fallible parent needs nothing**: this is not a `T!E` and touches no
signature. Both fault surfaces already exist in every relevant parent: the
VM's `rc`/`goto done`, and the native `*velo__err` latch, which is threaded
program-wide whenever a spawn exists (`node_has_fallible` counts
`VELO_AST_SPAWN`, `src/velo/lang/codegen.c:8604` + ~8643, applied
program-wide at 8748) — so every Domain-owning task can raise.

The parent's own unwind after the raise is the shipped #66 machinery: VM
`goto done` → `lang_vm_unwind` cancels every open scope, joins (parking if
needed), settles its own future with the real status (`vm.c:5936-6019`);
native `*velo__err` → `emit_fault_bail_if_latched`/`goto` → terminate, which
cancels + joins open scopes (`codegen_async.c:602`, the drain-join's own
guard at 5729). Nothing new is needed above the raise.

### 2.5 Sibling handling — canonical cancel-and-join is already built

On the first FAIL credit the runtime cancels the remaining siblings
(§2.3) — the same `velo_nursery_cancel` the language's `d.cancel()` verb
(`compiler.c` DOMAIN_CANCEL → `vm.c:5199`) and the Domain deadline's expiry
already drive, both shipped and pinned. The cancelled siblings unwind
through the async-terminate machinery (`docs/async-terminate.md`): their
`terminate:` may park (an owner-child joins its grandchildren —
`child_faults_inside_its_domain`, `tests/lang_cases/vm.velo:782`, pins
exactly that shape), they BREAK their futures, report a completion, and the
join completes. **Cancellation still joins**, so the drain loop the parent
is already parked in runs to zero unchanged.

Cost of the canonical semantics: **zero new machinery**. The alternative
(let siblings finish, then propagate) would require ADDING suppression code
to `velo_nursery_credit` — more code for less promptness.

Promptness caveat, stated honestly: the cancel fires when the FAIL is
**credited by a drain**, i.e. when the parent runs its join (or an exit
drain). A parent parked mid-block awaiting a *different* child wakes on the
FAIL message, but its await re-park does not drain — the cancel then waits
until that await resolves or the block exits. Propagation point = the drain,
not a preemption. (Same promptness the C-level nursery has today.) The
cancel also spares a SYNC CALL in flight (gitea #407, DEC-FP-3's exception):
the owner is suspended in it, so the fault waits for the owner's next await
of the failed child or the join.

### 2.6 Multiple faults

First-observed wins: the latch is once-only and the cancel fires once
(`nursery.c:658-661`); later FAIL completions still credit the join but
re-latch nothing. Each child's own future still carries its own specific
error for any await. Terminal FAIL reports carry **no payload**
(`task_pipeline.c:1262-1264`), so with the recommended mechanism the parent
raise is a generic runtime fault, not the child's specific code (§4
DEC-FP-8).

### 2.7 Interaction with the deliberate leaks / abandon path — defused by placement

The give-up edges (shutdown deadline expiry) leak deliberately and abandon
children (`vm.c:5963-6019`; native terminate `codegen_async.c:7251-7284`,
the `velo__joined`-guarded frees at 7439-7509); `velo_nursery_abandon`
zeroes tracking (`nursery.c:577-598`); `velo_nursery_fini` zeroes the
nursery — **including the `failed` latch** (`nursery.h:108` "latched until
velo_nursery_fini").

The design places the parent raise **after the drain-join completes and the
scope closes normally** (latch snapshotted before fini — the exact
`velo__joined` precedent: *"must be read before velo_nursery_fini, which
ZEROES outstanding"*, `codegen_async.c:7131,7493`). At that point every
child of the scope has joined, the pools/fini ran their ordinary
fall-through edge, and the fault is raised as if the first statement after
the block had faulted. Consequences:

- **No new ownership posture anywhere.** The raise reuses the existing
  post-fault unwind; the give-up/abandon edges are reached only from
  CLEANUP drains (`vm_scopes_drain_all` from `lang_vm_cleanup_join`,
  `vm.c:5936`; the native terminate joins at `codegen_async.c:6384/6831/
  7087`), and **cleanup drains never raise** — the parent there is already
  unwinding, first-fault-wins. They are separate code paths from the one
  drain emitter per backend that gains the check (§2.9), so this falls out
  structurally rather than by a flag.
- A FAIL credited during a cleanup drain still latches and cancels siblings
  — idempotent, since the unwind already cancelled every open scope
  (`vm.c:610-617`).
- Deadline expiry stays a non-fault: expiry cancels the WORK, cancelled
  children complete as DONE (SUCCESS + broken future), the latch stays
  clear, the block completes — "the deadline bounds the WORK, not the
  scope" is untouched. A child that genuinely faulted *before* expiry has
  latched, and the block faults: a fault is a fault.

### 2.8 Parallel-for inheritance

`parallel for` desugars in the front end to result pre-allocation + an
implicit `with Domain()` + a spawn-loop + the implicit drain
(`docs/parallel-for.md` §10.2), so its children are ordinary spawned
children (their tail store simply never runs on a fault) and its join is the
ordinary drain-join. The general fix is the parallel-for fix, verbatim: the
child fault latches, the remaining slot-children are cancelled, and **the
whole binding statement faults the enclosing task** — the result array is
never observable, so the measured `33/0/0 rc=0` becomes a positioned runtime
fault with non-zero exit on both backends.

### 2.9 Both-backends surface — one drain site each, all exit edges covered

- **VM**: every exit edge emits the same `VELO_OP_DOMAIN_JOIN` — the block's
  own end and every escape (`compiler.c:3823` for escapes, `4618` for the
  block) — so one check in the DOMAIN_JOIN arm (`vm.c:5201-5245`) covers
  fall-through, `return`, `break`/`continue`, nested scopes.
- **Native**: both drain call sites go through the ONE emitter
  `emit_domain_drain_join` — the block end (`codegen_async.c:6068`) and
  `emit_domain_exit_joins`' per-level escape joins (`codegen_async.c:5904`)
  — so one emission covers every edge, and the cleanup joins (different
  emitters, §2.7) are excluded by construction.
- **Child side**: one finish path each — `lang_vm_child_finish`
  (`vm.c:6283-6373`, the unwind path at 6388 flows through it) and the
  emitted spawned-child epilogue (`codegen_async.c:7350-7564`).

A FAULT outcome is **parity-pinnable** (exit code + stdout — the repros
above are the cases); sibling-cancellation *timing* is not (the cancellation
memory's standing rule) and gets unit/VM-level teeth instead.

## 3. The design

Two seams per backend, both tiny; everything else is the runtime's shipped
machinery lighting up.

**(a) The child reports its fault.** A spawned child whose body ended with
`status != VELO_SUCCESS` **and** that was not cancelled returns
`VELO_TASK_STATUS_FAILURE` from its `run_fn` (mechanism alternatives in
DEC-FP-2). The scheduler's terminal switch then sends the FAIL completion it
was built to send (`scheduler.c:1395-1400`). The result future is settled
exactly as today (fail/break/fulfill), so every awaited path is unchanged.
Predicate, identical on both backends:
`spawned && status != VELO_SUCCESS && !cancelled` — a typed `fail` has
status `VELO_SUCCESS` (it is a value) and keeps reporting DONE; a cancelled
child keeps reporting DONE (cancellation is not failure). `main` is not a
spawned child and is untouched.

**(b) The drain observes the latch and the parent faults.** In the one
drain-join site per backend, once `outstanding` reaches 0: snapshot
`velo_nursery_failed(&nursery)` **before** fini (the `velo__joined`
precedent), close the scope exactly as today (pool frees, deadline clear,
fini / `vm_scope_pop`), then, if the snapshot is set, raise a runtime fault
in the parent:

- VM: `rc = VELO_ERROR_LANG_RUNTIME; msg = "a spawned task failed";
  goto done;` — the exact shape of the await arm, positioned at the join's
  op like every VM fault.
- Native: emit the snapshot local, and after the fini
  `if (…) { *velo__err = VELO_ERROR_LANG_RUNTIME; goto <fault bail>; }` —
  the exact shape of the await arm's failed check; the terminate path it
  bails to already cancels + joins any OUTER open scopes (#66) and its fini
  / pool frees are idempotent on the already-closed scope (pool free
  resets; fini is documented idempotent).

**What then falls out with no further code:** sibling cancel-and-join on
first fault (runtime, §2.3/2.5, composing with async-terminate because it IS
the `d.cancel()` machinery); first-fault-wins (§2.6); every exit edge, so a
`return` past a faulted scope faults instead of returning (§2.9, DEC-FP-7);
nested Domains (an inner block's raise latches the parent's `velo__err`/rc,
and the outer join's existing fault-bail cancels the outer siblings — fault
cancels, ordinary exit waits, exactly the #66 rule); transitivity up the
spawn tree (§2.4); and parallel-for (§2.8).

**Invariants preserved, stated as test obligations:** awaited fault (raises,
unchanged); awaited typed `fail` (value, unchanged — vm.velo:744); `d.cancel()`
and deadline expiry (no fault, unchanged); owner-faults-first with live
children (cleanup joins, no re-raise — vm.velo:472/782); the give-up edge
(leaks deliberately, no raise, unchanged).

## 4. Decisions — DEC-FP-*

Each carries this round's recommendation; the maintainer rules.

- **DEC-FP-1 — Propagate as a runtime fault (task-kill) at the drain,
  generalizing the await mechanism.** The parent task faults at the join as
  if its own statement had faulted; uncatchable, transitive, no signature
  requirement on the parent. RECOMMENDED — it is the only propagation
  consistent with exceptions-removed + errors-as-values, and it is exactly
  what the await path already does. Alternative (rejected): synthesize a
  typed error — would force every Domain owner fallible and invent a type
  for an untyped event.

- **DEC-FP-2 — Child→nursery report mechanism: the terminal-status flip.**
  RECOMMEND (i): the faulted child returns `VELO_TASK_STATUS_FAILURE`,
  setting its exception frame first (`VELO_RAISE_EXCEPTION` with the lang
  fault code) so the scheduler's terminal log is truthful. One mechanism —
  the runtime's documented safety net ("just return VELO_TASK_FAIL",
  structured-concurrency.md §Failure) — that cannot hang the join and
  cannot be missed. HONEST COST: `scheduler.c:1396` prints one
  `VELO_CRITICAL` stderr line per faulted child (today: silence, which is
  the bug; parity diffs stdout, so the suite is unaffected — but it is a
  user-visible stderr change). Alternatives: (ii) cooperative
  `velo_subtask_fail` from the child finish with the fault code as payload
  — silent, and the only route to the child's specific code reaching the
  parent's diagnostic (DEC-FP-8), but needs a full-mailbox fallback and an
  `on_done` plumbed through both backends' drains (new emitted-C callback
  surface); (iii) a header bit that flips only the notify boolean while the
  task still returns SUCCESS — silent and small, but muddies the
  task-status contract and spends a header bit. (ii) remains a clean later
  upgrade if the stderr line or the generic code is unwanted.

- **DEC-FP-3 — Siblings: cancel-and-join on first fault (canonical).**
  RECOMMENDED — it is the runtime's existing, C-pinned behavior
  (`nursery.c:655-661`) and costs zero new machinery; the async-terminate
  composition is the shipped `d.cancel()` path, so the feared blow-up does
  not exist. Alternative: let-finish-then-propagate — *more* code (a
  suppression flag in the runtime or a language-side latch bypass), less
  promptness; take it only if partial completion of siblings is wanted, and
  nothing in the tensor-builder use case wants half-cancelled slots more
  than a prompt abort.
  **AMENDED 2026-10-12 (gitea #407, user ruling R1) — one exception: a
  sibling's fault does NOT cut a SYNC CALL in flight.** Natively a plain
  call of a parking callee is an implicit spawn + await (#383), so the
  first-fault cancel used to cancel that implicit child too, and the caller
  blamed its call line ("awaited task failed") where the VM — whose callee
  is frames of the caller, never a child — reported the callee's own fault;
  which one won depended on scheduler hops (a `defer` flipped native's own
  blame). Now the implicit child is spawned through
  `velo__nursery_spawn_sync_call`, which records it as the nursery's
  `sync_call`, and `velo_nursery_credit`'s first-fault cancel spares it
  (`velo_nursery_is_sync_call`, `nursery.c`). A Domain deadline and a cancel
  of the calling task itself still cut it — they go through
  `velo_nursery_cancel`, which spares nothing (#383 stands). The sibling's
  fault surfaces at the owner's next await of that sibling or at the block
  join (§2.5: propagation point = the drain). VM unchanged. Cost: a long
  sync call is not interrupted promptly by a sibling's fault. Pinned by
  `test_codegen_sibling_fault_spares_sync_call`.

- **DEC-FP-4 — A non-fallible parent hosts a propagating child fault:
  yes.** RECOMMENDED — it is a runtime fault (task-kill), not a `T!E`; both
  fault surfaces exist in every spawning parent already (§2.4). No
  alternative is coherent with DEC-FP-1.

- **DEC-FP-5 — Multiple faults: first-observed wins (v1).** RECOMMENDED —
  the runtime latch's existing semantics; each child's specific error still
  rides its own future for awaited reads. Alternative (aggregate /
  ExceptionGroup-style) has nowhere to land in a language with no catch
  surface.

- **DEC-FP-6 — An un-awaited typed `fail` (fallible child, handle never
  awaited): unchanged in v1 — it stays a future-delivered VALUE and is
  dropped if never read.** RECOMMENDED, with the residue stated: this is
  the errors-as-values posture (the child *returned* an error, it did not
  die), and conflating it with a fault would break the awaited-and-handled
  case's siblings (a handled `fail` must not cancel the scope). The
  banked checker diagnostic for a fallible spawn handle that is never read
  SHIPPED (gitea #1456, docs/spawn-failure-design.md): a compile error, with
  `_ = spawn ...` to discard. Alternative: a
  fallible child whose ERROR-half result is never observed also reports
  FAIL — requires "was it awaited" knowledge the child does not have at
  finish time; rejected for v1 on mechanism, not principle.

- **DEC-FP-7 — Fault wins on escape edges.** A `return`/`break` leaving a
  scope whose child faulted raises the fault and discards the in-flight
  value. RECOMMENDED — it falls out of the one-emitter placement (§2.9),
  matches "every exit edge joins" (the escape-join epic), and matches what
  the VM's `goto done` does to `ret_val` everywhere else. Alternative
  (return wins) would need per-edge suppression and makes the fault's
  visibility depend on control flow.

- **DEC-FP-8 — Parent diagnostic (v1): generic.**
  `VELO_ERROR_LANG_RUNTIME`, message "a spawned task failed", positioned at
  the join (VM; native carries position via the fault-site slot and exit
  status, its standing posture — `codegen_driver.c:97` "Native still has NO
  message channel"). RECOMMENDED for v1 since the terminal report is
  payload-less (§2.6); under DEC-FP-2(i) the child's own CRITICAL line
  carries the real cause (code + frame) to stderr. Upgrade path: DEC-FP-2
  (ii) carries the child's code in the FAIL payload and the drains adopt it
  via `on_done`, mirroring the await arm's `rc = velo_future_error(f)`.

- **DEC-FP-9 — Cancellation vs fault precedence.** Two sub-rules, both
  RECOMMENDED as the current flags fall: (a) **cancelled-wins at the
  child** — a child cancelled before/while faulting reports DONE + broken
  future (the existing `cancelled` test order, `vm.c:6308-6325`), so
  `d.cancel()` and deadline expiry never manufacture a scope fault; (b)
  **fault-wins at the scope** — a fault latched before a `d.cancel()` still
  propagates at the join (the latch is already set; suppressing it would
  need new code and would hide a real fault). **AMENDED by DEC-DC-4
  (gitea #154):** (a) now reads "cancelled-wins at the child unless the
  child's cancel-time cleanup itself faults" (`docs/defer-on-cancel-design.md`).

## 5. Slice ladder

The backends move in lockstep inside each slice — a slice that fixed one
backend only would be a shipped silent divergence, the costliest class here.

1. **The core, both backends + parity pins (Opus).** Child terminal-status
   flip per DEC-FP-2 (VM `lang_vm_child_finish` + the unwind finish path;
   native spawned-child epilogue — flip only under
   `spawned && status != VELO_SUCCESS && !cancelled`), the drain-join
   latch-snapshot + raise (VM DOMAIN_JOIN arm; native
   `emit_domain_drain_join`, snapshot before fini, raise after scope
   close). Pins (codegen-parity, rc + stdout): bare-spawn fault (block
   faults, post-block print absent, non-zero exit); parallel-for body fault
   (no `0` slot ever printed); escape-edge fault (`return` inside the
   Domain, fault wins); nested-Domain fault (inner fault, outer cancels);
   and the UNCHANGED set — awaited fault, awaited typed `fail`
   (vm.velo:744 class), `d.cancel()`, deadline expiry, owner-faults-first
   (vm.velo:472/782 stay green). Teeth: neuter the latch read in a scratch
   copy — the new cases must go red. `tools/parity-asan.sh` over the new
   shapes (the fault edge exercises child teardown ordering, exactly ASan's
   class).
2. **Sibling-cancellation + edge teeth (Sonnet).** Deterministic VM-level
   integration case: single scheduler, faulter + long-yielding sibling —
   the sibling's post-loop marker must NOT print and the join must close
   (cancellation timing is not parity-pinnable; unit/integration teeth per
   the cancellation memory). Multi-fault case (two faulters: one raise,
   join closes). Give-up-edge non-interaction (shutdown deadline + faulted
   child: still the deliberate leak, no double raise). A cleanup-drain
   FAIL-credit case (owner faults first, a child then faults during the
   unwind join: one fault reported, no re-raise).
3. **Docs (Sonnet, docs-only ladder).** `docs/structured-concurrency.md`:
   flip the "Still deferred: failure propagation" scope note and document
   the language-layer semantics; `docs/lang/README.md`: a fault-propagation
   paragraph under the Domain section (fault at the join, siblings
   cancelled, typed `fail` unaffected); `docs/parallel-for.md`: a §11 note
   that the silent-slot case is closed by the general mechanism.
4. **(Only if DEC-FP-2(ii)/DEC-FP-8-upgrade is ruled in): payload-carrying
   report (Sonnet/Opus by scope).** `velo_subtask_fail` from the child
   finish with the fault code, full-mailbox fallback to the status flip,
   `on_done` adoption in both drains.

Risk to watch in slice 1: the corpus and `examples/` are green programs, so
no existing case *should* rely on the silent drop — but the ladder is the
verifier, and any case that fails is by definition a program whose fault was
being eaten (fix the case, not the semantics).

## 6. Naming

Under the recommended path (DEC-FP-2(i)) there is **no new public name** —
no R-entry needed. The VM diagnostic string ("a spawned task failed")
follows the existing "awaited task failed" family. If DEC-FP-2(ii) is ruled
instead, the child-side helper (working name `velo_subtask_fail_self`, or
folding into `velo_subtask_fail` with a self-derived owner id) needs a
naming.md R-entry before shipping (naming freeze).

## 7. Opting a scope OUT of this propagation

`with Domain(isolate=True) as d:` (gitea #134, `docs/contained-fault-design.md`)
is a DOMAIN-LEVEL flag that makes `velo_nursery_credit` count a child's fault
instead of latching it and cancelling siblings — the one crediting site this
whole document centers on gains its one exception. Everything else here
(escape-edge priority, cancellation, the give-up edge) is unchanged; an
isolated scope simply never reaches the "abort the scope" branch.
