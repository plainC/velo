<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Benchmark method: phases, warm-up, time-based batches

gitea #1032. How `bench/bench_lang_eval.c` measures, and what its readers
(`tools/bench_report.sh`, `tools/idle_bench.sh`, the release reports, the
loop board's `/bench` page) can and cannot compare. This is **bench method 2**;
method 1 is everything before it. **Method-1 and method-2 numbers are never
compared**: method 2 is a new baseline.

## Method 1 and what was wrong with it

Each row ran a fixed COUNT of runs (`ack` 50, compute 300, trivial 5000) and
printed one mean per backend. Every run was a whole engine life: the VM's
`velo_lang_vm_run` and the native driver's `velo_cg_run_task` each create a
scheduler, boot the single-core cluster, run `main`, settle, join and destroy.
So:

1. **Every run paid engine boot and shutdown.** Row 3 (`return 1`) is that
   floor: about 2.0 us on the Linux desktop, about 5.6 us on the M6 mini. A
   row whose work is a few microseconds (row 1 native, 2.7 us) measured mostly
   the floor, and the floor is exactly what differs most between the boxes.
2. **Windows were short and count-based.** `ack(3,5)` native was 50 runs,
   0.6 ms on Linux and about 9 ms on the Mac: inside the CPU frequency ramp
   and, on the Mac, inside the E-core to P-core migration (MACL3 measured
   bimodal 1.6-2x noise).
3. **No warm-up and one mean.** Cold first runs were averaged in, and there
   was no spread within a trial: the only noise figure was the run-to-run
   spread across whole trials.

What method 1 already did right and method 2 keeps: the front end is timed
apart (first check; best of 7 check and bytecode compile), on the program as
written, not on the harness's wrapper (every row's program is loaded as `velo`
loads a file: the module loader, the prelude included);
native compile and link is reported
apart; and native process start is outside the timing (the program times
itself).

## Phases

Each phase is its own figure; none is folded into another.

| Phase | What | Where it is printed |
| --- | --- | --- |
| process start | exec to the first instruction of `main` | `process start` section (harness = the VM's process) and each native row's `(process: start X us, exit Y us)` |
| process exit | the last instruction of `main` to the parent's `waitpid` | same lines |
| engine boot | `velo_scheduler_create`, then the single-core `velo_lang_cluster_boot` and `velo_worker_attach` | `engine phases` section, with its sub-steps |
| engine run | queueing one trivial C task and `velo_engine_run` to its idle exit | `engine phases` |
| engine shutdown | settle, `velo_lang_cluster_shutdown_join` (engine destroy), `velo_scheduler_destroy` | `engine phases`, with its sub-steps |
| per-run floor | one whole engine life of a trivial program (boot, one entry task, shutdown), per backend | row 3, its `floor` lines |
| steady state | the row's program, many times, inside one engine | every other row |

The engine phases are the runtime's own calls, the ones both backends make
(`vm.c`'s and `cg_engine.c`'s boot), timed one phase at a time over 64 engine
lives in the harness's process, after discarded ones (at least 16, and for
at least the warm-up time: on the M6 mini the first lives of a run ran at
about twice the time, on a cold core), on the runtime's
nanosecond clock (`velo_clock_now_ns`; macOS's `CLOCK_MONOTONIC` ticks in
whole microseconds). Nothing in the runtime is instrumented: the sub-steps
below the boot are timed by calling the same primitive on its own, each in
its own loop: the wakeup pipe (`pipe2` on Linux; `pipe` plus four `fcntl` on
macOS, as `io.c` makes it) and its close, a scheduler thread's spawn and
join, and a first-touch heap mapping. A single-core engine creates no thread,
and its I/O backend is `poll(2)` over that wakeup pipe (no epoll or kqueue
object exists to set up), so the thread row says what `--cores N` adds per
core. The timer registry is zeroed inside `velo_scheduler_create` and has no
cost of its own; the fd-table grow in the cluster boot is a no-op after the
first boot of a process.

## Steady state

