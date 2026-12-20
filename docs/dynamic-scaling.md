<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Dynamic scaling: fixed-size caps and how to lift them

An audit of the **fixed-size arrays and hard caps in the core runtime** — the
ones that keep Velo a toy rather than a server runtime — with a concrete plan
per item. This is a roadmap, not a commitment; nothing here is implemented yet.

The single most useful lens is **ownership**, because it decides the difficulty:

- **Single-owner** (only the owning scheduler's thread ever touches it) → a
  fixed array becomes a `realloc`-grown array with **no locking**. Easy, safe.
- **Cross-thread / lock-free** (read or written from other threads) → growing it
  means a concurrent data structure (segmented table, RCU/QSBR publication).
  Hard; the real design work.
- **Backpressure-bounded** (the bound is a *feature* — a full queue applies
  backpressure) → "make it dynamic" is the wrong frame; the question is the
  *policy* (grow, block, drop, or signal), and the size should be configurable.
- **Design-fixed** (the constant reflects a design dimension, not load) → leave.

## Already dynamic (no action — for the record)

The collections people reach for are already growable, and recent work removed
two caps:

- **`hashmap`** (`lib/hashmap.c`) — incremental two-table rehash; grows under
  load.
- **`ptrie`** (`lib/ptrie.c`) — path-compressed HAMT; grows, COW + QSBR.
- **JSON nesting** — `VELO_CONFIG_JSON_MAX_DEPTH` is now the *initial* size, not
  a cap (P2 growable task stacks); nesting is capped at
  `VELO_CONFIG_JSON_DEPTH_LIMIT` (docs/dos-census.md row F7).
- **Task stack buffers** — grow from the task arena (P1b).

## The caps that still bound the runtime

| # | Cap (value) | What it limits | Ownership | Difficulty |
|---|---|---|--:|--:|
| 1 | `io_waiters[64]` (per sched) | concurrent fd-blocked tasks / core | single-owner | ✅ **done** |
| 2 | `timers[64]` (per sched) | concurrent timers/sleeps / core | single-owner | ✅ **done** |
| 3 | `future_waiters[64]` (per sched) | concurrent future awaiters / core | single-owner | ✅ **done** |
| 4 | `g_modules[32]` + plugin tables | loaded modules/plugins | startup, single-thread | ✅ **done** |
| 5 | `g_velo_task_registry[65536]` | total live tasks (+512 KB always-on) | **cross-thread reads** | **high** |
| 6 | `mailbox[1024]` (per task) | queued msgs / task | single-owner drain | low (but policy) |
| 7 | `inbound bus slots[64]` (SPSC) | in-flight cross-core msgs / pair | **lock-free SPSC** | high (but policy) |
| 8 | `payload[128]` (per envelope) | message size | design / bus slot | medium |
| 9 | `g_velo_schedulers[64]`, `inbound_buses[64]`, qsbr `participants[64]` | CPU cores; **N×N** buses | cross-thread | → **`scheduler-scale.md`** |
| 10 | regex `MAX_INSTR 512` / `MAX_GROUPS 16` | pattern complexity (lib) | single-owner | ✅ **done** (MAX_GROUPS left) |
| 11 | nursery `children[64]`, supervisor `specs`/`children[16]` | concurrent children / supervised slots | single-owner | ✅ **done** (nursery; the C supervisor deleted) |
| — | `PRIORITY_BANDS 3`, `MAX_TASK_STACKS 4` | design dimensions | — | leave |

## Plans

### 1–3. Per-scheduler waiter/timer registries — ✅ DONE

> **Done.** Each fixed array became `T *arr; int count, cap;`, grown ×2 (lazy:
> NULL until first use; `VELO_CONFIG_MAX_*` is now the *initial* size, so loads
> ≤ the old cap never realloc) with **no locking** (single-owner). The
> `*_FULL` errors are now the OOM path; cancel/compaction already addressed by
> index; the `*_fini` finalizers `free` the array. The IO poll set is a per-poll
> `malloc(n+1)` (idle path, not hot). The old "full registry is rejected" tests
> became "grows past the initial capacity". 72 tests, valgrind clean, MinGW
> clean. Below is the original plan, for reference.

`io_waiters`, `timers`, and `future_waiters` are embedded fixed arrays in
`velo_scheduler_t`, each capped at 64, and each is **single-owner** (the comments
say so: only the scheduler's own thread touches them). 64 concurrent
fd-waiters / timers / awaiters *per core* is the most blatant toy limit for any
server workload, and it's also the **lowest-risk** fix.

**Plan:** replace `T arr[N]` + `int count` with `T *arr; uint32_t count, cap;`
and a `grow()` that `realloc`s (e.g. ×2) when `count == cap`. No locking (single
owner). Init allocates a small starting cap; `*_fini` frees it.

Watch-outs:
- The cancel/compaction paths must address entries **by index**, never by a
  cached pointer held across a `grow()` (a realloc can move the array). The
  timer min-heap and the io/future compaction already work by index/scan, so
  this is mostly mechanical.
- The error code on a *failed* grow (OOM) replaces today's
  `VELO_ERROR_*_FULL` — keep that as the OOM path.
- The termination-cleanup invariant is unchanged (still wired into
  `velo_task_apply_signal` + the `*_fini` finalizers); only the backing store
  changes.

Effort: small, one registry at a time, each independently testable (the
existing `test_timer` / `test_future` "full" tests become "grows past the old
cap" tests, mirroring `test_task_stacks`).

### 4. Module / plugin registry — ✅ DONE

> **Done.** `g_modules`, `g_plugin_handles`, and the plugin-scan `names` list are
> each a `realloc`-grown array (×2, `VELO_CONFIG_MAX_MODULES` as the *initial*
> size, lazy: NULL until first use), grown via a `*_reserve()` helper that
> returns false on OOM. Registration is startup / single-threaded, so no locking.
> The registry and handle table grow **in lockstep** — `velo_module_load_file`
> reserves a handle slot *before* `velo_module_register` accepts the manifest, so
> a registered plugin always has a handle slot. `velo_module_reset` /
> `velo_module_unload_all` free their arrays and reset count+cap. The silent
> 32-entry truncation is gone; the only limit now is memory. Below is the
> original plan, for reference.

`g_modules[32]`, `g_plugin_handles[32]`, `names[32][NAME_MAX]` are populated at
**startup** (static registration + plugin scan), effectively single-threaded
before the engine runs. **Plan:** one growable array of module records (manifest
+ handle + name together, instead of three parallel fixed arrays). Trivial;
low priority (32 is rarely hit) but removes a silent truncation.

### 5. Global task registry — *the headline cap*

`g_velo_task_registry[VELO_CONFIG_MAX_TASKS = 65536]` is a flat `velo_task_header_t*`
array indexed by task id. Two problems: a hard **65536 live-task ceiling**, and
a **512 KB always-resident** footprint regardless of task count. It is read
**cross-thread, lock-free** on the hot send path (`velo_task_send` →
`g_velo_task_registry[target_id]`), which is what makes it hard.

**Plan — segmented (radix) table:** a small top array of chunk pointers; each
chunk holds, say, 1024 slots, allocated on demand. `id → [id >> 10][id & 1023]`.
Reads stay lock-free: chunk pointers are published with a release store and read
with acquire (a never-shrinking, process-lifetime table needs no reclamation;
if chunks are freed, retire them through the existing QSBR domain). Writes
(register/unregister) allocate a chunk under a small lock on first touch of a
range. This lifts the ceiling (grow the top array) **and** makes the footprint
proportional to live tasks.

Coupled work: the **id allocator** (today an O(n) scan for a free slot) should
become a concurrent free-list or an atomic high-water counter with a reclaim
free-list, so registration stays cheap as the table grows. The task id already
reserves 47 bits for the index, so the id space itself is not the limit — only
the registry is.

Alternative considered: a concurrent `id → task` hash map. Rejected — the lib
hashmap is single-writer/incremental (not built for cross-thread registry
traffic), and dense sequential ids make a radix table both simpler and faster.

Effort: large; the one item here that is a genuine concurrency project.

### 6 & 7. Mailbox and inbound bus — *bound is a feature; pick a policy*

> **Partial: capacity is now configurable.** The per-task mailbox ring capacity
> is a startup knob — `--mbox-capacity` (default `VELO_CONFIG_MBOX_CAPACITY`,
> power-of-two-validated) → `velo_task_mailbox_set_capacity`, read by
> `velo_task_mailbox_init` (the storage array is malloc'd, so this is a clean
> runtime size). The **bus** and **payload** stay compile-time: the SPSC bus
> slots are inline in the cache-aligned `velo_zero_alloc_bus_t` (runtime sizing
> needs a flexible-array / linked-chunk restructure of the lock-free ring), and
> `VELO_CONFIG_PAYLOAD_MAX` is inline in the envelope *and* compile-time-coupled
> via `_Static_assert` (e.g. `ptrie_writer.h`) and `future.h`'s inline value
> cell — so it cannot become runtime without the large-payload out-of-line path
> (#8). What remains here is the **growth policy** (grow-with-ceiling +
> backpressure), not a sizing knob.

The per-task `mailbox[1024]` and the per-pair SPSC `bus[64]` are **bounded
queues on purpose**: a full queue is backpressure, not a bug. "Make them
dynamic" is the wrong default — unbounded queues turn load into unbounded memory
and hide the backpressure signal.

**Plan:**
- Make both capacities **configurable** (per task / per bus) rather than one
  compile-time constant, so a high-throughput task can be sized up.
- **Mailbox** (single-owner drain) *can* grow cheaply if a workload genuinely
  needs it — grow with a **ceiling**, and surface "would exceed ceiling" as
  explicit backpressure rather than silent unbounded growth.
- **Inbound bus** is a lock-free SPSC ring; resizing it in place is hard and
  not worth it. If a bigger window is needed, use a **larger fixed size** or a
  **linked-chunk SPSC** (chunks of slots chained, producer appends a chunk,
  consumer frees drained chunks) — but only once backpressure profiling shows
  64 slots is the bottleneck. Default: keep bounded, document it as the
  backpressure point.

This item is mostly a **policy decision**, not a data-structure change.

**Half of the policy has now landed — the WAITING half, not the sizing half**
(gitea #45 item 5). Until it did, "a full queue is backpressure" was only half
true: the queue applied backpressure, and the producer's only way to observe it
was to be dispatched, be refused, and yield — a **poll**, once per slice, for
as long as the consumer stayed behind. `velo_task_send_wait` makes it a park:
the producer leaves the ready bands and the dispatch loop re-queues it when a
slot actually frees. Nothing about the *sizes* changed, and neither capacity is
configurable yet; what changed is that being backpressured is no longer a busy
state. Three properties worth carrying into whatever the sizing work does:

- It is the **MAILBOX half only**. A cross-core route is declined a park and
  keeps the retry posture, so the bus is still exactly the "keep bounded,
  document it as the backpressure point" answer above. The obstacle is not
  effort: the lane's wake cell would be published by the producer core and
  consumed by the target core, and handing a REFCOUNTED cell across that
  boundary lock-free needs deferred reclamation (QSBR) that
  `velo_future_release` does not have — without it the consumer's fulfil races
  the producer's release. Named follow-up, not a guess (`docs/channel-lifetime.md`
  4c is where a routed cross-core send is designed, and it should absorb this).
- It cost **no new park registry**. The park is `velo_future_await`
  underneath, so the terminate-time cancel and the teardown finalizer that the
  termination-cleanup contract names (`task.h`) already cover it; the
  per-scheduler table holds only the shared wake cells.
- A program that never congests **pays one predicate call per slice** (its
  whole body is a count test) and never allocates the table — only a park
  allocates it — so the policy stays free for the workloads it is not for.

The language already had this end-to-end for channels (`Chan(cap=N)`,
`docs/channel-lifetime.md` 3b); this is the same contract for the raw engine
API, and `examples/double_buffer.velo` is what the pair looks like in a
program.

### 8. Message payload (128 B)

`payload[VELO_CONFIG_PAYLOAD_MAX = 128]` is inline in the bus slot, so it's
bounded by the slot. **Plan:** an out-of-line path for large messages — the
envelope carries a heap pointer + length (ownership transferred to the
consumer, freed on drain) when the payload exceeds the inline size; small
messages stay inline (zero-alloc). Medium effort; medium value (128 B is tight
for real messages).

### 9. Scheduler count / inter-core buses — ✅ ceiling raised to 4096, N×N table removed

> **Done (S1+S3, 2026-08-18).** The eager per-peer bus matrix is a
> cluster-sized LAZILY-minted table (S1) and
> `VELO_CONFIG_MAX_SCHEDULERS` is 4096 (S3) — see `docs/scheduler-scale.md`
> for the shipped record and measurements.

The original row, for history: `g_velo_schedulers[64]`, each scheduler's
`inbound_buses[64]`, and QSBR `participants[64]` capped the runtime at 64
cores — and the real cost was **N×N**: every scheduler held a bus slot for
every peer, so inter-core wiring was quadratic in cores. **The >64-core
target is now real** (~3072 schedulers, user-set 2026-08-17), and this
row's design graduated into its own epic document: see
**`docs/scheduler-scale.md`** (cluster-sized lazily-filled bus
table, bounded random stealing, the ceiling raise, the dedicated non-velo
scheduler split, and gitea #33's `@extern` runtime declarations).

### 10. Regex program / groups (lib) — ✅ DONE (MAX_GROUPS left)

> **Done.** The compiler's bytecode buffer (`MAX_INSTR`) and out-list hole pool
> grow on demand (`realloc`, ×2; `MAX_INSTR` is now the initial size). The
> growth needed one preparatory refactor: the out-list "holes" stored raw
> `int32_t*` pointers into the code array, which a `realloc` would dangle, so
> they now store an (instruction index, x/y selector) pair and resolve the
> pointer at patch time. The non-streaming buffer matcher (`MAX_THREADS`) sizes
> its work lists to the program — a stack fast-path for programs ≤ `MAX_INSTR`
> (zero allocation, the common case) and a heap allocation beyond — so the
> matcher cap is gone too. All single-owner, no locks. **`MAX_GROUPS` is left**:
> it is an inline fixed array in the public `velo_regex_task_t` /
> `velo_regex_match_t` ABI structs (same class as `payload[128]`), so bumping it
> is a recompile, not a `realloc`. The streaming coroutine's work lists were
> already caller-owned (`velo_regex_task_init`); callers should size them by the
> public `velo_regex_t::size`.

Original plan, for reference: `MAX_INSTR 512`, `MAX_GROUPS 16`, `MAX_THREADS`
cap pattern complexity. `realloc`-grow the bytecode program during compile and
the Pike-VM thread lists during match (both single-owner). Lib polish, not core.

### 11. Nursery / supervisor child caps (nursery ✅ DONE)

Not in the original audit, recorded here for completeness. **The nursery half is
DONE** (2026-08): `velo_nursery_t` no longer embeds its array — `children` is
grown on demand from `VELO_CONFIG_NURSERY_INITIAL_CHILD_CAP` (64) and doubles,
via `velo_nursery_reserve`, exactly the realloc-grow described below. It was not
merely a sizing win: the fixed cap CORRUPTED THE HEAP when exceeded, because the
spawn had no way to report its clean rejection (see `docs/release-0.1.0.md`).
The supervisor half is moot: the C `velo_supervisor_t` and its 16 embedded
slots were deleted; supervision is the velo `supervise` stdlib, whose
children live in growable lists (`docs/supervision.md`).

The nursery half was judged the same way — "low value, a design dimension" —
until spawning past its cap turned out to CORRUPT THE HEAP. The sizing was
indeed low value; what made it urgent was that the cap was reachable from
ordinary user code and unreported. Worth remembering when triaging the rest of
this list: "rarely hit" and "safe when hit" are different claims, and only the
second one justifies deferring.

## Status

**Parked (2026-06-30).** The high-value single-owner / no-lock wins are done
(items 1–4, 10, plus the mailbox-capacity knob from 6). What remains is either
**low-value** (the nursery/supervisor caps above; mailbox *growth policy* — its
capacity is already a runtime knob via `--mbox-capacity`) or **genuinely
lock-bearing / concurrency work** (5 task registry, 7 bus; 9 scheduler
scaling has since graduated into `docs/scheduler-scale.md`)
that should be scheduled deliberately, not knocked out opportunistically. Pick
this back up when a concrete workload needs one of the remaining caps lifted —
the task registry (5) is the headline next target when that day comes.

## Recommended order

1. ✅ **Per-scheduler registries (1–3)** — DONE. Biggest "toy → real" jump for
   the least risk (single-owner growable arrays).
2. ✅ **Module registry (4)** — DONE. Trivial cleanup (growable, lockstep
   registry+handle tables).
3. **Task registry (5)** — the headline ceiling; the one real concurrency
   project. Schedule deliberately.
4. **Large-payload path (8)** and **configurable mailbox/bus policy (6–7)** —
   medium, and partly policy decisions.
5. ✅ **Regex dynamic (10)** — DONE. Lib polish (growable bytecode + program-
   sized matcher lists; `MAX_GROUPS` left as a public-ABI design dimension).
6. **>64 cores / N×N buses (9)** — graduated into its own epic: see
   `docs/scheduler-scale.md` (the ~3072 target is now real).

The through-line: the per-scheduler single-owner caps are cheap dynamic wins;
the genuinely hard one is the cross-thread task registry; and the queue bounds
are a backpressure *policy* to choose, not a cap to blindly remove.
