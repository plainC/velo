<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Multi-core language runtime — design round (gitea #447)

## Current state (2026-10-13): DEC-447-1..8 RULED (all recommendations; 8 = (b), S2 in 0.1.1; the user then kept S3 in 0.1.1); P0 #449 B LANDED (46d297f1); S0, S1, S4, S1n, S2, S3 LANDED — the 0.1.1 scope is complete; NEXT = S5/S6 (0.1.2)

**S3 (cross-core `Chan[T]`) is on master** (2026-10-13; as built: §8.6).
The core ring (`include/velo/chan.h`) is a SPINLOCKED MPSC/MPMC ring: every
mutation under an `atomic_flag` (the `queue_lock` discipline), `len`/
`is_full`/`is_closed` acquire loads, a wake issued OUTSIDE the lock on a
reference taken under it (the refcounted-cell window channel-lifetime.md 4c
named is closed by the lock), the lost-wakeup corner closed inside
`velo_chan_recv_future` (never a PENDING future while a value is queued),
one fulfil per waiter future (the wake is CLAIMED under the lock), and a
bounded channel's full check a locked RESERVATION (`velo_chan_send_reserve`
+ the `_reserved` push/unreserve twins on both layers) so the cap holds
under senders on several cores. Receivers of one channel share one home
(DEC-447-5 (a)); senders are anywhere, and the SEND-side waiter is kept PER
HOME so a bounded channel's backpressure crosses cores too. The ONE predicate's rule changed in the
checker only: a `Chan` parameter crosses, and the body walk pins a RECEIVE
(`recv(ch)`, `for x in ch`) with the new row `body-chan-recv`; `arg-chan`/
`body-chan` are retired (kept, never stamped). Both backends needed NO
emitter change (they call the same core API); `chan_host` stays the Emit
façade. Admitted in the tree: the Domain fan-out's senders, httpbench's
one-shot `worker` and its `spawn serve_ready(...)`; still pinned: the
keep-alive `worker_ka` (its session loop receives). Measured (Debug, loaded
32-thread box): the Domain fan-out 1.00 → 1.95 → 3.73 → 7.03x at 1/2/4/8 on
the VM; the web row VM 7204 → 25733 req/s (3.57x), native 33237 → 71025
(2.14x); `cores_chan.velo` and `cores_chan_race.velo` identical on VM +
native at 1/2/4/8, TSan 0 reports (`tsan_cores`: chan at 4, the race and
the #207 askers at 8, VM + native), parity-asan clean at 8. #207's request
channels (landed meanwhile) ride the same ring: an `ask` reserves its slot
like a send, a `recv` on a request channel pins (§8.6 item 6).
DEC-447-S3-1..6 and the §8.5 residue dispositions in §8.6. Follow-up
gitea #490 (§8.6 item 7): a `Chan` parameter whose values carry an
`@extern` handle or a Socket/File pins (`arg-chan-handle`).

**S2 (parking children placed — the HTTP server's handlers) is on master**
(2026-10-13; as built: §8.5). The ONE predicate is widened to DEC-447-4 (b):
a user `spawn f(args)` of a resolved, non-generic task is REMOTE-SAFE when
every parameter type and the result type cross safely (words, `str`/`bytes`,
moved Socket/File, copied compounds whose parts cross in turn — a protocol
fans out to every satisfying struct) and the callee's REACHABLE body holds
no `Chan`-typed expression and reaches no Emit/coroutine extern — stamped on
the node by a new back pass of the recording check (`typecheck_place.c`),
read by both backends through `velo_lang_spawn_placement`, explained per
site by `--why-pinned` (14 rule ids). The stdlib server's `spawn
_handle_conn(c, h, …)` is the admitted shape; httpbench's clients stay
pinned (a `Chan` argument). Runtime work the widening needed: the
hold-and-drop future reference on BOTH backends (the native fence retired),
the cross-thread `report_to` reads/write gone from the cancel walk and
abandon (the record slot is the disown filter), and a cancel the bus REFUSED
is owed on the child's record and re-sent by the next drain (200 placed
children on one core — three lanes — all cancelled within the deadline).
Measured: VM+native server programs correct at 1/2/4 (checksummed bodies, a
contained fault, a drained stop), TSan 0 reports VM+native, parity-asan
clean at 4; the web sweep 1.0 → 1.26 → 1.45 → 1.48x at 1/2/4/8 on the VM
(client-bound: the clients were pinned until S3); native flat for the same
reason (its handler is ~1 µs). DEC-447-S2-1..5 in §8.5.

**S1n (the native twin) is on master** (2026-10-13; as built: §8.4). An
emitted binary boots through the same `velo_lang_cluster_boot` from
`VELO_CORES` (`velo_cg_run_task`, cg_engine.c; default 1 = the historical
engine; a refused boot is a stderr line + exit 1), and the spawn emitter asks
the same `velo_lang_spawn_placement`: a `parallel for` child is emitted as
`velo__nursery_spawn_on(…, velo_cg_place())` (cg_engine.h, the public
spelling of `velo_lang_cluster_place`), every other spawn as before. The
feared future-pool UAF does not arise: a native pfor child is a BARE spawn
that mints no future (the VM's mints one; the native one never did), so the
pool's single-core precondition still holds by construction — fenced by a
loud `cg_fail` on a placed bound spawn, documented in future_pool.h, for S2
to retire if it ever places a bound child (DEC-447-S1n-1). Found + fixed:
native unstaged `print` lines TORE across cores (S4's "both backends one
fwrite" was VM-only) — now held under `velo_lang_print_line_lock` in any
program that places a spawn (DEC-447-S1n-2). (Retired by gitea #547 S3: every native print line is now ONE `fwrite`, like the VM's; re-measured 0/50 torn at 4 cores without the lock.) Measured: parity identical at
1/2/4/8 (705894, burst 1498500), ASan + TSan clean, native 7.5x at 8 cores
on a heavy pfor. Pins: the `cores` group's `cores_native_*` rows,
`test_lang_placement`'s emitted-spawn count, `tsan_cores` native rows.

**S1 + S4 are on master** (2026-10-13; as built: §8.1). `velo --cores N
prog.velo` / `VELO_CORES=N` (default 1 = byte-identical: no group, no extra
scheduler, the historical engine's same calls — three harmless ordering
differences named in vm.c) boots N pairless schedulers in
ONE #449 B termination group + the extern tier above them
(`src/velo/core/lang_cluster.{h,c}`, `velo_extern_tier_boot_above`); core 0
driven by the caller, its `velo_engine_run` returning at the group's
detection = the program's end. ONE classification predicate
`velo_lang_spawn_placement` (`include/velo/lang/placement.h`): `pfor_spawn`
REMOTE-SAFE, all else PINNED; on the VM baked into the SPAWN operand
(`VELO_SPAWN_REMOTE_BIT`) and read at `velo__nursery_spawn_on(…,
velo_lang_cluster_place())` — round-robin from the spawner's core, per-thread
cursor; `--why-pinned` prints the verdict per site; `--debug`/`--dap` force 1.
S4 = the one-atomic-write-per-line rule documented + pinned (the VM's one
`fwrite`; natively a line lock since S1n). Measured 7x at 8 cores on the sweep's pfor shape, checksum
identical, TSan clean. Pins: `test_lang_cluster`, `test_lang_placement`, the
`cores` system group, `why_pinned_traces_each_spawn`, **`tsan_cores`** (the
first TSan rung that RUNS rows). DEC-447-S1-1..5 in §8.1.

**S0 (completion credit) is on master** (§8.2): a child's ending is an atomic
per-nursery credit, never a bus envelope; the wake is a hint
(`velo_scheduler_wake`, THE one named wake); placement entry
`velo__nursery_spawn_on`; pin `test_nursery_cross_core`. DEC-447-S0-1..3.

**The problem / census / measurements** are §1-§3 (read at `cd2663c2`): both
lang boots were one-core, stealing is INIT-only, the completion report was
lossy (S0 closes it), `Chan[T]` is a non-atomic ring (S3), the native
future-pool recycle assumes one core (holds — §8.4). Forced N-scheduler boot:
pfor 7.0x at 8 cores; Domain fan-out over a `Chan[int]` races, WRONG totals.

**Target model (§4):** opt-in `--cores N` (default 1); children PLACED at
spawn by a compile-time classification, never migrated. **Ladder (§5):** S1 VM
`--cores` + pfor placement (LANDED) → S1n native (LANDED) → S2 HTTP handlers
(LANDED) → S3 cross-core `Chan` (LANDED) → S4 (LANDED with S1) → S5 → S6
(both 0.1.2). **Next slice reads:** §5's S5/S6 rows, §8.6's residue (the
receiver-pin relaxation, the all-refused cancel corner), `include/velo/
chan.h` "Cross-core", `include/velo/lang/placement.h`.

---

Status: S0 LANDED (header above); §1-§7 below are the design round as written.
Every mechanism claim was read at master `cd2663c2`;
every number in §3 was MEASURED there on the 32-thread desktop (Release and
SanitizeThread builds of a throwaway `tools/scratch_copy.sh` copy, runs caged
through `systemd-run --scope -p MemoryMax=8G`, copy deleted). The census was
split across four read-only sweeps (boot/core, VM, native, server/IO/tests)
and spot-checked. Nothing here is implemented.

## 1. The problem, and what the engine already offers

`cores_sweep.sh` (commit 95119956, #336 pass 2) runs `velo --quiet --cores N
prog.velo` for a CPU-bound `parallel for`, a 500-child Domain fan-out over a
`Chan[int]`, and `apps-velo/httpbench.velo --self` against the stdlib server,
and prints speedups of ~1.00x at every N. The script's own header records the
cause and this doc is the design round it asks for.

What the C runtime already has (the template is the `@extern runtime="complex"`
dispatch, `extern_ffi.c:1402-1574`, which posts a job task to a dedicated
scheduler with `velo_scheduler_queue_task(g_velo_schedulers[id], job)` and parks
the caller on a future the tier thread fulfils):

- cross-thread `velo_scheduler_queue_task` (lock-safe for a task whose links
  are NULL, `scheduler.c:564-680`); the home is stamped on first placement and
  immutable once the task has run (`scheduler.c:573-594`);
- atomic refcounts (`ref.h`), a CAS registry with generations
  (`task_pipeline.c:427-525`), QSBR-deferred header frees;
- the cross-core bus: lazily-minted SPSC lanes of `VELO_CONFIG_BUS_CAPACITY`
  = 64 envelopes × `VELO_CONFIG_PAYLOAD_MAX` = 128 B (`config.h:442,452`),
  home-thread mailbox delivery, in-flight forwarding after a steal,
  backpressure as a `false` return (`task_pipeline.c:679-813`);
- cross-core TERMINATE (`velo_task_signal`, `task_pipeline.c:1143-1197`),
  applied on the home thread with the park registrations cancelled;
- futures with a producer on ANY scheduler and awaiters on ONE home
  (`future.h:36-40`), seq_cst resolve, per-tick registry poll;
- per-scheduler IO poll + wakeup self-pipe (`io.c`, `docs/io-multiplexing.md`),
  per-scheduler timers, per-task arenas and pools;
- INIT-only work stealing with bounded probing and steal domains
  (`engine.c:284-342, 805-855`), the dedicated extern tier beside a lang boot
  (`extern_tier.c`).

## 2. Census — why a `.velo` program runs on one scheduler (file:line)

### 2.1 The boot paths

| Site | Fact |
|---|---|
| `include/velo/cli_options.spec:51-53` | `--cores` (default **4**, help text "worker schedulers") feeds `cli.num_cores`; read only on the shell/server/bare-cluster paths (`main.c:694-722, 2701-2711`). |
| `src/velo/main.c:1274-1394` `run_lang_file` | threads ONLY `--extern-schedulers`/`VELO_EXTERN_SCHEDULERS` (`:1286-1298`) into `velo_lang_run_vm`; never `num_cores`. `run_dap` (`:1413`) the same. |
| `src/velo/lang/vm.c:5784-5875` `velo_lang_vm_run` | one `velo_scheduler_create()`, the extern tier beside it, NO sync pair tier-less (`:5798-5806`), `velo_engine_create(sched, 1, 0)` at `:5855` with "AND THE PAIRLESS BOOT ABOVE DEPENDS ON THIS 1 … a silent LOST WAKEUP", `velo_engine_run` on the CALLING thread (`:5875`). The debug controller is queued first to keep the pairless engine alive across a stop (`:5866-5873`). |
| `src/velo/lang/cg_engine.c:17-87` `velo_cg_run_task` | the native twin, byte-for-byte the same shape (`:61` the 1, `:67-69` steal domain 1 with a tier); the only knob is `VELO_EXTERN_SCHEDULERS`. The emitted `main()` (`tests/system/codegen_driver.c:71-133`) queues the root task READY (`:122`) and parses no option. |
| `src/velo/main.c:137-316` `run_cluster_impl` | the shape a lang boot must grow into: create+attach N, unbind, `velo_scheduler_set_cluster_size(total)` on each (written-once, before threads), engines with routing = total and steal domain = `num_cores` (0 on dedicated), `velo_extern_pool_init(num_cores, num_extern)`, a sync pair on the DEDICATED schedulers only, one OS thread per scheduler, staged join. |
| `src/velo/core/extern_tier.c:185-282` | the tier seam assumes host = ONE core at id 0 and tier ids at `1..count`; a multi-core lang boot must lay out `[0,N)` cores + `[N,N+count)` tier and prime the pool with `(N, count)`. |

### 2.2 Placement and stealing — the structural blocker

- `src/velo/core/nursery.c:413` `velo__nursery_spawn` queues the child on
  `velo_scheduler_self()`; `:452` stamps the child's home from
  `tl_velo_this_thread_scheduler_id`; `:470` `child->sched_state = READY`
  ("the entry dispatcher rejects INIT"); `:472` `velo_scheduler_queue_task`.
- `src/velo/core/engine.c:826-839` `velo_scheduler_steal` takes only a band
  tail that is still `INIT` ("once a task leaves INIT its task_id home bits
  are stable"), never the victim's last task, lowest band first, one task per
  `queue_lock` acquisition (#448).
- Both backends spawn through it: VM `vm_ops_async.inc:531`, native
  `codegen_async.c:4029-4030`. **So every language child — a Domain child, a
  `parallel for` slot, an HTTP handler — is pinned to its spawner's scheduler
  and is never stealable.** `docs/structured-concurrency.md:182-184, 262-276`
  says so ("children stay on the parent's scheduler … the cross-core
  completion path is not exercised").
- `src/velo/core/task_pipeline.c:144-160` `g_task_registry_refs`: "NO ATOMICS
  … MIGRATION is INIT-GATED … If the steal gate ever loosens, this array
  needs atomics". The same INIT gate is what makes every owner-thread contract
  below hold (fault slots, io/timer registries, mailboxes, nurseries).

Consequence for the design: **placement at spawn, never migration after
start.** A child is handed to another scheduler before its first dispatch
(`queue_task` from the spawner's thread onto `g_velo_schedulers[k]`, home stamped
to k), and from then on it is as pinned as today. Nothing in §2.5-2.7 has to
become thread-safe for that; only what the child SHARES with its parent does.

### 2.3 Engine liveness and termination — gitea #449 (ruled, in flight)

- `engine.c` `velo_engine_tick`: the backoff ladder; its PAIRLESS exit arm
  returns `VELO_ENGINE_IDLE` and the thread ENDS (`velo_engine_run`'s tick
  loop breaks); `mbox_parked` tasks do not count; nothing restarts an exited
  engine. The S6a keep-alive (the pairless arm's extern-jobs-pending poll)
  exists only for in-flight extern jobs. `velo_task_send` broadcasts the
  work cond only for PAIRED targets (`task_pipeline.c:802-806`);
  `queue_task` onto an unpaired target does not even write its wakeup pipe
  (`scheduler.c:665-679`); a remote
  `velo_task_signal` never broadcasts the cond (`task_pipeline.c:1195`).
- This is the documented scheduler-scale Q3 contract ("lifetime split, not
  full termination detection", `docs/scheduler-scale.md:287-292`) that
  `run_cluster_impl` step 5 relies on for its drain-join. The #449
  investigation measured a 2-core unpaired ping-pong losing work in 33/50
  trials. A `.velo` program is not reachable by it TODAY only because it runs
  on one core.
- **User ruling (2026-10-12): #449 option B** — cluster-wide termination
  detection: a cheap per-scheduler wake for unpaired schedulers (not the
  shared cond; the pair costs 10-50% on enqueue per #336 pass 2) plus
  Mattern-style sent/received counters with a two-pass all-idle check;
  deadlock policy = all-parked-and-quiescent → exit with a diagnostic. It is
  being implemented as an engine primitive in its own lane (design into
  `docs/scheduler-scale.md`, Q3 amended). **This doc treats it as a
  prerequisite and does not re-plan it** (§5 "P0").
- **Landed as 46d297f1** (termination group, `velo_termination_notify`);
  S0 routes its wake through the one helper `velo_scheduler_wake`, which
  calls the notify — (b) below is done by S0 (DEC-447-S0-2).
- What #447 needs from it (so the two line up): (a) a sending-side hook that
  marks a target "not quiescent" for producers the counters cannot see
  (#450 option C, filed for 0.1.2) — S0's credit counter (§5) is exactly such
  a producer; (b) the remote-signal path must take the same per-scheduler
  wake (today it only writes the pipe), because `d.cancel()` and a Domain
  deadline reach remote children through it; (c) the deadlocked-await
  clean-exit behaviour the suite relies on (a task parked forever on a future
  nobody fulfils → the engine exits, the run reports the zero result) must
  survive as the "all-parked-and-quiescent → exit with a diagnostic" arm, and
  the diagnostic must not change stdout (several `vm.velo`/`codegen.velo`
  rows pin that exit).

### 2.4 The cross-core transport's limits — MEASURED to lose the join

- A child's completion is `velo_task_notify_owner` (`task_pipeline.c:1200`)
  → one payload-less `velo_task_send` → "Unregister regardless of send
  success … (A dropped report can only happen if the owner's mailbox is
  full, which the nursery's outstanding-<=-capacity rule precludes.)"
  (`:1262-1275`). True on the local path (mailbox 1024,
  `config.h:440`); FALSE cross-core: the lane holds 64 envelopes and a full
  lane returns `false` immediately (`:777-779`). The owner's drain
  (`dispatch_inbound`, `:1321-1506`) runs once per engine tick, i.e. once per
  slice of up to `quantum` (32) tasks on the owner's core.
- Measured (§3): 2000 `parallel for` children on 2 schedulers → 912 reports
  lost, join hangs; 3000 on 8 → 1186 lost. 800 children on 2 or 8 schedulers
  passed (the burst stayed under the drain rate). A silent hang that depends
  on timing is the worst shape; S0 closes it before anything is placed.
- The same cap applies to `velo_subtask_complete`/`_fail` payloads (128 B) —
  language results do not ride them (they ride futures), so only the
  report's EXISTENCE matters.

### 2.5 Primitives shared across the spawn boundary

| Primitive | Contract today | Multi-core consequence |
|---|---|---|
| `Chan[T]` — `include/velo/chan.h:20` "Single-core cooperative, so the buffer is a plain FIFO with no atomics"; `chan.c:20` `chan_push` grows/frees `buf`, bumps `count`, fulfils `recv_waiter`; `:94 velo_chan_send_raw`, `:100 velo_chan_try_recv_raw` plain RMW; the receiver REPLACES `recv_waiter` (`chan.h:55-58`). Minted in the minting task's pool (VM `vm_ops_chan.inc:22`, native `codegen_async.c:2862-2869`) and shared by bare pointer. | A sender on core B racing the receiver on core A is a data race (20 TSan reports, §3) and a silent wrong total. Multi-receiver fan-in is additionally bound by the future's single-home rule (`docs/channel-lifetime.md:150-167`). The only cross-core façade is `velo_chan_host` (Emit callbacks only). By-ref envelopes rely on the ring as the region publish edge (`cgchan.h:62-77`, `region.h:33-60`). |
| Futures — `future.h:36-40` producer anywhere, awaiters one home; `future.c:318-348` single-producer resolve (no CAS); remote wake broadcasts only if the home is paired (`future.c:300-317`). | Fine for the parent-awaits-child shape. The VM's AWAIT parks on the MAILBOX after `velo_future_is_ready` ("Single core + cooperative, so the fulfill can't race the park", `vm_ops_async.inc:556-563`); correctness then rests on the completion REPORT, which S0 makes reliable. `select` (`:607-714`) has the same shape. |
| Native future pool — `future_pool.h:64,103` "SINGLE-CORE precondition: the producer must have fully returned … `future_resolve` reads the cell's home_sched AFTER its state store, so a multi-core awaiter that frees the cell inside that window is a use-after-free"; the emitted recycle at `codegen_async.c:5280-5303` cites `velo_cg_run_task`'s 1. `future.h:125-136`: the emitted child BORROWS the pool's reference. | A UAF the moment a native child fulfils from another core. Fix = the child holds-and-drops its OWN reference (as the extern dispatch does, 2 refs at mint), and recycle waits for the refcount — S1n. |
| Nursery — `nursery.h:98` "Single-owner, no lock: only the owner's thread touches a nursery"; credit `nursery.c:690`; cancel = `velo_task_signal` per child id (`:611`). | Owner-thread only, which placement preserves (owners never move). First-fault-wins (`DEC-FP-5`) becomes arrival-order-dependent across cores (§4.6). |
| Timers, IO, send-waiters, scratch arena — per scheduler, single-owner (`timer.h:25`, `io.h:50-53`, `arena.md`). `velo__io_wait` registers on the RUNNING scheduler (`io.c:92-96`); an fd is not bound to a scheduler. | Fine under placement-not-migration: a handler placed on core k polls its moved socket on core k. `velo_task_apply_signal` cancels registrations on the HOME scheduler (`task_pipeline.c:1100-1134`) — correct only while home == the scheduler the task parked on, which placement keeps true. |
| QSBR — participant = scheduler id, offline around deep sleeps. | Unchanged. |

### 2.6 Memory ownership across the boundary

VM (`vm_ops_async.inc:283-531`): the child is a `lang_vm_child_t` with its OWN
`vm_state_t` (own pools, own `locals_arena`, `vm_state_init` `:288`).
Mutable compounds are deep-copied into the child's pools on the parent thread
before the spawn publishes (`lang_cow_value`, `:468`); Socket/File are MOVED
(`velo_lang_socket_pool_move`, `socket.c:72-103`); **shared by pointer: str,
range, func/closure handles, `Chan`, `Future`, and the pfor `Array`**
(`:466`, rationale "the parent is blocked on the Domain and outlives the
child" — a lifetime argument, not a concurrency one). Lang values carry no
refcounts (an `owner` pool pointer at offset 0, `object.h:28`); a pool is a
realloc-grown array of POINTERS (`string.h:58-62`), so growth does not move
the shared string. Scope rewinds already treat a spawn-shared str as an escape
(`docs/scoped-pools-design.md`, the `spawn-shares` decline). The VM's child
result is copied at the await through a future-owned holder (#228 S2a), never
into the parent's pools. Regions: "The VM adopts no regions at all"
(`region_pool.h:52`).

Native (`codegen_async.c:3227-3450, 2551-2970`): by-ref args are snapshotted
into a fresh region (`velo_region_create` → copy → `velo_region_detach`),
owned and destroyed by the child; a str arg is shared into the PARENT's arena
(`:3227`; `codegen_gate.c:8219-8226` "safe for pool regions that live to
terminate"); Socket/File moved; the sync-call hidden spawn BORROWS its
receiver (`codegen_cross.c:356-364`); the pfor buffer crosses by pointer
(`codegen_cross.c:732-760`). The task struct holds no pointer to the parent's
arena. `region.h:17-24` already names the multi-core hazard the design must
not reintroduce: "a child deep-copies its result into the owner's arena before
fulfilling — which writes a single-owner bump allocator from a (possibly
remote) producer thread: a data race the single-core engine merely hides".

Memory-ownership rule that falls out (§4.4): the queue lock at placement is
the release/acquire edge for everything copied or moved BEFORE the spawn; the
join (a completion report + the owner's drain) is the edge for the shared
output buffer; an immutable shared object (str bytes, a sealed region) may be
read from any core; anything MUTABLE shared by pointer (`Chan`, closures that
capture compounds) is either made thread-safe (S3) or PINS the child (S2).

### 2.7 Thread-local and process-global runtime state

- Native fault slots `cgrt.h:103 tl_velo_cg_fault_site`, `:155/:162` msg,
  `:472 tl_velo_cg_err` — per thread; correct because "a task is never
  preempted between its fault and its terminate" (`:80-90`) and a task never
  migrates after start. Placement keeps both; `cgrt.h:266-269` ("the native
  driver is single-scheduler") is a stale comment, not a dependency.
- `print_stream.c:33 tl_velo_lang_print_stream` — a host-installed stream is
  seen only on the installing thread (`print_stream.h:260-269`); DAP's framed
  stdout (`debug_dap.c:663`) would be corrupted by a child on another core.
- `pathlang.c:242 g_pathlang_cwd` — process global, no lock, justified by
  "one command line at a time (DEC-80-6)"; two placed tasks calling a cwd
  setter race. `pathlang.c:117-122, 514`, `native.c:282,296`,
  `debuglang.c:30-39`, `command_ctx.c:21`, `regex.c:1913`, `tz.c:663` —
  thread-local latches read in the same slice: fine under placement.
- Emitted process globals: the Emit host `codegen_stmt.c:14105-14115`
  (unsynchronised lazy init), lib-mode `velo__lib.velo__busy`
  (`:12252-12270`). OOM sentinels (`cgobj.h:213,531`, `cgarray.h:92`) are
  never written — fine. `cgobj.h:88-93 velo_cgalloc_die` is already
  multi-core aware.
- VM compile-time globals (`compiler.c:1371-1397`, `typecheck.c:1398`,
  `codegen.c`) — compile happens once before the run: not a runtime blocker.

### 2.8 `print`

`native.c:538-558` renders one value per `fwrite` with separate `sink_putc`
for each space and newline; emitted print issues one `fwrite`/`fprintf` per
fragment (`codegen.c:16046-16129`); no `flockfile`, no line buffer. stdio's
per-call lock keeps the buffer intact but lines interleave (3 of 40 corrupted
in §3). `docs/lang/ref-13-the-standard-library-str-the-stringificatio.md:397-398` PROMISES "`print`s from concurrent
tasks never interleave mid-line" — a documented contract S4 must keep.
*(S4 note, 2026-10-13: between this census and S1, gitea #439 made BOTH
backends stage the whole line — `velo_lang_render_line` + one `fwrite` on
the VM, `velo_lang_print_buf_flush`'s one `fwrite` natively — for its
write-nothing-on-fault rule; S4 therefore landed as the pin + the documented
reason, not a new mechanism. The stream-sink arm of `velo_lang_sink_write`
still exists and must not be handed to a print path.)*

### 2.9 Debugger, DAP, shell

`vmdebug.c:56-66,76-192` `g_dbg` is one process-global session, plain memory
because "every callback here runs on the debuggee's own thread"; breakpoints
PATCH shared bytecode in place (`:565-571`, `OP_BREAK`), one stop slot
(`:1009,1149`), `debuggee_sched` = one scheduler (`:116-124`), DAP `threads`
enumerates that one scheduler (`docs/dap-design.md:391`). `debug_shell.c:210`
"IT ASSUMES THE DEBUGGEE'S ENGINE IS SINGLE-CORE". The shell is the opposite:
already a cluster (`shell_server.c`, `run_cluster`), with the one-slot
report handshake (`velo_scheduler_request_report`, read by `ps` and `top` through the
`debug` module)
as the reusable cross-scheduler introspection pattern.

### 2.10 The stdlib HTTP(S) server

`src/velo/lang/stdlib/http.velo:2930 _serve_loop` is ONE accept task:
`with Domain(isolate=True) as d`, a non-blocking `len(stop) > 0` peek, a
timed `accept(listener, timeout=200 ms)`, then `spawn _handle_conn(c, h,
read_timeout, write_timeout) inside d` per connection (`:3079-3095`); the
socket is MOVED into the child, `h: Handler` is a protocol value (copied),
the two ints by value — **no `Chan`, no closure, no str crosses**, so a
handler is placeable by S2's rule. `_handle_conn` (`:2650`) keeps the
connection in one task (keep-alive, pipelining). The listener is borrowed
across the sync call (#284). `len(stop)` reads a channel count with no
barrier — the `stop` channel's sender is the user's task on core 0 and the
accept loop stays on core 0, so S2 leaves it local. TLS: no global `SSL_CTX`;
`SSL_new` on a shared ctx from any thread is allowed by OpenSSL 1.1+;
`tl_tls_*` latches are read before the next park (`tls.h:338-345` already
assumes a task "may be stolen"). `examples/classifier_serve.velo:97-101`
shares ONE `TlsContext` and one model across handlers; `close_context` while
a remote handler still uses it would be a UAF — structured join ordering
(the Domain) prevents it today and still would.

### 2.11 Tests and determinism

`tools/parity.sh` compares whole stdout + rc + the first fault line; never
passes `--cores`. `test_lang_codegen.c:1000-1089` compares native stdout to
the VM oracle byte for byte; `assert_fault_position*` pins fault sites. No
`.velo` row anywhere passes `--cores` (`run_tests.py` uses it only for shell/
boot/extern rows); `bench_lang_eval.c:1805-1812` rows 29/30 run
single-scheduler by construction. Cases that would become ORDER-SENSITIVE
under real parallelism (the full list is in the server/IO census; the
families): priority-band order (`native_priority_eight_bands_order`,
`lang_example_priority`), producer/consumer interleaves
(`native_recv_forwarder_*`, `lang_example_double_buffer`), owner-vs-children
defer order (`domain_*_defer_order`, the `defer_on_cancel_owner_*` family),
first-fault-wins and #407 blame (`fault_multi_child_first_wins`,
`sibling_fault_*`, `parity.sh`'s fault-line compare for two faulting
children), sleep-margined cancel/deadline rows, and every debug row.
`codegen.velo:26444-26458` records that #407 blame "was decided by scheduler
hops" — exactly the kind of fact that must stay pinned at `--cores 1`.

## 3. Measured: what breaks first under a forced multi-scheduler boot

Throwaway copy of `cd2663c2`, patched (not kept): `velo_lang_vm_run` boots
`VELO_PROBE_CORES`-1 extra schedulers on their own threads, sized bus tables,
ONE shared sync pair on every core (so wakes work and the probe does not hit
#449), routing/steal domain N; `velo__nursery_spawn` places children
round-robin over `g_velo_schedulers[0..N)` with the home stamped to the target;
the entry task's finish requests global shutdown. VM only. Programs: the
`cores_sweep.sh` shapes. Release build for timing, SanitizeThread for races.

| Probe | Result |
|---|---|
| `parallel for`, 400 slots × 3000 steps, N=4, TSan | **no TSan report**, checksum identical to N=1 (868378). |
| `parallel for`, 800 slots × 40000 steps, Release | **1.41 / 0.70 / 0.40 / 0.20 s at N = 1/2/4/8 (7.0x)**, checksum 798112 at every N. |
| `parallel for`, 2000 × 3000 (the sweep's shape), N=2 | HANG (>300 s); instrumented: **912 completion reports LOST** (`velo_task_send` false in `velo_task_notify_owner`). 3000 × 3000 at N=8: 1186 lost. 800 × 3000 at N=2 and N=8: 0 lost, 0.10 s. |
| Domain fan-out, 200 children, `Chan[int]`, N=4, TSan | 20 data races: `chan_push` (`chan.c:22,30,37,38,41`), `future_resolve` (`future.c:325,338`), a `free`; then a hang. |
| Domain fan-out, 160 children × 60000 steps, Release | N=1,2: 78702 (correct); **N=4: 78197; N=8: 78543 — silently WRONG**. 0.40 → 0.30 → 0.20 → 0.10 s. |
| 40 children each `print(name, seed, x, "end")`, N=4, TSan | no data race (shared str reads are clean); **3 of 40 lines corrupted mid-line** (`child child1 638 end`, `0 child830 end`). |

Reading: the `parallel for` shape — sync kernels, shared read-only inputs,
disjoint output, results through the join — is already multi-core-sound at
the runtime level on the VM; what breaks is the transport (lost reports) and
nothing else. The `Chan` shape is a genuine data race with a wrong answer.
`print` is a contract break, not a race. The VM's child placement cost nothing
new: every owner-thread contract held because nothing migrated after start.

## 4. The target model

### 4.1 Boot and topology

- `velo --cores N prog.velo` boots N ORDINARY schedulers `[0,N)` plus the
  extern tier `[N, N+count)`: a `velo_lang_cluster_boot` helper that factors
  `run_cluster_impl`'s steps 1-2b and 4 (create+attach, cluster size, engines
  with routing = total / steal domain = N, pool `(N, count)`, threads for
  cores `1..N-1`); core 0 is driven by the calling thread as today (the VM's
  `velo_lang_vm_run` keeps its result/diag/debugger plumbing). An emitted
  binary reads `VELO_CORES` (one env spelling beside `VELO_EXTERN_SCHEDULERS`,
  parsed in core) — the emitted `main()` has no velo CLI.
- Liveness/termination = **#449 B** (unpaired cores with the per-scheduler
  wake + counter-based all-idle detection). No shared cond on ordinary cores
  (#336: 10-50% enqueue cost). The run ends when every core is quiescent.
- `--cores` DEFAULT for a `.velo` program is **1** (DEC-447-1): byte-identical
  behaviour for every existing program, test and parity run. (`cli_options.spec`
  defaults to 4 for the cluster paths; the lang path reads it only when set.)

### 4.2 Placement, not migration

- A language task is placed ONCE, at spawn, by the spawner's thread, through
  `velo_scheduler_queue_task(g_velo_schedulers[k], child)` with the home stamped
  to k; it then runs its whole life on k. Nothing is stolen after it starts
  (the INIT gate stays), so every owner-thread contract in §2.5-2.7 is kept.
- The entry task and every Domain OWNER stay where they are (an owner's
  nursery, mailbox, futures pool and arena are owner-thread only).
- The checker classifies each `spawn` site (ONE predicate, both backends read
  it; a `--why-pinned` trace in the spirit of `--why-not-native`):
  - **S1 remote-safe:** a `pfor_spawn` child (DEC-79-14: no spawn/Domain/
    await/select/Chan/sleep/coop in the body; args are scalars, shared
    read-only arrays, the disjoint output).
  - **S2 remote-safe:** any child whose arguments contain no `Chan`, no
    func/closure handle and no `Future`, and whose body does not reach a
    channel or a cwd/emit/lib-mode global (a static reachability walk, as the
    escape predicate does). Sockets/Files (moved), str (immutable, parent
    outlives the child), copied compounds and scalars are fine.
  - **S3 remote-safe (as built, §8.6):** a `Chan` argument crosses (the ring
    is spinlocked); a body that RECEIVES from a channel pins
    (`body-chan-recv`, DEC-447-5 (a)) — sending, `len`, `close` and minting
    do not.
  - **pinned:** everything else.
- Placement policy v1: round-robin over the steal domain from the spawner's
  core (deterministic given the spawn order; cheap; no lock). Later: least-
  loaded by `ready_count` (relaxed atomics already exist), or queue the child
  INIT so the existing stealer balances it (#448 first).

### 4.3 Cross-scheduler channel / future / nursery semantics

- **Futures (await):** unchanged contract — producer anywhere, awaiter = the
  owner on its home. The native child takes its own reference on the result
  future (mint with 2 refs, child drops at terminate, as `extern_ffi.c` does);
  recycle/rewind then has no window (`future_pool.h:64,103` precondition
  retired). By-ref results ride regions, published through the future's
  seq_cst resolve (`region.h`'s contract, already written for this).
- **Nursery:** completion = S0's atomic credit (§5) + a best-effort wake;
  cancel/deadline = `velo_task_signal` TERMINATE on the child's home, applied
  there; `isolate=True` unchanged. The owner's drain is unchanged in shape.
- **Chan (S3):** the ring becomes a spinlocked MPSC/MPMC ring (the
  `queue_lock` discipline: `atomic_flag`, short critical sections); the wake
  stays the channel's future with ALL receivers on one home (the checker's
  placement rule pins every receiver of a channel to the channel's minting
  core, or the first receiver's, which keeps `future.h`'s single-home rule
  without touching the registry); senders may be anywhere. `len(chan)`
  becomes an acquire load. By-ref envelopes keep the region hand-off; the
  spinlock is now the publish edge.
- **select:** unchanged (owner-only, polls then parks on the mailbox).
- **sleep/IO:** per-scheduler registries on the child's home. A core blocked
  in `poll(-1)` does not steal (documented posture); with placement the
  accept loop's core still runs its share of handlers.

### 4.4 Memory ownership

Per-task pools/arena/regions exactly as today. Edges: (1) the spawner copies/
moves BEFORE `queue_task`; the target's `queue_lock` + the child's first
dispatch give release/acquire; (2) shared read-only inputs (str bytes, pfor
input arrays, sealed regions) are never written while a child lives — the
parent is parked on the Domain join for pfor; for S2 the escape predicate's
"spawn shares" decline already forbids a rewind under an open Domain; (3) the
shared OUTPUT buffer: disjoint slot writes, read by the parent only after the
join (the completion report + mailbox wake is the acquire — S0 makes the
report's existence reliable, the wake's ordering is the bus tail's release
store, `task_pipeline.c:795`). Memory notes: "spawn owns its call subtree;
extern-reach = UAF; str spawn-arg SHARES" all stand. The region hand-off
(scheduler-scale slice C) is NOT needed for S1/S2.

### 4.5 Faults and cancellation across schedulers

A placed child that faults returns `VELO_TASK_FAIL` on its own core; the
scheduler's terminal path credits the owner (S0 counter: `failed` is an
atomic latch + a count); the owner's drain sees it at its next wake and
cancels siblings through the signal path (`velo_task_signal` → bus → applied
on each sibling's home). The sync-call exception (#407 R1) is unchanged: the
implicit child is placed LOCALLY (it borrows the caller's receiver). Deadlines
are owner-local timers; `d.cancel()` likewise. Faults in isolated Domains are
logged per child — lines may interleave until S4.

### 4.6 Determinism

- Tests, parity, `assert_codegen`, the fault-position pins and the bench
  harness stay at `--cores 1` (the default): their FIFO/causal ordering and
  the #407 blame facts are unchanged.
- First-fault-wins among PLACED siblings is arrival-order dependent, i.e.
  nondeterministic at `--cores N`. The pins that care (one faulting child)
  stay deterministic; a program with two faulting parallel children gets
  "one of them" — document it as the contract (DEC-447-6).
- New multi-core rows are ORDER-INSENSITIVE by construction: checksum
  programs (`cores_sweep.sh`'s), a `sort`ed-output row, an httpbench row
  that checks `failed == 0`; plus a `tsan_build`-tier row that runs them
  under SanitizeThread at `--cores 4` (that build dir already exists).
- `print` mid-line atomicity (S4) is restored BEFORE any multi-core row that
  prints from children is added.

### 4.7 Both backends must agree

One classification in the checker (where `pfor_spawn` already lives), both
runtimes place identically from it; `cores_sweep.sh` sweeps BOTH (today it
sweeps the VM only, "native has no core count"); `tools/parity.sh` learns a
`VELO_CORES` passthrough (the env spelling both boots read) and compares the
checksum rows at N too. A shape the native runtime cannot place safely
(S1n's future-pool fix not landed) is a DECLINE to local placement, never a
divergence — the CG_DECLINE discipline, pointed at placement.

## 5. Slice ladder (sizes are for the reviewer cadence: ladder + velo-reviewer per slice)

| # | Slice | Depends on | Size (lines / days / model) |
|---|---|---|---|
| P0 | **#449 B** (in flight, other lane): per-scheduler wake for unpaired cores + counter-based termination; API needs from §2.3 (a)-(c). | — | not sized here |
| S0 | **LANDED (2026-10-13, see the Current state header). Completion credit that cannot be lost.** Replace the fire-and-forget DONE/FAIL report with an atomic per-nursery credit (`done`, `failed` counters + a generation-checked owner slot) written by the child's terminal path on ANY core, plus a best-effort wake of the owner's home (bus envelope if room, else the per-scheduler wake alone); `velo_nursery_drain` reads the counters (outstanding = spawned − done) and keeps the envelope path for the local case. A loud `VELO_WARNING` + Debug assert if a report ever cannot be delivered. Pin: the 3000-child pfor at N=8 under the probe boot (a ctest row once S1 exists; until then a `test_nursery.c` cross-core completion case — the one `structured-concurrency.md:275-276` says is missing). Lines up with #450 C: the credit counter IS a registered producer the termination detector must see. | P0 (for the wake) | ~250-350 / 1.5 d / Opus |
| S1 | **LANDED (2026-10-13, see the Current state header). VM `--cores N` + cluster boot + pfor placement.** `run_lang_file` passes `num_cores` (only when the flag was given; default 1); `velo_lang_cluster_boot` (factored from `run_cluster_impl`), tier ids re-laid, pool `(N, count)`; `velo__nursery_spawn_on(nursery, child, sched)` placement entry; the checker's `spawn_placement` classification with `pfor_spawn` = remote-safe; round-robin placement; `--why-pinned`. Tests: checksum rows at `--cores 1/2/4` (run_tests.py), the TSan row, `cores_sweep.sh` prints >1x for `pfor` (the deliverable), `cli_options.spec` help text fixed ("worker schedulers" → "schedulers"). Debug/DAP force 1 (DEC-447-7). | P0, S0 | ~450-650 / 2.5 d / Opus |
| S1n | **Native twin.** `cg_engine.c` boots N from `VELO_CORES`; the child holds its own future ref (`future_pool.h` precondition retired; `emit_await_future_recycle` keyed on the refcount); placement from the same classification; `parity.sh` `VELO_CORES` passthrough; `cores_sweep.sh` sweeps native too. | S1 | ~200-300 / 1-1.5 d / Sonnet (Opus review) |
| S2 | **LANDED (2026-10-13, see the Current state header; as built: §8.5). Parking children remote — the HTTP server.** Widen the classification to the §4.2 S2 rule (static reachability: no Chan/closure/Future args, no channel ops, no cwd/emit/lib globals in the callee's reach); the remote-signal wake (P0 (b)); `d.cancel()`/deadline across cores pinned (`test_pipeline.c`'s cross-core signal test extended to a placed Domain child); `classifier_serve` shape under TSan; an httpbench `--cores 4` row with `failed == 0` and req/s reported (never gated). Both backends. | S1, S1n, P0 | ~500-700 / 3 d / Opus |
| S3 | **LANDED (2026-10-13, see the Current state header; as built: §8.6). Cross-core `Chan[T]`.** Spinlocked ring, acquire `len`, receivers pinned to one home by placement, senders anywhere; by-ref envelopes keep the region hand-off; `chan_host` stays the FFI façade. Then the Domain fan-out row shows >1x. | S2 | ~400-500 / 3 d / Opus |
| S4 | **LANDED with S1 (see the header's S4 note).** **`print` line atomicity.** Render a line into a per-task buffer (the `print(file=)` path already does) and issue ONE `fwrite`; keep the README promise. Both backends. | — (cheap; do it with S1) | ~120-180 / 0.5 d / Sonnet |
| S5 | **Debugger/DAP under N cores.** Either force `--cores 1` under `--debug`/`--dap` (S1 does this) or an all-stop protocol over the report handshake. | S2 | 0.5 d (force) / 2-4 d (all-stop) |
| S6 | **Balancing.** INIT-queued placed children → stealable by the existing stealer; needs #448 (batch steal) and atomic `g_task_registry_refs` only if migration-before-start is widened; least-loaded placement by `ready_count`. | S2, #448 | 2-3 d / Opus |

Minimal end-to-end S1 that makes `cores_sweep.sh` show >1x for a real
workload: P0 + S0 + S1 (VM) → `pfor` row at `--cores 4` ≈ 3-4x on the desktop
(§3 measured 7.0x at 8 with the probe); S1n adds the same natively.

## 6. Decisions for the user (DEC-447-*)

- **DEC-447-1 — Default core count for a `.velo` program.** (a) stays 1;
  `--cores N` is opt-in for a lang run (the cluster paths keep 4); (b) honour
  the spec default 4 everywhere. **Recommend (a):** every test, parity run and
  determinism pin in §2.11 is unchanged by construction; a user who wants
  parallelism says so. Revisit when S3 lands and the TSan tier is green.
- **DEC-447-2 — Placement rather than migration.** (a) place at spawn, never
  steal a started language task (this doc); (b) make started tasks
  migratable (atomic registry refs, re-homing IO/timer/future registrations,
  thread-local fault slots per task). **Recommend (a):** (b) is a runtime
  rewrite for no gain the placement + S6 balancing does not give.
- **DEC-447-3 — Completion credit (S0) shape.** (a) atomic counters on the
  nursery written from any core + best-effort wake; (b) keep envelopes and
  make the terminal path YIELD-retry a full lane (the task stays alive until
  its report lands); (c) size lanes to the child cap. **Recommend (a):** (c)
  is impossible (the cap grows), (b) keeps dying tasks on ready queues and
  still needs the wake; (a) is the shape #450 C already wants.
- **DEC-447-4 — Which children may be placed in 0.1.1.** (a) `pfor_spawn`
  only (S1); (b) S1 + S2 (parking children with no Chan/closure args — the
  HTTP handlers); (c) everything, with `Chan` made cross-core first (S3).
  **Recommend (a) for 0.1.1, (b)+(c) in 0.1.2** (see DEC-447-8).
- **DEC-447-5 — Cross-core `Chan` receivers.** (a) all receivers of a channel
  share one home (placement pins them; senders anywhere) — keeps
  `future.h`'s single-home rule; (b) generalise the future registry to
  multi-home awaiters. **Recommend (a):** smaller, and the multi-receiver
  work-queue shape (`channel-lifetime.md`) is already same-scheduler by that
  rule.
- **DEC-447-6 — First-fault-wins among placed siblings.** (a) accept
  arrival-order nondeterminism at `--cores N` and document it; (b) latch the
  LOWEST spawn index's fault (deterministic, costs a per-child index compare
  in the credit). **Recommend (a)** for S1/S2 (one faulting pfor child is the
  pinned case); (b) is a cheap later upgrade if a user needs it.
- **DEC-447-7 — Debugger/DAP.** (a) `--debug`/`--dap` force `--cores 1`
  (refuse N > 1 with a message) until an all-stop protocol exists; (b) build
  all-stop now. **Recommend (a).**
- **DEC-447-8 — The 0.1.1 scope cut (due 2026-10-19).** (a) P0 + S0 + S1 +
  S1n + S4: `parallel for` scales on both backends under opt-in `--cores`,
  `cores_sweep.sh` shows >1x, the HTTP server stays single-core and the
  release notes say "multi-core engine; parallel for scales; multi-core
  server in 0.1.2"; (b) also S2 (the HTTP server) — ~3 more Opus days AFTER
  S1/S1n and #449 B land, with S3 still out, so the Domain fan-out row stays
  flat; (c) S2 on the VM only. **Recommend (a).** Honest sizing: (a) is ~5.5
  implementation days plus review cycles in a 7-day window with P0 landing in
  parallel — tight but real; (b) does not fit without skipping the per-slice
  review the invariants demand, and a half-landed S2 is a server that can
  race (§3's wrong totals are the shape of that failure); (c) breaks "both
  backends must agree" for the product's native binary. If the product claim
  must hold in 0.1.1, the honest wording is "multi-core engine, `parallel
  for` scales; the server's multi-core handlers follow in 0.1.2".

## 7. Open items and residue (not decisions)

- `cli_options.spec:52` help text "worker schedulers" → "schedulers"
  (terminology rule; S1).
- `print_stream.c` thread-local stream vs a placed child under
  `--emit-module`/DAP capture — S2 keeps those paths at `--cores 1`; a
  task-carried stream is the later fix.
- `g_pathlang_cwd` under placed tasks: the cwd setters stay owner-only
  (DEC-80-6 extended: a placed child may read, never set) until a lock is
  worth it.
- The emitted Emit host globals (`codegen_stmt.c:14105-14115`) and lib-mode
  `velo__busy`: S2's reachability walk pins any child that reaches them.
- `wake_all`'s one-live-pair-group precondition (`scheduler.c:1054-1105`)
  — the lang cluster has NO ordinary pair (P0), so the tier's pair stays the
  one group; re-check when P0 lands.
- Stale comments to retire with S1/S1n: `cgrt.h:266-269`, `vm.c:33-37`,
  `vm_ops_async.inc:561`, `vm_ops_chan.inc:177`, `channel-lifetime.md:315-317`,
  `lang/ref-13-the-standard-library-str-the-stringificatio.md:397` (after S4), `structured-concurrency.md` cross-core section.
  (S3 retired the "until S3" statements tree-wide: chan.h, chan_host.h,
  placement.h/.c, http.velo, README, cores_sweep.sh, tsan_cores.sh,
  channel-lifetime.md §1 and 4c.)
- Later: least-loaded placement, #448 batch steal, NUMA-aware topology, the
  region hand-off for >128 B by-ref results across the tier (scheduler-scale
  slice C).

## 8. As built, and the S1n hand-off

### 8.1 S1 + S4 as built (2026-10-13)

**S1 (VM `--cores N` + cluster boot + pfor placement) and S4 (`print` line
atomicity) are on master.** `velo --cores N prog.velo` (or `VELO_CORES=N`;
default 1, DEC-447-1 — byte-identical to before: no group, no extra
scheduler, the historical engine verbatim) boots N ordinary pairless
schedulers at ids [0,N) in ONE #449 B termination group plus the extern
tier above them at [N,N+tier) — `velo_lang_cluster_boot` in
`src/velo/core/lang_cluster.{h,c}`, factored from `run_cluster_impl`'s
ordinary half; `velo_extern_tier_boot_above(hosts, N, count)` generalises
the tier seam (pool `(N, count)`, every host's bus table sized to the whole
cluster); core 0 driven by the calling thread as before, cores 1..N-1 on
their own threads, and core 0's `velo_engine_run` returning at the group's
detection IS the program's end (a deadlock ends with the group's warning,
never a hang). `--debug`/`--dap` force 1 and say so (DEC-447-7). The CLI
seam is `velo_lang_cluster_set_cores` from `run_lang_file` only (the tier's
pattern; an embedded eval never boots a cluster) with a `num_cores_given`
was-set flag on `CliConfig` (the spec's default 4 stays the cluster paths').
**Classification:** ONE predicate, `velo_lang_spawn_placement`
(`include/velo/lang/placement.h`): a `pfor_spawn` child is REMOTE-SAFE,
everything else PINNED (`user-spawn`; DEC-447-4 (a)); the VM compiler bakes
it into the SPAWN operand (`VELO_SPAWN_REMOTE_BIT`, deliberately a third bit
beside the pfor crossing bit so S2's widening cannot drift) and the SPAWN arm
calls `velo__nursery_spawn_on(nursery, child, velo_lang_cluster_place())`;
`--why-pinned` prints the verdict per site. **Placement policy
(DEC-447-S1-2):** round-robin over [0,N) starting one past the spawner's core,
a per-thread cursor, no lock — deterministic given the spawn order. **S4:**
both backends already stage a print line and write it with ONE `fwrite`
(#439's staging); S4 made that the documented reason the README promise
holds under `--cores N` (native.c's comment, the README) and pinned it.
**Measured (Debug, loaded 32-thread box):** the sweep's pfor shape 2.10 →
1.10 → 0.60 → 0.30 s at 1/2/4/8 cores (7x), checksum identical; TSan clean
on every multi-core row. **Pins:** `test_lang_cluster` (integration: boot
4+tier, 400 children round-robin on the cores they were placed on, the run
ending by itself, single-core = the historical shape, a deadlock ends with
`abandoned == 1`, a populated id space refused); `test_lang_placement`
(`tests/lang_cases/placement.velo`); the `cores` system group (checksum at
default/1/2/4/8/`VELO_CORES`, the 3000-child burst at 8, 64 children
printing 50 long lines each at 4 with no torn line — 400 one-liners did NOT
tear under a byte-wise plant, the prints too short to overlap — the boot's
INFO line, `--debug` forcing);
`why_pinned_traces_each_spawn`; **`tsan_cores`** — the first TSan rung that
RUNS something (the same rows under build-tsan, any report fails;
`tsan_cores_tooling` is its teeth). **S1 decisions (conservative):**
DEC-447-S1-1 the spawner's own core takes its round-robin share (an owner
parked on its join leaves core 0 idle otherwise); DEC-447-S1-2 round-robin
over least-loaded (deterministic; `ready_count` placement is S6);
DEC-447-S1-3 `VELO_CORES` reaches a VM run through the CLI's generic env
alias (so the env sets the was-given flag too), and
`velo_lang_cluster_cores_from_env` is provided for the native binary
(every arm unit-tested in `test_lang_cluster`; a malformed or empty
`VELO_CORES` is "not given" on the CLI — review Should-fix 2 — and 1
natively, where the warning is a log call an emitted binary discards (§8.4
residue); the CLI refuses 0 outright where the env can only warn);
the join logs `core k ran N task slices` per core from a new owner-thread
`dispatch_count` on the scheduler — the Blocker-1 discrimination line
`cores_boot_line` asserts, beside `test_lang_placement`'s check that the
compiled SPAWN operand carries the REMOTE bit;
DEC-447-S1-4 the session cwd (`g_pathlang_cwd`, process-global) goes
behind a lock — the review MEASURED two placed children's `cwd_set` racing
(TSan) — an `atomic_flag` spinlock with per-thread snapshots (a sync.h
mutex has no static initialiser; stat/realpath run outside the lock on a
snapshot); last writer wins, which is all two concurrent `cd`s ever meant;
pinned by `cores_pfor_cwd.velo` in the `cores` group and in `tsan_cores`;
DEC-447-S1-5 the lang cluster's ordinary cores are #449 members (amends
DEC-449-4); the single-core boot is not. Residue for S1n/S2 is §8.

### 8.2 S0 as built (2026-10-13)

**S0 (completion credit, DEC-447-3 (a)) is on master.** A nursery child's
ending is no longer a bus envelope a full 64-slot lane could refuse (§2.4): it
is an atomic per-nursery credit — `velo_credit_block_t` (done/failed counters;
refcounted by the nursery, every child record and a queued hint) plus a
per-child `velo_credit_record_t` (PENDING → DONE/FAILED by the child's terminal
CAS; REPORTED by a cooperative `velo_subtask_complete`; ABANDONED by the owner;
LOST by a teardown's unregister), reached from any core through the registry-
indexed side table `g_velo_task_credit[]` (task_pipeline.h; attached by
`velo__nursery_spawn` before the child is queued, detached by
`velo_task_unregister` — the one terminal clear, so no teardown path leaks it).
`velo_task_notify_owner` settles the record and bumps the counter (seq_cst);
`velo_nursery_drain` walks the mailbox for cooperative envelopes, then SETTLES
against the counters and credits each moved record through the one
`velo_nursery_credit` path (on_done, outstanding, forget, first-fault cancel,
isolate — unchanged). Ordering: slot writes → record CAS (acq_rel) → counter
fetch_add (seq_cst); the owner's seq_cst counter load then acquire record load
sees them. The wake is a hint: locally a direct `velo_task_wake_on_message`
(no envelope, no malloc); remotely a coalesced Treiber push of the block onto
the home's `credit_hints` stack (`hint_queued`; seq_cst lost-wakeup argument at
`velo_credit_post_hint`) + **`velo_scheduler_wake`**, THE one named wake (cond
broadcast + wakeup pipe + `velo_termination_notify` for a #449 B member), now
shared by `velo_task_send`, `velo_task_signal` and the hint; the home's
`dispatch_inbound` pops the stack and wakes each owner (id + generation
checked); `velo_scheduler_has_inbound` counts a pending hint. Placement entry:
`velo__nursery_spawn_on(nursery, child, sched)` (READY on the target, never
stolen). Pin `tests/integration/test_nursery_cross_core.c`: 3000 children over
7 remote cores (~47 lanes) and over all 8 incl. the owner's — every completion
counted, faults exact under `isolate`, the disjoint output visible after the
join; one placed child faulting cancels six placed sleepers across cores, the
join closing at the fault (20 ms), not at their 5 s timers. Single-core: program
behaviour byte-identical (parity + every nursery test); terminal on_done calls
come in tracking order, not completion order (both backends pass NULL).
**S0 decisions (conservative):** DEC-447-S0-1 a LOST record is a
`VELO_WARNING` + credited as a failure, no Debug assert (a scheduler torn down
over parked nursery children is a legal shape); DEC-447-S0-2
`velo_task_signal`'s remote tail goes through the same `velo_scheduler_wake`
(it wrote only the pipe + notify — §2.3 (b)); with every paired group sharing
one cond and a member woken by the notify this is unobservable today, so it
is the one-copy rule, not a pin, that puts it there; DEC-447-S0-3 cooperative reports keep their
envelope (the retry contract already makes them reliable) and mark the record
REPORTED so nothing is counted twice. Residue for S2: the cancel walk's and
`velo_nursery_abandon`'s `report_to` accesses on a PLACED child's header are
the cross-thread reads §2.3 (b)/S2 already own.

### 8.3 S1n hand-off — what the native twin needs (written at S1's landing)

The VM half is built so the native half is mechanical. Everything below is a
seam S1 created or named; nothing here needs a design decision.

1. **Boot** (`src/velo/lang/cg_engine.c` `velo_cg_run_task`): replace the
   `velo_extern_tier_boot` + hand-made engine with
   `velo_lang_cluster_boot(&cluster, sched, velo_lang_cluster_cores_from_env(),
   velo_extern_tier_count_from_env())` → `velo_worker_attach(sched)` → queue
   the root task → `velo_engine_run(cluster.engines[0])` →
   `velo_lang_cluster_shutdown_join(&cluster)` → `velo_scheduler_destroy`.
   That is exactly `velo_lang_vm_run`'s new shape (vm.c, "THE BOOT"); the
   single-core default is the historical engine verbatim, so parity stays
   byte-identical. `VELO_CORES` is the one env spelling (parsed in core by
   `velo_lang_cluster_cores_from_env`, beside `VELO_EXTERN_SCHEDULERS`); the
   emitted `main()` parses no option. Report a boot refusal on stderr as the
   tier refusal already is (an `--emit-lib` host may have no log stream).
2. **Placement** (`src/velo/lang/codegen_async.c`, the spawn emitter near
   `velo__nursery_spawn` / `velo__nursery_spawn_sync_call`): ask
   `velo_lang_spawn_placement(node, NULL)` at the spawn site; for
   `VELO_LANG_PLACE_REMOTE_SAFE` emit
   `velo__nursery_spawn_on(&nursery, &child, velo_lang_cluster_place())`
   (declare `velo/core/lang_cluster.h` in the emitted unit; it is a core
   header, so a generated unit links it as it links `velo/nursery.h`), for
   PINNED the plain spawn as today. The sync-call hidden spawn stays local
   (#407 R1 borrows the caller's receiver) — it is never a pfor spawn, so the
   predicate already answers PINNED. Add the emitter to placement.h's READER
   list (the one native reader it names as TO ADD).
3. **The future-pool precondition** (§2.5, `future_pool.h:64,103`): a native
   child FULFILS its result future from its own core, and the emitted recycle
   (`codegen_async.c:5280-5303`) assumes the producer has fully returned on
   the one core. The pfor desugar DISCARDS the child's future (the spawn is
   an expression statement; the join is the Domain drain), but the child
   still resolves it — so the fix is the one §4.3 names: the child holds its
   OWN reference on the future (mint with 2 refs, the child drops at its
   terminate, as `extern_ffi.c`'s complex dispatch does) and
   `emit_await_future_recycle` keys on the refcount. Probe it FIRST under
   `tools/parity-asan.sh` + the TSan rows with a forced placement: a UAF here
   is the one real risk of S1n.
4. **Thread-local fault slots** (`cgrt.h` `tl_velo_cg_fault_site`/`_err`):
   per thread and correct under placement (a task never migrates after
   start, §2.7) — nothing to do; delete the stale "the native driver is
   single-scheduler" comment at `cgrt.h:266-269`.
5. **Print:** already one `fwrite` per line (`velo_lang_print_buf_flush` then; the shared walker's print helper since gitea #547 S3);
   the `cores_pfor_print.velo` row runs natively through parity once
   `VELO_CORES` passes through.
6. **Harness:** `tools/parity.sh` learns a `VELO_CORES` passthrough (both
   runs read the same env; compare the checksum rows at N); `tools/
   cores_sweep.sh` sweeps native too (drop the "(VM; native has no core
   count until S1n)" labels and add the native column); `tools/
   tsan_cores.sh` gains the native rows (compile `cores_pfor*.velo` with the
   TSan flags from `tools/codegen_parity.cflags` and run at 4/8); the design
   doc header and `docs/lang/README.md`'s "next slice" sentence.
7. **Pins to keep green unchanged:** `test_lang_cluster`,
   `test_lang_placement`, the `cores` system group, `tsan_cores`,
   `why_pinned_traces_each_spawn` — none is VM-specific except the
   `--debug` row.

### 8.4 S1n as built (2026-10-13)

**The native twin is on master.** Per §8.3, item by item:

1. **Boot.** `velo_cg_run_task` (cg_engine.c) is `velo_lang_vm_run`'s shape:
   `velo_lang_cluster_boot(&cluster, sched,
   velo_lang_cluster_cores_from_env(), velo_extern_tier_count_from_env())` →
   attach → queue the root → `velo_engine_run(cluster.engines[0])` →
   `velo_lang_cluster_shutdown_join` → `velo_scheduler_destroy`. The emitted
   `main()` (tests/system/codegen_driver.c) is unchanged — it parses no
   option; `VELO_CORES` unset = the cluster's single-core arm = the historical
   engine. A refused boot prints `velo runtime: engine boot failed (N cores
   requested via VELO_CORES, M dedicated schedulers via
   VELO_EXTERN_SCHEDULERS)` on stderr and the driver exits 1 (the cluster's
   own VELO_FATAL line precedes it; an `--emit-lib` host may discard it).
2. **Placement.** `lower_native_async_spawn_call` (codegen_async_spawn.c) takes the
   SPAWN node (`spawn_site`; NULL from both sync-call-to-async callers, which
   the predicate answers PINNED) and asks `velo_lang_spawn_placement`; a
   REMOTE-SAFE site emits `velo__nursery_spawn_on(&nursery, &child,
   velo_cg_place())`. **`velo_cg_place` is new** (cg_engine.h/.c): the hand-off
   assumed the emitted unit could include `velo/core/lang_cluster.h`, but that
   header lives under `src/` and pulls the private `thread.h` — an emitted
   program compiles against `include/` alone (measured: "No such file"). The
   wrapper is the public spelling, the reason `velo_cg_run_task` itself
   exists. The include (`velo/lang/cg_engine.h`) is latched by
   `native_has_placed_spawn` (codegen_feature.c `node_has_placed_spawn`, asking the
   same predicate), so a program with no placed spawn emits byte-identical C
   (every checked-in `.gen.c` fresh, 16/16). Both are added to placement.h's
   READER list.
3. **The future pool — no fix needed, fenced instead (DEC-447-S1n-1).** The
   hand-off expected the native pfor child to resolve a discarded future; it
   does not. The desugar's spawn is an expression statement, which the native
   backend lowers as a BARE spawn (`CG_STMT_SPAWN_BIND` mints only for an
   awaited binding; `velo__future` is NULL and the child's terminate skips the
   settle) — measured: the emitted `cores_pfor.c` contains no
   `velo_lang_future_new`, no `velo__future`. So every child that fulfils a
   pooled future is PINNED and runs on its awaiter's core, and the recycle /
   rewind precondition still holds by construction under `VELO_CORES` > 1.
   Implementing the hold-and-drop reference now would be an emitter arm no
   program can reach (unpinnable). Instead `lower_native_async_spawn_call`
   refuses a placed spawn that binds a future or borrows handles with a loud
   `cg_fail` before emitting anything, and future_pool.h / future.h /
   `emit_await_future_recycle` state the new reason the precondition holds —
   the widening that places a bound child (S2 if a handler's result is
   awaited) owns the hold-and-drop fix. Probed placed: parity-asan clean at
   `VELO_CORES=8` on pfor/burst/cwd/print and on a pfor beside two awaited
   user spawns (`native_has_futures` true); TSan clean on the same at 4/8 (3/3
   runs on the mixed shape). The VM's pfor child DOES mint a pooled future
   (vm_ops_async.inc) — the VM's own window is not this slice's; VM burst at
   `--cores 8` under build-asan was clean 3/3.
4. **Fault slots.** cgrt.h's stale "the native driver is single-scheduler"
   sentence is replaced by why the per-thread slots stay right: a child is
   queued READY (never stolen), a sync-call callee is PINNED to its caller's
   thread, a placed child latches on its own core.
5. **Print — a REAL divergence found (DEC-447-S1n-2).** *(Superseded 2026-10-16 by gitea #547 S3: every native print line is now ONE `fwrite` through the shared walker; `velo_lang_print_buf_t` and the print-site lock are retired. Kept as the record.)* The native `print`
   stages a line in a `velo_lang_print_buf_t` only when an argument can run a
   user `__str__` (#439); every other line is several `fwrite`/`fprintf`
   calls, and at `VELO_CORES=4` `cores_pfor_print` came out TORN (S4's "both
   backends already one fwrite" held for the VM only). Fix: when the program
   places a spawn (`native_has_placed_spawn`) an unstaged print-stream line is
   bracketed by `velo_lang_print_line_lock` / `_unlock` (print_stream.h:
   `flockfile` / the CRT's `_lock_file`, recursive, taken after the
   statement's fault guard, nothing between can jump out). Chosen over
   staging every line: it keeps the fault model untouched and costs nothing
   on one core; a single-core program emits neither call.
6. **Harness.** `tools/parity.sh` / `parity-asan.sh` document the
   `VELO_CORES` passthrough (both sides already inherit it; a concurrent
   print program cannot be compared line-for-line at N > 1). `cores_sweep.sh`
   carries a native column on the compute rows (emit + `-O2` compile against
   the libs beside `--velo`; visible skip reason otherwise) and now reads its
   clock INSIDE the `timeout` — this box's uutils `timeout` adds up to 100 ms
   per run (`time timeout 10 true` = 0.102 s), which had quantised every
   number to 0.1 s (S1's 2.10/1.10/0.60/0.30) and hid the native column
   entirely. `tsan_cores.sh` gains native rows (pfor 1/4/8 + tier, burst 8,
   print 4, cwd 4; skipped visibly without instrumented libs). The `cores`
   system group gains `cores_native_*` (checksum 1/2/4/8, burst 8, print 4,
   cwd 4) and `cores_native_placed_2` — the native discrimination line is
   `VELO_SCHEDSTATS`'s per-scheduler slice count (core 1 busy), since the
   join's INFO line goes nowhere natively.

**Measured (Debug libs, loaded 32-thread box):** the sweep's pfor shape
natively 0.020 → 0.012 → 0.0078 → 0.0060 s at 1/2/4/8 (3.3x — the body is
~10 ms of work, so boot cost shows); a 300000-step body 1.49 → 0.75 → 0.38 →
0.20 s (7.5x); the VM row unchanged (2.06 → 0.29 s, 7.1x). **Teeth (scratch
copy, plants):** placement forced off in the emitter → every native checksum
green, `cores_native_placed_2` and `test_lang_placement`'s emitted-spawn count
fail, the native speedup gone (3.33x → 0.97x); the print line lock forced off
→ `cores_native_print_4` fails 3/3. The future-pool fence is unreachable by
any program today and so has no teeth (by design: it guards a shape the
predicate does not admit).

**Residue for S2:** a placed child whose result future is AWAITED needs the
hold-and-drop reference (§4.3) before the fence comes down — both backends
(the VM already mints one per child); `velo_lang_cluster_cores_from_env`'s
malformed-value warning is a log call, so natively a bad `VELO_CORES` runs
single-core SILENTLY (only the CLI warns); the native print lock is
program-wide once a spawn is placed — a `file=` print is the File's and is
not locked (a File crossing cores is S3's).

### 8.5 S2 as built (2026-10-13)

**Parking children are placed on both backends; the stdlib HTTP server's
handlers scale.** Per §5's S2 row:

1. **The classification** (DEC-447-4 (b)). `include/velo/lang/placement.h`
   is still the ONE predicate, but its verdict now comes from a back pass of
   the RECORDING check — `tc_mark_spawn_placement` in
   `src/velo/lang/typecheck_place.c`, run after the defer/generator/dunder
   passes, i.e. after every body and clone is checked — which stamps each
   `VELO_AST_SPAWN` node's new `placement_checked` + `pin_reason` (ast.h);
   the predicate reads the pair (a pfor child stays remote-safe on its own
   marker; an unstamped node — the test-only check without types — is
   PINNED `unchecked`). Two walks per site: the TYPE walk over every
   parameter type and the result type (words, `str`/`bytes`, moved
   Socket/File and snapshotted Array cross; List/Set/Dict/Tuple/struct/sum/
   protocol/error-union cross iff their elements/keys/fields/variants do —
   a protocol fans out to every struct that satisfies it, a sum to its
   variants by the checker's own name+module rule; `Chan`, a function
   value, a `Future`, an `@extern` handle struct and an unrecorded/generic/
   range type pin), and the BODY walk — typecheck_defer.c's interprocedural
   discipline (the same fan-outs: a protocol dispatch to the satisfying
   structs' methods, a function-value call to every task-as-value and
   lambda, a constructor to its field defaults; a seen-set, a depth cap) —
   looking for any expression of `Chan` type or a reach into an `@extern`
   with an `Emit[T]` slot / a coroutine extern. The pin table has 14 rows
   (`arg-chan`, `arg-func`, `arg-future`, `arg-extern-handle`,
   `arg-unknown`, `result-shared`, `body-chan`, `body-emit`,
   `body-unresolved`, `body-depth`, `coroutine-extern`, `method-spawn`,
   `unresolved-callee`, `unchecked`; `user-spawn` kept as a retired row so
   nothing renumbers), each with a `--why-pinned` text. Admitted in the
   tree: http.velo's `spawn _handle_conn(c, h, read_timeout,
   write_timeout)` (a moved Socket, a copied `Handler` protocol value whose
   implementors' fields are walked, two ints; the handler body reaches
   sock_read/sock_write/the parse/`h.handle(req)` and no channel),
   `classifier_serve.velo`'s `handle_plain(conn, m)`, every scalar
   `h = spawn w(4)`. Pinned in the tree: httpbench's `worker`/`worker_ka`/
   `run_self` (`arg-chan`), its `tls_server` and classifier_serve's TLS
   `handle(ctx, s, m)` (`arg-extern-handle` — a raw `velo_tls_ctx_t *`),
   the Domain fan-out (`arg-chan`). What the rule deliberately does NOT
   forbid, and why, is in placement.h's header (sleep/IO/TLS parks,
   nested spawns and Domains, print, the locked cwd, plain externs).
2. **The hold-and-drop future reference (§4.3), both backends — the S1n
   fence retired.** The VM's SPAWN arm acquires the child's own reference
   right after the mint (`ch->result_future`) and `lang_vm_child_finish`
   releases it after the settle; the native spawn emitter emits
   `velo_future_acquire(velo__ch->velo__future)` after the mint and the
   child's terminate emits `velo_future_release` after its settle block;
   a REJECTED spawn gives the reference back on both (the core frees the
   child with a plain free). Taken for EVERY bound child, placed or not —
   one shape — so the pool's recycle/rewind can never free a cell a remote
   producer is still inside (future_resolve's trailing `home_sched` load).
   `lower_native_async_spawn_call`'s fence now refuses only a placed spawn
   that BORROWS its caller's handles (the sync-call hidden spawn, which
   passes no site and is PINNED anyway). The give-up edges keep leaking
   the reference with the task, by their documented posture.
3. **The cross-thread header reads (S0's residue).** `velo_nursery_slot_is_
   our_child` no longer reads the child header's `report_to` bitfield (a
   non-atomic word the child writes on ITS core: `unwinding`, `timed_out`,
   its own `report_to = 0`): the disown filter is the nursery's own record
   slot (abandon NULLs it); the unusable-nursery arm reads `g_velo_task_credit`
   (atomic) instead; `velo_nursery_abandon` no longer WRITES the child's
   `report_to` at all — the ABANDONED record is the disown, and the child's
   terminal takes the record arm whatever the record's state
   (`velo_credit_settle_terminal` answers true for an existing record),
   clearing its own back-link on its own thread.
4. **A cancel the bus refuses is retried, never dropped (DEC-447-S2-1).**
   `velo_task_signal` to a placed child rides a 64-slot lane and answers
   false when it is full; `velo_nursery_signal_children` now remembers a
   refusal on the child's record (`signal_state`, owner-only; the record
   is forgotten with the slot, so a recycled id never inherits an owed
   signal) and latches `nursery->signal_pending`; `velo_nursery_drain`
   re-walks the PENDING ones on every later wake (the children whose
   signals landed end and credit — that IS the wake — and their lane slots
   free up). Both backends' deadline and `d.cancel()` paths go through
   `velo_nursery_cancel`, so both inherit it. Pin:
   `test_nursery_cross_core`'s cancel flood (200 sleepers on ONE remote
   core, cancelled in one walk, the join closing in 4 s against 5 s
   sleeps; without the retry 136 cancels were dropped and the join waited
   out the timers).
5. **Pins.** `tests/system/scripts/cores_http.velo` (the stdlib server
   under 8 one-shot + 8 keep-alive clients, every body a 2000-step LCG
   checksum the client recomputes, a `/boom` handler faulting with only its
   connection closed, a graceful stop draining a `/slow` request in flight
   on a live keep-alive connection) — the same four lines at `--cores`
   1/2/4 and natively at 1/4, plus `cores_http_placed_2` (core 1 ran
   handler slices: the S2 discrimination line); `cores_deadline.velo`
   (sixteen placed 5 s sleepers under `with Domain(300ms)`, then under
   `d.cancel()`, both closing in < 3 s) at 1/4, VM and native; `tsan_cores`
   runs both programs at 4 cores VM + native (0 reports); parity-asan
   clean at `VELO_CORES=4`; `test_lang_placement` (every rule id on its
   own line, the compiled SPAWN operand and the emitted C placing the
   parking sites); `why_pinned_traces_each_spawn` (the rule ids);
   `cores_sweep.sh`'s web row carries a NATIVE column (httpbench itself
   emitted). Single-core: the suite unchanged (the stamps change nothing at
   `--cores 1`, where `velo_lang_cluster_place` answers NULL).

**Measured (Debug, loaded 32-thread box):** `httpbench --self 16 200`: VM
7741 → 9721 → 11103 → 11613 req/s at 1/2/4/8 (1.50x; p99 2607 → 1577 µs);
native 38992 → 36163 → 41513 → 33460 (flat). Both are CLIENT-BOUND: the 16
clients and the accept loop are pinned on core 0 (`arg-chan`), each request
is a fresh connection, and the native handler costs ~1 µs — the handlers
were measured placed (`VELO_SCHEDSTATS`: core 1 ran 8244 slices at 2 cores)
and correct. The VM's handler is the heavier side, so it is the VM row that
shows the spread. S3 (the clients across cores) is what moves the web row
further; it is also what the "multi-core server" claim in the release notes
should be worded against (DEC-447-S2-5).

**Teeth (scratch copy, plants):** placement forced off for parking children
(the predicate answering PINNED for every non-pfor site) → every `cores_http`
checksum line still green at every N, `cores_http_placed_2` and
`test_lang_placement`'s counts fail, the web sweep goes flat; the remote
wake dropped from `velo_task_signal` (no `velo_scheduler_wake` after the
envelope) → the deadline/cancel rows wait out the sleepers; the cancel retry
dropped from `velo_nursery_drain` → the cancel-flood pin times out.

**Review-found and fixed before landing:** (i) the lazy `@extern` cache
(`desc->cache`, extern_ffi.c) was published with a plain write — two placed
VM children first-calling the same binding raced (TSan: 2-22 reports per
run on a 4-child `strlen` probe); now an `_Atomic(void *)` published by a
release CAS (the loser frees its own build) and acquire-loaded by every
reader, pinned by `tsan_cores`'s `cores_extern.velo` row (VM-only,
FFI-gated); (ii) the body walk missed IMPLICIT dunder dispatch (`print(p)`
on a struct whose `__str__` touches a channel was reported remote-safe) —
every struct-typed expression now enters its type's dunders (a protocol's
implementors', a sum's variants'); (iii) a Socket/File nested in a
container or field is reported `arg-unknown` (only a whole parameter is
moved); (iv) the tsan rows compare whole stdout; the drain window is 1.5 s.

**S2 decisions (conservative):** DEC-447-S2-1 a bus-refused cancel is owed
and re-sent at the next drain (not spun on inline — the owner cannot park
inside the walk, and a spin would stall its core behind a busy target's
tick), the sent/unsent memory on the credit record; DEC-447-S2-2 the
reachable-body rule pins on ANY `Chan`-typed expression (a channel minted
inside the child and used only by its own pinned grandchildren would be
safe, but the simpler rule is the one the README can state and S3 retires
it anyway); DEC-447-S2-3 an `@extern` opaque handle struct pins (a raw C
pointer whose thread-safety the checker cannot know — `TlsContext` with it,
so the TLS handlers of classifier_serve stay pinned; the plain-HTTP ones
spread); DEC-447-S2-4 a method spawn, a generic/unresolved callee and an
unrecorded parameter type pin rather than fail (a pinned child is never
wrong, only sequential — the decline posture); DEC-447-S2-5 the release
wording: "multi-core engine; `parallel for` and the HTTP server's handlers
scale under `--cores N`; channels (and so a Domain fan-out, and
httpbench's own clients) cross cores in 0.1.2"; DEC-447-S2-6 the cancel
retry stays WAKE-DRIVEN (option (b) of the review): a walk whose every
signal is refused — a lane already full of other traffic — is woken only
by a child ending on its own; a bounded park at the join would close that
corner and is the follow-up if a real shape reaches it (nursery.h names
it); DEC-447-S2-7 the `@extern` cache publish is a CAS, not a pin of
extern calls in the rule (a VM-only defect must not cost native).

**Residue for S3 (0.1.2):** the wake-driven cancel retry's all-refused
corner (DEC-447-S2-6); the pin table's `arg-future`, `arg-unknown` (range),
`method-spawn`, `unresolved-callee`, `body-unresolved`, `body-depth` and
`body-emit` rows have no trace case of their own (a Future cannot be
spelled as a parameter, a range falls into the `arg-unknown` arm the
nested-Socket row pins, a method spawn and a generic spawn are checker
errors or monomorphized away, an Emit extern needs libffi) — each is
reachable only by its enum arm; `Chan` cross-core (the spinlocked ring +
single-home receivers, §4.3) retires `arg-chan`/`body-chan` and lets
httpbench's clients, the Domain fan-out and `serve_ready`'s own spawn
spread; a `result-shared` site cannot be written today (a task cannot
return a `Chan` and a `Future` has no annotation) and `arg-future` likewise
— both rows are reachable only through the one type walk the pinned cases
exercise; the native `VELO_CORES` malformed-value silence and the `file=`
print lock from §8.4 stand; `--emit-module` lib mode never boots a cluster
(the host thread calls the exports), so a placed spawn there is impossible
by construction — undocumented in cgexport.h, to note when S3 touches it.

### 8.6 S3 as built (2026-10-13)

**`Chan[T]` crosses cores on both backends; the Domain fan-out and the web
row scale.** Per §5's S3 row and §4.3:

1. **The ring** (`include/velo/chan.h`, `src/velo/core/chan.c`). An
   `atomic_flag lock` guards every mutation — push, pop, the waiter slots,
   `close`, `set_slot_dtor` (armed by ANY sender at its first by-ref send,
   so it had to move under the lock: two placed senders used to race the
   same plain store) — with critical sections of a few stores, no park and
   no wake inside. `count` and `open_endpoints` became atomics
   (`velo_chan_len` / `is_full` / `is_closed` are acquire loads, data-race-
   free from any core). THE WAKE IS OUTSIDE THE LOCK on a reference taken
   under it (`chan_take_wake_ref` → unlock → `velo_promise_fulfill` →
   release): the home thread may replace and release the channel's waiter
   the instant the lock drops, the waker still holds the cell — the
   refcounted-cell reclamation window docs/channel-lifetime.md 4c named as
   "engine work with its own review" is closed by the lock, no QSBR seam
   needed. The future's own remote-producer protocol (future.c: seq_cst
   state store, then route to `home_sched`) carries the wake to the
   receivers' home. ONE FULFIL PER WAITER (review-found, Blocker): two
   senders that both found the receiver parked both fulfilled the same
   future — `future_resolve` is single-producer (a relaxed check, then
   plain stores), and TSan reported the write/write race on the payload
   fields under an 8-core probe. The waker now CLAIMS the wake under the
   lock (`recv_wake_claimed`, a send waiter's `wake_claimed`, cleared
   when the slot is replaced), so exactly one thread resolves each cell;
   a claimed-but-pending waiter handed to a new parker is still woken by
   the fulfil in flight.
2. **The lost-wakeup corner.** Every receive is two steps at the layers
   (try-recv, then `velo_chan_recv_future` + `velo_future_await`), and a
   remote send can land between them — before S3 that could not happen
   (one core, cooperative), and the old getter would have handed out a
   FRESH pending future with a value queued: a receiver parked forever.
   `chan_waiter_locked` (shared by both getters) never returns a pending
   future unless the caller must really wait (empty-and-open for a
   receiver, full-and-open for a sender): a resolved waiter is handed back
   resolved, a fresh one is resolved before anyone sees it, and
   `velo_future_await` of a resolved future re-queues the task so the
   re-run takes the value. A fresh future is created BEFORE the lock and
   released unused when the slot still had one.
3. **Senders anywhere, bounded too — the per-home send waiter.** The
   awaiters of one future must share a home (future.h "Scope"); senders
   parked on a FULL `Chan(cap=N)` may be on any core, so the single
   `send_waiter` became `send_waiters[]`, one `{home, future}` per
   scheduler that ever parked a sender (keyed by
   `tl_velo_this_thread_scheduler_id`; grown under the lock, once per home
   per channel; a single-core run holds one entry). A pop from a full
   channel and a close wake EVERY home's pending waiter (`chan_wake_senders`
   re-looks each index up under the lock; entries are appended, never
   removed before the free). THE FULL CHECK IS A RESERVATION (review-found,
   Blocker): both layers used to check `is_closed`/`is_full` off the lock
   and then push, so senders on several cores all passed and all pushed —
   measured overfilling a `Chan(cap=2)` to 4 at 4 cores and 6 at 8. Now
   `velo_chan_send_reserve` takes the slot under the lock (false only when
   full and open: park; a closed channel reserves and falls through to the
   layer's closed fault), `reserved` counts toward fullness, and the push
   (`velo_chan_send_reserved_raw`) consumes it — every arm that does not
   push gives it back (`velo_chan_send_unreserve`: a latched fault, a
   closed channel, an envelope OOM). The VM's CHAN_SEND reserves first;
   the native bounded-send park emits the reserve as its condition and
   lowers the guarded send through the `_reserved` twins (cgrt.h; the
   by-ref block's three non-push arms unreserve) under a per-statement
   `cg->chan_send_reserved` flag; the Emit façade (`chan_host.c`) reserves
   the same way (re-review: its check-then-push was the same class), so a
   bounded channel fed by an `@extern` callback holds its cap too; only a C
   module's bare `velo_chan_send_raw` stays outside the bound (its own
   contract, chan.h). Neither layer parks between the reservation and the
   push; a Debug assert catches an unbalanced unreserve, and a push that
   fails after consuming its reservation still wakes the parked senders.
   `velo_lang_chan_send` (the VM's old scalar push) is gone — the VM packs
   with `velo_lang_chan_pack` and pushes reserved. Pinned by `cores_chan.velo`'s `bounded` line
   (eight placed feeders into a `Chan(cap=4)`), its `deadline cut` /
   `cancel cut` lines (sixteen senders parked on a full `Chan(cap=1)`,
   cancelled on their cores), and `cores_chan_race.velo` (the review's
   probe: a `Chan(cap=2)` under eight placed feeders for 200 rounds, the
   owner sampling `len` before every recv — the checksum and ZERO
   overshoots at 4 and 8 cores, VM and native, and under TSan at 8).
4. **The classification** (`typecheck_place.c`, `placement.h/.c`). The
   TYPE walk admits `VELO_LT_CHAN` as a parameter (a borrowed pointer to a
   cell the minting scope outlives, exactly as on one core; a `Chan`
   RESULT still pins — a cell owned by the ending child's pool). The BODY
   walk no longer pins on "a `Chan`-typed expression"; it pins on a
   RECEIVE: a builtin `recv(ch)` call (an unresolved IDENT callee named
   `recv` whose argument is `Chan`-typed — a user task named `recv` has a
   `resolved_decl` and is entered instead) and a `for x in ch` (ITER-CHAN).
   New row `body-chan-recv` (appended; `arg-chan`/`body-chan` kept, never
   stamped; `coroutine-extern`'s text no longer says "until S3"). Why the
   receive rule is sound without naming channels: a task that receives is
   pinned to its spawner's core; its spawner's reachable body includes the
   spawned callee's body (a SPAWN's call is a CALL node the walk enters), so
   the spawner is pinned too, and so on up to `main` — every receiver in a
   program runs on core 0, so the receivers of any one channel share a
   home. Both backends read the same stamp; neither emitter changed (the
   VM's CHAN_* arms and the emitted C call the same core API).
5. **Pins.** `tests/system/scripts/cores_chan.velo` (seven lines, every
   number computed independently in Python: `fanout 251390` — 500 placed
   senders, the sweep's shape; `byref 31577 182` — struct-with-str elements
   through the envelope; `bounded 1409800`; `closed 4950 0` — a close from
   another core, `len` 0 after the join; `contained 28` — eight senders
   faulting on their cores inside an isolated Domain; `deadline cut`,
   `cancel cut`; `closewake cut` — a pinned receiver parked on an empty
   channel and a placed sender parked on a full `Chan(cap=1)`, each woken
   by a `close` from another core into a contained fault) at `--cores`
   1/2/4/8 on the VM and `VELO_CORES` 1/4/8 natively (`cores_chan_*`,
   `cores_native_chan_*`), `cores_chan_placed_2` (the S3 discrimination
   line: core 1 ran slices — every checksum stays green with placement
   silently off), `cores_chan_race_4/8` + `cores_native_chan_race_8`;
   `tsan_cores` runs `cores_chan` at 4 and `cores_chan_race` at 8, VM +
   native (0 reports; the selftest stub answers both, 12 rows);
   `test_lang_placement` (`place_pinned_rules` now 13 sites: a `Chan`
   parameter bare and behind a field remote-safe, five receive shapes plus
   a `for x in ch` pinned `body-chan-recv`, a send/len/close child
   remote-safe; the VM operand count 4 remote / 9 pinned);
   `why_pinned_traces_each_spawn` (the sender site remote-safe, the
   receiver `body-chan-recv`, the retired ids never printed);
   `test_chan`'s eight core cases unchanged and green (the fan-in and
   close-wakes-receiver protocols hold under the lock).

6. **Request channels (the merge with gitea #207 S1, landed between S3's
   review and its rebase).** A `Chan[Req, Resp]` is the same core ring with
   a call cell in the slot (reqchan.h); an `ask` is a SEND and a `recv` on
   it a RECEIVE, so the placement rule needs no new arm: a task that `ask`s
   is remote-safe, a task that `recv`s/`reply`s on it is pinned
   (`body-chan-recv`). Both backends' ask paths RESERVE the slot before
   posting (the VM's CHAN_ASK and the native `emit_async_ask_post_and_wait`
   replace their `is_full` peek with `velo_chan_send_reserve`; a cap-free
   program reserves without a park block), and `velo_lang_reqchan_ask_post`
   pushes through `velo_chan_send_reserved_raw`, giving the slot back on its
   two pre-push failures — so a bounded request channel's cap holds with
   askers on several cores. The reply future's cross-core fulfil is the
   #447 S2 hold-and-drop protocol (the resource fulfils from core 0, the
   asker awaits on its own core; publish-before-release). Pinned by
   `cores_chan_ask.velo` (sixteen placed askers, 25 asks each, on a
   `Chan[int, int]` with cap 3 against one pinned resource, the resource
   counting recvs that found the cap exceeded — `ask 217353 0` at 1/4/8 VM
   and 8 native; the merge review's teeth: with the ask reservation removed
   the sum stayed right while the cap was overrun 186-289 times, so the
   count is the pin — plus `place_request_channels` in
   `test_lang_placement`: an asker remote-safe, a resource pinned
   `body-chan-recv`, a reply-only body not pinned, `cores_chan_ask_4/8`, `cores_native_chan_ask_8`,
   a `tsan_cores` row at 8 VM + native). `velo_lang_chan_send` (no callers
   after the merge) is deleted; `velo_lang_chan_pack`/`_unpack` are #207's
   one copy.

7. **A channel of handles pins (gitea #490, found by the #460 review).**
   Item 4's TYPE walk admitted every `Chan` parameter without looking at
   what the channel CARRIES: a child that only sent on a `Chan[TlsConn]`
   was placed, sent the session to a receiver on core 0, and could keep
   driving it afterwards — two cores in one OpenSSL session, or a use after
   the receiver closed it. The 0.1.1 fix PINS rather than MOVES: the
   `VELO_LT_CHAN` arm asks one named predicate, `type_carries_handle`
   (`typecheck_place.c`), whether a value of the element (or a request
   channel's REPLY) type can hold an `@extern` handle or a Socket/File
   anywhere — element, key, tuple position, struct field, every reachable
   protocol satisfier, every sum variant, an error union's halves, a nested
   channel; a function value (may capture one), a `Future` and an
   unrecorded type answer yes — and pins the site `arg-chan-handle`
   (appended row). It covers a handle channel behind a struct field too
   (the walk reaches the `Chan` there). Since #489 a `TlsConn` element is
   a type error outright (a session is owned by its Socket), so the pin
   covers the other handles (`TlsContext`, a Socket in a struct, ...). Pinned by `test_lang_placement`'s
   `place_chan_handle_elements` (eight handle shapes pinned, a `Chan[int]`
   and a handle-free struct-element sender still placed; the trace, the VM
   operand count and the emitted C's placed-spawn count all agree; teeth:
   with `typecheck_place.c` reverted all three fail). A native `send` of a
   handle-carrying value declines today, so the hazard was the VM's; the
   verdict is shared. The MOVE alternative (a send transfers the handle and
   the checker forbids the sender's later use, both backends) is a 0.1.2
   follow-up (to be filed): it would re-admit a TLS accept loop that hands sessions to a
   worker pool.

**Measured (Debug, loaded 32-thread box, `tools/cores_sweep.sh domain
web`):** Domain fan-out (500 x 3000 LCG) VM 0.584 → 0.299 → 0.157 → 0.083 s
= 1.00 → 1.95 → 3.73 → 7.03x at 1/2/4/8 (native ~7 ms total: below the
clock); web (`httpbench --self 16 200`) VM 7204 → 12145 → 16433 → 25733
req/s (3.57x, p99 2811 → 1582 µs), native 33237 → 55499 → 64360 → 71025
(2.14x). The web row moved from S2's 1.48x because the one-shot `worker`
clients and the `serve_ready` spawn are placed now; the keep-alive clients
(`worker_ka`: `client_session`/`ka_loop` receive) stay on core 0 by
DEC-447-5, so `--self` is still a client+server round trip on one box.
`--cores 1` is the same code with an uncontended flag: the single-core
suite is unchanged (parity + the `cores` group at 1 green), and the
`cores_chan` program's output is byte-identical at every N.

**S3 decisions:** DEC-447-S3-1 the ring is LOCKED (channel-lifetime.md 4c's
option 3, ruled in §4.3 over the routed-send option 1): one uncontended
atomic exchange per op at `--cores 1`, and the lock is what closes the
refcounted-wake-cell window that made option 1 "engine work"; DEC-447-S3-2
receivers stay single-home by the CHECKER (DEC-447-5 (a)) even though the
per-home waiter table built for senders would carry receivers too — a
multi-home receiver set would wake every home per send (a thundering herd
the work-queue shape pays per value) and would be dead code nothing in the
tree exercises; relaxing it is a checker-only change (a `recv_waiters[]`
mirror of `send_waiters[]` plus dropping `body-chan-recv`) with a
measurement, filed as the S6-era follow-up; DEC-447-S3-3 a send that races
a `close` from another core is the PROGRAM's race: the send may land after
the close and stay queued (the pool's teardown frees it through the slot
destructor), the channel stays memory-safe, and both backends keep their
check-then-send shape (a locked check-and-push would buy a fault the VM and
native already report identically when the program is not racing);
DEC-447-S3-6 (review) the bounded full check became a locked RESERVATION
rather than a documented overshoot: `limit` means what chan.h says ("the
maximum QUEUED values") at every core count, and a C-module/chan_host
sender that bypasses the reservation is that caller's own contract;
DEC-447-S3-4 a `Chan` RESULT keeps pinning (`result-shared`) — unreachable
today (a task cannot return a `Chan`) and wrong if it could (the cell dies
with the child's pool); DEC-447-S3-5 `chan_host` stays the `@extern` Emit
façade unchanged (its counted, ordered delivery is a contract the direct
send does not give; a callback thread the runtime does not own still takes
that route), its header rewritten to say so.

**§8.5 residue, disposed:** (a) the wake-driven cancel retry's all-refused
corner (DEC-447-S2-6) — DEFERRED, with a reason S3 adds: a channel wake
rides the future's remote-producer path (`future_wake_remote`: the home's
cond + IO pipe), never a bus lane, so S3 adds NO lane traffic and the
corner still needs a lane full of OTHER traffic before the walk begins;
closing it is a bounded park at every join site (two VM arms, four native
emit points) — a slice of its own if a real shape reaches it. (b) The pin
rows with no trace case of their own (`arg-future`, `arg-unknown`-range,
`method-spawn`, `unresolved-callee`, `body-unresolved`, `body-depth`,
`body-emit`) — unchanged, same reasons. (c) `arg-chan`/`body-chan` —
RETIRED by this slice. (d) `--emit-module` never boots a cluster — NOW
DOCUMENTED in cgexport.h. (e) the native `VELO_CORES` malformed-value
posture and the `file=` print lock — stand. New residue: the log module's
CRIT lines from faulting children on different cores interleave mid-line
on stderr (`cores_chan`'s `contained` block shows it; stdout is intact —
S4 covered `print`, not the logger); `for x in ch` on the owner was still
VM-only natively then (ITER-CHAN, DEC-ITER-5; lowered since gitea #732 -- the
`closed` line drains with `recv` so both backends ran the same program).