**One engine, many runs.** Each row's program is a file in `bench/programs/`
whose entry task is `bench_main`. A size the harness varies, or a fixture
path, is a `@param` (`const N: int = @param("n", 1000)`) the harness sets as
`velo --param` would (the files have no `main`; only the harness runs them). The harness
appends a fixed wrapper (`BENCH_WRAPPER`) whose `main` calls
`bench_main()` K times in a loop, K being the program's one argument, in
decimal (`sys.args()[0]` through `int()`, read once before the loop, so its
cost is the same at any K; the harness sets that argument). One
batch is ONE engine life running K calls; the per-run figure is the batch time
over K. The VM column runs the batch through `velo_lang_vm_run`, the native
column's self-timing driver through `velo_cg_run_task`, so both backends run
the identical wrapped program, and the result check compares the last call's
value.

Why a call, K as an argument, and an opaque call (each measured while building
this):

- **Not a spawn per run.** A spawned child's call tree is compiled for a
  spawned tree (every task threads a fault slot), which made native
  ackermann 4x slower: the wrapper would have measured a different program.
- **Not `main(args: str)` for K.** An `args` parameter hands the program an
  arena, and every task it calls takes it as a parameter. `sys.args()` is
  called by `main` alone and changes no other task's lowering.
- **The call is opaque in the native column.** A loop-invariant call of a
  body the C compiler proves const is hoisted out of the loop: the mandelbrot
  row read 0.00 us. `c_make_call_opaque` routes every direct call of
  `bench_main` in the generated C through a `volatile` function pointer, which
  no compiler sees through; a body lowered as a coroutine (one that parks) is
  reached through the scheduler and is left alone. A body the compiler folds
  to a constant on its own (row 1, 2000 constant additions) still runs in
  about a nanosecond: its calibration stops at `BENCH_MAX_K` (10^7) and the
  line says the work was folded away. Method 1 showed that row's engine floor.

What the loop changes against a lone `main`: `bench_main` is lowered as a
called task, not as the entry task. Natively a called task marks the
caller's arena on entry and rewinds it on return, so each run reuses the
memory the previous one used (warm), where a method-1 run started from a
fresh task arena. Where the body can fault (rows 7 and A2, for instance) the
called `bench_main` threads a fault slot (`velo_error_code_t *`) the entry
task did not. One indirect call (native) or one VM call per run is the only
other per-run overhead. What is left of the engine: one boot plus one
shutdown per batch, divided by K; a batch is about 20 ms (the calibration
batch reached the target; a warmed batch can come in a little under it) and
the floor is a few microseconds, so that bias is below 0.05 % and is not
subtracted.

Row 3 is about the per-run cost itself, so it has no steady state: its batch
is K whole engine lives of the wrapped `return 1` with zero calls each (`F`
mode). That is the floor a program pays once, beside the steady figures.

**Calibration and warm-up (the rule).** Start at `K = 1`. Run a batch; while
it is shorter than the batch target (`VELO_BENCH_MIN_MS / VELO_BENCH_BATCHES`,
default 200 ms / 10 = 20 ms), scale `K` by `1.25 x target / batch`, at least
2x and at most 100x, and run again. Every calibration batch is warm-up and is
discarded. Then keep running discarded batches at the final `K` until warm-up
has lasted at least `VELO_BENCH_WARM_MS` (50 ms) AND the last two per-run
times agree within 5 %, or 20 warm batches have run. Then measure
`VELO_BENCH_BATCHES` (10) batches at that fixed `K`.

**Time-based duration.** The measured part is at least `VELO_BENCH_MIN_MS`
(200 ms) per backend per row, because each of the 10 batches is at least 20 ms.
A row whose single iteration is longer than a batch target runs `K = 1` and
its 10 batches take 10 iterations' time.

**Statistics.** Per row and backend: the **median** and the **min** of the 10
per-run times, and the **CV** (sample standard deviation over mean, in
percent) as the spread. The median is the figure to read; the min is the best
case; a CV above about 3 % on an idle box says the row is not steady (a
frequency step, a migration, a GC-like pause in the program) and its median
should be read with that.

**Quick mode** (`--quick`, or `VELO_BENCH_QUICK=1`): `K = 1`, no warm-up, one
batch, no process-start probes, two engine-phase samples, scaling suite at one
run per size. It is what
the ladder's `bench_lang_eval_runs` case runs: it checks the exit status only,
so it needs every program run once on each backend, not a measurement.

The wrapper's count is a builtin row rather than a host `@extern`, so a row
needs the VM's `@extern` support (libffi) only when its own program does (rows
17 and 18), and an MSVC build, whose image exports only the stdlib's host
`@extern`s (`cmake/VeloHostExports.cmake`), runs every row.

