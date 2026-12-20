<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Execution order — what the language promises (gitea #570)

## Current state (2026-11-26): RULED — DEC-570-1..8 all (a); NORMATIVE; #423 LANDED (#563 S9); D2's nested-cancel residue CLOSED (#616); G15 store order ADDED (#1484, DEC-ORDER-1 (a))

**What this is.** `domain.velo` schedules cooperatively on one core and
places children across cores under `--cores N`. Two correct runtimes (the VM,
native) can then disagree on any order nobody has ruled (#391/#393/#394, and
#423 ruled alone by DEC-563-6). This document classifies EVERY observable
order into three classes and says, per class, what both backends must do,
what a test may assert, and how `tools/parity.sh`, the fuzzer (#372) and
#563 S9 compare. It is the one place an order rule lives; a new case is
decided by its class here, not by a new DEC.

**The three classes (§1).** **G — GUARANTEED**: holds on both backends at
every `--cores N`; a program may rely on it; a test asserts it EXACTLY at
any N. **D — DETERMINISTIC AT `--cores 1`, NOT PROMISED**: the single-core
runtime is a deterministic function of the program, and BOTH backends
produce the SAME single-core order (DEC-570-2: a D disagreement is a
divergence to fix, never "both correct"), but a program must not rely on
it, and at N > 1 it is class U; a test asserts it exactly at `--cores 1`
only. **U — UNSPECIFIED**: cross-core; a test is order-insensitive
(sorted lines / multiset / checksum), on both backends, at every N.

**Measured (§2; 15 probes, `/var/tmp/velo-scratch/order-probes`, master
`8ae70c3d`, VM + native at 1/2/4 cores).** Every G item holds on both
backends at 1 and 4 (`VELO_CORES=4 tools/parity.sh` exit 0 on the G
probes). Every D item is identical on both at 1 with ONE exception, NOW
CLOSED: **#423 (p09, a sync-called parking callee beside a spawned sibling)
DIVERGED at `--cores 1` (`parity.sh` exit 5)** — the only class-D
divergence found. DEC-563-6 (a) rules the VM's order; the measured
difference was the callee's START order (native queued the hidden spawn
behind the already-queued sibling), which #423's own fix (wait for the
CALL's future) does not reach, so S9 took both (§3.3, DEC-570-3 (a)).
**#563 S9 landed both on 2026-10-16: p09 is identical on both backends at
`--cores 1`, cancelled and uncancelled (§3.3's pins).** Every D item
becomes U at 2 and 4 on both backends (run-to-run variation observed on
each).

**What follows from the classes (§3).** `parity.sh` at `--cores 1` stays
an EXACT oracle for G and D (unchanged). At N > 1 a comparison is
order-insensitive for every row that prints from more than one task; the
G items that survive a sort (per-task program order, per-sender channel
FIFO, defer LIFO within one task) are checked as SUBSEQUENCE properties,
not by line position. The fuzzer's concurrency knob compares per class:
exact at 1, multiset + G-subsequence checks at N. No checker or lint
consequence (DEC-570-8): a D order is not an error to rely on, it is a
hazard the doc names.

**DECs (§5) RULED 2026-10-16 by the user, every one (a):** 1 G/D/U are
NORMATIVE; 2 class-D orders are backend-identical at `--cores 1`; 3 #563 S9
takes BOTH #423 changes (the call-join waits for the CALL's future -- the
slot drain -- AND the callee-first start order, §3.3); 4 `select`'s
"textually first of the arms ready before the poll" is PROMOTED to G (G13;
readiness arriving mid-poll stays U); 5 strict priority bands are PROMOTED
to G PER SCHEDULER (G14; cross-scheduler order stays U); 6 first fault =
arrival order (DEC-447-6 (a): D at 1, U at N); 7 the N > 1 comparison is
sorted stdout lines + rc + first fault line (G-subsequence checks when the
fuzzer grows the knob); 8 no lint.

**G15 (2026-11-26, #1484, user ruling DEC-ORDER-1 (a)):** a store runs in
CPython's order, a plain `=` its value first, then the target's parts left
to right; an augmented one its target first. Within one task, so G at any N
(§2.1's G15 row).

**DONE after ruling (2026-10-16):** D3's ready-before-poll pick and D7 moved
to G13/G14; §3.1's priority-band family moved from D to G-per-scheduler.
**DONE 2026-10-16 (#563 S9):** p09's VM order is native's (both changes,
§3.3) with the pins of §3.3. **DONE 2026-10-23 (#616):** D2's
nested-cancel residue (§4): a cancel descends the chain of in-flight sync
calls natively (`velo_nursery_cancel`), so every open Domain's children are
signalled innermost Domain first — the rule `docs/lang/README.md` already
stated ("A cancelled task runs its cleanup", rule 1); no new DEC. **DONE 2026-10-16 (#372 slice 3):** §3.2's knob and
DEC-570-7's G-subsequence half: `tools/parity.sh`
`VELO_PARITY_ORDER=sorted` (sorted lines + rc + first fault line) and
`VELO_PARITY_GCHECK=1` (`@key.step` steps increase per key: G1, G2, G6),
driven by `tools/fuzz.sh --conc 1|N|mix` (`docs/fuzzer.md` slice 3).

---

## 1. The classes, precisely

An ORDER is any relation between two observable events — a printed line, a
fault line, a `send`/`recv`, a defer body, a task starting or ending — that
a program could branch on or that a byte-for-byte test could see.

| class | both backends | `--cores 1` | `--cores N > 1` | a program may rely on it | a test asserts |
|---|---|---|---|---|---|
| **G** guaranteed | must agree | deterministic | deterministic | yes | exactly, at any N |
| **D** deterministic, not promised | must agree at 1 (DEC-570-2) | deterministic | class U | **no** | exactly at 1 only; order-insensitively at N |
| **U** unspecified | need not agree | — | nondeterministic | no | order-insensitively, at any N |

Rules of thumb that place a case: an order between events INSIDE one task
is G, and so is a child's every event before the statement after the join
that waits for it (the owner's lines BEFORE that join, its scope defers
included, interleave with the children: D). An order between two
SIBLINGS that neither joins the other is D at best. Anything between two
tasks on different cores is U. A D item is a hazard, not a feature: today's
programs, examples and pins observe it (every `examples/*.velo` runs at
`--cores 1`), so it is kept deterministic and backend-identical, but a
program that depends on it is wrong at `--cores N` and may be re-ordered by
a future scheduler change without a language change.

## 2. The classification

Columns: today's VM / native behaviour with the ONE copy of the rule where
there is one (`file:line` at master `8ae70c3d`), the probe or pin, and what
a test may assert. "p NN" is `/var/tmp/velo-scratch/order-probes/pNN_*.velo`
(run `tools/parity.sh` on it; `run_both.sh <probe> <cores>` prints both
sides). Every probe listed under G passed `parity.sh` at `VELO_CORES` unset
and `=4`; every probe under D passed at 1 except p09.

### 2.1 Class G — guaranteed

| # | order | the rule (one copy) | VM / native today | probe or pin | a test asserts |
|---|---|---|---|---|---|
| G1 | A task's own program order: its statements' effects in source order; a plain call's effects before the statement after the call | both backends execute statements in sequence; eval order of one expression's operands is ONE table (`cg_expr_operands`, #313; VM stack order fixed) | agree | p01, every parity case | exactly, any N |
| G2 | `defer` bodies run LIFO on every exit edge of their scope; `errdefer` runs on the error exit (`fail`/`!`) and on cancellation, never on the ok exit (DEC-DC-3), interleaved with the defers by arming order; a cancelled task runs its chain LIFO too | `exit_plan.h:42,53` (both backends read the plan since #563 S1); cancel edge: `docs/defer-on-cancel-design.md` §5 (rule 8 for `errdefer`); README "A cancelled task runs its cleanup" | agree | p01 (task defers B then A), p14 (`defer 2, errdefer, defer 1`), p10 per task (`wN defer B` before `wN defer A`), `exit_plan.velo` cases | exactly, any N; at N > 1 as a per-task subsequence |
| G3 | A scope's exit edge: THIS scope's own defers run before its join RETURNS; everything after the join — the next statement, an OUTER scope's defers (only after every inner scope's children have settled), the task-level defers after the last join — comes after every child line | `exit_plan.h:42-53`; defer-on-cancel §5 rules 2-3; `examples/deferred_gate.velo` | agree | p01 (`child N end` before `after scope` before the task defers), p08 (`w1 done, w3 done` before `after block`); the pre-join lines (`scope defer` before `child N end`) held at 1 and 4 by timing only | the after-join suffix exactly, any N; an owner's PRE-join line vs a child line is D (exact at 1 only; `multicore-runtime-design.md` §2.11 "owner-vs-children defer order") |
| G4 | A sync call of a task that spawns children returns only after ITS children are joined; the caller's next statement sees them finished | VM: frames of the same task + the callee's own Domain drain; native: spawn + await of the CALL's future, whose task drains its own nursery | agree | p02 (`leaf 1 done, leaf 2 done, helper returns, after call 3`), #183/#387 pins | exactly, any N |
| G5 | `await f` returns in the awaiting task's program order whatever the completion order; a child's RESULT is observed only at its await | VM `VELO_OP_AWAIT` (vm.c:60-64); native `velo_future_is_ready` park (codegen_async_park.c:884) | agree | p04 (`w2 finished, w1 finished, got 1, got 2`) | exactly, any N |
| G6 | A channel is FIFO PER SENDER: two values sent by one task are received in send order by whoever receives them | `include/velo/chan.h:8-40` (one spinlocked ring, both backends call it) | agree | p05 at 1 and 4 (`10,11,12` and `20,21,22` each monotone whatever the interleave) | per-sender subsequence, any N |
| G7 | `print` writes one line atomically: lines never tear, on one core and across cores | VM `velo_lang_render_line` (native.c:615) + one `fwrite` (vm_ops_io.inc:162); native: the emitted print helper `velo__render_print` renders the line through the same `render.h` walker into one buffer and ONE `fwrite` (gitea #547 S3; the stream lock is retired); README "print" | agree | `tests/system/scripts/cores_pfor_print.velo` (3200 lines, 64 children, 1/2/4/8) | every line intact, any N |
| G8 | Fault-line order at an EXPLICIT observation: the child's own `velo: <pos>: runtime error: <msg>` line prints FIRST, then the await's/select arm's own line; a scope join and `Domain(isolate=True)` print no child line; a cancelled (broken) future prints no child line | DEC-544-5 (b): `vm_child_fault_print` (vm.c:190), `velo_cgfault_child_print` (cgrt.h:414), one `velo_lang_fault_print` | agree | p15 (`6:5: index out of range` then `12:9: awaited task failed`), p07 (the awaited sibling was cancelled: only the await line), #544 S5 pins | exactly (stderr order), any N |
| G9 | A child's fault aborts its scope: the remaining siblings are cancelled, the scope's join reports the failure, an `await` of a cancelled sibling raises `awaited task failed` | the first-fault cancel in `velo_nursery_credit` (nursery.c:904) + `velo_nursery_signal_children` (nursery.c:726); `velo_nursery_failed` (nursery.c:1290); `docs/fault-propagation-design.md` | agree | p07 at 1/2/4 (same stderr, rc 1 on both, every run — by timing: `b` must still be parked when `a`'s fault cancels it, as in D4) | exactly, any N (WHICH fault is first: D5) |
| G10 | A cancelled task resumes ONLY into its landing chain: no statement after the park it was cancelled at runs; a Domain deadline or `d.cancel()` reaches every child of the scope | defer-on-cancel §5 rules 1-3 (the cancel plan, `cancel_plan.c`, both backends); README "A `defer` armed AFTER the park never runs"; `examples/domain_deadline.velo` (`slow-finished` never prints) | agree | p10 (`wN unreached` absent on both at 1/2/4), `domain_deadline.velo`, #154 pins | exactly, any N |
| G11 | A `select` arm fires only when its future is ready; the `timeout` arm only when none is ready by the deadline | VM SELECT_TRY/SELECT_WAIT (vm.c:65-70); native per-arm `velo_future_is_ready` + the bounded park (codegen_async_park.c:165, 364-385) | agree | `examples/select.velo`, p06 | exactly, any N (which READY arm: G13) |
| G12 | `parallel for`: every slot `out[i]` holds the body's value for `i` after the block; the join waits for every child | README "Parallel loops"; `cores_pfor.velo` (checksum identical at 1/2/4/8 on both) | agree | p11 (`sum 56` at 1/2/4), `cores_pfor.velo` | the result, any N (side-effect order: D9) |
| G13 | Which of SEVERAL `select` arms READY BEFORE THE POLL fires: each poll tests the arms in textual order and fires the first it finds ready, so arms all ready before the `select` began resolve to the textually first (DEC-570-4 (a), promoted from D3) | VM SELECT_TRY walks the cases in order (vm.c:66); native tests `velo_future_is_ready` per arm in emission order (codegen_async_park.c:165) | agree | p06 (`b` listed first, both children done: `selected 2`) | exactly, any N; readiness that ARRIVES during a poll stays U (an earlier arm may become ready after it was tested and a later arm fires) |
| G14 | Priority bands PER SCHEDULER: on one scheduler a ready higher-band task is dispatched before a ready lower-band task, FIFO within a band; a gated `DEFERRED` band excepted (it may not advance at all, `docs/scheduling.md`) (DEC-570-5 (a), promoted from D7) | strict priority scan (scheduler.c:1221-1222); `docs/scheduling.md` | agree | `examples/priority.velo`, `native_priority_eight_bands_order` | exactly for tasks on ONE scheduler, any N; a placed child's band orders it on ITS core; cross-scheduler order is U |
| G15 | A store's operands run in CPython's order (#1484, DEC-ORDER-1 (a)): a plain `=` runs its VALUE first, then its target's parts left to right (`xs[i] = v`: v, xs, i; `o.b = v`: v, o; `xs[lo:hi] = v`: v, xs, lo, hi; a nested target's base before its index); a chained `a = xs[i] = v` runs v, then each target left to right; a destructuring `xs[i], ys[j] = v` runs v (unpacked whole), then xs, i, ys, j; an AUGMENTED `xs[i] += v` runs its target first (xs, i, the read of `xs[i]`, then v, then the store). A fault follows the same order: a faulting value ends the store before its target runs; an augmented store's faulting target read ends it before its value runs | the checker's `tc_order_value_first` (typecheck_stmt_assign.c): a plain store whose target has a part that is not a name or a literal and whose value is not one either becomes `{ order___I___N: T = v; <target> = order___I___N }`, so both backends lower it with no new construct (the slice desugar `_set_slice` and every other store arm see a name); chained and destructuring stores are the parser's desugar through one temporary (parser_stmt.c); the augmented forms were already target-first on both backends. A walrus in a store's target is refused where the value runs first (parser_stmt.c `walrus_refuse_target`) | agree | `tests/lang_cases/codegen/110_assign_order.velo` (`assign_order_*`, pinned in `test_lang_codegen_pysmall.c` `test_assign_order`, each row the stdout python3 prints for the same program; the three fault rows pin which side faults first), `42_park_hoist.velo` (`park_hoist_assign_base_*`: a parking value), `walrus_*_target_rejected` (`test_lang_typecheck_pysmall.c`) | exactly, any N (one task's own order) |

### 2.2 Class D — deterministic at `--cores 1`, backend-identical, not promised

| # | order | the single-core rule (one copy) | VM / native today | probe | at N > 1 (measured) |
|---|---|---|---|---|---|
| D1 | Siblings START in spawn order, and only once the owner parks (cooperative: a spawn queues, it does not run) | ready band is a FIFO: `velo_scheduler_queue_task` appends (scheduler.c:586, 673), the nursery spawn calls it (nursery.c:604), the dispatcher takes the front (scheduler.c:1221) | agree | p03 (`owner after spawns, w1 start, w2 start, w3 start`), p13 (0..7 in spawn order) | U: p03 at 2 shows `w2 start` before `w1 start` on both (round-robin placement from the spawner's core, lang_cluster.c:51); p13 at 2/4 varies run to run on both |
| D2 | How siblings INTERLEAVE at their parks, including a sync-called parking callee beside a spawned sibling (#423) | at 1 the park/wake order is the FIFO + timer order above; **the #423 case: DEC-563-6 (a) rules the VM's order** (a call runs ITS child first and joins ITS child: the callee's frames run inline in the caller, the sibling runs only when the callee parks, and the caller's next statement follows the callee's return). Natively the callee is a hidden spawn whose three hand-off edges — the spawn, a TERMINATE signal to it, its terminal credit — queue the other half at the HEAD of its band (`velo_scheduler_queue_task_front`; the one predicate is `types.h` `velo_credit_record_t::sync_call`), and the cancel chain's CALL_JOIN waits for the call's own future, not the slot (#563 S9). A DEFERRED owner's child is queued at the head of BACKGROUND and takes DEFERRED at its first dispatch (`types.h` `velo_credit_record_t::gate_pass`), so the gate never holds a callee's start, as on the VM (#1035; pins `native_call_{starts,nested_starts,yield}_past_closed_gate`, `native_call_starts_before_background_sibling`). A callee that is READY rather than parked when the signal lands — coop-yielding, or woken but not yet run — is MOVED to its band's head (`velo_scheduler_move_task_front`). **NESTED sync calls under a cancel (#616, CLOSED 2026-10-23).** `main` spawns `sib1` and sync-calls `middle`, which spawns `sib2` in its own Domain and sync-calls `inner`; a deadline cuts all: both print `inner defer, sib2 defer, sib1 defer, middle defer` — every open Domain's children signalled innermost Domain first, through the chain (`docs/lang/README.md`, "A cancelled task runs its cleanup", rule 1; the VM's `vm_scope_deadline_expire` walks its scope stack top-down, and the callee's frames' scopes are on it). Natively `velo_nursery_cancel` DESCENDS the chain of in-flight sync calls (each callee's nursery stack) and signals the deepest level's scopes first, then outward, then its own. Was: native `inner defer, sib1 defer, sib2 defer, middle defer` (`main`'s sweep tail-queued `sib1` before `middle` ran and signalled `sib2`). The callee takes its caller's band, whatever its own `@priority` (#999), so caller and callee always share one band, as on the VM where the callee is frames of the caller (pins `native_call_runs_in_caller_band`, `native_call_ignores_callee_priority`) | **agree at 1 since #563 S9** for the single-level shapes, cancelled and uncancelled, and the nested UNCANCELLED shape, **and since #616 the nested CANCELLED shapes** (was: DISAGREE — p09: VM `parkee start, sib start, parkee end, after call, sib mid, sib end`; native `sib start, parkee start, sib mid, parkee end, after call, sib end`, `parity.sh` exit 5: native's call was a tail-queued spawn + await, so the earlier-spawned sibling went first) | p09; pins `sync_call_sibling_order_{uncancelled,deadline,owner_cancelled,coop_deadline,nested}`, (#616) `sync_call_sibling_order_{nested_deadline,nested3_deadline,nested_two_siblings_deadline,nested_owner_cancelled}`, `test_nursery_sync_call_order` | U |
| D3 | *(promoted to G13 by DEC-570-4; mid-poll readiness is U)* | | | | |
| D4 | Sleeping siblings wake in deadline order | per-scheduler timer min-heap keyed on `wake_ns` (timer.c:92-133) | agree | p12 (`wake 1, wake 2, wake 3` for 1/20/30 ms spawned in reverse) | U in principle (one heap per core, and placed children sleep on their own core's heap); holds in practice with wide margins (p12 identical at 2/4, 6 runs) — a test may rely on it only with margins, as the `defer_on_cancel_owner_*` / sleep-margined rows already do |
| D5 | WHICH sibling's fault is "first" when several fault (the one the scope reports, the ones cancelled) | arrival order of the terminal credits (DEC-447-6 (a)); at 1 that is the wake order above | agree | p07 (`boom(1)` faults first on both; `await b` sees a cancelled future) | U (DEC-447-6: "one of them") |
| D6 | The order ACROSS cancelled siblings in which their landing chains run | at 1: spawn order on both (`w1` then `w2`), each chain on the child's next dispatch after the signal | agree | p10 (`w1 defer B, w1 defer A, w2 defer B, w2 defer A`) | U: p10 at 2/4 shows `w2` first on some runs, on both backends, and a run where the two backends differ |
| D7 | *(promoted to G14, per scheduler, by DEC-570-5)* | | | | |
| D8 | The interleave of TWO senders' values on one channel (each sender's own values stay FIFO: G6) | at 1: the senders' dispatch order (D1/D2) | agree | p05 (`10,11,12,20,21,22`) | U: p05 at 2 gives `20,21,22,10,11,12` on both; at 4 every run differs |
| D9 | `parallel for` children's SIDE EFFECTS (a print in the body) in index order | D1: the children are spawned in index order | agree | p11 (`pf 0..7`) | U: at 2 the odd indices print first on both (placement); at 4 every run differs |
| D10 | A child spawned INSIDE a loop iteration runs before the next iteration's spawn only if the owner parks in between (e.g. `examples/fanout.velo` awaits each) | D1 | agree | `fanout.velo` | U |

### 2.3 Class U — unspecified

Every D item at `--cores N > 1`, and in addition: which core a placed child
lands on as an observable (the round-robin cursor is per spawning THREAD,
lang_cluster.c:51 — deterministic for one spawner, not across two); the
relative order of lines printed by tasks on different cores (G7 keeps each
line whole); the order in which the owner's drain settles remote credits
(`docs/structured-concurrency.md` "Cross-core"); the first fault among
PLACED siblings (DEC-447-6); wall-clock races between a deadline and a
child's own park. The two backends need not agree on a U order and were
measured not to (p05/p10/p11/p13 at 2 and 4).

## 3. Consequences for the consumers

### 3.1 `tools/parity.sh` and the parity pins

- At `--cores 1` (every existing caller) the whole-stdout + rc + first
  fault line compare is the EXACT oracle for G and D. A D disagreement is a
  real divergence (DEC-570-2): #423/p09 is one, and its exit 5 is correct.
- `VELO_CORES=N` with N > 1: a row that prints from more than one task may
  not be compared line-for-line (the script's own header already says so;
  the `cores` system group sorts). The standard (DEC-570-7): compare the
  SORTED stdout lines, the rc and the first fault line; a G property that a
  sort destroys is asserted as a SUBSEQUENCE of the unsorted stream per task
  or per sender (G1, G2, G6) — a tagged-line discipline (`<task>:<step>`)
  makes that a one-line check.
- The existing families `docs/multicore-runtime-design.md` §2.11 lists
  (producer/consumer interleaves, owner-vs-children defer order,
  first-fault-wins and #407 blame, sleep-margined rows, debug rows) are
  class D: they stay pinned at `--cores 1` and are never run at N as exact
  rows. Priority-band order is G PER SCHEDULER (G14, DEC-570-5): exact for
  tasks on one scheduler at any N, U across schedulers.

### 3.2 The fuzzer (#372) — the concurrency knob

LANDED by #372 slice 3 (`tools/fuzz.sh --conc`, `tools/parity.sh`
`VELO_PARITY_ORDER` / `VELO_PARITY_GCHECK`; `docs/fuzzer.md`). The
N > 1 shapes are only those whose line multiset is timing-independent
(the early cancel, the ready-before-poll select and a faulting sibling
are generated at N = 1 only).

- The generator tags every line a child prints with the child's identity and
  a step number, so a multiset compare and the per-task / per-sender
  subsequence checks are mechanical.
- Knob = 1: exact compare, exactly as today (G and D are both exact at 1;
  a D disagreement is a finding, filed like any other divergence).
- Knob = N > 1: the sorted compare of §3.1 plus the G-subsequence checks
  (G1 per task, G2 per task's defer lines, G6 per sender), the rc and the
  first fault line. A G violation at N is a finding on the backend that
  violated it; a D re-ordering at N is NOT a finding.
- Generated shapes that are class D by construction (two siblings printing
  with no join between them, two senders, two faulting siblings) are
  generated on purpose at N so the compare EXERCISES the multiset path, and
  at 1 so a D disagreement (the #423 family) is caught by the exact compare.

### 3.3 #563 S9 (#423) — LANDED 2026-10-16

S9 landed DEC-563-6 (a) with DEC-570-3 (a)'s scope. The absolute
expectation (both backends, cancelled and uncancelled) is p09's VM listing:
`parkee start, sib start, parkee end, after call, sib mid, sib end, total
3`. Reaching it natively needed TWO changes, and #423's text named only the
first: (1) the cancel chain's call-join waits for the CALL's own future,
not the slot (`codegen_async_domain.c` `emit_cchain_join_landing`: the
caller's block defers follow the callee's chain while the siblings still
unwind, joined by the scope's own SCOPE_JOIN later); (2) the sync-called
callee runs BEFORE already-queued siblings and RETURNS before them — native
lowers the call as a hidden spawn (`velo__nursery_spawn_sync_call`) that
used to join the band TAIL behind `sib`, so native printed `sib start`
first and (1) alone could not change that; the VM runs the callee's frames
inline until its first park. (2) is the FRONT-of-band option: the three
hand-off edges (the spawn, a TERMINATE signal to a parked callee, the
callee's terminal credit waking the owner) each queue the other half
through `velo_scheduler_queue_task_front`, keyed on the child's completion
record (`types.h` `velo_credit_record_t::sync_call`); a callee that is
READY, not parked, when the signal lands (coop-yielding, or woken but not
yet run) is MOVED to its band's head (`velo_scheduler_move_task_front`,
review-found: without it the coop shape diverged deterministically);
inline dispatch was not taken (it would have re-entered the dispatcher's
current-task, slice and CPU accounting from inside a run function). Class
D: the pins run at `--cores 1` only — `sync_call_sibling_order_uncancelled`
(that exact stdout), `sync_call_sibling_order_deadline` (#423's own
proposal: a Domain deadline that lands while the callee parks — the
callee's chain, then the sibling's; the caller faults at the call, so no
block defer: #99), `sync_call_sibling_order_owner_cancelled` (the owner
cancelled from outside: `parkee defer, block defer, sib defer`),
`sync_call_sibling_order_coop_deadline` (the READY callee) and
`sync_call_sibling_order_nested` (a sync call inside a sync-called callee,
each beside its own scope's sibling, uncancelled), all in
`tests/lang_cases/codegen/15_sync_calls.velo`, plus the runtime's own
order log `tests/integration/test_nursery_sync_call_order.c`, where each
hand-off neutered alone fails its own line. **Closed after S9 (#616):**
the nested shape under a CANCEL (D2's residue) — the outer sweep's
siblings used to run before the callee frames' inner scope's; the cancel
now descends the sync-call chain (D2's row).

### 3.4 Tests that NAME an order

A new test asserting an order says which class it uses: a G order may be
exact at any N; a D order is exact at `--cores 1` only and its row never
gains a `--cores` flag; a U order is order-insensitive. A pin found relying
on a D order at N > 1 is a test bug, not a runtime bug.

## 4. Divergences found in class G or D (suggested issue text in the #570 report, not filed)

Exactly one at the time of the census: **#423 / p09** (D2), already filed
and ruled (DEC-563-6 (a)) and LANDED by #563 S9 (§3.3); this document fixed
its expected output (§3.3), which both backends now print. S9's review
found one more D2 shape that S9 does NOT close — nested sync calls under a
cancel (D2's residue; the outer scope's siblings unwound before the callee
frames' inner scope's natively, after them on the VM) — filed as #616 and
CLOSED by it (2026-10-23: native follows the VM, D2's row). No class-G divergence
was found across the 15 probes at 1 and 4 cores. Not an order and not new:
the VM writes a `[CRIT] … Exception caught in task type N! Error 1304: …`
log line to the output stream when a child faults (p07 and p15 alike;
native writes nothing) — DEC-544-5's text already notes
the VM's extra `[CRIT]` line; it is a stderr-content matter for #544's
family, outside this document.

## 5. Decisions for the user (DEC-570-*) — RULED 2026-10-16: all (a)

| DEC | question | options | recommendation |
|---|---|---|---|
| **DEC-570-1** | the classes | (a) adopt G / D / U with §1's test rules as the normative order spec; (b) only G and U (no "deterministic but unpromised" tier) | **(a)**: every existing example and pin observes D orders at `--cores 1`; a two-tier spec would either promise them (binding the scheduler forever) or break the pins |
| **DEC-570-2** | must the two backends agree on a D order at `--cores 1`? | (a) yes — a D disagreement is a divergence to fix; parity at 1 stays an exact oracle; (b) no — only G is compared, D rows go order-insensitive | **(a)**: it is what DEC-563-6 already did for #423, it keeps the parity corpus (3,938 compiling programs, #563 S1) exact, and it is the only way the fuzzer sees the #423 family at all |
| **DEC-570-3** | D2's content (#423) and S9's scope | (a) the VM's order as DEC-563-6 (a), with §3.3's exact expectation as S9's pin, and S9's scope WIDENED to the callee-first start order (§3.3 change (2): inline up to the first park, or queue at the band front); (b) keep S9 at #423's slot-drain fix alone and file the start order (p09) as a separate class-D divergence with its own slice | **(a)**: one rule ("a call runs ITS child first and joins ITS child") is what DEC-563-6 (a) says; two slices would leave p09 diverging after S9 |
| **DEC-570-4** | `select` over several READY arms | (a) PROMOTE to G: "each poll tests the arms in textual order and fires the first it finds ready; arms all ready before the `select` began resolve to the textually first" (both already do it, at any N, because one task checks its arms in sequence); readiness arriving mid-poll stays U; (b) keep D | **(a)**: free, already true on both, and it gives programs a priority-select without a new construct |
| **DEC-570-5** | priority bands | (a) PROMOTE to G PER SCHEDULER: "on one scheduler a ready higher-band task is dispatched before a ready lower-band task; FIFO within a band", a gated `DEFERRED` band excepted (`docs/scheduling.md`: it may not advance at all); cross-scheduler order stays U, and §3.1's priority-band rows move from D to G-per-scheduler; (b) keep D | **(a)**: `docs/scheduling.md` and `@priority` already document it as the contract; it costs nothing the scheduler does not already do |
| **DEC-570-6** | first fault among siblings (D5) | (a) keep DEC-447-6 (a): arrival order (D at 1, U at N); (b) lowest spawn index, deterministic at every N (a per-child index compare in the credit) | **(a)**: no program needs (b) yet; it is a cheap later upgrade, as DEC-447-6 said |
| **DEC-570-7** | the N > 1 comparison standard for parity and the fuzzer | (a) sorted stdout lines + rc + first fault line now; the G-subsequence checks when #372's knob lands; (b) sorted compare only, no subsequence checks | **(a)**: (b) cannot see a per-sender FIFO or a defer-LIFO violation at N, which are exactly the G items a cross-core bug would break |
| **DEC-570-8** | checker / lint | (a) none: a D order is a documented hazard, not an error; (b) a `--cores`-sensitivity warning for a program whose siblings print without a join between them | **(a)**: (b) is a whole-program effect analysis for a warning the docs already give; revisit if a user program is bitten |

## 6. Method (how the table was made)

Each row is a probe program with tagged prints run through
`tools/parity.sh` (exact compare at `VELO_CORES` unset and `=4`) and through
`run_both.sh` (VM and native stdout/stderr side by side at 1, 2 and 4
cores, three runs each at 2 and 4). A row is G when both backends agree at
every N in every run AND the rule has one copy both read (or a documented
contract); D when both agree at 1 and vary at N; the variation at N was
observed on BOTH backends for every D row that prints from siblings. The
probes are kept under the scratch root, not in the tree: the pins that
matter already exist (named per row) and S9 adds p09's.
