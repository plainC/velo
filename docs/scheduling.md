<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Scheduling: priority bands

How the scheduler decides what runs next. Velo is **cooperative** — a task runs
until it yields, blocks, or completes; there is no preemption (you cannot suspend
a stackless coroutine mid-C-function). Within that model, the ready queue is
ordered by **strict priority bands** so latency-sensitive work runs ahead of
bulk work. This is Phase 1 of backlog #16; per-task CPU accounting and a
cooperative watchdog are later phases.

- **API:** `velo_task_set_priority` / `velo_task_priority_t`
  ([`include/velo/task.h`](../include/velo/task.h),
  [`include/velo/types.h`](../include/velo/types.h)).
- **Implementation:** the ready-queue routing in
  [`src/velo/core/scheduler.c`](../src/velo/core/scheduler.c) and the
  priority-aware steal in [`src/velo/core/engine.c`](../src/velo/core/engine.c).
- **Worked example:** [`tests/integration/test_priority.c`](../tests/integration/test_priority.c).

## Bands

Each task carries a 3-bit `priority` field (`velo_task_priority_t`) in its
header, costing no extra header bytes. The bits are interpreted as a SIGNED
3-bit value with **NORMAL = 0 in the middle** — negative is more urgent,
positive more deferrable — so a memset/calloc-zeroed header sits in the
middle band by construction (a zeroed task can never accidentally claim the
highest band; the field's encode/decode/index macros live beside it in
types.h):

