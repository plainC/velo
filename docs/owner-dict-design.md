<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# `served Dict`: an owner-task Dict, every op a message (gitea #1189)

## Current state (2026-11-28)

**Ruled.** DEC-1189-1 (a) (2026-11-27): a second shared kind beside `shared
Dict`, a plain Dict parked in an owner task with its ops as messages.
DEC-1189-2..5 all (a) (2026-11-28): the keyword is `served Dict[K, V]` (naming
R151); every op is request/reply and parks, so it is legal only in parking
code; slice 1 has single atomic ops only, `with d.transaction():` later as one
owner message; a DISTINCT type, as `shared T` is (§2). DEC-1189-6 (a)
(2026-11-28): S1 and the rest of the language slices are PARKED until the
park/wake path is cheaper; re-bench after the wake work.

**Landed.** S0 (§4), the coalesced cross-scheduler wake: a wakeup-pipe
signal writes no byte while one is pending, and a remote future resolve
takes the cluster mutex to broadcast only when the home is parked on the
work cond; 3.6-4.5x on a parked request/reply op. With it the spike (§3):
the runtime bench `bench/bench_served_dict.c` (client TASKS that park on a
future per op against one owner task, beside the shared ptrie's client tasks
on the same engines) and its finding: a parked request/reply op is bounded
by the runtime's park/wake, not by the map (§3.2). Then S0b (§4): an
enqueue broadcasts the cluster's work cond only while some engine is
counted as parked on it, 2.0-2.7x more on the owner (§3.4). No language
yet.

**Measured (§3.3, Mac mini M6, 2 Super + 4 Performance + 6 Efficiency
cores, 7 interleaved rounds per cell).** With S0 the owner tops out near
7-9 Mops/s. `served` beats `shared` only write-only: 1.2-1.3x at S=4, 1.5x
at S=8, 2.2x at S=11; it ties at 50/50 with S=11 and loses at 50/50 below
(0.5-0.75x) and at 99/1 (5-25x). Its p99.9 is WORSE than shared's in every
row (74-197 us against 27-90 us). The thread-level spike's 4-15x win (spin-
waiting threads) does not survive parking.

**With S0b (§3.4, PROVISIONAL: Mac only; an idle-box Linux re-measure comes
before any release claim).** The owner reaches 12-15 Mops/s with a p99.9 of
13-29 us; `served` now beats `shared` at 50/50 (1.16x at S=4, 1.48x at S=8,
1.92x at S=11) and write-only (2.2-4.4x), and still loses at 99/1 (5-9x).
DEC-1189-7 (b) (2026-11-28): S0b landed once its `ask` cost was shown to be
a layout effect, not the change (§3.4).

**S1 landed (2026-11-28; the user reversed DEC-1189-6 (a) after the S0b
numbers).** The runtime (`velo/lang/served.h`, velo_lang_rt): the owner task,
its MPSC request stack and doorbell, and a plain open-addressing table that
owns its entries (a malloc'd copy per str key and value, freed on overwrite
and delete; the table halves below an eighth live), so a write-heavy Dict
stays the size of its live entries (the user's requirement; velo_lib's
hashmap is keyed by C strings, so it does not fit). The language, both
backends (§5): the qualifier, every op rewritten to one call node and one
park, int-like, str and bytes keys, scalar, str and bytes values (S2's
planned str slice rode along). Pinned by `test_lang_served`,
`test_lang_served_xcore`, `test_lang_codegen_served` (absolute output, every
block context), `test_lang_typecheck_shared`'s served rows, the
`scoped_pools_rss` fixtures `served_*` (each with teeth: §5.3) and the
`served` contender of `bench/shared_coll/bench_dict.velo`.

**NEXT: everything after S1 is 0.1.5 (the user, 2026-11-28).** Iteration
and the rest of the Dict surface, `with d.transaction():`, a `@snapshot`
read, struct keys and values, the idle-box Linux re-measure, and three
design issues: §6, written for a lane that starts cold.

## 1. What this is

