<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Supervision in the language: the `supervise` stdlib (design round, gitea #74, #1321)

## Current state (2026-12-10): DEC-SUP-1..14 ruled (user, gitea #74); SUP-S1..S6 built (the module, all strategies, `Control`; the C supervisor deleted; the watcher waits on its stop channel with a `select` recv arm)

**What this is.** gitea #74 ("supervision exists in the engine but not at
the language level") with the plan of gitea #1321. The user's ruling
(2026-11-19, #1317) sets the frame: supervision's language story is a
`supervise` stdlib WRITTEN IN VELO on `Domain(isolate=True)`, unblocked by
observing a child's fault as a value; the C `velo_supervisor_t` is reused
under it or deleted, never exposed through `@native`; strategies
one_for_one / one_for_all / rest_for_one; restart types permanent /
transient / temporary; a real sliding restart-intensity window; nesting by
composition; restart counters observable; both backends, parity pins.

**Findings that shape the answer (sections 1 and 2).**
- **The precondition holds.** `await h ! TaskFault` tells a crash from a
  normal exit, on both backends, in a binding and in a `select` arm, and a
  deadline cut reads as a fault (code 6). Nothing new is needed from the
  fault model.
- **A prototype module of about 150 lines runs all three strategies, the
  three restart types, a sliding window, escalation and a two-level tree,
  with VM/native PARITY ok** (probes S08, S09). The children are
  values of a PROTOCOL (`Child`, one `run` method) holding channels and
  shared collections. The supervisor is a struct satisfying the same
  protocol, so a tree is composition.
- **The one native gap (a parking protocol method returning `None`) is
  closed by SUP-S1** (`test_lang_codegen_proto_void`).
- **`spawn f(x)` of a function value is refused** ("unknown task 'f'",
  S01), and a lambda crossing a spawn cannot capture a `Chan` (periodic
  probe P3). So children are protocol values, not callbacks.
- **The C supervisor's window is TUMBLING, not sliding** (`supervisor.c:146`, deleted in SUP-S5:
  the count resets when a period has passed since the window OPENED), besides
  the slot left down after a concurrent exit (`docs/supervision.md`), a
  16-slot static cap, C factories and no consumer. Recommendation: delete it.

**Recommendations in one paragraph.** A module `supervise` with a
protocol `Child` (`def run(self) -> None`), a `ChildSpec(child, restart,
name)`, enums `Restart` and `Strategy`, a struct `Supervisor(name,
children, strategy, max_restarts, period)` that is itself a `Child`, and
the task `supervise.run(s)` to spawn. Each start gets a fresh copy of the
spec's value. Each child runs under a watcher in its own isolated scope;
exits arrive on one channel tagged with a start generation; the group
strategies are a two-phase stop-then-restart that loses no concurrent
exit (a member's is absorbed, an outsider's queued). Too many restarts stop the children in reverse start
order and `fault(...)`, which the parent observes as a `TaskFault`.
Restarts log one WARNING each; counters go to an optional shared dict.
(DEC-SUP-1..14, section 9.)

**Slices (section 7):** S1 void protocol dispatch; S2 the module, ONE_FOR_ONE;
S3 group strategies; S4 counters, ordered stop; S5 docs, delete the C
supervisor; S6 (after a `recv` select arm) one task fewer per child.

**As built (SUP-S2) where it differs from section 4:** the log lines go to
the `supervise` logger (`WARNING:supervise:<name>: restarting ...`). User
docs: docs/lang/supervise.md.

**Next slice reads:** sections 3, 4 and 7, then the DEC it builds.

---

## 1. Census

### 1.1 What exists

| Piece | Where | What it gives a supervisor |
|---|---|---|
| `Domain(isolate=True)` | contained-fault-design.md, README | a child's fault is counted and logged, never cancels siblings, the join never raises |
| `await h ! TaskFault` | error-model.md "The proposed model", gitea #1318 | crash vs normal exit as a VALUE: `TaskFault(name, text, code, line, spawn_line)` or the result; a `select` arm takes it too |
| deadline as a fault | gitea #13 S4 | a child cut by its Domain's deadline reads as `TaskFault` code 6 |
| `d.cancel()` | README | stops every task in a scope; each child's `defer`s run (defer-on-cancel-design.md) |
| `fault(msg)` | `docs/lang/ref-02-diagnostics-error-warning-note.md`, "Faulting on purpose" | how a supervisor escalates: its owner sees a `TaskFault` |
| protocols | README | heterogeneous children behind one method, holding channels |
| `shared Dict[K, V]` | gitea #68 | counters a program can read while the tree runs |
| `datetime.monotonic_ns()` | stdlib | the clock for the intensity window |
| virtual time | gitea #13 S5, `velo --test` | deterministic window tests (`datetime.monotonic_ns` reads the clock it replaces) |
| C `velo_supervisor_t` | docs/supervision.md | strategies, restart types, a window, nesting; C factories only; no caller outside `test_supervisor` (11 cases) |

### 1.2 What is missing

| Gap | Probe | Disposition |
|---|---|---|
| G1. A parking protocol method returning `None` does not dispatch natively | S07 | SUP-S1 (precondition of the `-> None` signature, DEC-SUP-3) |
| G2. `spawn f(x)` of a function value: "unknown task 'f'" | S01 | not needed: a wrapper task calls the value (S02/S03, parity ok); children are protocol values anyway (DEC-SUP-1) |
| G3. No `h.cancel()` on one child, no `recv` arm in `select` | Erlang/OTP audit (gitea #1317) rows 19, 24 | worked around: a per-start stop channel (section 3.2); since SUP-S6 the watcher receives on it in a `select` recv arm (PT-S6), with no extra task per child |
| G4. `TaskFault.name` and the nursery's contained-fault WARNING name the wrapper (`_run`), not the child | S06 | the supervisor's own line names the child spec (section 3.6); the duplicate nursery line is residue (section 8) |
| G5. A defer cannot wait (defer-on-cancel S0) | | ordered shutdown cannot ride a cancel; it is an explicit stop (DEC-SUP-7) |

**Is fault-as-value complete enough (the #1321 precondition)?** Yes. The
supervisor needs three facts per exit: which child (its own index), crash or
normal (the view), and when (the monotonic clock). The view answers in the
two positions the design uses (a binding and a `select` arm), natively
included (S05, S08). A child stopped by the supervisor is cancelled, not
faulted; the watcher never awaits it after the cancel, so the view's "a
cancelled child still raises" rule is never met.

## 2. Probes

All caged, VM then `tools/parity.sh`, master at 1c789cd8b. Sources kept in
`$VELO_SCRATCH/notes/supervise1-probes/`.

| # | Shape | VM | Native |
|---|---|---|---|
| S01 | `spawn f(attempt) inside d` with `f: (int) parks -> int` | refused: "unknown task 'f'" | same |
| S02 | a wrapper task `call1(f, a)` spawned per restart; `await h ! TaskFault`; fault, fault, ok | 2 restarts, `ok 30` | declines: the direct sync call `keep(worker, 5)` ("a mutable by-ref argument") |
| S03 | S02 with the supervisor spawned instead of called | same | PARITY ok |
| S04 | two children as `protocol Child` values, one holding a `Chan[int]`, run concurrently, restarted per fault | ok | PARITY ok |
| S05 | rest_for_one over three children: one watcher per child, a stop channel each, `select` over the child's `await h ! TaskFault` and a stopper's future | 2 restarts, the later child drained and restarted | PARITY ok |
| S06 | the prototype module (`sup.velo`) with `run(self) -> None`, a two-level tree, escalation by `fault` | the tree runs: inner gives up after 2 restarts each time, top restarts it until its own window is spent and gives up with the nested text | declines: "a protocol method that parks does not dispatch natively yet" (G1) |
| S07 | S04 with `-> None` | ok | declines (G1) |
| S08 | S06 with `run(self) -> int` | identical to S06 | PARITY ok (the whole tree, 30 restarts, nested give-up text) |
| S09 | ONE_FOR_ALL and REST_FOR_ONE through the module, a shared-dict start count, a Domain deadline to end it | one_for_all starts a, flaky, c 3, 3, 3 times; rest_for_one 1, 3, 3 | PARITY ok |
| S10 | `f(period=5s)` for an `int` keyword | 5000 (a duration literal is ms) | |
| S11 | `spawn s.run() inside d` | refused: "spawn needs a named task" | |
| S12 | `spawn sup.supervise(s) inside d`, a module-qualified task | ok | `--why-not-native` clean |

What the probes settle: children as protocol values (S04, S09), a fresh copy
of the spec per start (a start sees the spec's value unchanged: the protocol's
`self` slot refuses a `mut self` method, S09's first draft was refused for
it; natively the spawn copies, the VM may share), escalation and nesting by
composition (S08), the three strategies (S05, S09), and an entry point that is
a module-qualified task (S11, S12).

## 3. The design

### 3.1 Shape of a running supervisor

```
supervise.run(s)            the supervisor task: one plain Domain d
├── _watch(child 0, gen)    one per live child, spawned into d
│   └── Domain(isolate=True)
│       └── _start(child)   the child's start: child.run()
├── _watch(child 1, gen)
└── ...
events: Chan[_Exit]         every watcher reports (index, gen, faulted, text)
```

A watcher `select`s over `await h ! TaskFault` and `case k = recv(ch):`, its
start's stop channel (SUP-S6; before it, a helper task received on the
channel and the watcher awaited that task's future);
whichever settles first, it cancels its own isolated scope and sends one
`_Exit`. The supervisor's loop is `recv(events)`, so it reacts to exits in
arrival order with no polling.

### 3.2 Starts, generations and stops

- **A start** copies the spec's child value (the spawn's deep copy) into a
  new watcher, with a fresh stop channel and the child's generation
  incremented. State a start built is gone at the next start; state that
  must survive lives in what the value SHARES (a channel, a `shared`
  collection, a database), as in S09.
- **Generations** make a late report harmless: an `_Exit` whose
  generation is not the child's current one is dropped.
- **A fresh stop channel per start** keeps a stop sent to a child that had
  already exited from stopping its successor.

### 3.3 Which exits restart what

An exit WARRANTS a restart by the exited child's restart type: PERMANENT
any exit, TRANSIENT a fault only, TEMPORARY never. A warranted exit then
charges one restart to the intensity window (3.4) and the strategy picks the
set:

- **ONE_FOR_ONE:** the exited child.
- **ONE_FOR_ALL:** every child.
- **REST_FOR_ONE:** the exited child and every child started after it.

The group strategies are two phases, as in the C supervisor: stop the
LIVE members of the set, youngest first, one at a time (send on its stop
channel, receive until that child's `_Exit` arrives), then start the set in
spec order (the index in `children`). A TEMPORARY member is stopped with the group and not started
again; the child whose exit triggered the restart is started even if it is
the last one. One warranted exit is one restart, however many children the
set spans.

Whether a group restart starts again a TRANSIENT member that had already
ended normally is DEC-SUP-13, ruled (a): it stays down.

**Exits during the drain are not lost (the C supervisor's documented gap,
`docs/supervision.md` "Concurrent-failure note", deleted in SUP-S5).** While phase one waits
for a stopped child's report, a current-generation `_Exit` of a MEMBER of
the set marks that member not-live at once and charges no restart: phase
one skips it (it is not sent a stop, nor waited for) and the group restart
absorbs its exit. An `_Exit` of a child OUTSIDE the set goes to a pending
list, and marks that child not-live (and down when its exit warrants no
restart) too, so no later drain waits on it; after phase two the loop takes
pending exits before it receives again, each handled as any exit, and one
whose child a later group restart started again is stale and dropped. (Queueing a member's exit instead would
hang phase one: it would later stop that member and wait for a report
already in the list.)

### 3.4 The intensity window

The supervisor keeps the monotonic times of its recent restarts. On a
warranted exit it drops the times older than `period`, appends now, and
gives up when more than `max_restarts` remain: at most `max_restarts`
restarts in ANY interval of length `period`. That is OTP's rule and the
Erlang/OTP audit's row 5. The C supervisor's window resets `period` after it opened,
so with 3 in 5 s it allows three restarts at 4.9 s and three more at 5.1 s.
A pin in SUP-S2 has restarts straddle a period boundary under virtual
time (a `@test` run with `velo --test --both`; `assert_codegen` cases run on
the real clock): the sliding window gives up, a tumbling one would not.

### 3.5 Escalation, ending, shutdown

- **Giving up** (DEC-SUP-5): stop every live child, youngest first, wait
  for their reports, then `fault(f"{name}: gave up ({max_restarts} in
  {period} ms): {last fault text}")`. The owner sees a `TaskFault`; a
  parent supervisor treats it as its child's fault (S08, in the prototype's
  longer wording: `top: restart intensity exceeded after: inner: restart
  intensity exceeded after: bomb`). `TaskFault.text` is cut at 104 bytes
  (ref-07), so the short form matters: a deep tree still loses the end of
  the chain, and the per-restart WARNING lines (3.6) keep the whole of it.
- **Ending** (DEC-SUP-6): `run` returns after a stop request on its
  `control` (DEC-SUP-14), or once no child is live (every child
  TEMPORARY-done or TRANSIENT-done).
- **Shutdown** (DEC-SUP-7): cancelling the scope a supervisor runs in, or
  its deadline, cancels every watcher and child at once; each child's
  `defer`s run, in no order across children. An ordered stop needs a
  request the supervisor receives, since a defer cannot wait (G5): a
  sequential cancel, youngest first, each child's defers done before the
  next is cancelled. A child is never TOLD a stop is coming (`Child` has
  only `run`), so a graceful stop with a grace period needs a way to reach
  it (DEC-SUP-12). A nested supervisor that is stopped is cancelled, so an
  ordered stop does not pass down a tree unless DEC-SUP-12 gives it a path.

### 3.6 Observability

Every restart logs one WARNING: `supervise: <supervisor>: restarting
<child> (<n> in the last <period> ms) after: <text>`; giving up logs one
more. That is the minimum and costs nothing. Counters a program reads
(DEC-SUP-8) go in an optional `shared Dict[str, int]` field: per child
`<child>.restarts`, plus `restarts` and `gave_up` for the supervisor. A
`ps`/`top` column belongs to the task-name work (Erlang/OTP audit rows 14, 40), not
here.

## 4. The API (working names; naming rows from main)

```python
import supervise
from supervise import Child, ChildSpec, Restart, Strategy, Supervisor

struct Fetcher:
    out: Chan[Rate]
    def run(self) -> None:
        """Fetches once a day; a fault is restarted (`periodic`: after PT-S1)."""
        for tick in periodic.every(24h):
            send(self.out, fetch_rates())

task main() -> int:
    """A two-level tree."""
    rates: Chan[Rate] = Chan()
    db = Supervisor("db", [ChildSpec(Pool(cfg), name="pool")],
                    strategy=Strategy.REST_FOR_ONE)
    top = Supervisor("top",
                     [ChildSpec(db, name="db"),
                      ChildSpec(Fetcher(rates), name="fetch"),
                      ChildSpec(Web(rates), name="web",
                                restart=Restart.TRANSIENT)],
                     max_restarts=3, period=5s)
    with Domain() as d:
        spawn supervise.run(top) inside d
        ...
```

| Name | Kind | Meaning |
|---|---|---|
| `supervise` | module | the stdlib module, written in velo |
| `Child` | protocol | `def run(self) -> None`: one start of a supervised child |
| `ChildSpec(child, restart=Restart.PERMANENT, name="")` | struct | a child and its restart type; `name` for logs and counters (default: its index) |
| `Restart.PERMANENT` / `TRANSIENT` / `TEMPORARY` | enum | OTP's restart types |
| `Strategy.ONE_FOR_ONE` / `ONE_FOR_ALL` / `REST_FOR_ONE` | enum | OTP's strategies |
| `Supervisor(name, children, strategy=ONE_FOR_ONE, max_restarts=3, period=5000)` | struct, a `Child` | the supervisor; `period` in ms (R52/R195 shape; `period=5s` is 5000, S10); SUP-S4 added `control: Control \| None = None` (DEC-SUP-14) |
| `supervise.run(s: Supervisor) -> None` | task | the entry to spawn (a method cannot be spawned, S11) |

`ChildSpec` and not `Spec`: `argparse.Spec` exists, and a program that
imports both would collide. `run` as the protocol's method and the module's
task: the module task is reached qualified (`supervise.run`), the method
on a value; if main prefers distinct words, `supervise.start(s)` is the
alternative.

## 5. Periodic work (DEC-PT-5)

The ruling (2026-12-04): a periodic body gets its restart policy from
`supervise` around the loop now, and from a callback form
`periodic.run(ticker, f, restart=...)` later, after FX3 (#984, which
landed 2026-12-04). Today's form needs nothing new: a struct whose `run`
is the `for tick in periodic.every(...)` loop is a `Child` (section 4's
`Fetcher`). A restart starts a fresh copy, so the ticker restarts from the
time of the restart with its missed count at zero.

For the callback form (DEC-SUP-11), the recommendation is that
`periodic.run(t, f, restart=Restart.TRANSIENT)` IS a one-child
ONE_FOR_ONE supervisor around the loop: the same `Restart` enum (imported
from `supervise`), the same intensity window, the same give-up fault. A
second restart vocabulary in `periodic` is what the alternative costs.

## 6. The C `velo_supervisor_t` (DEC-SUP-10)

**Recommendation: delete it, with `test_supervisor`, in SUP-S5.** Evidence:

- **No consumer.** Outside `supervisor.c` and its test, the only readers are
  the flag `VELO_TASK_FLAG_SUPERVISOR` (`module_command.c:34`, part of the
  flags a module declares, and `tests/unit/test_task_info.c`) and comments in
  `types.h`; nothing in `src/`, `modules/` or the stdlib starts one.
- **The language cannot reach it.** Its children come from C factory
  functions; the ruling forbids `@native`, and a velo child is a protocol
  value no C factory can build.
- **Two defects:** the TUMBLING window (3.4) and the slot left down after a
  concurrent exit (the former `docs/supervision.md` "Concurrent-failure note"). Keeping it means fixing both for no user.
- **Limits the velo module does not have:** 16 static slots
  (`VELO_CONFIG_SUPERVISOR_MAX_CHILDREN`), children pinned to the
  supervisor's scheduler.
- **The velo module covers it** (S08, S09) in about 150 lines, both
  backends.

`velo_task_slot_t` stays (the nursery uses it). The deletion takes
`supervisor.{c,h}`, `VELO_CONFIG_SUPERVISOR_MAX_CHILDREN`, the
`test_supervisor` registration, and `docs/supervision.md`'s C content
(the page becomes the language's). The flag `VELO_TASK_FLAG_SUPERVISOR`
goes too unless the shell's `module_command.c` mask still wants the bit.
The ruling's other branch, reusing it UNDER the velo module, does not fit:
its children come from C factories, and no C factory can build a velo
protocol value without `@native`, which the ruling forbids.

## 7. Slices

Each lands alone; each new test for the module is a nightly `# pin:` behind
a `nightly-supervise` row (user rule 2026-12-04, stdlib tests go nightly).

| Slice | What | Pins |
|---|---|---|
| **SUP-S1** | Native: a parking protocol method returning `None` dispatches at a statement position (`codegen_gate_call.c:917`, the `allow_void` arm of `codegen_classify_call.c:628`). Gate and emitter in one commit. | codegen parity case (S07's shape: two structs, a channel, a fault); `--why-not-native` clean |
| **SUP-S2** | `supervise` module: `Child`, `ChildSpec`, `Restart`, `Strategy`, `Supervisor`, `supervise.run`; ONE_FOR_ONE, the three restart types, the sliding window, give-up escalation, nesting, the WARNING line. Naming row, README section, NEWS. | parity cases: permanent/transient/temporary; give-up text; a two-level tree; the window straddling a period boundary, a `@test` under `velo --test --both` in virtual time (teeth: a tumbling window passes it) |
| **SUP-S3** | ONE_FOR_ALL and REST_FOR_ONE: two-phase stop/start, reverse stop order, TEMPORARY members, the queued concurrent exit. | parity cases: S09's start counts; an exit of an earlier child during a REST_FOR_ONE drain restarts it after the group (teeth: drop the pending list); a not-yet-stopped member faulting during a ONE_FOR_ALL drain of three children ends, without a hang, in one group restart (teeth: queue members' exits too) |
| **SUP-S4** | Counters and ordered stop, per DEC-SUP-7/8. | counters read while running; stop order printed by the children's defers |
| **SUP-S5** | Docs and the C supervisor: `docs/supervision.md` becomes the language page; `erlang.md`, `comparison.md`, `error-model.md`, `contained-fault-design.md` section 7 and `http-resources-design.md` 4.5 point at it; the C deletion per DEC-SUP-10. | `test_supervisor` removed with its CMake row; ladder green |
| **SUP-S6** | BUILT: the watcher waits on the stop channel with a `select` recv arm (PT-S6), one task fewer per child. | `supervise_tasks_per_child` (a watcher costs what a hand-written one of its shape does); S3's cases, but REST_FOR_ONE's pending case now counts `s`'s bodies 2, not 3: the start the second group restart stops is stopped before its body runs |

## 8. Residue (recorded, not built)

- The nursery's contained-fault WARNING and `TaskFault.name` name the
  watcher's `_run`, so a restart prints two lines, one naming the wrong
  task (G4). A task-name override on spawn would fix both.
- Dynamic children (DynamicSupervisor, simple_one_for_one): DEC-SUP-9.
- OTP knobs not taken: `significant` children and auto-shutdown, restart
  backoff, `brutal_kill`.
- `ps`/`top` columns for supervisor counters and `contained_faults`
  (Erlang/OTP audit rows 14, 40).
- Native declines met on the way, not this design's: a sync call passing a
  task value to a task (S02, "a mutable by-ref argument"), and `return
  await h` after the Domain that spawned `h`.

## 9. Decisions for the user

- **DEC-SUP-1, how a program declares a child.** RECOMMENDATION: **(a)** a
  value of the protocol `Child` (`def run(self) -> None`) inside a
  `ChildSpec`; the value holds the child's channels and state (S04, S09).
  *Alternatives:* (b) a function value `() parks -> None`: `spawn` of a value
  is refused (S01) and a lambda that crosses a spawn cannot capture a `Chan`
  (periodic P3); (c) a sum type of child kinds: a closed set, so no library
  can own it.
- **DEC-SUP-2, what a restart starts from.** RECOMMENDATION: **(a)** a fresh
  copy of the spec's value, with nothing passed in (OTP: the child spec's
  start arguments); what must survive is shared through the value.
  *Alternative:* (b) `run(self, start: Start)` with the attempt number and
  the last fault.
- **DEC-SUP-3, the child's result.** RECOMMENDATION: **(a)** `run(self) ->
  None`: returning is a normal exit, a fault a crash; a child that meets an
  error it cannot handle calls `fault(...)`. Needs SUP-S1. *Alternatives:*
  (b) `-> None ! ChildError` with an error return counting as abnormal for
  TRANSIENT; (c) `-> int` to avoid SUP-S1 (lowers today, S08; a workaround).
- **DEC-SUP-4, defaults.** RECOMMENDATION: **(a)** ONE_FOR_ONE, PERMANENT, 3
  restarts in 5 s (Elixir's defaults). *Alternative:* (b) 1 in 5 s
  (Erlang's).
- **DEC-SUP-5, escalation.** RECOMMENDATION: **(a)** stop the children
  youngest first, then `fault(...)` naming the supervisor, the limit and the
  last fault, so the owner sees a `TaskFault` and a top-level tree ends the
  program with a fault report. *Alternative:* (b) return an error value;
  that needs DEC-SUP-3 (b), and a parent would have to read it as a crash.
- **DEC-SUP-6, when a supervisor ends.** RECOMMENDATION: **(a)** `run`
  returns once no child is live. *Alternative:* (b) it stays up, idle, until
  stopped (OTP's default).
- **DEC-SUP-7, shutdown.** RECOMMENDATION: **(b)**: cancel stays concurrent
  (every child's defers run, no order across children), and SUP-S4 adds an
  ordered stop: a `stop` request the supervisor receives, then a sequential
  cancel, youngest first, each child's defers done before the next is
  cancelled. *Alternatives:* (a) cancel only; (c) ordered on cancel:
  impossible, a defer cannot wait (G5).
- **DEC-SUP-8, counters.** RECOMMENDATION: **(b)**: one WARNING per restart
  and per give-up (SUP-S2), plus an optional `counters: shared Dict[str,
  int]` field (SUP-S4). *Alternatives:* (a) the log only, which does not
  meet the ruling's "restart counters observable"; (c) a
  `Chan[SupervisorEvent]` the program drains.
  *As built (DEC-SUP-14):* the counters live in the `Control` handle.
- **DEC-SUP-9, dynamic children.** RECOMMENDATION: **(a)** not in 0.1.5; a
  later issue (a supervisor that takes `ChildSpec`s on a channel).
  *Alternative:* (b) in scope now.
- **DEC-SUP-10, the C `velo_supervisor_t`.** RECOMMENDATION: **(a)** delete
  it with its tests in SUP-S5 (section 6). *Alternative:* (b) reuse it under
  the velo module: infeasible without `@native`, since its children come
  from C factories that cannot build protocol values. (Keeping it as a
  stand-alone C embedder API, with both defects fixed, is outside the
  2026-11-19 ruling; named only so the user can reopen it.)
- **DEC-SUP-11, `periodic.run`'s restart policy.** RECOMMENDATION: **(a)**
  it is a one-child ONE_FOR_ONE supervisor around the loop, sharing
  `supervise.Restart` and the window (section 5). *Alternative:* (b) its own
  per-tick policy in `periodic`.
- **DEC-SUP-12, how a child learns of a graceful stop.** RECOMMENDATION:
  **(a)** it does not, for 0.1.5: an ordered stop is the sequential cancel of
  DEC-SUP-7 (b), and a child's cleanup is its `defer`s. *Alternatives:* (b) a
  second protocol method (`def stop(self) -> None`, called with a grace
  period before the cancel), which also lets a nested supervisor pass an
  ordered stop down; (c) a stop channel passed to `run` (reopens DEC-SUP-2
  and DEC-SUP-3).
- **DEC-SUP-13, a group restart and a finished TRANSIENT child.**
  RECOMMENDATION: **(a)** a TRANSIENT member that already ended normally
  stays down: it finished, and its restart type says a normal end is final
  (the prototype starts it again, a slip the module corrects).
  *Alternative:* (b) a group restart starts every non-TEMPORARY member,
  finished or not.
- **DEC-SUP-14, the handle (ruled (a), refined, 2026-12-04).** One optional
  field `control: Control | None = None` on `Supervisor`, where
  `supervise.Control { stop: Chan[int], counters: shared Dict[str, int] }`
  and `supervise.control()` makes one. `send(ctl.stop, 1)` is the ordered
  stop of DEC-SUP-7 (R60's `stop` noun, as `http.serve(stop=)`; no `stop()`
  task); counters `restarts`, `gave_up`, `<child>.restarts` (DEC-SUP-8). A
  struct because `Chan[T] | None` and `shared Dict | None` are refused as
  optional payloads (gitea #2002); it sits before `strategy` because a
  keyword construction cannot skip an enum default (gitea #2000). Residue:
  a nested supervisor cancelled right after its relay took a stop request
  loses that request, harmlessly, since it is being torn down.
