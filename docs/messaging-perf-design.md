<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Messaging performance: the served round trip (gitea #1616)

## Current state (2026-12-02): M1 built, A/B pending; M8 dropped; M5a not landed

**M1 is built** (branch `msgperf-m1`, lands with its elite A/B): the
owner's bounded, adaptive poll in `served.c` as §3.1 says, the bound
`VELO_LANG_SERVED_POLL_NS` (2 us) and `velo_lang_served_set_poll_ns` (0
turns it off, K7's `polite` will; at most 10 s), pinned in
`test_lang_served_xcore`.
M7 (#1623, the Windows wake path) landed before this doc. This pass
measured where one `served` op's time goes (§2), ordered the slices by
gain per risk (§3), and wrote the decisions that are the user's (§6).

**Where the time goes (§2, super, PROVISIONAL: a loaded 32-thread box,
unpinned; elite confirms).** The shipped `served Dict` is not what the
epic's baseline bench measures. `bench_served_dict` models the owner as a
task that never parks (it YIELDs while idle) on paired schedulers; the
language runtime's owner (`served.c`) parks on a doorbell future whenever
its request stack is empty, on termination-group members. With one client
on another core a language op costs 1,137-1,165 ns (two runs, §2.3 and
§2.4), and two cross-core wakes are 90 % of it: the doorbell hop (the
client rings, the owner's engine wakes from its ladder nap: ~500 ns) and
the reply hop (~550 ns).
On ONE core the same op costs 315 ns. In the C model (owner never parks)
an op costs 330 ns and the reply wake is 58 % of it.

**The finding that orders the epic (§2.4).** A spike in which the owner
polls its stack for up to 2 us before it arms the doorbell made the
language row 3.6x faster with one client (685 -> 2,448 kops/s), 1.6x with
three and 1.3x with seven, and cut the cross-core round trip from 1,137 to
369 ns, within 17 % of the same-core 315 ns. A member-engine spin before
the ladder nap (the M2 shape) gave 1.0-2.2x alone, and nothing measurable
on top of the owner poll.

**The order (§3).** M1 the owner keeps draining (the bounded poll;
DEC-1616-6 (a), ruled), then M4 (DEC-1616-1), M2 (DEC-1616-3), M5b #1615 (DEC-1616-4), M3
(DEC-1616-5). Client-side batching is DEC-1616-2. M8 is dropped (§3.2);
M5a was built and measured but not landed (§3.3). M6 (the 1:1 lowering)
gets its own design with the pipelines EPIC #1612.

**Every A/B adds the language row (§4).** `bench_served_dict` cannot see
M1 (its owner never parks) or M4-lite (it has its own request type): each
slice reports the `served` contender of `bench/shared_coll/bench_dict.velo`
built native, beside the baseline table, the shared Dict control and
`bench_multicore`'s pingpong / yield / spawn rows.

**Relation to #1566 (§5).** A later park and wake design (gitea #1566)
may rebuild park and wake; this epic takes only what
does not fight that design: owner-side policy in `served.c`. Its profiles knob would govern M1's poll as
it governs every spin, and its reply slot is the full #1565 answer.

**NEXT.** M1 lands with its elite A/B (§4, plus an oversubscribed row:
one burner per core). Then M4-lite (DEC-1616-1 (b)). The served collapse
under CPU contention (§3.3) is open: the suspect is the wake path, not the
steal lock.

## 1. Scope and terms

- **Round trip.** One `served` op: the client posts a request, parks, the
  owner applies it and resolves the reply, the client runs again.
- **Hop.** One cross-core wake: a waker publishes, the target engine
  notices. A served op has one hop (the reply) when the owner is running,
  and two (the doorbell, then the reply) when the owner was parked.
- **The C model.** `bench/bench_served_dict.c`: client tasks post into a
  per-scheduler ring and await a fresh future; one owner task spins over the
  rings and YIELDs, never parking; the schedulers share the cluster's sync
  pair (paired shape). The epic's baseline table (#1616, elite, 2026-11-30)
  is this bench.
- **The language row.** The `served` contender of
  `bench/shared_coll/bench_dict.velo`, emitted to C and run natively with
  `VELO_CORES=W+1`: W client tasks on one `served Dict[int, int]`, the
  shipped runtime (`src/velo/lang/served.c`), termination-group members,
  the doorbell owner.

Not a goal (the epic's own words): making served beat shared on read-heavy
work. served's case is write-heavy and hot-key work.

## 2. Where a round trip's time goes

### 2.1 Method

Release build with frame pointers, gitea/master 8242cd5df, on super (AMD
Ryzen 9 9950X, 16C/32T), every run caged. The box carried other lanes
(load 8-18) and nothing was pinned, so the absolute numbers are
directional; the ratios repeated across rounds. Two instruments, both kept
out of the tree (patches and raw rounds:
`$VELO_SCRATCH/notes/msgperf-instr/`, out of tree: a slice that needs them
again lands the harness under `bench/` first, as must
`notes/elite_served_vs_shared.sh` for §4 to be reproducible from the
tree):

- rdtsc stamps carried in the request and the reply payload (the owner
  copies the client's stamps into its answer, so the client sums every
  phase after the acquire that read the answer); calibrated against the
  monotonic clock per run. A stamp costs about 7 ns.
- `perf record -g` per thread.

### 2.2 The C model: one hop, owner never parks

`bench_served_dict served 10000 S 90 uniform`, mean ns per op:

| Phase | S=1 | S=3 | S=3, 8 tasks per scheduler |
|---|---|---|---|
| client: `velo_future_create` + acquire | 9 | 10 | 10 |
| client: lane push (incl. the bench's own latency clock read) | 43 | 46 | 46 |
| send: pushed -> owner sees it | 36 | 94 | 129 |
| owner: apply | 26 | 26 | 21 |
| wake: owner starts the resolve -> client runs | 189 | 350 | 1,849 |
| client: get + release | 25 | 33 | 22 |
| **round trip** | **327** | **558** | **2,077** |
| owner-side: the resolve call / the release call | 38 / 20 | 37 / 12 | 39 / 10 |

The wake is the cost: the client's engine is in its backoff loop
(`sched_yield`, about 100 ns a call on this box, the steal probe, the future
registry scan) and has to come round. With 8 tasks per scheduler the wake
column is mostly queueing behind sibling tasks (the op rate is 2.2x S=3's).
The per-op future (create, acquire, release on both sides) is about 55-65
ns of 330: the M4 share in this model. `perf`: the vdso clock is 15-20 % of
each thread's cycles, most of it the two `velo_clock_host_ns` reads around
every `run_fn` (scheduler.c, the slice accounting and watchdog), 16.5 ns
each here (M8, dropped: §3.2).

### 2.3 The language row: two hops

`bench_dict.velo served rand 10000 W 90`, mean ns per op:

| Phase | W=1, 1 core | W=1, 2 cores | W=3, 4 cores | W=8, 9 cores |
|---|---|---|---|---|
| client: post (calloc a request, create + acquire a future) | 16 | 46 | 84 | 102 |
| client: push CAS | 7 | 7 | 19 | 28 |
| client: ring the doorbell (when it rang) | 22 | 122 | 77 | 60 |
| queued: pushed -> owner applies it | 123 | 517 | 548 | 1,435 |
| owner: apply | 11 | 28 | 21 | 25 |
| reply: owner resolves -> client's `take` | 157 | 567 | 517 | 1,601 |
| **round trip** | **315** | **1,165** | **1,188** | **3,190** |
| doorbell rings per op | 1.00 | 1.00 | 0.51 | 0.32 |
| owner: requests per drain | 1.00 | 1.00 | 1.98 | 3.11 |
| owner-side resolve call | 13 | 116 | 70 | 77 |

- **Two hops per op at low W.** The owner drains its whole stack per wake
  already (up to `SERVED_BATCH`, 1024), but with one client the stack holds
  one request, so every op parks the owner on a fresh doorbell future and
  every post rings it. Both hops then pay a member's ladder: three
  `sched_yield`s, then a 10 us nap on the member's private cond
  (`velo_termination_sleep`); the waker's `velo_termination_notify` signals
  it. `perf` at W=1: 39 % of cycles in the nap's `pthread_cond_timedwait`,
  13 % in `pthread_cond_signal` (futex wake).
- **Same core is 3.7x cheaper** (315 against 1,165 ns): both hops become
  same-home future wakes.
- **At W=8 the owner is the ceiling**: ~430 ns of owner time per op at
  2.3 Mops/s, most of it the doorbell cycle (create a future, park, be
  woken remotely, be dispatched) between short drains, not the map.

### 2.4 Two spikes

Both are scratch patches (`notes/msgperf-instr/`), never landed.

- **Owner poll (`OWNER_SPIN_NS`).** When `served_owner_run` finds the stack
  empty it polls `inbox` for up to N ns (a `pause` loop, the clock read
  every 32 turns) before it creates and arms the doorbell. `served.c` is
  in velo_lang_rt, which has no public cpu-relax (the one in core's
  `internal.h` is private): M1 needs a public relax helper in core, or
  polls with `velo_thread_yield`.
- **Member spin (`SPIKE_SPIN_NS`).** At ladder level 1 a termination-group
  member spins on its `posted` count for up to N ns (rechecking
  `engine_member_has_work` when it moves) before it yields and naps.

Language row, kops/s, three interleaved rounds each (median, then range):

| W | neither | owner poll 2 us | member spin 2 us | both |
|---|---|---|---|---|
| 1 | 685 (656-758) | 2,448 (1,815-2,668) | 1,535 (1,302-1,686) | 2,279 (2,129-2,579) |
| 3 | 2,689 (1,843-3,653) | 4,301 (4,008-4,534) | 3,770 (3,403-4,165) | 4,357 (4,166-4,759) |
| 7 | 3,052 (2,473-3,134) | 4,018 (3,645-4,148) | 3,120 (3,057-3,206) | 3,839 (3,652-3,869) |

An earlier, separate set (member spin only, 3 rounds) gave the same
shape: 1.8x at W=1, 1.2x at W=7; a 10 us or 50 us spin did no better than
2 us. With the owner poll at W=1 the round trip drops from 1,137 to 369
ns: the doorbell hop goes (517 -> 58 ns queued; the owner parked 10k times
in 1M ops instead of every time) and the reply hop halves (551 -> 234 ns),
because a client whose reply comes within a few hundred ns is still in its
`sched_yield` level and never reaches the nap.

### 2.5 What the numbers say

1. The owner's doorbell park is the largest single cost of the shipped
   `served Dict` at the low client counts elite can run (W=1-3), and the
   C model cannot show it.
2. Once the owner keeps draining, what is left of a cross-core op (~370
   ns) is the reply hop (~230), the per-op allocations and future
   (~100-130: post 47, the owner's resolve 50, the client's take), and
   dispatch overhead (two clock reads per dispatch, ~33 ns, which no
   reuse removes: §3.2).
3. Same-core against cross-core shrinks from 3.7x to 1.17x after the owner
   poll: M3 loses most of its case.
4. The member spin (M2) is worth 1.0-2.2x on today's runtime (most at
   W=1) but adds nothing measurable after the owner poll on this box.

## 3. The slices, ordered

Gain per risk, with what each measures and must reach. "Row" is the
language row unless named; elite runs W=1-3 (4 threads).

| # | Slice | Expected gain | Risk | DEC |
|---|---|---|---|---|
| 1 | **M1** the owner keeps draining (§3.1) | 2-3.6x at W=1, 1.3-1.6x at W=3 | low: `served.c` only (M1b touches `velo_core`) | DEC-1616-6 |
| - | **M8** one clock read per dispatch (§3.2) | DROPPED: no second dispatch per slice to reuse a read for | | |
| - | **M5a** #1614: try-lock in the bounded steal probe (§3.3) | MEASURED, NOT LANDED: neutral idle, under burners 0.77-1.69x (bar 3x) | | |
| 4 | **M4** per-op allocation (§3.4) | 10-30 % after M1 | lite low, full high | DEC-1616-1 |
| 5 | **M2** client spin before park (§3.5) | after M1: not measurable here | CPU policy, overlaps K7 | DEC-1616-3 |
| 6 | **M5b** #1615: S0's fences (§3.6) | ~10 % on one bus ping-pong row | lost-wake windows | DEC-1616-4 |
| 7 | **M3** same-core fast path (§3.7) | after M1 at most 1.17x | placement policy | DEC-1616-5 |
| - | client-side batching (§3.8) | one message per block | surface | DEC-1616-2 |
| - | **M6** 1:1 lowering (§3.9) | own design with #1612 | high | its own |
| - | **M7** #1623 Windows wake | LANDED (a82d578ef) | | |

### 3.1 M1: the owner keeps draining

Owner-side batching already exists: the owner takes the whole stack per
wake. What it lacks is the step before the park. When the stack is empty,
the owner polls it for a bounded time before it arms the doorbell:

- **Bound.** 2 us (the spike's best; 10 and 50 us did no better), a
  constant beside `SERVED_BATCH`.
- **Never in front of other work.** The owner polls inside its `run_fn`,
  so work for its scheduler that has not reached the ready bands is
  invisible to it unless the poll asks. The exit predicate is therefore:
  a request in the stack, OR a ready task
  (`velo_scheduler_has_tasks`), OR a non-empty inbound bus, OR a resolved
  future waiter (`velo_scheduler_future_any_ready`), OR a timer due (the
  bound is also cut to the next deadline), OR
  a report request. No fairness or order change: requests are applied in
  arrival order and every reply is resolved as today.
- **Adaptive.** A poll that ends without a request (a miss) doubles a skip
  count (up to 64 parks without polling); a hit resets it. An owner whose
  clients have gone quiet stops spending even the 2 us.
- **Load-aware by the same rule.** Under oversubscription a poll that
  misses because the client never got a CPU turns itself off.
- **A DEC (DEC-1616-6).** DEC-WAKE-3 (a) answered "what may an idle
  scheduler spin" with a knob whose `polite` profile never spins
  (gitea #1566). M1 would ship a busy poll before that knob exists,
  with no way to turn it off, and outside the ladder's spin cap of half
  the cores (several served Dicts poll at once). Bounded and adaptive as
  it is, that is the user's call; §6 has the options.
- **M1b, measured, land only if it pays.** Coalescing the reply wakes of
  one drain per home scheduler: stamp every reply, then wake each distinct
  home once. It touches `velo_core`: `future.c` needs a resolve that
  stamps without waking and a per-home wake. Its soundness conditions:
  every future's seq_cst state store still precedes its own `home_sched`
  load (today's handshake in `future_resolve`); the per-home wake runs
  after the last stamp for that home, so `velo_termination_notify`'s
  count-after-publish contract holds; the same-home inline path stays per
  future (`future_wake_awaiters` matches one future). It saves nothing
  when every client has its own scheduler (the bench's default), so it
  lands only with >= 5 % on `SERVED_TPS=8 bench_served_dict served` and
  the language row with 8 tasks per scheduler, plus a lost-wake pin with
  teeth and TSan. K9's direct-wake reply slot replaces it, so it is
  written twice, the argument §3.4 makes against M4 (a); it rides with
  DEC-1616-1's answer.

As built: the poll spins on `velo_thread_spin_pause` (core's private
`thread.h`, which velo_lang_rt already links), reads the stack every turn,
and every fourth turn asks the scheduler (`velo_scheduler_has_tasks`,
`_has_report_request`, `_has_inbound`, `_future_any_ready`, a timer whose
deadline passed) and the host clock. IO readiness is not asked (a system
call); it waits out the bound. A poll that stopped for other work neither
counts as a miss nor resets the skip. `velo_lang_served_poll_counts` counts
closes, other-work stops, misses and skipped polls for the pins.

Proof bar: the served pins (`test_lang_served`, `test_lang_served_xcore`,
`test_lang_codegen_served`, the `served_*` rss fixtures) unchanged; a pin
that a closed Dict still ends a polling owner (the close sentinel is seen
by the poll); a pin that a timer due on the owner's scheduler fires
within the bound while the owner polls; TSan on `test_lang_served_xcore`.
Acceptance on elite: row W=1 >= 2x, W=2 and W=3 >= 1.3x; p99.9 no worse;
shared contender and `bench_served_dict` rows within 3 %; an idle program
holding a served Dict (one op, then a 1 s sleep) costs no more than 1 ms
more CPU.

### 3.2 M8: one clock read per dispatch (DROPPED)

The idea was that back-to-back dispatches in one slice reuse the previous
`run_fn`'s end as the next start, saving one `velo_clock_host_ns` read
(~16 ns) per dispatch. A served client or owner BLOCKs once per op, so its
slice runs a single dispatch: there is no earlier end to reuse, and the
~33 ns of §2.5 stays whatever the slice logic does. The real lever is a
cheaper `velo_clock_host_ns` itself, a separate platform change with its
own risk (the clock feeds the watchdog, schedstats and coop ticks), not a
slice of this epic.

### 3.3 M5a: #1614, the steal probe takes a try-lock (NOT LANDED)

The bounded probe (`engine_steal_bounded_probe`, every backoff pass) takes
each victim's `queue_lock` with a blocking `VELO_LOCK`. At W=3 on the
language row it was 12 % of cycles, 2.5 % in `velo_spin_lock_wait`; under
oversubscription #1614 measured the 30x collapse. The probe moves to a
try-lock and skips a busy victim; the full sweep before the deep park
(Q2, `engine_steal_full_sweep`) keeps the blocking lock, so "a miss proves
no in-domain peer had stealable work" stays true. A missed try-lock must
not cost a loaded victim its turn: the hottest `queue_lock` is usually
the peer enqueuing most, so a miss on a victim with `ready_count >= 2`
gets one retry and does not advance `steal_attempts`; otherwise the
thief could skip the only loaded peer for all seven bounded attempts and
steal only at Q2. The S2 comment above `engine_steal_bounded_probe`
("covers every peer") changes with the slice. No DEC (no order or
semantics change). Acceptance: the served xcore round trip under
`tools/flake_hunt.sh`'s burner >= 3x today's; the idle rows within 3 %;
`bench_multicore` imbalance and spawn no worse; the multi-core
participation integration tests green under the burner.

Outcome: built (lane-shared 4fd0723ac) and measured on elite, not landed.
Idle it was neutral; under oversubscription it missed the 3x bar (15
rounds: 1.69x, 0.77x, 1.11x, overlapping IQRs). The finding: `served`
collapses about 100x under one burner per core on BOTH builds, so the
steal lock is not the cause; the suspect is the wake path under CPU
contention (full text on gitea #1614). Every A/B of this epic therefore
adds an oversubscribed row.

### 3.4 M4: no allocation per op (#1565), DEC-1616-1

After M1 the per-op allocations are about a third of a round trip: the
client callocs a request and creates a future, both are freed by the other
core (a cross-thread free and a refcount that bounces), and the owner's
resolve is ~50 ns. #1565's full answer (in the later wake design,
gitea #1566) is a reusable reply slot with a direct wake: a new park primitive in
the cancel set and the finalizer set (CLAUDE.md's "same three" becomes
four), in both backends' park lowering, and designed onto that design's inbox and
kick. Built in 0.1.5 it would sit on today's wake path and be written
again at K9. The lite form stays inside `served.c`: a client task has at
most one served op in flight (an op is one park), so its request block is
reused across ops (a per-scheduler free list the owner returns blocks to
through an MPSC stack), and the future stays. Options in §6.

### 3.5 M2: spin before park on the client, DEC-1616-3

The member spin of §2.4. Before M1 it is the second-best lever; after it
its gain was inside this box's noise. It changes idle CPU for every
program (a member spins up to 2 us at each idle entry), which is exactly
K7's ruled question (DEC-WAKE-3: an adaptive default plus a knob). Options
in §6.

### 3.6 M5b: #1615, S0's fences, DEC-1616-4

About 10 % on `bench_multicore pingpong/u n=2` (one pair over the bus,
elite). The suspects are S0's re-arm and fence after the pipe drain and
`cond_parked`'s fence. K4 replaces S0's `wakeup_pending` flag with a claim
on the sleep word, so a fix now is rewritten there. Options in §6.

### 3.7 M3: same core, DEC-1616-5

Measured 3.7x before M1, 1.17x after. What is left is either placement
(co-locate the owner with its hottest client, a policy with a parallelism
cost) or fusion (the owner's handler runs inline on the client: M6c/M6d,
the pipelines EPIC's mechanism). Options in §6.

### 3.8 Client-side batching, DEC-1616-2

"A client with several ops in flight sends them together and parks once"
needs several ops in flight from one task. Today an op is one park
(DEC-1189-3). DEC-1189-4 already rules `with d.transaction():` as ONE
owner message, which is client-side batching with atomicity on top
(#1583). Options in §6.

### 3.9 M6: the 1:1 lowering

The user's slice (#1616, 2026-11-30): prove a channel or served handle 1:1
in one shared plan and lower it to a ring, with same-scheduler fusion. It
shares M6c with the pipelines EPIC #1612 and gets its design there; it is
ordered after M1-M5 because M1's measurements change its baseline.

## 4. The A/B protocol

Every slice lands with an elite before/after (main runs it; the lane writes
`notes/msgperf-RUN-<n>.txt` with the exact command lines):

- interleaved rounds (at least 5), base then slice in every round,
  medians, idle box (load and frequency logged per round);
- the language row: `VELO_CORES=W+1 ./bench_dict.bin served rand 10000 W
  {90,50,10} 400000 2000 1` for W = 1, 2, 3, and the `shared` contender
  with the same arguments as the control;
- the baseline table (`notes/elite_served_vs_shared.sh`: S=1-3, reads 90 /
  50 / 10 %, uniform and hot), so the epic's own table moves or provably
  does not;
- `bench_multicore` pingpong, yield and spawn rows, paired and `/u`;
- an oversubscribed row: the language row's served and shared contenders
  with one busy-loop burner per core, base and slice interleaved (§3.3);
- the Mac above 4 threads and ThinkWin where the slice touches a platform
  arm.

## 5. Relation to #1566 (K1-K10)

| This epic | #1566 | How they meet |
|---|---|---|
| M1 owner poll | K7 profiles | K7's knob governs the poll (`polite` = none); before K7, DEC-1616-6 |
| M1b reply-wake coalescing | K9 | K9's direct wake replaces it |
| M2 client spin | K7 | the same mechanism; DEC-1616-3 |
| M4 | K9 (#1565) | lite now or not; the full slot is K9 (DEC-1616-1) |
| M5a try-lock probe (not landed) | K8 / K10 | K10's SPMC ring replaces the locked steal |
| M5b fences | K4 | K4 rewrites the same fences (DEC-1616-4) |
| M8 clock read (dropped) | none | a cheaper host clock would be its own change |

No slice of this epic changes a ruled DEC-WAKE item without a DEC of its
own: M1 (DEC-1616-6) and M2 (DEC-1616-3) would spin before K7's knob.

## 6. Decisions

| DEC | Question | Options | Recommendation |
|---|---|---|---|
| DEC-1616-1 | M4 / #1565: 0.1.5 or 0.1.6? | (a) the full #1565 slot in 0.1.5 on today's wake path (a new park primitive, the invariant bullet to four, both backends), rebased onto K8/K2 at K9; (b) 0.1.5 gets M4-lite inside `served.c` (request blocks reused through a per-scheduler free list, the future stays; no new primitive), the full slot stays K9 in 0.1.6; (c) all of M4 in 0.1.6 as K9 | **(b)**: about half the gain at a fraction of the risk, written once; lands only with >= 8 % on the row at W=1 and W=3 |
| DEC-1616-2 | Client-side batching | (a) only through #1583's `with d.transaction():` (one owner message, ruled DEC-1189-4); (b) a separate non-atomic pipelined batch (several ops in flight, one park; a new surface and naming row); (c) the compiler fuses one task's consecutive independent served ops into one message (no surface, but those ops become atomic together: a semantics change) | **(a)** |
| DEC-1616-3 | M2, the client-side spin | (a) defer to K7 (0.1.6) with the ruled knob; (b) land now: a member spins up to 2 us at ladder level 1, adaptive (only when its last idle gap was shorter), at most half the cores, the knob with K7; (c) land now with the knob | **(a)**, unless elite's post-M1 A/B shows >= 10 % from M2, then (b) |
| DEC-1616-4 | #1615, S0's fences | (a) move to 0.1.6 into K4, which replaces the flag; (b) fix in 0.1.5 (re-arm only when a byte was drained), keep in M5 | **(a)** |
| DEC-1616-5 | M3, same core | (a) close M3 as subsumed by M1; the fusion half is M6c (#1612); (b) a placement experiment in 0.1.5 (the owner co-located with its hottest client) | **(a)** |
| DEC-1616-6 | M1 (the owner poll) before K7? | (a) land now, bounded (2 us) and adaptive, `polite` turns it off at K7; (b) as (a), and also respect a cap of half the cores across owners; (c) wait for K7 (0.1.6) | **(a)**: the largest measured gain, one owner's core for at most 2 us after its last request |