`shared Dict` (docs/shared-collections-design.md) is the read-mostly kind: a
reader takes no lock and sends no message, a writer commits a new ptrie root
by CAS, and writers collapse as they grow (#675, #1189's grid: 3-7 Mops/s at
50% writes or more from S=8 on). A `served Dict` is the write-heavy kind: one
owner task holds a plain Dict and applies every op in arrival order, so every
op is atomic, a writer never retries, and a multi-key update can be one
message (DEC-1189-4's later block).

The price is the language catch the issue named: an op waits for a reply, so
it PARKS, and a sync function cannot use one.

## 2. Surface (the rulings)

- `d: served Dict[K, V] = {}`; `served Dict[K, V]()` where no annotation
  fixes the type; `served Dict[K, V](d)` copies Dict `d` in. R104's rules:
  CONTEXTUAL (only `served` before a type name is the qualifier), a DISTINCT
  type assignable neither to nor from `Dict` or `shared Dict`, and `served`
  and `shared` exclude each other.
- Ops, slice 1: `d[k]`, `d.get(k, default)`, `k in d`, `len(d)`, `d[k] = v`,
  `del d[k]`, and `d[k] += v` as ONE op (the owner reads and writes). Each
  op is one request and one reply; ops from one task apply in its order.
- Every op parks (DEC-1189-3 (a)), reads and writes alike, so read-your-
  writes is free. A served op in a sync function is refused with `recv`'s
  hint: a park point is a park point.
- Multi-key (DEC-1189-4 (a), a later slice): `with d.transaction():`, the
  shared block's word; the owner runs the body as one message, so it never
  retries, and the body follows the shared block's rules (no park, no outer
  binding).
- The handle crosses `spawn` and channels as a shared handle does; its
  lifetime is the minting task's channel pool, and the owner stops with it.
- Later: iteration and `copy()` (a plain Dict out of one message), str and
  struct keys, fire-and-forget writes as an opt-in (they need backpressure
  and a read-your-writes rule).

## 3. The spike

### 3.1 The bench

`bench/bench_served_dict.c ARM P S MIX uniform|hot [SECS [ROUNDS]]`. Arm
`served`: S client schedulers (SERVED_TPS client tasks each) and one owner
task on its own scheduler. A client pushes its op onto its scheduler's
single-producer ring (`SERVED_INBOX=stack`: one lock-free MPSC stack) and
awaits a fresh future; the owner drains the rings, applies
each op to an open-addressing map in arrival order and fulfils each future.
Arm `shared`: the same client tasks read and write the ptrie (combining on).
Each round checks every key. `notes/adapt2-1189/bench-owner-dict.patch`'s
thread-level bench (spin-waiting threads, no parking) is the ceiling: 27-54
Mops/s for the actor on the 32-thread desktop.

### 3.2 Where a parked op's time goes

The first Linux profile (4 client schedulers, 8 tasks each, 50/50): 26% of
all samples in `velo_scheduler_io_wakeup_signal`'s `write()`, and the owner
then queued on the shared sync mutex `future_wake_remote` takes to broadcast
the work cond, for every op. The owner pays both serially, so it topped out
near 1.4-1.7 Mops/s on the Mac and 2-3 on Linux, below `shared Dict` at
every mix. Coalescing both (a pending flag on the wakeup pipe, a parked flag
the engine sets before its cond wait) took the same cell from 1.7 to 7.4
Mops/s on the Mac.

### 3.3 The Mac grid

Mac mini M6 (2 Super, 4 Performance, 6 Efficiency cores), 2026-11-28, Release
at 958cad7dc plus this slice, 1M prefilled int keys, 1 s per round after a
0.5 s warm-up, 7 rounds per cell interleaved round-major (every cell and arm
once per round), every run caged. macOS cannot pin a thread; every engine
thread asks QOS_CLASS_USER_INTERACTIVE. No round had a client scheduler
below 0.6x the fastest (an E-core lag), and the spreads are tight, so the
rows do not depend on placement; read them as relative. Medians in Mops/s
(min-max), median p99.9 per op; `served/N` = N client tasks per scheduler.

| keys S read% | shared | served/1 | served/8 | served/32 | best / shared |
|---|--:|--:|--:|--:|--:|
| uniform 4 99 | 66.8 (0.3 us) | 4.9 (18 us) | 7.6 (74 us) | 8.8 (98 us) | 0.13x |
| uniform 4 50 | 12.7 (4.1 us) | 5.0 | 7.6 | 8.7 (98 us) | 0.69x |
| uniform 4 0 | 6.8 (27 us) | 4.9 | 7.5 | 8.8 (98 us) | 1.29x |
| uniform 8 50 | 9.2 (31 us) | 2.1 | 5.1 | 6.9 (148 us) | 0.74x |
| uniform 8 0 | 4.7 (37 us) | 2.1 | 5.1 | 6.9 (148 us) | 1.48x |
| uniform 11 99 | 111.7 (0.8 us) | 2.2 | 4.7 | 6.3 (197 us) | 0.06x |
| uniform 11 50 | 6.5 (74 us) | 2.2 | 4.7 | 6.3 (197 us) | 0.97x |
| uniform 11 0 | 2.8 (90 us) | 2.2 | 4.7 | 6.2 (197 us) | 2.21x |
| hot 4 0 | 7.1 (27 us) | 5.0 | 7.6 | 8.8 (98 us) | 1.24x |
| hot 8 0 | 4.7 (37 us) | 2.1 | 5.1 | 6.9 (148 us) | 1.47x |
| hot 11 0 | 2.9 (82 us) | 2.2 | 4.7 | 6.3 (197 us) | 2.16x |

