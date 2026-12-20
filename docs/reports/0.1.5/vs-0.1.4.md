<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.5 against 0.1.4: `bench_lang_eval`, three platforms

The platform reports in this directory run one build each, so they cannot
say what changed since 0.1.4. This table does: on each box an interleaved
A/B of `bench_lang_eval` (every row, both backends), 0.1.4 against 0.1.5,
both built there with the same configuration (Release, the benches on).
The table is built by a script from the raw pair outputs, which are in
[vs-0.1.4/](vs-0.1.4/) (`base-N.txt` 0.1.4, `new-N.txt` 0.1.5, per platform).

- **0.1.5**: 3f46a6901, the measured commit of every report here.
- **0.1.4**: 1ce017285 (the 0.1.4 tag's measured commit) plus only the
  steady-state wrapper of 4520359b9, so both sides time a row the same
  way (the harness, not the code it runs).
- **Linux**: AMD Ryzen 9 9950X, gcc 15.2; 5 interleaved pairs, each run
  pinned to CPU 2 (`taskset -c 2`, its SMT sibling idle: 0-1% busy), load
  0.8-1.9; the median of the 5.
- **Windows**: Intel i7-11700, MSVC 14.52; 3 interleaved pairs, the median
  of the 3, idle box.
- **macOS**: Apple M6, Apple clang 21; 5 interleaved pairs under the QoS
  bench (foreground role), the minimum of the 5.

A cell is the change in time per run, (0.1.5 - 0.1.4) / 0.1.4, and the
spread is the larger of the two sides' (max - min) / min. **Bold**: over
10% slower with the spread below the change. "(noise)": over 10% slower,
but the spread is at least the change. `-`: the platform has no such row.

## Over 10% slower on at least one platform

Every row below has a ruling (the Label column).

| Row | Backend | Linux | Windows | macOS | Label |
|---|---|---|---|---|---|
| 24. keyed: Set[K] hand-written __hash__/__eq__ (n=10k) | native | **+191.0%** (spread 6%) | **+157.0%** (spread 2%) | **+43.2%** (spread 4%) | accepted: the `process` hash level is the default (NEWS, docs/security-hashing.md) |
| 27. keyed: Dict[K, int] hand-written dunders (n=10k) | native | **+57.9%** (spread 24%) | **+100.9%** (spread 3%) | **+138.9%** (spread 13%) | accepted: the `process` hash level is the default (NEWS, docs/security-hashing.md) |
| daemon mode (velo --serve), stdlib imports: client half, uncached | - | **+48.3%** (spread 1%) | - | **+54.5%** (spread 3%) | accepted (gitea #2233) |
| daemon mode (velo --serve), stdlib imports: velo prog.velo (a process) | - | **+47.2%** (spread 1%) | - | **+51.1%** (spread 2%) | accepted (gitea #2233) |
| daemon mode (velo --serve), stdlib imports: client half, cache warm | - | **+35.6%** (spread 5%) | - | **+21.7%** (spread 1%) | accepted (gitea #2233) |
| daemon mode (velo --serve), stdlib imports: veloattach (the small client) | - | **+33.2%** (spread 2%) | - | **+15.2%** (spread 2%) | accepted (gitea #2233) |
| 25. keyed: Set[K] @derive[eq, hash] (n=10k) | native | **+30.6%** (spread 1%) | **+19.9%** (spread 2%) | **+14.7%** (spread 8%) | accepted: the `process` hash level is the default (NEWS, docs/security-hashing.md) |
| 7. mandelbrot (float kernel, 48x32) | native | +0.2% (spread 1%) | +0.3% (spread 0%) | **+28.4%** (spread 1%) | FMA off for VM parity (NEWS, gitea #2232) |
| 36. HTML build + render (10k-row table) | VM | +11.0% (noise) (spread 11%) | **+26.4%** (spread 0%) | **+19.2%** (spread 4%) | accepted, cause not investigated |
| daemon mode (velo --serve), stdlib imports: velo --attach (a client process) | - | **+26.1%** (spread 2%) | - | **+12.2%** (spread 2%) | accepted (gitea #2233) |
| 33. hot float loop (2M iterations: recurrence + compare + accumulate) | native | +0.0% (spread 0%) | -0.2% (spread 0%) | **+25.7%** (spread 0%) | FMA off for VM parity (NEWS, gitea #2232) |
| 26. keyed: Set[int] baseline (n=10k) | native | **+23.9%** (spread 9%) | **+10.2%** (spread 1%) | **+13.7%** (spread 4%) | accepted: the `process` hash level is the default (NEWS, docs/security-hashing.md) |
| 12. dict ops (insert + lookup, n=400, hashed) | native | -18.7% (spread 6%) | **+22.7%** (spread 5%) | +7.9% (spread 14%) | Windows only, layout suspected (gitea #2245) |
| 30. spawn fan-out/join in a Domain (500 CPU-bound children; single scheduler) | VM | +2.0% (spread 1%) | **+20.4%** (spread 4%) | -14.5% (spread 14%) | Windows VM interpreter (MSVC), see below; PGO in 0.1.6 (gitea #2238) |
| 32. hot int loop (2M iterations: (s + i*3) % 1000003) | VM | +1.8% (spread 1%) | +18.6% (noise) (spread 20%) | -0.5% (spread 36%) | noise (spread at least the change) |
| 37. HTML 2000 cards, builder chain | VM | +5.1% (spread 16%) | **+18.5%** (spread 1%) | +9.0% (spread 2%) | Windows VM interpreter (MSVC), see below; PGO in 0.1.6 (gitea #2238) |
| 38. HTML 2000 cards, @template | VM | +3.9% (spread 12%) | **+17.9%** (spread 2%) | **+11.3%** (spread 1%) | Windows VM interpreter (MSVC), see below; PGO in 0.1.6 (gitea #2238); tier-sensitive, see gitea #2236 |
| 21. JSON parse (fixed document, 400x) | native | **+14.3%** (spread 2%) | **+17.6%** (spread 2%) | +3.5% (spread 2%) | accepted (JSON parse) |
| 13. set ops (add + in, n=400, hashed) | native | **+14.2%** (spread 8%) | **+17.6%** (spread 4%) | -1.7% (spread 6%) | accepted (gitea #2242: the `fast` hash level's gap, 0.1.6) |
| 7. mandelbrot (float kernel, 48x32) | VM | -5.8% (spread 1%) | **+17.5%** (spread 0%) | -12.9% (spread 11%) | Windows VM interpreter (MSVC), see below; PGO in 0.1.6 (gitea #2238) |
| 15. channels (producer/consumer, 500 send/recv) | VM | +1.2% (spread 45%) | **+17.0%** (spread 10%) | -10.5% (spread 3%) | Windows VM interpreter (MSVC), see below; PGO in 0.1.6 (gitea #2238) |
| 2. compute  (nested loop L=100 => 10000 iters/run, sq() call each) | native | +1.2% (spread 8%) | +1.1% (spread 2%) | **+16.9%** (spread 15%) | tier-sensitive, see gitea #2236 |
| 31. keyed: Dict[int, int] baseline (n=10k) | native | +2.9% (spread 5%) | **+16.5%** (spread 2%) | **+14.8%** (spread 3%) | accepted, cause not investigated |
| 2. compute  (nested loop L=100 => 10000 iters/run, sq() call each) | VM | +1.8% (spread 48%) | **+15.2%** (spread 3%) | -2.5% (spread 8%) | Windows VM interpreter (MSVC), see below; PGO in 0.1.6 (gitea #2238) |
| 8. n-queens (recursion + list mutation, n=9) | VM | -4.1% (spread 5%) | **+15.1%** (spread 1%) | +7.9% (spread 5%) | Windows VM interpreter (MSVC), see below; PGO in 0.1.6 (gitea #2238) |
| 33. hot float loop (2M iterations: recurrence + compare + accumulate) | VM | -3.1% (spread 0%) | **+14.9%** (spread 0%) | -4.8% (spread 31%) | Windows VM interpreter (MSVC), see below; PGO in 0.1.6 (gitea #2238) |
| 10. comprehensions (list/set/dict comp over range(300)) | native | -8.2% (spread 30%) | **+14.5%** (spread 10%) | +8.5% (spread 4%) | Windows only, layout suspected (gitea #2245) |
| 26. keyed: Set[int] baseline (n=10k) | VM | -1.8% (spread 1%) | **+14.2%** (spread 1%) | -9.9% (spread 2%) | Windows VM interpreter (MSVC), see below; PGO in 0.1.6 (gitea #2238) |
| 12. dict ops (insert + lookup, n=400, hashed) | VM | -3.6% (spread 1%) | **+14.0%** (spread 3%) | -2.4% (spread 11%) | Windows VM interpreter (MSVC), see below; PGO in 0.1.6 (gitea #2238) |
| 31. keyed: Dict[int, int] baseline (n=10k) | VM | -1.0% (spread 2%) | **+13.3%** (spread 1%) | -0.3% (spread 11%) | Windows VM interpreter (MSVC), see below; PGO in 0.1.6 (gitea #2238) |
| 17. HTTP server throughput (50 sequential GET / requests) | VM | **+13.1%** (spread 3%) | - | +9.2% (spread 4%) | accepted (HTTP) |
| 13. set ops (add + in, n=400, hashed) | VM | -3.4% (spread 2%) | **+13.0%** (spread 6%) | -3.0% (spread 15%) | Windows VM interpreter (MSVC), see below; PGO in 0.1.6 (gitea #2238) |
| 5. ackermann ack(3,5) (recursion + if) | VM | -3.2% (spread 1%) | **+12.8%** (spread 1%) | -4.2% (spread 25%) | Windows VM interpreter (MSVC), see below; PGO in 0.1.6 (gitea #2238) |
| 14. pattern matching (sum dispatch + literal/or/guard, 2000x) | VM | +4.3% (spread 16%) | **+12.6%** (spread 5%) | -10.6% (spread 10%) | Windows VM interpreter (MSVC), see below; PGO in 0.1.6 (gitea #2238) |
| 10. comprehensions (list/set/dict comp over range(300)) | VM | -0.7% (spread 7%) | **+12.0%** (spread 3%) | -8.2% (spread 2%) | Windows VM interpreter (MSVC), see below; PGO in 0.1.6 (gitea #2238) |
| 17. HTTP server throughput (50 sequential GET / requests) | native | **+10.0%** (spread 1%) | - | +11.5% (noise) (spread 17%) | accepted (HTTP) |

**The Windows VM** (rows labelled "Windows VM interpreter"): the Windows VM
is 13-20% slower than 0.1.4 on interpreter-bound rows (30 +20%, 2 +15%,
5 +13%; row 32's +19% is within its noise).
About 7% is code layout, and about 8-12% is a gradual creep in MSVC's code
for the switch interpreter; native code is not affected. Profile-guided
optimisation recovers most of it (row 2 is 13% faster than 0.1.4) and is
planned for 0.1.6 (gitea #2238). Measured on the i7-11700 with MSVC 14.52,
idle box, 3 interleaved runs.

**The keyed rows** (24-27): dicts and sets hash under a random per-process
key by default (the `process` hash level; NEWS, docs/security-hashing.md),
an accepted cost of the hash-flooding defence.

## Over 10% faster on at least one platform

- HTML, native: row 37 (builder chain) -25.9% / -69.0% / -85.4% and row 38
  (`@template`) -22.4% / -66.3% / -83.6% (Linux / Windows / macOS); row 36
  -55.3% on Linux.
- Row 29 `parallel for` (single scheduler): native -15.6% / -20.4% / -7.0%,
  VM -7.7% / -17.1% / -18.4%.
- Row 28 keyed control, native -14.2% / -4.0% / -22.6%.
- Linux native: row 12 dict ops -18.7%, row 14 pattern matching -11.5%.
- macOS VM: rows 7, 9, 11, 14, 15, 23, 28 and 30, -10% to -15%.
- Daemon mode, a trivial program: `velo prog.velo` -25.3% on Linux; the
  uncached client half -51.6% / -37.4% (Linux / macOS).
- macOS VM floor-amortized per-kernel cost -10.1%; Windows engine phase
  `shutdown: settle + cluster join` -25.0% (spread 14%).
