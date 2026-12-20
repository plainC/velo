<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Release benchmark reports

Layout, one directory per release:

```
docs/reports/
  README.md          <- this file
  0.1.0/
    report.md         <- the report itself
    raw/               <- each bench binary's raw stdout, unmodified
      bench_lang_eval.txt
      bench_lang_eval.txt.stderr
      bench_ptrie.txt
      bench_ptrie.txt.stderr
      bench_task_park.txt
      bench_task_park.txt.stderr
      ldd.txt          <- `ldd` output on the `velo` binary (libc linkage)
  0.2.0/
    ...
```

A new release gets a new `<version>/` directory. Nothing here is ever
overwritten in place across releases — a directory belongs to the release
named on it, permanently, the same way a git tag does.

## How a report is produced

**`tools/bench_report.sh`** is the ONE tool that produces `report.md` and
`raw/`. It is NOT part of the ladder and asserts nothing — it gathers the
environment preamble the release process needs (see below), runs every
`bench_*` binary it finds in a build directory, and writes their raw output
next to a table of what the box was. See the script's own header for the
full flag/exit-code contract; the short version:

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build build-rel -j8
tools/bench_report.sh --build-dir build-rel --out docs/reports/0.1.0 --cpus 2,4
```

**Pin the bench binaries** (`--cpus <list>`, or `VELO_BENCH_CPUS`; from
0.1.3 a release uses `--cpus 2,4` on the desktop, two physical cores of one
CCD with CPU 0 left to interrupts). Measured on that box, unpinned rows spread
about 9% run to run (41 of 92 over 10%) and pinned ones 1-2%. Give at least two
physical cores: a row with a second thread pinned to a single CPU measures
the time slice, not the code. The benches that sweep their own thread or
scheduler counts stay unpinned, the list is a preamble row, and a Delta
against a baseline pinned differently says so. `tools/release_report.sh` and
`tools/idle_bench.sh` take the same `--cpus`.

**The rule that matters most: a report that goes into this directory is
produced on an IDLE box, in a Release build, WITHOUT `--trial`.** Numbers
gathered under contention (another build running, a live review, a busy
CI runner) are not comparable release-to-release and must never be checked
in here. `--trial` exists for exactly that situation — pass it and the
report's own title says `TRIAL RUN (box not idle: load N)` so nobody mistakes
a sanity-check run for the real thing; a trial report belongs in a scratch
directory (see CLAUDE.md's scratch-root rule), never under `docs/reports/`.

**A release report runs on a clean tree.** Its `Git hash` row must read
`clean`, so nothing may sit in the checkout but the report's own `--out`
directory: no build log, no redirected output, no notes. The tools keep their
own progress log outside the tree (`$VELO_SCRATCH/bench_report/`;
`tools/bench_report.py` falls back to the system's temporary directory), so
never redirect their output into the checkout. When the row reads `DIRTY` it
names the first paths that made it so, and the run warns before the benches
start. A cache size the platform does not report reads `n/a` with the reason
(an Apple silicon Mac has no L3); `?` is a reading that failed.

Why Release and not Debug: `bench_lang_eval`'s VM column is interpreted
either way, but its native-C column always compiles the generated program at
`-O2` regardless of the harness's own build type (see that file's own
header) — running the *harness itself* as a Debug build only slows the parts
of the comparison that are not meant to be measured (engine spin-up, VM
dispatch overhead already dominated by -O0), and Release is what a released
binary actually ships as.

## What the `bench_*` binaries measure

**`bench_lang_eval` changed its method after 0.1.3 (bench method 2,
`docs/bench-method.md`)**: boot and shutdown are their own section, and every
row is a steady state inside one engine, as the median and min of time-based
batches. Its numbers in the 0.1.0-0.1.3 reports are method 1 (one engine life
per run, a fixed run count, one mean) and are never compared with method-2
numbers; `--baseline` prints that it did not compare them.

`tools/bench_report.sh` runs every `bench_*` executable with no arguments (full
size), except the spikes that take their sizes as arguments
(`bench_ptrie_append_on` / `_off`, run by their own gate), which the report
names instead. Each is also a ctest case (`bench_lang_eval_runs`,
`bench_collections_runs`, `bench_multicore_runs`,
`bench_ptrie_attempts_runs`; skip 77 without `-DVELO_BUILD_BENCH=ON`) that gates the harness's EXIT STATUS only, at a scaled-
down size - never a timing.

**`bench_multicore`** (gitea #336, pass 1) sweeps the scheduler count over
1, 2, 4, 8, 16 (capped at the logical CPU count, read at run time) and prints
wall time, throughput and speedup against the series' own 1-scheduler row:

- `yield` - many CPU-bound tasks that YIELD, dealt round-robin over the
  schedulers (a started task is never stolen, so this is the no-stealing
  baseline: N dispatch loops, though each enqueue still takes the shared sync
  mutex, see below).
- `spawn` - a binary spawn tree whose every node spawns onto the scheduler it
  runs on; all work enters one queue, so the other schedulers get any only by
  work stealing. A fan-in accumulator is checked against its closed form.
- `pingpong` - ping/pong task pairs on DIFFERENT schedulers, every message
  crossing the zero-alloc inbound bus; round-trip latency and message rate.
  The n=1 row is the same-scheduler local-mailbox path (no bus), so its
  "speedup" column is the cost of crossing schedulers, not a scaling figure.
- `imbalance` - a skewed workload (10% of tasks 20x heavier) queued on ONE
  scheduler; each n > 1 is run with stealing on and off, so the on/off ratio is
  what stealing buys.

Every row verifies its own result and the run exits non-zero on a wrong answer
or a hung cluster. **Scaling numbers are only meaningful on an idle machine
with at least as many free cores as the largest row**; on a loaded box they
measure the contention (the ladder's ctest case runs at 2% size and at most 4
schedulers precisely because its numbers mean nothing). The harness gives all
schedulers one shared sync pair by default (`paired`), so an idle scheduler
parks until shutdown and EVERY enqueue (spawn, YIELD re-queue) takes that
shared mutex and broadcasts. The third argument (`unpaired`, or the default
`both`) adds `/u` rows with NO pair - exactly the `velo` driver's ordinary
cores, whose idle thread exits - each printing `vs paired` (its rate over the
paired row of the same shape) and `idled-out k/n`; the difference is the
shared-mutex cost. `pingpong/u` is opt-in (fourth argument `pp`): an unpaired
core whose parked receiver has nothing runnable exits, so a stalled peer
strands the exchange. The scaling hypotheses (the steal path takes ONE task
per victim `queue_lock` acquisition, so spawn/imbalance saturate and fall at
n=16; the shared work cond is a wake-everyone broadcast, so pingpong latency
grows with the pair count) are in the `bench/bench_multicore.c` header.

The language rows `29. parallel for` and `30. spawn fan-out/join` in
`bench_lang_eval` are SINGLE-CONFIG: that harness spins one scheduler per run
on both backends. **`velo --cores N` / `VELO_CORES` does not widen a `.velo`
program**: the VM and the emitted native binary both boot one core (the native
driver takes no core count at all). `tools/cores_sweep.sh` runs the parallel
for, the Domain fan-out and the stdlib web server (`apps-velo/httpbench.velo
--self`, req/s and p99) over `--cores 1 2 4 8 16` and prints the speedup; today
every column is ~1.0x, and the script is the harness for the day that changes
(`tools/cores_sweep_selftest.sh`, ctest `cores_sweep_tooling`, pins its shape).

Scheduler-count rows depend on where the schedulers land: on a two-L3 box a
message-heavy row can halve when it crosses the domains. `VELO_CPU_AFFINITY`
(`off`, `compact`, `spread`; `docs/scheduling.md`) binds them in
`bench_multicore`, `tools/cores_sweep.sh --cpu-affinity` and `velo`, and the
preamble's `CPU affinity` row records it. Two reports are comparable only when
that row matches.

## Three platforms and the summary (gitea #1486)

From 0.1.4 a release has three bench reports, one per platform, each run
on that platform's idle box from the same release commit:

```
docs/reports/<version>/
  linux/report.md     <- tools/bench_report.sh --out docs/reports/<version>/linux
  windows/report.md   <- tools/bench_report.py --out docs/reports/<version>/windows
                         (through tools/winpy.sh)
  macos/report.md     <- tools/bench_report.sh --out docs/reports/<version>/macos
  summary.md          <- tools/bench_summary.py docs/reports/<version> --strict
