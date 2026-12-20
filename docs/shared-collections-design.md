<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Shared List / Set / Dict on the Ptrie (design round, gitea #68)

## Current state (2026-11-28): R1 (incl. R1e keyed tries), S1, S2 str keys and values, S3 (the block: VM, native, its concurrency rows, its hash cache), S0, L1 (f), the W=6 default, L1 inline entries, N1 (the `shared` qualifier), the C bulk ops (#1064), the language bulk ops with a plain source (#1064 L3a: `|=`, `update`, `-=`, `&=`, one commit each) and the snapshot reads (L3c: `copy()`, the non-mutating ops and subset tests with a shared operand, a shared source) and `setdefault` (#1056, one get-or-insert commit) and the reader's quiescence report (#1053) landed, and a parking callee may return a handle it minted (DEC-68-30, #1078 (d)), and S5's spike row, L0 (the ptrie's dense append/pop, no length word) and L1-L4 (`shared List` on the checker, the VM and the C backend, and in a transaction block per DEC-68-31), then `extend` (#1196: one commit, `velo_ptrie_append_many`) and `xs[i] += v` (#1196: one atomic update, `velo_ptrie_update_at`) and the copy-in `shared List[T](xs)` and the one-snapshot reads (`copy()`, iteration, `in`, slicing), and a snapshot-exact `len` (#1175, DEC-1175-1 (c): the count rides in the ptrie's root record, at a measured write cost: `docs/ptrie/README.md` "The element count"); DEC-68-1..20 settled by the user; DEC-68-21..29 settled 2026-11-08, DEC-68-31 (`shared List` in a block) 2026-11-13 (the plan and its reasoning: `docs/shared-collections-plan.md`)

**What this is.** A second way to share data between tasks, beside message
passing: `shared Dict[K, V]`, `shared Set[T]` and (S5) `shared List[T]`, backed by
the copy-on-write Ptrie (`docs/ptrie/README.md`). A reader takes no lock and
sends no message. A writer commits a new root by CAS. A `with
d.transaction():` block reads one snapshot, buffers its writes and commits
them atomically, and re-runs when it loses a conflict.

**What the spikes settled (§1).** The #675 spikes measured the Ptrie
against the best task + message control: read-mostly use wins (99/1 reads
21-26x, 90/10 3.1-4.1x; a read 20-40 ns vs a ~330 ns round trip);
transactions commit by root CAS with rebase plus a gated fallback (hybrid,
gating the client, not a writer task). Dropped: fire-and-forget writes, a
pure single-writer commit, a hard `retries` abort. The write-losing forms
(50/50 and below, hot-key 8r8w) stay, each verdict marked **re-measure
after #29** (#675 measured the W=5 layout, the default then).

**Surface (§2-§4).** `shared` is a type qualifier (N1, DEC-68-24): `d:
shared Dict[int, str] = {}` (or `shared Dict[int, str]()` where no
annotation fixes the type, and `shared Dict[K, V](d)` to copy a Dict in), then
`Dict`'s `d[k]`, `d.get`, `in`, `len`, `d[k] = v`, `del d[k]` (DEC-68-19),
and an atomic `d[k] += 1` (inside a block: a snapshot read plus a buffered
write). Reads COPY OUT (§3); `len` outside a block is exact for the snapshot
it reads (#1175). A body may not park, yield, or assign an outer
binding; `!`, `fail` and a fault ABORT it; every read it makes, absent keys
included, is validated at commit (serializable; `len` refused, DEC-68-18).

**No boxing (§6).** One runtime library over 8-byte slot words and a
per-type ops record (`cgkeyed.h`'s pattern), the same bytes on both backends.

**Runtime (§7), as landed.** All node layout sits behind the node-access
seam (`src/velo/lib/ptrie_node.inc`, L1 (f)); every block goes through the
§7.3 process-wide pool and one release, QSBR included (R1a, R1b), into
per-scheduler QSBR domains. A set stores no value, a list no index, and
the path is the key (R1c); every single op is multi-writer safe by root
CAS + rebase (R1d-1), and a contended trie's single ops are COMBINED (one
batch per lane, one root CAS; on by default, engaged by measured
contention: docs/ptrie/README.md "Commit combining"); attempts validate
every read and fall back to a commit gate in the root word (R1d-2), and build their writes TRANSIENT (in place on
the nodes the build made, #1064); C bulk ops commit many keys at once (§7.1).
KEYED tries (R1e, §5.1 As built: `velo_ptrie_create_keyed`) hash a key word
onto the path, store it beside its value and share a collision bucket between
keys whose hashes are equal, attempts included. #29's layout track L1: W=6 in
16 bytes (the default) and inline entries landed; level compression later.

**Language (S1, S2, N1; §9's notes).** `shared Dict` / `shared Set` on both
backends, every block context: int-like keys on the path, str/bytes keys on a
keyed trie (S2a: seeded hash, a refcounted copy per stored key), scalar,
str and bytes values (S2b: the trie references its values), every §2.2
single op, the atomic `+=`, the §2.3 warning, the SHARE crossing and
remote-safe placement. Bulk ops from a plain source (#1064 L3a,
`bulk-ops-dream.md`): one commit through `velo_ptrie_insert_many`, and
`-=` / `&=` through a transient trie of the destination's key mode and seed.
A whole-operand read (L3c: `h.copy()`, `s | t`, `union`, the subset tests, a
shared source) copies the shared operand out of ONE snapshot
(`velo_lang_shared_walk` over `velo_ptrie_walk`; each operand its own, the
same collection on both sides once, `velo_lang_shared_reads_one_copy`)
into a plain value first, so a shared source reaches the plain-source op re-hashed under the
destination's seed; inside a block every such read is refused (B10,
DEC-68-23).
The handle is OWNED BY THE MINTING TASK'S CHANNEL POOL
(`velo_chan_pool_hold`), a channel's lifetime, not refcounted (§5.4).

**The limbo runaway (§8)**, a QSBR reclaim convoy, is fixed (R0 #1019, G0
#1017, G1 #1029: a scheduler's GC task owns trie limbo; #1049 a writer and
#1053 a reader that never yields, §7.4).

**Slices (§9).** R0 → G0 → R1 → S0 (idle run 2026-11-08: reads scale, writes
collapse with S) → S1 → S2 (struct keys left) → S3 (block: S3a VM, S3b native,
S3c rows, S3d hash cache; `docs/shared-collections-s3.md`) → S4 (iteration) →
NEXT: `docs/shared-collections-plan.md` (N1 `shared` qualifier, S2c, ...).
**Dream:** `docs/smallbank-dream.md`, `tpcc-lite-dream.md`, `bulk-ops-dream.md`.

## Where the rest lives

This core doc keeps the Current state, the §9 slice plan and the §10
decisions (DEC-68-*). Section numbers run across the set, so a `§N`
anywhere names one place:

| § | Chapter |
|---|---------|
| §1-§3: the spikes, the surface, reads | [shared-collections-surface.md](shared-collections-surface.md) |
| §4: the transaction block | [shared-collections-transactions.md](shared-collections-transactions.md) |
| §5-§6: keys, values, the handle and its crossing, the VM side | [shared-collections-values.md](shared-collections-values.md) |
| §7: the runtime (commit, layout studies, the pool, QSBR) | [shared-collections-runtime.md](shared-collections-runtime.md) |
| §8: the limbo runaway | [shared-collections-limbo.md](shared-collections-limbo.md) |
| §9-§10: slice plan, decisions | this file |

---

## 9. Slice plan

Each slice lands green on the full ladder, with both backends agreeing.
Each language slice ships with codegen-parity cases (compile, run and diff
against the VM) for every admitted shape and block context, a parity-asan
pass on every newly admitted shape, a `tsan_cores` row (VM and native at 8
schedulers), and an idle-box acceptance row (`tools/bench_report.sh`)
against the best message control (owner task + `Dict`, batching owner
included), written as a velo program run on both backends. The ladder has
no bench rung, so an acceptance row is a measured verdict recorded in this
doc, never a ctest timing gate.

| Slice | What | Pins / rows |
|---|---|---|
| **R0** (LANDED 3a75f3ee) | QSBR reclaim fix (§8.4), per-scheduler domains | unit test (bounded limbo, expensive free) with teeth; `bench_ptrie` before/after; `test_ptrie` unchanged |
| **G0** (gitea #1017; LANDED d606d140, G1 1c512c61) | the real ptrie GC task, one per scheduler (§7.4): park/wake on retire, bounded passes, the limbo high-water mark that slows writers, deliberate shutdown | unit tests: an idle scheduler's GC task is parked (no slice spent), a retire on its scheduler wakes it, limbo stays under the mark with an expensive free, teardown with pending limbo is ASan/LSan-clean, terminating a parked GC task and then tearing down is ASan/LSan-clean |
| **L1** (track, gitea #29) | (f) node-access seam first, W=6 16-byte packing, the native-popcount W=5/W=6 re-measure, the W=6 default and inline entries (LANDED); then level compression (its node mark: §7.2 (g)) (after #29's cluster census on Velo's key sets), zero-prefix elision, bitmap-free nodes, dynamic width | `test_ptrie` at both widths; `bench_ptrie` rows; then the #675 write cells (50/50, 0/100, hot 8r8w) re-run on the S0 harness, and §1's "re-measure after #29" verdicts updated |
| **R1** (LANDED 9f39bba2..43c01fb0, R1e-1 71cc7e2b; R1e-2 below) | ptrie value model: path-held keys, header-only set leaves, per-attempt chunk + `mag` pool, root CAS + rebase API, hashed-key buckets | unit tests per layout ask (bytes/key measured: set has no value word, list has no index); ASan |
| **S0** | the bench harness IN TREE (`bench/shared_coll/`, `VELO_BUILD_BENCH`): velo programs for the contenders and the controls, through the language (user ruling 2026-11-07; `bench_ptrie.c` stays the C microbench) | `bench_lang_eval_runs`-style exit-status case only; rows recorded here (§9, S0 as built) |
| **S1** | `shared Dict` / `shared Set`, int-like keys, scalar values; single ops incl. `+=`; crossing row SHARE; remote-safe placement | parity cases (every op, missing-key fault, `+=` under 8 schedulers with a sum check); `tsan_cores`; acceptance 99/1 and 90/10 at S=8, 16 must win (worst above best) |
| **S2** | str/bytes keys and values, struct keys (`__eq__`/`__hash__`), buckets | parity incl. a deliberately colliding `__hash__`; missing-dunder diagnostic case; str-key acceptance row |
| **S3** | `with d.transaction():` (checker rules §4.2, plan arms §4.3, every context §4.4), the TXN-PURE query, CAS + rebase with the commit gate | parity per context row; checker refusal cases per rule; bank-transfer invariant under 8 schedulers (sum conserved); N outside `d[k] += 1`s raced against M blocks that each do `d[k] += 10` (final == N + 10·M); a check-then-insert block raced against another inserter (exactly one insert wins); the write-skew pair (block A reads `a, b` and, if `a + b >= 1`, decrements `a`; block B the same for `b`; under 8 schedulers, assert `a + b >= 0`); a DETERMINISTIC runtime unit test at R1/S3 (open an attempt, read k absent, commit an insert of k from outside, commit the attempt: validation fails and the body re-runs), teeth-checked by neutering the absent-entry validation; the `len(d)`-in-a-block refusal; fairness row (64r1w among 1r1w) against the gate; long-body row (§4.5); hot-key row and both owner controls (open verdicts) |
| **S4** | iteration (cursor outside, snapshot inside) | spike row first; parity incl. a mutate-during-iterate case with an order-independent assertion |
| **S5** (spike row, L0 the ptrie's dense ops, L1/L2 checker and VM, L3 native, L4 transactions per DEC-68-31, LANDED; an idle re-run of the spike row owed) | `shared List` (append/get/set/pop/len) on today's layout (L1 (c) stays on #29, user 2026-11-13) | spike row (`docs/ptrie/README.md` "Dense tries"): append-heavy loses to the controls, read-mostly wins; parity; acceptance row |
| **S6** | struct values (memcpyable first), DEC-68-9's @-config if ruled | parity; parity-asan; RSS row |
| **S7** | borrowed views in blocks, only if a row shows copy-out costs | the M4/M6 confinement cases |

R1 lands in slices: **R1a** (LANDED) every node release goes through
`pt_node_destroy`, the QSBR retire included, pinned by
`test_ptrie_node_release` counting the seam's allocator hook
(`PT_NODE_ALLOC` / `PT_NODE_RELEASE`); **R1b** (LANDED) the seam's allocator
becomes the §7.3 process-wide pool, the hook staying its override point so
the R1a pin survives; **R1c** (LANDED) the value model (§7.2 items 1-3);
**R1d** the multi-writer commit API (§7.1), as R1d-1 (single ops with CAS +
rebase, and remove; LANDED) and R1d-2 (the attempt API and the gate;
LANDED);
**R1e** hashed-key buckets (DEC-68-14), as R1e-1 (keyed tries, every
single op; LANDED) and R1e-2 (attempts on a keyed trie; LANDED).

**S1 as built** (LANDED, one commit: the runtime has no sample program
without native). The runtime library `include/velo/lang/shared_coll.h`
(`velo_lang_rt`): `velo_lang_shared_new` mints a dict or a set into a channel
pool, and `find` / `get_or` / `contains` / `len` / `store` / `remove` /
`update` are the §2.2 single operations over 8-byte words; `update` is the
atomic `d[k] op= v` on `velo_ptrie_update`, its arithmetic and faults
`int_ops.h` / `float_ops.h`'s, so it agrees with `x op= v` on a local. `d[k]`
reads through `velo_ptrie_lookup`, a presence form added to the ptrie (one
snapshot tells a stored value from an absent key; `velo_ptrie_find`'s sentinel
cannot, for any word may be stored). The handle is not refcounted: the
minting task's channel pool owns it (`velo_chan_pool_hold`, a core pool's
generic held-object list), so it lives exactly as long as a `Chan` minted at
the same point; the checker gives it Chan's escape rules (a spawned task's
result may not carry one, the reach walks' CHAN and TASK_BOUND leaves), and
the SHARED crossing row copies Chan's cells.
- Checker (`typecheck_shared.c`): two kinds, `TY_SHARED_DICT` /
  `TY_SHARED_SET` (`VELO_LT_SHARED_*`); keys pass the Dict-key predicate,
  then v1's int-like narrowing (int, enum, char, bool); values int, float,
  bool, enum, char. (As built by N1: `{}` in a shared slot takes the slot's
  type and is rewritten to a pinned `shared()` call; `shared Dict[K, V]()`
  / `shared Dict[K, V](d)` carry the qualified TYPE node as the callee.) The
  methods ride their free forms with the call kinds
  `VELO_AST_CALL_BUILTIN_SHARED_*`, which both backends dispatch on. No op
  asks for a `mut` root (the binding is not mutated, as a Chan send).
  Refused as "not supported yet", the message naming the feature (user
  ruling: never a slice or issue id): str/bytes/struct keys and str values
  (S2), `with d.transaction():` (S3, a parse error), iteration and printing
  (S4), `shared List` (S5), struct values (S6), a field or parameter default;
  a container value and any other method are refused outright. The crossing
  row is `VELO_LANG_CROSS_ROW_SHARED_COLL` (not to be read as the SHARE
  mode).
- VM: ten SHARED_* opcodes (`vm_ops_shared.inc`), each a thin call; the
  handle's slot kind reads as a bare pointer (`VELO_LANG_EXTERN` tag, no new
  value tag). Native: `CT_SHARED` (`velo_lang_shared_t *`) and
  `cgshared.h`'s latch wrappers; a program holding a handle threads
  `velo__chans`. Operands are sequenced handle, key, value on both; `+=`
  evaluates its right-hand side before the one update, so a missing key
  faults after it.
- Crossing: a spawn argument, a sync call, a struct member and
  `.deepcopy()` share the handle; a spawn with a handle argument (bare or a
  struct member) stays remote-safe (`test_lang_placement`). RESIDUE, each
  Chan's existing class (a `Chan` behaves identically), none a miscompile:
  a `List`, `Dict` or tuple of handles, a generator
  yielding one and a parking sync callee returning one run on the VM and
  decline natively. Filed together with the Chan cases.
- Acceptance row (native, Release `build-rel`, -O2 emitted C, 1000 int keys,
  each client one task; the control is an owner task holding a `Dict[int,
  int]` behind a request channel `Chan[int, int]`, the clients `ask`ing;
  `/var/tmp`-local harness, `S0` not yet in tree). Measured 2026-11-07 at
  load 16.7-18.6 on the 32-thread desktop, NOT idle (other lanes running):
  three runs each, Mops/s, shared Dict vs owner.

  | mix | S | shared Dict (3 runs) | owner control (3 runs) | worst / best |
  |---|---|---|---|---|
  | 99/1 | 8 | 155.5, 183.1, 164.9 | 1.31, 1.04, 1.03 | 119x |
  | 99/1 | 16 | 182.1, 187.5, 171.2 | 1.00, 1.12, 1.18 | 145x |
  | 90/10 | 8 | 28.9, 24.3, 27.8 | 1.06, 1.25, 0.98 | 19x |
  | 90/10 | 16 | 24.7, 24.1, 25.0 | 1.13, 1.06, 0.95 | 21x |

  The shared Dict's worst run is above the control's best in every cell: the
  row PASSES. The margin is far wider than the spikes' (§1: 21-26x at 99/1)
  because this control pays a full request-channel round trip per op where
  the spike's `L` was a C lock-free queue; an idle-box re-run on the S0
  harness with a batching owner is owed.
Pinned by `test_lang_shared_coll` (the runtime, incl. 8 scheduler threads
racing `+= 1` to an exact sum while a key flips between the words 0 and
-1), `test_ptrie_value_model` (lookup), `test_lang_codegen_shared` (every op,
every block context, the faults, the SHARE crossing, a struct member),
`test_lang_typecheck_shared` (every refusal, the warning), the tsan_cores row
`cores_shared.velo` (VM and native at 8 cores, exact sums), parity-asan on
every case, and `examples/shared_counter.velo` (the runtime-link sample).

**S0 as built** (LANDED). `bench/shared_coll/` (its README is the
reference): `bench_dict.velo` (int keys), `bench_enum.velo` (enum keys) and
`bench_gc.velo`, each one program over every contender, run by `run.sh` on
the VM (`--cores S`) and natively (`--emit-c`, -O2, `VELO_CORES=S`), every run
caged and under `VELO_SCHEDSTATS` (each row shows how many schedulers did
work). Contenders: the `shared Dict` with W = S client tasks; the owner task
holding a `Dict` behind a request channel, one round trip per op (S1's
control); the batching owner (64 ops per request); and the one-task floors
(a local `Dict`, and a `shared Dict` without a spawn). Key sets seq, rand
(51-bit scrambled), dense (visited in order, the list-like pattern) and an
enum; since S2 a str set (the rand set spelled `"key-<k>"`,
`bench_str.velo`). Rows: throughput, p50/p99 per op kind (`d[k]`,
`k in d` hit and miss, `d[k] = v`, `d[k] += 1`, `del d[k]` and the
re-insert), RSS per key built and drained and the peak against `Dict` /
`Set`, and the GC rows (readers timing every read through two churn phases,
RSS sampled every 5 ms, with and without `coop` yields). The profiles:
`gate` (ctest `bench_shared_coll_runs`: exit status, a missing row, the floor
`shared Dict` answering exactly as the floor `Dict`, VM and native floors
agreeing), `report` (`tools/bench_report.sh` runs it through the build's
`bench/bench_shared_coll` launcher) and `full` (`tools/idle_bench.sh` step
`shared_coll`). The per-scheduler GC task is not queued by the runtime yet
(#1029 (c)) and the writer backpressure (`VELO_QSBR_PENDING_HIGH`) has no
switch, so the GC rows measure the slice-boundary reclaim as it is.
- First measurement (report profile, `build-rel`, 2026-11-07, 198 s; LOADED,
  not idle: other lanes ran, 1-minute load 2.2-31.9 over the run on the
  32-thread desktop; one trial per row, so no spread). **An idle-box run is
  owed** (`tools/idle_bench.sh --wait-idle`, step `shared_coll`, the full
  profile with three trials); every verdict below is provisional until it
  lands. Mops/s, 1000 keys, W = S client tasks; every row's schedulers all
  did work (`active` S/S).

  | backend | keys | mix | S | shared Dict | owner | batching owner | ratio |
  |---|---|---|---|---|---|---|---|
  | native | rand | 99 | 8 | 94.1 | 0.96 | 17.2 | 5.5x |
  | native | rand | 99 | 32 | 89.1 | 0.05 | 3.19 | 28x |
  | native | rand | 90 | 8 | 22.8 | 0.37 | 6.52 | 3.5x |
  | native | rand | 50 | 8 | 4.90 | 0.58 | 1.68 | 2.9x |
  | native | dense | 99 | 8 | 199 | 1.21 | 15.5 | 12.8x |
  | native | enum | 90 | 8 | 41.5 | 1.14 | 22.3 | 1.9x |
  | native | enum | 50 | 8 | 9.76 | 1.48 | 24.2 | **0.4x** |
  | vm | rand | 99 | 8 | 7.84 | 0.95 | 3.76 | 2.1x |
  | vm | rand | 90 | 8 | 14.7 | 1.47 | 4.05 | 3.6x |
  | vm | rand | 50 | 8 | 5.67 | 0.74 | 1.04 | 5.5x |

  Findings. (1) The batching owner is the best control everywhere and S1's
  request-per-op owner collapses with S (0.05 Mops/s at S=32 natively), so
  S1's 119-145x reads as ~5x against the batching owner at S=8; 99/1 and
  90/10 still win at S=8 on every key set and backend. (2) The one loss is
  the hot-key write row: the enum set (16 keys every task writes) at 50/50,
  0.4x at S=8 and 0.2x at S=32, the CAS-on-one-path cost §1 predicted
  ("re-measure after #29"). (3) Native reads stop scaling past S=8 in this
  run (rand 99/1: 94 at S=8, 89 at S=32); the load (up to 32 on 32 threads)
  makes that unreadable until the idle run. (4) The one-task floors split:
  the local Dict is 2.6x faster on the enum set at 50/50, the shared Dict 2x
  faster on the dense set at 90/10 and 50/50 (the Dict's `del` is the slow
  op, below).
- Memory (native; the VM's per-key figures match): built in a `coop` loop,
  1e6 keys, shared Dict 69 B/key (seq) and 116 (rand) against Dict 82;
  shared Set 57 / 116 against Set 66 (a rand shared Set saves no space over a
  shared Dict: the nodes dominate). At 20000 keys the shared collections cost
  495-789 B/key, a fixed few MiB of pool. Deleting every key leaves RSS
  where it was (the pool keeps the nodes). Built in a PLAIN loop (no slice
  boundary) the same 1e6 keys cost 723 (seq) and 1162 (rand) B/key: every
  displaced node stays in the limbo until the task yields.
- GC effect (rand, 100000 keys, 4 readers, 2 churners, S=10, 100 ms phases):
  with `coop` yields, RSS rises by 78-162 MiB in the first churn phase and
  stays flat through the second (reclaimed and reused); without yields it
  climbs 280-330 MiB in EACH churn phase (nothing reclaimed while the churners
  and readers run). A reader's `d[k]` p50 goes from 70-90 ns to 140-300 ns
  natively while churn runs and back after, its 1024-read block p99 from
  ~240 us to 470-680 us, with or without yields (memory traffic, not only
  reclaim). The GC task (#1029 (c)) and a backpressure switch are not there
  to compare; those rows are owed when they land.
- Found while measuring: deleting every key of a plain `Dict` or `Set`
  was quadratic in its size on BOTH backends (VM, 40000 keys: 1.0 s and
  2.6 s; native Dict, 80000 keys: 9 s), insertion order or reverse. Fixed
  by #1048 for those two orders (a remove closes its gap from the shorter
  side), so the memory rows now drain every collection at 1e6 keys too; a
  remove from the middle still moves up to half the entries.

**S2 lands in slices**: S2a str and bytes KEYS (LANDED, §5.1 "As built
(S2a)"), S2b str and bytes VALUES (LANDED, §5.2 "As built (S2b)": copied out
on read, the trie's value references dropping a replaced value after a
grace), S2c struct keys (the struct's
`__eq__` / `__hash__`, which run in the CALLER's context: an arena and a
fault latch per call, which the trie's per-collection `ctx` cannot carry).
S2a: the checker admits str and bytes keys and set elements; the VM's
SHARED_NEW / SHARED_OF carry the key class (`VELO_SHARED_NEW_ARG`), native
emits `velo_cgshared_new(..., VELO_LANG_SHARED_KEYS_STR, ...)`,
`velo_cgshared_of_si` and a key cast to its slot word (`lower_shared_key`).
Pinned by `test_lang_codegen_shared` (54_shared_str.velo: every op, every
block context, keys built apart with equal text, keys minted in a loop body
read after it, the faults), `test_lang_typecheck_shared`,
`test_lang_shared_coll` (the copy, and readers racing a remover under
ASan), the tsan_cores row `cores_shared_str.velo` (VM and native at 8
cores, exact sums), parity-asan on every case, and the S0 harness's `str`
key set (`bench_str.velo`). S2b: `test_ptrie_value_refs`,
`test_lang_codegen_shared` (55_shared_str_values.velo: every op, every
context, a value read before a park outliving a replace during it),
`test_lang_shared_coll` (the copy, readers racing a replacer under ASan) and
`cores_shared_str.velo`'s value phase.
- str-key acceptance row (report profile, speed part, `build-rel`,
  2026-11-07, LOADED: 1-minute load 5.7-16.1 on the 32-thread desktop, other
  lanes running; one trial, so no spread; an idle run is owed). 1000 keys of
  5-20 bytes, Mops/s, shared Dict / best control (owner or batching owner):

  | backend | mix | S=1 | S=8 | S=32 |
  |---|---|---|---|---|
  | native | 99 | 19.4 / 17.7 (1.1x) | 81.1 / 14.3 (5.7x) | 110 / 13.9 (7.9x) |
  | native | 90 | 16.4 / 14.9 (1.1x) | 20.0 / 9.56 (2.1x) | 11.2 / 7.32 (1.5x) |
  | native | 50 | 9.45 / 8.61 (1.1x) | 4.20 / 4.10 (1.0x) | 2.12 / 2.50 (**0.8x**) |
  | vm | 99 | 3.19 / 1.98 (1.6x) | 20.7 / 4.52 (4.6x) | 29.9 / 4.51 (6.6x) |
  | vm | 90 | 3.06 / 1.91 (1.6x) | 12.9 / 3.71 (3.5x) | 11.4 / 3.79 (3.0x) |
  | vm | 50 | 2.68 / 1.72 (1.6x) | 4.89 / 2.58 (1.9x) | 1.86 / 1.88 (1.0x) |

  99/1 and 90/10 win at S=8 and 32 on both backends. Against the rand int
  set of the same run, native reads cost about a third more (99/1 at S=8:
  81 vs 130) and the one-task shared Dict floor runs at 0.67x of the local
  `Dict[str, int]` (19.4 vs 29.0; the int set is at parity), the byte hash
  and compare per op. The write-heavy 50/50 loses to the batching owner at
  S=32 natively, as the int keys' hot-key row did: each store also mallocs
  its key copy (§5.1).

NEWS bullets land with S1, S2, S3, S4, S5 and S6 (user-visible). R0, G0,
R1, L1 and S0 are internal.

## 10. Decisions for the user

All nineteen are settled (user 2026-11-07): every recommendation below was
accepted, and DEC-68-19 was the user's own ruling. The options stay for the
record; a later change of mind is a new DEC.

- **DEC-68-1: the type names.** **SUPERSEDED by DEC-68-24 (the `shared` qualifier, N1).** Was: **SETTLED (user 2026-11-07): (a), as recommended.** (a) `SharedDict` / `SharedSet` / `SharedList`
  (R2 CapWords; "shared" says what the holder gets, as `listen_shared`'s R96
  argued), with `SharedDict.of(d)`; (b) a wrapper `Shared[Dict[K, V]]`
  (one new name, but it reads as a type constructor over any type and
  invites `Shared[int]`); (c) `ConcurrentDict` (Java's word; longer, and
  names the mechanism class). **Recommend (a).**
- **DEC-68-2: the block spelling.** **SETTLED (user 2026-11-07): (a), as recommended.** (a) `with d.transaction():` (a method:
  R11 puts container ops on methods); (b) `with transaction(d):` (R11's
  free-function concurrency family); (c) a soft keyword `atomic d:` (a new
  statement head). **Recommend (a):** Python-shaped, no keyword, and it
  names the collection whose root commits.
- **DEC-68-3: `return` / `break` / `continue` out of a body.** **SETTLED (user 2026-11-07): (a), as recommended.** (a) refused
  in v1; (b) abort, then exit (the spike's assumption); (c) commit, then exit
  (Django). **Recommend (a)**; widen to (b) or (c) only with a use case.
- **DEC-68-4: outer bindings in a body.** **SETTLED (user 2026-11-07): (a), as recommended.** (a) read-only (frozen) inside the
  block; (b) assignable, snapshotted and restored on each re-run.
  **Recommend (a).** It is new CHECKER work (a block-scoped frozen origin
  through M4's doors plus a refusal to rebind an outer binding, §4.2 rule
  2), but checker-only; (b) needs a snapshot-and-restore mechanism in the VM
  and both native emitters.
- **DEC-68-5: contention policy.** **SETTLED (user 2026-11-07): (a), as recommended.** (a) hybrid, no user knob, a block always
  commits; (b) a `retries=` kwarg plus a conflict error on exhaustion.
  **Recommend (a)** (§1: a cap trades aborts only).
- **DEC-68-6: `d[k] += 1`.** **SETTLED (user 2026-11-07): (a), as recommended.** OUTSIDE a block: (a) one atomic
  read-modify-write against the live root; (b) refused outside a block.
  **Recommend (a)**, plus the §2.3 warning on the two-op spelling. INSIDE a
  block it is never the live atomic form: it is a snapshot read plus a
  buffered write, validated at commit (§2.3, §4.1). Settled whichever
  option is chosen, because the live form inside a block would mix the
  snapshot's view with the live root's.
- **DEC-68-7: iteration order and consistency.** **SETTLED (user 2026-11-07): (a), as recommended.** (a) key / hash order, a
  weakly consistent cursor outside a block, the snapshot inside; (b) a
  full snapshot copy for every `for` (O(n) per loop). Insertion order, as
  `Dict` has it, is not offered by either. **Recommend (a)**, with the
  difference from `Dict` documented.
- **DEC-68-8: containers as values.** **SETTLED (user 2026-11-07): (a), as recommended.** (a) refused; (b) allowed, copied on
  every read and write. **Recommend (a)** until a row says otherwise.
- **DEC-68-9: the @-config for building a value in the pool.** **SETTLED (user 2026-11-07): (a), as recommended.** (a) defer the
  spelling until S6 measures a struct copy; (b) name it now (for example a
  decorator on the struct). **Recommend (a).**
- **DEC-68-10: one collection per block.** **SETTLED (user 2026-11-07): (a), as recommended.** (a) v1 refuses a second shared
  collection and a nested block; (b) multi-root commit (needs a
  gate-serialized multi-root commit). **Recommend (a).**
- **DEC-68-11: fire-and-forget writes.** **SETTLED (user 2026-11-07): (a), as recommended.** (a) dropped, not offered; (b) an
  opt-in `put_nowait`. **Recommend (a)** (fairness and read-your-write).
- **DEC-68-12: the pool.** **SETTLED (user 2026-11-07): (a), as recommended.** (a) one process-wide pool with per-scheduler size
  classes; (b) a pool per trie. **Recommend (a).**
- **DEC-68-13: where R0 lives.** **SETTLED (user 2026-11-07): (a), as recommended.** (a) in `qsbr.c` for every domain (today the
  task GC's and each trie's); (b) private to the shared collections.
  **Recommend (a):** the convoy is in the primitive.
- **DEC-68-14: the hash width.** **SETTLED (user 2026-11-07): (a), as recommended.** (a) a 64-bit hash path plus collision
  buckets; (b) a 128-bit hash spread over a deeper path (fewer buckets, a
  longer walk, more memory). **Recommend (a).**
- **DEC-68-15: `.deepcopy()` of a value holding a handle.** **SETTLED (user 2026-11-07): (a), as recommended.** (a) shares the
  handle, as a Chan member; (b) refused. **Recommend (a).**
- **DEC-68-16: the #29 ordering.** **SETTLED (user 2026-11-07): (a), as recommended.** (a) L1 is a parallel track; only its
  node-access seam (f) precedes R1, and it gates the write verdicts, not S1;
  (b) all of L1 before R1. **Recommend (a):** the read-mostly forms do not
  wait on a layout study, and R1 writes against the seam so L1's later
  items do not redo it.
- **DEC-68-17: the contention fallback.** **SETTLED (user 2026-11-07): (a), as recommended.** (a) a commit gate the starved
  client holds while it runs its own attempt (§7.1); nothing parks, so the
  block may stand in generator, dunder and defer bodies; unmeasured, so
  S3 owes the fairness row; (b) a writer task the client parks on (the
  measured H); the block is then a resume point: the waits walker counts
  it, cancel_plan gains an arm, generator/dunder/defer contexts refuse it,
  and the writer and the parked client need termination wiring.
  **Recommend (a).**
- **DEC-68-18: read-set coverage (§4.1).** **SETTLED (user 2026-11-07): (b), as recommended.** Absent-key reads are always
  recorded and validated (settled, not optional: without them a
  check-then-insert
  block commits over a concurrent insert). `len(d)` inside a block: (a)
  validated against the root's count, so any concurrent insert or delete
  re-runs the block; (b) refused in v1. **Recommend (b)** until a row
  measures (a). In-block iteration is decided at S4 (validate the range or
  refuse), with its own spike row. `shared List`'s `append` / `pop` read the
  count too and are decided with `len` at S5.
- **DEC-68-19: removal from a `shared Dict`. SETTLED (user 2026-11-07): a
  `del d[k]` statement**, filed as gitea #1022 and landing on `Dict` FIRST
  (both backends, every block context: it is a new statement kind, CLAUDE.md
  "Adding a Language Construct"), so `shared Dict` takes the same statement
  and the two surfaces stay one. A missing key faults as `d[k]` does.
  `Dict` has no removal today (no `del`, no `pop`); `Set` keeps its
  `remove`. The alternatives were `d.remove(k)` (velo's `Set` spelling; R3
  borrows no dict name for it) and `d.pop(k)` (Python's value-returning
  form, a later widening on both).

- **DEC-68-20: the path width of a keyed trie. CLOSED (user 2026-11-08):
  DEC-68-14 (64-bit path + buckets) stands.** Inline entries (#29 FOLD 1)
  took 1M keyed str keys from 74 to 35 B/key (peak RSS; a hit 222 -> 156 ns,
  replace 497 -> 383 ns; the idle spike's keyed rows), which removes the
  reason for a shorter path; the breakpoint table stays on #1018. Those
  rows hash with the unseeded str hash; a `shared Dict`'s seeded str path
  already mixes it (splitmix64's finalizer) and builds a random-key trie.

- **DEC-68-21: a shared struct. SETTLED as recommended (2026-11-08, plan doc)** (user, 2026-11-08; after S3). A
  struct of N fields as a trie keyed by field index: at W=6 up to 64 fields
  fit one node (the bitmap full, the node just the field words). A read is a
  consistent snapshot of every field; a write copies the node and CASes the
  root (§7.1's path, §7.4's reclaim); a multi-field update is an S3 attempt
  (`with s.transaction():`), so structs get transactions with no new
  machinery. The trie saves no memory on a dense struct: the point is ONE
  mechanism for publish, reclaim and commit. A hot single-field counter
  pays a node copy where a per-field atomic would not (which gives up the
  consistent view). **Recommend:** a single-node trie layout, landed after S3
  so transactions cover it from the first slice; per-field atomics are not
  offered first.
- **DEC-68-22: shared collections inside a shared collection. SETTLED: both forms, by reference first (2026-11-08, plan doc)** (user,
  2026-11-08; after S3). (a) BY REFERENCE: the outer trie holds a refcounted
  handle to an inner trie with its own root (S2b's value ops already give the
  lifetime: retain on store, release after a grace period); writers to
  different inners never contend, but an outer snapshot is not a snapshot of
  the inners, and a transaction over both needs a multi-root commit. (b)
  STRUCTURAL: one tree, path = outer key then inner key, one root: any change
  commits by one CAS and every snapshot is consistent, but every writer
  contends on that root (the write collapse of the 2026-11-08 idle S0 run is
  root-CAS contention). Most of (b) is a composite key, a hashed
  `@derive[eq, hash]` struct key at S2c (one root; no key order; a `Tuple`
  key is refused today). The language rule changes either way: a container
  value is refused because a read would copy it (§5.2); a shared handle is a
  reference, not a copy, valid until the reader's next quiescent state, kept
  longer by a retain. **Recommend (a)**, with composite keys as the atomic
  form; (b) a later study after #29's write path and S3's batching. Whether
  one transaction may span several tries is S3's open question.
- **DEC-68-23: the unit of atomicity is the declared shared object. SETTLED: a block refuses a second root (2026-11-08, plan doc)**
  (user, 2026-11-08: record it; after DEC-68-21). Two tries have two roots,
  so no single CAS commits both. Collections that must commit together are
  declared together: a shared struct (DEC-68-21) whose collection fields are
  STRUCTURAL (DEC-68-22 (b), limited to declared fields): its trie is keyed
  by field index, then by the field's own key, under one root, so
  `with s.transaction():` over several fields commits by one CAS and every
  read is one consistent snapshot. Static: the type says which collections
  share a root, so the checker proves a block touches only that root (the
  TXN-PURE rule, widened) and refuses a second one; a runtime group object
  (`shared Dict(group=g)`) cannot be checked and is not offered. The cost is
  visible: a struct's fields contend on one CAS; independent writers are
  separate shared objects. A field typed as a shared handle stays BY
  REFERENCE (own root, no joint atomicity), so both DEC-68-22 forms exist,
  chosen by the declaration. Multi-root commits (gates + two CASes: no
  snapshot for readers; MCAS: a descriptor check on every reader's root
  load) are not planned. OPEN, for the user: the spelling (a `shared
  struct` modifier, a decorator, ...; vetted against docs/lang/naming.md;
  not "domain", which is `with Domain()`); whether a field view
  (`s.accounts`: the struct handle plus a field index) may be passed to a
  task (recommend yes, it retains the struct) or stored in another shared
  object (recommend refused at first).
- **DEC-68-24: `shared` is a type qualifier. SETTLED (user 2026-11-08);
  N1 built it for Dict and Set.** `shared Dict[K, V]`, `shared Address`:
  replaces SharedDict / SharedSet before 0.1.3; unqualified inside a
  shared value = structural, `shared` = by reference. Details: the plan doc.
- **DEC-68-25: commutative merge. SETTLED (2026-11-08, plan doc).** An int
  `+= -= |= &=` the block never reads is a delta applied at commit.
- **DEC-68-26: ordered composite keys. SETTLED (plan doc).** Int-like
  `Tuple` keys on the path in order; range reads validate their range.
- **DEC-68-27: methods in a block. SETTLED, later (plan doc).**
- **DEC-68-28: read hot counters. SETTLED for v1: the gate (plan doc).**
- **DEC-68-31: `shared List` in a transaction block. SETTLED (user
  2026-11-13): option 2.** In a block, `append` is a deferred commutative
  op that reads nothing and takes consecutive indices at the commit.
  `pop` / `len` stay refused there. Text: the transactions chapter, §4.2
  rule 7.
- **DEC-68-29: one qualifier, a protocol per type. SETTLED (user
  2026-11-08).** Trie for collections and structs; an immutable refcounted
  buffer for `shared Tensor` / `Array` (#395); an atomic cell for scalars.
