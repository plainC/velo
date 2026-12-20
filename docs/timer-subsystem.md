<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Timer / Timeout Subsystem

Task-facing time: how a task sleeps for a duration without busy-polling, how it
puts a deadline on a receive or an fd wait, how it runs work on a fixed
interval, and how the engine wakes it. This is backlog #15, Phases 1–3.

- **Public API:** [`include/velo/timer.h`](../include/velo/timer.h)
- **Implementation:** [`src/velo/core/timer.c`](../src/velo/core/timer.c)
  (cross-platform) plus the engine integration in
  [`src/velo/core/engine.c`](../src/velo/core/engine.c) and the bounded condition
  wait in [`src/velo/core/sync.c`](../src/velo/core/sync.c).
- **Worked task example:** the sleeper task in
  [`tests/integration/test_timer_sleep.c`](../tests/integration/test_timer_sleep.c).
- **Primitive tests:** [`tests/unit/test_timer.c`](../tests/unit/test_timer.c)
  (clock, bounded wait, min-heap).

It deliberately mirrors the [IO multiplexing](io-multiplexing.md) module: a
per-scheduler registry of parked tasks, drained by the engine, woken via the same
`velo_scheduler_queue_task` re-queue path.

## The model

A task that needs to wait calls **`velo_task_sleep_ms(self, ms)`**, which arms a
one-shot timer for `now + ms` on the scheduler currently running the task and
returns `VELO_TASK_STATUS_BLOCKED`. The task is now off every ready queue. The
engine drains due timers each tick; when the deadline passes it sets the task
`READY` and re-queues it onto that scheduler. The woken task resumes past its
`VELO_TASK_YIELD_RESUME` label:

```c
SLEEP_START_label:
    self->user_state = SLEEP_WOKE;
    return velo_task_sleep_ms(self, 100);   /* park ~100 ms */
SLEEP_WOKE_label:
    /* resumes here after the deadline */
```

`velo_task_sleep_ms` must be called from the task's own `run_fn` on its
scheduler's thread (the registry is single-owner). It holds one reference on the
task while parked, dropped when the timer fires (or at scheduler teardown via
`velo_scheduler_timer_fini`) — identical to the IO waiter discipline.

## The clock

`velo_clock_now_ns()` is a **monotonic** nanosecond reading (POSIX
`clock_gettime(CLOCK_MONOTONIC)`, Windows `QueryPerformanceCounter`) — steady and
never decreasing, for durations and deadlines, not wall-clock time. All timer
deadlines are computed against it, so a system clock change never affects when a
sleep fires.

## The registry: a per-scheduler min-heap

Each scheduler carries a binary min-heap of `(wake_ns, task)` entries inline in
`velo_scheduler_t` (`timers[]` + `timer_count`, bounded by
`VELO_CONFIG_MAX_TIMERS`; arming a full registry raises
`VELO_ERROR_TIMERS_FULL`). The soonest deadline is always at the root, so the
engine reads "time until the next timer" in O(1) and pops due timers in O(log n).
Like the IO waiter array it is **single-owner** — only the scheduler's own thread
touches it — so it needs no lock.

**Tie rule.** The heap orders by `(wake_ns, seq)`. `seq` is a per-scheduler
counter (`timer_seq`) taken at every arm, so timers with EQUAL deadlines fire in
ARM order, not heap order (a coarse clock such as Windows, or several `time.sleep(0ms)`
parks armed in one tick, produce such ties). A cancelled-and-re-armed timer takes
a NEW `seq`, i.e. goes to the back of its deadline's queue. The entry grew from 16
to 24 bytes for the field; no `limits.h` budget covers it.
`velo_scheduler_timer_arm_at` arms at an absolute `wake_ns` (what the unit pin
uses to force a tie).

Scheduler-facing operations (all in `timer.h`): `velo_scheduler_timer_drain`
(wake everything due), `velo_scheduler_has_timers`, and
`velo_scheduler_timer_ms_until_next`.

## Engine integration: staying alive and waking on time

The drain itself is easy; the subtlety is that the engine must not idle past a
pending timer. Three changes in `velo_engine_tick`:

1. **Drain at the top of every tick** (after inbound messages, before running the
   slice), so a due timer's task runs this slice alongside other ready work.