```

**`tools/bench_summary.py`** puts the three environment preambles side by
side and then, for each `bench_*` section, one table with a column per
platform. It computes nothing: a cell is the platform report's line from its
first number on, as printed, so every number traces to its report (the
selftest, ctest `bench_summary_tooling`, checks exactly that). Rows pair by
their text, so a sweep that reaches n=16 on one box and n=12 on another
gives each its own row, and a row a platform lacks reads `-` with a note (a
line that starts with a number, a table's first column, pairs by that number
and its occurrence). A row whose platforms ran different commits is flagged
MIXED COMMITS, and the summary's head names mixed commits or versions, a
DIRTY tree, a TRIAL report and unlike runs (`Bench CPUs`, `Build type`).
`--strict`, the release run, exits 1 on mixed commits or versions, a DIRTY or
TRIAL report, or a missing report; unlike runs are listed but do not fail
it.

## Why the tool, not a hand-typed report

The issue this closes (gitea #189) asks for the timestamp, CPU model /
cores+threads, memory + cache sizes, Velo version, OS version, libc version
(static/dynamic), and git hash to appear on every report, automatically. A
hand-typed preamble drifts the moment nobody remembers one field (which box,
which git state) — `tools/bench_report.sh` reads every one of those off
`/proc`, `lscpu` (falling back to `/sys/devices/system/cpu/cpu0/cache/` when
`lscpu` is absent), `/etc/os-release`, `uname`, `cc --version`, `ldd`, and
`git rev-parse`, so the preamble can never be stale relative to the run that
produced the numbers beside it.

## What a report does NOT do

- **No regression threshold.** This tool reports; it does not gate. The
  ladder's own bench-related gate, `bench_lang_eval_runs`
  (`tools/bench_lang_gate.sh`), checks a DIFFERENT thing entirely — the
  harness's exit status inside a parallel `ctest` run, never a timing (its
  own header says so explicitly: "do not read a number out of this gate's
  log and believe it"). A release report and that ctest case are not
  substitutes for each other.
- **No number massaging.** Each bench binary's raw stdout is rendered
  verbatim in a fenced block. If a number looks wrong, the fix is to look at
  the raw output, not to touch the report.

## Decline census reports (gitea #326)

A different report kind lives directly under `docs/reports/` (not versioned
per release, since it tracks the LANGUAGE's own progress rather than one
release's numbers): `declines-<date>.md`, one dated snapshot per run of
`tools/decline_census.sh` with `VELO_DECLINE_CENSUS_LANG_CASES=1` (the full
sweep — see that script's own header for why the ctest-registered
`decline_census` case runs a cheaper default subset instead). It counts,
across every whole-program corpus in the tree, how many programs the C
backend lowers natively vs. declines, and breaks every decline down by a
STABLE rule ID (see `codegen_internal.h`'s CG_DECLINE doc comment) with
example programs — the data #326 asks for to pick the NEXT lowering target
from measurement rather than from a review finding. `docs/reports/
declines-baseline.json` is the one checked-in baseline every later full run
diffs against (also written by `tools/decline_census.sh`, with
`VELO_DECLINE_CENSUS_WRITE_BASELINE=1`); update it deliberately when a
change to what declines is expected, never as a reflex.

## Memory report (gitea #388, passes 1-2)

**`tools/memory_report.sh`** is the memory sibling of `bench_report.sh`: per
program, on BOTH backends (VM via `velo --quiet`; native via the emitted C
compiled the way `tools/parity.sh` does), it records peak RSS and wall time,
and the runtime's own arena and pool high-water marks. Same rules as the
bench report: a by-hand run on an IDLE box in a Release build, no threshold,
no gate, `--trial` for a run that is not.

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release && cmake --build build-rel -j8
tools/memory_report.sh --build-dir build-rel          # -> docs/reports/<version>/
```