| Band | Value | Use |
|---|---|---|
| `VELO_PRIORITY_CRITICAL` | -4 | Engine/core system-repair work; reserved BY CONVENTION until the security model gates it (gitea #31). |
| `VELO_PRIORITY_URGENT` | -3 | The user's most-important tier, above HIGH. |
| `VELO_PRIORITY_HIGH` | -2 | Latency-sensitive; runs ahead of the default. |
| `VELO_PRIORITY_UTILITY` | -1 | Long-running work kept ahead of the default without competing with HIGH. |
| `VELO_PRIORITY_NORMAL` | 0 | **Default** for every task — zero by representation, no init needed. |
| `VELO_PRIORITY_LOW` | 1 | Bulk; runs only when nothing higher is ready. |
| `VELO_PRIORITY_BACKGROUND` | 2 | Runs on idle (strict priority makes this pure ordering). |
| `VELO_PRIORITY_DEFERRED` | 3 | **Conditions-gated**: while `velo_priority_set_deferred_enabled(false)` holds, this band may not advance AT ALL — invisible to dispatch, idle decisions and stealing. Reopening broadcasts the work cond; a single-core engine with only gated work exits cleanly. |

The count is `VELO_CONFIG_PRIORITY_BANDS` (8, exactly 1<<3 — every bit
pattern names a band). Set a task's band with `velo_task_set_priority`
**before queuing it**; a running task may re-prioritise itself and the new
band takes effect on its next requeue (yield / wake). Ready lists index by
`VELO_PRIORITY_BAND_INDEX(band)` (band + 4).

## How it works

Each scheduler keeps one intrusive ready list per band
(`velo_scheduler_t.ready_bands[]`); the scheduler's own `header` is no longer a
list sentinel (it stays the coroutine identity / QSBR id / steal target).

- **Enqueue** (`velo_scheduler_queue_task`) appends the task to its band's list
  (FIFO within a band).
- **Dispatch** (`velo_scheduler_pop_next`) scans bands highest→lowest and runs
  the front of the first non-empty one — **strict priority**.
- **Work-stealing** (`velo_scheduler_steal`) takes the *lowest*-priority
  stealable task, so an idle core relieves a busy one without robbing its
  latency-sensitive work; it still never takes the victim's last ready task and
  still only steals never-started (`INIT`) tasks.

`ps` shows each task's band (`cr`/`ur`/`hi`/`ut`/`no`/`lo`/`bg`/`df`) in its `PRIO` column.

## The idle ladder

A scheduler with an empty queue walks `velo_engine_tick`'s ladder, probing its
peers once per pass: three `sched_yield`s, four 10 us naps, one full steal
sweep, then a blocking level-3 arm (fd poll, timed wait, the work cond, or the
pairless member park). The passes exist to catch a peer's work without paying
for a deep sleep and its wake.

- A **lone engine** skips to level 3: it has no peer.
- An **engine with fd waiters** skips to level 3 too: readiness is polled there,
  and that poll also breaks on the wakeup pipe. It gives up a peer's existing
  backlog after the sweep, as any level-3 waiter does.
- A **mailbox owner** stays on the ladder, because on a termination-group member
  a nap is a timed wait on the member's private wake, so a send ends it at once.
  Windows keeps a plain nap, since its timed cond wait rounds up to 1 ms.
- Scheduler threads wait on 1 ns of timer slack on Linux; under the 50 us default
  a 10 us nap took about 60 us. The slack is set at a thread's first bounded wait
  of a `velo_engine_run`, so a run that never waits makes no system call for it,
  and it comes back when `velo_engine_run` returns. Outside a run, for a host
  that calls `velo_engine_tick` itself, it is left alone.

## Caveat: starvation

Strict priority means a continuously-busy HIGH band can starve NORMAL/LOW
indefinitely — there is no aging. Use the bands deliberately (reserve HIGH for
genuinely latency-sensitive, bursty work). Aging / weighted draw is a possible
future refinement.

## Per-task CPU-time accounting (Phase 2)

The scheduler times every slice — one `run_fn` call — with the monotonic clock
(`velo_clock_now_ns`, see [timer-subsystem.md](timer-subsystem.md)) and adds the
elapsed wall time to the running task's `velo_task_header_t.cpu_ns`. So `cpu_ns`
is the task's cumulative on-CPU time across all the slices it has run. It is
written only on the task's home scheduler thread (in the run loop); the
accounting field bumped the task-header budget from 128 to 136 bytes.

Diagnostics surface it (best-effort cross-thread reads, like `type`/`priority`):

- `ps` adds a `CPU(ms)` column per registered task, and `MEM(KB)`: the bytes it holds on its Domain memory budget (0 under none).
- `proc <id>` adds a `CPU(ms)` line — the sum over the registered tasks homed on
  that scheduler.
- `top [-d SECS] [-n FRAMES] [N]` merges every scheduler's task snapshot and
  shows the N busiest tasks (default 20), most `cpu_ns` first, again every
  interval (see "Live views" below).

This is the cooperative analogue of CPU usage accounting: a task hogging a core
shows up as a large `CPU(ms)`, even though the runtime cannot preempt it.

## Cooperative watchdog (Phase 3)

The scheduler already times each slice for CPU accounting; the watchdog reuses
that measurement. When a completed slice exceeds `VELO_CONFIG_SLICE_BUDGET_NS`
(default 50 ms, build-overridable; 0 disables), the scheduler:

- bumps the task's saturating `overruns` counter (a zero-cost header bitfield,
  capped at 63 since the 2026-08-17 bit renegotiation), and
- logs a `VELO_WARNING` naming the task (index, type), the slice duration, the
  budget, and the running overrun count, but only when another task was ready
  on that scheduler at the end of the slice (a lone task's long slice delayed
  nobody there: it is counted, not printed; work that became due during the
  slice, a timer, fd or inbound message, is not seen by this test).

**A DEDICATED extern-tier scheduler is exempt** (scheduler-scale R4,
`velo_extern_pool_id_dedicated`): a `runtime="complex"`/`"noreturn"`
job's whole purpose is to block inside a declared long-running C call,
so the budget is not the contract there — neither the warning nor the
count fires, and the `OVR` column stays silent for those jobs. Nothing
is lost: `CPU(ms)` still records the real duration. The exemption is
exact because a dedicated scheduler steals nothing (`steal_domain 0`)
and receives work only by explicit dispatch.

`ps` shows the per-task count in an `OVR` column; `proc <id>` shows the total
overruns of the tasks homed on that scheduler.