2. **Drain again inside the idle backoff** — a timer that comes due while the
   queue is empty wakes its task and breaks the backoff.
3. **Bound the blocking waits by the next deadline.** Previously a single-core
   engine *exited* the moment its queue drained, and a multicore core did an
   unbounded `cond_wait`. Now, while a timer is pending:
   - with IO pending, the `poll()` timeout is bounded by the next deadline;
   - single-core sleeps until the deadline (`velo_thread_sleep_ns`) instead of
     exiting;
   - multicore uses **`velo_cond_timedwait`** (added to `sync.h`) so the core
     also wakes on a cross-core enqueue, not just the timeout.

   The engine exits only when **both** the ready queue and the timer heap are
   empty. (A consequence: a program with an outstanding timer keeps its engine
   alive by design.)

The cond timeout is derived from the wall clock and is only a backoff *bound* —
the authoritative deadline is the monotonic `wake_ns` re-checked by the next
drain, so an early/spurious wake is harmless.

## Timeouts on waiting (Phase 2)

Two combined waits put a deadline on an event:

- **`velo_task_receive_timeout(self, ms)`** — block in `BLOCKED_RECEIVE` with a
  timer; wakes on a message or the deadline.
- **`VELO_TASK_IO_WAIT_TIMEOUT(self, fd, events, ms)`** — the `VELO_TASK_IO_WAIT`
  variant with a deadline; wakes on fd readiness or the deadline. (POSIX; stubbed
  on Windows like `VELO_TASK_IO_WAIT`.) **First language consumer: gitea #193**
  — `domain.velo`'s `sock_read(s, max, timeout=<duration>)`, in both backends.
  This primitive existed here, fully wired, with zero callers until then; no
  runtime change was needed to add the first one — see
  `docs/http-server-design.md`'s S1b-AS-LANDED note for how each backend
  stores the ONE new piece of per-task state a timed park like this needs (an
  armed absolute deadline, re-derived by wall clock on resume — the same
  idiom the mailbox-timeout callers below already use, not a read of
  `velo_task_timed_out`, which a bytecode VM's dispatch loop cannot reach
  from inside an opcode).

Each arms **both** registrations (the wait and a timer). Whichever fires first
wins the race and **eagerly cancels the loser** so it cannot also wake the
now-running task:

- the timer drain sets `timed_out` and calls `velo_scheduler_io_cancel`;
- the fd poll / message delivery clears `timed_out` and calls
  `velo_scheduler_timer_cancel`.

On resume the task calls **`velo_task_timed_out(self)`** (a zero-cost
`timed_out:1` bit in the header state word) to tell "timed out" from "event
arrived". Because cancellation is eager, a task never holds a stale registration
— no generation/epoch bookkeeping is needed, and at most one fd waiter and one
timer ever reference a task at once.

The same cancellation runs when a parked task is **terminated**
(`velo_task_signal` → the terminate path cancels both registrations before
re-queueing), so a `velo_task_sleep_ms` timer can no longer re-wake a task after
it has run its terminate label.

## Periodic tasks (Phase 3)

[`velo_periodic_t`](../include/velo/periodic.h)
([`periodic.c`](../src/velo/core/periodic.c)) is a ready-made task that invokes a
callback every `interval_ms`, parking on a `velo_task_sleep_ms` timer between
ticks. Init it, queue it (while `INIT`, so `queue_task` binds its home), and it
runs until the callback returns `false` or the task is terminated
(`velo_task_signal` → the terminate path cancels the pending timer, reusing the
Phase 2 cancellation):

```c
velo_periodic_t ticker;
velo_periodic_init(&ticker, 100, on_tick, ctx);   /* on_tick every ~100 ms */
velo_scheduler_queue_task(sched, &ticker.header);
```

It adds the one thing a naive `sleep_ms` loop gets wrong: **drift-free**
scheduling. The next deadline is `previous_deadline + interval` (absolute), not
`now + interval` measured after the tick, so the tick's own duration does not
accumulate lag; a deadline already missed is skipped rather than fired as a
catch-up burst. The callback may adjust `self->interval_ms` (applies from the
next tick). Worked example: [`tests/integration/test_periodic.c`](../tests/integration/test_periodic.c).

## Virtual time (gitea #13 S5)