Knobs: `VELO_BENCH_MIN_MS`, `VELO_BENCH_WARM_MS`, `VELO_BENCH_BATCHES`,
`VELO_BENCH_QUICK`; `VELO_BENCH_CC` replaces the compiler of the native column
(the clang comparison in Results; one compiler path or name, no flags, as
`velo --emit-exe`'s `VELO_CC`); `--only <prefix>` runs only the rows whose title
starts with it (`--only 5.` is the ackermann row).

## Daemon mode

`bench/bench_daemon.c`, POSIX only, printed after the process-start section.
It starts a daemon of the velo binary built beside the harness
(`VELO_BENCH_VELO` overrides the path) under a throwaway runtime directory
(docs/daemon-design.md) and times whole requests, end to end, for two
programs: a trivial one and one whose front end imports six stdlib modules.
Five figures each: the direct `velo prog.velo` process; the `velo --attach`
client process (what a ladder through the daemon pays); the `veloattach`
process (the small client beside velo, when it is there); and the client
half inside the harness (the floor under any client), with the program cache
warm, and uncached (`--log-level=warning` is an option the daemon does not
cache, so the request takes the uncached path: a fork of the daemon running
the whole main path). Three requests are discarded, then 20 sampled; median
and min. In quick mode each figure is one request. A failed request (or a
daemon that does not start) fails the harness: in quick mode, the ladder's
check that the daemon serves. On Linux the daemon dies with the harness. The lines end
in `us`, so `rows.tsv` and `bench_report.sh` read them as any other row.

Measured 2026-11-21, median us: the Linux desktop (32 threads, loaded, load
14 to 21) and the Mac mini (12 cores, load 2 to 4):

| program, figure | Linux Debug | Linux Release | Mac Debug | Mac Release |
| --- | --- | --- | --- | --- |
| trivial, `velo prog.velo` | 2585 | 2751 | 2803 | 2688 |
| trivial, `velo --attach` | 1979 | 2069 | 2681 | 2704 |
| trivial, `veloattach` | 572 | 690 | 1251 | 1241 |
| trivial, client half, warm | 349 | 447 | 448 | 439 |
| trivial, client half, uncached | 1511 | 1525 | 1098 | 960 |
| stdlib imports, `velo prog.velo` | 176372 | 95597 | 152071 | 51292 |
| stdlib imports, `velo --attach` | 6486 | 7816 | 4070 | 4015 |
| stdlib imports, `veloattach` | 5977 | 5915 | 2583 | 2491 |
| stdlib imports, client half, warm | 5217 | 5569 | 1730 | 1652 |
| stdlib imports, client half, uncached | 186271 | 91254 | 150296 | 49455 |

On Linux the two velo columns are lower than from a shell: the harness's
constructor sets `OPENBLAS_NUM_THREADS` (`tensoraccel.c`), its children
inherit it and skip the accel re-exec a shell's velo pays (a trivial program
from a clean environment: 9.5 ms direct, 9.8 ms `--attach`, 1.3 ms
`veloattach`, Release; docs/daemon-design.md, "The small client").

The warm request of the larger program costs more than the trivial one's:
its program process holds the front end's memory, which each run's fork
copies the page tables of. "Uncached" is the cold path: a request the cache
does not serve costs what a direct run costs. The Mac has no accel re-exec
(Accelerate needs no thread pin), so its velo columns are what a shell pays;
there the small client saves its process start (1.2 ms against 2.7 ms) and
the warm cache turns 51 ms (Release) or 152 ms (Debug) of front end into 2.5
ms.

## Output and readers

The printed shape per row (row 3 prints `VM floor` / `native floor` lines
instead):

```
5. ackermann ack(3,5) (recursion + if)
  bytecode VM : median   917.01 us/run  min   915.20 us/run  cv  0.3%  (K=22 x 10)
                (first check 41.0 us; best of 7: check 30.1 us, bytecode compile 9.8 us)
  native C    : median    12.31 us/run  min    12.29 us/run  cv  0.2%  (K=1625 x 10)
                (process: start 180.0 us, exit 36.0 us; compile+link 105 ms, -O2, /usr/bin/cc)
  C speedup   :  74.49x vs VM (medians)
```