S0's own effect, the same cells without it (served/8): 1.7 Mops/s at S=4,
1.5 at S=8, 1.3 at S=11 at every mix, against 7.6 / 4.8 / 4.4 with it (the
MPSC stack inbox; the per-scheduler rings add 0-0.3). Every row:
notes/ownerdict1/table1.md (the master runtime against S0, stack inbox) and
table2.md (S0, per-scheduler rings); raw rounds grid1.out, grid2.out.

The owner is the ceiling: one task serving every op runs out near 9 Mops/s
(about 110 ns per op: the map, the request's cache line, the fulfil and the
remote route), and more clients add queueing, not throughput.

### 3.4 S0b, and the `ask` control

Mac mini as §3.3, 7 interleaved rounds, S0 against S0 + S0b (served with 8
client tasks per scheduler, uniform keys; notes/ownerdict1/table3.md):

| S | served S0 | served S0+S0b | shared (either) |
|--:|--:|--:|--:|
| 4 | 7.4 (p99.9 74 us) | 14.7 (20 us) | 12.6 at 50/50, 67.6 at 99/1 |
| 8 | 5.1 (82 us) | 13.6 (13 us) | 9.2, 98.5 |
| 11 | 4.7 (98-106 us) | 12.3 (29 us) | 6.4, 112.4 |

The served rows are the same at every mix (the owner is the ceiling); shared
moves 1.00x under S0b.

The VM `ask` control (`owner` + w askers, `velo --cores w+1`): 25 rounds
with S0 always first read 0.91x (w=4) and 0.89x (w=8), with bootstrap
intervals clear of 1. Counters built into both variants showed the VM cluster
never reaches the changed code (no cond wait, no gated broadcast), and 16
rounds in rotated order put a second S0 binary with dead counters at S0b's
numbers (w=4: 1277 against 1265 kops; w=8: 797 against 748-798), with the
first S0 binary alone fast and bimodal (1394, 874). The gap is that
binary's code layout, not S0b. Native `ask` reads 0.99-1.00x. Raw rounds:
notes/ownerdict1/grid4.out, grid5.out, grid6.out.

## 4. Slices

- **S0, the runtime wake (landed).** `io_backend_wakeup_signal` writes the
  wakeup pipe only when no byte is pending, for EVERY cross-scheduler signal
  (an enqueue, a bus send, a shutdown, a resolve); `future_wake_remote`
  broadcasts the work cond only when the home scheduler is parked on it.
  Every cross-scheduler future benefits (`ask` / `reply`, offload jobs,
  `await`). Pinned by `test_io_wakeup_signals_coalesce_until_drained` and
  `test_cross_scheduler_resolve_racing_deep_sleep_never_loses_a_wake`.
- **S0b, the enqueue broadcast (landed).** `velo_scheduler_queue_task`
  takes the cluster mutex to broadcast the work cond only while the count
  `velo_scheduler_cond_sleep_begin` keeps (scheduler.c; the contract in
  velo/core/internal.h) holds an engine parked on it: an engine counts itself in and fences before its
  wait predicates, an enqueue publishes, fences, then reads the count. It
  keeps "wake every sleeping core so it can steal": a counted thief is
  woken; an uncounted core is awake and finds the task. Pinned by
  `test_cross_thread_enqueue_racing_deep_sleep_never_loses_a_wake`.
- **S1, the qualifier.** Parser and checker (R151's table, R104's
  construction, the sync-function refusal); the runtime `velo_lang_served_*`
  in velo_lang_rt (the owner task, the MPSC stack, int keys and values);
  the VM's opcodes; the C backend's gate and emitter; every block context;
  the shared plans (a served op is a park position in `exit_plan.c` /
  `fault_plan.c`, as `ask` is); codegen-parity cases.
