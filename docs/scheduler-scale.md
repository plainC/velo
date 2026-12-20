<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Scheduler scale — the ~3072 target, and @extern runtime declarations (gitea #33)

## Current state (2026-10-12): MOSTLY COMPLETE - S1-S8, the widening arc and #449 termination detection shipped; complex-extern slice C DEFERRED

Status: design + slice plan for the ~3072-scheduler target and gitea #33
(`@extern` runtime declarations). Per the doc: S1-S4 SHIPPED 2026-08-18, S6
and S7a/S7b-1/S7b-2/S7b-3 slice 1 SHIPPED 2026-08-21, S8 SHIPPED 2026-08-21,
sync-call-to-async widening arc SHIPPED 2026-08-22, complex struct ARG/RESULT
slices A and B SHIPPED 2026-09-05. S5 (front end) is 5583107a.

Landed (git log):
- Epic design: 70b87f71; W0 wire the cross-core pipeline into boot: c8737328
- S1 lazy cluster-sized bus table: c13d2588
- S2 bounded random stealing: 1775b6bc
- S3 ceiling raised to 4096: 34154976
- S4 non-velo scheduler split: 0cb53f7a; Q3b dedicated tier on lang boots:
  b0250a16
- S6a pairless-host keep-alive: 58b466bd; S6b runtime= VM dispatch: 5ac086d9
- S7a noreturn native half: 462a2d5f
- S7b-1 complex native half: a3feb626
- S7b-2 R1 + R3 bounded deadlines, no-park refusal: 7c47bff6
- S7b-3 slice 1 str arguments: 05384693; S7b-3 residue (noreturn admits
  native-struct arg): be1eade1
- Q-TIER-RESIDUE: cadd9204; complex-tier flake was a race: 403f62c3
- S8 ticks measuring tool: e29db70f
- Widening arc: PQ-ASYNC e8ac54d3, GIR1 bare -> None complex call 49c7ea4e,
  ledger docs 037fc9f7; CPLX-CALLEE-HANDLES 634e63aa; CPLX-LOOP-ROOT 0f0eea7c.
- Complex struct design (DEC-CX-* ruled 2026-09-05): a8152e4b, census fix
  ff330569; Slice A ARG c097e94f; Slice B RESULT (<=128 B) 55d122a1.
- Q3 amended, gitea #449 (2026-10-12): termination groups for the ordinary
  cores — "Q3 amended" (inside "### S4"); DEC-449-1..7; #450 foreign-producer hold
  implemented (process-global, `foreign_producer.h`).
- gitea #488: a `--cores N` deadlock is FINALIZED, not abandoned — the
  group's quiescence hook cancels the entry on its home core (DEC-482-2
  amended).

Open DEC / residue:
- Slice C (DEFERRED): complex struct arg-with-writeback or struct > 128
  bytes; needs the region hand-off (velo_region_create / promise_fulfill_
  region / region_adopt), and a user ruling. No consumer yet.
- DEC-CX-3 (ruled): input-only on BOTH sides; VM suppresses struct-arg
  writeback on the complex dispatch path. DEC-CX-4: modelled-offset contract
  inherited.
- Still declined by name (widening arc): nested-expression complex calls,
  gate-refused containers, container-beside-a-Domain mix; str RETURN from a
  complex extern.
- Census rows 3-7 follow-ups (broadcast walks are O(MAX); QSBR entries
  cache-line padded): re-audit before raising MAX again.

**Next slice reads:** for slice C: "COMPLEX struct arg/result - DESIGN",
"Slice C", "DEC-CX-4" (inside "### S5-S7"), then "S7b-1" and "S7b-3 slice 1".
For core scale work: "## Census: what actually binds at 3072", the S1-S4
sections. For classifier/gate changes: "### The sync-call-to-async WIDENING
ARC" and "## Order and rationale" (the four-axis sweep warning).


The design step for the scheduler-scale epic (user-set, 2026-08-17). This
supersedes `dynamic-scaling.md` row 9's "defer until a >64-core target is
real": the target is real — **~1024 cores on an ultimate CPU × a multiplier
of 2–3 ≈ 3072 schedulers**, where the multiplier exists to absorb EXTERNAL
non-velo code (blocking or long-running `@extern` calls) that would
otherwise stall velo tasks. That is also why the epic bundles gitea #33:
the dedicated-scheduler machinery the multiplier pays for is the same
machinery a *complex* or *never-returning* extern needs.

This is a design document with a slice plan, not a commitment log. Facts
below were censused 2026-08-18; re-census before each slice (the recorded
rule — a widening un-masks the next constraint).

## Census: what actually binds at 3072

| # | Site | Today | At 3072 | Verdict |
|---|---|---|---|---|
| 1 | `velo_pipeline_init` (task_pipeline.c:196) | EAGER N×(N−1) bus allocation. **W0 (shipped 2026-08-18) wired it into `run_cluster`** — for the project's first two years only tests called it and cross-core send/signal REFUSED in shipped binaries; `--xcore-selftest` is the pin. Measured: `--cores 64` maxRSS 2.9 → 19.4 MB with the eager matrix; `--cores 4` unchanged | ~9.6 KiB/bus ⇒ **~87 GiB** at scale | **the binding constraint** — S1 replaces the eager mint with the lazy table |
| 2 | `velo_scheduler_t.inbound_buses[MAX]` (types.h:1190) | fixed 64-pointer array embedded | raising the CONSTANT alone grows EVERY scheduler by 8 B × MAX (24 KB each at 3072; 72 MiB across a full 3072-scheduler cluster) | must become cluster-sized — the unconditional cost of a constant bump |
| 3 | steal sweep (engine.c:201, inside `velo_engine_tick`) | O(N) lock-probe over every peer per idle pass (`queue_lock` taken on EVERY probe, before any fast gate) | 3072 probes × every idle core | quadratic probe traffic; needs bounded probing |
| 4 | `g_velo_schedulers[MAX]` (task_pipeline.c:125), QSBR `g_participants[MAX]` (qsbr.c:49) | 64 entries | pointers: 24–32 KB; QSBR entries are CACHE-LINE PADDED (64 B each, static-asserted) ⇒ **192 KB at 3072, 256 KB at 4096** | fine, but derived from the REAL entry sizes — re-audit before raising |
| 5 | `VELO_TASK_SCHED_ID` home field (macros.h:193) | 16 bits, sentinel `VELO_SCHEDULER_ID_NONE` = 0xFFFF (task_pipeline.h) | 3072 ≪ 65535 | fine (~21× headroom) |
| 6 | broadcast walks (engine.c:432 shutdown wakeups, scheduler.c:561 DEFERRED reopen) | **O(MAX), not O(cluster)** — they loop the full constant | 4096 iterations regardless of `--cores` | fine (rare), but note the shape |
| 7 | `--cores` validation + help text (cli_options.spec:38) | bound derives from the constant; only the help string hardcodes "(1-64)" | — | text update only |

The bus arithmetic, measured by `sizeof` probe (excludes malloc overhead):
one envelope is **152 B** (three `int` + padding + `size_t` + the 128 B
payload), one `velo_zero_alloc_bus_t` is 64 slots + two cache-line-aligned
cursors = **9856 B ≈ 9.62 KiB**, and the eager init mints one per ordered
pair. 64 schedulers ⇒ **37.9 MiB** (4032 buses); 3072 ⇒ **86.6 GiB**. The
matrix is also almost entirely DEAD weight: a pair's bus carries traffic
only when a task on one actually messages a task on the other.

## Design

### S1 — cluster-sized, lazily-filled bus table — SHIPPED (2026-08-18)