- `tools/idle_bench.sh` lifts every number followed by a time unit into
  `rows.tsv`, keyed by the line with its numbers masked, min of the trials.
  Its parsing is unchanged: the median and the min are each a row, the CV
  (`%`) and `K` are not time rows and are never judged. The steady lines
  have new keys, so the first method-2 run reports them as new, the new
  baseline. Two kinds of line keep their method-1 keys and move ONCE at the
  method boundary: the front-end line (same figures, now on the unwrapped
  program as before, so it moves only by noise) and the S1-S5 scaling lines
  (each size's runs now share one engine life, so they drop by the engine
  floor). The engine-phase, primitive and process-start lines end in `us`, so
  they are judged rows too, and the noisiest ones (thread spawn, process
  start) can move past 10 % between idle runs. The board reads the same
  `rows.tsv` and `summary.md`, so it needs no change. **The 10 % noise
  threshold stays** until idle method-2 runs show the between-run spread of
  the medians (Results); lowering it is a separate decision on that data.
- `tools/bench_report.sh` renders the raw output verbatim. Its `--baseline`
  delta compares `bench_lang_eval` only when both sides print the same
  `bench method:` line; otherwise it prints that the runs use different
  methods and are not compared.
- Release reports up to 0.1.3 are method 1. A method-2 report says
  `bench method: 2` in `bench_lang_eval`'s raw output.
- The A1-A4 floor-amortized rows and the S1-S5 size-scaling suite stay. A1-A4
  run through the same batches (their figure is per kernel); S1-S5 keep their
  fixed run counts (they read growth across sizes, not a steady time), now all
  inside one engine life per size, one run per size in quick mode.

## Ladder and CI cost

`bench_lang_eval_runs` runs `bench_lang_eval --quick`: each program once per
backend, as before, and the per-row native compile stays the dominant cost.
The full method-2 run is longer than method 1 (each row at least 200 ms per
backend plus warm-up) and belongs only to `bench_report.sh` and
`idle_bench.sh` on an idle box. The ladder never reads a number from it.

## Results

Taken 2026-11-20 with Release harnesses (`-DVELO_BUILD_BENCH=ON`), never from
a ladder log. m1 = method 1 (the harness before this change), m2 = method 2.
Times are us per run (per kernel for A1-A4); "CV between" is the spread of a
row's figure across whole trials, "CV in run" the spread of the 10 batches
inside one trial (mean over the trials).

- **Mac** (M6 mini, lane l2, `macos_qos` foreground role, `macos_cage`): m1 is
  MACL3's 10 role trials (`macl3/res/role`), m2 four trials of the final
  harness, every trial with no Mac ladder slot active before or after (a fifth
  run that overlapped a ladder was discarded).
- **Linux** (32-thread desktop, `taskset -c 2,4`): m1 is the idle run
  `idle-bench/os3c-20261119` (3 trials, load 1.2). m2 is three trials on a
  LOADED box (load 9-16, other lanes running), interleaved with three m1
  trials on the same CPUs at the same time: under that load m1 spread 16.2 %
  median between trials and m2 18.7 %, so the Linux m2 medians below are not
  idle figures. No idle window came this evening (other lanes'
  ladders kept the box busy): the idle Linux m2 run is
  `tools/idle_bench.sh --wait-idle --steps bench_lang_eval --cpus 2,4`.

### Noise

| | m1 CV between trials, median (max) | m2 CV between trials, median (max) | m2 CV in run, median |
| --- | --- | --- | --- |
| Mac, 80 rows | 3.5 % (19.9 %) | 0.9 % (8.7 %) | 0.5 % |
| Linux, loaded box, interleaved | 16.2 % (33.8 %) | 18.7 % (45.4 %) | 3.5 % |

On the Mac the method takes the run-to-run spread from 3.5 % to 0.9 % and
removes the bimodal rows (ackermann native 162.9 us at 18.2 % CV becomes
75.3 us at 0.6 %; rows 11, 12, 23, 24, 27 at 17-20 % become 0.1-8.4 %). The
largest m2 spreads left are rows 8 and 27 native (8.7 %, 8.4 %) and 30 VM
(5.9 %), which also spread inside a run. Under load neither method is steady;
the in-run CV (3.5 % median) is what a reader of one loaded run can see.

### Core tiers on macOS