- **S2** str keys and values (landed with S1). **S3** `with
  d.transaction():` and **S4** iteration and `copy()`: 0.1.5 (the Current
  state's list).

## 5. S1: the language

### 5.1 One op, one call node, one park

The checker (typecheck_served.c) rewrites every op on a served Dict into a
flagged call of a reserved name (`served___get`, `___get_or`, `___has`,
`___len`, `___set`, `___del`, `___update`, the handle at items[0], an
update's augmented token a fourth, int-literal operand,
`velo_lang_served_update_token`, so the reflect/reify round trip keeps it),
the List operators' precedent. So ONE node is one park position, and every rule that knows a
parking call applies with no rule of its own: the waits census
(typecheck_defer.c, `velo_ast_call_kind_is_served_op`) refuses one in a
defer or errdefer body, a generator, a dunder and a shared transaction (the
"sync function" of DEC-1189-3: the places `recv` is refused, with its
wording); the cancel plan keys it; the C backend's park hoist roots a nested
one. The VM compiles the handle, the key and the value, then ONE `SERVED`
opcode that posts once (vm->served the phase), parks on the request's future
through the recv park, and pushes the answer. Natively a served op lowers
only at a statement's root (`x = op`, `x: T = op`, a bare op;
`stmt_served_call`), as the `CG_STMT_SERVED_PARK` shape: post into the
task's slot `velo__sv`, park on the future, then the statement lowers with
the op read by `velo_cgserved_take`; `return`, `if`, `match` and an
augmented store bind it first (the hoist), and an op the hoist cannot root
declines. No Domain deadline bounds the wait on either backend: the owner
answers every request, a stopped owner by failing it. So a loop whose only
park is a served op is not cut by its Domain's deadline, as a compute loop
or a `shared Dict` loop is not.

### 5.2 The reviewer's two questions (settled 2026-11-28)

- **Can the run's stop sweep end the owner before a minting task's cleanup
  writes the Dict (SERVED_STOPPED from a `finally`)?** Not reachable: velo
  has no `finally`, and the only user code that runs after a task's last
  statement is a `defer` / `errdefer` body, which cannot hold an op (the
  waits rule, on both backends: `served_defer_rejected`,
  `served_errdefer_rejected`). A task still running normal code when a fault
  ends the run is cancelled at its next park, before any answer it could
  read: a Domain whose child faults, with siblings hammering the Dict, prints
  exactly the one fault line on both backends at 1 and 4 cores.
  SERVED_STOPPED stays the defensive answer of a closed owner (both backends
  forward the kind `velo_lang_served_take` returns; faultmsg_census lists it
  as a `shared` row), pinned at the runtime by `test_lang_served`.
- **Does an owner parked on its doorbell hide a deadlock?** No: the run
  still reports `deadlock: every task is waiting and nothing can wake one`
  after draining the parked task's defer, on both backends
  (`served_deadlock_reported`; by hand also at `--cores 4`).

### 5.3 Memory pins and their teeth

`tests/rss/served_overwrite_10m.velo` (10M overwrites over 1000 str keys:
15 MB VM, 3 MB native), `served_churn.velo` (a million str inserts and
deletes: 14 MB / 3 MB) and `served_grow_1m.velo` (three Dicts grown to 1M
int keys in turn, the first refilled with new keys: 119 MB / 108 MB, one
table). Each fails on both arms with its free neutered in a scratch copy:
the replaced value kept (overwrite, over its 48 MB cap), a deleted key and
value kept (churn, over 32 MB), no shrink and no tombstone rehash (grow:
241 MB / 230 MB against a 160 MB cap; one Dict refilled alone is no test of
the shrink, since the insert path's same-size rehash also clears tombs).

## 6. The 0.1.5 remainder (moved by the user, 2026-11-28)

Everything after S1. A lane starts here: read §2 (the surface) and §5 (how
S1 lowers an op), then take one item per slice.

- **Iteration and the rest of the Dict surface:** `for k in d`, `keys()`,
  `values()`, `items()` and `copy()` (S4: a plain Dict out of one owner
  message), `setdefault`, `pop`, `update`, `|`/`|=`, `==`, printing one. Each
  is refused today naming "not supported yet"
  (typecheck_served.c `tc_served_method`, typecheck_call.c's print arm,
  typecheck_stmt.c's unpack arm); each new op is one more reserved name and
  call kind (§5.1), lowered by the VM's SERVED opcode and
  CG_STMT_SERVED_PARK, with a velo_lang_served_op_t verb in served.h.
- **`with d.transaction():`** (S3, DEC-1189-4): the body runs on the owner as
  ONE message, so it never retries; the shared block's rules (no park, no
  outer binding).
- **A `@snapshot` read**: a consistent read of several keys without a
  transaction (design open; file a DEC before coding).
- **Struct keys and values** (today the shared Dict's int-like, str and
  bytes keys and scalar, str and bytes values).
- **The idle-box Linux re-measure** of `served` against `shared`
  (`bench/shared_coll/run.sh`; the `served` contender of `bench_dict.velo`
  landed with S1) before any release claim: §3.4 is the Mac's.
- Design issues: a reusable per-client reply slot (no future per op); an
  opt-in Domain deadline on a served op (today no deadline bounds the wait);
  the engine wake design (#1566) rebases onto S0 and S0b.