An engine MODE (DEC-TEST-13 (a), docs/testing-dream.md 8.4): when every task
waits and the earliest thing that can wake one is a timer, the clock JUMPS to
that timer's deadline instead of the engine sleeping until it. A sleep, a
receive, select or socket timeout, a Domain deadline and a periodic tick then
cost no real time, and land on their exact instant, the same on every run and
on both backends. `velo --test` runs every test in it; `velo --virtual-time
prog.velo` runs a program in it, and an emitted native binary reads
`VELO_VIRTUAL_TIME` (1, true, yes, on), the option's environment spelling.

**The seam.** `velo_clock_now_ns` is the one clock every task-facing deadline
reads (the VM's opcodes, the emitted C, `cgsock.h`, `datetime.monotonic_ns`).
`velo_clock_set_virtual(true)` puts it, and `velo_clock_realtime_ns` with it,
on one virtual reading that starts at `VELO_CLOCK_VIRTUAL_START_NS`,
2000-01-01T00:00:00Z (DEC-TEST-39 (a)): both clocks read
equal, so `datetime.now()` prints the same instant every run. Off, the seam
costs one relaxed load of a word that is 0 and a branch. Runtime plumbing that
measures or bounds REAL time reads `velo_clock_host_ns` instead: the engine's
backoff naps and the stop drain's give-up, the report-request wait, a task's
CPU accounting, the stop-signal watcher, schedstats, the checker's timings,
the debugger shell's handshakes, the unix-connect retry, and the unique names
of a temporary file and a World's upper directory. Log lines stay on the
seam: under virtual time they are stamped from 2000-01-01, so a log reads the
same on every run.

**The jump.** It is the idle arm described above: the pairless single-core
engine with a pending timer and nothing else to wait on moves the clock to
`velo_scheduler_timer_next_ns` (the exact deadline, not the rounded
milliseconds) and drains it. The clock stands still while any task can run, so
a program that busy-waits on the clock (`while monotonic_ns() < t: yield`)
never sees it move. The stop drain jumps the same way for a cleanup parked on
its deadline; its own give-up stays real time.

**What holds the clock.** A job in flight (an offload such as a file
operation, an `@extern` call on the tier, a foreign producer's hold) finishes
in zero virtual time: while one is pending the engine polls it in 0.5 ms real
naps and never jumps past it. A wait on a REAL descriptor (a socket to a real
peer, a pipe) takes real time, and the clock advances by the
real time it took, capped at the next timer deadline, so a socket timeout
still fires, after real time (DEC-TEST-40 (a)). Before a jump the engine
re-checks its inbound lanes and resolved futures after reading "no job in
flight", as the idle exit does, so a job that ended in that window runs
before any timeout. Two waits do NOT hold the clock: a stop-signal listener
(a `select` on a signal channel with a timeout times out at once), and,
during a stop's cleanup drain, a cleanup's real descriptor wait (the drain
jumps to its timeout).

**One core.** Each scheduler has its own heap, so a jump is deterministic only
when one scheduler owns every timer. Virtual time runs the program on one
core: `--virtual-time --cores N` and `VELO_VIRTUAL_TIME` with `VELO_CORES=N`
say so on stderr, and `velo_lang_cluster_boot` clamps to one core whatever it
is asked (DEC-TEST-38 (a)). This is the TSan story too,
the one schedule exploration has (DEC-TEST-14): one scheduler thread jumps the
clock, and a dedicated tier thread only reads it, a relaxed atomic word that
only grows. A C embedder that turns it on for a multi-core engine gets no
jump on a paired scheduler of a multi-scheduler engine or one in a
termination group: its timers
never come due (a pair holder re-waits in real time, a member naps in 0.5 ms
steps). Under virtual time an await timeout on a hung `@extern` job never
fires either: the job holds the clock (DEC-TEST-40 (a)).

Pins: `test_virtual_clock_seam` (tests/unit/test_timer.c),
`test_virtual_time_jumps_to_each_deadline` and
`test_virtual_time_holds_while_a_job_is_in_flight`
(tests/integration/test_timer_sleep.c), the `emit_exe_virtual_time_*` and
`emit_exe_test_*virtual_time` system rows (tests/system/virtual_time.velo).

## Out of scope (future)

- The `#16` cooperative watchdog will consume `velo_clock_now_ns` for per-task
  CPU-time accounting.