The WIRING half shipped as W0 (2026-08-18): `run_cluster` boots wired,
fatal on failure, and `--xcore-selftest` pins a real core-0→core-1
delivery through the actual boot — the pin no unit/integration test can
hold, since they all wire their own pipelines. The CHEAP half landed as
S1: `run_cluster` now only SIZES each scheduler's table
(`velo_scheduler_set_cluster_size`, before any thread starts) and every
lane is minted on a pair's first cross-core send/signal
(`velo_bus_lane_acquire`, the one lazy-mint spelling both producer
sites call). MEASURED: `--cores 64` maxRSS back to ~3.1 MB from the
eager matrix's 19.4 MB; `--xcore-selftest` green through the lazy path
(the selftest's delivery IS a first-contact mint now).
`velo_pipeline_init` remains as the TEST-FACING eager wiring (sizes and
pre-mints, the semantics the pipeline tests were written against);
`velo_scheduler_buses_fini` is idempotent and called from BOTH
`velo_scheduler_destroy` and `velo_pipeline_destroy` so no teardown
order leaks a minted lane.

TSan finding recorded IN-SLICE but PRE-EXISTING (reproduced at HEAD
with cleanly rebuilt binaries, explicit targets): the `SanitizeThread`
suites fail on races that predate S1 — `velo_worker_attach`'s plain
`g_velo_schedulers[]` publication vs the steal sweep's read
(task_pipeline.c:163 / engine.c:206), the plain `shutdown_requested`
flag (engine.c:387/162), and `velo_task_wake_on_message`. None names
`inbound_buses`/`cluster_size`/`velo_bus_lane_acquire` — the S1
publication edge is clean under a 10× selftest soak and the four
failing suites; signature diff baseline-vs-S1 shows only summary-frame
jitter on the same pre-existing pairs. These races are S2/S3 territory
(the steal sweep and `g_velo_schedulers` are exactly what those slices
touch); fix there, not as an S1 rider.

AS SHIPPED (the bullets below are the record, not a to-do list):

- THE TABLE'S OWNER: the per-scheduler table is
  `_Atomic(velo_zero_alloc_bus_t *) *inbound_buses` + `uint32_t
  cluster_size` (types.h). `run_cluster` calls
  `velo_scheduler_set_cluster_size(sched, n)` per scheduler before any
  thread starts (`velo_engine_create` is untouched); the TABLE pointer is
  **written once before any thread starts, never after** (same-n re-size
  is a no-op, different-n refused). A scheduler whose table was never
  sized (a bare unit-test scheduler) keeps refusing cross-core delivery
  exactly as before the wiring: the producer paths NULL-check the table
  before the slot.
- Buses mint LAZILY on a pair's first cross-core **send or signal** —
  BOTH producer sites route through the one spelling,
  `velo_bus_lane_acquire` (wiring only send would leave cross-core
  terminate of a never-messaged peer impossible). SLOT PUBLICATION IS A
  CAS, not the bare release store the design here originally called for:
  producing INTO a lane is single-writer, but that rests on "at most one
  live thread holds `tl_velo_this_thread_scheduler_id == S`" — a
  PRODUCTION property (one `velo_worker_attach` per engine thread) that
  the unit suite deliberately breaks (test_pipeline.c re-binds the main
  thread to an id a mock scheduler thread also holds), and two producers
  racing a bare store would strand a bus plus every envelope in it. CAS
  costs once per pair ever. The drain's per-slot acquire load pairs with
  the publish, and the drain bounds by `cluster_size` ALONE — the same
  authority the mint admits lanes by (a `min` with `num_schedulers` could
  strand a minted lane undrained).
- `velo_pipeline_init` KEPT as the test-facing eager wiring (sizes AND
  pre-mints — the semantics the pipeline tests were written against);
  `velo_pipeline_destroy` walks all registry slots calling the idempotent
  `velo_scheduler_buses_fini`, which `velo_scheduler_destroy` also calls
  (dual owner; whichever runs first frees, the other sees NULL).
- `velo_bus_init`'s doxygen lie fixed: it returns NULL on allocation
  failure and the producers refuse the delivery — the exact unwired
  posture, no partial state.
- Pins shipped: `test_signal_cross_core_lazy_mints_bus_lane` (lane NULL
  after sizing → minted by the signal → reused on the second delivery),
  `test_signal_cross_core_unsized_table_returns_false` (the re-aim of
  `..._no_bus_lane_returns_false`, whose premise the lazy mint inverted),
  the `--xcore-selftest` boot pin now exercising first-contact minting,
  and the direct-write fixtures (test_pipeline.c) size tables first and
  tear down via `buses_fini` (no bare `free()` of lanes).

### S2 — bounded random stealing — SHIPPED (2026-08-18)

The full O(N) sweep is replaced by K probes per attempt, K =
min(num−1, `VELO_CONFIG_STEAL_PROBE_BUDGET` = 8): the last SUCCESSFUL victim
first (temporal locality; cleared when it comes back empty), then the
remaining budget as a RING WALK from a per-attempt random start
(per-engine xorshift64 in `velo_engine_t` — no `rand()`, no shared
state, seeded deterministically per core so a stealing pathology
reproduces run to run). A failed attempt falls into the existing
backoff ladder unchanged; the DEFERRED-gate band skip rides inside
`velo_scheduler_steal` untouched.

IN-SLICE DECISIONS, recorded:
- **Ring walk of DISTINCT peers, not iid uniform draws.** The design
  here originally said "K−1 uniform-random victims"; iid draws with
  replacement can waste the whole budget re-probing one peer, and —
  decisive — they make per-attempt coverage probabilistic even for
  num ≤ K+1, which is exactly the regime where today's suite asserts
  participation. The random-start ring walk probes K distinct peers, so
  for num ≤ K+1 — num ≤ 9 at the default budget, NOT "today's scales":
  --cores accepts up to 64 — it reproduces the pre-S2 full sweep exactly
  (modulo order) and every existing completion/participation assertion
  holds BY CONSTRUCTION. For 10 ≤ num ≤ 64 coverage per backoff window
  is probabilistic (per-peer ~90% at num 32, ~66% at num 64 across the 8
  pre-sleep attempts), so an idle core CAN deep-sleep next to a loaded
  peer it never probed — which the O(N) sweep could not. What keeps that
  live: `velo_scheduler_queue_task` broadcasts `global_work_cond`
  whenever an engine is counted parked on it
  (`velo_scheduler_cond_sleep_begin`, velo/core/internal.h), and the woken
  core resets `steal_attempts` and re-draws.
  The broadcast covers new ENQUEUES only, not a peer's pre-existing
  backlog — a residual CLOSED by Q2 (2026-08-19): one full
  O(steal_domain) sweep runs at the deep-sleep boundary
  (engine_steal_full_sweep, steal_attempts reaching 8), so a descent
  into the deep arms proves no in-domain peer had stealable backlog AT
  THAT INSTANT (a task enqueued after its lane was swept is covered by
  the broadcast, not the sweep — the same edge-trigger window the
  pre-S2 design had); the hot path stays O(K). The sweep pre-screens on
  a relaxed `ready_count < 2` read before touching a victim's
  queue_lock (review-required: at domain 4096 a wake wave re-arms every
  idle core to sweep ~40 us later, and unscreened that is O(N^2)
  spinlock acquisitions on exactly the locks the working cores need;
  sound because velo_scheduler_steal re-checks the count under the
  lock). Pins: `test_full_sweep_finds_any_backlog` (helper
  exhaustiveness — TOP lane victim — plus the domain-0 fence) and
  `test_full_sweep_wired_at_deep_sleep_boundary` (the WIRING: 80
  cond-less schedulers, the 8 pre-sleep windows replayed through the
  extracted walk from the engine's own seed to pick a provably-unprobed
  peer — 8x8 = 64 < 79 — so RUNNING can come only from the sweep;
  review-contributed, and it kills both a neutered call and an == 9
  trigger, re-planted 2026-08-19).
- **The at-risk assertion survived unweakened** for that reason:
  `test_work_stealing_backoff.c` asserts cores 1 and 2 each processed
  work; at TEST_CORES=3, K = 2 = full coverage per attempt.
- **num_schedulers == 0/1 guard**: `num − 1` underflows at 0 and the
  random start is `x % num` — both are behind an explicit `num > 1`
  fence (the old sweep degraded silently; the bounded one must too).

Pins: `test_bounded_probe_finds_far_victim_and_records_affinity`
(tests/unit/test_engine.c) — 12 schedulers, one loaded victim at the TOP
lane, budget 8: eight attempts must find it (liveness beyond a single
budget's horizon) and record it as the affinity victim. The pin drives
the extracted attempt `engine_steal_bounded_probe` DIRECTLY, not the
tick — Q2's review re-planted the dead rng against the original
tick-level form and the whole suite stayed GREEN: the Q2 full sweep
rescued the tick, silently deleting these teeth, so the attempt was
extracted (2026-08-19) and the plant re-caught. As re-planted: a dead
rng (fixed start 0) fails `Expected Non-NULL` — the top lane is never
probed in 8 direct attempts; an unrecorded affinity fails the
affinity assert (`Expected 11 Was 4294967295`). AND the probe SET
itself: the review planted a wrap off-by-one and a dropped skip term and
the whole suite stayed green — the liveness pin cannot see the set — so
the walk is extracted as `engine_steal_ring_walk` and
`test_steal_ring_walk_probe_set` sweeps num × self × start × skip
asserting exactly-K distinct in-range non-self non-skip indices and full
coverage for num ≤ 9 (the property S4's routing/steal domain split will
lean on).

### S3 — raise the ceiling — SHIPPED (2026-08-18)

`VELO_CONFIG_MAX_SCHEDULERS` 64 → 4096 (first power of two ≥ 3072),
after S1 made the constant cheap. The audited `[MAX]`-sized set, as
shipped: `g_velo_schedulers` pointers (32 KB BSS), QSBR `g_participants`
(64 B padded entries, 256 KB BSS — and the SCAN axis the byte census
missed, caught in review: `qsbr_safe_epoch` swept all MAX slots once
per scheduler slice via the ptrie GC task, 74 ns → 8.5 us at 4096 with
two participants online; fixed in-slice with an empty-limbo early-out
before the epoch bump plus a monotone participant high-water mark
bounding the sweep) — both arrays left static — and the one
CRASH class: `run_cluster`'s three fixed STACK arrays (~150 KB of
frame at 4096) became heap blocks sized to the ACTUAL cluster,
allocated in a thin `run_cluster` wrapper around the renamed
`run_cluster_impl` so every FATAL boot path still frees them. The
`--cores` help text now DERIVES its "(1-4096)" from the constant via
the stringize helper (the bound expression already did).

MEASURED at the new ceiling on this 4-CPU box: `--cores 4096` boots,
drains and exits cleanly in 1.06 s at 148 MB maxRSS — the sized-table
math dominating exactly as S1 predicted (4096 tables x 32 KB of NULL
lanes ≈ 128 MB; the ~3072 target lands ≈ 75 MB); `--cores 64` is
unchanged (~3.2 MB). `test_scheduler`'s id-exhaustion cases now cycle
the full 4096-id space and cost ~2.3 s Debug — the raise's one suite
cost. The 16-bit sched_id field and `VELO_SCHEDULER_ID_NONE = 0xFFFF`
both stay outside the new space (ceiling 65535).

### S4 — the non-velo split (CLI + the dedicated pool) — SHIPPED (2026-08-18)

- `--extern-schedulers=N` (default 0, env `VELO_EXTERN_SCHEDULERS`):
  N DEDICATED schedulers boot at the HIGH indices
  `[num_cores, num_cores+N)`. The cores + externs SUM is bounded at the
  `run_cluster` wrapper (no single CLI option can hold a cross-option
  check).
- THE DOMAIN SPLIT, as shipped: `velo_engine_t` gains `steal_domain`
  beside `num_schedulers`. `num_schedulers` stays the ROUTING domain —
  dispatch_inbound, the bus tables (`set_cluster_size(total)`) and the
  backoff's multicore checks span every scheduler, dedicated included
  (a dedicated scheduler receives its jobs over the pipeline). The
  STEAL block reads `steal_domain` alone (budget, affinity guard, rng
  start, ring-walk bound); `velo_engine_set_steal_domain` clamps to the
  routing domain, and the boot sets `num_cores` on ordinary engines and
  0 on dedicated ones (never steal). The reader audit's two
  `num_schedulers > 1` backoff checks stay ROUTING as the right
  GENERALIZATION — but the review measured what actually happens today:
  `run_cluster` wires no sync pair (`velo_scheduler_set_sync` is called
  only by the lang boots and tests), so the cond-wait arm is
  unreachable and an idle dedicated engine CLEAN-EXITS ~0.3 ms after
  boot. The generalized peers count also covers an engine OUTSIDE its
  own steal domain (self subtracts only when inside).

  **S5 PREREQUISITES, recorded here so the next slice does not
  re-derive them:** (1) **DONE — Q3 (2026-08-20): the dedicated hold +
  staged cluster termination.** [AMENDED 2026-10-12, gitea #449: the
  ordinary cores now form a TERMINATION GROUP — see "Q3 amended" below;
  the dedicated half of this paragraph is unchanged.] The termination question resolved as a
  LIFETIME SPLIT, not full termination detection: ordinary schedulers
  keep NO sync pair (an idle ordinary core clean-exits, which is what
  lets the drain-join terminate at all), while the DEDICATED schedulers
  share ONE pair created by run_cluster, so an idle dedicated engine
  PARKS, wakes on cross-core dispatch, and is shut down by a STAGED
  join — ordinary threads joined first, then
  velo_engine_request_global_shutdown, then the dedicated joins. THE
  LIMIT OF THAT ARGUMENT, review-measured: once no ordinary core
  lives, nothing can ORIGINATE a dispatch — but work ALREADY
  dispatched (a queued task, a timer, a bus envelope) is DISCARDED if
  the flag beats the dedicated engine's tick (~1-2 ms wakeup-latency
  margin, quantified by a slow-wakeup plant: 1 ms → 0/20 failures,
  5 ms → 2/5). S6's extern dispatch must close this with a completion
  join (the caller parks on a future, keeping an ordinary core alive)
  or a drain-before-shutdown; today's only dispatcher, the selftest,
  closes it with its ACK handshake. The WAKE side is airtight in both
  halves and each is one spelling: queue_task broadcasts the target's
  cond, and a PIPELINE send is covered by the new
  velo_scheduler_has_inbound term in BOTH deep-sleep predicates (the
  review stranded an envelope 2 s under an unbounded cond_wait — the
  broadcast is heard only by a core already waiting, so the predicate
  re-checks the bus cursors under the mutex, exactly future_any_ready's
  role for remote resolves; a latent pre-existing gap for every
  multicore sync boot, closed here because this slice is the first to
  park a production engine specifically to receive dispatch).
  Release-side wake = velo_scheduler_wake_all (cond broadcast through
  an ANCHOR = the first registered scheduler WITH a pair — index 0 is
  ordinary and pairless in this boot — plus the wakeup-pipe walk),
  read by global shutdown and the DEFERRED reopen; its one-live-pair-
  group precondition is a Debug assert in the walk, not prose
  (disjoint pairs DO coexist in the tree — each lang boot mints its
  own — but never two live groups at a wake_all call). Pins:
  xcore_selftest_extern_hold (sender parks 50 ms — ~150x the old
  clean-exit window — dispatches to the LAST dedicated scheduler; the
  receiver ACKs back and the sender blocks on it then holds 20 ms, so
  the row is DETERMINISTIC in both directions; plants re-run after the
  ACK redesign: hold neutered → exit 1, shutdown lost → 20/20 hang
  [12/20 pre-ACK], index-0 anchor → 20/20 hang) and
  extern_scheduler_boot (the bare no-dispatch boot lifecycle;
  inherently timing-dependent — its comment says so and defers the
  deterministic claim to the hold row). (2) **DONE — Q3b (2026-08-20):
  the lang-boot tier seam.** `velo_extern_tier` (core, private header
  velo/core/extern_tier.h) boots `count` dedicated schedulers beside a
  single-core host: bus tables (core 0's included) sized to count+1,
  the Q3a pair on the dedicated schedulers ONLY (core 0 stays PAIRLESS
  — its idle drain-exit is the lang run's termination, and the tier's
  pair must be the one live group for wake_all's anchor; the template
  pair the single-core boots historically minted is created only
  tier-less), pool primed via velo_extern_pool_init(1, count), staged
  shutdown_join mirroring run_cluster. BOTH lang boots call it —
  vm.c's engine boot reads velo_extern_tier_set_count (threaded from
  --extern-schedulers in run_lang_file ONLY, so an embedded eval never
  boots a tier nor trips the global-shutdown request) and
  velo_cg_run_task reads the VELO_EXTERN_SCHEDULERS env var (an
  emitted binary has no velo CLI; one spelling,
  velo_extern_tier_count_from_env). The v1 seam is scoped to a FRESH
  process: core 0 must hold id 0 and the tier ids land contiguously at
  1..count, both checked loudly (a populated id space — the shell eval
  — must fail rather than prime the pool with wrong ids). The host's
  engine gets routing = count+1 and STEAL DOMAIN 1 (it must never
  steal a dedicated scheduler's queued extern jobs). Layering note:
  the env helper uses libc getenv — velo_os_getenv is velo_lib, and
  the upward reach from core failed test_lang_codegen's link exactly
  as the layer rule intends. Pins: test_extern_tier (pool primed,
  id-order acquire, and the LIVENESS case — cross-thread work queued
  onto a PARKED dedicated scheduler runs; plant: tier set_sync
  neutered → deadline failure) and the lang_extern_tier_boot system
  row (VM run under --extern-schedulers 2 at --log-level info; the
  boot's "booted N dedicated schedulers" INFO line on stderr is the
  row's DISCRIMINATION — output alone stayed green under a neutered
  set_count, review-planted; shutdown loss = hang = red). NOTE the
  config asymmetry, deliberate: the VM honours ONLY the CLI flag and
  an emitted binary ONLY the env var, so
  `VELO_EXTERN_SCHEDULERS=N tools/parity.sh` compares a TIER-LESS VM
  against a TIERED native — a useful cross-check, not a VM-tier run.
  S6 REMINDERS carried in extern_tier.h — already-dispatched work is
  not drained at shutdown, AND two open obligations the tier does NOT
  solve: a pairless core 0 exits IDLE even with a future-parked task
  (has_future_waiters gates only the poll), and queue_task's
  cross-thread wake fires only when the TARGET holds a pair, so a tier
  thread re-queueing onto pairless core 0 wakes nothing. S6's dispatch
  must solve keep-alive AND the return wake. **Since 2026-08-24 the
  TIER-LESS boot is pairless too** (single-core engines stopped
  configuring a multicore-only pair), so that second obligation is no
  longer tier-specific. It stays vacuous for tier-less today — there is
  no velo-owned foreign thread there, and the third-party `@extern`
  channel callback reaches the task through the BUS
  (`velo_task_send`), not `queue_task` — but it stops being vacuous the
  moment anything posts to a tier-less main scheduler via `queue_task`. (3) The in-process shell
  path passes 0 externs and `ps`'s
  sweep bound is a ROUTING-domain number (main.c passes cli.num_cores)
  — thread the flag through when the shell story lands.
- `velo_extern_pool` (core): mutex-guarded LIFO of idle dedicated ids,
  LOWEST id on top; release guards foreign ids and double-release
  (either would hand one dedicated scheduler to two acquirers). Booted
  `[num_cores, total)`; fini in the wrapper covers FATAL arms. S5–S7
  consume it: acquire on dispatching a complex/never-returning extern,
  release when a complex extern RETURNS, exhaustion = -1 surfaced as an
  ERROR naming `--extern-schedulers` — never an inline fallback.
- Pins: `test_extern_pool` (LIFO/exhaustion/guards/lifecycle);
  `test_steal_domain_fences_dedicated_schedulers` (a loaded dedicated
  scheduler is never stolen from, a domain-0 engine never steals; teeth
  planted — fence ignored fails it); the `extern_scheduler_boot` system
  row (2+2 through the real boot — the domain-0 idle/shutdown path
  nothing else exercises).

### Q3 amended — cluster-wide termination detection (gitea #449) — SHIPPED 2026-10-12

USER RULING 2026-10-12 (#449): option B. The prerequisite for #447's
multi-core language runtime; #450 (single-core foreign-producer keep-alive,
option C) is separate, and this design reserves its hook (below).

**The defect.** Q3's lifetime split let an idle ORDINARY engine take the
pairless clean-exit arm: a core whose only task was a parked receiver ran
its backoff ladder (yield x3, 10 us nap x4, one full sweep) and its thread
ended, and a message that arrived later for that receiver was SILENTLY
LOST — the cluster still joined cleanly. Measured: a 2-core 10k-round-trip
ping-pong stranded 33/50 trials. The exit arm ignored `mbox_parked` and
peer liveness, and `velo_task_send` broadcast only a PAIRED target's cond.
Neither contained fix works: "don't exit while parked" turns every
deadlocked await into a hang; "hold while a peer runs" still races.

**The primitive (`velo/termination.h`, `src/velo/core/termination.c`).**
A TERMINATION GROUP is a set of pairless schedulers that end together.
run_cluster enrols its ordinary cores (not the dedicated tier, which keeps
its pair and the staged join). A member never clean-exits on its own:
where a non-member returns IDLE, a member goes PASSIVE and parks on a
private wake; its engine returns IDLE only once the group is DONE.
Per member: `posted` (any producer thread; padded off its neighbours), `seen`,
`state = (generation << 2) | RETIRED | PASSIVE` (owner-written; every
transition bumps the generation), `sleeping`, and a mutex/cond pair.
Group: member count (the quorum, fixed before any engine thread starts),
a passive count (a filter that picks who detects — never part of the
proof), `done`, and the abandoned-task total. All protocol atomics are
seq_cst.

**The protocol.**
- PRODUCER (`velo_termination_notify(target)`): publish the event, THEN
  `posted++`, then if `sleeping` is set signal the target's cond under its
  mutex. Called by: cross-core `velo_task_send` and `velo_task_signal`
  (after the bus tail release), `velo_scheduler_queue_task` from a FOREIGN
  thread onto a pairless member (after the link; the owner's own re-queues
  — every yield — skip it on a thread-id test), `future_wake_remote` (after
  the state stamp), `velo_scheduler_request_report` (after the claim CAS:
  a passive member stays DRIVEN and must answer `ps`),
  `velo_scheduler_wake_all` (global shutdown, DEFERRED reopen) and
  `velo_engine_request_shutdown` (after the flag store). Non-member: one
  pointer test. A spurious notify is harmless.
- MEMBER, going passive (engine.c `engine_member_park`, at the bottom of
  the ladder where the pairless exit was): load `s = posted`; re-check
  the stop flags and every wake source (drain the buses, ready bands,
  report request, future poll, send-space probe); if nothing, record
  `seen = s`, then `state = passive, gen+1`; if this made the passive
  count reach the quorum, run the detector; then sleep while
  `posted == s && !done` (re-checked under the mutex after setting
  `sleeping` — the Dekker pair with the producer). Woken: if `done`,
  report abandoned tasks and return IDLE; else leave passive (gen+1) and
  tick again.
- DETECTOR (`velo_termination_detect`, any member): pass 1 — every member
  passive, sum the generations; pass 2 — every member passive, sum again,
  and for each non-retired member read `seen`, `posted`, then `state`
  again: require `posted == seen` and the state unchanged; DONE iff both
  passes succeed and the sums are equal. On success set `done` and signal
  every member under its mutex.

**Proof sketch (safety: DONE implies nothing can ever run again).**
Generations only grow, so equal sums mean each member's generation is
unchanged between its pass-1 read `a_j` and pass-2 read `b_j`: member `j`
was CONTINUOUSLY passive over `[a_j, b_j]`, and every such interval contains
the instant `T` between the passes — at `T` all members are passive.
Suppose an event `e` for member `j` was pending (published, unobserved) at
`T`. Its producer `p` counted it at `t'` after publishing it at `t <= T`.
If `p` is a member, `p` was active over `[t, t']` (one send call), but
passive over `[a_p, b_p]` which contains `T`, so `t' < a_p <= T` (a
NON-member producer gives no such bound — the #450 limit below; the boot's
own seed is queued before any engine starts, while every member is still
active at generation 0). Pass 2
read `posted_j` after `T > t'`, so that read includes `e`, and it equalled
`seen_j` of the passive entry that covers `T` (the state re-read rules out
a newer entry). `seen_j` was LOADED before `j`'s final emptiness check, and
it includes `e`'s count, so that load came after `t'` > `t`: the check ran
after `e` was published (the release publish, the seq_cst count and the
load order it) and saw it — `j` would have consumed `e` rather than gone
passive on that entry. Contradiction: nothing is in flight at `T`, every
member is passive, and a passive member becomes active only by an event —
so the group is permanently quiescent. LIVENESS: once the group is
quiescent, the last member to go passive (the one whose increment reaches
the quorum) reads states nobody changes any more and succeeds; a detection
that fails because some member transitioned or had `posted != seen` is
re-run by that member when it next goes passive (it was woken — the
producer saw `sleeping` or its re-check saw `posted` move).

**Wake mechanism.** A per-member mutex + cond from `velo/core/sync.h` —
POSIX pthreads, and on Windows `CRITICAL_SECTION` + `CONDITION_VARIABLE`
through the same seam, so the Windows arm IS this code (no pipe, no futex).
NOT the shared `global_work_cond`: #336 measured the pair at 10-50% on
enqueue because every enqueue broadcasts to every parked core. Here a
producer pays one RMW on the target's own `posted` line plus one load, and
locks only when that target is actually asleep. The member's TIMER arm
waits on the same wake (bounded by the deadline), so a cross-core event
also cuts a timed nap short — the non-member pairless timer arm still
sleeps the full deadline.

**Deadlock policy.** All members passive, nothing in flight, tasks still
parked = deadlock: the group terminates anyway — never a hang — and each
member with parked tasks logs ONE warning: `scheduler N: cluster
quiescent with K task(s) still parked (M on a mailbox receive, F on a
future) -- nothing can wake them (deadlock); abandoning`. The total is
`velo_termination_abandoned(group)`. The parked tasks are then torn down
exactly as before (the scheduler-teardown finalizers and the five
`velo_nursery_teardown_scopes` sites — this adds NO per-task registration,
so the cancel set and the finalizers are untouched).

**The drain-join.** run_cluster_impl step 5 is unchanged in shape: the
ordinary threads now end TOGETHER at detection (instead of one by one as
each idled out), then the staged shutdown of the dedicated tier runs as
before. The shell's core stays in its IO poll arm (never passive), so the
other cores park until the shell's `exit` requests global shutdown, which
wakes every member through `wake_all`. Deadlocked awaits that tests rely
on exiting: lang programs run on ONE core in a non-member boot (VM and
native), so their exit is byte-identical; every run_cluster command ends
by global shutdown (shell, client, server) or by a clean drain
(`--xcore-selftest`), so none hits the new warning.

**DEC-449-\* (choices the ruling did not settle; conservative each):**
- DEC-449-1: a task parked WITH a pending timer (sleep, receive/await
  timeout), an fd waiter, or an in-flight extern job (S6a) is live work:
  its member takes the timer / IO / S6a arm and never goes passive.
  Only mailbox and future parks with no deadline count as abandoned.
- DEC-449-2: the diagnostic counts what the scheduler can see — the
  `mbox_parked` list and the future-waiter registry. A bare
  `VELO_TASK_BLOCK` (a self-arranged wake, in no registry) is invisible
  and not counted.
- DEC-449-3: the exit status is UNCHANGED (run_cluster still returns 0):
  the warning names the deadlock and the count is an API; the exit policy
  is the embedder's (#447 can map a non-zero total to a failing status).
  **Mapped for the lang runs by gitea #482:** `velo prog.velo` (any
  `--cores`) and an emitted binary (any `VELO_CORES`) now map a non-zero
  total to a runtime error — DEC-482-1 below. run_cluster's own commands
  keep the 0 status.
- DEC-482-1 (recommended + implemented): a lang run that ENDS with tasks
  parked and nothing able to wake them is an ERROR, not a warning: the
  fault line `velo: runtime error: deadlock: every task is waiting and
  nothing can wake one` (one shared wording, faultmsg.h, so parity's
  fault-line check holds), exit 1 (a runtime fault's status), code
  VELO_ERROR_LANG_DEADLOCK. A run STOPPED (a global shutdown or a stop
  request) is never one. THE TEST IS THE ENTRY TASK: the run ended (the
  single core's idle exit — no timer, I/O waiter or extern job pending —
  or this group's detection) while `main` is still parked (its
  sched_state BLOCKED/BLOCKED_RECEIVE; every wake rewrites READY). The
  count reported is velo_scheduler_parked_counts on core 0, or this
  group's abandoned total read after every member joined. "Anything
  parked" was the first criterion and was rejected: it misreported the GI
  binding programs, whose `main` returns with a helper task left parked.
- DEC-482-2 (recommended + implemented): FINALIZE single-core, ABANDON
  across cores. On one core the host TERMINATEs the entry task
  (velo_task_terminate_local) and runs the engine again, so the entry's
  cleanup cancels and joins the whole tree (defers run, pools freed —
  ASan-clean). Across cores the group's detection is final (every member
  has returned), so the parked tasks are abandoned to the schedulers'
  teardown exactly as DEC-449-2 left them — reported, but their per-task
  state is not run down. Finalizing there needs a detector-level hook
  (cancel the entry INSTEAD of declaring termination when the quiescent
  group still holds parked tasks) — a follow-up, not this slice.
  AMENDED (gitea #488): finalized across cores too. The group's
  quiescence hook (lang_cluster.c, after the no-receiver drop found
  nothing to fail) queues a settler task on the entry's HOME core — the
  terminate must run there, a parked task's registrations being its home
  scheduler's owner-only state — and reports progress, so the group runs
  on: the entry's cleanup cancels and joins its tree on every core, and
  the group ends at the next quiescence. Once per run: a cleanup that
  itself deadlocks ends the group with those tasks abandoned to the teardown.
  The report is unchanged (the settler's parked census on the home core,
  read at the join).
- DEC-449-4: membership is OPT-IN (`velo_termination_add`). Members:
  run_cluster's ordinary cores, bench_multicore's unpaired mode and — since
  gitea #447 S1 — the ordinary cores of a `velo --cores N prog.velo` run
  (`velo/core/lang_cluster.h`, N > 1: core 0 on the caller's thread is a
  member too, and its engine returning is the program's end). Not
  members: the lang single-core boots (their idle exit is the program's
  termination, and option C is #450), the extern tier and every
  dedicated scheduler (paired; `add` refuses a paired scheduler).
- DEC-449-5: gated DEFERRED work stays ABSENT to quiescence, exactly as
  it is to the idle/exit decision (scheduler.h, reader 2 of 3): a group
  holding only gated work terminates. A reopen that lands first wakes the
  members through `wake_all`.
- DEC-449-6: a passive member is woken only by an event aimed AT IT,
  never to steal a busy peer's backlog — the same as before (an idled-out
  core never stole either). A steal-wake policy is #447's call, and the
  #336 numbers say not on every enqueue.
- A global stop (docs/async-terminate.md section 10) ends the group without the
  detector: members in their drains wait on `velo_termination_stop_settled`, which
  runs no hook and counts no hold, and `velo_termination_detect` refuses while a
  member is stopping and not yet retired.
- DEC-449-7: an engine stopped by request (`velo_engine_request_shutdown`
  or global shutdown) RETIRES: it counts as passive for good and its
  `posted` is no longer compared, so the rest of the group can still end;
  events sent to a stopped engine are lost by the stop, as before.

**#450 hold (IMPLEMENTED, process-global — DEC-450-1..4).** A
non-member producer (a foreign `@extern` callback thread, a dedicated
scheduler replying to an ordinary core) has its events COUNTED but cannot
be seen as busy, so its next event can be outrun by termination. It
attaches as a sender (its own scheduler id, inside every target's cluster
size) and takes `velo_foreign_producer_hold()` / `_release()`
(`include/velo/foreign_producer.h`), a process-global atomic count
mirroring `velo_extern_job_begin/_end`. While it is non-zero: the pairless
idle arm polls every 500 us instead of exiting or parking a member passive
(DEC-450-3: no wake pipe), the pairless timer nap is bounded to 500 us,
and `velo_termination_detect` refuses quiescence and notifies the
detecting member so its sleep returns and detection re-runs after the
release. After reading 0 the exit arm drains its inbound lanes once more
(the release is a RELEASE, the read an ACQUIRE), so a send-then-release is
never lost. Contract on the registrant: take the hold while the target is
provably live, release after the last send, never leak one (a leaked hold
spins every idle pairless engine at 2 kHz forever). The group-scoped
`hold_gen` variant first sketched here was not adopted: the detector
reads the count once, after its two passes, and rests on the contract that
a hold is taken while the group is provably live (a hold taken, sent on and
released inside the detector's window is a contract violation, as is any
hold taken after `done`). On the STOP path (a retiring detector) the
refusal notifies the first live member instead of the exiting one; with
every member retired the group ends regardless.

**For #447.** Boot N pairless schedulers, size the bus tables, create a
group, `velo_termination_add` each, start the engines, join them — the
group IS the program's termination; read `velo_termination_abandoned`
for the exit status.

**Cost (loaded box, indicative; bench_multicore Release, 25% scale, 3 runs
each, same box and hour).** Per event, what was added: a NON-member pays one
pointer test (pairless `queue_task`) or one call plus a pointer test
(cross-core send / signal, remote resolve); a member's OWN re-queue (every
yield) pays a pointer test plus a thread-id compare; a cross-thread event
for a member pays one seq_cst RMW on the target's own `posted` line plus
one load, and a mutex/cond signal only when that target is asleep. The
PAIRED path's code is unchanged (the member arm is an `else if` after the
pair test). Measured at load ~30 on the 32-CPU box (medians, 3 after-runs
vs 6 base runs): yield 0.96-1.00x, yield/u 0.89-1.00x, spawn/u 0.75-1.27x,
imbalance/u 0.88-0.98x — while the untouched PAIRED rows swung 0.61-1.39x
in the same runs, so nothing is resolvable above the noise; an idle-box
`tools/bench_report.sh` is the real number. `pingpong/u` (previously hung
at 10k round trips): 50k round trips at n=2 and n=4, 5/5 complete, rt
latency 1.9-7.4 us at n=2 against 9-21 us for the paired herd.

**Pins.** `test_termination_detection` (integration): the #449 repro at its
measured shape — 2 unpaired members, 10k round trips — and 4 members / 2
cross-core pairs, each side stalling its thread 3 ms every 997 messages so
the peer's core reaches the bottom of its ladder every time; a mutual
deadlock that must END with both warnings and `abandoned == 2`; a remote
future resolve and a late foreign-thread enqueue that must each wake a
passive member; the one-member group; the enrolment refusals. The cluster
is never told to stop — the group must end it (a watchdog fails a hang).
Review-requested per-SITE pins: a member stopped alone by request must
RETIRE so the held rest still ends (DEC-449-7); a report request (`ps`)
must wake a passive member to answer; a cross-core TERMINATE must wake a
passive member and run the victim's `terminate:` (not report it
abandoned). Teeth (tools/teeth_run.sh, one file reverted at a time):
engine.c → every member case fails (ping-pong strands at 996 — the first
stall); task_pipeline.c → both ping-pongs strand at 996 and the signal
case reports its victim abandoned; future.c → the awaiter never resumes;
scheduler.c → the late enqueue never runs and the report times out; and
one-line reverts of the retire call (hang guard fires), the
request_report notify and the signal notify each fail exactly their own
case. `bench_multicore`'s `pingpong/u`
now runs in every unpaired sweep (it was opt-in) and so in the
`bench_multicore_runs` gate.

### S5–S7 — gitea #33: `@extern` runtime declarations

The attribute grows TWO optional keys — `ticks` (int-valued) and
`runtime` (string-valued, two legal values) — and `ticks=<int>` is the
language's FIRST non-string/non-bool attribute argument: `meta_attr_t`
has exactly two kwarg kinds today (`keys` string, `bool_keys` bool), so
S5 adds a third list plus a `VELO_AST_INT` arm to the shared
`check_kwarg` validator — a validator change, not just a row change.
The illegal set, explicit so S5's negative rows can be written from it:
`runtime=` with any value outside {"complex","noreturn"}; `ticks` COMBINED
with `runtime=` (a declared constant cost contradicts "long-running" —
record this reason at the diagnostic); a non-positive `ticks`. The legal
declarations:

- `ticks=<int>` — a declared cost bound for a ~constant-time extern
  (NOT for O(n)-or-worse functions; the doc and the checker say so).
  Informational in v1: recorded on the decl, surfaced by reflection,
  assertable later. The default (no declaration) stays today's contract —
  called inline, assumed cheap.
- `runtime="complex"` — long-running: the call is DISPATCHED to a
  dedicated scheduler and the calling task parks on a future until the
  result arrives; velo yields after the call by construction (the park).

  **S5 NOW HAS A CONCRETE CONSUMER IN-TREE (2026-08-20).** The `sqlite3`
  standard module (gitea #37) binds SQLite through `@extern`, and every
  call blocks the scheduler thread: `sqlite3_step` on a real file does
  disk I/O and trips the cooperative watchdog. The module documents that
  limitation and `docs/lang/README.md` repeats it, both pointing at
  ordinary blocking-call discipline — which is the honest answer only
  until this lands. `sqlite3._step` is the first binding that WANTS
  `runtime="complex"`, so it is the natural first row of S5's positive
  tests: a real long-running extern, already shipped, with a parity case
  and an ASan-covered example behind it (`examples/sqlite3.velo`).
  Note the module's calls are ordinary blocking ones today and stay
  correct that way — adding the key is a latency change, not a
  correctness fix, so it does not invalidate anything already pinned.
- `runtime="noreturn"` — a mainloop runner: dispatched to a dedicated
  scheduler that it keeps forever. The call itself completes immediately
  and yields `None`; the checker enforces the extern's declared return
  type is `None` (a value from a function that never returns is a type
  error worth catching at compile time — mirror
  `check_coroutine_extern_task`'s diagnostic, typecheck.c, which already
  enforces a return-type rule on a coroutine `@extern`).

Slices: **S5** front end (attribute args in `meta.c` validation + the
checker recording + loader carry; negative rows for the illegal
combinations) — SHIPPED 2026-08-21 with the S5→S7 gate fence. **S6**
the VM half — SHIPPED 2026-08-21 (S6a keep-alive + S6b dispatch), AS
BUILT:

- `velo_lang_extern_call` split into marshal / raw-call / unmarshal:
  ONE marshal spelling for both paths, and the tier thread runs ONLY
  the raw `ffi_call` (marshal and unmarshal read/write the VM's pools,
  which are single-threaded by construction).
- `runtime="complex"`: the EXTERN_CALL opcode marshals, acquires a
  dedicated scheduler (empty pool = a runtime ERROR naming
  `--extern-schedulers` — the no-inline-fallback rule, which is also
  the feature's own DISCRIMINATION: the requires-tier system row proves
  the dispatch path is really taken), posts an `extern_job_t`, and
  PARKS on the job's future via the registry (the S6a poll is the wake
  on a pairless host). The job releases its scheduler BEFORE fulfilling
  (sequential re-dispatch through a one-scheduler pool is probed) and
  the opcode re-runs pc-1 to consume — args stay on the operand stack
  across the park, so the struct-ptr write-back still targets them.
- `runtime="noreturn"`: fire-and-forget — the call yields None
  immediately, str args are DEEP-COPIED (the caller's pools move on
  while the mainloop borrows them forever), the scheduler is marked
  never-returning, and the tier teardown SKIPS joining that thread AND
  leaks its engine/scheduler/pair deliberately (a mislabeled symbol
  that returns can only run against live memory, log, and park — the
  async-terminate give-up posture; probed: `pause(2)` dispatched, main
  continues, the process exits in ~100 ms).
- RESIDUE, recorded: a complex park does NOT honor a bounded Domain's
  deadline (unlike AWAIT — vm_scope_deadline is unread on this park); a
  complex call inside a GENERATOR or a __str__/dunder sub-VM is REFUSED
  PRE-DISPATCH by the no_park fence (the review reproduced the
  post-dispatch shape 5/5: those contexts reject the park only AFTER a
  job holds a borrowed str pointer into pools the rejection frees — the
  tier thread then ffi_calls freed memory; the fence is the only
  placement that can run before anything leaves the thread); a task
  cancelled mid-flight leaks its job + future deliberately (the tier
  thread may still be inside the C call); a NORETURN mainloop's
  descriptor (with its cache + dlopen handle) is no longer freed under
  it: a VM run that claimed a noreturn scheduler RETAINS its compiled
  program for the process's lifetime (gitea #519, `run_vm_teardown` in
  vm.c, counted by `velo_lang_vm_retained_program_count`; the native
  side has no descriptor — its arg block is job-owned forever). OPEN
  (#519 review): a writable `Array[U8]` argument on a `runtime=` extern
  still BORROWS the run's VM array storage (extern_ffi.c's U8_BUF arm),
  so a mainloop that keeps the buffer — or a complex call whose caller
  abandons at a deadline — writes into freed memory; the program
  retention does not cover run VALUES (refuse the shape in the checker's
  `runtime != INLINE` loop + a marshal backstop); the `sqlite3` module's
  `_step` was NOT flipped to complex — DECIDED (user call, 2026-08-21): the stdlib stays INLINE,
  option (a) opt-in per program — a program needing non-blocking
  sqlite declares its OWN runtime="complex" binding for the same
  symbols (already supported); a stdlib default would force every
  sqlite user to boot a tier, and pool-fallback would contradict the
  no-inline-fallback rule. libpq (#41) ships under the same posture.

**S7a** — the NORETURN native half — SHIPPED 2026-08-21: a noreturn
call is fire-and-forget (no park, no classifier change), so it lowers
now — a per-declaration `velo_extnrt_` wrapper (arg block + trampoline)
over the new core primitive `velo_extern_pool_dispatch_noreturn`
(acquire → mark only after nothing can fail → post → fire-and-forget
refcount). Scalars ride at velo width (the header= prototype converts
at the trampoline call exactly as at a direct call site); handles keep
their C type; a str argument keeps a NAMED decline (the VM deep-copies,
the native wrapper does not yet — S7b), as does a native-struct
argument. A CALL latches native_has_fallible (the dispatch can fail —
pool empty is the no-inline-fallback error through the ordinary
latch); a mere DECLARATION latches only the wrappers + the
extern_pool.h include, per the latch-domain discipline. The VM gained
the VELO_EXTERN_SCHEDULERS env FALLBACK (CLI flag wins; CLI-path only,
eval untouched) — ONE env contract across backends, which is what lets
`VELO_EXTERN_SCHEDULERS=1 tools/parity.sh` configure both sides:
PARITY ok on the noreturn fixture (both "main continues", rc 0, both
processes exit — the skip-join working through velo_cg_run_task's own
tier). Pins: the fence row went complex-specific (graduation, not
deletion), the str-arg decline row, the emitted-C wiring row (strstr
on the dispatch primitive) and the emit-check compile row
(POSIX-gated). NOTE the native failure prints the driver's generic
"runtime boot error" class while the VM names --extern-schedulers — an
error either way, recorded asymmetry. LSAN POSTURE, recorded
(review-measured): the noreturn arg block and the abandoned tier
engine are DELIBERATE leaks that LSan reports as such the moment the
blocked thread no longer keeps them reachable — parity-asan on a
noreturn extern whose symbol RETURNS exits 5 with both. The shipped
pause() fixture is ASan-clean only because the blocked thread pins
them (an artifact of the fixture, not the code). No examples/ program
uses noreturn, so no ASan gate sees this today; the day one does, the
gate needs a recorded exclusion or the posture revisited. The
mislabeled-return path now frees the arg block (provably dead once fn
returned), halving that finding.

**S7b-1** — the COMPLEX native half — SHIPPED 2026-08-21, AS BUILT
(the banked design held, with one wake-channel correction):

- ONE classifier term (node_has_async_call: a complex-extern call is a
  park point) + ONE shape spelling (node_is_complex_extern_call), which
  node_is_async_user_call adopts — so the WHOLE sync-call-to-async
  pipeline lights up: collect_spawn_futures mints the synthetic future
  temp, the count family stays keyed on the same predicate (emission
  and counts consistent by construction), and the spawn graph's call
  edges inherit through task_is_async_eff.
- THE AXIS SWEEP's real catch: program_has_async is SYNTACTIC
  (task_is_async) — a task async only via a complex call missed the
  nursery/timer INCLUDES while the async machinery emitted
  (velo_nursery_t with no nursery.h; the emit-check caught it) — the
  includes latch now ORs program_calls_complex_extern. Latch family as
  shipped: declares-either-kind → wrappers + extern_pool.h include;
  calls-either-kind → fallible; calls-COMPLEX → futures + async.
- THE WAKE-CHANNEL CORRECTION: the await park's mailbox
  BLOCK_RECEIVE strands a complex caller forever — a tier thread sends
  no mailbox message (measured: the task freed at its own park, engine
  idled out, driver printed the zeroed result). The prologue gained a
  registry_park variant (`return velo_future_await(velo__self, fut)`) —
  the S6a poll is the wake, works at either task tier.
- THE RAW-8-BYTE PROTOCOL: the trampoline computes into the ret-first
  arg block; the job releases its scheduler, fulfils with the first 8
  bytes, FREES the block, releases its own future reference, ends the
  count. velo_future_get reads the bytes into the typed binding local.
  The future is POOL-MINTED by the emitted wrapper (velo_extcpx_) so
  the await machinery's recycle works unchanged — and the JOB's own
  reference is what satisfies the recycle's single-core precondition
  under a tier-thread producer (future_pool.h's updated doc).
- ADMISSION (v1): a DIRECT binding `v = call(...)` with scalar/handle
  args and a scalar/handle return; str/struct args, str/struct/Out[T]
  returns, and every non-binding position keep NAMED declines (the
  fence row graduated to the nested-position message). Proven: PARITY
  ok + parity-asan CLEAN (the complex path frees everything — unlike
  noreturn's recorded deliberate leaks) + Domain-body and 3-dispatch
  probes + 30/30 native soak.
- REVIEW RESOLUTIONS (same slice): (1) the SIGNATURE AUTHORITY —
  `complex_extern_signature_ok`, read by BOTH the call gate's admission
  and `emit_extern_cpx_wrappers`, which SKIPS a declaration it refuses
  (the wrapper loop used to emit for every complex declaration,
  bypassing fences it never read: an uncalled `-> None` emitted an
  invalid void cast behind a green `--emit-c`; the noreturn twin
  `noreturn_extern_signature_ok` closes the identical pre-existing
  str-param hole in the nrt emitter). The gate's per-shape messages are
  best-effort dispatch after the authority declines, with a generic
  named tail so a missed shape can never fall through to admitted.
  Pinned by extern_complex_uncalled.velo (compile bar + wrapper-ABSENCE
  pattern, plant-proven both ways). (2) A complex future always carries
  the RAW 8 BYTES — the registry_park flag forces the SCALAR read, so a
  HANDLE return no longer crosses onto the by-ref {value, region}
  protocol (extern_complex_handle.velo: parity + ASan clean). (3) The
  runtime-extern PARITY BLOCK in run_codegen_parity_tests runs
  tools/parity.sh with VELO_EXTERN_SCHEDULERS=1 + VELO_BIN over the
  four fixtures; its vacuous guard fails on `both ''` (measured: without
  the env both sides fail identically as `PARITY ok (both '', rc=1)`).
  (4) Truthful names: native_has_extern_rt, program_calls_runtime_extern.
  (5) R5 resolved here: both wrappers' no-free-scheduler arms print the
  symbol + `set VELO_EXTERN_SCHEDULERS` to stderr — the native message
  is now as actionable as the VM's (gitea #575: both now latch ONE
  faultmsg.h row, EXTERN_NO_SCHEDULER_FMT, as the fault's message). Arg blocks calloc'd (ILP32
  upper-half hazard).

**S7b-2** — R1 + R3 — SHIPPED 2026-08-21, AS BUILT:

- R1, BOTH backends: a bounded `with Domain(<ms>)` bounds the complex
  extern park, and the deadline is the ANSWER (the recv rule) — the job
  cannot be cancelled (its tier thread is inside the blocking C call),
  so on expiry the wait is ABANDONED and the block faults. VM: the
  EXTERN_CALL first pass refuses an already-expired dispatch; the
  resume arm abandons via velo_lang_extern_dispatch_abandon (drops the
  caller's two references; the callbuf's malloc'd buffers leak
  deliberately — nothing for scalar-only signatures) and faults named;
  both EXTERN_WAIT outcome sites park bounded (velo_future_await_timeout
  when extern_wait_ms != 0). Native: the registry park gets the
  chan-send template arm, NOT the shared expire-and-retry shape (wrong
  on both halves for a registry park: the job is no nursery child, and
  receive_timeout is a mailbox park a tier fulfil never wakes).
- THE REVIEW'S BLOCKER, fixed: the two backends put the already-expired
  check on OPPOSITE SIDES of the dispatch — the VM refused, the native
  site posted the job and faulted only at the park, so a side-effecting
  extern ran natively and not on the VM (reproduced: sleep past the
  budget, then putchar — parity exit 5, invisible to the sleeping
  fixture whose stdout matches either way). The native pre-dispatch
  guard now faults on the same condition, via ONE extracted preamble
  (emit_domain_deadline_fail_preamble) shared by the chan send, the
  recv, the registry park and the guard — the file's named-predicate
  rule applied to emission. Pinned by the putchar fixture in the
  runtime-extern parity block.
- The child-cancel edge (review SF3): a child cancelled while parked on
  its dispatched extern abandons the job in vm_state_fini — the ONE
  teardown seam every finish path crosses (920-byte LSan pair before,
  clean after; verified against build-asan/src/velo — no instrumented
  gate runs these fixtures, so the leak half is recorded, the behavior
  half is a system row). str args are now DEEP-COPIED for BOTH
  dispatched kinds (was noreturn-only): an abandoning caller unwinds
  the pools a borrowed pointer lives in while the tier thread reads it.
- R3: the checker refuses a complex-extern call in a generator body or
  a dunder body (check_task_sig_call — the one seam both flat and
  dotted calls cross; the set_priority two-arm pattern) via the new
  velo_lang_meta_extern_runtime reader; the VM's no_park fence stays as
  the belt for indirect routes (verified still firing through a helper
  task). Unit-pinned platform-independently in test_lang_typecheck.
- Fixture notes: usleep is POSIX-feature-guarded — invisible under the
  parity suite's ISO -std=c11 — so the sleeping fixture binds
  sqlite3_sleep (unconditionally declared); the native deadline fault
  still prints a bare runtime error while the VM names the symbol —
  consistent with the existing native Domain-deadline posture, recorded
  as R5-class residue.

**S7b-3 slice 1** — str arguments, both runtime kinds — SHIPPED
2026-08-21, AS BUILT:

- ONE deep-copy spelling: the emitted `velo__extern_strdup`, called by
  BOTH wrapper families and emitted iff a wrapper will reference it —
  runtime_extern_has_str_param MIRRORS the wrapper loops' admission
  exactly (signature authority + each family's latch; review SF2: the
  authority-only version could over-emit, and while unused-function is
  a demoted class in the parity cflags by measured design, a mirror
  that cannot diverge beats a hygiene argument). The job
  owns the copy: the complex trampoline frees it after the raw call
  (inputs only — a str RETURN stays declined, the tier thread cannot
  mint a pool allocation); the noreturn job keeps it forever (the
  mainloop-borrow posture the VM's owned_strs already had). NULL cgstr
  == empty and embedded NULs truncate, both mirroring the VM's marshal.
- Fences lifted same-commit at all four sites: both signature
  authorities, the complex call gate's str-arg decline, the noreturn
  gate's str-arg decline (its why-not probe row GRADUATED to
  lowers/compiles rows; the fixture moved putenv → perror because
  putenv is POSIX-feature-guarded and invisible to the ISO -std=c11
  compile — the third symbol this lesson has caught).
- TEETH, plant-proven: with the strdup replaced by the old borrow, the
  child-cancel fixture SEGVs under parity-asan (the child's arena is
  freed while system()'s tier thread reads the bytes) — restored,
  clean. That fixture also now runs NATIVELY (system's str arg was the
  decline keeping it VM-only) and joins the parity block, which is 8
  fixtures.
- The S7b-2 commit's "calloc'd arg blocks" claim was FALSE — the
  unasserted replace had silently missed; applied for real here (and
  the calloc is what makes the str OOM-unwind's free-all-fields safe).
- Noreturn str fixtures are expected-leaky under LSan (the copy is
  forever by design; a mislabeled returning symbol keeps the tier
  claimed) — the recorded noreturn posture, kept out of ASan-swept
  sets.

**Q-LEAK — the provokable half SHIPPED 2026-08-21.** Every top-level
park arm now routes through lang_vm_top_parked, the twin of the child
side's lang_vm_child_parked (S7b-2 review find): a park helper's
FAILURE (a future-registry or timer-heap OOM) used to return raw out
of the run_fn — no vm_state_fini, the whole t->vm leaked, and no
diagnostic settled. The guard records why, unwinds an open Domain
first (children borrow the pools), else finis. NO TEST PINS IT and
that is stated at the site: the class is OOM-only, un-provokable
without fault injection — the guard exists precisely because the
path no test walks must be structurally right. The OTHER half stays
RECORDED, not fixed — and it is the spawned CHILD's, not the
top-level task's (review: velo_lang_vm_run runs its own idempotent
vm_state_fini after the engine returns, so a top-level task torn down
while parked IS covered): engine teardown with a spawned child still
parked frees the child's task struct via velo_task_free with no
type-aware hook, and nothing outside runs vm_state_fini for its
embedded vm — closing it needs a task-type destructor (the header has
none by design), and it is unreachable on the normal path while the
S6a keep-alive holds.

**Q-TIER-RESIDUE — SHIPPED 2026-08-21.** tier_teardown's
process-global shutdown request outlived its join: velo_init is the
only other reset, embeddings that boot engines directly never call
it, and the next engine in the process idle-exited reporting a ZEROED
result as success (an unwritten status reads 0 == VELO_SUCCESS —
found by T-CAP (a)'s new VM pin, the first case ever to run an engine
after the tier case). Fixed with
velo_engine_clear_global_shutdown after the join, on BOTH
request-then-join sites (tier_teardown and run_cluster's extern
half). DELIBERATE ASYMMETRY: the noreturn-leak path keeps the flag
set — that posture (a mislabeled returning engine runs against live
memory, logs, parks) was reviewed WITH shutdown pending, and clearing
would let it spin instead; "the process is exiting anyway" is an
assumption there, not an invariant. Pins: the ordering of the free=
case after the tier case in test_lang_vm (FFI builds) + the
engine-after-teardown case in test_extern_tier (FFI-independent);
also un-drifted four FFI-independent cases that had been appended
into test_lang_vm's no-FFI guard and had NEVER RUN on a libffi build.

**S7b-3 residue — CENSUS + PARTIAL SHIP (2026-09-05).** Native-struct
argument marshalling to a `runtime=`-dispatched `@extern` DECLARATION's
own parameter (not to be confused with CPLX-CALLEE-HANDLES' velo-callee
struct fences above, a different axis) — NORETURN admitted, COMPLEX
still declines by design.

Census — where a struct decline lives today: `complex_extern_signature_ok`
and `noreturn_extern_signature_ok` (codegen_classify.c) are the two per-declaration
signature authorities; `call_to_async_ok`'s complex arm (codegen_classify.c) and the
noreturn call gate (codegen_gate.c) carry the matching NAMED per-call
declines. All four read `extern_param_struct`, which — because the
CHECKER's `extern_boundary_ok` admits only an `@extern` struct type at an
extern boundary in the first place — can only ever resolve to one of the
two `@extern` struct forms: a body-less **handle** (`ps->flag`, a bare
C-owned pointer, exempt via `struct_is_extern_handle`) or a bodied
**native (transparent) struct** (`has_extern_attr(ps)`, `check_native_extern_struct`
in typecheck.c) — never a plain non-`@extern` velo struct, which the
checker refuses at this position regardless of `runtime=`. "Native struct"
in every decline message here means the transparent form.

Why the handle precedent does not simply extend: `struct_is_extern_handle`
is exempt because a handle is a raw C-owned pointer passed AS-IS — nothing
copies the pointee, so the VM-shares-vs-native-copies divergence the
CPLX-CALLEE fences exist for cannot arise. A transparent struct is
different in kind, not degree: it "reuses the ordinary struct value + field
opcodes" (typecheck.c's own doc) — same arena-pointer, reference-shaped
representation as any native velo struct — but it ALSO has a defined,
byte-level C layout at the boundary (`lower_native_struct_c_type`), which a
plain native struct does not. That second fact is what makes it
marshallable at all, and it is what breaks the naive "does native copy
diverge from VM sharing" framing: **neither backend ever aliases the
transparent struct's own memory with the raw C call**, on the sync
(inline) `@extern` path that already ships. `emit_extern_wrappers`
builds a byte-exact LOCAL TEMP of the header's C type, packs it
field-by-field (cast to each field's declared width) FROM the velo
struct, calls the real symbol with `&temp`, then copies the temp's
fields BACK into the velo struct. The VM's `extern_marshal`
(`extern_ffi.c`, `VELO_EXTERN_STRUCT_PTR`) does the exact same
calloc'd-scratch-buffer round trip. So the "shared reference" that
usually drives this class of fence does not exist here at all — both
backends already treat a transparent-struct boundary crossing as a
value marshal, not a reference. The real question is a different one:
*which thread does the marshal-out (write mutated fields back into the
caller's own struct), and does that thread still have access to
anything it needs to do so once the raw call returns?*

That question answers CLEANLY for **NORETURN** and NOT CLEANLY for
**COMPLEX**, which is why the two runtime kinds now diverge:

- **NORETURN is fire-and-forget: no caller ever resumes**, so no
  writeback is ever attempted on EITHER backend today — the VM's own
  `extern_job_run` (`extern_ffi.c`) never calls `extern_unmarshal` for a
  noreturn job, and native's `extern_nrt_job_run` (`extern_pool.c`) never
  frees or reads back its arg block's contents either (both leak/discard
  by the same existing "noreturn leak posture", `extern_pool.h`). Since
  neither backend ever reads a struct argument's post-call value back,
  there is nothing for native to get wrong that the VM already gets
  right, and admitting the struct-marshal-IN half — pack the struct's
  fields into the arg block's own embedded C-layout member (zero-cost:
  the whole block is already `calloc`'d), pass its address to the trampoline's
  raw call, never touch the caller's struct again — is a mechanical
  widening with no divergence risk. SHIPPED this slice: the gate admits
  it (`noreturn_extern_signature_ok`, the noreturn call gate), the
  emitter packs it (`emit_extern_nrt_wrappers`), and
  `tools/parity.sh` / `tools/parity-asan.sh` (VELO_EXTERN_SCHEDULERS=1)
  both confirm native == VM and ASan-clean on
  `tests/system/scripts/extern_noreturn_struct_arg.velo` (a
  `struct timespec` argument to `timespec_get`, chosen because it is
  ISO C — unlike `nanosleep`/`clock_gettime`, which need
  `_POSIX_C_SOURCE` and are invisible under the emitted C's `-std=c11`,
  the same lesson S7b-3 already paid once over `putenv`). `--emit-c` /
  `--emit-c --check` ctest rows
  (`lang_extern_noreturn_struct_arg_lowers`/`_compiles`) are wired; a
  full stdout-diff ctest row is not, for the same structural reason
  `extern_noreturn_mainloop.velo`'s RUN half never got one — a
  fire-and-forget call has no return channel to diff, so the by-hand
  parity run stays the recorded proof, exactly as it already was for the
  mainloop and str-arg noreturn shapes.
  **REVIEW-CAUGHT DURABLE LESSON, paid once already for the VIEW form
  and re-paid here for the plain transparent form:** a transparent
  `@extern` struct's declared fields are NOT free-form named access on
  the VM. `velo_lang_extern_layout_finish` (`extern_ffi.c`) computes the
  VM's marshal buffer from the DECLARED fields alone — natural
  alignment, declaration order — and never consults the real C struct's
  actual layout at all; native's field-by-field pack (both the sync
  wrapper and this slice's dispatch wrapper) instead uses real C
  dot-syntax member access, so it is layout-agnostic. The draft of this
  fixture declared `struct tm`'s `{tm_year, tm_mon, tm_mday, tm_hour,
  tm_min, tm_sec}` — a reordered, non-leading subset of glibc's real
  member order — which is fine on native (each member is accessed BY
  NAME) but sizes and offsets the VM's buffer WRONG, corrupting silently
  (`mktime` writing three more members past the 24-byte buffer the VM
  computed for a 56-byte real struct). The noreturn shape's own
  fire-and-forget-ness hid it completely: with no writeback, a diverging
  marshal is unobservable from either side's stdout, so the by-hand
  parity/ASan runs above were a FALSE GREEN over the original fixture
  (ASan is also structurally blind here — the overflowing store lands
  inside uninstrumented libc). Caught only by testing the SYNC twin of
  the same bad declaration, whose writeback made the corruption
  observable (`free(): invalid size`, VM SIGABRT). Fixed by switching to
  `struct timespec`'s exact two members in the header's own order — the
  rule (already stated for the handle-VIEW form in `docs/lang/README.md`)
  is that a transparent struct's declared fields must be the real C
  struct's complete leading run, in order, same as a view; a subset or
  reordering is a SILENT VM-side corruption that no static check catches
  and that a fire-and-forget dispatch shape cannot even surface via
  parity.
- **COMPLEX has a caller that resumes from await**, and THAT is where the
  two backends' EXISTING job-lifecycle designs diverge, independent of
  anything about structs: the VM's complex job (`extern_job_run`,
  `extern_ffi.c`) does NOT free its callbuf on the tier thread — it
  survives until the caller's post-await `velo_lang_extern_dispatch_result`
  calls `extern_unmarshal` on the CALLER's own thread, which is what
  performs the writeback and only then frees the buffer. Native's complex
  job (`extern_cpx_job_run`, `extern_pool.c`) does the opposite by
  design: `velo_promise_fulfill(j->f, j->arg, 8); free(j->arg);` — the
  TIER THREAD frees the whole arg block immediately after fulfilling ("the
  block: args dead, result copied into the cell", a comment that was true
  and load-bearing before this residue and is exactly what a struct
  argument's writeback would need to be false). By the time an awaiting
  native caller resumes and could read a struct's mutated fields back
  out, the arg block that held them is already gone. This is not a
  divergence a per-argument fence can paper over — it is an existing,
  independently-load-bearing ownership contract (`extern_pool.h`'s "frees
  the block" term) that a struct-arg widening would have to renegotiate:
  defer the free to the caller's post-await resume (a new persisted local
  threading the block pointer through the async state machine, mirroring
  how the future pointer itself is already persisted — `futnm`), decide
  who frees it on the ABANDON path (a deadline/cancel unwind, which today
  drops its references and touches nothing else,
  `velo_lang_extern_dispatch_abandon`), and decide what happens to a
  struct RESULT-style writeback if the caller never reads it. None of
  that is required by "does native copy diverge from VM sharing" — it is
  a genuine architecture question about *whose thread owns the block and
  for how long*, present even though (per the CPLX-CALLEE finding above)
  there is no shared-reference hazard in the marshal itself. **Given the
  standing rule that a wrong native-vs-VM divergence here is the costliest
  defect class in this codebase, and that renegotiating an existing
  ownership contract needs its own design pass rather than a fence
  tweak, COMPLEX keeps declining, BY NAME** —
  `complex_extern_signature_ok` / `call_to_async_ok`'s per-param struct
  arm, pinned by `tests/system/scripts/extern_complex_native_struct_arg.velo`
  (`lang_extern_complex_native_struct_arg_declines`). Should a future
  slice want this, the design question to answer first is exactly the
  one above: how does the awaiting caller's resume regain access to the
  (still-alive) arg block's packed struct member without the VM's
  luxury of a job object that simply never frees itself early.

Also resolved in-slice (the residue's other two clauses): "non-binding
positions" was never a separate gap — a struct argument is fenced at the
SAME per-param loop as every other argument shape regardless of whether
the call is a binding or a bare statement, so there was nothing position-
specific left once the struct arm itself was addressed. "The noreturn
fence's why-not probe" is the `lang_extern_noreturn_struct_arg_lowers`/
`_compiles` pair above — it GRADUATED (mirroring the str-arg row's own
graduation) rather than becoming a `--why-not-native` decline probe, since
noreturn no longer declines this shape at all.

**COMPLEX struct arg/result — DESIGN (2026-09-05, DEC-CX-* RULED).** The
census that unblocked this found the divergence is MILDER than the residue
note feared: `velo_promise_fulfill` (future.c:343) COPIES the payload into the
future's own 128-byte inline cell (`VELO_CONFIG_PAYLOAD_MAX`) SYNCHRONOUSLY,
BEFORE native frees the arg block (extern_pool.c: fulfil at :354, free at
:355). So "the block is gone before the caller resumes" only bites a payload
that (a) exceeds 128 bytes or (b) needs writeback — everything else just needs
a wider fulfil size (native hardcodes 8 today, extern_pool.h:124). The
sub-cases split cleanly, and become the slice plan:

- **Slice A — complex struct ARG, input-only** (near-mechanical, PLUS one VM
  writeback suppression the first census MISSED). The C call reads the packed
  struct during the tier-thread `j->fn` BEFORE the free, so the native side is a
  pure input, mirroring the noreturn admission: `complex_extern_signature_ok`'s
  per-param arm gains the native-struct case, same `str -> native-struct ->
  handle -> scalar` branch order, same modelled-offset contract.
  **CENSUS HOLE, found by the slice-A review (2026-09-05), ruled option 1:**
  the first census said "the VM keeps its callbuf to `dispatch_result`" but
  missed that `dispatch_result` → `extern_unmarshal` (extern_ffi.c) *writes a
  struct arg's C-mutated fields BACK* into the caller's velo struct — the same
  writeback the sync wrapper does, which NATIVE deliberately never does for a
  complex call. Admitting the struct arg without addressing this is a SILENT
  native-vs-VM divergence (measured: a C call bumping a field, then reading it
  after — native `False`, VM `True`), invisible to a fixture that doesn't read
  a field post-call. **DEC-CX-3 (ruled, user 2026-09-05): input-only means
  input-only on BOTH sides — SUPPRESS the VM's struct-arg writeback on the
  complex-dispatch path** (the sync path `velo_lang_extern_call` keeps its
  writeback; only `velo_lang_extern_dispatch_result` skips it for a struct arg).
  No regression: complex struct args decline today, so this defines the
  newly-admitted case's semantics rather than changing an existing one.
  Writeback across complex is the slice-C hard work, deferred. **The pin MUST
  read a struct field AFTER the call on both backends** (the divergence-catching
  fixture the original slice-A fixture lacked), plus parity + parity-asan.

  **SHIPPED (2026-09-05).** `complex_extern_signature_ok`'s per-param arm and
  `call_to_async_ok`'s complex-arg loop now admit a native-struct argument
  exactly as ruled (the per-param loop's own decline message is gone — there
  is nothing left to refuse there). `emit_extern_cpx_wrappers` mirrors
  `emit_extern_nrt_wrappers`'s four sites (arg-block member, trampoline
  call, dispatch-wrapper param, pack loop) in the same
  str-then-struct-then-scalar order. The VM-side fix is one seam:
  `extern_unmarshal` (extern_ffi.c) gained a `struct_arg_writeback` bool —
  `velo_lang_extern_call` (the sync path) passes `true` unchanged;
  `velo_lang_extern_dispatch_result` (the complex-dispatch path) passes
  `false`, so its struct-arg writeback loop is skipped for exactly that
  caller, nothing else. `extern_complex_native_struct_arg.velo` graduated
  into the divergence-catching fixture DEC-CX-3 exists to prevent:
  `timespec_get` mutates the struct it is handed, the program reads
  `t.tv_sec` back after the call, and BOTH backends now print `t.tv_sec=0`
  (measured with the fix reverted via `tools/teeth_run.sh
  src/velo/lang/extern_ffi.c`: the VM alone prints the real wall-clock
  time — teeth confirmed). `tools/parity.sh` / `tools/parity-asan.sh`
  (`VELO_EXTERN_SCHEDULERS=1`) both report native == VM and ASan-clean.
  Two siblings round out the pins:
  `extern_complex_native_struct_arg_ordinary.velo` (a plain two-struct-arg
  `thrd_sleep` call with no mutation in play, proving the ordinary
  marshal-in path independently of the adversarial fixture) and
  `extern_complex_native_struct_result.velo` (`div_t div()`, pinning that
  Slice A left the RESULT fence alone — still declines). Full
  `tools/verify.sh` green.
- **Slice B — struct RESULT ≤ 128 bytes — SHIPPED (2026-09-05).** The VM was
  already lifecycle-safe (`ret_struct_buf` survives to the caller's
  `extern_unmarshal`), so the gate is what actually decides
  (`complex_extern_signature_ok`'s RETURN arm and `call_to_async_ok`'s mirror,
  codegen_classify.c): a native (transparent) struct return is admitted when the size
  its DECLARED fields model (`extern_native_struct_c_size` — built from the
  SAME `velo_lang_extern_scalar_ctype` + `velo_lang_extern_layout_finish`
  steps the VM's own `extern_view_field` uses, so the gate's bound can never
  disagree with what the VM computes for the SAME declaration) is ≤
  `VELO_CONFIG_PAYLOAD_MAX` (128); larger DECLINES BY NAME (DEC-CX-5), pinned
  by `extern_complex_native_struct_result_oversize.velo` (seventeen `i64`
  fields, 136 bytes) with `extern_complex_native_struct_result_at_cap.velo`
  (sixteen, exactly 128) pinning the boundary's other edge.

  **Review Blocker, fixed in-slice: the gate's bound is a MODEL, not the
  real C type's `sizeof`, and DEC-CX-4 legitimately lets a transparent
  struct declare only a leading PREFIX of a larger real C record** (the
  same allowance the noreturn/sync struct-ARG admissions already rely on)
  — so a declaration naming one `i64` field of a real 208-byte header
  struct models at 8 bytes and is ADMITTED, while the union member the
  wrapper embeds is the REAL 208-byte type. Reproduced end-to-end in
  review (a `struct Wide { int64_t a; char pad[200]; }` declared as one
  field): the gate let it through and the runtime `assert` in
  `velo_extern_pool_dispatch_complex` fired (Debug), silently truncated
  under `future_resolve`'s size clamp (Release, `NDEBUG`). Closed by a
  SECOND, independent defense at the one place the real size is knowable:
  `emit_extern_cpx_wrappers` now emits
  `_Static_assert(sizeof(<the real header type>) <= VELO_CONFIG_PAYLOAD_MAX,
  "…")` immediately after the arg-block struct, so an oversize REAL type is
  a named COMPILE ERROR regardless of what the gate's model saw; and
  `velo_extern_pool_dispatch_complex` REFUSES (returns false) rather than
  truncating if `ret_size` ever exceeds the cap despite both (the `assert`
  stays as the loud Debug signal). The two are a pair on purpose — neither
  alone closes the gap: the gate/model catches the ordinary case cheaply at
  velo-compile time, the `_Static_assert` is the only place the REAL type is
  knowable, and the runtime refusal is the last-resort belt.

  Native's `velo__cpxa_<fn>` arg block's `velo__ret` union gains a struct
  member (`lower_native_struct_c_type`, the same real-header type the ARG
  admission already names) alongside its scalar/handle members; the
  trampoline stores the raw call's return directly into it; and
  `velo_extern_pool_dispatch_complex` (`extern_pool.c`) took a new `ret_size`
  parameter — the emitted C passes `sizeof velo__a->velo__ret` (the REAL
  compiler's answer, not a codegen estimate) instead of the old hardcoded 8.
  NO free-order change was needed: `velo_promise_fulfill` copies the payload
  into the future's inline cell SYNCHRONOUSLY, before `extern_pool.c`'s
  `free(j->arg)`, so the existing fulfil-then-free order already covers any
  payload that fits — this is why Slice B never touched the ownership
  question Slice A's DEC-CX-3 had to resolve for a struct ARG. The one
  genuinely NEW piece is the AWAIT-READ side (`emit_await_complex_struct_result`,
  codegen_async_park.c): unlike a scalar/handle result (raw bytes, read as-is), a
  native struct's velo-facing representation is a POINTER to an
  arena-allocated instance (the same representation `Name(...)` construction
  produces), never the real C struct's own bytes — so the future's raw C
  struct is read into a transient of the real header type, then unpacked
  field-by-field through the struct's own arena constructor
  (`velo_new_<Name>`, exposed non-static alongside `cx_emit_ctor_cname` for
  this one new caller), mirroring how the VM's `extern_unmarshal`
  (`VELO_EXTERN_STRUCT_VAL` arm) mints a fresh velo struct and how the SYNC
  wrapper (`emit_extern_wrappers`) already unpacks a struct-by-value return.

  Pinned by `extern_complex_native_struct_result.velo`
  (`lldiv_t lldiv(long long, long long)`, ISO C99, field order matching
  glibc's real `lldiv_t` exactly per DEC-CX-4) — graduated from declining;
  the program reads BOTH fields back after the call, so a wrong
  offset/width/field is visible on stdout. **Review Blocker, fixed
  in-slice: the fixture originally used `div_t div(int, int)` (8 bytes),
  which cannot tell the widened `sizeof(the ret union)` fulfil apart from
  the OLD hardcoded-8 one it replaced** — measured, reverting
  `extern_pool.c`'s fulfil to a literal `8` still passed every row on
  `div_t`. `lldiv_t` is 16 bytes on both LP64 and LLP64 (`long long` is
  64-bit on both; `ldiv_t`'s `long` is not, which is why `lldiv` and not
  `ldiv`), so the same revert now fails (measured: a truncated second
  half, `rem=0`). `tools/parity.sh` / `tools/parity-asan.sh`
  (`VELO_EXTERN_SCHEDULERS=1`) both report native == VM and ASan-clean; the
  automated `run_tests.py` VM-run/`--emit-c`/`--check` rows plus the
  runtime-extern parity leg cover the rest. Full `tools/verify.sh` green.
- **Slice C — arg-with-writeback, or struct > 128 (DEFERRED)**: the one case
  needing genuinely new machinery. The census names the precedent: the REGION
  hand-off (`velo_region_create`/`velo_promise_fulfill_region`/
  `velo_region_adopt`, codegen_async.c:2517-2565/3286) that an ordinary native
  velo struct already rides across a spawn/await — currently UNUSED by any
  extern path. This is the unbounded ownership hand-off; deferred until a
  consumer needs it.

- **DEC-CX-4 — the modelled-offset contract is inherited** for a complex struct
  arg AND result alike (velo_lang_extern_layout_finish, extern_ffi.c:272 —
  declared fields in order, native uses real C members); the `struct tm`-reorder
  failure mode is guarded by a fixture, same as noreturn/sync.

The scary part (ownership renegotiation) is quarantined into slice C; A is
mechanical and B is a bounded, well-understood primitive tweak.


### S8 — the ticks measuring tool — SHIPPED 2026-08-21, AS BUILT

`tools/extern_ticks.sh [-k iters] [-r reps] <module.velo> '<call expr>'`:
generates a K-iteration probe and an empty-loop baseline beside a copy
of the module (imports resolve relative to the importing file), times R
runs of each through the VM from the shell, and reports
`per-call = median(probe_i - baseline_i) / K` — PAIRWISE, then median:
alternating runs share the box's load of that moment, so the pairwise
difference cancels drift (difference-of-medians measured a NEGATIVE
delta under a concurrent ctest — the ladder's own contention swamped a
17 ms signal with a 107 ms run spread); median, not mean (the recorded
contended-box rule); the pairwise-delta spread printed so noise is
visible instead of laundered. One tick ≈ one
nanosecond of median per-call cost on the measuring box (sin measures
~85-90 ns through the DEBUG VM with the binding-matched baseline — the
review caught the first baseline omitting the probe's `v =` store,
which over-reported sin at ~258 ns, a 2.5x Debug-build bias; Release
measures ~74 ns, and the tool prints the binary it measured and tells
the author to declare against a RELEASE VM). FFI marshalling stays in
the number — that IS the call cost ticks describes. Below the
measurement floor (a delta inside the probe's own run-to-run spread)
the tool refuses to suggest (exit 4) rather than print noise as a
number; over 1 ms it refuses and names `runtime="complex"` instead
(exit 3) — the same contradiction the checker refuses. A tool, not a gate: cost declarations are the author's
claim; this makes the claim measured instead of guessed. The
`extern_ticks_tooling` ctest case certifies the ARMS (suggestion,
redirect, broken-expression fatal, usage), deliberately never the
numbers — a timing assertion would be the flaky-gate class perf_smoke
avoids.

### The sync-call-to-async WIDENING ARC — three slices, SHIPPED 2026-08-22

The S7b pipeline made a complex-extern call ride spawn + await; these
three made that pipeline reach the shapes a real binding needs. The
named customer throughout is pq's async surface.

**PQ-ASYNC** — the first `runtime="complex"` binding in an IMPORTED
stdlib module (`pq._get_result` behind `get_result`; `send_query` is a
plain binding — PQsendQuery only queues bytes). The load-bearing fact:
the loader merges a module's DECLARATIONS, so the meta kwarg must
survive merge_program for an importer's call to dispatch at all. It
does, unmodified — and the PROOF is the no-tier row: a merge that
dropped the kwarg would run PQgetResult inline and print the identical
lines, so only the "no dedicated scheduler is free" refusal
discriminates. Dead-handle fixture measured before written
(CONNECTION_BAD: send 0, get_result NULL immediately). Two shapes
found and recorded: `return _complex(...)` lowers only as
bind-then-return, and the velo-CALLEE type fences were narrower than
the complex-extern arm of the same predicate — which became:

**CPLX-CALLEE-HANDLES** — an @extern HANDLE (body-less struct, flag
set) crosses the velo-callee fences as an argument and a result. The
narrowing is SEMANTIC: native spawn deep-copies a velo struct while
the VM shares the blocked caller's reference — the divergence the
fence exists for — but a handle is a raw C-owned pointer passed as-is
on both backends, so there is nothing to diverge. struct_is_extern_handle
is THE one copy (the fences, the extern signature gates, and
byref_copy_kind's ARG_COPY_NONE arm — the fence admits BECAUSE the
pack will not copy). Zero emitter changes; the asymmetric result
contract (child fulfils a raw 8-byte pointer, owner reads the 16-byte
{value, region} pair — safe because the pair local is zeroed and
velo_future_get clamps) is documented at boundary_value_is_byref as
load-bearing, not accidental. Native structs keep declining, now with
NAMED declines.

**CPLX-LOOP-ROOT** — the POSITION widening: a LET/plain-ASSIGN call
root is admitted inside while/for/if/match/coop bodies (task-top and
Domain), which is the drain-loop shape pq's contract requires; the
whole pq fixture lowers into the parity gate. What shipped is ONE
KEYING PREDICATE, node_has_async_or_call: every dispatch, count, gate
trigger and setup-side walker that asked "does this statement park"
keyed on the SYNTACTIC node_has_async, blind to call parks — a body
whose only park source was a call gate-admitted but SYNC-lowered into
calls to symbols that do not exist. Zero emitter changes again: every
walker arm existed; only the routing could not see the call. Three
lessons paid for in-slice: GIR1's NULL-name binding-chain trap recurs
in GATES (async_stmt_binding matches a bare EXPR_STMT complex call —
any new binding-chain arm needs the LET/ASSIGN kind test); a widening
that bypasses an old fence must RESTATE it on the new axis (the
container exemption reopened root-beside-a-Domain one nesting level
up — a measured native-0-vs-VM-2121 divergence, caught by the
everywhere-tier case the review prescribed, and its fix's only pin is
the mix row added with it); and setup-side walkers (collect_locals'
coop-for index, the computed-stop temp) are keying sites too. Still
declined, by name: nested-expression calls, gate-refused containers,
and the container-beside-a-Domain mix.

## Order and rationale

S1 → S2 → S3 are pure core enablers, each independently green and each
measurable (S1: RSS of `test_pipeline`'s wired cluster before/after, or
an explicit `velo_pipeline_init(1024)` probe — a production-boot RSS
delta is ZERO today because the boot mints no buses; S2: steal-heavy
suites' wall time; S3: the entry-size audit above). S4 needs S3's headroom only
if N pushes past 64 — it can land right after S1/S2 for small N. S5–S7
ride on S4's pool. S8 last (it needs S6 to have something to measure).

Every slice follows the standing flow (implement → ladder → velo-reviewer
→ resolve → commit), and the classifier change in S7 is the one to
respect most: it touches `task_is_async_eff`, which the gate, the
emitter, the spawn graph and the latch domain all read — the four-axis
sweep lesson from #46 applies verbatim.
