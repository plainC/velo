# tests/bench — heavy-load benchmarks

Performance/scale harnesses that are **not** part of the automatic test set.
They build with the rest of the tree, but only a tiny smoke invocation of each
is registered with CTest — the heavy runs are invoked by hand so they never slow
down `ctest`.

## bench_lisp_load — Lisp evaluator under multicore load

Spawns thousands of independent Lisp evaluation jobs across a multicore engine
and confirms the work-stealing scheduler distributes them. Each job evaluates
the same tail-recursive program against its **own** session (a session's heap is
single-owner, so jobs cannot share one), and every job is queued onto a single
core — the other cores start empty and must steal to make progress. A run in
which more than one core reports cycles is therefore a direct demonstration of
work-stealing.

The workload is a tail loop summing `1..iters`, chosen because (a) its result,
`iters*(iters+1)/2`, is trivial to verify, and (b) a tail loop keeps each job's
per-eval heap growth modest — the collector only runs at a job's completion, not
mid-eval, so a single long-running form is the memory cost to watch.

### Running

```sh
cmake --build build --target bench_lisp_load
./build/tests/bench/bench_lisp_load [jobs] [cores] [iters]
```

Defaults: `1000` jobs, `4` cores, `1000` iterations. Examples:

```sh
./build/tests/bench/bench_lisp_load              # 1000 jobs / 4 cores
./build/tests/bench/bench_lisp_load 10000 8 1000 # the upper target
```

Exit status is `0` only if **every** job produced the expected sum and, on a
multicore run, more than one core did work (stealing actually engaged).

### Output

One machine-readable record per run, e.g.:

```
BENCH lisp_load jobs=1000 cores=4 iters=1000 busy_cores=4 elapsed_s=2.4506 throughput_jobs_s=408
```

To compare across runs (e.g. before/after a scheduler change), fix `jobs`,
`cores` and `iters` and watch `elapsed_s` / `throughput_jobs_s`. Capture a
baseline and diff:

```sh
./build/tests/bench/bench_lisp_load 4000 8 1000 | tee bench.baseline
# ... make a change, rebuild ...
./build/tests/bench/bench_lisp_load 4000 8 1000 | tee bench.after
diff bench.baseline bench.after
```

### Memory note

Each job owns a full session (heap + evaluator + work stacks ≈ tens of KB), so
peak RSS scales with `jobs`: ~0.5 GB at 10000 jobs. Keep `iters` modest when
pushing the job count high, since a job's heap is not collected until it
finishes.

### Sanitizers

The harness is clean under both ASan/UBSan (`-DCMAKE_BUILD_TYPE=Debug` with the
sanitizer flags) and ThreadSanitizer (`-DCMAKE_BUILD_TYPE=SanitizeThread`); the
cross-core completion signal is the job's release/acquire `completed` flag.