Output, beside `report.md` in the release directory (names carry a UTC stamp
and are never overwritten):

```
  memory-<stamp>.md      the report: preamble, one table per program set
  memory-<stamp>.tsv     every field, machine form (the next release's DELTA
                         column reads the previous version's newest .tsv)
  raw/memory-<stamp>/    stderr of each program's stats run
```

**Programs:** all of `examples/` (set `examples`), `apps-velo/` (`apps`) and
the #228 workload fixtures in `tests/rss/` (`workloads`); `--set` narrows, or
name programs on the command line. A program that takes arguments, opens
sockets (a `listen`/`accept`/`connect`/`sock_*` CALL in the code, comments
stripped; an `import http` for its pure parsers does not count) or reads stdin
without a registered fixture is SKIPPED with the reason in its row, never run.
The stdin fixtures (`read_input`, `velofmt`, `velodump`) are the
`stdin_fixture` table in the script; each run opens its fixture afresh. A C
backend decline is a row (`declined`), not an error. The `bench/` programs
are C harnesses with their programs embedded, so they are not covered here.

**Columns:** peak RSS per backend (the process high-water including the
startup floor, read by the ONE helper `velo_memcap_measure` in
`tools/memcap.sh`, which `tools/rss_pin.sh` also prints), arena `used/reserved`
per backend, the VM's pool peaks, wall time, and a delta against the previous
release. **Live at exit** is the byte count from LeakSanitizer's `SUMMARY:
AddressSanitizer: N byte(s) leaked` for one instrumented run per backend (0 =
clean): the VM through the ASan build's `velo`, the native binary through
`tools/parity-asan.sh` (whose finding report now prints that SUMMARY line on its own, after the frames), both inside
the cgroup cage (`ulimit -v` is illegal for ASan, so there is no fallback: a
box without the scope cage is refused). It needs the `build-asan/` recipe from
CLAUDE.md (`--asan-dir` points elsewhere); without it the column reads `n/a`
and the preamble row says so, and `--no-lsan` skips it. A word instead of a
number (`killed`, `timeout`, `asan-error`, `build-failed`) is a run that could
not judge. There is no native pools column: the native path holds no value
pools (the stats hook prints none for it), so pool peaks are VM-only by
construction. The `bench/` programs stay uncovered (C harnesses). A `main`
returning 129..159 reads as `crashed` (indistinguishable from a signal death).

**The `VELO_MEMSTATS=1` hook** (`include/velo/memstats.h`): the executable's
`main` and the native driver each read the variable once at startup, and
`velo_memstats_report` (registered with `atexit`, the one function both
backends reach) prints `velo-memstats:` lines to stderr at exit: the arena's
process-wide peak of live chunk bytes (reserved) and the largest single
arena's in-use bytes at a sampling point, and each value pool's peak live
count. Off, it costs one relaxed flag load on the arena reset / rewind /
teardown and pool rewind / free slow paths and nothing on any allocation.
Peak-in-use is SAMPLED where the used extent is about to shrink, so an arena
or pool never rewound or torn down before exit is not sampled; the numbers
are per-instance maxima, not sums across tasks (RSS covers the sum). The
report script takes them from a second run, so the timed run carries no
counter work.

Self-test: ctest `memory_report_tooling` (`tools/memory_report_selftest.sh`)
gates exit status and shape only, never a number; the live-at-exit column has
teeth: an ASan-built C fixture planting a never-freed allocation must read
> 0 (and a clean twin exactly 0) through the real cage and parser, and a fake
ASan dir whose `velo` is that leaker must put the leak in the report's VM
column.

## Latency / fairness report (gitea #389, pass 1)

**`tools/latency_report.sh`** reports how long tasks hold a scheduler and how
long they wait in its ready queue, per program, VM and native side by side:

```sh
tools/latency_report.sh --build-dir build-rel --out docs/reports/0.1.0
```

A report written outside `tools/release_report.sh` needs the CC-BY-4.0 header by
hand, or `spdx_headers` refuses it.

It runs every `examples/*.velo` and `tests/rss/*.velo` with
`VELO_SCHEDSTATS=1` (`include/velo/schedstats.h`), parses the histogram lines
the runtime prints to stderr at exit, and writes
`latency-<stamp>.md` and `.tsv` into the release directory: slice
p50/p99/max, over-budget (>50 ms) count, ready-wait p50/p99/max. Programs that
touch the network, TLS, stdin or program arguments are listed under
"Skipped" with the reason. Same idle-box, Release-build rule as above; never
check in a `--trial` report.

**The hook.** `VELO_SCHEDSTATS` unset (or `0`) costs one predictable
load-and-branch in the enqueue path and the dispatch loop: the slice length
reuses the two clock reads the dispatch loop already makes for `cpu_ns` and
the watchdog, and the dispatch timestamp is the end of the ready-wait. Set,
each enqueue takes one extra clock read (the wait's start). Histograms are
fixed log2 buckets per scheduler, no allocation on the hot path after the
first dispatch; percentiles are bucket upper bounds clamped to the exact max
(under 2x overstatement), the max is exact. Both executables (`velo`, and the
native driver in `tests/system/codegen_driver.c`) call
`velo_schedstats_init()` at start.

**Wait samples cover registered tasks only** (spawned tasks, nursery owners): a
task without a registry slot, such as a program's own `main`, has no stamp
slot, so a single-task program reports slices but no ready-wait. Slice
percentiles are in `kind=slice`, waits in `kind=wait`.

The delta column against a baseline release (`--baseline <dir>`, newest
`latency-*.tsv`; #390 pass 2) is in. **Not yet:** the co-scheduled probe
task's wake jitter, attribution of long slices to source
positions, the latency workload set (large JSON, regex, tensor, a server under
load) and `apps-velo/`. The preamble is the shared `tools/report_preamble.sh` (#390); the
both-backend harness still duplicates `memory_report.sh` (listed in #390).
`tools/latency_report_selftest.sh` (ctest `latency_report_tooling`) pins the
report shape and a planted busy loop (`tests/latency/`) against its `coop`
twin.

## The release driver (gitea #390, pass 1)

**`tools/release_report.sh`** is the ONE step of the release checklist
(#189): it runs every reporter with one shared preamble
(`tools/report_preamble.sh`, sourced by all of them: CPU, cores, memory,
cache, OS, compiler, libc, git state, load average, build configuration) and
writes `docs/reports/<version>/report.md`: a summary table (status, what each
section's delta is taken against, seconds, output file), then a section per
reporter embedding its output. Each reporter's own full file sits beside it.

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build build-rel -j8
tools/release_report.sh --build-dir build-rel     # -> docs/reports/<version>/
```

Reporters: `bench` (`tools/bench_report.sh`, written to `<out>/bench/`),
`memory`, `latency`, `declines` (the decline census, the "how native" count),
`compiler` and `static` (pass 2, below).
`--only <name>` / `--skip <name>` select (repeatable), `--programs "<f>..."`
narrows memory, latency and compiler to a smoke list. **The idle-box rule is
enforced:** above `--max-load` (default 2.0 on the 1-minute load average,
`VELO_RELEASE_REPORT_MAX_LOAD`) the driver REFUSES (exit 3); `--trial` runs
anyway, stamps the title `TRIAL RUN ... [LOADED]`, needs an explicit `--out`
and refuses `docs/reports/`. The driver fails (exit 1) only when a reporter
itself fails to run, never on a number. Self-test: `release_report_tooling`.

**Embedding (pass 2).** Each section embeds the reporter's own markdown: its
title and the shared preamble rows are dropped, a reporter's OWN preamble rows
(a slice budget, a repeat count) are re-emitted as a small table, and headings
are demoted two levels OUTSIDE code fences only (a bench's raw output keeps
its `#` lines).

**Compiler speed and generated-code size (`tools/compiler_report.sh`, #390
section 1).** Per program (all of `examples/`): `check_ms` (front end plus the
recording check, the only check-only verb: `--why-not-rewind`), `emit_ms`
(`--emit-c`), C lines and bytes, `cc_ms` (compile+link of the emitted C with
the parity flags and `-O2`, caged, so it carries the cage's ~100 ms startup as
a constant offset) and native binary bytes; a declined program is a
row. perf_smoke still owns the runaway ceilings; this is the absolute number
that makes slow creep visible. The first emit runs caged and classifies; the
timed repeats (median of `--reps`, default 3) run uncaged, because the cage's
scope startup (~100 ms) would drown a 20 ms emit.

**Front-end time per pass (#525).** `VELO_CHECK_STATS=1`
(`include/velo/lang/checkstats.h`) makes `velo` print, at exit, one
`VELO_CHECK_STATS phase=<name> n=<calls> ns=<self ns>` line per front-end
phase (lex, parse, load, each recording-check pass, bytecode compile, C emit)
and a `phase=total` line; self time, so nested phases (a macro sub-check, the
emit's re-check) never count twice; the first lex of a run includes the
lexer's scanner setup, so a lex row is not a per-file cost alone. Unset it costs one load and a not-taken
branch per phase. `compiler_report.sh` keeps the fastest of `--reps` hooked
`--why-not-rewind` runs per program in `frontend-<stamp>.tsv` and tables the
per-pass sum / p50 / p99. With a baseline it prints a BUDGET verdict: a front-end
total (or, against a release without the hook, a `check_ms` total) over the
common programs that grew more than `VELO_COMPILER_REPORT_FE_BUDGET_PCT`
(default 25) percent is a **FLAG** line -- a flag, not a failure.

**Static / native coverage (`tools/static_report.sh`, #390 section 2).**
Counters over time: the Opaque census (via `tools/ast_census.sh`, next to
`ast-opaque-baseline.txt`; the sweep takes a minute or more, `--no-census`
skips it; a census regressed against its baseline is a RECORDED exit status,
never a report failure), scoped-pool rewind eligibility by first-escape
reason (`--why-not-rewind`), the VM tag-read site count
(`VELO_LANG_CELL_TAG_READ(` uses since gitea #72 S5 -- a cell's tag, the only
tag left; before S5 it counted `VELO_LANG_VALUE_TAG_READ(`, the uniform
value's, so a delta against a pre-S5 baseline is not like for like),
velo-written
passes, stdlib/apps/modules velo lines, checked-in generated units and
hand-written compiler C lines. Native declines by `--why-not-native` rule are
the `declines` section, not repeated.

**Deltas (pass 2).** `--baseline <release-dir>` (default: the highest earlier
`docs/reports/<version>`) feeds every section: compiler, static and latency
compare their newest `*.tsv` there, bench pairs lines of each
`raw/<bench>.txt` (a line-shape heuristic over free-form output; the raw
files remain the truth), memory reads the baseline's newest `memory-*.tsv`
(it walks back by itself when `--baseline` is not given). A cell reads
`base -> current (+x%)`; nothing is judged. All of it is `tools/report_delta.sh`.
A section whose baseline lacks the matching file says so in its Delta heading.

**Producing a baseline from an old release (the 0.1.0 data point).** Never
fabricated, always measured. The checked-in `docs/reports/0.1.0/` has the
bench raw output (the bench Delta works against it as is). For the
compiler/static sections, measure the 0.1.0 tag with the NEW tools, on an
idle box:

```sh
VELO_SCRATCH=${VELO_SCRATCH:-/var/tmp/velo-scratch}
git worktree add "$VELO_SCRATCH/base-0.1.0" 0.1.0
cp -r tools/. "$VELO_SCRATCH/base-0.1.0/tools/"      # the 0.1.1 reporters
cd "$VELO_SCRATCH/base-0.1.0"
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build build-rel -j8
tools/release_report.sh --build-dir build-rel --out "$VELO_SCRATCH/baseline-0.1.0" \
    --only compiler --only static
```

Caveats to record in the commit message: the corpus is the 0.1.0 tree's own
(matching that binary); verbs 0.1.0 lacks read `-` (`check_ms` without
`--why-not-rewind`; the rewind and census rows may be absent) and a `-`
is "not measurable then", not zero; memory and latency need the
`VELO_MEMSTATS`/`VELO_SCHEDSTATS` hooks that postdate 0.1.0, so no baseline
exists for them. Copy the resulting `compiler-*.{md,tsv}` and
`static-*.{md,tsv}` into `docs/reports/0.1.0/` and remove the worktree (`git worktree remove --force`, the copied tools dirty it).

**Not yet (listed in #390):** throughput, server, correctness health,
footprint, test-suite health; the shared both-backend harness (memory and
latency still duplicate it); an idle-box Release run of the whole report
(the 0.1.1 run below).

## Release checklist step (gitea #189, 0.1.1)

On the release machine, IDLE (nothing else building or running; check
`uptime`, 1-minute load under 2), a Release build with benchmarks:

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build build-rel -j8
tools/release_report.sh --build-dir build-rel      # -> docs/reports/0.1.1/
```

It refuses a loaded box (exit 3); `--trial` is never for the checked-in run.
It takes the previous release's directory (`docs/reports/0.1.0/`) as the
Delta baseline automatically; pass `--baseline <dir>` to use another. Read
`report.md`'s summary table (every section `ok`?), commit
`docs/reports/0.1.1/` (the `report.md`, the per-reporter `*.md`/`.tsv` and
`bench/raw/`), and move the `docs/release-0.1.0.md` checklist line into the
0.1.1 checklist unchanged.

## What later releases will add

The issue names more report KINDS for future releases, each its own file
(or files) under that release's directory, alongside `report.md`:

- the latency report above, once its probe-jitter pass lands (#389 pass 2);
- the memory report above, once its live-at-exit column lands (#388 pass 2).

Each new report kind gets its own generator tool (mirroring
`tools/bench_report.sh`'s shape: gather a preamble, run something, write raw
output plus a summary) and its own section in this README when it lands —
this file is the index for what exists, not a promise about what does not
yet.
