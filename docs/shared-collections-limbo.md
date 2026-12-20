<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Shared collections: the limbo runaway (§8)

Part of the shared-collections design (gitea #68). Section numbers run
across the set: §1-§3 [surface](shared-collections-surface.md), §4
[transactions](shared-collections-transactions.md), §5-§6 [keys, values and
the handle](shared-collections-values.md), §7
[runtime](shared-collections-runtime.md), §8 [limbo
runaway](shared-collections-limbo.md); the Current state, the §9 slice plan
and the §10 decisions (DEC-68-*) are in the [core
doc](shared-collections-design.md).

## 8. The limbo runaway

### 8.1 The harness is gone

Branch `ptrie2` (1a9d599d) and `ptrie-spike` (8dc070e0) exist in no object
store on the desktop: not in the main repo, and not in any clone under
`/var/tmp/velo-scratch` (each was searched with `git cat-file -e`).
`lane-ptrie2` was deleted, and `bench_ptrie_shared.c` survives nowhere. The
exact cells cannot be replayed. The investigation below is a fresh probe
on the IN-TREE `src/velo/core/qsbr.c` (S0 lands the next harness in the tree
for this reason).

### 8.2 The probe

`/var/tmp/velo-scratch/68design-probe/probe.c` (throwaway). It unity-includes
`qsbr.c`. T threads are each a QSBR participant with their own domain. A
shared table of N=1e6 slots stands in for the trie: a commit replaces K
random slots (exchange in a new object, retire the displaced one), so most
frees are of objects another thread allocated, as under root CAS. Each
slice runs 16 commits, reports quiescence, then reclaims. The allocator is
glibc, or a thread-local free list with a busy-wait added per free to set
the free cost. Each run was caged (8G, no swap) and stopped as RUNAWAY
past 10-12M limbo objects.

### 8.3 Findings

Reclaim modes: **stock** = today's `velo_qsbr_reclaim`; **amortized** =
the same, but the freed prefix is skipped by a head index (no per-call
`memmove`), batch unbounded (`-m 1` with no `-b`); **capped** = at most 2048
frees per call, quiescence at the next slice (`-m 1 -b 2048`); **quiescing**
= an unbounded call that reports quiescence every 2048 frees (`-m 2`
requires `-b`; `-m 2 -b
2048`). Every run also took `-d <ms> -cap <n>` (duration, runaway cap),
and the rows without `-n` used N=1e6 slots. `-a 1` is the thread-local
list, `-s` the added ns per free, `-a 0` glibc.

| Arguments | Reclaim | Peak limbo | Verdict |
|---|---|---|---|
| `-t 8 -k 40 -a 1 -s 0 -m 0` | stock | 10k | bounded |
| `-t 8 -k 40 -a 1 -s 50 -m 0` | stock | 1.07M | bounded, high |
| `-t 8 -k 40 -a 1 -s 50 -m 2 -b 2048` | quiescing | 23k | bounded |
| `-t 8 -k 40 -a 1 -s 200 -m 0` | stock | >16.7M | RUNAWAY |
| `-t 8 -k {4,10,20,40} -a 1 -s 200 -m 0` | stock | >12.5M each | RUNAWAY |
| `-t 8 -k 40 -a 1 -s 200 -m 2 -b 2048` | quiescing | 73k | bounded |
| `-t 32 -k 40 -a 1 -s 200 -m 0` | stock | >14.2M | RUNAWAY |
| `-t 32 -k 40 -a 1 -s 200 -m 2 -b 2048` | quiescing | 785k | bounded |
| `-t 8 -k 40 -a 0 -m 0` | stock | >10M in 0.5 s | RUNAWAY |
| `-t 8 -k 40 -a 0 -m 1` | amortized | >10M in 0.5 s | RUNAWAY |
| `-t 8 -k 40 -a 0 -m 1 -b 2048` | capped | 36-44k (one sample 201k), 3 s | bounded |
| `-t 8 -k 40 -a 0 -m 2 -b 2048 -d 10000` | quiescing | 370k | bounded |
| `-t 16 -k 40 -a 0 -m 0` | stock | >16M | RUNAWAY |
| `-t 16 -k 40 -a 0 -m 1 -b 2048` | capped | 374k | bounded |
| `-t 8 -k 4 -n 1000 -a 0 -m 0` | stock | >15M | RUNAWAY |
| `-t 8 -k 4 -n 1000 -a 0 -m 1 -b 2048` | capped | 269k | bounded |

Both fixes hold where the stock reclaim runs away: capping a call's frees
and quiescing inside a long call. R0 does both. Box: the 32-thread desktop,
load 6-9 from other lanes, 2026-11-07. The probe's source is `docs/shared-collections-limbo-probe.md`, so
these rows can be re-run, and it seeds R0's unit test.

The per-participant epochs show the mechanism directly. In a stock run at
0.25 s, five of the eight participants' local epochs stood at about 8,632
while the global epoch was 9,277. At 0.50 s the same five still stood there
while the global epoch had reached 22,214. Those five were inside
`velo_qsbr_reclaim`, freeing a large eligible prefix without reporting
quiescence. Every other scheduler's grace period waited on them.

**The mechanism: a reclaim convoy.**
1. `velo_qsbr_reclaim` frees EVERY eligible record in one call, and the
   caller reports quiescence only at the next slice boundary.
2. When a free is expensive, a big eligible prefix means a long
   non-quiescent stretch, which stalls every other participant's grace
   period.
3. A stalled participant keeps committing WITHOUT freeing, so it runs faster
   and piles up limbo. When the stall ends, that whole pile comes due in its
   next reclaim, which is longer still.
4. The amplitude grows with each round. There is no backpressure: a
   producer whose grace period is stalled pays nothing.

A secondary term is `velo_qsbr_reclaim`'s `memmove` of the remainder, which is
O(limbo) per call. Removing it alone does not stop the runaway (the `amortized`
row: still past 10M at T=8). It is quadratic at scale, so R0 fixes it too.

**It matches the spike's pattern.** In ptrie2, `malloc` ran away in most
cells (limbo 7-30M even at 1e3 keys, 1r1w), which fits glibc's expensive
remote free. `bump` never did (269k at the worst shape), because its free is
a counter decrement. `mag` ran away only at 1e6 keys, 8r8w, S>=8, the one
shape where its global stack saw 3,567-16,122 operations per 1k commits,
which made its frees expensive. Hot-key variants of the same shape stayed
small, with fewer distinct displaced nodes and those cache-hot. The
`--mag-skip` attempt made allocation slower and limbo worse, which fits as
well.

**Interaction with node size and layout.** Layout sets two inputs: how
many nodes a write displaces (the depth, which #29's level compression
lowers) and what a free costs (size-class spread, which drives `mag`'s
global-stack traffic). At a fixed 200 ns free cost the probe ran away for
every K from 4 to 40, so fewer nodes per write does not make the convoy go
away. It only moves the free cost at which the convoy starts. The cause is
the reclaim structure, and L1 neither fixes nor depends on it.

### 8.4 Does it block the design?

It blocked shipping any MULTI-WRITER write path (S1's writes and S3), so
R0 and G0 came first; it did not block this doc, the read path, or L1.

**As landed.** R0 (3a75f3ee, gitea #1019) bounds a reclaim call's frees
and lets it quiesce between batches; G0 (d606d140, #1017) is the real GC
task, one per scheduler; G1 (1c512c61, #1029) starts it at a scheduler's
first trie retire and gives it its own trie limbo; #1044 (abcc36f7) orders
a retire's stamp against a reader's quiescent report. R0 implemented this
recommendation, kept for the record: in `qsbr.c`,
1. bound a reclaim call's frees (a batch), and add a variant that takes the
   caller's participant id and reports quiescence between batches (legal: a
   reclaimer holds no protected pointer while it frees);
2. supply the backpressure MECHANISM: a bounded-batch reclaim and a
   high-water-mark query on the domain (G0 owns the commit-time policy that
   uses them);
3. skip the freed prefix with a head index and compact only past half
   (amortized O(1)).

**What explains the runaway, against #1017's list.** The probe has NO GC
task: each thread reclaims its own domain at its slice end, as spike 2's K
clients did. It still runs away, so the GC task's yield-every-slice
behaviour is not what causes it. The cause is the unbounded, non-quiescing
reclaim call (the convoy above). The MISSING BACKPRESSURE is the amplifier:
a writer whose grace period is stalled pays nothing and races ahead, which
is step 3 of the mechanism. The `capped` rows show that a bounded call alone
is enough while free capacity exceeds the retire rate; backpressure is what
keeps limbo bounded when it does not (the probe never ran that regime long
enough to show it). The 16-23M cells (`mag`, 8r8w, 1e6 keys, S>=8;
`ptrie2-results.md`, summarised on gitea #675) fit this
account: their frees were expensive (3,567-16,122 global-stack operations
per 1k commits), and nothing bounded a call or slowed a writer. The harness
is lost, so whether spike 2 reclaimed from its clients or from a GC task
cannot be checked; either path has the same unbounded call. Nothing else is
needed to explain those cells, but only a re-run on the S0 harness after R0
and G0 can confirm it.

Pin: a unit test with T participants and an expensive free function that
asserts bounded limbo, teeth-checked against today's `qsbr.c`; the probe's
glibc and `-s 200` rows (the probe file) are the shape. Measure the unchanged
read paths: `bench_ptrie` before and after.