An Apple M6 reports three core tiers (`hw.nperflevels: 3`: Super, Performance,
Efficiency), and a cache-heavy loop runs about 30% slower on Performance than
on Super; macOS has no affinity, and QoS is a hint, not a placement.
`bench_lang_eval` sets `QOS_CLASS_USER_INTERACTIVE` on its own main thread and
on the main thread of the native column's driver, because a child process takes
no class from its parent (`tools/macos_qos.c`, which `bench_report.sh` wraps
around every bench, sets the process's task role, a separate thing). The daemon
section's children are started at their own default class. Compare Mac runs
only from an otherwise idle box, interleaved.

### Boot, shutdown and process start, per box

Median us (the min in brackets), 64 engine lives after the warm-up; Linux on
the loaded box, so read its phases as an upper bound.

| phase | Linux | Mac |
| --- | --- | --- |
| boot: scheduler create (incl. the wakeup pipe) | 0.58 (0.40) | 1.26 (1.08) |
| boot: cluster boot + worker attach | 0.09 (0.08) | 0.05 (0.00) |
| run: queue + run one trivial task | 0.16 (0.14) | 0.05 (0.04) |
| shutdown: settle + cluster join | 0.09 (0.07) | 0.05 (0.00) |
| shutdown: scheduler destroy (incl. the pipe's close) | 0.54 (0.46) | 0.49 (0.42) |
| boot + shutdown | 1.34 (1.03) | 1.86 (1.58) |
| primitive: wakeup pipe create + close | 0.89 (0.70) | 1.50 (1.46) |
| primitive: thread spawn + join | 9.31 (7.07) | 9.21 (7.25) |
| primitive: map + first touch + unmap 256 KiB | 31.87 (24.92) | 7.11 (6.83) |
| per-run floor, row 3 native (one engine life) | 2.24 | 2.70 |
| per-run floor, row 3 VM | 2.58 | 3.04 |
| process start, native program (exec to main) | about 150 | about 1950 |
| process exit, native program (main to waitpid) | about 35 | about 177 |
| process start, the harness (VM's process) | 1926 (1297) | 2008 (1951) |

What the Mac pays for:

- **Process start, not engine boot.** An emitted native program reaches
  `main` in about 1.95 ms on the Mac against about 0.15 ms on Linux (13x), and
  exits in 177 us against 35 us. The harness, which links OpenBLAS on Linux,
  starts in about 2 ms on both.
- **The engine's own boot and shutdown are close**: 1.86 us against 1.34 us.
  The one step the Mac pays more for is `velo_scheduler_create`, and its
  primitive is the wakeup pipe (1.50 us against 0.89 us: `pipe` plus four
  `fcntl` against one `pipe2`). Thread spawn and join cost the same on both
  boxes (about 9 us); a first touch of fresh memory is 4x cheaper on the Mac
  (16 KiB pages).
- **Method 1's Mac floor was mostly the cold core.** Row 3 measured 5.4-5.6 us
  per run on the Mac in m1; warmed, the same whole engine life is 2.70 us
  native and 3.04 us VM, against 2.24 and 2.58 on Linux under load (2.02 and
  2.31 idle in m1).

### Native ackermann, compiler against CPU

Row 5, `ack(3,5)`, native column, median of the 10 batches:

| box, compiler of the emitted C | us/run | process start |
| --- | --- | --- |
| Linux, gcc 15.2 -O2 | 11.78, 12.29 (two runs) | about 150 us |
| Linux, clang 21 -O2 (`VELO_BENCH_CC=clang-21`, same CPUs, interleaved) | 33.34, 34.55 | about 1.1 ms |
| Mac, Apple clang -O2 | 75.3 (4 trials, 0.6 % CV) | about 1.95 ms |

On the same Linux CPU clang's code is 2.8x slower than gcc's: the compiler
half of the hypothesis holds. The emitted C already spells the tail call as a
loop, so the difference is what each compiler makes of the remaining
recursion (not analysed here). The Mac is a further 2.2x over clang on Linux,
the CPU and Apple's toolchain together. The VM column (the harness, built by
each box's own compiler) runs row 5 in 0.79 ms on the Mac against 0.92 ms on
Linux (idle m1), so the interpreter is not where the Mac loses. A clang link
also starts the program slower on Linux (about 1.1 ms against 0.15 ms).

### Before and after, per row

| row | | Linux m1 (idle) | m1 CV | Linux m2 median (loaded) | in-run CV | Mac m1 | m1 CV | Mac m2 median | m2 CV between | in-run CV |
|---|---|---|---|---|---|---|---|---|---|---|
| 1 | C | 2.34 | 13.6% | 0.00 | 5.1% | 7.87 | 7.2% | 0.00 | 0.0% | 3.9% |
| 1 | VM | 16.05 | 14.4% | 13.00 | 2.8% | 10.40 | 6.2% | 6.85 | 0.4% | 0.4% |
| 2 | C | 10.63 | 1.5% | 13.42 | 1.4% | 21.89 | 3.0% | 6.12 | 2.6% | 1.2% |
| 2 | VM | 427.57 | 2.0% | 700.15 | 1.8% | 402.26 | 2.8% | 340.14 | 1.3% | 1.1% |
| 3 | C | 2.02 | 0.8% | 2.24 | 2.6% | 5.63 | 3.3% | 2.70 | 0.2% | 0.2% |
| 3 | VM | 2.31 | 1.3% | 2.58 | 10.5% | 5.38 | 2.1% | 3.04 | 0.3% | 0.1% |
| 4 | C | 5.19 | 0.3% | 2.26 | 1.7% | 12.16 | 1.5% | 0.81 | 1.6% | 0.9% |
| 4 | VM | 6.59 | 1.7% | 3.00 | 5.8% | 10.70 | 2.4% | 2.26 | 1.5% | 0.5% |
| 5 | C | 12.93 | 2.1% | 11.35 | 9.4% | 162.92 | 18.2% | 75.19 | 0.6% | 0.5% |
| 5 | VM | 924.45 | 0.5% | 1437.50 | 1.1% | 944.55 | 2.6% | 786.21 | 1.4% | 1.6% |
| 6 | C | 5.89 | 0.5% | 3.13 | 2.8% | 34.56 | 8.9% | 8.41 | 1.7% | 0.7% |
| 6 | VM | 516.22 | 0.8% | 461.90 | 2.0% | 716.87 | 3.7% | 410.36 | 0.7% | 0.8% |
| 7 | C | 40.73 | 0.2% | 41.70 | 1.1% | 72.90 | 7.5% | 22.93 | 0.7% | 0.0% |
| 7 | VM | 1451.13 | 0.2% | 1349.46 | 3.5% | 1651.89 | 4.2% | 1169.19 | 0.6% | 0.5% |
| 8 | C | 568.65 | 0.2% | 864.21 | 5.2% | 724.83 | 6.6% | 250.34 | 8.7% | 10.2% |
| 8 | VM | 12364.51 | 1.0% | 11179.85 | 4.5% | 13278.93 | 0.7% | 12578.30 | 1.0% | 0.4% |
| 9 | C | 22.09 | 6.2% | 20.41 | 8.2% | 89.52 | 6.2% | 28.57 | 1.7% | 1.4% |
| 9 | VM | 917.93 | 0.8% | 863.78 | 6.8% | 1251.98 | 2.2% | 776.81 | 1.2% | 0.9% |
| 10 | C | 6.70 | 5.5% | 5.17 | 12.1% | 21.42 | 6.3% | 3.05 | 1.3% | 0.5% |
| 10 | VM | 38.21 | 0.7% | 34.60 | 15.8% | 73.64 | 2.7% | 22.40 | 0.9% | 0.6% |
| 11 | C | 5.57 | 1.4% | 4.86 | 14.4% | 24.89 | 17.6% | 4.60 | 0.1% | 0.1% |
| 11 | VM | 396.18 | 0.6% | 593.26 | 15.6% | 533.14 | 3.5% | 258.60 | 1.7% | 0.8% |
| 12 | C | 7.72 | 1.5% | 5.16 | 10.4% | 22.83 | 19.9% | 3.11 | 1.2% | 0.8% |
| 12 | VM | 42.27 | 0.5% | 36.85 | 4.2% | 95.56 | 10.2% | 31.41 | 0.9% | 0.5% |
| 13 | C | 6.15 | 0.2% | 5.09 | 17.8% | 22.20 | 9.3% | 3.25 | 1.5% | 0.9% |
| 13 | VM | 51.30 | 0.5% | 47.59 | 12.2% | 103.98 | 11.1% | 33.29 | 1.5% | 0.8% |
| 14 | C | 8.57 | 1.5% | 6.05 | 4.9% | 35.50 | 9.6% | 10.54 | 0.3% | 0.5% |
| 14 | VM | 423.25 | 1.0% | 418.42 | 20.3% | 639.96 | 3.5% | 325.94 | 0.9% | 0.5% |
| 15 | C | 8.30 | 0.7% | 7.16 | 4.9% | 19.66 | 4.7% | 4.30 | 0.2% | 0.2% |
| 15 | VM | 38.83 | 0.2% | 35.28 | 6.1% | 68.58 | 2.6% | 24.62 | 2.0% | 1.1% |
| 16 | C | 15.79 | 1.6% | 21.68 | 9.7% | 55.93 | 5.2% | 17.07 | 1.4% | 1.2% |
| 16 | VM | 92.67 | 0.4% | 96.30 | 17.7% | 170.06 | 2.8% | 62.52 | 0.6% | 0.5% |
| 17 | C | 799.29 | 0.2% | 844.43 | 6.6% | 6027.25 | 1.4% | 3235.86 | 0.9% | 1.7% |
| 17 | VM | 1269.11 | 0.4% | 1429.55 | 9.1% | 4937.22 | 2.1% | 3675.63 | 0.6% | 1.0% |
| 18 | C | 17308.20 | 0.4% | 26018.12 | 1.2% | 25855.36 | 1.5% | 21740.29 | 0.5% | 5.3% |
| 18 | VM | 17562.95 | 0.4% | 18228.21 | 0.8% | 18893.86 | 0.7% | 18510.62 | 0.9% | 0.6% |
| 19 | C | 11701.44 | 0.1% | 11728.53 | 6.5% | 17295.77 | 7.9% | 9669.02 | 0.5% | 0.4% |
| 19 | VM | 21296.18 | 0.2% | 22369.42 | 7.7% | 19710.23 | 0.6% | 19789.25 | 1.1% | 0.5% |
| 20 | C | 12451.88 | 0.7% | 13094.98 | 3.0% | 17564.10 | 2.9% | 10263.67 | 0.4% | 0.3% |
| 20 | VM | 22691.21 | 0.4% | 23108.24 | 2.3% | 21506.90 | 0.6% | 21796.29 | 1.1% | 0.6% |
| 21 | C | 770.49 | 0.5% | 791.45 | 1.8% | 1464.21 | 1.3% | 739.01 | 0.8% | 0.9% |
| 21 | VM | 12760.15 | 1.1% | 12493.96 | 6.5% | 10610.94 | 0.7% | 10985.81 | 0.8% | 0.4% |
| 22 | C | 409.91 | 0.6% | 567.97 | 5.9% | 686.64 | 2.0% | 354.26 | 0.1% | 0.1% |
| 22 | VM | 659.42 | 0.5% | 692.40 | 9.1% | 822.96 | 1.2% | 685.01 | 1.9% | 0.6% |
| 23 | C | 15.38 | 0.4% | 22.67 | 1.8% | 48.10 | 17.9% | 13.49 | 0.6% | 0.2% |
| 23 | VM | 509.41 | 0.8% | 739.94 | 8.3% | 429.37 | 4.6% | 352.45 | 2.4% | 1.0% |
| 24 | C | 107.58 | 3.6% | 76.49 | 4.4% | 258.16 | 16.6% | 85.22 | 0.7% | 0.7% |
| 24 | VM | 4176.60 | 0.9% | 3978.23 | 8.4% | 9021.44 | 7.2% | 5368.88 | 0.5% | 0.4% |
| 25 | C | 285.95 | 0.7% | 218.24 | 4.3% | 526.78 | 10.4% | 107.44 | 1.0% | 4.1% |
| 25 | VM | 1779.27 | 0.5% | 1754.98 | 9.6% | 2386.66 | 5.5% | 1072.47 | 1.8% | 0.5% |
| 26 | C | 231.15 | 1.9% | 147.17 | 2.8% | 487.34 | 8.0% | 80.84 | 1.8% | 2.1% |
| 26 | VM | 1037.81 | 0.9% | 995.02 | 2.0% | 1703.22 | 2.0% | 758.50 | 0.7% | 0.7% |
| 27 | C | 196.79 | 7.8% | 138.64 | 1.2% | 380.58 | 18.2% | 138.55 | 8.4% | 7.2% |
| 27 | VM | 4133.19 | 0.3% | 8113.76 | 0.4% | 8871.34 | 3.0% | 5405.14 | 0.5% | 0.5% |
| 28 | C | 260.19 | 0.2% | 219.64 | 1.9% | 612.54 | 7.6% | 157.29 | 4.0% | 2.5% |
| 28 | VM | 1492.92 | 1.2% | 1688.50 | 1.7% | 2389.84 | 3.4% | 1127.12 | 0.6% | 0.3% |
| 29 | C | 1846.10 | 0.2% | 1897.61 | 0.8% | 4429.68 | 4.6% | 2005.49 | 0.1% | 0.1% |
| 29 | VM | 15276.78 | 0.6% | 15933.14 | 3.6% | 14205.36 | 5.6% | 10251.47 | 2.9% | 0.3% |
| 30 | C | 474.36 | 0.4% | 481.66 | 2.6% | 1219.46 | 6.1% | 505.62 | 0.0% | 0.1% |
| 30 | VM | 3711.17 | 0.1% | 3765.02 | 0.8% | 3956.26 | 8.3% | 2671.41 | 5.9% | 1.0% |
| 31 | C | 270.48 | 1.2% | 279.88 | 6.1% | 501.28 | 8.4% | 92.14 | 0.3% | 1.0% |
| 31 | VM | 951.07 | 0.3% | 895.47 | 0.7% | 1700.96 | 4.9% | 805.05 | 0.7% | 0.3% |
| 32 | C | 4214.68 | 0.0% | 4462.03 | 0.3% | 9394.26 | 3.2% | 5440.55 | 0.0% | 0.0% |
| 32 | VM | 41072.59 | 0.2% | 42429.68 | 5.8% | 37080.22 | 2.7% | 32703.65 | 4.7% | 1.3% |
| 33 | C | 2117.02 | 0.1% | 2250.06 | 0.3% | 6489.16 | 1.7% | 3348.40 | 0.0% | 0.0% |
| 33 | VM | 52437.46 | 0.3% | 48815.57 | 2.9% | 43105.90 | 5.0% | 43555.88 | 0.2% | 0.3% |
| 34 | C | 3300.41 | 0.3% | 3521.03 | 0.7% | 3976.43 | 1.7% | 2912.20 | 1.1% | 0.7% |
| 34 | VM | 20237.17 | 0.4% | 19806.76 | 1.4% | 16629.73 | 1.0% | 16847.56 | 0.6% | 0.2% |
| 35 | C | 1947.51 | 0.4% | 2128.01 | 15.0% | 2557.90 | 3.7% | 1521.49 | 6.1% | 0.8% |
| 35 | VM | 8621.45 | 0.6% | 8760.92 | 2.7% | 6360.76 | 1.3% | 6447.77 | 0.2% | 0.2% |
| 36 | C | - | - | 21304.61 | 3.0% | 13938.44 | 1.2% | 9445.12 | 1.4% | 1.3% |
| 36 | VM | - | - | 83594.88 | 6.6% | 67335.10 | 1.2% | 67622.62 | 0.2% | 0.3% |
| A1 | C | 0.25 | 0.0% | 0.26 | 0.6% | 0.64 | 2.7% | 0.29 | 0.0% | 0.0% |
| A1 | VM | 2.15 | 0.1% | 2.24 | 3.9% | 1.64 | 1.4% | 1.65 | 3.3% | 0.2% |
| A2 | C | 2.18 | 0.2% | 2.21 | 1.2% | 5.79 | 9.9% | 3.33 | 4.8% | 2.3% |
| A2 | VM | 103.82 | 0.7% | 102.03 | 0.5% | 86.93 | 1.6% | 87.75 | 1.2% | 0.2% |
| A3 | C | 0.12 | 0.0% | 0.12 | 0.4% | 0.23 | 3.0% | 0.09 | 0.0% | 0.0% |
| A3 | VM | 3.77 | 0.3% | 3.34 | 1.1% | 3.37 | 1.3% | 3.19 | 3.1% | 0.5% |
| A4 | C | 0.06 | 0.0% | 0.06 | 1.7% | 0.19 | 11.6% | 0.08 | 1.6% | 1.4% |
| A4 | VM | 4.28 | 0.5% | 4.05 | 1.0% | 4.25 | 2.1% | 3.20 | 1.9% | 0.5% |