This is **detection/observability only** — a runaway is surfaced, not stopped.
Two inherent limits of cooperative scheduling:

- A task that **never returns** from its `run_fn` (a true infinite loop) hangs
  its core and cannot be detected in-loop or preempted — the watchdog only sees
  slices that *complete* over budget.
- There is no automatic quarantine/kill; an operator inspects `ps`/`proc`. A
  host can cancel a Lisp or nursery job it holds (`velo_lisp_job_request_cancel`,
  `velo_nursery_job_request_cancel`); the shell's `kill` stops shell jobs, not
  tasks. Auto-quarantine (stop scheduling a repeat offender) is a possible future
  escalation.

A `coop for` / `coop while` in `domain.velo` is the one construct that gives
the core up by itself in the middle of work: its back-edge yields once the
slice has run `VELO_CONFIG_COOP_BUDGET_NS` (default 10 ms, a fifth of the
watchdog's budget) or `VELO_CONFIG_COOP_TICKS` back-edges (default 1024),
whichever comes first, and resumes at the same iteration. The clock is read
only when a countdown of back-edges expires, the countdown adapting to how
long the iterations take (`velo/lang/coop_tick.h`, the one rule both backends
call). The slice start it measures from is the watchdog's own
(`velo_scheduler_slice_start_ns`). A `parallel for` chunk loops this way
(docs/parallel-for.md section 14.1).

## Live views: `top` and `stats` (gitea #162, pass 1)

Two read-only shell commands over accounting that already exists: `top`, the
shell's own in velo (`modules/shell/vsh_top.velo`, docs/shell.md *top*), and
`stats` (`src/velo/apps/live_view.c`, `help stats`). Neither adds hot-path work.

**`top [-d SECS] [-n FRAMES] [N]`** — columns `SID TID TYPE STAT PRIO CPU(ms) %UP OVR MEM(KB)`, a summary
line (`top: up <ms> ms, <n> schedulers, <n> tasks`) above them. `SID` is the
owning scheduler, `TID` the registry index, `STAT` as in
`ps` (R ready, S mailbox-parked, D io, W future, T timer), `OVR` the saturating
slice-overrun count. `%UP` is the task's `cpu_ns` as a percentage of the
engine's uptime: a lifetime share of one core, NOT a windowed rate. At a
terminal it draws a frame every SECS seconds until a key; elsewhere it prints
FRAMES frames as text.

Data source and thread safety are `ps`'s: each scheduler's OWNER thread copies
its live tasks into scalar records (`velo_scheduler_request_report`, via
`velo/debug.h` and the `debug` module), `top` merges and sorts the copies, and no foreign task
header is dereferenced. A scheduler that does not answer within 200 ms is named,
tasks beyond the per-scheduler report capacity (64) are counted. The task
currently running on a scheduler (including the shell itself) is not in any of
its five sources, so it is absent from the snapshot.

**`stats`** — prints what `VELO_SCHEDSTATS=1` (slice-length and ready-wait
histograms per scheduler) and `VELO_MEMSTATS=1` (arena and pool peaks) have
recorded SO FAR, in exactly the lines the at-exit report writes (so the report
tools' parsers read it too). With neither enabled it says how to turn one on.
The scheduler histogram counters are single-writer relaxed atomics so the shell
thread can read them while the schedulers run; the at-exit output is unchanged.

**Not yet (pass 2):** per-task memory (no per-task allocation accounting
exists: the memstats peaks are process-wide, and per-task arena/pool use needs
a design); a task NAME column (the report record carries only the type byte);
windowed `%CPU` (the difference between two frames); per-task scheduler latency (histograms are per
scheduler, not per task).

## CPU affinity: which CPU each scheduler runs on

By default no scheduler is bound: the OS moves the threads as it likes, and
`taskset` only confines them to a mask. `--cpu-affinity` / `VELO_CPU_AFFINITY`
binds each ordinary scheduler to one CPU for the length of its run, in a named
order:

| Policy | Order | On the 16/32 box (two L3 domains, siblings N and N+16) |
|---|---|---|
| `off` (default) | nothing is bound; no affinity call is made | |
| `compact` | fill one L3 domain, physical cores before SMT siblings, then the next domain | 0-7, 16-23, 8-15, 24-31 |
| `spread` | one thread per physical core, round-robin over the domains, then SMT likewise | 0, 8, 1, 9 ... 7, 15, 16, 24 ... |
| a CPU list | scheduler i takes the i-th CPU written | `5,6,7,8`, `5-8`, `0-3,8`, `9,2,5` (the order written) |

- **A list is exact, so it is strict.** Digits, commas and ascending ranges, no
  spaces; a CPU twice or a number from 1024 up is a usage error (the CLI
  refuses it; `VELO_CPU_AFFINITY` warns and runs unpinned). Where a policy
  warns and carries on, a list is FATAL at boot: a listed CPU that is offline
  or outside the inherited mask, a platform that cannot bind by number, or a
  refused bind prints `velo: --cpu-affinity LIST: CPU N ...` and exits, because
  a run that silently landed elsewhere measures the wrong thing. A list needs
  no L3 topology. For `isolcpus=5,6,7,8 nohz_full=5,6,7,8` on the kernel
  command line, run `taskset -c 5-8 velo --cpu-affinity 5-8 ...`: the kernel
  keeps isolated CPUs out of the default mask, and the inherited mask still
  bounds everything. A list of another length than the schedulers (the
  ordinary ones: `--cores`) warns: the extra schedulers stay unpinned, the
  extra CPUs go unused. On Windows the list names CPUs of processor group 0.

- **The inherited mask bounds everything.** A CPU outside it is not used, so
  `taskset` and a cgroup cpuset keep working. With fewer usable CPUs than
  schedulers the rest stay unpinned, with a warning: two schedulers never share
  a CPU by binding.
- **Never a failure.** No topology (a partial sysfs tree, no level-3 cache as
  on many ARM boards and some VMs, or macOS) or a refused bind warns on stderr and the run goes on unpinned. Linux
  reads sysfs (`online`, `topology/thread_siblings_list`, the level-3
  `cache/index*/shared_cpu_list`); Windows uses
  `GetLogicalProcessorInformationEx` and `SetThreadAffinityMask`, within
  processor group 0.
- **What is not bound.** A dedicated extern scheduler keeps the inherited mask.
  A thread that a bound scheduler starts inherits its one CPU on POSIX, which
  matters for a library's lazily started worker pool on core 0, the caller's
  thread in a `.velo` run. A `--shell` client and its server each start from
  the first CPU of the order, so they share it. Work stealing and spawn
  placement do not look at the topology.
- **Where it is read.** The CLI validates the name (an unknown one is a usage
  error) and hands core the policy (`velo_cpu_affinity_set_spec`, which also keeps a list). An emitted binary
  and `bench_multicore` read `VELO_CPU_AFFINITY` (an unknown name warns and is
  `off`). `tools/cores_sweep.sh --cpu-affinity P` sets it for both backends, and
  the report preamble records it. `bench_ptrie_writers --pin P` (its writers are
  plain threads, not schedulers) takes the same spellings, prints one `pin:`
  line per writer and checks each writer stays on its CPU.

**Neither policy is a better default**, so none is automatic. Measured on the
9950X, Release, 3 runs each, median, load 1-2 (`bench_multicore`, Mops/s):

| Row | `off` | `compact` | `spread` |
|---|---|---|---|
| pingpong/u n=8 | 1.69 | 4.58 | 0.40 |
| spawn/u n=8 | 9.36 | 15.05 | 9.28 |
| imbalance/u n=16 | 1.06 | 6.13 | 1.10 |

`compact` wins whatever talks across schedulers, because `spread` puts adjacent
scheduler ids on different L3 domains. `spread` gives each scheduler a physical
core, which suits compute: the 16-core `parallel for` of `cores_sweep` took
0.023 s under `spread` against 0.030 s under `compact`, on the VM.
