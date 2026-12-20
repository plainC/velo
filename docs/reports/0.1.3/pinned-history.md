<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Pinned benchmark history, 0.1.0 -> 0.1.3

Every column is one run of that release's own Release `-DVELO_BUILD_BENCH=ON`
build, measured on 2026-11-15 on the same idle 16-core desktop with
`tools/bench_report.sh --cpus 2,4` (6b64d8a03's script for the old tags:
`docs/reports/<version>/pinned/`; 0.1.3: `bench/`, the release report at
f4fb4eea9, after the perf fixes). Most pinned rows repeat
within 1-2% run to run, so these columns compare where the original
unpinned reports (spread up to 10%) could not; spawn/join is an exception
(the same 0.1.2 build read 8.06 here and about 6.5 us in the A/B), so read
its magnitude from the A/B. Lower is better. `bench_lang_eval` in
us per run; `bench_ptrie` in ns per operation.

Read across: 0.1.0 and 0.1.1 paid an engine start-up of about 245 us on
every run (the "run rate" row), which 0.1.2 removed, so their short rows are
dominated by it. The 0.1.3 column's rises over 5% against 0.1.2 are
re-checked by an interleaved A/B, the 0.1.2 build against f4fb4eea9 (5 runs
each, min of 5; VM binary trees reads +3.9% there); those that hold are
listed under Known costs in `docs/release-0.1.3.md`, which quotes the A/B
figures.

| Row | Backend | 0.1.0 | 0.1.1 | 0.1.2 | 0.1.3 | 0.1.3 vs 0.1.2 |
|---|---|---|---|---|---|---|
| straight-line arithmetic (2000 statements/run, no loop/call) | VM | 275.28 | 256.75 | 15.74 | 14.69 | -6.7% |
| straight-line arithmetic (2000 statements/run, no loop/call) | native | 248.01 | 241.97 | 2.34 | 2.13 | -9.0% |
| compute  (nested loop L=100 => 10000 iters/run, sq() call each) | VM | 591.97 | 588.75 | 405.96 | 419.84 | +3.4% |
| compute  (nested loop L=100 => 10000 iters/run, sq() call each) | native | 250.32 | 253.23 | 16.19 | 10.02 | -38.1% |
| run rate (trivial task: return 1) -- per-run setup floor | VM | 247.91 | 246.74 | 2.49 | 2.35 | -5.6% |
| spawn/join (8 children/run; cooperative, single core) | VM | 250.09 | 250.26 | 8.06 | 12.48 | +54.8% |
| ackermann ack(3,5) (recursion + if) | VM | 1535.58 | 1573.77 | 962.27 | 928.02 | -3.6% |
| binary trees (struct alloc, depth 13) | VM | 1160.75 | 1232.56 | 871.62 | 925.85 | +6.2% |
| binary trees (struct alloc, depth 13) | native | 251.96 | 262.77 | 20.91 | 22.36 | +6.9% |
| pattern matching (sum dispatch + literal/or/guard, 2000x) | VM | 655.05 | 600.85 | 376.77 | 429.48 | +14.0% |
| pattern matching (sum dispatch + literal/or/guard, 2000x) | native | 249.62 | 250.83 | 8.22 | 8.48 | +3.2% |
| list ops (append/index read+write/len, n=3000) | native | 250.05 | 250.03 | 6.61 | 6.92 | +4.7% |
| dict ops (insert + lookup, n=400, hashed) | VM | 276.63 | 277.15 | 40.06 | 46.12 | +15.1% |
| strings (concat/str/len/startswith/upper, 500x) | VM | 388.04 | 382.88 | 90.05 | 92.09 | +2.3% |
| JSON parse (fixed document, 400x) | VM | 14350.8 | 14481.2 | 11253.5 | 13994.9 | +24.4% |
| JSON parse (fixed document, 400x) | native | 1388.62 | 1421.3 | 1216.61 | 1165.21 | -4.2% |
| HTTP server throughput (50 sequential GET / requests) | VM | 22278.3 | 1856.18 | 1231.19 | 1277.64 | +3.8% |
| text classifier: train (logistic regression, 60 epochs) | VM | 22974.4 | 20671.9 | 21775.2 | 22788 | +4.7% |
| text classifier: train (logistic regression, 60 epochs) | native | 14012.6 | 13317.6 | 12486.7 | 12846 | +2.9% |
| ptrie find hit (500k keys) | C | 55.8 | 58.2 | 56.5 | 32.8 | -41.9% |
| ptrie find miss (500k keys) | C | 29 | 30 | 29.7 | 20.4 | -31.3% |
| ptrie replace (500k keys) | C | 223.4 | 215.8 | 215.3 | 174.7 | -18.9% |

Raw output of every bench: each version's `raw/` directory.
