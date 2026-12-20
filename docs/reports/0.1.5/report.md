<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.5 release report

| Field | Value |
|---|---|
| Timestamp (UTC) | 2026-12-19T05:24:58Z |
| Timestamp (local) | 2026-12-19 07:24:58 +0200 |
| Velo version | 0.1.5 |
| CPU | AMD Ryzen 9 9950X 16-Core Processor (16 cores / 32 threads) |
| Cache | L1d 768 KiB (16 instances) / L2 16 MiB (16 instances) / L3 64 MiB (2 instances) |
| Memory | 30.0 GB |
| OS | Ubuntu 26.04.1 LTS (kernel 7.0.0-48-generic) |
| Compiler | cc (Ubuntu 15.2.0-16ubuntu1) 15.2.0 |
| libc | ldd (Ubuntu GLIBC 2.43-2ubuntu2.8) 2.43 (dynamic) |
| Git hash | 3f46a6901 (clean) |
| Git hash (full) | 3f46a69016dc954c1295575ecc1c41a53043b056 |
| Build type | Release |
| VELO_TENSOR_ACCEL | ON |
| VELO_HAVE_CBLAS | 1 |
| VELO_EXTERN (FFI) | ON |
| VELO_HAVE_SQLITE3 | 1 |
| CPU affinity | off |
| Load average (1/5/15m) | 0.62 0.59 0.28 |
| Previous release | 0.1.4 |
| Idle-box threshold (1m load) | 2.0 |

## Summary

| Section | Status | Delta vs previous | Seconds | Output |
|---|---|---|---|---|
| bench | ok | raw-output line pairing vs 0.1.4 | 416 | bench/report.md |
| memory | ok | per-program KB vs 0.1.4 | 2802 | memory-20261219T053155Z.md |
| latency | ok | tsv vs 0.1.4 | 227 | latency-20261219T061837Z.md |
| declines | ok | vs docs/reports/declines-baseline.json | 22 | declines-20261219T052459Z.md |
| compiler | ok | tsv vs 0.1.4 | 192 | compiler-20261219T062246Z.md |
| static | ok | tsv vs 0.1.4 | 45 | static-20261219T062558Z.md |
| binsize | ok | ceiling in tools/bin_size_allow.txt | 0 | binsize-20261219T052459Z.md |

A report, not a gate: nothing here is a threshold. Not yet covered (gitea #390): throughput, server, correctness health, footprint, test-suite health.

## bench

Status: ok, 416s.

Full output: [`bench/report.md`](bench/report.md)

| Field | Value |
|---|---|
| Bench CPUs | `taskset -c 2,4` (not: bench_multicore bench_ptrie_writers bench_ptrie_attempts bench_shared_coll) |


#### bench_bulk

```
into M=10000 N=1000 single          176.7 ns/key
into M=10000 N=1000 auto            140.3 ns/key
into M=10000 N=1000 attempt         122.4 ns/key
into M=10000 N=1000 merge_walk      170.6 ns/key
into M=10000 N=1000 rebuild         417.6 ns/key
into M=10000 N=20000 single          183.4 ns/key
into M=10000 N=20000 auto            135.9 ns/key
into M=10000 N=20000 attempt         117.4 ns/key
into M=10000 N=20000 merge_walk      126.6 ns/key
into M=10000 N=20000 rebuild         133.9 ns/key
sets M=20000 overlap=50% union      single           2.21 ms
sets M=20000 overlap=50% union      auto             0.89 ms
sets M=20000 overlap=50% union      attempt          1.51 ms
sets M=20000 overlap=50% union      merge_walk       0.87 ms
sets M=20000 overlap=50% union      rebuild          0.95 ms
sets M=20000 overlap=50% intersect  single           2.28 ms
sets M=20000 overlap=50% intersect  auto             0.57 ms
sets M=20000 overlap=50% intersect  attempt          1.28 ms
sets M=20000 overlap=50% intersect  rebuild          0.47 ms
sets M=20000 overlap=50% difference single           1.67 ms
sets M=20000 overlap=50% difference auto             0.48 ms
sets M=20000 overlap=50% difference attempt          1.11 ms
sets M=20000 overlap=50% difference rebuild          0.47 ms
into M=10000 N=500 single          144.6 ns/key
into M=10000 N=500 auto            120.1 ns/key
```

#### bench_collections

```
hashmap  n=1000     insert    17.6   hit     4.6   miss     3.6   iterate     0.6   ns/op
hashmap  n=10000    insert    20.5   hit     5.7   miss     5.1   iterate     0.9   ns/op
hashmap  n=100000   insert    36.7   hit     8.2   miss     6.8   iterate     6.4   ns/op
hashmap  n=1000000  insert    79.1   hit    19.0   miss    18.3   iterate    12.5   ns/op
spsc     single-thread        push+pop     0.9 ns/pair
spsc     cross-thread (2 OS)  push+pop     2.4 ns/item
mailbox  ring (capacity 1024 ) push+pop     1.0 ns/pair
region    1 chunk(s) of 512 B   create+fill+destroy    29.8 ns/region
region    8 chunk(s) of 512 B   create+fill+destroy   153.6 ns/region
bench_collections: all results verified
```

#### bench_csv

```
# csv benchmark (report)

| Field | Value |
|---|---|
| Timestamp (UTC) | 2026-12-19T05:25:20Z |
| Timestamp (local) | 2026-12-19 07:25:20 +0200 |
| Velo version | 0.1.5 |
| CPU | AMD Ryzen 9 9950X 16-Core Processor (16 cores / 2 threads) |
| Cache | L1d 768 KiB (16 instances) / L2 16 MiB (16 instances) / L3 64 MiB (2 instances) |
| Memory | 30.0 GB |
| OS | Ubuntu 26.04.1 LTS (kernel 7.0.0-48-generic) |
| Compiler | cc (Ubuntu 15.2.0-16ubuntu1) 15.2.0 |
| libc | ldd (Ubuntu GLIBC 2.43-2ubuntu2.8) 2.43 (dynamic) |
| Git hash | 3f46a6901 (DIRTY (uncommitted changes present: docs/reports/0.1.5/)) |
| Git hash (full) | 3f46a69016dc954c1295575ecc1c41a53043b056 |
| Build type | Release |
| VELO_TENSOR_ACCEL | ON |
| VELO_HAVE_CBLAS | 1 |
| VELO_EXTERN (FFI) | ON |
| VELO_HAVE_SQLITE3 | 1 |
| CPU affinity | off |
| Load average (1/5/15m) | 0.75 0.63 0.30 |

Each row is one run's read of one file: wall time of the read
alone (process start excluded), MB/s over the file's bytes, and
the process's peak resident size.

| Contender | Shape | Mode | MB | Trial | s | MB/s | rows/s | Peak MB |
|---|---|---|---|---|---|---|---|---|
| velo-native | narrow | rows | 64.0 | 1 | 0.414 | 154.6 | 4614563 | 3.8 |
| velo-vm | narrow | rows | 8.0 | 1 | 0.676 | 11.8 | 362321 | 34.1 |
| py-reader | narrow | rows | 64.0 | 1 | 0.562 | 113.9 | 3399340 | 10.3 |
| py-reader | narrow | rows | 8.0 | 1 | 0.068 | 117.6 | 3601897 | 10.3 |
| velo-native | narrow | typed | 64.0 | 1 | 0.751 | 85.2 | 2543846 | 4.1 |
| velo-vm | narrow | typed | 8.0 | 1 | 0.894 | 8.9 | 273969 | 34.1 |
| py-typed | narrow | typed | 64.0 | 1 | 0.590 | 108.5 | 3238014 | 10.2 |
| py-typed | narrow | typed | 8.0 | 1 | 0.080 | 100.0 | 3061600 | 10.3 |
| py-dictreader | narrow | typed | 64.0 | 1 | 1.396 | 45.8 | 1368501 | 10.5 |
| py-dictreader | narrow | typed | 8.0 | 1 | 0.181 | 44.2 | 1353193 | 10.3 |
| py-pandas | narrow | typed | 64.0 | 1 | 0.532 | 120.3 | 3591030 | 310.1 |
| py-pandas | narrow | typed | 8.0 | 1 | 0.061 | 131.1 | 4015213 | 107.3 |
| velo-native | quoted | rows | 64.0 | 1 | 0.391 | 163.7 | 4103215 | 4.0 |
| velo-vm | quoted | rows | 8.0 | 1 | 0.564 | 14.2 | 362918 | 34.1 |
| py-reader | quoted | rows | 64.0 | 1 | 0.558 | 114.7 | 2875192 | 10.3 |
| py-reader | quoted | rows | 8.0 | 1 | 0.070 | 114.3 | 2924086 | 10.3 |
| velo-native | quoted | typed | 64.0 | 1 | 0.688 | 93.0 | 2331913 | 4.0 |
| velo-vm | quoted | typed | 8.0 | 1 | 0.756 | 10.6 | 270747 | 34.4 |
| py-typed | quoted | typed | 64.0 | 1 | 0.580 | 110.3 | 2766131 | 10.3 |
| py-typed | quoted | typed | 8.0 | 1 | 0.072 | 111.1 | 2842847 | 10.3 |
| py-dictreader | quoted | typed | 64.0 | 1 | 1.250 | 51.2 | 1283485 | 10.4 |
| py-dictreader | quoted | typed | 8.0 | 1 | 0.160 | 50.0 | 1279281 | 10.4 |
| py-pandas | quoted | typed | 64.0 | 1 | 0.499 | 128.3 | 3215142 | 297.7 |
| py-pandas | quoted | typed | 8.0 | 1 | 0.062 | 129.0 | 3301371 | 105.8 |
| velo-native | wide | rows | 64.0 | 1 | 0.256 | 250.0 | 444395 | 3.9 |
| velo-vm | wide | rows | 8.0 | 1 | 0.359 | 22.3 | 39613 | 34.1 |
| py-reader | wide | rows | 64.0 | 1 | 0.473 | 135.3 | 240518 | 10.3 |
| py-reader | wide | rows | 8.0 | 1 | 0.056 | 142.9 | 253946 | 10.3 |
```

#### bench_lang_eval

```
domain.velo backend benchmark: bytecode VM vs native C
============================================================
bench method: 2 (docs/bench-method.md)
steady state: >= 200 ms per row and backend in 10 batches, 50 ms warm-up; median / min per run, cv = stddev/mean

---- engine phases (single core, 64 engine lives after 22331 warm-up) ----
  boot: scheduler create                 median     0.47 us  min     0.40 us
  boot: cluster boot + worker attach     median     0.08 us  min     0.08 us
  run: queue + run one trivial task      median     0.14 us  min     0.14 us
  shutdown: settle + cluster join        median     0.07 us  min     0.07 us
  shutdown: scheduler destroy            median     0.49 us  min     0.48 us
  boot + shutdown (no run)               median     1.11 us  min     1.05 us
  primitives (each on its own):
  wakeup pipe create + close             median     0.75 us  min     0.74 us
  thread spawn + join                    median     6.49 us  min     5.57 us
  map + first touch + unmap 256 KiB      median    25.55 us  min    25.13 us

---- process start (this harness = the VM's process; 10 spawns) ----
  start: exec to main                    median  1246.06 us  min  1187.14 us
  exit: main to the parent's waitpid     median   116.89 us  min   107.79 us

---- daemon mode (velo --serve; whole requests, 20 each, after 3 discarded) ----
  trivial: velo prog.velo (a process)              median    1802.9 us  min    1771.2 us
  trivial: velo --attach (a client process)        median    1814.3 us  min    1747.9 us
  trivial: veloattach (the small client)           median     545.1 us  min     532.4 us
  trivial: client half, cache warm                 median     347.2 us  min     335.8 us
  trivial: client half, uncached                   median     509.7 us  min     500.4 us
  stdlib imports: velo prog.velo (a process)       median  135189.4 us  min  134703.9 us
  stdlib imports: velo --attach (a client process) median    6870.8 us  min    6662.6 us
  stdlib imports: veloattach (the small client)    median    5168.3 us  min    5058.6 us
  stdlib imports: client half, cache warm          median    4816.2 us  min    4743.3 us
  stdlib imports: client half, uncached            median  133542.8 us  min  132936.5 us

1. straight-line arithmetic (2000 statements/run, no loop/call)
  bytecode VM : median      12.36 us/run  min      12.36 us/run  cv   0.0%  (K=1700 x 10)  161842090 stmts/s
                (first check 6433.5 us; best of 7: check 1246.2 us, bytecode compile 534.8 us)
  native C    : median       0.00 us/run  min       0.00 us/run  cv   0.1%  (K=10000000 x 10)  [K at its cap: the C compiler folded the work away]
                (process: start 146.4 us, exit 29.3 us; compile+link 238 ms, -O2, /usr/bin/cc)
  C speedup   :   n/a (work folded away)

2. compute  (nested loop L=100 => 10000 iters/run, sq() call each)
  bytecode VM : median     447.02 us/run  min     446.13 us/run  cv   0.3%  (K=52 x 10)  22370324 iters/s
                (first check 208.3 us; best of 7: check 126.8 us, bytecode compile 62.5 us)
  native C    : median       9.19 us/run  min       8.44 us/run  cv   3.7%  (K=3005 x 10)  1088568668 iters/s
                (process: start 141.5 us, exit 28.5 us; compile+link 193 ms, -O2, /usr/bin/cc)
  C speedup   :  48.66x vs VM (medians)

3. run rate (trivial task: return 1) -- per-run floor, one engine life per run
  VM floor    : median       2.70 us/run  min       2.67 us/run  cv   0.4%  (K=8645 x 10)
                (first check 60.9 us; best of 7: check 24.2 us, bytecode compile 23.3 us)
  native floor: median       2.23 us/run  min       2.22 us/run  cv   0.3%  (K=10000 x 10)
                (process: start 138.8 us, exit 27.3 us; compile+link 162 ms, -O2, /usr/bin/cc)
  C speedup   :   1.21x vs VM (medians)

4. spawn/join (8 children/run; cooperative, single core)
  bytecode VM : median       2.91 us/run  min       2.90 us/run  cv   0.6%  (K=9710 x 10)  2745605 completions/s
                (first check 116.0 us; best of 7: check 51.2 us, bytecode compile 25.8 us)
  native C    : median       1.76 us/run  min       1.76 us/run  cv   0.2%  (K=20000 x 10)  4533505 completions/s
                (process: start 134.7 us, exit 29.1 us; compile+link 272 ms, -O2, /usr/bin/cc)
  C speedup   :   1.65x vs VM (medians)

5. ackermann ack(3,5) (recursion + if)
  bytecode VM : median     996.94 us/run  min     990.41 us/run  cv   0.3%  (K=25 x 10)
                (first check 138.7 us; best of 7: check 54.1 us, bytecode compile 31.2 us)
  native C    : median      42.83 us/run  min      42.66 us/run  cv   0.5%  (K=589 x 10)
                (process: start 140.6 us, exit 29.6 us; compile+link 165 ms, -O2, /usr/bin/cc)
  C speedup   :  23.28x vs VM (medians)

6. bubblesort (mutable list, n=120)
  bytecode VM : median     488.40 us/run  min     481.47 us/run  cv   0.7%  (K=48 x 10)
                (first check 165.4 us; best of 7: check 46.7 us, bytecode compile 40.4 us)
  native C    : median       3.22 us/run  min       3.15 us/run  cv   1.8%  (K=7832 x 10)
                (process: start 139.5 us, exit 26.9 us; compile+link 191 ms, -O2, /usr/bin/cc)
  C speedup   : 151.61x vs VM (medians)

7. mandelbrot (float kernel, 48x32)
  bytecode VM : median    1431.92 us/run  min    1428.85 us/run  cv   0.3%  (K=17 x 10)
                (first check 152.6 us; best of 7: check 48.2 us, bytecode compile 39.5 us)
  native C    : median      37.96 us/run  min      37.74 us/run  cv   0.2%  (K=658 x 10)
                (process: start 140.9 us, exit 28.0 us; compile+link 164 ms, -O2, /usr/bin/cc)
  C speedup   :  37.72x vs VM (medians)

8. n-queens (recursion + list mutation, n=9)
  bytecode VM : median   12745.27 us/run  min   12710.00 us/run  cv   0.3%  (K=2 x 10)
                (first check 186.8 us; best of 7: check 54.9 us, bytecode compile 47.5 us)
  native C    : median     568.65 us/run  min     563.32 us/run  cv   2.9%  (K=35 x 10)
                (process: start 139.1 us, exit 26.9 us; compile+link 193 ms, -O2, /usr/bin/cc)
  C speedup   :  22.41x vs VM (medians)

9. binary trees (struct alloc, depth 13)
  bytecode VM : median    1027.02 us/run  min    1022.03 us/run  cv   0.4%  (K=23 x 10)
                (first check 127.2 us; best of 7: check 44.8 us, bytecode compile 30.9 us)
  native C    : median      27.76 us/run  min      27.51 us/run  cv   0.6%  (K=915 x 10)
                (process: start 146.8 us, exit 30.2 us; compile+link 176 ms, -O2, /usr/bin/cc)
  C speedup   :  36.99x vs VM (medians)

10. comprehensions (list/set/dict comp over range(300))
  bytecode VM : median      32.61 us/run  min      32.55 us/run  cv   0.1%  (K=775 x 10)
                (first check 132.3 us; best of 7: check 44.5 us, bytecode compile 34.2 us)
  native C    : median       3.26 us/run  min       3.26 us/run  cv   0.4%  (K=7522 x 10)
                (process: start 142.5 us, exit 28.2 us; compile+link 259 ms, -O2, /usr/bin/cc)
  C speedup   :   9.99x vs VM (medians)

11. list ops (append/index read+write/len, n=3000)
  bytecode VM : median     379.86 us/run  min     379.35 us/run  cv   0.2%  (K=58 x 10)
                (first check 151.5 us; best of 7: check 42.7 us, bytecode compile 34.8 us)
  native C    : median       3.34 us/run  min       3.33 us/run  cv   0.4%  (K=6805 x 10)
                (process: start 139.9 us, exit 28.5 us; compile+link 183 ms, -O2, /usr/bin/cc)
  C speedup   : 113.65x vs VM (medians)

12. dict ops (insert + lookup, n=400, hashed)
  bytecode VM : median      32.93 us/run  min      32.87 us/run  cv   0.1%  (K=778 x 10)
                (first check 133.8 us; best of 7: check 34.5 us, bytecode compile 29.3 us)
  native C    : median       3.52 us/run  min       3.50 us/run  cv   0.5%  (K=6986 x 10)
                (process: start 141.8 us, exit 29.9 us; compile+link 234 ms, -O2, /usr/bin/cc)
  C speedup   :   9.37x vs VM (medians)

13. set ops (add + in, n=400, hashed)
  bytecode VM : median      46.42 us/run  min      46.31 us/run  cv   0.1%  (K=543 x 10)
                (first check 162.8 us; best of 7: check 38.7 us, bytecode compile 31.7 us)
  native C    : median       3.61 us/run  min       3.61 us/run  cv   0.1%  (K=6790 x 10)
                (process: start 138.3 us, exit 28.5 us; compile+link 235 ms, -O2, /usr/bin/cc)
  C speedup   :  12.85x vs VM (medians)

14. pattern matching (sum dispatch + literal/or/guard, 2000x)
  bytecode VM : median     426.55 us/run  min     425.20 us/run  cv   0.2%  (K=54 x 10)
                (first check 177.8 us; best of 7: check 55.7 us, bytecode compile 43.8 us)
  native C    : median       6.24 us/run  min       6.22 us/run  cv   0.1%  (K=3990 x 10)
                (process: start 148.5 us, exit 29.1 us; compile+link 183 ms, -O2, /usr/bin/cc)
  C speedup   :  68.40x vs VM (medians)

15. channels (producer/consumer, 500 send/recv)
  bytecode VM : median      34.98 us/run  min      34.94 us/run  cv   0.3%  (K=721 x 10)  14295632 send/recv/s
                (first check 164.3 us; best of 7: check 48.6 us, bytecode compile 40.6 us)
  native C    : median       7.34 us/run  min       7.33 us/run  cv   0.2%  (K=3230 x 10)  68131652 send/recv/s
                (process: start 137.3 us, exit 28.3 us; compile+link 281 ms, -O2, /usr/bin/cc)
  C speedup   :   4.77x vs VM (medians)

16. strings (concat/str/len/startswith/upper, 500x)
  bytecode VM : median      91.13 us/run  min      90.83 us/run  cv   0.2%  (K=279 x 10)
                (first check 147.5 us; best of 7: check 38.2 us, bytecode compile 33.7 us)
  native C    : median      14.07 us/run  min      14.01 us/run  cv   0.4%  (K=1849 x 10)
                (process: start 142.5 us, exit 28.3 us; compile+link 206 ms, -O2, /usr/bin/cc)
  C speedup   :   6.48x vs VM (medians)

17. HTTP server throughput (50 sequential GET / requests)
  bytecode VM : median    1468.50 us/run  min    1456.07 us/run  cv   0.8%  (K=16 x 10)  34048 req/s
                (first check 16970.8 us; best of 7: check 12733.3 us, bytecode compile 15812.2 us)
  native C    : median     875.76 us/run  min     869.90 us/run  cv   0.4%  (K=42 x 10)  57093 req/s
                (process: start 169.0 us, exit 34.4 us; compile+link 3381 ms, -O2, /usr/bin/cc)
  C speedup   :   1.68x vs VM (medians)

18. HTTPS/TLS round trip (30 fresh handshakes + echo)
  bytecode VM : median   17537.50 us/run  min   17492.76 us/run  cv   0.1%  (K=2 x 10)  1711 handshake+roundtrip/s
                (first check 580.0 us; best of 7: check 299.3 us, bytecode compile 276.4 us)
  native C    : median   17362.91 us/run  min   17291.82 us/run  cv   0.2%  (K=2 x 10)  1728 handshake+roundtrip/s
                (process: start 347.7 us, exit 52.4 us; compile+link 492 ms, -O2, /usr/bin/cc)
  C speedup   :   1.01x vs VM (medians)

19. text classifier: train (logistic regression, 60 epochs)
  bytecode VM : median   19024.24 us/run  min   18981.62 us/run  cv   0.5%  (K=1 x 10)  3154 epoch/s
                (first check 76544.6 us; best of 7: check 17494.0 us, bytecode compile 29270.9 us)
  native C    : median   12284.26 us/run  min   12266.67 us/run  cv   0.1%  (K=2 x 10)  4884 epoch/s
                (process: start 764.0 us, exit 63.9 us; compile+link 1015 ms, -O2, /usr/bin/cc)
  C speedup   :   1.55x vs VM (medians)

20. text classifier: predict (single-message batches, 500x)
  bytecode VM : median   21719.38 us/run  min   21636.42 us/run  cv   0.3%  (K=1 x 10)  23021 prediction/s
                (first check 74182.0 us; best of 7: check 17900.7 us, bytecode compile 29851.7 us)
  native C    : median   11996.86 us/run  min   11975.13 us/run  cv   0.1%  (K=2 x 10)  41678 prediction/s
                (process: start 765.3 us, exit 63.8 us; compile+link 1008 ms, -O2, /usr/bin/cc)
  C speedup   :   1.81x vs VM (medians)

21. JSON parse (fixed document, 400x)
  bytecode VM : median   13756.65 us/run  min   13686.04 us/run  cv   1.0%  (K=2 x 10)  29077 parse/s
                (first check 3693.9 us; best of 7: check 3070.9 us, bytecode compile 3302.2 us)
  native C    : median     966.57 us/run  min     962.87 us/run  cv   0.3%  (K=24 x 10)  413836 parse/s
                (process: start 144.1 us, exit 29.7 us; compile+link 757 ms, -O2, /usr/bin/cc)
  C speedup   :  14.23x vs VM (medians)

22. tensor matmul 64x64 F32 (pure-C kernel)
  bytecode VM : median     652.66 us/run  min     651.33 us/run  cv   0.1%  (K=36 x 10)
                (first check 178.0 us; best of 7: check 46.9 us, bytecode compile 40.7 us)
  native C    : median     413.41 us/run  min     412.83 us/run  cv   0.1%  (K=53 x 10)
                (process: start 142.0 us, exit 28.8 us; compile+link 259 ms, -O2, /usr/bin/cc)
  C speedup   :   1.58x vs VM (medians)

23. tensor matmul 64x64 F32 (CBLAS-accelerated kernel)
  bytecode VM : median     506.87 us/run  min     503.83 us/run  cv   0.4%  (K=44 x 10)
                (first check 176.0 us; best of 7: check 46.5 us, bytecode compile 39.9 us)
  native C    : median      14.96 us/run  min      14.94 us/run  cv   0.2%  (K=1269 x 10)
                (process: start 788.2 us, exit 62.4 us; compile+link 275 ms, -O2, /usr/bin/cc)
  C speedup   :  33.88x vs VM (medians)

24. keyed: Set[K] hand-written __hash__/__eq__ (n=10k)
  bytecode VM : median    4804.33 us/run  min    4799.50 us/run  cv   0.2%  (K=5 x 10)
                (first check 201.5 us; best of 7: check 55.4 us, bytecode compile 42.2 us)
  native C    : median     214.54 us/run  min     214.23 us/run  cv   0.1%  (K=110 x 10)
                (process: start 143.3 us, exit 29.8 us; compile+link 256 ms, -O2, /usr/bin/cc)
  C speedup   :  22.39x vs VM (medians)

25. keyed: Set[K] @derive[eq, hash] (n=10k)
  bytecode VM : median    1809.49 us/run  min    1758.17 us/run  cv   1.1%  (K=13 x 10)
                (first check 339.3 us; best of 7: check 60.3 us, bytecode compile 47.2 us)
  native C    : median     280.85 us/run  min     279.78 us/run  cv   0.3%  (K=96 x 10)
                (process: start 139.2 us, exit 27.7 us; compile+link 255 ms, -O2, /usr/bin/cc)
  C speedup   :   6.44x vs VM (medians)

26. keyed: Set[int] baseline (n=10k)
  bytecode VM : median    1054.89 us/run  min    1052.69 us/run  cv   0.1%  (K=22 x 10)
                (first check 153.6 us; best of 7: check 42.4 us, bytecode compile 36.3 us)
  native C    : median     146.81 us/run  min     141.45 us/run  cv   3.3%  (K=137 x 10)
                (process: start 140.0 us, exit 27.7 us; compile+link 233 ms, -O2, /usr/bin/cc)
  C speedup   :   7.19x vs VM (medians)

27. keyed: Dict[K, int] hand-written dunders (n=10k)
  bytecode VM : median    4881.94 us/run  min    4876.21 us/run  cv   0.1%  (K=5 x 10)
                (first check 172.9 us; best of 7: check 48.7 us, bytecode compile 45.4 us)
  native C    : median     271.12 us/run  min     270.63 us/run  cv   0.2%  (K=100 x 10)
                (process: start 144.2 us, exit 29.3 us; compile+link 272 ms, -O2, /usr/bin/cc)
  C speedup   :  18.01x vs VM (medians)

28. keyed: control -- K(i) built, Set[int] keyed by k.x (n=10k)
  bytecode VM : median    1533.69 us/run  min    1532.18 us/run  cv   0.2%  (K=15 x 10)
                (first check 204.6 us; best of 7: check 59.8 us, bytecode compile 45.1 us)
  native C    : median     227.75 us/run  min     225.89 us/run  cv   0.3%  (K=118 x 10)
                (process: start 139.9 us, exit 28.4 us; compile+link 256 ms, -O2, /usr/bin/cc)
  C speedup   :   6.73x vs VM (medians)

29. parallel for (CPU-bound, 2000 slots x 300-step LCG; single scheduler)
  bytecode VM : median   13426.13 us/run  min   13414.14 us/run  cv   0.1%  (K=2 x 10)  148963 slots/s
                (first check 224.2 us; best of 7: check 62.2 us, bytecode compile 58.6 us)
  native C    : median    1525.07 us/run  min    1522.74 us/run  cv   0.1%  (K=15 x 10)  1311412 slots/s
                (process: start 136.5 us, exit 29.2 us; compile+link 296 ms, -O2, /usr/bin/cc)
  C speedup   :   8.80x vs VM (medians)

30. spawn fan-out/join in a Domain (500 CPU-bound children; single scheduler)
  bytecode VM : median    3758.02 us/run  min    3730.90 us/run  cv   0.7%  (K=6 x 10)  133049 children/s
                (first check 178.1 us; best of 7: check 52.1 us, bytecode compile 44.5 us)
  native C    : median     459.43 us/run  min     459.11 us/run  cv   0.1%  (K=43 x 10)  1088307 children/s
                (process: start 139.9 us, exit 29.0 us; compile+link 265 ms, -O2, /usr/bin/cc)
  C speedup   :   8.18x vs VM (medians)

31. keyed: Dict[int, int] baseline (n=10k)
  bytecode VM : median     856.85 us/run  min     854.90 us/run  cv   0.3%  (K=27 x 10)
                (first check 149.8 us; best of 7: check 39.9 us, bytecode compile 32.3 us)
  native C    : median     172.17 us/run  min     170.01 us/run  cv   1.4%  (K=127 x 10)
                (process: start 143.7 us, exit 28.4 us; compile+link 233 ms, -O2, /usr/bin/cc)
  C speedup   :   4.98x vs VM (medians)

32. hot int loop (2M iterations: (s + i*3) % 1000003)
  bytecode VM : median   42856.77 us/run  min   42819.64 us/run  cv   0.1%  (K=1 x 10)  46667075 iters/s
                (first check 117.6 us; best of 7: check 33.5 us, bytecode compile 27.0 us)
  native C    : median    4200.80 us/run  min    4199.22 us/run  cv   0.0%  (K=5 x 10)  476099507 iters/s
                (process: start 140.0 us, exit 27.8 us; compile+link 175 ms, -O2, /usr/bin/cc)
  C speedup   :  10.20x vs VM (medians)

33. hot float loop (2M iterations: recurrence + compare + accumulate)
  bytecode VM : median   52966.82 us/run  min   52599.95 us/run  cv   0.3%  (K=1 x 10)  37759484 iters/s
                (first check 132.5 us; best of 7: check 37.9 us, bytecode compile 29.7 us)
  native C    : median    2104.65 us/run  min    2104.23 us/run  cv   0.0%  (K=11 x 10)  950276748 iters/s
                (process: start 140.3 us, exit 27.7 us; compile+link 164 ms, -O2, /usr/bin/cc)
  C speedup   :  25.17x vs VM (medians)

---- size scaling: collections, ns per op (flat = O(1), ~10x per decade = linear) ----

S1. List[int]: append, index read, index write, iterate, slice
  n=1000     VM       28.0 ns/op   native        0.9 ns/op   (30.59x)
  n=10000    VM       28.4 ns/op   native        0.6 ns/op   (50.79x)
  n=100000   VM       28.0 ns/op   native        0.6 ns/op   (45.07x)
  n=1000000  VM       28.4 ns/op   native        0.5 ns/op   (58.05x)

S2. Set[int]: add, lookup (`in`)
  n=1000     VM       49.9 ns/op   native        6.3 ns/op   (7.88x)
  n=10000    VM       52.5 ns/op   native       12.9 ns/op   (4.06x)
  n=100000   VM       57.9 ns/op   native       18.3 ns/op   (3.16x)

S3. Dict[int, int]: set, get, `in`
  n=1000     VM       31.7 ns/op   native        5.1 ns/op   (6.22x)
  n=10000    VM       32.7 ns/op   native        9.9 ns/op   (3.30x)
  n=100000   VM       38.2 ns/op   native       14.9 ns/op   (2.56x)

S4. Dict[str, int]: set, get, `in` (key built by str(i))
  n=1000     VM       93.1 ns/op   native       26.5 ns/op   (3.52x)
  n=10000    VM       93.3 ns/op   native       28.6 ns/op   (3.27x)
  n=100000   VM       97.3 ns/op   native       38.3 ns/op   (2.54x)

S5. str: concat in a loop, split, join
  n=1000     VM       30.0 ns/op   native        5.5 ns/op   (5.49x)
  n=10000    VM       28.7 ns/op   native        5.4 ns/op   (5.30x)
  n=100000   VM       29.2 ns/op   native        6.4 ns/op   (4.58x)

34. JSON encode via to_json() + serialize (order, 400x)
  bytecode VM : median   21913.30 us/run  min   21633.19 us/run  cv   0.5%  (K=1 x 10)  18254 encode/s
                (first check 5169.9 us; best of 7: check 3893.7 us, bytecode compile 3953.2 us)
  native C    : median    3835.20 us/run  min    3825.81 us/run  cv   0.2%  (K=6 x 10)  104297 encode/s
                (process: start 150.3 us, exit 29.8 us; compile+link 1269 ms, -O2, /usr/bin/cc)
  C speedup   :   5.71x vs VM (medians)

35. JSON encode via json.encode, the writer path (order, 400x)
  bytecode VM : median    9110.01 us/run  min    9081.96 us/run  cv   0.2%  (K=4 x 10)  43908 encode/s
                (first check 5216.6 us; best of 7: check 3945.6 us, bytecode compile 3966.2 us)
  native C    : median    2303.00 us/run  min    2296.87 us/run  cv   0.3%  (K=10 x 10)  173686 encode/s
                (process: start 146.9 us, exit 30.5 us; compile+link 1080 ms, -O2, /usr/bin/cc)
  C speedup   :   3.96x vs VM (medians)

36. HTML build + render (10k-row table)
  bytecode VM : median  110755.90 us/run  min  110396.90 us/run  cv   0.4%  (K=1 x 10)  90289 rows/s
                (first check 8666.6 us; best of 7: check 4195.7 us, bytecode compile 4765.7 us)
  native C    : median   12232.62 us/run  min   12142.46 us/run  cv   0.4%  (K=2 x 10)  817486 rows/s
                (process: start 149.1 us, exit 31.1 us; compile+link 871 ms, -O2, /usr/bin/cc)
  C speedup   :   9.05x vs VM (medians)

37. HTML 2000 cards, builder chain
  bytecode VM : median   45481.27 us/run  min   45296.08 us/run  cv   0.4%  (K=1 x 10)  43974 cards/s
                (first check 4997.3 us; best of 7: check 4283.6 us, bytecode compile 4870.8 us)
  native C    : median    4159.02 us/run  min    4143.21 us/run  cv   0.5%  (K=5 x 10)  480882 cards/s
                (process: start 145.0 us, exit 30.3 us; compile+link 869 ms, -O2, /usr/bin/cc)
  C speedup   :  10.94x vs VM (medians)

38. HTML 2000 cards, @template
  bytecode VM : median   48239.02 us/run  min   48039.41 us/run  cv   0.3%  (K=1 x 10)  41460 cards/s
                (first check 27957.5 us; best of 7: check 8473.7 us, bytecode compile 16857.8 us)
  native C    : median    4306.40 us/run  min    4281.67 us/run  cv   0.5%  (K=5 x 10)  464425 cards/s
                (process: start 144.8 us, exit 30.3 us; compile+link 886 ms, -O2, /usr/bin/cc)
  C speedup   :  11.20x vs VM (medians)

39. hash fast: Dict[int, int] (row 31, n=10k)
  bytecode VM : median     855.05 us/run  min     853.44 us/run  cv   0.1%  (K=27 x 10)
                (first check 143.7 us; best of 7: check 38.6 us, bytecode compile 32.3 us)
  native C    : median     174.61 us/run  min     172.58 us/run  cv   0.9%  (K=129 x 10)
                (process: start 134.5 us, exit 27.9 us; compile+link 246 ms, -O2, /usr/bin/cc)
  C speedup   :   4.90x vs VM (medians)

39. hash fast: Dict[K, int] hand __hash__ (row 27, n=10k)
  bytecode VM : median    4592.87 us/run  min    4545.13 us/run  cv   0.5%  (K=5 x 10)
                (first check 175.1 us; best of 7: check 49.7 us, bytecode compile 42.1 us)
  native C    : median     175.00 us/run  min     173.78 us/run  cv   1.1%  (K=144 x 10)
                (process: start 137.8 us, exit 28.6 us; compile+link 271 ms, -O2, /usr/bin/cc)
  C speedup   :  26.24x vs VM (medians)

39. hash fast: Dict[str, int] (row S4, n=10k)
  bytecode VM : median    2623.23 us/run  min    2621.33 us/run  cv   0.2%  (K=9 x 10)
                (first check 175.0 us; best of 7: check 50.2 us, bytecode compile 44.5 us)
  native C    : median     704.39 us/run  min     703.77 us/run  cv   0.1%  (K=56 x 10)
                (process: start 142.7 us, exit 29.5 us; compile+link 298 ms, -O2, /usr/bin/cc)
  C speedup   :   3.72x vs VM (medians)

40. hash process: Dict[int, int] (row 31, n=10k)
  bytecode VM : median     848.06 us/run  min     842.62 us/run  cv   0.3%  (K=27 x 10)
                (first check 155.1 us; best of 7: check 39.7 us, bytecode compile 33.5 us)
  native C    : median     176.49 us/run  min     173.64 us/run  cv   3.1%  (K=126 x 10)
                (process: start 143.7 us, exit 29.3 us; compile+link 246 ms, -O2, /usr/bin/cc)
  C speedup   :   4.81x vs VM (medians)

40. hash process: Dict[K, int] hand __hash__ (row 27, n=10k)
  bytecode VM : median    4784.21 us/run  min    4778.24 us/run  cv   0.1%  (K=5 x 10)
                (first check 183.2 us; best of 7: check 50.4 us, bytecode compile 42.9 us)
  native C    : median     267.60 us/run  min     266.35 us/run  cv   0.3%  (K=98 x 10)
                (process: start 143.0 us, exit 28.7 us; compile+link 281 ms, -O2, /usr/bin/cc)
  C speedup   :  17.88x vs VM (medians)

40. hash process: Dict[str, int] (row S4, n=10k)
  bytecode VM : median    2754.81 us/run  min    2750.74 us/run  cv   1.4%  (K=8 x 10)
                (first check 170.5 us; best of 7: check 47.1 us, bytecode compile 43.9 us)
  native C    : median     830.48 us/run  min     829.91 us/run  cv   0.0%  (K=48 x 10)
                (process: start 141.8 us, exit 28.7 us; compile+link 299 ms, -O2, /usr/bin/cc)
  C speedup   :   3.32x vs VM (medians)

41. hash container: Dict[int, int] (row 31, n=10k)
  bytecode VM : median    1083.67 us/run  min    1081.64 us/run  cv   0.1%  (K=22 x 10)
                (first check 151.5 us; best of 7: check 40.3 us, bytecode compile 32.0 us)
  native C    : median     481.85 us/run  min     481.38 us/run  cv   0.6%  (K=80 x 10)
                (process: start 137.3 us, exit 28.9 us; compile+link 234 ms, -O2, /usr/bin/cc)
  C speedup   :   2.25x vs VM (medians)

41. hash container: Dict[K, int] hand __hash__ (row 27, n=10k)
  bytecode VM : median    5092.46 us/run  min    5084.62 us/run  cv   0.1%  (K=4 x 10)
                (first check 177.1 us; best of 7: check 49.1 us, bytecode compile 43.5 us)
  native C    : median     551.77 us/run  min     551.10 us/run  cv   0.1%  (K=70 x 10)
                (process: start 141.8 us, exit 29.1 us; compile+link 275 ms, -O2, /usr/bin/cc)
  C speedup   :   9.23x vs VM (medians)

41. hash container: Dict[str, int] (row S4, n=10k)
  bytecode VM : median    3033.91 us/run  min    3021.77 us/run  cv   0.3%  (K=8 x 10)
                (first check 167.5 us; best of 7: check 45.6 us, bytecode compile 45.7 us)
  native C    : median    1073.24 us/run  min    1071.89 us/run  cv   0.1%  (K=19 x 10)
                (process: start 142.4 us, exit 28.7 us; compile+link 297 ms, -O2, /usr/bin/cc)
  C speedup   :   2.83x vs VM (medians)

42. TOML parse (10 KB settings file, 20x)
  bytecode VM : median  121289.51 us/run  min  119415.84 us/run  cv   2.0%  (K=1 x 10)  165 parse/s
                (first check 34728.5 us; best of 7: check 32919.5 us, bytecode compile 16865.0 us)
  native C    : median    5806.32 us/run  min    5781.58 us/run  cv   0.2%  (K=3 x 10)  3445 parse/s
                (process: start 147.0 us, exit 29.4 us; compile+link 1986 ms, -O2, /usr/bin/cc)
  C speedup   :  20.89x vs VM (medians)

43. SVG build + render (10k rects)
  bytecode VM : median  290392.86 us/run  min  287004.44 us/run  cv   0.9%  (K=1 x 10)  34436 rects/s
                (first check 36830.0 us; best of 7: check 36047.6 us, bytecode compile 44640.6 us)
  native C    : median   23298.61 us/run  min   23187.12 us/run  cv   0.3%  (K=1 x 10)  429210 rects/s
                (process: start 149.5 us, exit 30.3 us; compile+link 2767 ms, -O2, /usr/bin/cc)
  C speedup   :  12.46x vs VM (medians)

44. zlib round trip (1 MB, levels 6 and 1, streamed inflate)
  bytecode VM : median   18094.57 us/run  min   18088.91 us/run  cv   0.3%  (K=1 x 10)
                (first check 994.2 us; best of 7: check 710.6 us, bytecode compile 605.7 us)
  native C    : median   13115.54 us/run  min   13106.73 us/run  cv   2.5%  (K=2 x 10)
                (process: start 146.0 us, exit 30.9 us; compile+link 441 ms, -O2, /usr/bin/cc)
  C speedup   :   1.38x vs VM (medians)

45. XML parse + walk, then reader events (510 KB)
  bytecode VM : median  285540.78 us/run  min  283617.11 us/run  cv   0.7%  (K=1 x 10)
                (first check 18714.6 us; best of 7: check 17230.6 us, bytecode compile 19665.9 us)
  native C    : median   52485.67 us/run  min   52371.83 us/run  cv   0.1%  (K=1 x 10)
                (process: start 150.2 us, exit 31.6 us; compile+link 2028 ms, -O2, /usr/bin/cc)
  C speedup   :   5.44x vs VM (medians)

46. auto-parallel comprehension (square wave, 2000 x 100 harmonics; single scheduler)
  bytecode VM : median   23066.22 us/run  min   22984.37 us/run  cv   0.2%  (K=1 x 10)  86707 elements/s
                (first check 516.5 us; best of 7: check 119.5 us, bytecode compile 90.9 us)
  native C    : median    1456.24 us/run  min    1453.48 us/run  cv   0.8%  (K=17 x 10)  1373404 elements/s
                (process: start 168.1 us, exit 37.4 us; compile+link 227 ms, -O2, /usr/bin/cc)
  C speedup   :  15.84x vs VM (medians)

47. markdown to_html (60 KB document)
  bytecode VM : median   84054.91 us/run  min   83801.80 us/run  cv   0.3%  (K=1 x 10)
                (first check 57323.6 us; best of 7: check 57323.6 us, bytecode compile 42994.8 us)
  native C    : median    6746.90 us/run  min    6709.29 us/run  cv   0.4%  (K=4 x 10)
                (process: start 151.2 us, exit 30.4 us; compile+link 3776 ms, -O2, /usr/bin/cc)
  C speedup   :  12.46x vs VM (medians)

---- floor-amortized (per-kernel compute, engine floor divided out) ----

A1. integer hash (100-step LCG x repeat)  (3000 kernels per run)
  bytecode VM : median      2.221 us/kernel  min      2.219 us/kernel  cv   0.1%  (K=3 x 10)
                (first check 138.2 us; best of 7: check 36.5 us, bytecode compile 30.7 us)
  native C    : median      0.245 us/kernel  min      0.245 us/kernel  cv   0.2%  (K=31 x 10)
                (process: start 138.4 us, exit 28.1 us; compile+link 179 ms, -O2, /usr/bin/cc)
  C speedup   :   9.06x vs VM (medians)

A2. recursion (fibonacci x repeat)  (1000 kernels per run)
  bytecode VM : median    119.513 us/kernel  min    118.481 us/kernel  cv   0.7%  (K=1 x 10)
                (first check 145.4 us; best of 7: check 42.9 us, bytecode compile 31.1 us)
  native C    : median      2.689 us/kernel  min      2.684 us/kernel  cv   0.2%  (K=9 x 10)
                (process: start 140.0 us, exit 28.9 us; compile+link 176 ms, -O2, /usr/bin/cc)
  C speedup   :  44.44x vs VM (medians)

A3. float kernel (mandelbrot escape x repeat)  (3000 kernels per run)
  bytecode VM : median      3.695 us/kernel  min      3.687 us/kernel  cv   0.1%  (K=2 x 10)
                (first check 163.7 us; best of 7: check 46.4 us, bytecode compile 37.0 us)
  native C    : median      0.119 us/kernel  min      0.119 us/kernel  cv   0.1%  (K=59 x 10)
                (process: start 140.1 us, exit 29.0 us; compile+link 175 ms, -O2, /usr/bin/cc)
  C speedup   :  31.03x vs VM (medians)

A4. list build+sum (50-element x repeat)  (2000 kernels per run)
  bytecode VM : median      4.329 us/kernel  min      4.315 us/kernel  cv   0.1%  (K=4 x 10)
                (first check 147.9 us; best of 7: check 42.2 us, bytecode compile 39.0 us)
  native C    : median      0.057 us/kernel  min      0.056 us/kernel  cv   1.4%  (K=219 x 10)
                (process: start 140.7 us, exit 30.4 us; compile+link 188 ms, -O2, /usr/bin/cc)
  C speedup   :  76.04x vs VM (medians)

note: a steady figure is one call of the program's bench_main inside a running engine; the engine's boot and shutdown are the phases above, row 3 is one whole engine life per run.
      first check is one sample of a fresh AST; the rest are the best of 7, later checks re-reading it. Loading is untimed.
```

#### bench_multicore (unpinned: sweeps its own thread count)

```
bench_multicore: 32 logical CPUs, sweep up to 16 schedulers, scale 100%, cpu affinity off
---- paired: every scheduler shares the cluster sync pair ----
yield       n=1  32768 tasks x 20          0.7385 s     0.887 Mops/s  speedup  1.00x
yield       n=2  32768 tasks x 20          0.3702 s     1.770 Mops/s  speedup  1.99x
yield       n=4  32768 tasks x 20          0.1874 s     3.498 Mops/s  speedup  3.94x
yield       n=8  32768 tasks x 20          0.0969 s     6.765 Mops/s  speedup  7.62x
yield       n=16 32768 tasks x 20          0.0493 s    13.303 Mops/s  speedup 14.99x
spawn       n=1  1048575 nodes             0.3984 s     2.632 Mops/s  speedup  1.00x
spawn       n=2  1048575 nodes             0.2414 s     4.343 Mops/s  speedup  1.65x
spawn       n=4  1048575 nodes             0.1497 s     7.002 Mops/s  speedup  2.66x
spawn       n=8  1048575 nodes             0.1086 s     9.654 Mops/s  speedup  3.67x
spawn       n=16 1048575 nodes             0.0762 s    13.761 Mops/s  speedup  5.23x
pingpong    n=1  1 pair x 50000 rt         0.0092 s    10.842 Mops/s  speedup  1.00x  rt latency     184 ns (local mailbox, no bus)
pingpong    n=2  1 pair x 50000 rt         0.3815 s     0.262 Mops/s  speedup  0.02x  rt latency    7630 ns (via bus)
pingpong    n=4  2 pairs x 50000 rt        0.6319 s     0.317 Mops/s  speedup  0.03x  rt latency   12637 ns (via bus)
pingpong    n=8  4 pairs x 50000 rt        0.4989 s     0.802 Mops/s  speedup  0.07x  rt latency    9977 ns (via bus)
pingpong    n=16 8 pairs x 50000 rt        0.6429 s     1.244 Mops/s  speedup  0.11x  rt latency   12858 ns (via bus)
imbalance   n=1  200000 tasks, steal on    0.4197 s     0.477 Mops/s  speedup  1.00x
imbalance   n=2  200000 tasks, steal on    0.2177 s     0.919 Mops/s  speedup  1.93x  steal off 0.4205 s (on/off 1.93x)
imbalance   n=4  200000 tasks, steal on    0.1105 s     1.810 Mops/s  speedup  3.80x  steal off 0.4194 s (on/off 3.80x)
imbalance   n=8  200000 tasks, steal on    0.0706 s     2.835 Mops/s  speedup  5.95x  steal off 0.4188 s (on/off 5.94x)
imbalance   n=16 200000 tasks, steal on    0.0376 s     5.318 Mops/s  speedup 11.16x  steal off 0.4259 s (on/off 11.32x)
---- unpaired (/u): no sync pair, the velo driver's ordinary cores; an idle core parks passive in a termination group ----
yield/u     n=1  32768 tasks x 20          0.7344 s     0.892 Mops/s  speedup  1.00x  vs paired  1.01x  idled-out 0/1
yield/u     n=2  32768 tasks x 20          0.3706 s     1.768 Mops/s  speedup  1.98x  vs paired  1.00x  idled-out 0/2
yield/u     n=4  32768 tasks x 20          0.1855 s     3.534 Mops/s  speedup  3.96x  vs paired  1.01x  idled-out 0/4
yield/u     n=8  32768 tasks x 20          0.0939 s     6.982 Mops/s  speedup  7.82x  vs paired  1.03x  idled-out 0/8
yield/u     n=16 32768 tasks x 20          0.0490 s    13.381 Mops/s  speedup 15.00x  vs paired  1.01x  idled-out 0/16
spawn/u     n=1  1048575 nodes             0.3936 s     2.664 Mops/s  speedup  1.00x  vs paired  1.01x  idled-out 0/1
spawn/u     n=2  1048575 nodes             0.2321 s     4.517 Mops/s  speedup  1.70x  vs paired  1.04x  idled-out 0/2
spawn/u     n=4  1048575 nodes             0.1318 s     7.958 Mops/s  speedup  2.99x  vs paired  1.14x  idled-out 0/4
spawn/u     n=8  1048575 nodes             0.0926 s    11.325 Mops/s  speedup  4.25x  vs paired  1.17x  idled-out 0/8
spawn/u     n=16 1048575 nodes             0.0752 s    13.939 Mops/s  speedup  5.23x  vs paired  1.01x  idled-out 0/16
pingpong/u  n=1  1 pair x 50000 rt         0.0083 s    11.977 Mops/s  speedup  1.00x  vs paired  1.10x  rt latency     167 ns (local mailbox, no bus)
pingpong/u  n=2  1 pair x 50000 rt         0.0694 s     1.441 Mops/s  speedup  0.12x  vs paired  5.50x  rt latency    1387 ns (via bus)
pingpong/u  n=4  2 pairs x 50000 rt        0.0543 s     3.680 Mops/s  speedup  0.31x  vs paired 11.63x  rt latency    1087 ns (via bus)
pingpong/u  n=8  4 pairs x 50000 rt        0.0863 s     4.636 Mops/s  speedup  0.39x  vs paired  5.78x  rt latency    1726 ns (via bus)
pingpong/u  n=16 8 pairs x 50000 rt        0.2200 s     3.636 Mops/s  speedup  0.30x  vs paired  2.92x  rt latency    4401 ns (via bus)
imbalance/u n=1  200000 tasks, steal on    0.4214 s     0.475 Mops/s  speedup  1.00x  vs paired  1.00x
imbalance/u n=2  200000 tasks, steal on    0.2149 s     0.931 Mops/s  speedup  1.96x  vs paired  1.01x  steal off 0.4182 s (on/off 1.95x) idled-out 0/2
imbalance/u n=4  200000 tasks, steal on    0.1121 s     1.784 Mops/s  speedup  3.76x  vs paired  0.99x  steal off 0.4187 s (on/off 3.73x) idled-out 0/4
imbalance/u n=8  200000 tasks, steal on    0.0655 s     3.055 Mops/s  speedup  6.44x  vs paired  1.08x  steal off 0.4179 s (on/off 6.38x) idled-out 0/8
imbalance/u n=16 200000 tasks, steal on    0.0540 s     3.702 Mops/s  speedup  7.80x  vs paired  0.70x  steal off 0.4186 s (on/off 7.75x) idled-out 0/16
bench_multicore: all results verified
```

#### bench_ptrie

```
ptrie benchmark (WIDTH=6)  N=500000 keys  M=1000000 churn ops  (bare thread)
------------------------------------------------------------
insert  :   181.8 ns/op        5.50 M/s   (with GC)   ~31 live bytes/key
find hit :    34.5 ns/find     29.01 M/s
find miss:    21.0 ns/find     47.69 M/s
walk    :     4.5 ns/entry   222.50 M/s
replace :   190.0 ns/op        5.26 M/s   (with GC; reclaim is 41.1 ns/op of that)
reclaim : 10532.2 ns/call    over 3907 calls, steady pending ~1328 nodes
insert  :   322.7 ns/op        3.10 M/s   (compute only, no GC)
------------------------------------------------------------
allocation traffic (malloc+free of 48-byte node blocks):
  2 pairs/op :     4.7 ns/op
  4 pairs/op :     9.1 ns/op
  6 pairs/op :    13.6 ns/op
  8 pairs/op :    18.0 ns/op
  (a build/replace path-copies ~4 nodes for N=500000; compare to replace ns/op above)
------------------------------------------------------------
interpretation (is Phase 4 warranted?):
  - reclamation is 22% of write cost (freeing scattered nodes);
    an arena with bulk reset is where Phase 4 would help writes.
  - live overhead ~31 bytes/key -> memory is NOT a concern,
    so compaction for footprint is not justified.
  - reads allocate nothing; their cost is cache misses per level,
    addressed by a wider WIDTH (fewer levels), not the allocator.
```

#### bench_ptrie_append_off -- not run (takes its sizes as arguments; its own gate runs it)

#### bench_ptrie_append_on -- not run (takes its sizes as arguments; its own gate runs it)

#### bench_ptrie_attempts (unpinned: sweeps its own thread count)

```
bench_ptrie_attempts: scale 100%, up to 8 writers
bench_ptrie_attempts: load1 2.09 at start
one attempt = `body` reads + one increment of a shared counter; a re-run takes the commit gate
  body   W   commits    holds hold-mean-ns  hold-max-ns   reruns/c   limbo-pk  commits/s
     1   1     20000        0            0            0      0.000         64    7292138
     1   2     40000    26977          243         2831      0.674        284    3302026
     1   4     80000    75952          201         7780      0.949        154    3579351
     1   8    160000   158044          462         4860      0.988        182    1535960
    64   1      4000        0            0            0      0.000         64     871460
    64   2      8000     7945         1425         3830      0.993        128     503161
    64   4     16000    15952         1500         5960      0.997        128     597617
    64   8     32000    31830         1628        10410      0.995        126     545161
 10000   1       100        0            0            0      0.000         64       9282
 10000   2       200      197       103321       224541      0.985        126       8189
 10000   4       400      399       104385       272951      0.998        128       9517
 10000   8       800      799       104841       297331      0.999        126       9490
bench_ptrie_attempts: load1 2.09 at end
```

#### bench_ptrie_census

```
ptrie cluster census: WIDTH=6, 16-byte header, 8-byte child word
each (a)-(c) row is an alternative against today's layout; the rows are not additive

== seq ints (N=1000): 1 tries, 1000 keys, 17 nodes, 8.4 node B/key, 59.76 children/node
   sparse (1-2 children) 0.0%   dense (missing <= 2) 88.2%   leaf nodes 94.1%
   children  1:0.0% 2:0.0% 3-4:0.0% 5-8:0.0% 9-16:5.9% 17-32:0.0% 33-64:94.1%
   prefix len 0:94.1% 9:5.9%
   no prefix 94.1%, all-zero prefix 0.0% of nodes
   full 15, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 15 dense + 0 list nodes, saves 1.4%
   (a) L1 expanded child: 0 parents fold 0 children, saves 0.0% (largest parent 0 B)
   (a) L2 inline pair: 0 parents fold 0 children, saves 0.0% (largest parent 0 B)
   inline: 0 keys (0.0%) in 0 nodes
   node bytes: headers 3.2% (0.27 B/key), datamap 0.0% (0.00), inline entries 0.0% (0.00), child pointers 1.5% (0.13),
      deepest entries 95.2% (8.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 8.67 B/key (+3.2%: a header-free region saves 3.1% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 8.34 B/key (-0.8% vs node B/key); with a 12-byte header too 8.34 B/key (-0.7% vs node B/key, 1 of 17 nodes wide)
   (d) 4-byte child words: 16 words, saves 0.8%
   (e) variable-width child offsets: 1 nodes, saves 1.0% (no width tag counted)
      width 3B:100.0%
   (f) inline key suffix: 0 entries in 0 nodes, saves 0.0% (no width tag counted)
   (kb) buckets of 2..2 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)
   (kb) buckets of 2..4 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)
   (kb) buckets of 2..8 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)
   (kb) buckets of 2..16 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)

== seq ints (N=1000000): 1 tries, 1000000 keys, 15875 nodes, 8.4 node B/key, 63.99 children/node
   sparse (1-2 children) 0.0%   dense (missing <= 2) 100.0%   leaf nodes 98.4%
   children  1:0.0% 2:0.0% 3-4:0.0% 5-8:0.0% 9-16:0.0% 17-32:0.0% 33-64:100.0%
   prefix len 0:100.0% 7:0.0%
   no prefix 100.0%, all-zero prefix 0.0% of nodes
   full 15872, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 15872 dense + 0 list nodes, saves 1.5%
   (a) L1 expanded child: 0 parents fold 0 children, saves 0.0% (largest parent 0 B)
   (a) L2 inline pair: 0 parents fold 0 children, saves 0.0% (largest parent 0 B)
   inline: 0 keys (0.0%) in 0 nodes
   node bytes: headers 3.0% (0.25 B/key), datamap 0.0% (0.00), inline entries 0.0% (0.00), child pointers 1.5% (0.13),
      deepest entries 95.5% (8.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 8.63 B/key (+3.0%: a header-free region saves 2.9% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 8.32 B/key (-0.8% vs node B/key); with a 12-byte header too 8.32 B/key (-0.8% vs node B/key, 1 of 15875 nodes wide)
   (d) 4-byte child words: 15874 words, saves 0.8%
   (e) variable-width child offsets: 250 nodes, saves 0.9% (no width tag counted)
      width 3B:96.0% 4B:4.0%
   (f) inline key suffix: 0 entries in 0 nodes, saves 0.0% (no width tag counted)
   (kb) buckets of 2..2 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)
   (kb) buckets of 2..4 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)
   (kb) buckets of 2..8 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)
   (kb) buckets of 2..16 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)

== random ints (N=1000): 1 tries, 1000 keys, 287 nodes, 25.2 node B/key, 4.48 children/node
   sparse (1-2 children) 69.3%   dense (missing <= 2) 0.3%   leaf nodes 0.0%
   children  1:0.0% 2:69.3% 3-4:23.7% 5-8:1.0% 9-16:0.3% 17-32:0.3% 33-64:5.2%
   prefix len 0:99.7% 1:0.3%
   no prefix 99.7%, all-zero prefix 0.0% of nodes
   full 1, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 1 dense + 199 list nodes, saves 6.4%
   (a) L1 expanded child: 20 parents fold 262 children, saves 24.3% (largest parent 1408 B)
   (a) L2 inline pair: 20 parents fold 197 children, saves 24.4% (largest parent 976 B)
   inline: 1000 keys (100.0%) in 286 nodes
   node bytes: headers 18.2% (4.59 B/key), datamap 9.1% (2.29), inline entries 63.6% (16.00), child pointers 9.1% (2.29),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 27.57 B/key (+9.5%: a header-free region saves 8.7% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 24.07 B/key (-4.4% vs node B/key); with a 12-byte header too 23.98 B/key (-4.7% vs node B/key, 0 of 287 nodes wide)
   (d) 4-byte child words: 286 words, saves 4.5%
   (e) variable-width child offsets: 21 nodes, saves 5.4% (no width tag counted)
      width 3B:81.0% 4B:19.0%
   (f) inline key suffix: 1000 entries in 286 nodes, saves 6.5% (no width tag counted)
      key bytes 6B:94.4% 7B:5.6%
   (f) padded: suffixes padded to a word: saves 1.8%
   (f) dynamic: per-node suffix width, padded: saves 1.8%
      width 6B:94.4% 7B:5.6%
   (kb) buckets of 2..2 keys: 197 buckets hold 394 keys (39.4%), net saves 12.5% of node + bucket bytes (3.15 B/key; lost 0.0%)
      tag bytes 6B:2.0% 7B:98.0%
   (kb) buckets of 2..4 keys: 263 buckets hold 614 keys (61.4%), net saves 17.1% of node + bucket bytes (4.30 B/key; lost 0.0%)
      tag bytes 6B:0.4% 7B:99.6%
   (kb) buckets of 2..8 keys: 266 buckets hold 633 keys (63.3%), net saves 17.4% of node + bucket bytes (4.38 B/key; lost 0.0%)
      tag bytes 7B:100.0%
   (kb) buckets of 2..16 keys: 266 buckets hold 633 keys (63.3%), net saves 17.4% of node + bucket bytes (4.38 B/key; lost 0.0%)
      tag bytes 7B:100.0%

== random ints (N=1000000): 1 tries, 1000000 keys, 168601 nodes, 21.4 node B/key, 6.93 children/node
   sparse (1-2 children) 56.1%   dense (missing <= 2) 0.6%   leaf nodes 0.0%
   children  1:0.0% 2:56.1% 3-4:4.5% 5-8:2.1% 9-16:29.6% 17-32:7.2% 33-64:0.6%
   prefix len 0:99.1% 1:0.9% 2:0.0%
   no prefix 99.1%, all-zero prefix 0.0% of nodes
   full 1041, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 1041 dense + 94531 list nodes, saves 3.6%
   (a) L1 expanded child: 51897 parents fold 100184 children, saves 9.3% (largest parent 640 B)
   (a) L2 inline pair: 50544 parents fold 94218 children, saves 12.2% (largest parent 560 B)
   inline: 1000000 keys (100.0%) in 167560 nodes
   node bytes: headers 12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 23.00 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.84 B/key (-2.6% vs node B/key); with a 12-byte header too 20.59 B/key (-3.7% vs node B/key, 0 of 168601 nodes wide)
   (d) 4-byte child words: 168600 words, saves 3.2%
   (e) variable-width child offsets: 53314 nodes, saves 3.3% (no width tag counted)
      width 1B:0.0% 2B:0.1% 3B:28.3% 4B:71.6%
   (f) inline key suffix: 1000000 entries in 167560 nodes, saves 10.4% (no width tag counted)
      key bytes 3B:0.0% 4B:1.1% 5B:59.8% 6B:39.1%
   (f) padded: suffixes padded to a word: saves 6.8%
   (f) dynamic: per-node suffix width, padded: saves 6.8%
      width 3B:0.0% 4B:1.3% 5B:59.6% 6B:39.1%
   (kb) buckets of 2..2 keys: 94218 buckets hold 188436 keys (18.8%), net saves 7.0% of node + bucket bytes (1.51 B/key; lost 0.0%)
      tag bytes 5B:6.4% 6B:93.6%
   (kb) buckets of 2..4 keys: 101707 buckets hold 211750 keys (21.2%), net saves 7.7% of node + bucket bytes (1.64 B/key; lost 0.0%)
      tag bytes 5B:5.7% 6B:94.3%
   (kb) buckets of 2..8 keys: 103073 buckets hold 225551 keys (22.6%), net saves 8.0% of node + bucket bytes (1.71 B/key; lost 0.0%)
      tag bytes 5B:5.6% 6B:94.4%
   (kb) buckets of 2..16 keys: 97268 buckets hold 657868 keys (65.8%), net saves 18.8% of node + bucket bytes (4.01 B/key; lost 0.0%)
      tag bytes 5B:3.2% 6B:96.8%

== str keys, unseeded FNV (N=1000): 1 tries, 1000 keys, 285 nodes, 25.1 node B/key, 4.51 children/node
   sparse (1-2 children) 67.0%   dense (missing <= 2) 0.4%   leaf nodes 0.0%
   children  1:0.0% 2:67.0% 3-4:26.3% 5-8:0.7% 9-16:0.4% 17-32:0.4% 33-64:5.3%
   prefix len 0:99.3% 1:0.7%
   no prefix 99.3%, all-zero prefix 0.0% of nodes
   full 1, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 1 dense + 191 list nodes, saves 6.1%
   (a) L1 expanded child: 23 parents fold 257 children, saves 23.8% (largest parent 1328 B)
   (a) L2 inline pair: 23 parents fold 188 children, saves 23.2% (largest parent 1000 B)
   inline: 1000 keys (100.0%) in 284 nodes
   node bytes: headers 18.2% (4.56 B/key), datamap 9.1% (2.27), inline entries 63.7% (16.00), child pointers 9.1% (2.27),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 27.52 B/key (+9.6%: a header-free region saves 8.8% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 24.03 B/key (-4.3% vs node B/key); with a 12-byte header too 23.90 B/key (-4.8% vs node B/key, 0 of 285 nodes wide)
   (d) 4-byte child words: 284 words, saves 4.5%
   (e) variable-width child offsets: 24 nodes, saves 4.6% (no width tag counted)
      width 3B:33.3% 4B:66.7%
   (f) inline key suffix: 1000 entries in 284 nodes, saves 6.5% (no width tag counted)
      key bytes 6B:94.4% 7B:5.6%
   (f) padded: suffixes padded to a word: saves 1.8%
   (f) dynamic: per-node suffix width, padded: saves 1.8%
      width 5B:0.7% 6B:93.7% 7B:5.6%
   (kb) buckets of 2..2 keys: 188 buckets hold 376 keys (37.6%), net saves 12.0% of node + bucket bytes (3.01 B/key; lost 0.0%)
      tag bytes 6B:3.7% 7B:96.3%
   (kb) buckets of 2..4 keys: 259 buckets hold 613 keys (61.3%), net saves 17.4% of node + bucket bytes (4.37 B/key; lost 0.0%)
      tag bytes 7B:100.0%
   (kb) buckets of 2..8 keys: 261 buckets hold 623 keys (62.3%), net saves 17.5% of node + bucket bytes (4.40 B/key; lost 0.0%)
      tag bytes 7B:100.0%
   (kb) buckets of 2..16 keys: 261 buckets hold 623 keys (62.3%), net saves 17.5% of node + bucket bytes (4.40 B/key; lost 0.0%)
      tag bytes 7B:100.0%

== str keys, unseeded FNV (N=1000000): 1 tries, 1000000 keys, 168561 nodes, 21.4 node B/key, 6.93 children/node
   sparse (1-2 children) 56.0%   dense (missing <= 2) 0.6%   leaf nodes 0.0%
   children  1:0.0% 2:56.0% 3-4:4.5% 5-8:2.1% 9-16:29.6% 17-32:7.2% 33-64:0.6%
   prefix len 0:99.2% 1:0.8% 2:0.0% 3:0.0%
   no prefix 99.2%, all-zero prefix 0.0% of nodes
   full 1041, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 1041 dense + 94405 list nodes, saves 3.6%
   (a) L1 expanded child: 51861 parents fold 100177 children, saves 9.3% (largest parent 600 B)
   (a) L2 inline pair: 50471 parents fold 94053 children, saves 12.2% (largest parent 544 B)
   inline: 1000000 keys (100.0%) in 167520 nodes
   node bytes: headers 12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 23.00 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.84 B/key (-2.6% vs node B/key); with a 12-byte header too 20.58 B/key (-3.7% vs node B/key, 0 of 168561 nodes wide)
   (d) 4-byte child words: 168560 words, saves 3.2%
   (e) variable-width child offsets: 53274 nodes, saves 3.3% (no width tag counted)
      width 1B:0.0% 2B:0.1% 3B:32.0% 4B:67.8%
   (f) inline key suffix: 1000000 entries in 167520 nodes, saves 10.4% (no width tag counted)
      key bytes 3B:0.0% 4B:1.1% 5B:59.8% 6B:39.1%
   (f) padded: suffixes padded to a word: saves 6.8%
   (f) dynamic: per-node suffix width, padded: saves 6.8%
      width 3B:0.0% 4B:1.3% 5B:59.6% 6B:39.1%
   (kb) buckets of 2..2 keys: 94053 buckets hold 188106 keys (18.8%), net saves 7.0% of node + bucket bytes (1.50 B/key; lost 0.0%)
      tag bytes 4B:0.0% 5B:6.7% 6B:93.3%
   (kb) buckets of 2..4 keys: 101600 buckets hold 211645 keys (21.2%), net saves 7.7% of node + bucket bytes (1.64 B/key; lost 0.0%)
      tag bytes 5B:5.9% 6B:94.1%
   (kb) buckets of 2..8 keys: 102990 buckets hold 225434 keys (22.5%), net saves 8.0% of node + bucket bytes (1.71 B/key; lost 0.0%)
      tag bytes 5B:5.8% 6B:94.2%
   (kb) buckets of 2..16 keys: 97223 buckets hold 657917 keys (65.8%), net saves 18.8% of node + bucket bytes (4.01 B/key; lost 0.0%)
      tag bytes 5B:3.3% 6B:96.7%

== str keys, shared Dict path (N=1000000): 1 tries, 1000000 keys, 168939 nodes, 21.4 node B/key, 6.92 children/node
   sparse (1-2 children) 55.9%   dense (missing <= 2) 0.6%   leaf nodes 0.0%
   children  1:0.0% 2:55.9% 3-4:4.7% 5-8:2.1% 9-16:29.6% 17-32:7.1% 33-64:0.6%
   prefix len 0:99.1% 1:0.8% 2:0.0%
   no prefix 99.1%, all-zero prefix 0.0% of nodes
   full 1041, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 1041 dense + 94487 list nodes, saves 3.6%
   (a) L1 expanded child: 51944 parents fold 100517 children, saves 9.3% (largest parent 672 B)
   (a) L2 inline pair: 50455 parents fold 94121 children, saves 12.2% (largest parent 568 B)
   inline: 1000000 keys (100.0%) in 167898 nodes
   node bytes: headers 12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 23.01 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.85 B/key (-2.6% vs node B/key); with a 12-byte header too 20.60 B/key (-3.8% vs node B/key, 0 of 168939 nodes wide)
   (d) 4-byte child words: 168938 words, saves 3.2%
   (e) variable-width child offsets: 53336 nodes, saves 3.3% (no width tag counted)
      width 1B:0.0% 2B:0.1% 3B:32.7% 4B:67.2%
   (f) inline key suffix: 1000000 entries in 167898 nodes, saves 10.4% (no width tag counted)
      key bytes 3B:0.0% 4B:1.1% 5B:59.9% 6B:39.0%
   (f) padded: suffixes padded to a word: saves 6.8%
   (f) dynamic: per-node suffix width, padded: saves 6.8%
      width 3B:0.0% 4B:1.3% 5B:59.6% 6B:39.0%
   (kb) buckets of 2..2 keys: 94121 buckets hold 188242 keys (18.8%), net saves 7.0% of node + bucket bytes (1.51 B/key; lost 0.0%)
      tag bytes 4B:0.0% 5B:6.6% 6B:93.4%
   (kb) buckets of 2..4 keys: 101966 buckets hold 212734 keys (21.3%), net saves 7.7% of node + bucket bytes (1.65 B/key; lost 0.0%)
      tag bytes 5B:5.8% 6B:94.2%
   (kb) buckets of 2..8 keys: 103318 buckets hold 226773 keys (22.7%), net saves 8.1% of node + bucket bytes (1.72 B/key; lost 0.0%)
      tag bytes 5B:5.6% 6B:94.4%
   (kb) buckets of 2..16 keys: 97272 buckets hold 660146 keys (66.0%), net saves 18.8% of node + bucket bytes (4.03 B/key; lost 0.0%)
      tag bytes 5B:3.2% 6B:96.8%

== json dom (N=1000000): 250001 tries, 1094128 keys, 313494 nodes, 20.8 node B/key, 3.69 children/node
   sparse (1-2 children) 46.4%   dense (missing <= 2) 0.3%   leaf nodes 20.2%
   children  1:3.3% 2:43.2% 3-4:26.6% 5-8:26.6% 9-16:0.0% 17-32:0.0% 33-64:0.3%
   prefix len 0:80.1% 8:0.0% 10:19.9%
   no prefix 80.1%, all-zero prefix 0.0% of nodes
   full 991, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 991 dense + 125000 list nodes, saves 4.4%
   (a) L1 expanded child: 62500 parents fold 62500 children, saves 4.4% (largest parent 152 B)
   (a) L2 inline pair: 62500 parents fold 62500 children, saves 6.6% (largest parent 144 B)
   inline: 812500 keys (74.3%) in 250000 nodes
   node bytes: headers 22.0% (4.58 B/key), datamap 8.8% (1.83), inline entries 57.1% (11.88), child pointers 2.2% (0.46),
      deepest entries 9.9% (2.06), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 23.80 B/key (+14.3%: a header-free region saves 12.5% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.81 B/key (-0.0% vs node B/key); with a 12-byte header too 20.81 B/key (-0.0% vs node B/key, 62501 of 313494 nodes wide)
   (d) 4-byte child words: 63493 words, saves 1.1%
   (e) variable-width child offsets: 62517 nodes, saves 1.2% (no width tag counted)
      width 1B:0.0% 2B:0.1% 3B:43.8% 4B:56.1%
   (f) inline key suffix: 812500 entries in 250000 nodes, saves 0.5% (no width tag counted)
      key bytes 7B:25.0% 8B:75.0%
   (f) padded: suffixes padded to a word: saves 0.0%
   (f) dynamic: per-node suffix width, padded: saves 0.0%
      width 7B:25.0% 8B:75.0%
   (kb) buckets of 2..2 keys: 135287 buckets hold 270574 keys (24.7%), net saves 8.4% of node + bucket bytes (1.75 B/key; lost 0.4%)
      tag bytes 8B:100.0%
   (kb) buckets of 2..4 keys: 218833 buckets hold 594230 keys (54.3%), net saves 11.0% of node + bucket bytes (2.28 B/key; lost 2.2%)
      tag bytes 8B:100.0%
   (kb) buckets of 2..8 keys: 239673 buckets hold 1021301 keys (93.3%), net saves 16.5% of node + bucket bytes (3.42 B/key; lost 5.5%)
      tag bytes 8B:100.0%
   (kb) buckets of 2..16 keys: 239673 buckets hold 1021301 keys (93.3%), net saves 16.5% of node + bucket bytes (3.42 B/key; lost 5.5%)
      tag bytes 8B:100.0%

== int lists (N=1000000): 102 tries, 1000000 keys, 15992 nodes, 8.4 node B/key, 63.52 children/node
   sparse (1-2 children) 0.2%   dense (missing <= 2) 98.9%   leaf nodes 98.2%
   children  1:0.1% 2:0.1% 3-4:0.1% 5-8:0.2% 9-16:0.1% 17-32:0.3% 33-64:99.2%
   prefix len 0:99.4% 1:0.0% 8:0.1% 9:0.2% 10:0.3%
   no prefix 99.4%, all-zero prefix 0.0% of nodes
   full 15820, missing-1 0, missing-2 4
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 15824 dense + 5 list nodes, saves 1.5%
   (a) L1 expanded child: 0 parents fold 0 children, saves 0.0% (largest parent 0 B)
   (a) L2 inline pair: 2 parents fold 2 children, saves 0.0% (largest parent 368 B)
   inline: 1 keys (0.0%) in 1 nodes
   node bytes: headers 3.1% (0.26 B/key), datamap 0.0% (0.00), inline entries 0.0% (0.00), child pointers 1.5% (0.13),
      deepest entries 95.4% (8.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 8.64 B/key (+3.0%: a header-free region saves 3.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 8.32 B/key (-0.8% vs node B/key); with a 12-byte header too 8.32 B/key (-0.8% vs node B/key, 102 of 15992 nodes wide)
   (d) 4-byte child words: 15890 words, saves 0.8%
   (e) variable-width child offsets: 295 nodes, saves 0.8% (no width tag counted)
      width 3B:0.3% 4B:99.7%
   (f) inline key suffix: 1 entries in 1 nodes, saves 0.0% (no width tag counted)
      key bytes 1B:100.0%
   (f) padded: suffixes padded to a word: saves 0.0%
   (f) dynamic: per-node suffix width, padded: saves 0.0%
      width 1B:100.0%
   (kb) buckets of 2..2 keys: 10 buckets hold 20 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)
      tag bytes 1B:20.0% 8B:80.0%
   (kb) buckets of 2..4 keys: 19 buckets hold 52 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)
      tag bytes 1B:26.3% 8B:73.7%
   (kb) buckets of 2..8 keys: 34 buckets hold 148 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)
      tag bytes 1B:26.5% 8B:73.5%
   (kb) buckets of 2..16 keys: 41 buckets hold 232 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)
      tag bytes 1B:36.6% 8B:63.4%

== small sets (N=1000000): 30608 tries, 1000013 keys, 314252 nodes, 25.8 node B/key, 4.08 children/node
   sparse (1-2 children) 37.4%   dense (missing <= 2) 5.3%   leaf nodes 0.2%
   children  1:0.2% 2:37.3% 3-4:38.7% 5-8:15.6% 9-16:8.2% 17-32:0.0% 33-64:0.0%
   prefix len 0:99.3% 1:0.6% 2:0.0% 10:0.2%
   no prefix 99.3%, all-zero prefix 0.0% of nodes
   full 7192, missing-1 5894, missing-2 3714
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 16800 dense + 117173 list nodes, saves 4.2%
   (a) L1 expanded child: 45715 parents fold 223500 children, saves 19.4% (largest parent 952 B)
   (a) L2 inline pair: 45091 parents fold 113306 children, saves 12.7% (largest parent 448 B)
   inline: 999533 keys (100.0%) in 312306 nodes
   node bytes: headers 19.5% (5.03 B/key), datamap 9.7% (2.50), inline entries 62.0% (15.99), child pointers 8.8% (2.27),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 28.56 B/key (+10.7%: a header-free region saves 9.7% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 24.78 B/key (-3.9% vs node B/key); with a 12-byte header too 24.53 B/key (-4.9% vs node B/key, 480 of 314252 nodes wide)
   (d) 4-byte child words: 283644 words, saves 4.4%
   (e) variable-width child offsets: 46082 nodes, saves 4.5% (no width tag counted)
      width 2B:0.4% 3B:30.3% 4B:69.3%
   (f) inline key suffix: 999533 entries in 312306 nodes, saves 3.6% (no width tag counted)
      key bytes 5B:0.0% 6B:6.4% 7B:84.4% 8B:9.2%
   (f) padded: suffixes padded to a word: saves 0.1%
   (f) dynamic: per-node suffix width, padded: saves 0.1%
      width 5B:0.0% 6B:6.4% 7B:84.5% 8B:9.1%
   (kb) buckets of 2..2 keys: 113788 buckets hold 227576 keys (22.8%), net saves 7.1% of node + bucket bytes (1.82 B/key; lost 0.0%)
      tag bytes 6B:0.0% 7B:16.3% 8B:83.6%
   (kb) buckets of 2..4 keys: 226502 buckets hold 621185 keys (62.1%), net saves 15.0% of node + bucket bytes (3.87 B/key; lost 0.0%)
      tag bytes 6B:0.0% 7B:5.0% 8B:95.0%
   (kb) buckets of 2..8 keys: 265970 buckets hold 890317 keys (89.0%), net saves 19.0% of node + bucket bytes (4.89 B/key; lost 0.0%)
      tag bytes 7B:0.4% 8B:99.6%
   (kb) buckets of 2..16 keys: 259337 buckets hold 922361 keys (92.2%), net saves 20.0% of node + bucket bytes (5.15 B/key; lost 0.0%)
      tag bytes 7B:0.1% 8B:99.9%

== keyed ints (N=1000000): 1 tries, 1000000 keys, 593744 nodes, 26.2 node B/key, 1.84 children/node
   sparse (1-2 children) 88.8%   dense (missing <= 2) 0.2%   leaf nodes 84.2%
   children  1:84.2% 2:4.6% 3-4:1.5% 5-8:6.3% 9-16:3.2% 17-32:0.0% 33-64:0.2%
   prefix len 0:15.7% 1:0.1% 2:0.0% 3:0.0% 4:0.2% 5:9.3% 6:74.8% 7:0.0%
   no prefix 15.7%, all-zero prefix 0.0% of nodes
   full 1009, missing-1 29, missing-2 3
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 1041 dense + 527456 list nodes, saves 16.1%
   (a) L1 expanded child: 0 parents fold 0 children, saves 0.0% (largest parent 0 B)
   (a) L2 inline pair: 0 parents fold 0 children, saves 0.0% (largest parent 0 B)
   inline: 0 keys (0.0%) in 0 nodes
   node bytes: headers 36.2% (9.50 B/key), datamap 0.0% (0.00), inline entries 0.0% (0.00), child pointers 18.1% (4.75),
      deepest entries 30.5% (8.00), bucket masks 15.2% (4.00); buckets (outside node B/key) 20000000 B
   (o) node bytes as malloc chunks 31.48 B/key (+19.9%: a header-free region saves 16.6% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 24.01 B/key (-8.5% vs node B/key); with a 12-byte header too 27.72 B/key (+5.6% vs node B/key, 497077 of 593744 nodes wide)
   (d) 4-byte child words: 593743 words, saves 9.0%
   (e) variable-width child offsets: 93744 nodes, saves 9.1% (no width tag counted)
      width 1B:0.1% 2B:0.4% 3B:5.6% 4B:94.0%
   (f) inline key suffix: n/a for 593744 keyed nodes (the stored word is the key; its path, the hash, is not stored)
   (kb) buckets of 2..2 keys: 500000 buckets hold 1000000 keys (100.0%), net saves 26.0% of node + bucket bytes (12.01 B/key; lost 0.0%)
      tag bytes 3B:0.0% 4B:0.2% 5B:11.0% 6B:88.8%
   (kb) buckets of 2..4 keys: 472713 buckets hold 1000000 keys (100.0%), net saves 28.8% of node + bucket bytes (13.31 B/key; lost 0.0%)
      tag bytes 5B:0.7% 6B:99.3%
   (kb) buckets of 2..8 keys: 452932 buckets hold 1000000 keys (100.0%), net saves 30.1% of node + bucket bytes (13.91 B/key; lost 0.0%)
      tag bytes 5B:0.0% 6B:100.0%
   (kb) buckets of 2..16 keys: 271245 buckets hold 1000000 keys (100.0%), net saves 39.8% of node + bucket bytes (18.40 B/key; lost 0.0%)
      tag bytes 6B:100.0%

== keyed str, shared Dict (N=1000): 1 tries, 1000 keys, 268 nodes, 24.6 node B/key, 4.73 children/node
   sparse (1-2 children) 63.8%   dense (missing <= 2) 0.4%   leaf nodes 0.0%
   children  1:0.0% 2:63.8% 3-4:28.4% 5-8:1.5% 9-16:0.4% 17-32:0.0% 33-64:6.0%
   prefix len 0:99.6% 1:0.4%
   no prefix 99.6%, all-zero prefix 0.0% of nodes
   full 1, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 1 dense + 171 list nodes, saves 5.6%
   (a) L1 expanded child: 18 parents fold 244 children, saves 23.3% (largest parent 1432 B)
   (a) L2 inline pair: 18 parents fold 171 children, saves 21.7% (largest parent 952 B)
   inline: 1000 keys (100.0%) in 267 nodes
   node bytes: headers 17.5% (4.29 B/key), datamap 8.7% (2.14), inline entries 65.1% (16.00), child pointers 8.7% (2.14),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 26.78 B/key (+9.1%: a header-free region saves 8.3% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 23.53 B/key (-4.2% vs node B/key); with a 12-byte header too 23.46 B/key (-4.5% vs node B/key, 0 of 268 nodes wide)
   (d) 4-byte child words: 267 words, saves 4.3%
   (e) variable-width child offsets: 19 nodes, saves 4.3% (no width tag counted)
      width 4B:100.0%
   (f) inline key suffix: n/a for 268 keyed nodes (the stored word is the key; its path, the hash, is not stored)
   (kb) buckets of 2..2 keys: 171 buckets hold 342 keys (34.2%), net saves 5.6% of node + bucket bytes (1.37 B/key; lost 0.0%)
      tag bytes 1B:100.0%
   (kb) buckets of 2..4 keys: 245 buckets hold 584 keys (58.4%), net saves 8.1% of node + bucket bytes (1.99 B/key; lost 0.0%)
      tag bytes 1B:99.6% 2B:0.4%
   (kb) buckets of 2..8 keys: 249 buckets hold 607 keys (60.7%), net saves 8.3% of node + bucket bytes (2.05 B/key; lost 0.0%)
      tag bytes 1B:99.2% 2B:0.8%
   (kb) buckets of 2..16 keys: 249 buckets hold 607 keys (60.7%), net saves 8.3% of node + bucket bytes (2.05 B/key; lost 0.0%)
      tag bytes 1B:99.2% 2B:0.8%

== keyed str, shared Dict (N=1000000): 1 tries, 1000000 keys, 168939 nodes, 21.4 node B/key, 6.92 children/node
   sparse (1-2 children) 55.9%   dense (missing <= 2) 0.6%   leaf nodes 0.0%
   children  1:0.0% 2:55.9% 3-4:4.7% 5-8:2.1% 9-16:29.6% 17-32:7.1% 33-64:0.6%
   prefix len 0:99.1% 1:0.8% 2:0.0%
   no prefix 99.1%, all-zero prefix 0.0% of nodes
   full 1041, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 1041 dense + 94487 list nodes, saves 3.6%
   (a) L1 expanded child: 51944 parents fold 100517 children, saves 9.3% (largest parent 672 B)
   (a) L2 inline pair: 50455 parents fold 94121 children, saves 12.2% (largest parent 568 B)
   inline: 1000000 keys (100.0%) in 167898 nodes
   node bytes: headers 12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 23.01 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.85 B/key (-2.6% vs node B/key); with a 12-byte header too 20.60 B/key (-3.8% vs node B/key, 0 of 168939 nodes wide)
   (d) 4-byte child words: 168938 words, saves 3.2%
   (e) variable-width child offsets: 53336 nodes, saves 3.2% (no width tag counted)
      width 1B:0.0% 2B:0.1% 3B:25.2% 4B:74.7%
   (f) inline key suffix: n/a for 168939 keyed nodes (the stored word is the key; its path, the hash, is not stored)
   (kb) buckets of 2..2 keys: 94121 buckets hold 188242 keys (18.8%), net saves 3.5% of node + bucket bytes (0.75 B/key; lost 0.0%)
      tag bytes 1B:99.6% 2B:0.4%
   (kb) buckets of 2..4 keys: 101966 buckets hold 212734 keys (21.3%), net saves 3.9% of node + bucket bytes (0.83 B/key; lost 0.0%)
      tag bytes 1B:99.5% 2B:0.5% 3B:0.0%
   (kb) buckets of 2..8 keys: 103318 buckets hold 226773 keys (22.7%), net saves 4.0% of node + bucket bytes (0.86 B/key; lost 0.0%)
      tag bytes 1B:99.3% 2B:0.7% 3B:0.0%
   (kb) buckets of 2..16 keys: 97272 buckets hold 660146 keys (66.0%), net saves 8.4% of node + bucket bytes (1.81 B/key; lost 0.0%)
      tag bytes 1B:88.0% 2B:11.9% 3B:0.1%

== keyed points, shared Dict (N=1000000): 1 tries, 1000000 keys, 168859 nodes, 21.4 node B/key, 6.92 children/node
   sparse (1-2 children) 56.1%   dense (missing <= 2) 0.6%   leaf nodes 0.0%
   children  1:0.0% 2:56.1% 3-4:4.5% 5-8:2.1% 9-16:29.6% 17-32:7.1% 33-64:0.6%
   prefix len 0:99.1% 1:0.9% 2:0.0%
   no prefix 99.1%, all-zero prefix 0.0% of nodes
   full 1041, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 1041 dense + 94679 list nodes, saves 3.6%
   (a) L1 expanded child: 51920 parents fold 100388 children, saves 9.3% (largest parent 664 B)
   (a) L2 inline pair: 50470 parents fold 94341 children, saves 12.2% (largest parent 592 B)
   inline: 1000000 keys (100.0%) in 167818 nodes
   node bytes: headers 12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 23.01 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.85 B/key (-2.6% vs node B/key); with a 12-byte header too 20.59 B/key (-3.8% vs node B/key, 0 of 168859 nodes wide)
   (d) 4-byte child words: 168858 words, saves 3.2%
   (e) variable-width child offsets: 53341 nodes, saves 3.3% (no width tag counted)
      width 1B:0.0% 2B:0.1% 3B:26.1% 4B:73.8%
   (f) inline key suffix: n/a for 168859 keyed nodes (the stored word is the key; its path, the hash, is not stored)
   (kb) buckets of 2..2 keys: 94341 buckets hold 188682 keys (18.9%), net saves 3.5% of node + bucket bytes (0.75 B/key; lost 0.0%)
      tag bytes 1B:99.6% 2B:0.4% 3B:0.0%
   (kb) buckets of 2..4 keys: 101923 buckets hold 212292 keys (21.2%), net saves 3.9% of node + bucket bytes (0.83 B/key; lost 0.0%)
      tag bytes 1B:99.5% 2B:0.5% 3B:0.0%
   (kb) buckets of 2..8 keys: 103337 buckets hold 226554 keys (22.7%), net saves 4.0% of node + bucket bytes (0.86 B/key; lost 0.0%)
      tag bytes 1B:99.4% 2B:0.6% 3B:0.0%
   (kb) buckets of 2..16 keys: 97286 buckets hold 659833 keys (66.0%), net saves 8.4% of node + bucket bytes (1.81 B/key; lost 0.0%)
      tag bytes 1B:88.2% 2B:11.8% 3B:0.1%
```

#### bench_ptrie_shapes

```
bench_ptrie_shapes (ptrie WIDTH=6)  seed 5220  queries 1000  min clock 50 ms  query budget 300 ms
bytes: the structure's own requested bytes per key, key text excluded (B+text adds the str a key word points at); hash+sort's includes its sorted index (4 B/key)

== words  n=1000  avg len 9.7  max len 22  avg shared prefix with the previous key 2.7  (keys built in 1 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     110.5    110.4     30.9     30.3     40.9     5.57      4.1    17.98     25.3     35.9     88.6
radix             48.0     36.1     28.1     28.7      4.1     0.06      4.1     1.16     49.3     49.3        -
sorted-array      33.5      7.0     65.1     67.6      0.7     0.11      4.1     0.30     16.4     27.1     35.6
btree             21.5     22.8     64.5     70.2      0.7     0.11      4.1     0.34     25.0     35.7        -
hash+sort         13.4     13.4     21.9     25.7      0.7     0.12      4.1     0.35     53.2     63.9     21.2

== urls  n=1000  avg len 53.2  max len 103  avg shared prefix with the previous key 28.0  (keys built in 1 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     128.3    127.2     45.3     41.8     42.8    11.95    134.4    18.50     25.0     79.3    100.4
radix             65.1     57.2     47.8     44.6      4.2     0.63    134.4     1.10     67.1     67.1        -
sorted-array      34.8      7.0     69.0     68.7      0.7     0.40    134.4     0.33     16.4     70.7     36.4
btree             22.8     24.7     67.4     70.3      0.7     0.40    134.4     0.38     26.1     80.4        -
hash+sort         21.1     21.1     35.6     36.2      0.7     0.45    134.4     0.39     53.2    107.4     22.7

== symbols  n=1000  avg len 41.6  max len 78  avg shared prefix with the previous key 21.4  (keys built in 1 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     125.1    124.5     43.7     40.9     41.3    10.49    117.4    18.67     25.3     68.0     96.6
radix             56.3     48.2     40.5     38.6      4.2     0.55    117.4     1.16     61.4     61.4        -
sorted-array      34.9      6.8     67.4     67.3      0.7     0.37    117.4     0.33     16.4     59.1     35.5
btree             22.5     23.5     65.7     67.7      0.7     0.35    117.4     0.37     26.7     69.3        -
hash+sort         19.0     18.9     34.2     34.7      0.7     0.41    117.4     0.39     53.2     95.8     22.5

== ipv4  n=1000  avg len 12.8  max len 14  avg shared prefix with the previous key 9.0  (keys built in 1 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     113.9    113.9     29.5     27.9     41.5     5.88      1.8    18.43     25.4     39.2     88.5
radix             59.4     41.1     35.0     34.4      4.5     0.06      1.8     1.14     47.0     47.0        -
sorted-array      34.5      7.0     69.7     73.8      0.7     0.11      1.8     0.31     16.4     30.3     36.4
btree             21.7     22.8     69.9     70.6      0.7     0.11      1.8     0.35     26.7     40.5        -
hash+sort         14.5     14.5     20.0     23.5      0.7     0.12      1.8     0.38     53.2     67.0     21.5

== u64  n=1000  avg len 8.0  max len 8  avg shared prefix with the previous key 0.0  (keys built in 0 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-plain       97.5     89.3     13.6     14.2      3.4        -        -     2.22     25.3     25.3     44.0
radix             32.6     24.6      9.7      8.3      5.1        -        -     0.97     42.1     42.1        -
sorted-array      25.4      4.9     39.9     35.0      0.7        -        -     0.12     16.4     16.4     36.6
btree             13.2     14.4     39.5     34.8      0.7        -        -     0.12     26.1     26.1        -
hash+sort          5.1      4.9      7.1     11.6      0.7        -        -     0.13     53.2     53.2     16.5

== words  n=100000  avg len 10.8  max len 26  avg shared prefix with the previous key 4.7  (keys built in 57 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     194.7    192.7     53.4     47.4    168.8  1266.40    365.9  1686.99     26.1     37.9    139.7
radix             99.8     71.3     79.6     77.2     18.2     5.87    345.7     2.22     47.2     47.2        -
sorted-array         -      8.6    179.2    180.7      0.7     1.36    345.7     0.54     21.0     32.8    159.9
btree            178.6     58.6    179.8    183.6      0.8     1.48    345.7     0.62     25.5     37.3        -
hash+sort         43.0     44.8     35.1     36.7      0.7     1.96    345.7     0.76     66.9     78.7    167.1

== urls  n=100000  avg len 54.8  max len 123  avg shared prefix with the previous key 30.0  (keys built in 88 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     230.8    228.7     83.7     82.3    187.4  1437.52   1554.9  1740.31     26.1     81.9    180.4
radix            151.8    100.1    136.4    134.5     20.3    19.94   1226.7     2.60     67.5     67.5        -
sorted-array         -     10.7    206.7    216.8      0.7     5.02   1226.7     0.67     21.0     76.8    193.5
btree            256.3    111.1    217.1    227.4      0.8     5.46   1226.7     0.78     25.6     81.4        -
hash+sort         71.6     76.3     62.2     74.4      0.7     7.31   1226.7     1.00     66.9    122.7    187.5

== symbols  n=100000  avg len 41.9  max len 105  avg shared prefix with the previous key 22.3  (keys built in 82 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     220.1    219.7     75.2     71.8    179.8  1309.52   1078.7  1712.94     26.1     69.0    172.2
radix            134.2     92.6    111.0    116.4     20.1    12.52    860.7     2.58     61.2     61.2        -
sorted-array         -      9.7    200.2    206.3      0.7     3.15    860.7     0.63     21.0     63.9    167.9
btree            193.8     63.1    204.7    212.6      0.8     3.50    860.7     0.74     25.6     68.6        -
hash+sort         65.0     67.6     58.4     62.6      0.7     4.69    860.7     0.94     66.9    109.9    180.3

== ipv4  n=100000  avg len 13.3  max len 15  avg shared prefix with the previous key 10.6  (keys built in 48 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     193.3    195.3     52.7     47.0    168.7  1077.61      4.6  1670.73     26.1     40.3    138.0
radix            117.2     70.2    101.8     95.3     13.6     0.15      4.8     1.79     48.5     48.5        -
sorted-array         -      8.4    186.9    185.2      0.7     0.23      4.8     0.53     21.0     35.2    160.5
btree            183.1     58.7    184.2    187.8      0.8     0.24      4.8     0.62     25.5     39.8        -
hash+sort         41.5     41.0     33.8     35.4      0.7     0.31      4.8     0.78     66.9     81.2    167.9

== u64  n=100000  avg len 8.0  max len 8  avg shared prefix with the previous key 0.0  (keys built in 16 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-plain      160.9    140.8     25.7     23.2      6.9        -        -   355.91     26.1     26.1    111.0
radix             39.1     26.6     26.2     22.5     10.1        -        -     1.33     43.7     43.7        -
sorted-array         -      4.1     79.2     75.9      0.7        -        -     0.16     21.0     21.0     87.9
btree             81.2     21.6     80.9     79.3      0.8        -        -     0.21     25.4     25.4        -
hash+sort         22.7     23.5      8.8     12.5      0.7        -        -     0.29     66.9     66.9     91.7

== words  n=1000000  avg len 11.1  max len 27  avg shared prefix with the previous key 6.0  (keys built in 807 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     326.4    316.6    165.4    143.5    274.6 37966.29   2662.2 43088.25     21.4     33.5    267.7
radix            273.3    141.8    348.1    334.5     54.2   137.62   3202.6     5.90     47.7     47.7        -
sorted-array         -     29.6    405.0    408.3      0.7    29.07   3202.6     1.59     16.8     28.9    258.2
btree            385.1    116.1    452.7    462.8      1.2    37.11   3202.6     1.90     25.5     37.6        -
hash+sort        130.9    133.1    135.2    152.4      2.7    57.14   3202.6     3.02     54.3     66.5    289.5

== urls  n=1000000  avg len 53.9  max len 125  avg shared prefix with the previous key 29.2  (keys built in 1113 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     360.3    357.7    205.6    198.7    320.6 39370.83    349.5 44711.76     21.4     76.3    305.0
radix            326.8    189.2    417.8    345.3     73.1    75.72   2622.7     7.84     67.3     67.3        -
sorted-array         -     33.7    492.6    495.7      0.7    14.88   2622.7     1.96     16.8     71.7    302.7
btree            463.7    154.2    546.1    552.5      1.3    17.57   2622.7     2.28     25.5     80.4        -
hash+sort        155.1    160.0    169.7    176.7      2.6    24.90   2622.7     3.34     54.3    109.3    326.1

== symbols  n=1000000  avg len 41.6  max len 108  avg shared prefix with the previous key 22.0  (keys built in 1037 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     356.2    352.9    195.2    171.1    316.7 39017.58    406.9 45456.81     21.4     64.0    294.0
radix            294.0    181.1    361.5    311.6     70.5    50.85   1841.5     7.48     61.0     61.0        -
sorted-array         -     32.3    474.3    481.6      0.7    10.15   1841.5     1.88     16.8     59.3    296.0
btree            451.1    149.9    529.7    539.4      1.2    11.54   1841.5     2.17     25.4     68.0        -
hash+sort        151.4    151.3    163.0    174.2      2.6    16.73   1841.5     3.26     54.3     96.9    312.0

== ipv4  n=1000000  avg len 13.2  max len 15  avg shared prefix with the previous key 10.6  (keys built in 665 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     320.2    316.1    160.7    141.6    278.0 37518.85      3.2 43206.93     21.4     35.6    260.1
radix            281.9    138.2    397.6    300.2     46.4     0.57      5.4     5.17     48.0     48.0        -
sorted-array         -     28.3    412.6    419.6      0.7     0.55      5.4     1.72     16.8     31.0    264.6
btree            393.8    123.3    459.8    475.7      1.2     0.71      5.4     1.84     25.5     39.7        -
hash+sort        122.1    121.1    133.4    149.9      2.7     1.08      5.4     2.86     54.3     68.5    291.3

== u64  n=1000000  avg len 8.0  max len 8  avg shared prefix with the previous key 0.0  (keys built in 241 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-plain      193.1    165.6     56.4     34.1      6.2        -        -  2509.63     21.4     21.4    130.6
radix             61.1     23.6     93.4     33.2     25.1        -        -     2.78     39.0     39.0        -
sorted-array         -      4.6    126.7    114.2      0.7        -        -     0.22     16.8     16.8    105.5
btree            110.4     25.9    134.4    124.6      1.2        -        -     0.30     25.4     25.4        -
hash+sort         31.7     32.2     25.6     38.1      2.6        -        -     0.98     54.3     54.3    122.5

all answers match the oracle
```

#### bench_ptrie_writers (unpinned: sweeps its own thread count)

```
writers S=4 N=20000 M=20000 own build      9.695 Mops/s      8.3 ms
writers S=4 N=20000 M=20000 own replace   10.473 Mops/s      7.6 ms
writers S=4 N=20000 M=20000 own destroy  915.112 Mops/s      0.1 ms
writers peak RSS 16964 KB, after 16368 KB
```

#### bench_regex

```
bench_regex: 1000000-byte subjects, best of 5
row                                       ns/byte    matched
literal-run, group 0 only                   11.08    1000000
alternation*, group 0 only                   9.46    1000000
class+digits, group 0 only                  11.89     999999
non-quantified groups                       27.72    1000000
quantified group (ab)+                      13.38    1000000
quantified group (\d+)(,\d+)*               19.27    1000000
nested quantified ((a|b)c)*                 17.50    1000000
scanner (3 rules)                           13.60    1000000
```

#### bench_served_dict

```
tasks per client scheduler: 1
inbox: lanes
served_dict round1 shared S=1 read=95% uniform ops/s 15025584 p50 40 p99 160 p99.9 208 ns scheduler ops/s min 15025584 max 15025584
served_dict round2 shared S=1 read=95% uniform ops/s 15027689 p50 40 p99 160 p99.9 208 ns scheduler ops/s min 15027689 max 15027689
served_dict round3 shared S=1 read=95% uniform ops/s 15022174 p50 40 p99 160 p99.9 208 ns scheduler ops/s min 15022174 max 15022174
served_dict summary shared S=1 read=95% uniform ops/s median 15025584 min 15022174 max 15027689 p99.9 median 208 ns rounds 3
served_dict round1 served S=1 read=95% uniform ops/s 2608513 p50 320 p99 384 p99.9 640 ns scheduler ops/s min 2608513 max 2608513
served_dict round2 served S=1 read=95% uniform ops/s 2603834 p50 320 p99 416 p99.9 640 ns scheduler ops/s min 2603834 max 2603834
served_dict round3 served S=1 read=95% uniform ops/s 2604380 p50 320 p99 416 p99.9 640 ns scheduler ops/s min 2604380 max 2604380
served_dict summary served S=1 read=95% uniform ops/s median 2604380 min 2603834 max 2608513 p99.9 median 640 ns rounds 3
served_dict round1 shared S=1 read=5% uniform ops/s 5048515 p50 160 p99 208 p99.9 2816 ns scheduler ops/s min 5048515 max 5048515
served_dict round2 shared S=1 read=5% uniform ops/s 5061325 p50 160 p99 208 p99.9 2560 ns scheduler ops/s min 5061325 max 5061325
served_dict round3 shared S=1 read=5% uniform ops/s 5004723 p50 160 p99 240 p99.9 2816 ns scheduler ops/s min 5004723 max 5004723
served_dict summary shared S=1 read=5% uniform ops/s median 5048515 min 5004723 max 5061325 p99.9 median 2816 ns rounds 3
served_dict round1 served S=1 read=5% uniform ops/s 2607735 p50 320 p99 416 p99.9 640 ns scheduler ops/s min 2607735 max 2607735
served_dict round2 served S=1 read=5% uniform ops/s 2448724 p50 352 p99 448 p99.9 640 ns scheduler ops/s min 2448724 max 2448724
served_dict round3 served S=1 read=5% uniform ops/s 2473776 p50 352 p99 416 p99.9 640 ns scheduler ops/s min 2473776 max 2473776
served_dict summary served S=1 read=5% uniform ops/s median 2473776 min 2448724 max 2607735 p99.9 median 640 ns rounds 3
served_dict round1 shared S=2 read=95% uniform ops/s 23233856 p50 48 p99 224 p99.9 320 ns scheduler ops/s min 11585442 max 11648414
served_dict round2 shared S=2 read=95% uniform ops/s 23266849 p50 48 p99 224 p99.9 320 ns scheduler ops/s min 11607442 max 11659407
served_dict round3 shared S=2 read=95% uniform ops/s 23126562 p50 48 p99 224 p99.9 320 ns scheduler ops/s min 11555473 max 11571088
served_dict summary shared S=2 read=95% uniform ops/s median 23233856 min 23126562 max 23266849 p99.9 median 320 ns rounds 3
served_dict round1 served S=2 read=95% uniform ops/s 1616480 p50 1152 p99 1408 p99.9 2048 ns scheduler ops/s min 794230 max 822250
served_dict round2 served S=2 read=95% uniform ops/s 1741377 p50 1152 p99 1536 p99.9 2304 ns scheduler ops/s min 688492 max 1052885
served_dict round3 served S=2 read=95% uniform ops/s 1847511 p50 1152 p99 1408 p99.9 2048 ns scheduler ops/s min 615102 max 1232409
served_dict summary served S=2 read=95% uniform ops/s median 1741377 min 1616480 max 1847511 p99.9 median 2048 ns rounds 3
served_dict round1 shared S=2 read=5% uniform ops/s 5547202 p50 320 p99 512 p99.9 18432 ns scheduler ops/s min 2764257 max 2782945
served_dict round2 shared S=2 read=5% uniform ops/s 5511643 p50 320 p99 512 p99.9 18432 ns scheduler ops/s min 2755181 max 2756461
served_dict round3 shared S=2 read=5% uniform ops/s 5514440 p50 320 p99 512 p99.9 18432 ns scheduler ops/s min 2757092 max 2757348
served_dict summary shared S=2 read=5% uniform ops/s median 5514440 min 5511643 max 5547202 p99.9 median 18432 ns rounds 3
served_dict round1 served S=2 read=5% uniform ops/s 1657240 p50 1152 p99 1408 p99.9 2048 ns scheduler ops/s min 756922 max 900318
served_dict round2 served S=2 read=5% uniform ops/s 1599408 p50 1152 p99 1408 p99.9 2048 ns scheduler ops/s min 792680 max 806728
served_dict round3 served S=2 read=5% uniform ops/s 2448626 p50 320 p99 1408 p99.9 1792 ns scheduler ops/s min 169176 max 2279450
served_dict summary served S=2 read=5% uniform ops/s median 1657240 min 1599408 max 2448626 p99.9 median 2048 ns rounds 3
served_dict round1 shared S=4 read=95% uniform ops/s 22518016 p50 48 p99 240 p99.9 352 ns scheduler ops/s min 5576757 max 5660897
served_dict round2 shared S=4 read=95% uniform ops/s 22145363 p50 60 p99 256 p99.9 384 ns scheduler ops/s min 5439194 max 5706188
served_dict round3 shared S=4 read=95% uniform ops/s 22037747 p50 60 p99 256 p99.9 384 ns scheduler ops/s min 5382078 max 5674171
served_dict summary shared S=4 read=95% uniform ops/s median 22145363 min 22037747 max 22518016 p99.9 median 384 ns rounds 3
served_dict round1 served S=4 read=95% uniform ops/s 1585093 p50 1792 p99 2304 p99.9 3072 ns scheduler ops/s min 139152 max 520815
served_dict round2 served S=4 read=95% uniform ops/s 1565879 p50 1792 p99 2304 p99.9 3072 ns scheduler ops/s min 32054 max 512269
served_dict round3 served S=4 read=95% uniform ops/s 1602330 p50 1792 p99 2560 p99.9 3072 ns scheduler ops/s min 235507 max 532881
served_dict summary served S=4 read=95% uniform ops/s median 1585093 min 1565879 max 1602330 p99.9 median 3072 ns rounds 3
served_dict round1 shared S=4 read=5% uniform ops/s 3286600 p50 448 p99 960 p99.9 65536 ns scheduler ops/s min 813523 max 830418
served_dict round2 shared S=4 read=5% uniform ops/s 3187367 p50 448 p99 960 p99.9 65536 ns scheduler ops/s min 794093 max 799975
served_dict round3 shared S=4 read=5% uniform ops/s 3191429 p50 448 p99 960 p99.9 65536 ns scheduler ops/s min 780275 max 825542
served_dict summary shared S=4 read=5% uniform ops/s median 3191429 min 3187367 max 3286600 p99.9 median 65536 ns rounds 3
served_dict round1 served S=4 read=5% uniform ops/s 1548271 p50 1792 p99 2304 p99.9 2816 ns scheduler ops/s min 220216 max 607310
served_dict round2 served S=4 read=5% uniform ops/s 1551843 p50 1920 p99 3072 p99.9 3840 ns scheduler ops/s min 238530 max 467770
served_dict round3 served S=4 read=5% uniform ops/s 1579118 p50 1152 p99 1408 p99.9 2304 ns scheduler ops/s min 202 max 796004
served_dict summary served S=4 read=5% uniform ops/s median 1551843 min 1548271 max 1579118 p99.9 median 2816 ns rounds 3
```

#### bench_shared_coll (unpinned: sweeps its own thread count)

```
# Shared collections through the language (bench/shared_coll)

| Field | Value |
|---|---|
| Timestamp (UTC) | 2026-12-19T05:31:52Z |
| Timestamp (local) | 2026-12-19 07:31:52 +0200 |
| Velo version | 0.1.5 |
| CPU | AMD Ryzen 9 9950X 16-Core Processor (16 cores / 32 threads) |
| Cache | L1d 768 KiB (16 instances) / L2 16 MiB (16 instances) / L3 64 MiB (2 instances) |
| Memory | 30.0 GB |
| OS | Ubuntu 26.04.1 LTS (kernel 7.0.0-48-generic) |
| Compiler | cc (Ubuntu 15.2.0-16ubuntu1) 15.2.0 |
| libc | ldd (Ubuntu GLIBC 2.43-2ubuntu2.8) 2.43 (dynamic) |
| Git hash | 3f46a6901 (DIRTY (uncommitted changes present: docs/reports/0.1.5/)) |
| Git hash (full) | 3f46a69016dc954c1295575ecc1c41a53043b056 |
| Build type | Release |
| VELO_TENSOR_ACCEL | ON |
| VELO_HAVE_CBLAS | 1 |
| VELO_EXTERN (FFI) | ON |
| VELO_HAVE_SQLITE3 | 1 |
| CPU affinity | off |
| Load average (1/5/15m) | 6.97 3.37 1.50 |


Profile `report`, build `build-rel`. 1-minute load at run start: min 2.37, max 7.06; at the end 6.97. A row measured above load 1 is not an idle-box number.

## Speed (Mops/s, best of the trials ± spread)

W = S client tasks, one per scheduler. `served` is the served Dict (every op one message to its owner task, gitea #1189), `sv/sh` it over the shared Dict; `ratio` is the shared Dict over the best control (owner or batching owner) at the same S; `active` counts the schedulers whose slice time reached a tenth of the busiest one's in the shared Dict run (VELO_SCHEDSTATS). The floor rows are one task: a local `Dict` and a `shared Dict`.

### native, rand keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 54.39 | | | | | | |
| 99 | shared Dict floor | 41.99 | | | | | | |
| 99 | 1 | 42.06 | 3.05 | 0.07x | 2.71 | 24.41 | 1.7x | 1/1 |
| 99 | 8 | 185.80 | 5.73 | 0.03x | 1.86 | 27.09 | 6.9x | 8/8 |
| 99 | 32 | 152.57 | 2.22 | 0.01x | 1.98 | 18.52 | 8.2x | 32/32 |
| 90 | Dict floor | 48.50 | | | | | | |
| 90 | shared Dict floor | 30.27 | | | | | | |
| 90 | 1 | 30.12 | 3.04 | 0.10x | 2.67 | 22.95 | 1.3x | 1/1 |
| 90 | 8 | 40.60 | 5.23 | 0.13x | 2.22 | 17.28 | 2.3x | 8/8 |
| 90 | 32 | 29.48 | 1.26 | 0.04x | 1.23 | 9.94 | 3.0x | 32/32 |
| 50 | Dict floor | 36.30 | | | | | | |
| 50 | shared Dict floor | 13.11 | | | | | | |
| 50 | 1 | 13.21 | 3.04 | 0.23x | 2.58 | 19.51 | 0.7x | 1/1 |
| 50 | 8 | 6.32 | 2.80 | 0.44x | 1.60 | 7.00 | 0.9x | 8/8 |
| 50 | 32 | 7.79 | 1.23 | 0.16x | 1.03 | 3.63 | 2.1x | 32/32 |

### native, dense keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 82.35 | | | | | | |
| 99 | shared Dict floor | 65.29 | | | | | | |
| 99 | 1 | 66.82 | 3.09 | 0.05x | 2.72 | 28.47 | 2.3x | 1/1 |
| 99 | 8 | 183.93 | 3.00 | 0.02x | 1.51 | 28.45 | 6.5x | 8/8 |
| 99 | 32 | 157.00 | 2.08 | 0.01x | 1.96 | 17.73 | 8.9x | 32/32 |
| 90 | Dict floor | 71.64 | | | | | | |
| 90 | shared Dict floor | 43.75 | | | | | | |
| 90 | 1 | 44.48 | 3.09 | 0.07x | 2.72 | 26.75 | 1.7x | 1/1 |
| 90 | 8 | 38.61 | 3.13 | 0.08x | 1.91 | 15.65 | 2.5x | 8/8 |
| 90 | 32 | 22.19 | 1.23 | 0.06x | 1.02 | 9.82 | 2.3x | 32/32 |
| 50 | Dict floor | 47.23 | | | | | | |
| 50 | shared Dict floor | 17.61 | | | | | | |
| 50 | 1 | 17.61 | 3.06 | 0.17x | 2.64 | 22.40 | 0.8x | 1/1 |
| 50 | 8 | 7.87 | 3.05 | 0.39x | 1.28 | 6.96 | 1.1x | 8/8 |
| 50 | 32 | 4.62 | 1.31 | 0.28x | 0.93 | 3.47 | 1.3x | 32/32 |

### native, enum keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 66.73 | | | | | | |
| 99 | shared Dict floor | 66.26 | | | | | | |
| 99 | 1 | 66.89 | - | - | 2.70 | 28.48 | 2.3x | 1/1 |
| 99 | 8 | 199.41 | - | - | 2.11 | 24.52 | 8.1x | 8/8 |
| 99 | 32 | 161.36 | - | - | 1.00 | 16.50 | 9.8x | 32/32 |
| 90 | Dict floor | 78.93 | | | | | | |
| 90 | shared Dict floor | 49.13 | | | | | | |
| 90 | 1 | 49.27 | - | - | 2.74 | 28.87 | 1.7x | 1/1 |
| 90 | 8 | 25.81 | - | - | 1.73 | 27.75 | 0.9x | 8/8 |
| 90 | 32 | 30.75 | - | - | 1.13 | 16.46 | 1.9x | 32/32 |
| 50 | Dict floor | 71.02 | | | | | | |
| 50 | shared Dict floor | 21.95 | | | | | | |
| 50 | 1 | 22.94 | - | - | 2.69 | 28.25 | 0.8x | 1/1 |
| 50 | 8 | 6.73 | - | - | 1.17 | 24.51 | 0.3x | 8/8 |
| 50 | 32 | 7.23 | - | - | 1.36 | 19.41 | 0.4x | 32/32 |

### native, str keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 30.67 | | | | | | |
| 99 | shared Dict floor | 22.62 | | | | | | |
| 99 | 1 | 22.51 | - | - | 2.56 | 18.85 | 1.2x | 1/1 |
| 99 | 8 | 89.06 | - | - | 1.89 | 18.28 | 4.9x | 8/8 |
| 99 | 32 | 123.13 | - | - | 1.36 | 12.10 | 10.2x | 32/32 |
| 90 | Dict floor | 30.44 | | | | | | |
| 90 | shared Dict floor | 17.98 | | | | | | |
| 90 | 1 | 18.25 | - | - | 2.48 | 18.11 | 1.0x | 1/1 |
| 90 | 8 | 33.78 | - | - | 1.57 | 13.29 | 2.5x | 8/8 |
| 90 | 32 | 23.25 | - | - | 1.23 | 9.00 | 2.6x | 32/32 |
| 50 | Dict floor | 24.70 | | | | | | |
| 50 | shared Dict floor | 9.61 | | | | | | |
| 50 | 1 | 9.48 | - | - | 2.51 | 15.84 | 0.6x | 1/1 |
| 50 | 8 | 7.51 | - | - | 1.10 | 6.67 | 1.1x | 8/8 |
| 50 | 32 | 5.60 | - | - | 0.77 | 3.23 | 1.7x | 32/32 |

### vm, rand keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 3.23 | | | | | | |
| 99 | shared Dict floor | 3.07 | | | | | | |
| 99 | 1 | 3.03 | 1.59 | 0.53x | 1.35 | 1.99 | 1.5x | 1/1 |
| 99 | 8 | 21.36 | 4.26 | 0.20x | 1.91 | 5.05 | 4.2x | 8/8 |
| 99 | 32 | 30.54 | 1.75 | 0.06x | 1.44 | 5.03 | 6.1x | 32/32 |
| 90 | Dict floor | 3.11 | | | | | | |
| 90 | shared Dict floor | 2.89 | | | | | | |
| 90 | 1 | 2.85 | 1.66 | 0.58x | 1.35 | 1.95 | 1.5x | 1/1 |
| 90 | 8 | 14.60 | 2.86 | 0.20x | 1.00 | 4.32 | 3.4x | 8/8 |
| 90 | 32 | 15.97 | 1.15 | 0.07x | 0.82 | 4.37 | 3.7x | 32/32 |
| 50 | Dict floor | 2.91 | | | | | | |
| 50 | shared Dict floor | 2.45 | | | | | | |
| 50 | 1 | 2.49 | 1.62 | 0.65x | 1.30 | 1.85 | 1.3x | 1/1 |
| 50 | 8 | 7.24 | 2.26 | 0.31x | 0.98 | 3.28 | 2.2x | 8/8 |
| 50 | 32 | 6.82 | 1.13 | 0.17x | 0.67 | 2.48 | 2.8x | 32/32 |

### vm, dense keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 3.65 | | | | | | |
| 99 | shared Dict floor | 3.44 | | | | | | |
| 99 | 1 | 3.46 | 1.77 | 0.51x | 1.40 | 2.15 | 1.6x | 1/1 |
| 99 | 8 | 24.09 | 3.15 | 0.13x | 1.69 | 5.07 | 4.8x | 8/8 |
| 99 | 32 | 41.36 | 1.17 | 0.03x | 1.22 | 5.21 | 7.9x | 32/32 |
| 90 | Dict floor | 3.47 | | | | | | |
| 90 | shared Dict floor | 3.28 | | | | | | |
| 90 | 1 | 3.36 | 1.65 | 0.49x | 1.36 | 2.05 | 1.6x | 1/1 |
| 90 | 8 | 15.79 | 3.54 | 0.22x | 0.96 | 4.63 | 3.4x | 8/8 |
| 90 | 32 | 17.21 | 1.11 | 0.06x | 1.23 | 4.57 | 3.8x | 32/32 |
| 50 | Dict floor | 3.21 | | | | | | |
| 50 | shared Dict floor | 2.87 | | | | | | |
| 50 | 1 | 2.89 | 1.70 | 0.59x | 1.34 | 1.98 | 1.5x | 1/1 |
| 50 | 8 | 7.53 | 2.45 | 0.33x | 1.24 | 3.41 | 2.2x | 8/8 |
| 50 | 32 | 4.39 | 1.13 | 0.26x | 0.69 | 2.43 | 1.8x | 32/32 |

### vm, enum keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 3.40 | | | | | | |
| 99 | shared Dict floor | 3.31 | | | | | | |
| 99 | 1 | 3.28 | - | - | 1.40 | 2.09 | 1.6x | 1/1 |
| 99 | 8 | 24.24 | - | - | 1.56 | 4.68 | 5.2x | 8/8 |
| 99 | 32 | 39.52 | - | - | 0.94 | 5.11 | 7.7x | 32/32 |
| 90 | Dict floor | 3.42 | | | | | | |
| 90 | shared Dict floor | 3.18 | | | | | | |
| 90 | 1 | 3.33 | - | - | 1.36 | 2.05 | 1.6x | 1/1 |
| 90 | 8 | 16.48 | - | - | 0.89 | 4.82 | 3.4x | 8/8 |
| 90 | 32 | 13.88 | - | - | 0.95 | 5.45 | 2.5x | 32/32 |
| 50 | Dict floor | 3.15 | | | | | | |
| 50 | shared Dict floor | 2.98 | | | | | | |
| 50 | 1 | 2.97 | - | - | 1.35 | 1.98 | 1.5x | 1/1 |
| 50 | 8 | 5.91 | - | - | 0.91 | 4.49 | 1.3x | 8/8 |
| 50 | 32 | 6.07 | - | - | 0.89 | 4.79 | 1.3x | 32/32 |

### vm, str keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 3.28 | | | | | | |
| 99 | shared Dict floor | 3.04 | | | | | | |
| 99 | 1 | 3.06 | - | - | 1.35 | 1.95 | 1.6x | 1/1 |
| 99 | 8 | 20.79 | - | - | 0.93 | 4.67 | 4.5x | 8/8 |
| 99 | 32 | 30.08 | - | - | 0.88 | 4.75 | 6.3x | 32/32 |
| 90 | Dict floor | 3.18 | | | | | | |
| 90 | shared Dict floor | 2.94 | | | | | | |
| 90 | 1 | 2.88 | - | - | 1.35 | 1.98 | 1.5x | 1/1 |
| 90 | 8 | 13.34 | - | - | 1.80 | 4.04 | 3.3x | 8/8 |
| 90 | 32 | 15.56 | - | - | 0.87 | 4.12 | 3.8x | 32/32 |
| 50 | Dict floor | 2.97 | | | | | | |
| 50 | shared Dict floor | 2.42 | | | | | | |
| 50 | 1 | 2.40 | - | - | 1.30 | 1.91 | 1.3x | 1/1 |
| 50 | 8 | 7.44 | - | - | 1.44 | 3.00 | 2.5x | 8/8 |
| 50 | 32 | 5.22 | - | - | 0.86 | 2.29 | 2.3x | 32/32 |

## Latency (ns, p50 / p99, the lowest over the trials)

Every op of the timed phase is bracketed by a `monotonic_ns()` pair, so each value includes one pair's cost (p50 of a bare pair: native 22 ns, vm 50 ns). The histogram's buckets are 4 ns wide below 16 us. `batch` is one batching-owner round trip of 64 ops. del/ins exist only for the int and str key sets (an enum task owns no key to delete).

### native, mix 99

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 22 / 50 | 22 / 50 | 22 / 42 | 22 / 50 | 22 / 42 | 110 / 150 | 30 / 50 | - |
| rand | floor_shared | 1 | 30 / 42 | 30 / 42 | 30 / 42 | 122 / 190 | 122 / 210 | 122 / 190 | 122 / 182 | - |
| rand | shared | 1 | 30 / 42 | 30 / 42 | 30 / 42 | 122 / 170 | 122 / 170 | 122 / 170 | 110 / 170 | - |
| rand | shared | 8 | 42 / 150 | 30 / 142 | 30 / 130 | 210 / 582 | 222 / 482 | 242 / 502 | 230 / 502 | - |
| rand | shared | 32 | 70 / 710 | 70 / 702 | 70 / 642 | 1110 / 4370 | 1122 / 4550 | 1122 / 4130 | 1110 / 3490 | - |
| rand | served | 1 | 310 / 342 | 310 / 342 | 310 / 350 | 330 / 442 | 322 / 430 | 310 / 422 | 330 / 430 | - |
| rand | served | 8 | 1170 / 2822 | 1170 / 2822 | 1170 / 2822 | 1150 / 2570 | 1182 / 2862 | 1170 / 2702 | 1242 / 2770 | - |
| rand | served | 32 | 14062 / 24576 | 14070 / 24576 | 14070 / 24576 | 14070 / 24576 | 14122 / 24576 | 14162 / 24576 | 14142 / 24576 | - |
| rand | owner | 1 | 350 / 382 | 350 / 382 | 350 / 382 | 362 / 382 | 362 / 390 | 450 / 490 | 382 / 402 | - |
| rand | owner | 8 | 3270 / 13182 | 3290 / 13062 | 3302 / 13070 | 3422 / 13190 | 3362 / 13282 | 4430 / 15210 | 3342 / 13150 | - |
| rand | owner | 32 | 14282 / 24576 | 14290 / 24576 | 14302 / 24576 | 14170 / 24576 | 14122 / 24576 | 24576 / 40960 | 14242 / 24576 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 1342 / 2102 |
| rand | batch | 8 | - | - | - | - | - | - | - | 9922 / 24576 |
| rand | batch | 32 | - | - | - | - | - | - | - | 73728 / 106496 |
| dense | floor | 1 | 22 / 42 | 22 / 42 | 22 / 42 | 22 / 50 | 22 / 50 | 122 / 190 | 30 / 50 | - |
| dense | floor_shared | 1 | 30 / 30 | 22 / 42 | 22 / 30 | 102 / 162 | 110 / 170 | 102 / 170 | 102 / 162 | - |
| dense | shared | 1 | 22 / 30 | 30 / 42 | 22 / 30 | 90 / 150 | 102 / 150 | 102 / 150 | 90 / 142 | - |
| dense | shared | 8 | 30 / 150 | 30 / 150 | 22 / 130 | 170 / 662 | 170 / 622 | 190 / 650 | 182 / 670 | - |
| dense | shared | 32 | 42 / 542 | 30 / 530 | 30 / 442 | 822 / 3062 | 830 / 3610 | 870 / 3442 | 850 / 2942 | - |
| dense | served | 1 | 310 / 350 | 310 / 362 | 310 / 362 | 330 / 430 | 322 / 382 | 322 / 362 | 342 / 402 | - |
| dense | served | 8 | 1322 / 4942 | 1330 / 4922 | 1330 / 4930 | 1310 / 4790 | 1370 / 4810 | 1362 / 4602 | 1350 / 4662 | - |
| dense | served | 32 | 13850 / 24576 | 13850 / 24576 | 13862 / 24576 | 13950 / 24576 | 13890 / 24576 | 13962 / 24576 | 13942 / 24576 | - |
| dense | owner | 1 | 350 / 402 | 350 / 402 | 350 / 402 | 362 / 402 | 362 / 410 | 470 / 562 | 382 / 422 | - |
| dense | owner | 8 | 3602 / 13990 | 3630 / 14050 | 3610 / 14002 | 3690 / 11482 | 3750 / 12962 | 5022 / 13750 | 3750 / 24576 | - |
| dense | owner | 32 | 14050 / 24576 | 14062 / 24576 | 14062 / 24576 | 13902 / 24576 | 13930 / 24576 | 24576 / 40960 | 14050 / 24576 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 1202 / 1750 |
| dense | batch | 8 | - | - | - | - | - | - | - | 8322 / 24576 |
| dense | batch | 32 | - | - | - | - | - | - | - | 57344 / 106496 |
| enum | floor | 1 | 22 / 42 | 22 / 42 | 22 / 30 | 22 / 42 | 22 / 42 | - | - | - |
| enum | floor_shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 70 / 130 | 70 / 142 | - | - | - |
| enum | shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 70 / 122 | 70 / 122 | - | - | - |
| enum | shared | 8 | 30 / 322 | 30 / 322 | 22 / 302 | 242 / 950 | 242 / 1022 | - | - | - |
| enum | shared | 32 | 30 / 630 | 30 / 622 | 30 / 502 | 502 / 2850 | 570 / 3230 | - | - | - |
| enum | owner | 1 | 350 / 382 | 350 / 382 | 362 / 382 | 362 / 370 | 362 / 370 | - | - | - |
| enum | owner | 8 | 3542 / 12742 | 3550 / 12870 | 3550 / 12702 | 3662 / 12430 | 3622 / 12082 | - | - | - |
| enum | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 1230 / 1710 |
| enum | batch | 8 | - | - | - | - | - | - | - | 7350 / 11110 |
| enum | batch | 32 | - | - | - | - | - | - | - | 57344 / 352256 |
| str | floor | 1 | 42 / 62 | 42 / 62 | 42 / 62 | 42 / 62 | 42 / 62 | 110 / 142 | 42 / 70 | - |
| str | floor_shared | 1 | 50 / 70 | 50 / 70 | 50 / 70 | 150 / 242 | 150 / 230 | 162 / 222 | 162 / 242 | - |
| str | shared | 1 | 50 / 62 | 50 / 62 | 50 / 70 | 150 / 202 | 142 / 202 | 162 / 222 | 162 / 222 | - |
| str | shared | 8 | 62 / 190 | 62 / 182 | 62 / 202 | 290 / 982 | 270 / 842 | 290 / 950 | 310 / 1010 | - |
| str | shared | 32 | 82 / 622 | 82 / 630 | 90 / 630 | 922 / 3070 | 822 / 2642 | 930 / 2690 | 890 / 2950 | - |
| str | owner | 1 | 362 / 402 | 362 / 402 | 370 / 402 | 370 / 402 | 370 / 402 | 470 / 522 | 390 / 1042 | - |
| str | owner | 8 | 3142 / 13730 | 3150 / 13790 | 3162 / 13782 | 3222 / 13342 | 3182 / 11162 | 4430 / 24576 | 3270 / 12830 | - |
| str | owner | 32 | 14562 / 24576 | 14562 / 24576 | 14570 / 24576 | 14462 / 24576 | 14430 / 24576 | 24576 / 57344 | 14622 / 24576 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 2342 / 3450 |
| str | batch | 8 | - | - | - | - | - | - | - | 24576 / 24576 |
| str | batch | 32 | - | - | - | - | - | - | - | 90112 / 204800 |

### native, mix 90

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 22 / 50 | 22 / 50 | 22 / 42 | 22 / 50 | 22 / 50 | 110 / 162 | 30 / 42 | - |
| rand | floor_shared | 1 | 30 / 42 | 30 / 42 | 30 / 42 | 122 / 162 | 122 / 142 | 110 / 162 | 110 / 130 | - |
| rand | shared | 1 | 30 / 42 | 30 / 42 | 30 / 42 | 122 / 162 | 110 / 130 | 110 / 162 | 110 / 130 | - |
| rand | shared | 8 | 102 / 210 | 102 / 210 | 82 / 202 | 442 / 1930 | 450 / 2062 | 442 / 1930 | 410 / 1330 | - |
| rand | shared | 32 | 170 / 382 | 162 / 382 | 142 / 330 | 1390 / 11230 | 1370 / 11990 | 1302 / 10742 | 1022 / 3542 | - |
| rand | served | 1 | 310 / 342 | 310 / 342 | 322 / 350 | 310 / 342 | 322 / 362 | 322 / 342 | 330 / 362 | - |
| rand | served | 8 | 1130 / 2790 | 1130 / 2802 | 1130 / 2810 | 1130 / 2790 | 1122 / 2722 | 1130 / 3022 | 1142 / 2830 | - |
| rand | served | 32 | 13642 / 24576 | 13650 / 24576 | 13642 / 24576 | 13630 / 24576 | 13662 / 24576 | 13662 / 24576 | 13682 / 24576 | - |
| rand | owner | 1 | 350 / 402 | 350 / 402 | 350 / 390 | 362 / 422 | 350 / 410 | 450 / 562 | 370 / 410 | - |
| rand | owner | 8 | 3350 / 15042 | 3362 / 15002 | 3362 / 14802 | 3422 / 14622 | 3322 / 15202 | 4410 / 24576 | 2910 / 13982 | - |
| rand | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 1530 / 2202 |
| rand | batch | 8 | - | - | - | - | - | - | - | 24576 / 40960 |
| rand | batch | 32 | - | - | - | - | - | - | - | 155648 / 237568 |
| dense | floor | 1 | 22 / 42 | 22 / 42 | 22 / 42 | 22 / 50 | 22 / 50 | 110 / 130 | 30 / 30 | - |
| dense | floor_shared | 1 | 30 / 42 | 30 / 42 | 22 / 30 | 102 / 142 | 102 / 142 | 90 / 142 | 90 / 122 | - |
| dense | shared | 1 | 30 / 30 | 22 / 42 | 22 / 30 | 90 / 142 | 90 / 110 | 90 / 130 | 90 / 110 | - |
| dense | shared | 8 | 102 / 242 | 90 / 242 | 70 / 162 | 562 / 2310 | 602 / 2442 | 562 / 2302 | 610 / 2242 | - |
| dense | shared | 32 | 50 / 590 | 42 / 590 | 30 / 430 | 10010 / 106496 | 8590 / 90112 | 9662 / 122880 | 6662 / 73728 | - |
| dense | served | 1 | 310 / 342 | 310 / 342 | 322 / 350 | 322 / 350 | 322 / 362 | 322 / 342 | 330 / 362 | - |
| dense | served | 8 | 1450 / 4930 | 1450 / 4962 | 1450 / 4910 | 1462 / 4982 | 1470 / 4862 | 1462 / 4902 | 1462 / 4962 | - |
| dense | served | 32 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 40960 | 24576 / 40960 | - |
| dense | owner | 1 | 350 / 402 | 350 / 402 | 350 / 390 | 362 / 410 | 350 / 402 | 450 / 562 | 370 / 422 | - |
| dense | owner | 8 | 3650 / 15650 | 3670 / 15710 | 3650 / 15702 | 3842 / 15730 | 3570 / 15582 | 4630 / 24576 | 2962 / 15362 | - |
| dense | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 57344 | 24576 / 40960 | 40960 / 57344 | 24576 / 40960 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 1330 / 2042 |
| dense | batch | 8 | - | - | - | - | - | - | - | 24576 / 24576 |
| dense | batch | 32 | - | - | - | - | - | - | - | 172032 / 253952 |
| enum | floor | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 22 / 30 | 22 / 30 | - | - | - |
| enum | floor_shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 70 / 110 | 70 / 90 | - | - | - |
| enum | shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 70 / 110 | 70 / 90 | - | - | - |
| enum | shared | 8 | 110 / 530 | 110 / 530 | 90 / 422 | 702 / 9250 | 750 / 8602 | - | - | - |
| enum | shared | 32 | 82 / 690 | 82 / 702 | 62 / 490 | 3142 / 57344 | 3302 / 40960 | - | - | - |
| enum | owner | 1 | 350 / 442 | 350 / 442 | 350 / 430 | 350 / 450 | 350 / 430 | - | - | - |
| enum | owner | 8 | 3230 / 11982 | 3230 / 11890 | 3262 / 11802 | 3262 / 11602 | 3250 / 11990 | - | - | - |
| enum | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 1150 / 1622 |
| enum | batch | 8 | - | - | - | - | - | - | - | 7610 / 10750 |
| enum | batch | 32 | - | - | - | - | - | - | - | 57344 / 188416 |
| str | floor | 1 | 42 / 62 | 42 / 62 | 42 / 62 | 42 / 62 | 42 / 62 | 110 / 142 | 42 / 482 | - |
| str | floor_shared | 1 | 50 / 70 | 50 / 70 | 50 / 70 | 150 / 222 | 142 / 170 | 150 / 202 | 142 / 190 | - |
| str | shared | 1 | 50 / 70 | 50 / 70 | 50 / 70 | 150 / 230 | 142 / 202 | 150 / 222 | 150 / 210 | - |
| str | shared | 8 | 130 / 282 | 130 / 282 | 130 / 302 | 550 / 2222 | 542 / 2090 | 550 / 2250 | 530 / 2110 | - |
| str | shared | 32 | 290 / 942 | 290 / 950 | 310 / 970 | 5402 / 73728 | 5390 / 73728 | 5390 / 73728 | 5750 / 57344 | - |
| str | owner | 1 | 370 / 410 | 370 / 402 | 370 / 390 | 370 / 410 | 370 / 402 | 482 / 542 | 382 / 790 | - |
| str | owner | 8 | 3190 / 15890 | 3202 / 15770 | 3202 / 15550 | 3230 / 15822 | 3202 / 14462 | 4050 / 24576 | 2902 / 15962 | - |
| str | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 57344 | 40960 / 57344 | 24576 / 57344 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 2410 / 2970 |
| str | batch | 8 | - | - | - | - | - | - | - | 24576 / 40960 |
| str | batch | 32 | - | - | - | - | - | - | - | 204800 / 270336 |

### native, mix 50

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 22 / 50 | 22 / 50 | 22 / 42 | 22 / 50 | 22 / 50 | 110 / 130 | 30 / 42 | - |
| rand | floor_shared | 1 | 30 / 42 | 30 / 42 | 30 / 42 | 122 / 150 | 122 / 150 | 122 / 150 | 122 / 142 | - |
| rand | shared | 1 | 30 / 42 | 30 / 42 | 30 / 42 | 122 / 150 | 122 / 142 | 110 / 150 | 110 / 142 | - |
| rand | shared | 8 | 162 / 290 | 150 / 290 | 122 / 270 | 802 / 11982 | 790 / 12250 | 802 / 13210 | 690 / 3570 | - |
| rand | shared | 32 | 310 / 790 | 302 / 802 | 250 / 702 | 5470 / 57344 | 5610 / 57344 | 4850 / 24576 | 5102 / 24576 | - |
| rand | served | 1 | 310 / 342 | 310 / 342 | 322 / 350 | 310 / 342 | 322 / 362 | 322 / 342 | 322 / 362 | - |
| rand | served | 8 | 1462 / 5050 | 1462 / 5010 | 1462 / 5010 | 1462 / 5062 | 1462 / 5090 | 1462 / 5090 | 1470 / 5090 | - |
| rand | served | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | - |
| rand | owner | 1 | 350 / 390 | 362 / 402 | 362 / 382 | 362 / 402 | 350 / 390 | 450 / 482 | 362 / 390 | - |
| rand | owner | 8 | 3630 / 16042 | 3630 / 16242 | 3622 / 16262 | 3670 / 16350 | 3622 / 24576 | 4390 / 24576 | 3242 / 24576 | - |
| rand | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 57344 | 24576 / 57344 | 40960 / 57344 | 24576 / 57344 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 2110 / 3222 |
| rand | batch | 8 | - | - | - | - | - | - | - | 57344 / 90112 |
| rand | batch | 32 | - | - | - | - | - | - | - | 532480 / 679936 |
| dense | floor | 1 | 22 / 42 | 22 / 42 | 22 / 42 | 22 / 50 | 22 / 42 | 102 / 122 | 30 / 30 | - |
| dense | floor_shared | 1 | 30 / 42 | 22 / 42 | 22 / 30 | 90 / 122 | 102 / 122 | 102 / 122 | 90 / 122 | - |
| dense | shared | 1 | 30 / 42 | 22 / 42 | 22 / 30 | 102 / 122 | 90 / 122 | 90 / 122 | 90 / 110 | - |
| dense | shared | 8 | 150 / 510 | 150 / 502 | 122 / 370 | 1330 / 7702 | 1370 / 7782 | 1322 / 7502 | 1150 / 5910 | - |
| dense | shared | 32 | 122 / 910 | 110 / 910 | 70 / 622 | 4942 / 90112 | 4290 / 90112 | 4642 / 90112 | 3222 / 40960 | - |
| dense | served | 1 | 310 / 362 | 310 / 350 | 310 / 382 | 310 / 362 | 322 / 390 | 310 / 370 | 322 / 402 | - |
| dense | served | 8 | 1550 / 5010 | 1550 / 5030 | 1550 / 4970 | 1550 / 5002 | 1550 / 5022 | 1550 / 5030 | 1562 / 4950 | - |
| dense | served | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | - |
| dense | owner | 1 | 350 / 410 | 350 / 410 | 350 / 410 | 350 / 410 | 350 / 402 | 442 / 550 | 362 / 422 | - |
| dense | owner | 8 | 4122 / 24576 | 4102 / 24576 | 4130 / 24576 | 4130 / 24576 | 4150 / 24576 | 5222 / 24576 | 3830 / 24576 | - |
| dense | owner | 32 | 24576 / 57344 | 24576 / 57344 | 24576 / 57344 | 40960 / 57344 | 40960 / 57344 | 40960 / 73728 | 40960 / 73728 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 1782 / 2470 |
| dense | batch | 8 | - | - | - | - | - | - | - | 57344 / 73728 |
| dense | batch | 32 | - | - | - | - | - | - | - | 581632 / 892928 |
| enum | floor | 1 | 22 / 42 | 22 / 42 | 22 / 30 | 22 / 42 | 22 / 42 | - | - | - |
| enum | floor_shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 70 / 102 | 82 / 102 | - | - | - |
| enum | shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 70 / 102 | 70 / 90 | - | - | - |
| enum | shared | 8 | 82 / 230 | 82 / 222 | 70 / 150 | 470 / 24576 | 490 / 24576 | - | - | - |
| enum | shared | 32 | 62 / 570 | 62 / 570 | 50 / 430 | 3890 / 40960 | 4102 / 40960 | - | - | - |
| enum | owner | 1 | 350 / 682 | 362 / 670 | 350 / 682 | 350 / 682 | 350 / 682 | - | - | - |
| enum | owner | 8 | 4250 / 14762 | 4230 / 14562 | 4242 / 14990 | 4242 / 14462 | 4210 / 14610 | - | - | - |
| enum | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 16382 / 40960 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 1242 / 1830 |
| enum | batch | 8 | - | - | - | - | - | - | - | 11330 / 24576 |
| enum | batch | 32 | - | - | - | - | - | - | - | 57344 / 90112 |
| str | floor | 1 | 42 / 82 | 42 / 82 | 42 / 82 | 42 / 82 | 42 / 82 | 102 / 210 | 42 / 482 | - |
| str | floor_shared | 1 | 50 / 70 | 50 / 70 | 50 / 70 | 162 / 222 | 142 / 182 | 150 / 190 | 142 / 182 | - |
| str | shared | 1 | 50 / 70 | 50 / 70 | 50 / 70 | 162 / 230 | 142 / 190 | 150 / 210 | 142 / 202 | - |
| str | shared | 8 | 282 / 882 | 282 / 902 | 290 / 970 | 1622 / 10910 | 1562 / 10602 | 1590 / 11170 | 1422 / 11022 | - |
| str | shared | 32 | 370 / 1002 | 362 / 1002 | 402 / 1042 | 8282 / 57344 | 8242 / 73728 | 8262 / 73728 | 9662 / 57344 | - |
| str | owner | 1 | 362 / 402 | 362 / 390 | 362 / 390 | 362 / 402 | 362 / 390 | 462 / 490 | 370 / 842 | - |
| str | owner | 8 | 4322 / 24576 | 4310 / 24576 | 4350 / 24576 | 4250 / 24576 | 4362 / 24576 | 5422 / 24576 | 4250 / 24576 | - |
| str | owner | 32 | 24576 / 57344 | 24576 / 57344 | 24576 / 57344 | 24576 / 57344 | 24576 / 57344 | 40960 / 57344 | 24576 / 57344 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 2922 / 3702 |
| str | batch | 8 | - | - | - | - | - | - | - | 57344 / 90112 |
| str | batch | 32 | - | - | - | - | - | - | - | 565248 / 827392 |

### vm, mix 99

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 122 / 162 | 130 / 150 | 130 / 150 | 170 / 202 | 182 / 230 | 270 / 310 | 190 / 222 | - |
| rand | floor_shared | 1 | 142 / 162 | 130 / 150 | 142 / 150 | 250 / 330 | 270 / 342 | 270 / 322 | 270 / 330 | - |
| rand | shared | 1 | 142 / 162 | 130 / 150 | 142 / 150 | 250 / 322 | 270 / 342 | 262 / 322 | 270 / 350 | - |
| rand | shared | 8 | 142 / 222 | 142 / 210 | 150 / 222 | 350 / 950 | 370 / 770 | 362 / 910 | 362 / 930 | - |
| rand | shared | 32 | 262 / 542 | 262 / 530 | 270 / 530 | 902 / 2670 | 882 / 1790 | 870 / 1642 | 882 / 1782 | - |
| rand | served | 1 | 390 / 510 | 402 / 522 | 402 / 510 | 430 / 590 | 442 / 542 | 442 / 510 | 450 / 550 | - |
| rand | served | 8 | 1350 / 3950 | 1350 / 3902 | 1342 / 4190 | 1350 / 5510 | 1310 / 3662 | 1390 / 4010 | 1450 / 5230 | - |
| rand | served | 32 | 9490 / 24576 | 9502 / 24576 | 9510 / 24576 | 7042 / 16350 | 9990 / 16362 | 10490 / 24576 | 10022 / 24576 | - |
| rand | owner | 1 | 530 / 742 | 542 / 750 | 542 / 762 | 610 / 962 | 622 / 882 | 702 / 930 | 610 / 890 | - |
| rand | owner | 8 | 3022 / 9142 | 3042 / 9250 | 3070 / 9290 | 3202 / 9042 | 3162 / 7890 | 4082 / 14602 | 3022 / 10610 | - |
| rand | owner | 32 | 24576 / 57344 | 24576 / 57344 | 24576 / 57344 | 24576 / 57344 | 24576 / 40960 | 24576 / 73728 | 24576 / 57344 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 10382 / 11690 |
| rand | batch | 8 | - | - | - | - | - | - | - | 40960 / 57344 |
| rand | batch | 32 | - | - | - | - | - | - | - | 303104 / 876544 |
| dense | floor | 1 | 122 / 150 | 122 / 142 | 130 / 150 | 162 / 190 | 170 / 230 | 250 / 290 | 182 / 210 | - |
| dense | floor_shared | 1 | 130 / 202 | 130 / 190 | 122 / 182 | 242 / 422 | 250 / 410 | 250 / 370 | 230 / 290 | - |
| dense | shared | 1 | 130 / 190 | 130 / 202 | 122 / 182 | 230 / 422 | 250 / 322 | 250 / 370 | 242 / 302 | - |
| dense | shared | 8 | 142 / 210 | 130 / 202 | 130 / 190 | 282 / 970 | 302 / 822 | 310 / 850 | 310 / 870 | - |
| dense | shared | 32 | 222 / 530 | 230 / 530 | 230 / 502 | 790 / 1682 | 802 / 1362 | 802 / 1682 | 822 / 1822 | - |
| dense | served | 1 | 390 / 442 | 402 / 442 | 402 / 442 | 430 / 522 | 442 / 502 | 430 / 522 | 442 / 482 | - |
| dense | served | 8 | 1382 / 6430 | 1390 / 6110 | 1382 / 6322 | 1430 / 10442 | 1502 / 6962 | 1430 / 5382 | 1490 / 4882 | - |
| dense | served | 32 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | - |
| dense | owner | 1 | 530 / 582 | 530 / 582 | 530 / 590 | 582 / 750 | 602 / 762 | 690 / 862 | 602 / 762 | - |
| dense | owner | 8 | 3162 / 12582 | 3182 / 12042 | 3150 / 12350 | 3002 / 12910 | 3070 / 9982 | 4182 / 13730 | 3230 / 10202 | - |
| dense | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 40960 / 73728 | 24576 / 40960 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 10230 / 12182 |
| dense | batch | 8 | - | - | - | - | - | - | - | 40960 / 57344 |
| dense | batch | 32 | - | - | - | - | - | - | - | 303104 / 352256 |
| enum | floor | 1 | 130 / 162 | 142 / 150 | 130 / 150 | 182 / 202 | 190 / 222 | - | - | - |
| enum | floor_shared | 1 | 130 / 142 | 142 / 162 | 122 / 142 | 202 / 270 | 210 / 270 | - | - | - |
| enum | shared | 1 | 130 / 202 | 142 / 210 | 130 / 190 | 210 / 342 | 222 / 290 | - | - | - |
| enum | shared | 8 | 142 / 322 | 130 / 322 | 142 / 302 | 362 / 1062 | 382 / 1290 | - | - | - |
| enum | shared | 32 | 250 / 522 | 262 / 530 | 262 / 510 | 590 / 1682 | 610 / 1342 | - | - | - |
| enum | owner | 1 | 542 / 782 | 550 / 802 | 550 / 790 | 610 / 810 | 630 / 922 | - | - | - |
| enum | owner | 8 | 3702 / 13950 | 3702 / 13702 | 3710 / 13670 | 3750 / 13410 | 3722 / 14370 | - | - | - |
| enum | owner | 32 | 40960 / 40960 | 40960 / 40960 | 40960 / 40960 | 40960 / 40960 | 40960 / 40960 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 10450 / 11810 |
| enum | batch | 8 | - | - | - | - | - | - | - | 57344 / 90112 |
| enum | batch | 32 | - | - | - | - | - | - | - | 352256 / 434176 |
| str | floor | 1 | 150 / 182 | 142 / 182 | 150 / 182 | 210 / 250 | 210 / 290 | 290 / 330 | 230 / 282 | - |
| str | floor_shared | 1 | 170 / 190 | 162 / 182 | 162 / 190 | 302 / 422 | 310 / 370 | 322 / 402 | 310 / 382 | - |
| str | shared | 1 | 162 / 190 | 162 / 190 | 162 / 190 | 302 / 682 | 302 / 402 | 322 / 422 | 302 / 382 | - |
| str | shared | 8 | 182 / 330 | 170 / 342 | 182 / 342 | 590 / 2370 | 550 / 1302 | 582 / 1182 | 602 / 1462 | - |
| str | shared | 32 | 350 / 682 | 350 / 682 | 362 / 690 | 1130 / 3382 | 1062 / 2002 | 1102 / 1962 | 1110 / 2162 | - |
| str | owner | 1 | 562 / 750 | 562 / 762 | 562 / 762 | 630 / 850 | 650 / 750 | 742 / 1030 | 642 / 902 | - |
| str | owner | 8 | 3842 / 24576 | 3862 / 24576 | 3842 / 24576 | 3842 / 24576 | 3750 / 14162 | 5002 / 24576 | 3850 / 14270 | - |
| str | owner | 32 | 40960 / 40960 | 40960 / 40960 | 40960 / 40960 | 40960 / 40960 | 40960 / 40960 | 40960 / 57344 | 40960 / 57344 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 11650 / 24576 |
| str | batch | 8 | - | - | - | - | - | - | - | 73728 / 155648 |
| str | batch | 32 | - | - | - | - | - | - | - | 368640 / 1155072 |

### vm, mix 90

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 122 / 162 | 130 / 150 | 130 / 150 | 162 / 182 | 170 / 222 | 250 / 282 | 170 / 190 | - |
| rand | floor_shared | 1 | 130 / 162 | 130 / 150 | 142 / 162 | 242 / 310 | 250 / 290 | 250 / 310 | 250 / 282 | - |
| rand | shared | 1 | 142 / 162 | 130 / 162 | 142 / 162 | 242 / 310 | 262 / 290 | 250 / 310 | 250 / 282 | - |
| rand | shared | 8 | 190 / 622 | 182 / 610 | 182 / 562 | 570 / 1822 | 570 / 1930 | 562 / 2402 | 542 / 2150 | - |
| rand | shared | 32 | 530 / 1050 | 530 / 1050 | 470 / 950 | 1902 / 11250 | 1950 / 12222 | 1862 / 10970 | 1742 / 6390 | - |
| rand | served | 1 | 402 / 442 | 402 / 430 | 402 / 450 | 422 / 450 | 430 / 470 | 430 / 462 | 430 / 482 | - |
| rand | served | 8 | 1370 / 4050 | 1382 / 4110 | 1370 / 4162 | 1362 / 4342 | 1370 / 4470 | 1382 / 4002 | 1370 / 3982 | - |
| rand | served | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | - |
| rand | owner | 1 | 542 / 590 | 542 / 582 | 542 / 602 | 582 / 630 | 602 / 650 | 662 / 702 | 590 / 662 | - |
| rand | owner | 8 | 4222 / 16150 | 4262 / 24576 | 4270 / 24576 | 4590 / 24576 | 4182 / 24576 | 5322 / 24576 | 3562 / 16062 | - |
| rand | owner | 32 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 10842 / 12262 |
| rand | batch | 8 | - | - | - | - | - | - | - | 57344 / 139264 |
| rand | batch | 32 | - | - | - | - | - | - | - | 401408 / 581632 |
| dense | floor | 1 | 122 / 182 | 130 / 190 | 130 / 190 | 162 / 242 | 170 / 262 | 242 / 362 | 162 / 250 | - |
| dense | floor_shared | 1 | 130 / 162 | 130 / 150 | 130 / 142 | 222 / 290 | 230 / 282 | 230 / 302 | 230 / 262 | - |
| dense | shared | 1 | 130 / 150 | 130 / 150 | 130 / 150 | 222 / 290 | 230 / 262 | 230 / 290 | 230 / 250 | - |
| dense | shared | 8 | 150 / 310 | 142 / 310 | 142 / 302 | 350 / 882 | 350 / 822 | 370 / 822 | 350 / 910 | - |
| dense | shared | 32 | 382 / 1022 | 390 / 1030 | 342 / 770 | 3642 / 155648 | 3510 / 172032 | 3850 / 155648 | 2690 / 172032 | - |
| dense | served | 1 | 402 / 482 | 402 / 462 | 410 / 462 | 430 / 522 | 430 / 530 | 430 / 490 | 442 / 530 | - |
| dense | served | 8 | 1222 / 3722 | 1230 / 3462 | 1222 / 3610 | 1210 / 3502 | 1242 / 4102 | 1242 / 3602 | 1262 / 3742 | - |
| dense | served | 32 | 15750 / 40960 | 15830 / 40960 | 15770 / 40960 | 15790 / 40960 | 15810 / 40960 | 15962 / 40960 | 16022 / 40960 | - |
| dense | owner | 1 | 542 / 610 | 542 / 590 | 542 / 610 | 582 / 662 | 602 / 682 | 670 / 782 | 590 / 690 | - |
| dense | owner | 8 | 4590 / 24576 | 4610 / 24576 | 4582 / 24576 | 4730 / 24576 | 4770 / 24576 | 5742 / 24576 | 4090 / 24576 | - |
| dense | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 57344 | 24576 / 57344 | 24576 / 57344 | 24576 / 57344 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 10790 / 24576 |
| dense | batch | 8 | - | - | - | - | - | - | - | 57344 / 73728 |
| dense | batch | 32 | - | - | - | - | - | - | - | 401408 / 466944 |
| enum | floor | 1 | 130 / 190 | 130 / 202 | 122 / 190 | 150 / 250 | 170 / 282 | - | - | - |
| enum | floor_shared | 1 | 130 / 142 | 142 / 150 | 130 / 142 | 190 / 262 | 190 / 222 | - | - | - |
| enum | shared | 1 | 142 / 150 | 142 / 162 | 130 / 150 | 202 / 270 | 190 / 222 | - | - | - |
| enum | shared | 8 | 162 / 490 | 150 / 482 | 162 / 410 | 382 / 1462 | 390 / 1550 | - | - | - |
| enum | shared | 32 | 330 / 770 | 330 / 770 | 302 / 650 | 810 / 6850 | 810 / 6290 | - | - | - |
| enum | owner | 1 | 542 / 750 | 542 / 750 | 542 / 762 | 582 / 830 | 590 / 850 | - | - | - |
| enum | owner | 8 | 7430 / 10290 | 7422 / 10222 | 7402 / 10310 | 7470 / 9902 | 7482 / 10122 | - | - | - |
| enum | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 11002 / 24576 |
| enum | batch | 8 | - | - | - | - | - | - | - | 57344 / 90112 |
| enum | batch | 32 | - | - | - | - | - | - | - | 335872 / 352256 |
| str | floor | 1 | 142 / 182 | 142 / 182 | 142 / 182 | 202 / 250 | 202 / 262 | 270 / 310 | 210 / 262 | - |
| str | floor_shared | 1 | 170 / 190 | 162 / 190 | 162 / 190 | 290 / 390 | 290 / 350 | 302 / 382 | 290 / 350 | - |
| str | shared | 1 | 162 / 250 | 162 / 250 | 162 / 250 | 290 / 450 | 290 / 450 | 290 / 450 | 270 / 422 | - |
| str | shared | 8 | 222 / 390 | 210 / 390 | 222 / 402 | 482 / 1182 | 470 / 1122 | 490 / 1230 | 470 / 1062 | - |
| str | shared | 32 | 602 / 1210 | 602 / 1210 | 610 / 1222 | 1862 / 10370 | 1862 / 9302 | 1902 / 9830 | 1850 / 8330 | - |
| str | owner | 1 | 562 / 622 | 550 / 610 | 562 / 630 | 602 / 690 | 630 / 722 | 682 / 862 | 610 / 722 | - |
| str | owner | 8 | 3362 / 24576 | 3342 / 24576 | 3382 / 24576 | 3382 / 24576 | 3350 / 24576 | 4490 / 24576 | 3190 / 16142 | - |
| str | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 40960 / 57344 | 24576 / 40960 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 11982 / 13350 |
| str | batch | 8 | - | - | - | - | - | - | - | 57344 / 73728 |
| str | batch | 32 | - | - | - | - | - | - | - | 434176 / 745472 |

### vm, mix 50

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 122 / 190 | 130 / 202 | 130 / 202 | 150 / 250 | 170 / 282 | 230 / 350 | 162 / 250 | - |
| rand | floor_shared | 1 | 142 / 182 | 142 / 162 | 150 / 162 | 242 / 302 | 262 / 290 | 250 / 310 | 250 / 290 | - |
| rand | shared | 1 | 142 / 170 | 130 / 162 | 142 / 162 | 242 / 302 | 250 / 290 | 250 / 310 | 250 / 282 | - |
| rand | shared | 8 | 250 / 322 | 242 / 310 | 230 / 302 | 542 / 1290 | 530 / 1162 | 522 / 1230 | 510 / 1162 | - |
| rand | shared | 32 | 502 / 970 | 510 / 962 | 470 / 890 | 4090 / 57344 | 4190 / 73728 | 3610 / 57344 | 3410 / 40960 | - |
| rand | served | 1 | 390 / 502 | 402 / 502 | 402 / 502 | 410 / 522 | 410 / 542 | 410 / 522 | 422 / 550 | - |
| rand | served | 8 | 2242 / 5002 | 2250 / 5182 | 2242 / 5030 | 2242 / 4982 | 2242 / 5070 | 2250 / 5062 | 2270 / 5110 | - |
| rand | served | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | - |
| rand | owner | 1 | 542 / 742 | 542 / 742 | 542 / 762 | 570 / 782 | 590 / 850 | 642 / 890 | 582 / 802 | - |
| rand | owner | 8 | 3562 / 24576 | 3522 / 24576 | 3530 / 24576 | 3542 / 16302 | 3590 / 16222 | 4482 / 24576 | 3510 / 24576 | - |
| rand | owner | 32 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | 40960 / 73728 | 40960 / 73728 | 57344 / 90112 | 57344 / 73728 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 12110 / 24576 |
| rand | batch | 8 | - | - | - | - | - | - | - | 90112 / 122880 |
| rand | batch | 32 | - | - | - | - | - | - | - | 794624 / 1155072 |
| dense | floor | 1 | 130 / 230 | 130 / 242 | 130 / 250 | 150 / 310 | 170 / 330 | 230 / 410 | 162 / 322 | - |
| dense | floor_shared | 1 | 130 / 162 | 130 / 150 | 130 / 150 | 222 / 250 | 222 / 262 | 230 / 262 | 222 / 250 | - |
| dense | shared | 1 | 130 / 150 | 130 / 150 | 130 / 150 | 222 / 270 | 222 / 270 | 230 / 270 | 210 / 242 | - |
| dense | shared | 8 | 202 / 322 | 202 / 330 | 190 / 310 | 482 / 1470 | 470 / 1430 | 482 / 1362 | 470 / 1310 | - |
| dense | shared | 32 | 370 / 842 | 370 / 850 | 330 / 642 | 7510 / 73728 | 7222 / 73728 | 7502 / 73728 | 6390 / 73728 | - |
| dense | served | 1 | 390 / 430 | 402 / 430 | 402 / 450 | 402 / 442 | 410 / 462 | 410 / 450 | 422 / 462 | - |
| dense | served | 8 | 2430 / 5662 | 2442 / 5822 | 2422 / 5742 | 2422 / 5682 | 2430 / 5650 | 2442 / 5682 | 2442 / 5810 | - |
| dense | served | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | - |
| dense | owner | 1 | 542 / 782 | 530 / 790 | 530 / 790 | 570 / 842 | 590 / 942 | 642 / 970 | 582 / 882 | - |
| dense | owner | 8 | 3550 / 24576 | 3550 / 24576 | 3562 / 24576 | 3590 / 24576 | 3690 / 24576 | 4590 / 24576 | 3622 / 24576 | - |
| dense | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 57344 | 24576 / 57344 | 40960 / 57344 | 24576 / 57344 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 11962 / 13522 |
| dense | batch | 8 | - | - | - | - | - | - | - | 90112 / 106496 |
| dense | batch | 32 | - | - | - | - | - | - | - | 745472 / 1056768 |
| enum | floor | 1 | 130 / 170 | 142 / 170 | 142 / 162 | 162 / 202 | 170 / 210 | - | - | - |
| enum | floor_shared | 1 | 142 / 150 | 142 / 162 | 130 / 150 | 202 / 242 | 190 / 222 | - | - | - |
| enum | shared | 1 | 150 / 222 | 142 / 230 | 130 / 210 | 202 / 370 | 190 / 362 | - | - | - |
| enum | shared | 8 | 230 / 610 | 230 / 630 | 210 / 530 | 690 / 6550 | 702 / 6682 | - | - | - |
| enum | shared | 32 | 542 / 1190 | 570 / 1242 | 410 / 882 | 3170 / 155648 | 3250 / 155648 | - | - | - |
| enum | owner | 1 | 550 / 742 | 542 / 730 | 542 / 730 | 582 / 790 | 590 / 830 | - | - | - |
| enum | owner | 8 | 4530 / 15610 | 4502 / 15382 | 4482 / 24576 | 4510 / 15530 | 4502 / 15730 | - | - | - |
| enum | owner | 32 | 40960 / 40960 | 40960 / 40960 | 40960 / 40960 | 40960 / 40960 | 40960 / 40960 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 11582 / 15310 |
| enum | batch | 8 | - | - | - | - | - | - | - | 57344 / 73728 |
| enum | batch | 32 | - | - | - | - | - | - | - | 335872 / 778240 |
| str | floor | 1 | 150 / 190 | 150 / 190 | 150 / 182 | 190 / 230 | 210 / 242 | 262 / 290 | 202 / 690 | - |
| str | floor_shared | 1 | 170 / 242 | 162 / 242 | 162 / 242 | 302 / 470 | 282 / 442 | 290 / 442 | 282 / 430 | - |
| str | shared | 1 | 170 / 202 | 162 / 202 | 162 / 202 | 302 / 382 | 282 / 330 | 290 / 342 | 282 / 322 | - |
| str | shared | 8 | 270 / 462 | 270 / 470 | 282 / 490 | 570 / 1490 | 550 / 1542 | 582 / 1590 | 542 / 1490 | - |
| str | shared | 32 | 582 / 1150 | 582 / 1142 | 610 / 1210 | 5362 / 73728 | 5362 / 73728 | 5350 / 57344 | 5170 / 40960 | - |
| str | owner | 1 | 570 / 630 | 562 / 610 | 562 / 630 | 590 / 642 | 622 / 702 | 682 / 730 | 602 / 670 | - |
| str | owner | 8 | 3630 / 7802 | 3630 / 7870 | 3642 / 7702 | 3510 / 7550 | 3570 / 7690 | 4270 / 8670 | 3562 / 6510 | - |
| str | owner | 32 | 24576 / 57344 | 24576 / 57344 | 24576 / 57344 | 24576 / 57344 | 24576 / 57344 | 40960 / 57344 | 24576 / 57344 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 13390 / 15030 |
| str | batch | 8 | - | - | - | - | - | - | - | 106496 / 139264 |
| str | batch | 32 | - | - | - | - | - | - | - | 811008 / 1122304 |

## Memory (one task builds n keys, then deletes them; RSS)

RSS in MiB from /proc/self/statm: `built` after the build, `drained` right after deleting every key, `settled` after a further 50 ms park; `peak` is VmHWM. bytes/key is (built - base) / n. The lowest over the trials.

| backend | keys | n | collection | bytes/key | vs control | base | built | drained | settled | peak |
|---|---|---|---|---|---|---|---|---|---|---|
| native | seq | 1000000 | Dict | 82 |  | 3.2 | 82.2 | 82.2 | 82.3 | 82.3 |
| native | seq | 1000000 | shared Dict | 11 | 0.13x | 3.2 | 14.0 | 14.3 | 14.3 | 14.3 |
| native | seq | 1000000 | Set | 66 |  | 3.2 | 66.6 | 66.6 | 66.7 | 66.7 |
| native | seq | 1000000 | shared Set | 3 | 0.05x | 3.2 | 6.5 | 6.6 | 6.7 | 6.7 |
| native | seq | 20000 | Dict | 92 |  | 3.2 | 4.9 | 4.9 | 5.0 | 5.0 |
| native | seq | 20000 | shared Dict | 98 | 1.07x | 3.2 | 5.1 | 5.1 | 5.2 | 5.2 |
| native | seq | 20000 | Set | 70 |  | 3.2 | 4.6 | 4.6 | 4.6 | 4.6 |
| native | seq | 20000 | shared Set | 74 | 1.06x | 3.3 | 4.7 | 4.7 | 4.7 | 4.7 |
| native | rand | 1000000 | Dict | 82 |  | 3.2 | 82.3 | 82.3 | 82.3 | 82.3 |
| native | rand | 1000000 | shared Dict | 30 | 0.37x | 3.2 | 32.2 | 32.7 | 32.7 | 32.7 |
| native | rand | 1000000 | Set | 66 |  | 3.2 | 66.6 | 66.6 | 66.6 | 66.6 |
| native | rand | 1000000 | shared Set | 21 | 0.32x | 3.2 | 23.6 | 23.7 | 23.7 | 23.7 |
| native | rand | 20000 | Dict | 92 |  | 3.2 | 5.0 | 5.0 | 5.1 | 5.1 |
| native | rand | 20000 | shared Dict | 122 | 1.33x | 3.2 | 5.6 | 5.7 | 5.7 | 5.7 |
| native | rand | 20000 | Set | 70 |  | 3.2 | 4.6 | 4.6 | 4.6 | 4.6 |
| native | rand | 20000 | shared Set | 99 | 1.41x | 3.3 | 5.2 | 5.2 | 5.3 | 5.3 |
| vm | seq | 1000000 | Dict | 82 |  | 18.6 | 97.5 | 97.5 | 97.6 | 97.6 |
| vm | seq | 1000000 | shared Dict | 11 | 0.13x | 18.6 | 29.4 | 29.7 | 29.7 | 29.7 |
| vm | seq | 1000000 | Set | 66 |  | 18.6 | 81.9 | 81.9 | 81.9 | 81.9 |
| vm | seq | 1000000 | shared Set | 3 | 0.05x | 18.5 | 21.9 | 22.0 | 22.1 | 22.1 |
| vm | seq | 20000 | Dict | 88 |  | 18.4 | 20.1 | 20.1 | 20.2 | 20.2 |
| vm | seq | 20000 | shared Dict | 96 | 1.09x | 18.6 | 20.4 | 20.4 | 20.5 | 20.5 |
| vm | seq | 20000 | Set | 66 |  | 18.5 | 19.8 | 19.8 | 19.9 | 19.9 |
| vm | seq | 20000 | shared Set | 75 | 1.14x | 18.5 | 20.0 | 20.0 | 20.0 | 20.0 |
| vm | rand | 1000000 | Dict | 82 |  | 18.6 | 97.5 | 97.5 | 97.6 | 97.6 |
| vm | rand | 1000000 | shared Dict | 30 | 0.37x | 18.6 | 47.6 | 48.1 | 48.1 | 48.1 |
| vm | rand | 1000000 | Set | 66 |  | 18.7 | 82.0 | 82.0 | 82.1 | 82.1 |
| vm | rand | 1000000 | shared Set | 21 | 0.32x | 18.5 | 38.8 | 38.9 | 39.0 | 39.0 |
| vm | rand | 20000 | Dict | 88 |  | 18.5 | 20.2 | 20.2 | 20.2 | 20.2 |
| vm | rand | 20000 | shared Dict | 126 | 1.43x | 18.6 | 21.0 | 21.1 | 21.1 | 21.1 |
| vm | rand | 20000 | Set | 66 |  | 18.5 | 19.7 | 19.7 | 19.8 | 19.8 |
| vm | rand | 20000 | shared Set | 100 | 1.52x | 18.6 | 20.6 | 20.6 | 20.7 | 20.7 |

## GC effect (shared Dict readers while churn tasks rewrite it)

Phases: 0 readers alone, 1 readers + churn, 2 readers alone, 3 churn again, 4 readers alone. Read latency is one `d[k]` (ns); `block p99` is the slowest 1% of 1024-read blocks (us), which holds the reader's yields and any reclaim its scheduler runs there. RSS (MiB) is the sampler's last reading in each phase: a limbo that is reclaimed and reused stays flat in phase 3; one that is not climbs again; `-` is a phase the sampler took no sample in (it was stranded behind a task that never yields). yield 0 runs the readers' and churners' loops without a `coop` yield, so their schedulers report no quiescent state while they run. The best trial (lowest RSS at the end).

| backend | churn | yield | churn Mops/s | phase | read Mops/s | p50 | p99 | block p99 (us) | RSS end (MiB) |
|---|---|---|---|---|---|---|---|---|---|
| native | delins | 0 | 4.62 | 0 | 59.68 | 50 | 70 | 90 | 14.8 |
| native | delins | 0 | 4.62 | 1 | 29.66 | 110 | 210 | 155 | 18.2 |
| native | delins | 0 | 4.62 | 2 | 60.48 | 50 | 62 | 73 | 18.2 |
| native | delins | 0 | 4.62 | 3 | 29.71 | 110 | 210 | 155 | 18.3 |
| native | delins | 0 | 4.62 | 4 | 60.65 | 50 | 62 | 73 | 18.3 |
| native | delins | 1 | 4.53 | 0 | 57.94 | 50 | 70 | 90 | 14.8 |
| native | delins | 1 | 4.53 | 1 | 28.42 | 110 | 302 | 319 | 18.3 |
| native | delins | 1 | 4.53 | 2 | 59.33 | 50 | 62 | 73 | 18.3 |
| native | delins | 1 | 4.53 | 3 | 29.54 | 110 | 210 | 155 | 18.5 |
| native | delins | 1 | 4.53 | 4 | 59.25 | 50 | 62 | 73 | 18.5 |
| native | replace | 0 | 4.17 | 0 | 59.78 | 50 | 70 | 90 | 14.8 |
| native | replace | 0 | 4.17 | 1 | 26.15 | 130 | 222 | 172 | 18.1 |
| native | replace | 0 | 4.17 | 2 | 60.43 | 50 | 62 | 73 | 18.1 |
| native | replace | 0 | 4.17 | 3 | 26.68 | 130 | 222 | 172 | 18.2 |
| native | replace | 0 | 4.17 | 4 | 60.50 | 50 | 62 | 73 | 18.2 |
| native | replace | 1 | 4.16 | 0 | 57.52 | 50 | 90 | 106 | 14.8 |
| native | replace | 1 | 4.16 | 1 | 25.90 | 130 | 222 | 172 | 18.0 |
| native | replace | 1 | 4.16 | 2 | 59.31 | 50 | 62 | 73 | 18.0 |
| native | replace | 1 | 4.16 | 3 | 25.93 | 130 | 222 | 172 | 18.1 |
| native | replace | 1 | 4.16 | 4 | 58.50 | 50 | 70 | 90 | 18.1 |
| vm | delins | 0 | 4.51 | 0 | 12.60 | 110 | 190 | 385 | 29.8 |
| vm | delins | 0 | 4.51 | 1 | 9.73 | 202 | 582 | 712 | 33.3 |
| vm | delins | 0 | 4.51 | 2 | 13.04 | 110 | 162 | 352 | 33.3 |
| vm | delins | 0 | 4.51 | 3 | 10.28 | 190 | 270 | 417 | 33.6 |
| vm | delins | 0 | 4.51 | 4 | 13.02 | 110 | 142 | 335 | 33.7 |
| vm | delins | 1 | 4.66 | 0 | 12.78 | 110 | 142 | 335 | 29.8 |
| vm | delins | 1 | 4.66 | 1 | 10.29 | 190 | 270 | 417 | 33.2 |
| vm | delins | 1 | 4.66 | 2 | 12.99 | 110 | 150 | 352 | 33.2 |
| vm | delins | 1 | 4.66 | 3 | 10.23 | 190 | 270 | 434 | 33.2 |
| vm | delins | 1 | 4.66 | 4 | 12.92 | 110 | 150 | 352 | 33.2 |
| vm | replace | 0 | 3.58 | 0 | 12.64 | 110 | 202 | 385 | 29.8 |
| vm | replace | 0 | 3.58 | 1 | 9.23 | 222 | 710 | 860 | 33.2 |
| vm | replace | 0 | 3.58 | 2 | 13.08 | 110 | 142 | 335 | 33.2 |
| vm | replace | 0 | 3.58 | 3 | 9.75 | 222 | 282 | 450 | 33.4 |
| vm | replace | 0 | 3.58 | 4 | 13.04 | 110 | 142 | 335 | 33.4 |
| vm | replace | 1 | 3.58 | 0 | 12.69 | 110 | 190 | 385 | 29.9 |
| vm | replace | 1 | 3.58 | 1 | 9.70 | 222 | 382 | 516 | 35.9 |
| vm | replace | 1 | 3.58 | 2 | 13.08 | 110 | 142 | 335 | 35.9 |
| vm | replace | 1 | 3.58 | 3 | 9.77 | 222 | 282 | 434 | 35.9 |
| vm | replace | 1 | 3.58 | 4 | 12.99 | 110 | 142 | 335 | 35.9 |

## Transaction blocks (bench_txn.velo)

W = S tasks. `hot`: every block reads 8 of 16 hot keys and increments the other 8; Mblocks/s for the blocks, the owner task running each block on its Dict (one round trip per block) and the batching owner (B=64 blocks per request). `fair` / `long`: one task runs 64-read or 10^4-read blocks among W-1 one-read-one-write ones; Mblocks/s for all of them and the wide task's own µs per block.

| backend | S | blocks | owner | batch (B=64) |
|---|---|---|---|---|
| native | 2 | 1.17 | 2.33 | 13.34 |
| native | 8 | 0.91 | 1.68 | 12.66 |
| native | 32 | 0.54 | 1.83 | 13.51 |
| vm | 2 | 0.64 | 0.69 | 0.94 |
| vm | 8 | 0.53 | 0.70 | 1.05 |
| vm | 32 | 0.32 | 0.56 | 1.03 |

| backend | shape | S | all blocks | wide µs/block |
|---|---|---|---|---|
| native | fair | 2 | 3.66 | 3.3 |
| native | fair | 8 | 1.68 | 9.9 |
| native | fair | 32 | 0.88 | 42.1 |
| native | long | 2 | 0.24 | 71.4 |
| native | long | 8 | 0.84 | 133.7 |
| native | long | 32 | 1.36 | 364.5 |
| vm | fair | 2 | 1.82 | 7.7 |
| vm | fair | 8 | 1.22 | 14.6 |
| vm | fair | 32 | 0.94 | 76.5 |
| vm | long | 2 | 0.05 | 330.1 |
| vm | long | 8 | 0.27 | 417.9 |
| vm | long | 32 | 0.50 | 979.4 |

## SmallBank (bench_smallbank.velo)

T = S terminals running the OLTP-Bench mix (15% each, SendPayment 25%) on one `shared Dict[int, int]`, 1000 customers, 90% of the picks on the first 10. Committed transactions per second for each type (k/s, best of the trials) over the phase's wall time, so the columns follow the mix; `rolled back` (first trial) is the share of the issued transactions that rolled back (TransactSavings below zero, SendPayment short of funds). The program checks money conservation, the write-check rule and the balance snapshot exactly and exits 1 on a violation; how often a body re-ran is not visible to a velo program.

| backend | T | balance | deposit checking | transact savings | amalgamate | write check | send payment | total | rolled back |
|---|---|---|---|---|---|---|---|---|---|
| native | 1 | 510 | 511 | 308 | 512 | 512 | 351 | 2707 | 21% |
| native | 8 | 421 | 421 | 248 | 419 | 421 | 242 | 2175 | 23% |
| native | 16 | 271 | 270 | 155 | 269 | 270 | 135 | 1373 | 24% |
| vm | 1 | 72 | 71 | 45 | 72 | 73 | 57 | 392 | 19% |
| vm | 8 | 268 | 267 | 163 | 270 | 268 | 196 | 1435 | 20% |
| vm | 16 | 170 | 173 | 101 | 171 | 173 | 109 | 900 | 22% |
```

#### bench_sodium

```
# sodium benchmark (report)

| Field | Value |
|---|---|
| Timestamp (UTC) | 2026-12-19T05:31:55Z |
| Timestamp (local) | 2026-12-19 07:31:55 +0200 |
| Velo version | 0.1.5 |
| CPU | AMD Ryzen 9 9950X 16-Core Processor (16 cores / 2 threads) |
| Cache | L1d 768 KiB (16 instances) / L2 16 MiB (16 instances) / L3 64 MiB (2 instances) |
| Memory | 30.0 GB |
| OS | Ubuntu 26.04.1 LTS (kernel 7.0.0-48-generic) |
| Compiler | cc (Ubuntu 15.2.0-16ubuntu1) 15.2.0 |
| libc | ldd (Ubuntu GLIBC 2.43-2ubuntu2.8) 2.43 (dynamic) |
| Git hash | 3f46a6901 (DIRTY (uncommitted changes present: docs/reports/0.1.5/)) |
| Git hash (full) | 3f46a69016dc954c1295575ecc1c41a53043b056 |
| Build type | Release |
| VELO_TENSOR_ACCEL | ON |
| VELO_HAVE_CBLAS | 1 |
| VELO_EXTERN (FFI) | ON |
| VELO_HAVE_SQLITE3 | 1 |
| CPU affinity | off |
| Load average (1/5/15m) | 6.49 3.33 1.50 |

Each row is one run of one operation's loop: its wall time alone
(process start excluded), the rate, and the process's peak
resident size. x25519: client sessions (one X25519 and one
BLAKE2b each); argon2: Argon2id derivations, 2 passes over 64 MiB;
aead: XChaCha20-Poly1305 over 64 KiB chunks, as MB/s.

| Contender | Operation | n | Trial | s | Rate | Peak MB |
|---|---|---|---|---|---|---|
| velo-native | x25519 | 4000 | 1 | 0.122 | 32786.9 /s | 2.8 |
| velo-vm | x25519 | 4000 | 1 | 0.128 | 31250.0 /s | 20.0 |
| py-pynacl | x25519 | 4000 | 1 | 0.089 | 44943.8 /s | 13.3 |
| velo-native | argon2 | 10 | 1 | 0.263 | 38.0 /s | 66.7 |
| velo-vm | argon2 | 10 | 1 | 0.268 | 37.3 /s | 83.7 |
| py-pynacl | argon2 | 10 | 1 | 0.267 | 37.5 /s | 77.4 |
| velo-native | aead | 4096 | 1 | 0.133 | 1924.8 MB/s | 3.6 |
| velo-vm | aead | 4096 | 1 | 0.138 | 1855.1 MB/s | 20.7 |
| py-pynacl | aead | 4096 | 1 | 0.140 | 1828.6 MB/s | 13.6 |
```

#### bench_task_park

```
park/wake cycles : 200000
total            : 0.0174 s
per cycle        : 86.8 ns
```

#### Delta vs 0.1.4

##### bench_bulk

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| into M=# N=# single # ns/key | into M=# N=# single # ns/key | 3 | 176.4 | 176.7 | +0.2% |
| into M=# N=# auto # ns/key | into M=# N=# auto # ns/key | 3 | 143.3 | 140.3 | -2.1% |
| into M=# N=# attempt # ns/key | into M=# N=# attempt # ns/key | 3 | 122.8 | 122.4 | -0.3% |
| into M=# N=# merge_walk # ns/key | into M=# N=# merge_walk # ns/key | 3 | 178.2 | 170.6 | -4.3% |
| into M=# N=# rebuild # ns/key | into M=# N=# rebuild # ns/key | 3 | 412.8 | 417.6 | +1.2% |
| into M=# N=# single # ns/key | into M=# N=# single # ns/key | 3 | 184.0 | 183.4 | -0.3% |
| into M=# N=# auto # ns/key | into M=# N=# auto # ns/key | 3 | 135.8 | 135.9 | +0.1% |
| into M=# N=# attempt # ns/key | into M=# N=# attempt # ns/key | 3 | 117.8 | 117.4 | -0.3% |
| into M=# N=# merge_walk # ns/key | into M=# N=# merge_walk # ns/key | 3 | 126.3 | 126.6 | +0.2% |
| into M=# N=# rebuild # ns/key | into M=# N=# rebuild # ns/key | 3 | 133.7 | 133.9 | +0.1% |
| sets M=# overlap=#% union single # ms | sets M=# overlap=#% union single # ms | 3 | 2.18 | 2.21 | +1.4% |
| sets M=# overlap=#% union auto # ms | sets M=# overlap=#% union auto # ms | 3 | 0.88 | 0.89 | +1.1% |
| sets M=# overlap=#% union merge_walk # ms | sets M=# overlap=#% union merge_walk # ms | 3 | 0.86 | 0.87 | +1.2% |
| sets M=# overlap=#% intersect single # ms | sets M=# overlap=#% intersect single # ms | 3 | 2.19 | 2.28 | +4.1% |
| sets M=# overlap=#% intersect auto # ms | sets M=# overlap=#% intersect auto # ms | 3 | 0.54 | 0.57 | +5.6% |
| sets M=# overlap=#% intersect attempt # ms | sets M=# overlap=#% intersect attempt # ms | 3 | 1.24 | 1.28 | +3.2% |
| sets M=# overlap=#% difference single # ms | sets M=# overlap=#% difference single # ms | 3 | 1.66 | 1.67 | +0.6% |
| sets M=# overlap=#% difference auto # ms | sets M=# overlap=#% difference auto # ms | 3 | 0.47 | 0.48 | +2.1% |
| sets M=# overlap=#% difference attempt # ms | sets M=# overlap=#% difference attempt # ms | 3 | 1.10 | 1.11 | +0.9% |
| into M=# N=# single # ns/key | into M=# N=# single # ns/key | 3 | 148.2 | 144.6 | -2.4% |
| into M=# N=# auto # ns/key | into M=# N=# auto # ns/key | 3 | 119.2 | 120.1 | +0.8% |

25 line(s) paired (4 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

##### bench_collections

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 2 | 17.5 | 17.6 | +0.6% |
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 2 | 19.8 | 20.5 | +3.5% |
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 2 | 34.5 | 36.7 | +6.4% |
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 2 | 75.3 | 79.1 | +5.0% |
| region # chunk(s) of # B create+fill+destroy # ns/region | region # chunk(s) of # B create+fill+destroy # ns/region | 3 | 27.1 | 29.8 | +10.0% |
| region # chunk(s) of # B create+fill+destroy # ns/region | region # chunk(s) of # B create+fill+destroy # ns/region | 3 | 129.5 | 153.6 | +18.6% |

9 line(s) paired (3 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

##### bench_csv

(no baseline raw output in 0.1.4)

##### bench_lang_eval

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| ---- engine phases (single core, # engine lives after # warm | ---- engine phases (single core, # engine lives after # warm-up) ---- | 2 | 24138 | 22331 | -7.5% |
| ---- engine phases (single core, # engine lives after # warm | boot: scheduler create median # us min # us | 1 | 0.41 | 0.47 | +14.6% |
| ---- engine phases (single core, # engine lives after # warm | shutdown: settle + cluster join median # us min # us | 1 | 0.08 | 0.07 | -12.5% |
| ---- engine phases (single core, # engine lives after # warm | shutdown: scheduler destroy median # us min # us | 1 | 0.46 | 0.49 | +6.5% |
| ---- engine phases (single core, # engine lives after # warm | boot + shutdown (no run) median # us min # us | 1 | 1.03 | 1.11 | +7.8% |
| ---- engine phases (single core, # engine lives after # warm | wakeup pipe create + close median # us min # us | 1 | 0.73 | 0.75 | +2.7% |
| ---- engine phases (single core, # engine lives after # warm | thread spawn + join median # us min # us | 1 | 6.06 | 6.49 | +7.1% |
| ---- engine phases (single core, # engine lives after # warm | map + first touch + unmap # KiB median # us min # us | 2 | 24.17 | 25.55 | +5.7% |
| ---- process start (this harness = the VM's process; # spawn | start: exec to main median # us min # us | 1 | 1173.50 | 1246.06 | +6.2% |
| ---- process start (this harness = the VM's process; # spawn | exit: main to the parent's waitpid median # us min # us | 1 | 88.22 | 116.89 | +32.5% |
| ---- daemon mode (velo --serve; whole requests, # each, afte | trivial: velo prog.velo (a process) median # us min # us | 1 | 2365.4 | 1802.9 | -23.8% |
| ---- daemon mode (velo --serve; whole requests, # each, afte | trivial: velo --attach (a client process) median # us min # us | 1 | 1798.7 | 1814.3 | +0.9% |
| ---- daemon mode (velo --serve; whole requests, # each, afte | trivial: veloattach (the small client) median # us min # us | 1 | 553.8 | 545.1 | -1.6% |
| ---- daemon mode (velo --serve; whole requests, # each, afte | trivial: client half, cache warm median # us min # us | 1 | 366.5 | 347.2 | -5.3% |
| ---- daemon mode (velo --serve; whole requests, # each, afte | trivial: client half, uncached median # us min # us | 1 | 1194.0 | 509.7 | -57.3% |
| ---- daemon mode (velo --serve; whole requests, # each, afte | stdlib imports: velo prog.velo (a process) median # us min # us | 1 | 92821.0 | 135189.4 | +45.6% |
| ---- daemon mode (velo --serve; whole requests, # each, afte | stdlib imports: velo --attach (a client process) median # us min # us | 1 | 5580.4 | 6870.8 | +23.1% |
| ---- daemon mode (velo --serve; whole requests, # each, afte | stdlib imports: veloattach (the small client) median # us min # us | 1 | 3948.1 | 5168.3 | +30.9% |
| ---- daemon mode (velo --serve; whole requests, # each, afte | stdlib imports: client half, cache warm median # us min # us | 1 | 3710.4 | 4816.2 | +29.8% |
| ---- daemon mode (velo --serve; whole requests, # each, afte | stdlib imports: client half, uncached median # us min # us | 1 | 91023.8 | 133542.8 | +46.7% |
| #. straight-line arithmetic (# statements/run, no loop/call) | bytecode VM : median # us/run min # us/run cv #% (K=# x #) # stmts/s | 1 | 12.33 | 12.36 | +0.2% |
| #. straight-line arithmetic (# statements/run, no loop/call) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 9948.7 | 6433.5 | -35.3% |
| #. straight-line arithmetic (# statements/run, no loop/call) | native C : median # us/run min # us/run cv #% (K=# x #) [K at its cap: the C compiler folded the work away] | 3 | 1.2 | 0.1 | -91.7% |
| #. straight-line arithmetic (# statements/run, no loop/call) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 137.8 | 146.4 | +6.2% |
| #. compute (nested loop L=# => # iters/run, sq() call each) | bytecode VM : median # us/run min # us/run cv #% (K=# x #) # iters/s | 1 | 444.48 | 447.02 | +0.6% |
| #. compute (nested loop L=# => # iters/run, sq() call each) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 339.5 | 208.3 | -38.6% |
| #. compute (nested loop L=# => # iters/run, sq() call each) | native C : median # us/run min # us/run cv #% (K=# x #) # iters/s | 1 | 9.85 | 9.19 | -6.7% |
| #. compute (nested loop L=# => # iters/run, sq() call each) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 137.9 | 141.5 | +2.6% |
| #. compute (nested loop L=# => # iters/run, sq() call each) | C speedup : #x vs VM (medians) | 1 | 45.14 | 48.66 | +7.8% |
| #. run rate (trivial task: return #) -- per-run floor, one e | VM floor : median # us/run min # us/run cv #% (K=# x #) | 1 | 2.35 | 2.70 | +14.9% |
| #. run rate (trivial task: return #) -- per-run floor, one e | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 195.8 | 60.9 | -68.9% |
| #. run rate (trivial task: return #) -- per-run floor, one e | native floor: median # us/run min # us/run cv #% (K=# x #) | 1 | 1.95 | 2.23 | +14.4% |
| #. run rate (trivial task: return #) -- per-run floor, one e | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 135.9 | 138.8 | +2.1% |
| #. run rate (trivial task: return #) -- per-run floor, one e | C speedup : #x vs VM (medians) | 1 | 1.20 | 1.21 | +0.8% |
| #. spawn/join (# children/run; cooperative, single core) | bytecode VM : median # us/run min # us/run cv #% (K=# x #) # completions/s | 1 | 2.82 | 2.91 | +3.2% |
| #. spawn/join (# children/run; cooperative, single core) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 238.6 | 116.0 | -51.4% |
| #. spawn/join (# children/run; cooperative, single core) | native C : median # us/run min # us/run cv #% (K=# x #) # completions/s | 2 | 1.75 | 1.76 | +0.6% |
| #. spawn/join (# children/run; cooperative, single core) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 137.1 | 134.7 | -1.8% |
| #. spawn/join (# children/run; cooperative, single core) | C speedup : #x vs VM (medians) | 1 | 1.61 | 1.65 | +2.5% |
| #. ackermann ack(#,#) (recursion + if) | bytecode VM : median # us/run min # us/run cv #% (K=# x #) | 1 | 974.68 | 996.94 | +2.3% |
| #. ackermann ack(#,#) (recursion + if) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 261.8 | 138.7 | -47.0% |
| #. ackermann ack(#,#) (recursion + if) | native C : median # us/run min # us/run cv #% (K=# x #) | 1 | 34.47 | 42.83 | +24.3% |
| #. ackermann ack(#,#) (recursion + if) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 137.3 | 140.6 | +2.4% |
| #. ackermann ack(#,#) (recursion + if) | C speedup : #x vs VM (medians) | 1 | 28.28 | 23.28 | -17.7% |
| #. bubblesort (mutable list, n=#) | bytecode VM : median # us/run min # us/run cv #% (K=# x #) | 1 | 502.11 | 488.40 | -2.7% |
| #. bubblesort (mutable list, n=#) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 3565.6 | 165.4 | -95.4% |
| #. bubblesort (mutable list, n=#) | native C : median # us/run min # us/run cv #% (K=# x #) | 1 | 3.00 | 3.22 | +7.3% |
| #. bubblesort (mutable list, n=#) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 139.2 | 139.5 | +0.2% |
| #. bubblesort (mutable list, n=#) | C speedup : #x vs VM (medians) | 1 | 167.10 | 151.61 | -9.3% |
| #. mandelbrot (float kernel, #x#) | bytecode VM : median # us/run min # us/run cv #% (K=# x #) | 1 | 1482.51 | 1431.92 | -3.4% |
| #. mandelbrot (float kernel, #x#) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 254.5 | 152.6 | -40.0% |
| #. mandelbrot (float kernel, #x#) | native C : median # us/run min # us/run cv #% (K=# x #) | 1 | 37.72 | 37.96 | +0.6% |
| #. mandelbrot (float kernel, #x#) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 133.8 | 140.9 | +5.3% |
| #. mandelbrot (float kernel, #x#) | C speedup : #x vs VM (medians) | 1 | 39.30 | 37.72 | -4.0% |
| #. n-queens (recursion + list mutation, n=#) | bytecode VM : median # us/run min # us/run cv #% (K=# x #) | 1 | 12933.65 | 12745.27 | -1.5% |
| #. n-queens (recursion + list mutation, n=#) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 294.3 | 186.8 | -36.5% |
| #. n-queens (recursion + list mutation, n=#) | native C : median # us/run min # us/run cv #% (K=# x #) | 1 | 558.15 | 568.65 | +1.9% |
| #. n-queens (recursion + list mutation, n=#) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 134.9 | 139.1 | +3.1% |
| #. n-queens (recursion + list mutation, n=#) | C speedup : #x vs VM (medians) | 1 | 23.17 | 22.41 | -3.3% |
| #. binary trees (struct alloc, depth #) | bytecode VM : median # us/run min # us/run cv #% (K=# x #) | 1 | 980.92 | 1027.02 | +4.7% |
| #. binary trees (struct alloc, depth #) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 247.7 | 127.2 | -48.6% |
| #. binary trees (struct alloc, depth #) | native C : median # us/run min # us/run cv #% (K=# x #) | 1 | 27.15 | 27.76 | +2.2% |
| #. binary trees (struct alloc, depth #) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 139.9 | 146.8 | +4.9% |
| #. binary trees (struct alloc, depth #) | C speedup : #x vs VM (medians) | 1 | 36.13 | 36.99 | +2.4% |
| #. comprehensions (list/set/dict comp over range(#)) | bytecode VM : median # us/run min # us/run cv #% (K=# x #) | 1 | 32.93 | 32.61 | -1.0% |
| #. comprehensions (list/set/dict comp over range(#)) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 253.6 | 132.3 | -47.8% |
| #. comprehensions (list/set/dict comp over range(#)) | native C : median # us/run min # us/run cv #% (K=# x #) | 1 | 4.27 | 3.26 | -23.7% |
| #. comprehensions (list/set/dict comp over range(#)) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 136.7 | 142.5 | +4.2% |
| #. comprehensions (list/set/dict comp over range(#)) | C speedup : #x vs VM (medians) | 1 | 7.72 | 9.99 | +29.4% |
| #. list ops (append/index read+write/len, n=#) | bytecode VM : median # us/run min # us/run cv #% (K=# x #) | 1 | 392.57 | 379.86 | -3.2% |
| #. list ops (append/index read+write/len, n=#) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 252.0 | 151.5 | -39.9% |
| #. list ops (append/index read+write/len, n=#) | native C : median # us/run min # us/run cv #% (K=# x #) | 1 | 2.75 | 3.34 | +21.5% |
| #. list ops (append/index read+write/len, n=#) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 135.6 | 139.9 | +3.2% |
| #. list ops (append/index read+write/len, n=#) | C speedup : #x vs VM (medians) | 1 | 142.52 | 113.65 | -20.3% |
| #. dict ops (insert + lookup, n=#, hashed) | bytecode VM : median # us/run min # us/run cv #% (K=# x #) | 1 | 33.54 | 32.93 | -1.8% |
| #. dict ops (insert + lookup, n=#, hashed) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 239.4 | 133.8 | -44.1% |
| #. dict ops (insert + lookup, n=#, hashed) | native C : median # us/run min # us/run cv #% (K=# x #) | 1 | 4.33 | 3.52 | -18.7% |
| #. dict ops (insert + lookup, n=#, hashed) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 142.5 | 141.8 | -0.5% |
| #. dict ops (insert + lookup, n=#, hashed) | C speedup : #x vs VM (medians) | 1 | 7.75 | 9.37 | +20.9% |
| #. set ops (add + in, n=#, hashed) | bytecode VM : median # us/run min # us/run cv #% (K=# x #) | 1 | 48.98 | 46.42 | -5.2% |
| #. set ops (add + in, n=#, hashed) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 257.4 | 162.8 | -36.8% |
| #. set ops (add + in, n=#, hashed) | native C : median # us/run min # us/run cv #% (K=# x #) | 1 | 2.99 | 3.61 | +20.7% |
| #. set ops (add + in, n=#, hashed) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 2 | 28.4 | 28.5 | +0.4% |
| #. set ops (add + in, n=#, hashed) | C speedup : #x vs VM (medians) | 1 | 16.39 | 12.85 | -21.6% |
| #. pattern matching (sum dispatch + literal/or/guard, #x) | bytecode VM : median # us/run min # us/run cv #% (K=# x #) | 1 | 433.24 | 426.55 | -1.5% |
| #. pattern matching (sum dispatch + literal/or/guard, #x) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 274.0 | 177.8 | -35.1% |
| #. pattern matching (sum dispatch + literal/or/guard, #x) | native C : median # us/run min # us/run cv #% (K=# x #) | 1 | 7.11 | 6.24 | -12.2% |
| #. pattern matching (sum dispatch + literal/or/guard, #x) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 140.7 | 148.5 | +5.5% |
| #. pattern matching (sum dispatch + literal/or/guard, #x) | C speedup : #x vs VM (medians) | 1 | 60.89 | 68.40 | +12.3% |
| #. channels (producer/consumer, # send/recv) | bytecode VM : median # us/run min # us/run cv #% (K=# x #) # send/recv/s | 1 | 34.38 | 34.98 | +1.7% |
| #. channels (producer/consumer, # send/recv) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 269.0 | 164.3 | -38.9% |
| #. channels (producer/consumer, # send/recv) | native C : median # us/run min # us/run cv #% (K=# x #) # send/recv/s | 1 | 6.31 | 7.34 | +16.3% |
| #. channels (producer/consumer, # send/recv) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 140.6 | 137.3 | -2.3% |
| #. channels (producer/consumer, # send/recv) | C speedup : #x vs VM (medians) | 1 | 5.45 | 4.77 | -12.5% |
| #. strings (concat/str/len/startswith/upper, #x) | bytecode VM : median # us/run min # us/run cv #% (K=# x #) | 1 | 88.85 | 91.13 | +2.6% |
| #. strings (concat/str/len/startswith/upper, #x) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 242.9 | 147.5 | -39.3% |
| #. strings (concat/str/len/startswith/upper, #x) | native C : median # us/run min # us/run cv #% (K=# x #) | 1 | 14.32 | 14.07 | -1.7% |
| #. strings (concat/str/len/startswith/upper, #x) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 136.8 | 142.5 | +4.2% |
| #. strings (concat/str/len/startswith/upper, #x) | C speedup : #x vs VM (medians) | 1 | 6.20 | 6.48 | +4.5% |
| #. HTTP server throughput (# sequential GET / requests) | bytecode VM : median # us/run min # us/run cv #% (K=# x #) # req/s | 1 | 1274.53 | 1468.50 | +15.2% |
| #. HTTP server throughput (# sequential GET / requests) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 9301.9 | 16970.8 | +82.4% |
| #. HTTP server throughput (# sequential GET / requests) | native C : median # us/run min # us/run cv #% (K=# x #) # req/s | 1 | 777.29 | 875.76 | +12.7% |
| #. HTTP server throughput (# sequential GET / requests) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 142.2 | 169.0 | +18.8% |
| #. HTTP server throughput (# sequential GET / requests) | C speedup : #x vs VM (medians) | 1 | 1.64 | 1.68 | +2.4% |
| #. HTTPS/TLS round trip (# fresh handshakes + echo) | bytecode VM : median # us/run min # us/run cv #% (K=# x #) # handshake+roundtrip/s | 1 | 17107.44 | 17537.50 | +2.5% |
| #. HTTPS/TLS round trip (# fresh handshakes + echo) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 666.9 | 580.0 | -13.0% |
| #. HTTPS/TLS round trip (# fresh handshakes + echo) | native C : median # us/run min # us/run cv #% (K=# x #) # handshake+roundtrip/s | 1 | 17012.98 | 17362.91 | +2.1% |
| #. HTTPS/TLS round trip (# fresh handshakes + echo) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 340.9 | 347.7 | +2.0% |
| #. text classifier: train (logistic regression, # epochs) | bytecode VM : median # us/run min # us/run cv #% (K=# x #) # epoch/s | 1 | 20760.26 | 19024.24 | -8.4% |
| #. text classifier: train (logistic regression, # epochs) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 35399.2 | 76544.6 | +116.2% |
| #. text classifier: train (logistic regression, # epochs) | native C : median # us/run min # us/run cv #% (K=# x #) # epoch/s | 1 | 12165.99 | 12284.26 | +1.0% |
| #. text classifier: train (logistic regression, # epochs) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 755.9 | 764.0 | +1.1% |
| #. text classifier: train (logistic regression, # epochs) | C speedup : #x vs VM (medians) | 1 | 1.71 | 1.55 | -9.4% |
| #. text classifier: predict (single-message batches, #x) | bytecode VM : median # us/run min # us/run cv #% (K=# x #) # prediction/s | 1 | 23162.44 | 21719.38 | -6.2% |
| #. text classifier: predict (single-message batches, #x) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 36699.3 | 74182.0 | +102.1% |
| #. text classifier: predict (single-message batches, #x) | native C : median # us/run min # us/run cv #% (K=# x #) # prediction/s | 1 | 12830.89 | 11996.86 | -6.5% |
| #. text classifier: predict (single-message batches, #x) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 760.1 | 765.3 | +0.7% |
| #. JSON parse (fixed document, #x) | bytecode VM : median # us/run min # us/run cv #% (K=# x #) # parse/s | 1 | 14622.87 | 13756.65 | -5.9% |
| #. JSON parse (fixed document, #x) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 3328.0 | 3693.9 | +11.0% |
| #. JSON parse (fixed document, #x) | native C : median # us/run min # us/run cv #% (K=# x #) # parse/s | 1 | 796.63 | 966.57 | +21.3% |
| #. JSON parse (fixed document, #x) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 140.6 | 144.1 | +2.5% |
| #. JSON parse (fixed document, #x) | C speedup : #x vs VM (medians) | 1 | 18.36 | 14.23 | -22.5% |
| #. tensor matmul #x# F# (pure-C kernel) | bytecode VM : median # us/run min # us/run cv #% (K=# x #) | 1 | 705.20 | 652.66 | -7.5% |
| #. tensor matmul #x# F# (pure-C kernel) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 279.7 | 178.0 | -36.4% |
| #. tensor matmul #x# F# (pure-C kernel) | native C : median # us/run min # us/run cv #% (K=# x #) | 1 | 407.89 | 413.41 | +1.4% |
| #. tensor matmul #x# F# (pure-C kernel) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 154.2 | 142.0 | -7.9% |
| #. tensor matmul #x# F# (pure-C kernel) | C speedup : #x vs VM (medians) | 1 | 1.73 | 1.58 | -8.7% |
| #. tensor matmul #x# F# (CBLAS-accelerated kernel) | bytecode VM : median # us/run min # us/run cv #% (K=# x #) | 1 | 588.86 | 506.87 | -13.9% |
| #. tensor matmul #x# F# (CBLAS-accelerated kernel) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 278.2 | 176.0 | -36.7% |
| #. tensor matmul #x# F# (CBLAS-accelerated kernel) | native C : median # us/run min # us/run cv #% (K=# x #) | 1 | 14.34 | 14.96 | +4.3% |
| #. tensor matmul #x# F# (CBLAS-accelerated kernel) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 756.3 | 788.2 | +4.2% |
| #. tensor matmul #x# F# (CBLAS-accelerated kernel) | C speedup : #x vs VM (medians) | 1 | 41.06 | 33.88 | -17.5% |
| #. keyed: Set[K] hand-written __hash__/__eq__ (n=#k) | bytecode VM : median # us/run min # us/run cv #% (K=# x #) | 1 | 4684.89 | 4804.33 | +2.5% |
| #. keyed: Set[K] hand-written __hash__/__eq__ (n=#k) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 290.3 | 201.5 | -30.6% |
| #. keyed: Set[K] hand-written __hash__/__eq__ (n=#k) | native C : median # us/run min # us/run cv #% (K=# x #) | 1 | 75.49 | 214.54 | +184.2% |
| #. keyed: Set[K] hand-written __hash__/__eq__ (n=#k) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 140.5 | 143.3 | +2.0% |
| #. keyed: Set[K] hand-written __hash__/__eq__ (n=#k) | C speedup : #x vs VM (medians) | 1 | 62.06 | 22.39 | -63.9% |
| #. keyed: Set[K] @derive[eq, hash] (n=#k) | bytecode VM : median # us/run min # us/run cv #% (K=# x #) | 1 | 1832.03 | 1809.49 | -1.2% |
| #. keyed: Set[K] @derive[eq, hash] (n=#k) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 297.6 | 339.3 | +14.0% |
| #. keyed: Set[K] @derive[eq, hash] (n=#k) | native C : median # us/run min # us/run cv #% (K=# x #) | 1 | 211.19 | 280.85 | +33.0% |
| #. keyed: Set[K] @derive[eq, hash] (n=#k) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 146.0 | 139.2 | -4.7% |
| #. keyed: Set[K] @derive[eq, hash] (n=#k) | C speedup : #x vs VM (medians) | 1 | 8.67 | 6.44 | -25.7% |
| #. keyed: Set[int] baseline (n=#k) | bytecode VM : median # us/run min # us/run cv #% (K=# x #) | 1 | 1077.79 | 1054.89 | -2.1% |
| #. keyed: Set[int] baseline (n=#k) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 256.3 | 153.6 | -40.1% |
| #. keyed: Set[int] baseline (n=#k) | native C : median # us/run min # us/run cv #% (K=# x #) | 1 | 133.14 | 146.81 | +10.3% |
| #. keyed: Set[int] baseline (n=#k) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 137.1 | 140.0 | +2.1% |
| #. keyed: Set[int] baseline (n=#k) | C speedup : #x vs VM (medians) | 1 | 8.10 | 7.19 | -11.2% |
| #. keyed: Dict[K, int] hand-written dunders (n=#k) | bytecode VM : median # us/run min # us/run cv #% (K=# x #) | 1 | 4240.32 | 4881.94 | +15.1% |
| #. keyed: Dict[K, int] hand-written dunders (n=#k) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 271.5 | 172.9 | -36.3% |
| #. keyed: Dict[K, int] hand-written dunders (n=#k) | native C : median # us/run min # us/run cv #% (K=# x #) | 1 | 169.82 | 271.12 | +59.7% |
| #. keyed: Dict[K, int] hand-written dunders (n=#k) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 135.7 | 144.2 | +6.3% |
| #. keyed: Dict[K, int] hand-written dunders (n=#k) | C speedup : #x vs VM (medians) | 1 | 24.97 | 18.01 | -27.9% |
| #. keyed: control -- K(i) built, Set[int] keyed by k.x (n=#k | bytecode VM : median # us/run min # us/run cv #% (K=# x #) | 1 | 1588.25 | 1533.69 | -3.4% |
| #. keyed: control -- K(i) built, Set[int] keyed by k.x (n=#k | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 294.1 | 204.6 | -30.4% |
| #. keyed: control -- K(i) built, Set[int] keyed by k.x (n=#k | native C : median # us/run min # us/run cv #% (K=# x #) | 1 | 259.08 | 227.75 | -12.1% |
| #. keyed: control -- K(i) built, Set[int] keyed by k.x (n=#k | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 149.2 | 139.9 | -6.2% |
| #. keyed: control -- K(i) built, Set[int] keyed by k.x (n=#k | C speedup : #x vs VM (medians) | 1 | 6.13 | 6.73 | +9.8% |
| #. parallel for (CPU-bound, # slots x #-step LCG; single sch | bytecode VM : median # us/run min # us/run cv #% (K=# x #) # slots/s | 1 | 14682.88 | 13426.13 | -8.6% |
| #. parallel for (CPU-bound, # slots x #-step LCG; single sch | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 297.5 | 224.2 | -24.6% |
| #. parallel for (CPU-bound, # slots x #-step LCG; single sch | native C : median # us/run min # us/run cv #% (K=# x #) # slots/s | 1 | 1804.23 | 1525.07 | -15.5% |
| #. parallel for (CPU-bound, # slots x #-step LCG; single sch | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 133.1 | 136.5 | +2.6% |
| #. parallel for (CPU-bound, # slots x #-step LCG; single sch | C speedup : #x vs VM (medians) | 1 | 8.14 | 8.80 | +8.1% |
| #. spawn fan-out/join in a Domain (# CPU-bound children; sin | bytecode VM : median # us/run min # us/run cv #% (K=# x #) # children/s | 1 | 3656.61 | 3758.02 | +2.8% |
| #. spawn fan-out/join in a Domain (# CPU-bound children; sin | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 285.6 | 178.1 | -37.6% |
| #. spawn fan-out/join in a Domain (# CPU-bound children; sin | native C : median # us/run min # us/run cv #% (K=# x #) # children/s | 1 | 455.51 | 459.43 | +0.9% |
| #. spawn fan-out/join in a Domain (# CPU-bound children; sin | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 131.0 | 139.9 | +6.8% |
| #. spawn fan-out/join in a Domain (# CPU-bound children; sin | C speedup : #x vs VM (medians) | 1 | 8.03 | 8.18 | +1.9% |
| #. keyed: Dict[int, int] baseline (n=#k) | bytecode VM : median # us/run min # us/run cv #% (K=# x #) | 1 | 850.34 | 856.85 | +0.8% |
| #. keyed: Dict[int, int] baseline (n=#k) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 248.5 | 149.8 | -39.7% |
| #. keyed: Dict[int, int] baseline (n=#k) | native C : median # us/run min # us/run cv #% (K=# x #) | 1 | 170.48 | 172.17 | +1.0% |
| #. keyed: Dict[int, int] baseline (n=#k) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 140.9 | 143.7 | +2.0% |
| #. keyed: Dict[int, int] baseline (n=#k) | C speedup : #x vs VM (medians) | 1 | 4.99 | 4.98 | -0.2% |
| #. hot int loop (#M iterations: (s + i*#) % #) | bytecode VM : median # us/run min # us/run cv #% (K=# x #) # iters/s | 1 | 43462.89 | 42856.77 | -1.4% |
| #. hot int loop (#M iterations: (s + i*#) % #) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 224.3 | 117.6 | -47.6% |
| #. hot int loop (#M iterations: (s + i*#) % #) | native C : median # us/run min # us/run cv #% (K=# x #) # iters/s | 1 | 4226.04 | 4200.80 | -0.6% |
| #. hot int loop (#M iterations: (s + i*#) % #) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 135.9 | 140.0 | +3.0% |
| #. hot int loop (#M iterations: (s + i*#) % #) | C speedup : #x vs VM (medians) | 1 | 10.28 | 10.20 | -0.8% |
| #. hot float loop (#M iterations: recurrence + compare + acc | bytecode VM : median # us/run min # us/run cv #% (K=# x #) # iters/s | 1 | 54266.67 | 52966.82 | -2.4% |
| #. hot float loop (#M iterations: recurrence + compare + acc | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 241.0 | 132.5 | -45.0% |
| #. hot float loop (#M iterations: recurrence + compare + acc | native C : median # us/run min # us/run cv #% (K=# x #) # iters/s | 1 | 2105.23 | 2104.65 | -0.0% |
| #. hot float loop (#M iterations: recurrence + compare + acc | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 135.2 | 140.3 | +3.8% |
| #. hot float loop (#M iterations: recurrence + compare + acc | C speedup : #x vs VM (medians) | 1 | 25.78 | 25.17 | -2.4% |
| S#. List[int]: append, index read, index write, iterate, sli | n=# VM # ns/op native # ns/op (#x) | 2 | 28.8 | 28.0 | -2.8% |
| S#. List[int]: append, index read, index write, iterate, sli | n=# VM # ns/op native # ns/op (#x) | 2 | 29.0 | 28.4 | -2.1% |
| S#. List[int]: append, index read, index write, iterate, sli | n=# VM # ns/op native # ns/op (#x) | 2 | 29.4 | 28.0 | -4.8% |
| S#. List[int]: append, index read, index write, iterate, sli | n=# VM # ns/op native # ns/op (#x) | 2 | 29.3 | 28.4 | -3.1% |
| S#. Set[int]: add, lookup (`in`) | n=# VM # ns/op native # ns/op (#x) | 2 | 50.5 | 49.9 | -1.2% |
| S#. Set[int]: add, lookup (`in`) | n=# VM # ns/op native # ns/op (#x) | 2 | 51.9 | 52.5 | +1.2% |
| S#. Set[int]: add, lookup (`in`) | n=# VM # ns/op native # ns/op (#x) | 2 | 59.2 | 57.9 | -2.2% |
| S#. Dict[int, int]: set, get, `in` | n=# VM # ns/op native # ns/op (#x) | 2 | 31.5 | 31.7 | +0.6% |
| S#. Dict[int, int]: set, get, `in` | n=# VM # ns/op native # ns/op (#x) | 2 | 32.4 | 32.7 | +0.9% |
| S#. Dict[int, int]: set, get, `in` | n=# VM # ns/op native # ns/op (#x) | 2 | 36.4 | 38.2 | +4.9% |
| S#. Dict[str, int]: set, get, `in` (key built by str(i)) | n=# VM # ns/op native # ns/op (#x) | 2 | 86.4 | 93.1 | +7.8% |
| S#. Dict[str, int]: set, get, `in` (key built by str(i)) | n=# VM # ns/op native # ns/op (#x) | 2 | 87.3 | 93.3 | +6.9% |
| S#. Dict[str, int]: set, get, `in` (key built by str(i)) | n=# VM # ns/op native # ns/op (#x) | 2 | 91.4 | 97.3 | +6.5% |
| S#. str: concat in a loop, split, join | n=# VM # ns/op native # ns/op (#x) | 2 | 29.1 | 30.0 | +3.1% |
| S#. str: concat in a loop, split, join | n=# VM # ns/op native # ns/op (#x) | 2 | 27.7 | 28.7 | +3.6% |
| S#. str: concat in a loop, split, join | n=# VM # ns/op native # ns/op (#x) | 2 | 28.3 | 29.2 | +3.2% |
| #. JSON encode via to_json() + serialize (order, #x) | bytecode VM : median # us/run min # us/run cv #% (K=# x #) # encode/s | 1 | 22565.47 | 21913.30 | -2.9% |
| #. JSON encode via to_json() + serialize (order, #x) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 4950.4 | 5169.9 | +4.4% |
| #. JSON encode via to_json() + serialize (order, #x) | native C : median # us/run min # us/run cv #% (K=# x #) # encode/s | 1 | 3721.75 | 3835.20 | +3.0% |
| #. JSON encode via to_json() + serialize (order, #x) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 140.3 | 150.3 | +7.1% |
| #. JSON encode via to_json() + serialize (order, #x) | C speedup : #x vs VM (medians) | 1 | 6.06 | 5.71 | -5.8% |
| #. JSON encode via json.encode, the writer path (order, #x) | bytecode VM : median # us/run min # us/run cv #% (K=# x #) # encode/s | 1 | 9253.19 | 9110.01 | -1.5% |
| #. JSON encode via json.encode, the writer path (order, #x) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 4888.4 | 5216.6 | +6.7% |
| #. JSON encode via json.encode, the writer path (order, #x) | native C : median # us/run min # us/run cv #% (K=# x #) # encode/s | 1 | 2481.73 | 2303.00 | -7.2% |
| #. JSON encode via json.encode, the writer path (order, #x) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 135.4 | 146.9 | +8.5% |
| #. JSON encode via json.encode, the writer path (order, #x) | C speedup : #x vs VM (medians) | 1 | 3.73 | 3.96 | +6.2% |
| #. HTML build + render (#k-row table) | bytecode VM : median # us/run min # us/run cv #% (K=# x #) # rows/s | 1 | 102767.41 | 110755.90 | +7.8% |
| #. HTML build + render (#k-row table) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 4026.3 | 8666.6 | +115.2% |
| #. HTML build + render (#k-row table) | native C : median # us/run min # us/run cv #% (K=# x #) # rows/s | 1 | 25952.18 | 12232.62 | -52.9% |
| #. HTML build + render (#k-row table) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 138.6 | 149.1 | +7.6% |
| #. HTML build + render (#k-row table) | C speedup : #x vs VM (medians) | 1 | 3.96 | 9.05 | +128.5% |
| #. HTML # cards, builder chain | bytecode VM : median # us/run min # us/run cv #% (K=# x #) # cards/s | 1 | 44534.09 | 45481.27 | +2.1% |
| #. HTML # cards, builder chain | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 4053.4 | 4997.3 | +23.3% |
| #. HTML # cards, builder chain | native C : median # us/run min # us/run cv #% (K=# x #) # cards/s | 1 | 5346.45 | 4159.02 | -22.2% |
| #. HTML # cards, builder chain | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 139.5 | 145.0 | +3.9% |
| #. HTML # cards, builder chain | C speedup : #x vs VM (medians) | 1 | 8.33 | 10.94 | +31.3% |
| #. HTML # cards, @template | bytecode VM : median # us/run min # us/run cv #% (K=# x #) # cards/s | 1 | 47543.65 | 48239.02 | +1.5% |
| #. HTML # cards, @template | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 25453.2 | 27957.5 | +9.8% |
| #. HTML # cards, @template | native C : median # us/run min # us/run cv #% (K=# x #) # cards/s | 1 | 5266.83 | 4306.40 | -18.2% |
| #. HTML # cards, @template | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 142.0 | 144.8 | +2.0% |
| #. HTML # cards, @template | C speedup : #x vs VM (medians) | 1 | 9.03 | 11.20 | +24.0% |
| A#. integer hash (#-step LCG x repeat) (# kernels per run) | bytecode VM : median # us/kernel min # us/kernel cv #% (K=# x #) | 1 | 2.239 | 2.221 | -0.8% |
| A#. integer hash (#-step LCG x repeat) (# kernels per run) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 237.0 | 138.2 | -41.7% |
| A#. integer hash (#-step LCG x repeat) (# kernels per run) | native C : median # us/kernel min # us/kernel cv #% (K=# x #) | 3 | 0.1 | 0.2 | +100.0% |
| A#. integer hash (#-step LCG x repeat) (# kernels per run) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 134.0 | 138.4 | +3.3% |
| A#. integer hash (#-step LCG x repeat) (# kernels per run) | C speedup : #x vs VM (medians) | 1 | 9.13 | 9.06 | -0.8% |
| A#. recursion (fibonacci x repeat) (# kernels per run) | bytecode VM : median # us/kernel min # us/kernel cv #% (K=# x #) | 1 | 112.186 | 119.513 | +6.5% |
| A#. recursion (fibonacci x repeat) (# kernels per run) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 246.1 | 145.4 | -40.9% |
| A#. recursion (fibonacci x repeat) (# kernels per run) | native C : median # us/kernel min # us/kernel cv #% (K=# x #) | 1 | 2.569 | 2.689 | +4.7% |
| A#. recursion (fibonacci x repeat) (# kernels per run) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 135.6 | 140.0 | +3.2% |
| A#. recursion (fibonacci x repeat) (# kernels per run) | C speedup : #x vs VM (medians) | 1 | 43.68 | 44.44 | +1.7% |
| A#. float kernel (mandelbrot escape x repeat) (# kernels per | bytecode VM : median # us/kernel min # us/kernel cv #% (K=# x #) | 1 | 3.846 | 3.695 | -3.9% |
| A#. float kernel (mandelbrot escape x repeat) (# kernels per | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 265.8 | 163.7 | -38.4% |
| A#. float kernel (mandelbrot escape x repeat) (# kernels per | native C : median # us/kernel min # us/kernel cv #% (K=# x #) | 3 | 0.0 | 0.1 | n/a |
| A#. float kernel (mandelbrot escape x repeat) (# kernels per | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 135.1 | 140.1 | +3.7% |
| A#. float kernel (mandelbrot escape x repeat) (# kernels per | C speedup : #x vs VM (medians) | 1 | 32.39 | 31.03 | -4.2% |
| A#. list build+sum (#-element x repeat) (# kernels per run) | bytecode VM : median # us/kernel min # us/kernel cv #% (K=# x #) | 1 | 4.848 | 4.329 | -10.7% |
| A#. list build+sum (#-element x repeat) (# kernels per run) | (first check # us; best of #: check # us, bytecode compile # us) | 1 | 257.4 | 147.9 | -42.5% |
| A#. list build+sum (#-element x repeat) (# kernels per run) | native C : median # us/kernel min # us/kernel cv #% (K=# x #) | 1 | 0.056 | 0.057 | +1.8% |
| A#. list build+sum (#-element x repeat) (# kernels per run) | (process: start # us, exit # us; compile+link # ms, -O#, /usr/bin/cc) | 1 | 137.3 | 140.7 | +2.5% |
| A#. list build+sum (#-element x repeat) (# kernels per run) | C speedup : #x vs VM (medians) | 1 | 86.31 | 76.04 | -11.9% |

301 line(s) paired (58 unchanged and omitted; a row shows the FIRST number that differs on its line), 90 current line(s) with no baseline partner.

##### bench_multicore

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| yield n=# # tasks x # # s # Mops/s speedup #x | yield n=# # tasks x # # s # Mops/s speedup #x | 4 | 0.7318 | 0.7385 | +0.9% |
| yield n=# # tasks x # # s # Mops/s speedup #x | yield n=# # tasks x # # s # Mops/s speedup #x | 4 | 0.3689 | 0.3702 | +0.4% |
| yield n=# # tasks x # # s # Mops/s speedup #x | yield n=# # tasks x # # s # Mops/s speedup #x | 4 | 0.1870 | 0.1874 | +0.2% |
| yield n=# # tasks x # # s # Mops/s speedup #x | yield n=# # tasks x # # s # Mops/s speedup #x | 5 | 6.763 | 6.765 | +0.0% |
| yield n=# # tasks x # # s # Mops/s speedup #x | yield n=# # tasks x # # s # Mops/s speedup #x | 4 | 0.0492 | 0.0493 | +0.2% |
| spawn n=# # nodes # s # Mops/s speedup #x | spawn n=# # nodes # s # Mops/s speedup #x | 3 | 0.3969 | 0.3984 | +0.4% |
| spawn n=# # nodes # s # Mops/s speedup #x | spawn n=# # nodes # s # Mops/s speedup #x | 3 | 0.2290 | 0.2414 | +5.4% |
| spawn n=# # nodes # s # Mops/s speedup #x | spawn n=# # nodes # s # Mops/s speedup #x | 3 | 0.1413 | 0.1497 | +5.9% |
| spawn n=# # nodes # s # Mops/s speedup #x | spawn n=# # nodes # s # Mops/s speedup #x | 3 | 0.1034 | 0.1086 | +5.0% |
| spawn n=# # nodes # s # Mops/s speedup #x | spawn n=# # nodes # s # Mops/s speedup #x | 3 | 0.0749 | 0.0762 | +1.7% |
| pingpong n=# # pair x # rt # s # Mops/s speedup #x rt latenc | pingpong n=# # pair x # rt # s # Mops/s speedup #x rt latency # ns (local mailbox, no bus) | 5 | 10.863 | 10.842 | -0.2% |
| pingpong n=# # pair x # rt # s # Mops/s speedup #x rt latenc | pingpong n=# # pair x # rt # s # Mops/s speedup #x rt latency # ns (via bus) | 4 | 0.2351 | 0.3815 | +62.3% |
| pingpong n=# # pairs x # rt # s # Mops/s speedup #x rt laten | pingpong n=# # pairs x # rt # s # Mops/s speedup #x rt latency # ns (via bus) | 4 | 0.5397 | 0.6319 | +17.1% |
| pingpong n=# # pairs x # rt # s # Mops/s speedup #x rt laten | pingpong n=# # pairs x # rt # s # Mops/s speedup #x rt latency # ns (via bus) | 4 | 0.2588 | 0.4989 | +92.8% |
| pingpong n=# # pairs x # rt # s # Mops/s speedup #x rt laten | pingpong n=# # pairs x # rt # s # Mops/s speedup #x rt latency # ns (via bus) | 4 | 0.3474 | 0.6429 | +85.1% |
| imbalance n=# # tasks, steal on # s # Mops/s speedup #x | imbalance n=# # tasks, steal on # s # Mops/s speedup #x | 3 | 0.4186 | 0.4197 | +0.3% |
| imbalance n=# # tasks, steal on # s # Mops/s speedup #x stea | imbalance n=# # tasks, steal on # s # Mops/s speedup #x steal off # s (on/off #x) | 3 | 0.2175 | 0.2177 | +0.1% |
| imbalance n=# # tasks, steal on # s # Mops/s speedup #x stea | imbalance n=# # tasks, steal on # s # Mops/s speedup #x steal off # s (on/off #x) | 3 | 0.1125 | 0.1105 | -1.8% |
| imbalance n=# # tasks, steal on # s # Mops/s speedup #x stea | imbalance n=# # tasks, steal on # s # Mops/s speedup #x steal off # s (on/off #x) | 3 | 0.0652 | 0.0706 | +8.3% |
| imbalance n=# # tasks, steal on # s # Mops/s speedup #x stea | imbalance n=# # tasks, steal on # s # Mops/s speedup #x steal off # s (on/off #x) | 3 | 0.0659 | 0.0376 | -42.9% |
| yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x | yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x idled-out #/# | 4 | 0.7308 | 0.7344 | +0.5% |
| yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x | yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x idled-out #/# | 4 | 0.3673 | 0.3706 | +0.9% |
| yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x | yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x idled-out #/# | 4 | 0.1836 | 0.1855 | +1.0% |
| yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x | yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x idled-out #/# | 4 | 0.0938 | 0.0939 | +0.1% |
| yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x | yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x idled-out #/# | 4 | 0.0494 | 0.0490 | -0.8% |
| spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idl | spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idled-out #/# | 3 | 0.3890 | 0.3936 | +1.2% |
| spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idl | spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idled-out #/# | 3 | 0.2307 | 0.2321 | +0.6% |
| spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idl | spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idled-out #/# | 3 | 0.1470 | 0.1318 | -10.3% |
| spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idl | spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idled-out #/# | 3 | 0.1276 | 0.0926 | -27.4% |
| spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idl | spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idled-out #/# | 3 | 0.0748 | 0.0752 | +0.5% |
| pingpong/u n=# # pair x # rt # s # Mops/s speedup #x vs pair | pingpong/u n=# # pair x # rt # s # Mops/s speedup #x vs paired #x rt latency # ns (local mailbox, no bus) | 4 | 0.0085 | 0.0083 | -2.4% |
| pingpong/u n=# # pair x # rt # s # Mops/s speedup #x vs pair | pingpong/u n=# # pair x # rt # s # Mops/s speedup #x vs paired #x rt latency # ns (via bus) | 4 | 0.0857 | 0.0694 | -19.0% |
| pingpong/u n=# # pairs x # rt # s # Mops/s speedup #x vs pai | pingpong/u n=# # pairs x # rt # s # Mops/s speedup #x vs paired #x rt latency # ns (via bus) | 4 | 0.1493 | 0.0543 | -63.6% |
| pingpong/u n=# # pairs x # rt # s # Mops/s speedup #x vs pai | pingpong/u n=# # pairs x # rt # s # Mops/s speedup #x vs paired #x rt latency # ns (via bus) | 4 | 0.1218 | 0.0863 | -29.1% |
| pingpong/u n=# # pairs x # rt # s # Mops/s speedup #x vs pai | pingpong/u n=# # pairs x # rt # s # Mops/s speedup #x vs paired #x rt latency # ns (via bus) | 4 | 0.2172 | 0.2200 | +1.3% |
| imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs | imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs paired #x | 3 | 0.4175 | 0.4214 | +0.9% |
| imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs | imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs paired #x steal off # s (on/off #x) idled-out #/# | 3 | 0.2138 | 0.2149 | +0.5% |
| imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs | imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs paired #x steal off # s (on/off #x) idled-out #/# | 3 | 0.1197 | 0.1121 | -6.3% |
| imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs | imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs paired #x steal off # s (on/off #x) idled-out #/# | 3 | 0.0614 | 0.0655 | +6.7% |
| imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs | imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs paired #x steal off # s (on/off #x) idled-out #/# | 3 | 0.0697 | 0.0540 | -22.5% |

41 line(s) paired (1 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

##### bench_ptrie

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| insert : # ns/op # M/s (with GC) ~# live bytes/key | insert : # ns/op # M/s (with GC) ~# live bytes/key | 1 | 184.2 | 181.8 | -1.3% |
| find hit : # ns/find # M/s | find hit : # ns/find # M/s | 1 | 35.4 | 34.5 | -2.5% |
| find miss: # ns/find # M/s | find miss: # ns/find # M/s | 1 | 20.9 | 21.0 | +0.5% |
| walk : # ns/entry # M/s | walk : # ns/entry # M/s | 2 | 223.09 | 222.50 | -0.3% |
| replace : # ns/op # M/s (with GC; reclaim is # ns/op of that | replace : # ns/op # M/s (with GC; reclaim is # ns/op of that) | 1 | 193.7 | 190.0 | -1.9% |
| reclaim : # ns/call over # calls, steady pending ~# nodes | reclaim : # ns/call over # calls, steady pending ~# nodes | 1 | 10521.3 | 10532.2 | +0.1% |
| insert : # ns/op # M/s (compute only, no GC) | insert : # ns/op # M/s (compute only, no GC) | 1 | 315.4 | 322.7 | +2.3% |
| allocation traffic (malloc+free of #-byte node blocks): | # pairs/op : # ns/op | 2 | 14.0 | 13.6 | -2.9% |
| interpretation (is Phase # warranted?): | - reclamation is #% of write cost (freeing scattered nodes); | 1 | 21 | 22 | +4.8% |

18 line(s) paired (9 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

##### bench_ptrie_attempts

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| bench_ptrie_attempts: load# # at start | bench_ptrie_attempts: load# # at start | 2 | 1.05 | 2.09 | +99.0% |
| one attempt = `body` reads + one increment of a shared count | # # # # # # # # # | 9 | 7271802 | 7292138 | +0.3% |
| one attempt = `body` reads + one increment of a shared count | # # # # # # # # # | 4 | 31689 | 26977 | -14.9% |
| one attempt = `body` reads + one increment of a shared count | # # # # # # # # # | 4 | 76509 | 75952 | -0.7% |
| one attempt = `body` reads + one increment of a shared count | # # # # # # # # # | 4 | 156622 | 158044 | +0.9% |
| one attempt = `body` reads + one increment of a shared count | # # # # # # # # # | 9 | 824731 | 871460 | +5.7% |
| one attempt = `body` reads + one increment of a shared count | # # # # # # # # # | 4 | 7612 | 7945 | +4.4% |
| one attempt = `body` reads + one increment of a shared count | # # # # # # # # # | 4 | 15970 | 15952 | -0.1% |
| one attempt = `body` reads + one increment of a shared count | # # # # # # # # # | 4 | 31921 | 31830 | -0.3% |
| one attempt = `body` reads + one increment of a shared count | # # # # # # # # # | 9 | 9576 | 9282 | -3.1% |
| one attempt = `body` reads + one increment of a shared count | # # # # # # # # # | 4 | 198 | 197 | -0.5% |
| one attempt = `body` reads + one increment of a shared count | # # # # # # # # # | 5 | 103607 | 104385 | +0.8% |
| one attempt = `body` reads + one increment of a shared count | # # # # # # # # # | 4 | 777 | 799 | +2.8% |
| bench_ptrie_attempts: load# # at end | bench_ptrie_attempts: load# # at end | 2 | 1.05 | 2.09 | +99.0% |

15 line(s) paired (1 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

##### bench_ptrie_census

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # node B/key, # children/node | 4 | 423 | 285 | -32.6% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | sparse (#-# children) #% dense (missing <= #) #% leaf nodes #% | 3 | 27.9 | 67.0 | +140.1% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | children #:#% #:#% #-#:#% #-#:#% #-#:#% #-#:#% #-#:#% | 4 | 27.9 | 67.0 | +140.1% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | prefix len #:#% #:#% | 2 | 97.9 | 99.3 | +1.4% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | no prefix #%, all-zero prefix #% of nodes | 1 | 97.9 | 99.3 | +1.4% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | full #, missing-# #, missing-# # | 1 | 0 | 1 | n/a |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | (c) bitmap-free one-word header: # dense + # list nodes, saves #% | 1 | 0 | 1 | n/a |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | (a) L# expanded child: # parents fold # children, saves #% (largest parent # B) | 2 | 102 | 23 | -77.5% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | (a) L# inline pair: # parents fold # children, saves #% (largest parent # B) | 2 | 75 | 23 | -69.3% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | inline: # keys (#%) in # nodes | 3 | 340 | 284 | -16.5% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | node bytes: headers #% (# B/key), datamap #% (#), inline entries #% (#), child pointers #% (#), | 1 | 23.4 | 18.2 | -22.2% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | (o) node bytes as malloc chunks # B/key (+#%: a header-free region saves #% of them); separately, raw node bytes with #-byte child offsets ((d) padded per node) # B/key (-#% vs node B/key); with a #-byte header too # B/key (-#% vs node B/key, # of # nodes wide) | 1 | 32.70 | 27.52 | -15.8% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | (d) #-byte child words: # words, saves #% | 2 | 422 | 284 | -32.7% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | (e) variable-width child offsets: # nodes, saves #% (no width tag counted) | 1 | 127 | 24 | -81.1% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | width #B:#% #B:#% | 1 | 5 | 3 | -40.0% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | (f) inline key suffix: # entries in # nodes, saves #% (no width tag counted) | 2 | 340 | 284 | -16.5% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | key bytes #B:#% #B:#% | 1 | 5 | 6 | +20.0% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | (f) padded: suffixes padded to a word: saves #% | 1 | 5.3 | 1.8 | -66.0% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | (f) dynamic: per-node suffix width, padded: saves #% | 1 | 5.3 | 1.8 | -66.0% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | width #B:#% #B:#% #B:#% | 1 | 2 | 5 | +150.0% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | (kb) buckets of #..# keys: # buckets hold # keys (#%), net saves #% of node + bucket bytes (# B/key; lost #%) | 3 | 104 | 188 | +80.8% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | tag bytes #B:#% #B:#% | 2 | 98.2 | 3.7 | -96.2% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | (kb) buckets of #..# keys: # buckets hold # keys (#%), net saves #% of node + bucket bytes (# B/key; lost #%) | 3 | 295 | 259 | -12.2% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | tag bytes #B:#% | 1 | 6 | 7 | +16.7% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | (kb) buckets of #..# keys: # buckets hold # keys (#%), net saves #% of node + bucket bytes (# B/key; lost #%) | 3 | 287 | 261 | -9.1% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | tag bytes #B:#% | 1 | 6 | 7 | +16.7% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | (kb) buckets of #..# keys: # buckets hold # keys (#%), net saves #% of node + bucket bytes (# B/key; lost #%) | 3 | 109 | 261 | +139.4% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | tag bytes #B:#% | 1 | 6 | 7 | +16.7% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # node B/key, # children/node | 4 | 346020 | 168561 | -51.3% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | sparse (#-# children) #% dense (missing <= #) #% leaf nodes #% | 3 | 31.0 | 56.0 | +80.6% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | children #:#% #:#% #-#:#% #-#:#% #-#:#% #-#:#% #-#:#% | 4 | 31.0 | 56.0 | +80.6% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | no prefix #%, all-zero prefix #% of nodes | 1 | 99.8 | 99.2 | -0.6% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | full #, missing-# #, missing-# # | 1 | 20 | 1041 | +5105.0% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | (c) bitmap-free one-word header: # dense + # list nodes, saves #% | 1 | 52 | 1041 | +1901.9% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | (a) L# expanded child: # parents fold # children, saves #% (largest parent # B) | 2 | 52164 | 51861 | -0.6% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | (a) L# inline pair: # parents fold # children, saves #% (largest parent # B) | 2 | 45144 | 50471 | +11.8% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | inline: # keys (#%) in # nodes | 3 | 324706 | 167520 | -48.4% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | node bytes: headers #% (# B/key), datamap #% (#), inline entries #% (#), child pointers #% (#), | 1 | 20.6 | 12.6 | -38.8% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | (o) node bytes as malloc chunks # B/key (+#%: a header-free region saves #% of them); separately, raw node bytes with #-byte child offsets ((d) padded per node) # B/key (-#% vs node B/key); with a #-byte header too # B/key (-#% vs node B/key, # of # nodes wide) | 1 | 29.88 | 23.00 | -23.0% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | (d) #-byte child words: # words, saves #% | 2 | 346019 | 168560 | -51.3% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | (e) variable-width child offsets: # nodes, saves #% (no width tag counted) | 1 | 53200 | 53274 | +0.1% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | width #B:#% #B:#% #B:#% #B:#% | 4 | 2.2 | 0.1 | -95.5% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | (f) inline key suffix: # entries in # nodes, saves #% (no width tag counted) | 2 | 324706 | 167520 | -48.4% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | key bytes #B:#% #B:#% #B:#% #B:#% | 4 | 0.4 | 1.1 | +175.0% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | (f) padded: suffixes padded to a word: saves #% | 1 | 6.0 | 6.8 | +13.3% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | (f) dynamic: per-node suffix width, padded: saves #% | 1 | 6.4 | 6.8 | +6.2% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | width #B:#% #B:#% #B:#% #B:#% | 4 | 6.0 | 1.3 | -78.3% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | (kb) buckets of #..# keys: # buckets hold # keys (#%), net saves #% of node + bucket bytes (# B/key; lost #%) | 3 | 106400 | 94053 | -11.6% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | (kb) buckets of #..# keys: # buckets hold # keys (#%), net saves #% of node + bucket bytes (# B/key; lost #%) | 3 | 283321 | 101600 | -64.1% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | tag bytes #B:#% #B:#% | 2 | 1.4 | 5.9 | +321.4% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | (kb) buckets of #..# keys: # buckets hold # keys (#%), net saves #% of node + bucket bytes (# B/key; lost #%) | 3 | 291144 | 102990 | -64.6% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | tag bytes #B:#% #B:#% | 2 | 0.5 | 5.8 | +1060.0% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | (kb) buckets of #..# keys: # buckets hold # keys (#%), net saves #% of node + bucket bytes (# B/key; lost #%) | 3 | 246742 | 97223 | -60.6% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | tag bytes #B:#% #B:#% | 2 | 0.1 | 3.3 | +3200.0% |
| == str keys, shared Dict path (N=#): # tries, # keys, # node | == str keys, shared Dict path (N=#): # tries, # keys, # nodes, # node B/key, # children/node | 4 | 168497 | 168939 | +0.3% |
| == str keys, shared Dict path (N=#): # tries, # keys, # node | sparse (#-# children) #% dense (missing <= #) #% leaf nodes #% | 3 | 56.0 | 55.9 | -0.2% |
| == str keys, shared Dict path (N=#): # tries, # keys, # node | children #:#% #:#% #-#:#% #-#:#% #-#:#% #-#:#% #-#:#% | 4 | 56.0 | 55.9 | -0.2% |
| == str keys, shared Dict path (N=#): # tries, # keys, # node | (c) bitmap-free one-word header: # dense + # list nodes, saves #% | 2 | 94307 | 94487 | +0.2% |
| == str keys, shared Dict path (N=#): # tries, # keys, # node | (a) L# expanded child: # parents fold # children, saves #% (largest parent # B) | 2 | 51867 | 51944 | +0.1% |
| == str keys, shared Dict path (N=#): # tries, # keys, # node | (a) L# inline pair: # parents fold # children, saves #% (largest parent # B) | 2 | 50402 | 50455 | +0.1% |
| == str keys, shared Dict path (N=#): # tries, # keys, # node | inline: # keys (#%) in # nodes | 3 | 167456 | 167898 | +0.3% |
| == str keys, shared Dict path (N=#): # tries, # keys, # node | (o) node bytes as malloc chunks # B/key (+#%: a header-free region saves #% of them); separately, raw node bytes with #-byte child offsets ((d) padded per node) # B/key (-#% vs node B/key); with a #-byte header too # B/key (-#% vs node B/key, # of # nodes wide) | 1 | 22.99 | 23.01 | +0.1% |
| == str keys, shared Dict path (N=#): # tries, # keys, # node | (d) #-byte child words: # words, saves #% | 2 | 168496 | 168938 | +0.3% |
| == str keys, shared Dict path (N=#): # tries, # keys, # node | (e) variable-width child offsets: # nodes, saves #% (no width tag counted) | 1 | 53266 | 53336 | +0.1% |
| == str keys, shared Dict path (N=#): # tries, # keys, # node | width #B:#% #B:#% #B:#% #B:#% | 6 | 28.1 | 32.7 | +16.4% |
| == str keys, shared Dict path (N=#): # tries, # keys, # node | (f) inline key suffix: # entries in # nodes, saves #% (no width tag counted) | 2 | 167456 | 167898 | +0.3% |
| == str keys, shared Dict path (N=#): # tries, # keys, # node | key bytes #B:#% #B:#% #B:#% #B:#% | 6 | 59.8 | 59.9 | +0.2% |
| == str keys, shared Dict path (N=#): # tries, # keys, # node | width #B:#% #B:#% #B:#% #B:#% | 8 | 39.1 | 39.0 | -0.3% |
| == str keys, shared Dict path (N=#): # tries, # keys, # node | (kb) buckets of #..# keys: # buckets hold # keys (#%), net saves #% of node + bucket bytes (# B/key; lost #%) | 3 | 93975 | 94121 | +0.2% |
| == str keys, shared Dict path (N=#): # tries, # keys, # node | tag bytes #B:#% #B:#% #B:#% | 6 | 93.3 | 93.4 | +0.1% |
| == str keys, shared Dict path (N=#): # tries, # keys, # node | (kb) buckets of #..# keys: # buckets hold # keys (#%), net saves #% of node + bucket bytes (# B/key; lost #%) | 3 | 101580 | 101966 | +0.4% |
| == str keys, shared Dict path (N=#): # tries, # keys, # node | tag bytes #B:#% #B:#% | 2 | 5.9 | 5.8 | -1.7% |
| == str keys, shared Dict path (N=#): # tries, # keys, # node | (kb) buckets of #..# keys: # buckets hold # keys (#%), net saves #% of node + bucket bytes (# B/key; lost #%) | 3 | 102891 | 103318 | +0.4% |
| == str keys, shared Dict path (N=#): # tries, # keys, # node | tag bytes #B:#% #B:#% | 2 | 5.8 | 5.6 | -3.4% |
| == str keys, shared Dict path (N=#): # tries, # keys, # node | (kb) buckets of #..# keys: # buckets hold # keys (#%), net saves #% of node + bucket bytes (# B/key; lost #%) | 3 | 97122 | 97272 | +0.2% |
| == str keys, shared Dict path (N=#): # tries, # keys, # node | tag bytes #B:#% #B:#% | 2 | 3.3 | 3.2 | -3.0% |
| == json dom (N=#): # tries, # keys, # nodes, # node B/key, # | == json dom (N=#): # tries, # keys, # nodes, # node B/key, # children/node | 4 | 375994 | 313494 | -16.6% |
| == json dom (N=#): # tries, # keys, # nodes, # node B/key, # | sparse (#-# children) #% dense (missing <= #) #% leaf nodes #% | 3 | 38.7 | 46.4 | +19.9% |
| == json dom (N=#): # tries, # keys, # nodes, # node B/key, # | children #:#% #:#% #-#:#% #-#:#% #-#:#% #-#:#% #-#:#% | 2 | 2.7 | 3.3 | +22.2% |
| == json dom (N=#): # tries, # keys, # nodes, # node B/key, # | no prefix #%, all-zero prefix #% of nodes | 1 | 66.8 | 80.1 | +19.9% |
| == json dom (N=#): # tries, # keys, # nodes, # node B/key, # | (c) bitmap-free one-word header: # dense + # list nodes, saves #% | 3 | 4.1 | 4.4 | +7.3% |
| == json dom (N=#): # tries, # keys, # nodes, # node B/key, # | (a) L# expanded child: # parents fold # children, saves #% (largest parent # B) | 3 | 125000 | 62500 | -50.0% |
| == json dom (N=#): # tries, # keys, # nodes, # node B/key, # | (a) L# inline pair: # parents fold # children, saves #% (largest parent # B) | 4 | 6.1 | 6.6 | +8.2% |
| == json dom (N=#): # tries, # keys, # nodes, # node B/key, # | inline: # keys (#%) in # nodes | 3 | 312500 | 250000 | -20.0% |
| == json dom (N=#): # tries, # keys, # nodes, # node B/key, # | node bytes: headers #% (# B/key), datamap #% (#), inline entries #% (#), child pointers #% (#), | 1 | 24.3 | 22.0 | -9.5% |
| == json dom (N=#): # tries, # keys, # nodes, # node B/key, # | deepest entries #% (#), bucket masks #% (#); buckets (outside node B/key) # B | 1 | 9.1 | 9.9 | +8.8% |
| == json dom (N=#): # tries, # keys, # nodes, # node B/key, # | (o) node bytes as malloc chunks # B/key (+#%: a header-free region saves #% of them); separately, raw node bytes with #-byte child offsets ((d) padded per node) # B/key (-#% vs node B/key); with a #-byte header too # B/key (-#% vs node B/key, # of # nodes wide) | 1 | 25.63 | 23.80 | -7.1% |
| == json dom (N=#): # tries, # keys, # nodes, # node B/key, # | (d) #-byte child words: # words, saves #% | 2 | 125993 | 63493 | -49.6% |
| == json dom (N=#): # tries, # keys, # nodes, # node B/key, # | (e) variable-width child offsets: # nodes, saves #% (no width tag counted) | 2 | 2.2 | 1.2 | -45.5% |
| == json dom (N=#): # tries, # keys, # nodes, # node B/key, # | (f) inline key suffix: # entries in # nodes, saves #% (no width tag counted) | 2 | 312500 | 250000 | -20.0% |
| == json dom (N=#): # tries, # keys, # nodes, # node B/key, # | key bytes #B:#% #B:#% | 2 | 60.0 | 25.0 | -58.3% |
| == json dom (N=#): # tries, # keys, # nodes, # node B/key, # | width #B:#% #B:#% | 2 | 60.0 | 25.0 | -58.3% |
| == json dom (N=#): # tries, # keys, # nodes, # node B/key, # | (kb) buckets of #..# keys: # buckets hold # keys (#%), net saves #% of node + bucket bytes (# B/key; lost #%) | 6 | 7.7 | 8.4 | +9.1% |
| == json dom (N=#): # tries, # keys, # nodes, # node B/key, # | (kb) buckets of #..# keys: # buckets hold # keys (#%), net saves #% of node + bucket bytes (# B/key; lost #%) | 3 | 281333 | 218833 | -22.2% |
| == json dom (N=#): # tries, # keys, # nodes, # node B/key, # | (kb) buckets of #..# keys: # buckets hold # keys (#%), net saves #% of node + bucket bytes (# B/key; lost #%) | 6 | 23.2 | 16.5 | -28.9% |
| == json dom (N=#): # tries, # keys, # nodes, # node B/key, # | (kb) buckets of #..# keys: # buckets hold # keys (#%), net saves #% of node + bucket bytes (# B/key; lost #%) | 6 | 23.2 | 16.5 | -28.9% |
| == int lists (N=#): # tries, # keys, # nodes, # node B/key,  | width #B:#% #B:#% | 2 | 0.7 | 0.3 | -57.1% |
| == small sets (N=#): # tries, # keys, # nodes, # node B/key, | (e) variable-width child offsets: # nodes, saves #% (no width tag counted) | 2 | 4.4 | 4.5 | +2.3% |
| == small sets (N=#): # tries, # keys, # nodes, # node B/key, | width #B:#% #B:#% #B:#% | 2 | 0.0 | 0.4 | n/a |
| == keyed ints (N=#): # tries, # keys, # nodes, # node B/key, | width #B:#% #B:#% #B:#% #B:#% | 6 | 6.4 | 5.6 | -12.5% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # node B/key, # children/node | 4 | 277 | 268 | -3.2% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | sparse (#-# children) #% dense (missing <= #) #% leaf nodes #% | 3 | 68.2 | 63.8 | -6.5% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | children #:#% #:#% #-#:#% #-#:#% #-#:#% #-#:#% #-#:#% | 4 | 68.2 | 63.8 | -6.5% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | no prefix #%, all-zero prefix #% of nodes | 1 | 100.0 | 99.6 | -0.4% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | (c) bitmap-free one-word header: # dense + # list nodes, saves #% | 2 | 189 | 171 | -9.5% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | (a) L# expanded child: # parents fold # children, saves #% (largest parent # B) | 3 | 255 | 244 | -4.3% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | (a) L# inline pair: # parents fold # children, saves #% (largest parent # B) | 3 | 188 | 171 | -9.0% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | inline: # keys (#%) in # nodes | 3 | 276 | 267 | -3.3% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | node bytes: headers #% (# B/key), datamap #% (#), inline entries #% (#), child pointers #% (#), | 1 | 17.8 | 17.5 | -1.7% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | (o) node bytes as malloc chunks # B/key (+#%: a header-free region saves #% of them); separately, raw node bytes with #-byte child offsets ((d) padded per node) # B/key (-#% vs node B/key); with a #-byte header too # B/key (-#% vs node B/key, # of # nodes wide) | 1 | 27.14 | 26.78 | -1.3% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | (d) #-byte child words: # words, saves #% | 2 | 276 | 267 | -3.3% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | (e) variable-width child offsets: # nodes, saves #% (no width tag counted) | 2 | 4.4 | 4.3 | -2.3% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | (f) inline key suffix: n/a for # keyed nodes (the stored word is the key; its path, the hash, is not stored) | 1 | 277 | 268 | -3.2% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | (kb) buckets of #..# keys: # buckets hold # keys (#%), net saves #% of node + bucket bytes (# B/key; lost #%) | 3 | 188 | 171 | -9.0% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | (kb) buckets of #..# keys: # buckets hold # keys (#%), net saves #% of node + bucket bytes (# B/key; lost #%) | 3 | 255 | 245 | -3.9% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | tag bytes #B:#% #B:#% | 2 | 99.2 | 99.6 | +0.4% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | (kb) buckets of #..# keys: # buckets hold # keys (#%), net saves #% of node + bucket bytes (# B/key; lost #%) | 3 | 258 | 249 | -3.5% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | (kb) buckets of #..# keys: # buckets hold # keys (#%), net saves #% of node + bucket bytes (# B/key; lost #%) | 3 | 258 | 249 | -3.5% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # node B/key, # children/node | 4 | 168497 | 168939 | +0.3% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | sparse (#-# children) #% dense (missing <= #) #% leaf nodes #% | 3 | 56.0 | 55.9 | -0.2% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | children #:#% #:#% #-#:#% #-#:#% #-#:#% #-#:#% #-#:#% | 4 | 56.0 | 55.9 | -0.2% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | (c) bitmap-free one-word header: # dense + # list nodes, saves #% | 2 | 94307 | 94487 | +0.2% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | (a) L# expanded child: # parents fold # children, saves #% (largest parent # B) | 2 | 51867 | 51944 | +0.1% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | (a) L# inline pair: # parents fold # children, saves #% (largest parent # B) | 2 | 50402 | 50455 | +0.1% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | inline: # keys (#%) in # nodes | 3 | 167456 | 167898 | +0.3% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | (o) node bytes as malloc chunks # B/key (+#%: a header-free region saves #% of them); separately, raw node bytes with #-byte child offsets ((d) padded per node) # B/key (-#% vs node B/key); with a #-byte header too # B/key (-#% vs node B/key, # of # nodes wide) | 1 | 22.99 | 23.01 | +0.1% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | (d) #-byte child words: # words, saves #% | 2 | 168496 | 168938 | +0.3% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | (e) variable-width child offsets: # nodes, saves #% (no width tag counted) | 1 | 53266 | 53336 | +0.1% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | width #B:#% #B:#% #B:#% #B:#% | 6 | 23.0 | 25.2 | +9.6% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | (f) inline key suffix: n/a for # keyed nodes (the stored word is the key; its path, the hash, is not stored) | 1 | 168497 | 168939 | +0.3% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | (kb) buckets of #..# keys: # buckets hold # keys (#%), net saves #% of node + bucket bytes (# B/key; lost #%) | 3 | 93975 | 94121 | +0.2% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | (kb) buckets of #..# keys: # buckets hold # keys (#%), net saves #% of node + bucket bytes (# B/key; lost #%) | 3 | 101580 | 101966 | +0.4% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | tag bytes #B:#% #B:#% #B:#% | 2 | 99.6 | 99.5 | -0.1% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | (kb) buckets of #..# keys: # buckets hold # keys (#%), net saves #% of node + bucket bytes (# B/key; lost #%) | 3 | 102891 | 103318 | +0.4% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | tag bytes #B:#% #B:#% #B:#% | 2 | 99.5 | 99.3 | -0.2% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | (kb) buckets of #..# keys: # buckets hold # keys (#%), net saves #% of node + bucket bytes (# B/key; lost #%) | 3 | 97122 | 97272 | +0.2% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | tag bytes #B:#% #B:#% #B:#% | 2 | 99.3 | 88.0 | -11.4% |
| == keyed points, shared Dict (N=#): # tries, # keys, # nodes | == keyed points, shared Dict (N=#): # tries, # keys, # nodes, # node B/key, # children/node | 4 | 168872 | 168859 | -0.0% |
| == keyed points, shared Dict (N=#): # tries, # keys, # nodes | (c) bitmap-free one-word header: # dense + # list nodes, saves #% | 2 | 94680 | 94679 | -0.0% |
| == keyed points, shared Dict (N=#): # tries, # keys, # nodes | (a) L# expanded child: # parents fold # children, saves #% (largest parent # B) | 2 | 51961 | 51920 | -0.1% |
| == keyed points, shared Dict (N=#): # tries, # keys, # nodes | (a) L# inline pair: # parents fold # children, saves #% (largest parent # B) | 2 | 50584 | 50470 | -0.2% |
| == keyed points, shared Dict (N=#): # tries, # keys, # nodes | inline: # keys (#%) in # nodes | 3 | 167831 | 167818 | -0.0% |
| == keyed points, shared Dict (N=#): # tries, # keys, # nodes | (o) node bytes as malloc chunks # B/key (+#%: a header-free region saves #% of them); separately, raw node bytes with #-byte child offsets ((d) padded per node) # B/key (-#% vs node B/key); with a #-byte header too # B/key (-#% vs node B/key, # of # nodes wide) | 11 | 168872 | 168859 | -0.0% |
| == keyed points, shared Dict (N=#): # tries, # keys, # nodes | (d) #-byte child words: # words, saves #% | 2 | 168871 | 168858 | -0.0% |
| == keyed points, shared Dict (N=#): # tries, # keys, # nodes | (e) variable-width child offsets: # nodes, saves #% (no width tag counted) | 1 | 53422 | 53341 | -0.2% |
| == keyed points, shared Dict (N=#): # tries, # keys, # nodes | width #B:#% #B:#% #B:#% #B:#% | 6 | 23.7 | 26.1 | +10.1% |
| == keyed points, shared Dict (N=#): # tries, # keys, # nodes | (f) inline key suffix: n/a for # keyed nodes (the stored word is the key; its path, the hash, is not stored) | 1 | 168872 | 168859 | -0.0% |
| == keyed points, shared Dict (N=#): # tries, # keys, # nodes | (kb) buckets of #..# keys: # buckets hold # keys (#%), net saves #% of node + bucket bytes (# B/key; lost #%) | 3 | 94320 | 94341 | +0.0% |
| == keyed points, shared Dict (N=#): # tries, # keys, # nodes | tag bytes #B:#% #B:#% #B:#% | 2 | 88.2 | 99.6 | +12.9% |
| == keyed points, shared Dict (N=#): # tries, # keys, # nodes | (kb) buckets of #..# keys: # buckets hold # keys (#%), net saves #% of node + bucket bytes (# B/key; lost #%) | 3 | 101914 | 101923 | +0.0% |
| == keyed points, shared Dict (N=#): # tries, # keys, # nodes | (kb) buckets of #..# keys: # buckets hold # keys (#%), net saves #% of node + bucket bytes (# B/key; lost #%) | 3 | 103321 | 103337 | +0.0% |
| == keyed points, shared Dict (N=#): # tries, # keys, # nodes | (kb) buckets of #..# keys: # buckets hold # keys (#%), net saves #% of node + bucket bytes (# B/key; lost #%) | 3 | 97467 | 97286 | -0.2% |

380 line(s) paired (228 unchanged and omitted; a row shows the FIRST number that differs on its line), 9 current line(s) with no baseline partner.

##### bench_ptrie_shapes

(no baseline raw output in 0.1.4)

##### bench_ptrie_writers

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| writers S=# N=# M=# own build # Mops/s # ms | writers S=# N=# M=# own build # Mops/s # ms | 4 | 10.539 | 9.695 | -8.0% |
| writers S=# N=# M=# own replace # Mops/s # ms | writers S=# N=# M=# own replace # Mops/s # ms | 4 | 11.295 | 10.473 | -7.3% |
| writers S=# N=# M=# own destroy # Mops/s # ms | writers S=# N=# M=# own destroy # Mops/s # ms | 4 | 1051.799 | 915.112 | -13.0% |
| writers peak RSS # KB, after # KB | writers peak RSS # KB, after # KB | 1 | 15984 | 16964 | +6.1% |

4 line(s) paired (0 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

##### bench_regex

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| literal-run, group # only # # | literal-run, group # only # # | 2 | 9.89 | 11.08 | +12.0% |
| alternation*, group # only # # | alternation*, group # only # # | 2 | 8.45 | 9.46 | +12.0% |
| class+digits, group # only # # | class+digits, group # only # # | 2 | 10.65 | 11.89 | +11.6% |
| non-quantified groups # # | non-quantified groups # # | 1 | 26.59 | 27.72 | +4.2% |
| quantified group (ab)+ # # | quantified group (ab)+ # # | 1 | 11.83 | 13.38 | +13.1% |
| quantified group (\d+)(,\d+)* # # | quantified group (\d+)(,\d+)* # # | 1 | 16.59 | 19.27 | +16.2% |
| nested quantified ((a\|b)c)* # # | nested quantified ((a\|b)c)* # # | 1 | 16.53 | 17.50 | +5.9% |
| scanner (# rules) # # | scanner (# rules) # # | 2 | 12.05 | 13.60 | +12.9% |

9 line(s) paired (1 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

##### bench_served_dict

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| served_dict round# shared S=# read=#% uniform ops/s # p# # p | served_dict round# shared S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 15200594 | 15025584 | -1.2% |
| served_dict round# shared S=# read=#% uniform ops/s # p# # p | served_dict round# shared S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 15220374 | 15027689 | -1.3% |
| served_dict round# shared S=# read=#% uniform ops/s # p# # p | served_dict round# shared S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 15210342 | 15022174 | -1.2% |
| served_dict summary shared S=# read=#% uniform ops/s median  | served_dict summary shared S=# read=#% uniform ops/s median # min # max # p# median # ns rounds # | 3 | 15210342 | 15025584 | -1.2% |
| served_dict round# served S=# read=#% uniform ops/s # p# # p | served_dict round# served S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 2571740 | 2608513 | +1.4% |
| served_dict round# served S=# read=#% uniform ops/s # p# # p | served_dict round# served S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 2589171 | 2603834 | +0.6% |
| served_dict round# served S=# read=#% uniform ops/s # p# # p | served_dict round# served S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 2606366 | 2604380 | -0.1% |
| served_dict summary served S=# read=#% uniform ops/s median  | served_dict summary served S=# read=#% uniform ops/s median # min # max # p# median # ns rounds # | 3 | 2589171 | 2604380 | +0.6% |
| served_dict round# shared S=# read=#% uniform ops/s # p# # p | served_dict round# shared S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 5075504 | 5048515 | -0.5% |
| served_dict round# shared S=# read=#% uniform ops/s # p# # p | served_dict round# shared S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 5077764 | 5061325 | -0.3% |
| served_dict round# shared S=# read=#% uniform ops/s # p# # p | served_dict round# shared S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 5077533 | 5004723 | -1.4% |
| served_dict summary shared S=# read=#% uniform ops/s median  | served_dict summary shared S=# read=#% uniform ops/s median # min # max # p# median # ns rounds # | 3 | 5077533 | 5048515 | -0.6% |
| served_dict round# served S=# read=#% uniform ops/s # p# # p | served_dict round# served S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 2443170 | 2607735 | +6.7% |
| served_dict round# served S=# read=#% uniform ops/s # p# # p | served_dict round# served S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 2474010 | 2448724 | -1.0% |
| served_dict round# served S=# read=#% uniform ops/s # p# # p | served_dict round# served S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 2456270 | 2473776 | +0.7% |
| served_dict summary served S=# read=#% uniform ops/s median  | served_dict summary served S=# read=#% uniform ops/s median # min # max # p# median # ns rounds # | 3 | 2456270 | 2473776 | +0.7% |
| served_dict round# shared S=# read=#% uniform ops/s # p# # p | served_dict round# shared S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 23330166 | 23233856 | -0.4% |
| served_dict round# shared S=# read=#% uniform ops/s # p# # p | served_dict round# shared S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 23302670 | 23266849 | -0.2% |
| served_dict round# shared S=# read=#% uniform ops/s # p# # p | served_dict round# shared S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 23281930 | 23126562 | -0.7% |
| served_dict summary shared S=# read=#% uniform ops/s median  | served_dict summary shared S=# read=#% uniform ops/s median # min # max # p# median # ns rounds # | 3 | 23302670 | 23233856 | -0.3% |
| served_dict round# served S=# read=#% uniform ops/s # p# # p | served_dict round# served S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 1605411 | 1616480 | +0.7% |
| served_dict round# served S=# read=#% uniform ops/s # p# # p | served_dict round# served S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 1640176 | 1741377 | +6.2% |
| served_dict round# served S=# read=#% uniform ops/s # p# # p | served_dict round# served S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 1650427 | 1847511 | +11.9% |
| served_dict summary served S=# read=#% uniform ops/s median  | served_dict summary served S=# read=#% uniform ops/s median # min # max # p# median # ns rounds # | 3 | 1640176 | 1741377 | +6.2% |
| served_dict round# shared S=# read=#% uniform ops/s # p# # p | served_dict round# shared S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 5508826 | 5547202 | +0.7% |
| served_dict round# shared S=# read=#% uniform ops/s # p# # p | served_dict round# shared S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 5486015 | 5511643 | +0.5% |
| served_dict round# shared S=# read=#% uniform ops/s # p# # p | served_dict round# shared S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 5507547 | 5514440 | +0.1% |
| served_dict summary shared S=# read=#% uniform ops/s median  | served_dict summary shared S=# read=#% uniform ops/s median # min # max # p# median # ns rounds # | 3 | 5507547 | 5514440 | +0.1% |
| served_dict round# served S=# read=#% uniform ops/s # p# # p | served_dict round# served S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 1778153 | 1657240 | -6.8% |
| served_dict round# served S=# read=#% uniform ops/s # p# # p | served_dict round# served S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 1595498 | 1599408 | +0.2% |
| served_dict round# served S=# read=#% uniform ops/s # p# # p | served_dict round# served S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 1599621 | 2448626 | +53.1% |
| served_dict summary served S=# read=#% uniform ops/s median  | served_dict summary served S=# read=#% uniform ops/s median # min # max # p# median # ns rounds # | 3 | 1599621 | 1657240 | +3.6% |
| served_dict round# shared S=# read=#% uniform ops/s # p# # p | served_dict round# shared S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 22705568 | 22518016 | -0.8% |
| served_dict round# shared S=# read=#% uniform ops/s # p# # p | served_dict round# shared S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 22314830 | 22145363 | -0.8% |
| served_dict round# shared S=# read=#% uniform ops/s # p# # p | served_dict round# shared S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 22245376 | 22037747 | -0.9% |
| served_dict summary shared S=# read=#% uniform ops/s median  | served_dict summary shared S=# read=#% uniform ops/s median # min # max # p# median # ns rounds # | 3 | 22314830 | 22145363 | -0.8% |
| served_dict round# served S=# read=#% uniform ops/s # p# # p | served_dict round# served S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 1676270 | 1585093 | -5.4% |
| served_dict round# served S=# read=#% uniform ops/s # p# # p | served_dict round# served S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 1778812 | 1565879 | -12.0% |
| served_dict round# served S=# read=#% uniform ops/s # p# # p | served_dict round# served S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 1747646 | 1602330 | -8.3% |
| served_dict summary served S=# read=#% uniform ops/s median  | served_dict summary served S=# read=#% uniform ops/s median # min # max # p# median # ns rounds # | 3 | 1747646 | 1585093 | -9.3% |
| served_dict round# shared S=# read=#% uniform ops/s # p# # p | served_dict round# shared S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 3150163 | 3286600 | +4.3% |
| served_dict round# shared S=# read=#% uniform ops/s # p# # p | served_dict round# shared S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 3071320 | 3187367 | +3.8% |
| served_dict round# shared S=# read=#% uniform ops/s # p# # p | served_dict round# shared S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 3191118 | 3191429 | +0.0% |
| served_dict summary shared S=# read=#% uniform ops/s median  | served_dict summary shared S=# read=#% uniform ops/s median # min # max # p# median # ns rounds # | 3 | 3150163 | 3191429 | +1.3% |
| served_dict round# served S=# read=#% uniform ops/s # p# # p | served_dict round# served S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 1746086 | 1548271 | -11.3% |
| served_dict round# served S=# read=#% uniform ops/s # p# # p | served_dict round# served S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 1727886 | 1551843 | -10.2% |
| served_dict round# served S=# read=#% uniform ops/s # p# # p | served_dict round# served S=# read=#% uniform ops/s # p# # p# # p# # ns scheduler ops/s min # max # | 4 | 1747039 | 1579118 | -9.6% |
| served_dict summary served S=# read=#% uniform ops/s median  | served_dict summary served S=# read=#% uniform ops/s median # min # max # p# median # ns rounds # | 3 | 1746086 | 1551843 | -11.1% |

49 line(s) paired (1 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

##### bench_shared_coll

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| \| Timestamp (UTC) \| #-#-#T#:#:#Z \| | \| Timestamp (UTC) \| #-#-#T#:#:#Z \| | 3 | 02 | 19 | +850.0% |
| \| Timestamp (local) \| #-#-# #:#:# +# \| | \| Timestamp (local) \| #-#-# #:#:# +# \| | 3 | 02 | 19 | +850.0% |
| \| Velo version \| #.# \| | \| Velo version \| #.# \| | 2 | 4 | 5 | +25.0% |
| \| OS \| Ubuntu #.# LTS (kernel #.#-#-generic) \| | \| OS \| Ubuntu #.# LTS (kernel #.#-#-generic) \| | 5 | 38 | 48 | +26.3% |
| \| libc \| ldd (Ubuntu GLIBC #-#ubuntu#) # (dynamic) \| | \| libc \| ldd (Ubuntu GLIBC #-#ubuntu#) # (dynamic) \| | 3 | 2.7 | 2.8 | +3.7% |
| \| Load average (#/#/#m) \| # # # \| | \| Load average (#/#/#m) \| # # # \| | 4 | 3.54 | 6.97 | +96.9% |
| Profile `report`, build `build-rel`. #-minute load at run st | Profile `report`, build `build-rel`. #-minute load at run start: min #, max #; at the end #. A row measured above load # is not an idle-box number. | 2 | 1.72 | 2.37 | +37.8% |
| \| # \| Dict floor \| # \| \| \| \| \| \| \| | \| # \| Dict floor \| # \| \| \| \| \| \| \| | 2 | 54.27 | 54.39 | +0.2% |
| \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | 2 | 43.29 | 41.99 | -3.0% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 43.50 | 42.06 | -3.3% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 137.39 | 185.80 | +35.2% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 147.03 | 152.57 | +3.8% |
| \| # \| Dict floor \| # \| \| \| \| \| \| \| | \| # \| Dict floor \| # \| \| \| \| \| \| \| | 2 | 49.62 | 48.50 | -2.3% |
| \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | 2 | 28.63 | 30.27 | +5.7% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 30.68 | 30.12 | -1.8% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 36.74 | 40.60 | +10.5% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 31.27 | 29.48 | -5.7% |
| \| # \| Dict floor \| # \| \| \| \| \| \| \| | \| # \| Dict floor \| # \| \| \| \| \| \| \| | 2 | 38.25 | 36.30 | -5.1% |
| \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | 2 | 13.46 | 13.11 | -2.6% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 13.39 | 13.21 | -1.3% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 7.74 | 6.32 | -18.3% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 8.24 | 7.79 | -5.5% |
| \| # \| Dict floor \| # \| \| \| \| \| \| \| | \| # \| Dict floor \| # \| \| \| \| \| \| \| | 2 | 79.19 | 82.35 | +4.0% |
| \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | 2 | 68.14 | 65.29 | -4.2% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 68.16 | 66.82 | -2.0% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 190.57 | 183.93 | -3.5% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 161.85 | 157.00 | -3.0% |
| \| # \| Dict floor \| # \| \| \| \| \| \| \| | \| # \| Dict floor \| # \| \| \| \| \| \| \| | 2 | 70.35 | 71.64 | +1.8% |
| \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | 2 | 44.68 | 43.75 | -2.1% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 45.32 | 44.48 | -1.9% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 37.70 | 38.61 | +2.4% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 22.29 | 22.19 | -0.4% |
| \| # \| Dict floor \| # \| \| \| \| \| \| \| | \| # \| Dict floor \| # \| \| \| \| \| \| \| | 2 | 41.45 | 47.23 | +13.9% |
| \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | 2 | 17.98 | 17.61 | -2.1% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 17.69 | 17.61 | -0.5% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 8.03 | 7.87 | -2.0% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 5.13 | 4.62 | -9.9% |
| \| # \| Dict floor \| # \| \| \| \| \| \| \| | \| # \| Dict floor \| # \| \| \| \| \| \| \| | 2 | 78.40 | 66.73 | -14.9% |
| \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | 2 | 67.52 | 66.26 | -1.9% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 68.22 | 66.89 | -1.9% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 195.95 | 199.41 | +1.8% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 163.97 | 161.36 | -1.6% |
| \| # \| Dict floor \| # \| \| \| \| \| \| \| | \| # \| Dict floor \| # \| \| \| \| \| \| \| | 2 | 68.67 | 78.93 | +14.9% |
| \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | 2 | 50.81 | 49.13 | -3.3% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 50.77 | 49.27 | -3.0% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 32.02 | 25.81 | -19.4% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 29.34 | 30.75 | +4.8% |
| \| # \| Dict floor \| # \| \| \| \| \| \| \| | \| # \| Dict floor \| # \| \| \| \| \| \| \| | 2 | 80.30 | 71.02 | -11.6% |
| \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | 2 | 23.31 | 21.95 | -5.8% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 23.57 | 22.94 | -2.7% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 6.43 | 6.73 | +4.7% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 7.42 | 7.23 | -2.6% |
| \| # \| Dict floor \| # \| \| \| \| \| \| \| | \| # \| Dict floor \| # \| \| \| \| \| \| \| | 2 | 28.57 | 30.67 | +7.4% |
| \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | 2 | 20.70 | 22.62 | +9.3% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 20.84 | 22.51 | +8.0% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 85.84 | 89.06 | +3.8% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 126.50 | 123.13 | -2.7% |
| \| # \| Dict floor \| # \| \| \| \| \| \| \| | \| # \| Dict floor \| # \| \| \| \| \| \| \| | 2 | 27.27 | 30.44 | +11.6% |
| \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | 2 | 16.68 | 17.98 | +7.8% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 16.96 | 18.25 | +7.6% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 37.77 | 33.78 | -10.6% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 25.64 | 23.25 | -9.3% |
| \| # \| Dict floor \| # \| \| \| \| \| \| \| | \| # \| Dict floor \| # \| \| \| \| \| \| \| | 2 | 21.35 | 24.70 | +15.7% |
| \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | 2 | 9.24 | 9.61 | +4.0% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 9.31 | 9.48 | +1.8% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 7.94 | 7.51 | -5.4% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 6.11 | 5.60 | -8.3% |
| \| # \| Dict floor \| # \| \| \| \| \| \| \| | \| # \| Dict floor \| # \| \| \| \| \| \| \| | 2 | 3.17 | 3.23 | +1.9% |
| \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | 2 | 3.03 | 3.07 | +1.3% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 2.95 | 3.03 | +2.7% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 21.34 | 21.36 | +0.1% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 30.30 | 30.54 | +0.8% |
| \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | 2 | 2.85 | 2.89 | +1.4% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 2.87 | 2.85 | -0.7% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 17.28 | 14.60 | -15.5% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 17.89 | 15.97 | -10.7% |
| \| # \| Dict floor \| # \| \| \| \| \| \| \| | \| # \| Dict floor \| # \| \| \| \| \| \| \| | 2 | 2.89 | 2.91 | +0.7% |
| \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | 2 | 2.44 | 2.45 | +0.4% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 2.50 | 2.49 | -0.4% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 8.04 | 7.24 | -10.0% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 6.66 | 6.82 | +2.4% |
| \| # \| Dict floor \| # \| \| \| \| \| \| \| | \| # \| Dict floor \| # \| \| \| \| \| \| \| | 2 | 3.51 | 3.65 | +4.0% |
| \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | 2 | 3.41 | 3.44 | +0.9% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 3.40 | 3.46 | +1.8% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 25.05 | 24.09 | -3.8% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 39.91 | 41.36 | +3.6% |
| \| # \| Dict floor \| # \| \| \| \| \| \| \| | \| # \| Dict floor \| # \| \| \| \| \| \| \| | 2 | 3.41 | 3.47 | +1.8% |
| \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | 2 | 3.26 | 3.28 | +0.6% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 3.28 | 3.36 | +2.4% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 17.30 | 15.79 | -8.7% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 14.60 | 17.21 | +17.9% |
| \| # \| Dict floor \| # \| \| \| \| \| \| \| | \| # \| Dict floor \| # \| \| \| \| \| \| \| | 2 | 3.15 | 3.21 | +1.9% |
| \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | 2 | 2.81 | 2.87 | +2.1% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 2.79 | 2.89 | +3.6% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 7.81 | 7.53 | -3.6% |
| \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | \| # \| # \| # \| # \| #x \| # \| # \| #x \| #/# \| | 3 | 4.37 | 4.39 | +0.5% |
| \| # \| Dict floor \| # \| \| \| \| \| \| \| | \| # \| Dict floor \| # \| \| \| \| \| \| \| | 2 | 3.42 | 3.40 | -0.6% |
| \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | 2 | 3.23 | 3.31 | +2.5% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 3.29 | 3.28 | -0.3% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 23.31 | 24.24 | +4.0% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 37.11 | 39.52 | +6.5% |
| \| # \| Dict floor \| # \| \| \| \| \| \| \| | \| # \| Dict floor \| # \| \| \| \| \| \| \| | 2 | 3.39 | 3.42 | +0.9% |
| \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | 2 | 3.20 | 3.18 | -0.6% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 3.19 | 3.33 | +4.4% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 18.20 | 16.48 | -9.5% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 24.82 | 13.88 | -44.1% |
| \| # \| Dict floor \| # \| \| \| \| \| \| \| | \| # \| Dict floor \| # \| \| \| \| \| \| \| | 2 | 3.28 | 3.15 | -4.0% |
| \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | 2 | 2.89 | 2.98 | +3.1% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 2.93 | 2.97 | +1.4% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 11.45 | 5.91 | -48.4% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 7.80 | 6.07 | -22.2% |
| \| # \| Dict floor \| # \| \| \| \| \| \| \| | \| # \| Dict floor \| # \| \| \| \| \| \| \| | 2 | 3.18 | 3.28 | +3.1% |
| \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | 2 | 2.98 | 3.04 | +2.0% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 2.92 | 3.06 | +4.8% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 19.55 | 20.79 | +6.3% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 28.00 | 30.08 | +7.4% |
| \| # \| Dict floor \| # \| \| \| \| \| \| \| | \| # \| Dict floor \| # \| \| \| \| \| \| \| | 2 | 3.12 | 3.18 | +1.9% |
| \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | 2 | 2.83 | 2.94 | +3.9% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 2.83 | 2.88 | +1.8% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 14.01 | 13.34 | -4.8% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 16.35 | 15.56 | -4.8% |
| \| # \| Dict floor \| # \| \| \| \| \| \| \| | \| # \| Dict floor \| # \| \| \| \| \| \| \| | 2 | 2.83 | 2.97 | +4.9% |
| \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | \| # \| shared Dict floor \| # \| \| \| \| \| \| \| | 2 | 2.41 | 2.42 | +0.4% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 2.41 | 2.40 | -0.4% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 6.27 | 7.44 | +18.7% |
| \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | \| # \| # \| # \| - \| - \| # \| # \| #x \| #/# \| | 3 | 5.39 | 5.22 | -3.2% |
| \| rand \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 11 | 50 | 42 | -16.0% |
| \| rand \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \|  | \| rand \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 9 | 162 | 190 | +17.3% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 12 | 110 | 122 | +10.9% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 30 | 42 | +40.0% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 50 | 70 | +40.0% |
| \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 302 | 310 | +2.6% |
| \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 2970 | 2822 | -5.0% |
| \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 15222 | 14062 | -7.6% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 342 | 350 | +2.3% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 3942 | 3270 | -17.0% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 14382 | 14282 | -0.7% |
| \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 1370 | 1342 | -2.0% |
| \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 10110 | 9922 | -1.9% |
| \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 3 | 122880 | 106496 | -13.3% |
| \| dense \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 12 | 110 | 122 | +10.9% |
| \| dense \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| | \| dense \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 22 | 30 | +36.4% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 4 | 22 | 30 | +36.4% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 162 | 150 | -7.4% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 670 | 542 | -19.1% |
| \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 302 | 310 | +2.6% |
| \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 1150 | 1322 | +15.0% |
| \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 24576 | 13850 | -43.6% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 342 | 350 | +2.3% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 3950 | 3602 | -8.8% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 14342 | 14050 | -2.0% |
| \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 1182 | 1202 | +1.7% |
| \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 9082 | 8322 | -8.4% |
| \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 73728 | 57344 | -22.2% |
| \| enum \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 3 | 30 | 42 | +40.0% |
| \| enum \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \|  | \| enum \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 9 | 110 | 130 | +18.2% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 22 | 30 | +36.4% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 42 | 30 | -28.6% |
| \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 342 | 350 | +2.3% |
| \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 3050 | 3542 | +16.1% |
| \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 13722 | 24576 | +79.1% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 1202 | 1230 | +2.3% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 9350 | 7350 | -21.4% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 3 | 155648 | 352256 | +126.3% |
| \| str \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 70 | 62 | -11.4% |
| \| str \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # | \| str \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 9 | 202 | 242 | +19.8% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 70 | 62 | -11.4% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 170 | 190 | +11.8% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 122 | 82 | -32.8% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 370 | 362 | -2.2% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 3290 | 3142 | -4.5% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 14802 | 14562 | -1.6% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 2490 | 2342 | -5.9% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 106496 | 90112 | -15.4% |
| \| rand \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 12 | 102 | 110 | +7.8% |
| \| rand \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \|  | \| rand \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 11 | 130 | 142 | +9.2% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 13 | 150 | 162 | +8.0% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 122 | 102 | -16.4% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 250 | 170 | -32.0% |
| \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 302 | 310 | +2.6% |
| \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 1170 | 1130 | -3.4% |
| \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 13910 | 13642 | -1.9% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 342 | 350 | +2.3% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 3610 | 3350 | -7.2% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 14670 | 24576 | +67.5% |
| \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 1442 | 1530 | +6.1% |
| \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 3 | 24576 | 40960 | +66.7% |
| \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 172032 | 155648 | -9.5% |
| \| dense \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 11 | 42 | 50 | +19.0% |
| \| dense \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| | \| dense \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 22 | 30 | +36.4% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 5 | 30 | 42 | +40.0% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 90 | 102 | +13.3% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 62 | 50 | -19.4% |
| \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 302 | 310 | +2.6% |
| \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 1382 | 1450 | +4.9% |
| \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 14462 | 24576 | +69.9% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 342 | 350 | +2.3% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 3630 | 3650 | +0.6% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 9 | 40960 | 57344 | +40.0% |
| \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 1290 | 1330 | +3.1% |
| \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 3 | 221184 | 253952 | +14.8% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 82 | 110 | +34.1% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 3 | 610 | 690 | +13.1% |
| \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 342 | 350 | +2.3% |
| \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 3602 | 3230 | -10.3% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 1230 | 1150 | -6.5% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 8150 | 7610 | -6.6% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 3 | 90112 | 188416 | +109.1% |
| \| str \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 50 | 42 | -16.0% |
| \| str \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # | \| str \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 62 | 50 | -19.4% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 62 | 50 | -19.4% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 250 | 282 | +12.8% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 282 | 290 | +2.8% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 402 | 410 | +2.0% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 3342 | 3190 | -4.5% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 15230 | 24576 | +61.4% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 2650 | 2410 | -9.1% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 3 | 24576 | 40960 | +66.7% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 221184 | 204800 | -7.4% |
| \| rand \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 12 | 102 | 110 | +7.8% |
| \| rand \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \|  | \| rand \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 11 | 142 | 150 | +5.6% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 9 | 162 | 150 | -7.4% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 150 | 162 | +8.0% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 202 | 310 | +53.5% |
| \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 302 | 310 | +2.6% |
| \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 1170 | 1462 | +25.0% |
| \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 13962 | 24576 | +76.0% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 342 | 350 | +2.3% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 3990 | 3630 | -9.0% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 8 | 40960 | 24576 | -40.0% |
| \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 1822 | 2110 | +15.8% |
| \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 3 | 794624 | 679936 | -14.4% |
| \| dense \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 12 | 110 | 102 | -7.3% |
| \| dense \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| | \| dense \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 10 | 90 | 102 | +13.3% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 5 | 30 | 42 | +40.0% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 182 | 150 | -17.6% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 42 | 122 | +190.5% |
| \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 302 | 310 | +2.6% |
| \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 1450 | 1550 | +6.9% |
| \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 14710 | 24576 | +67.1% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 342 | 350 | +2.3% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 5802 | 4122 | -29.0% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 40960 | 57344 | +40.0% |
| \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 1842 | 1782 | -3.3% |
| \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 3 | 90112 | 73728 | -18.2% |
| \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 532480 | 581632 | +9.2% |
| \| enum \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 3 | 30 | 42 | +40.0% |
| \| enum \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \|  | \| enum \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 10 | 70 | 82 | +17.1% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 9 | 90 | 102 | +13.3% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 110 | 82 | -25.5% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 50 | 62 | +24.0% |
| \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 342 | 350 | +2.3% |
| \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 3050 | 4250 | +39.3% |
| \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 13822 | 24576 | +77.8% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 1202 | 1242 | +3.3% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 8690 | 11330 | +30.4% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 40960 | 57344 | +40.0% |
| \| str \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 50 | 42 | -16.0% |
| \| str \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # | \| str \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 62 | 50 | -19.4% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 62 | 50 | -19.4% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 182 | 282 | +54.9% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 330 | 370 | +12.1% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 370 | 362 | -2.2% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 3802 | 4322 | +13.7% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 40960 | 57344 | +40.0% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 3242 | 2922 | -9.9% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 3 | 73728 | 90112 | +22.2% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 614400 | 565248 | -8.0% |
| \| rand \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 110 | 122 | +10.9% |
| \| rand \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \|  | \| rand \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 8 | 262 | 250 | -4.6% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 8 | 262 | 250 | -4.6% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 390 | 222 | -43.1% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 290 | 262 | -9.7% |
| \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 402 | 390 | -3.0% |
| \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 2022 | 1350 | -33.2% |
| \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 24576 | 9490 | -61.4% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 510 | 530 | +3.9% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 5290 | 3022 | -42.9% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 40960 | 57344 | +40.0% |
| \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 10330 | 10382 | +0.5% |
| \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 3 | 73728 | 57344 | -22.2% |
| \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 253952 | 303104 | +19.4% |
| \| dense \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 6 | 122 | 130 | +6.6% |
| \| dense \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| | \| dense \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 142 | 202 | +42.3% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 142 | 190 | +33.8% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 162 | 142 | -12.3% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 250 | 222 | -11.2% |
| \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 422 | 442 | +4.7% |
| \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 1562 | 1382 | -11.5% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 570 | 582 | +2.1% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 2942 | 3162 | +7.5% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 40960 | 24576 | -40.0% |
| \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 10370 | 10230 | -1.4% |
| \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 319488 | 303104 | -5.1% |
| \| enum \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 3 | 150 | 162 | +8.0% |
| \| enum \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \|  | \| enum \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 3 | 150 | 142 | -5.3% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 142 | 130 | -8.5% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 3 | 282 | 322 | +14.2% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 262 | 250 | -4.6% |
| \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 530 | 542 | +2.3% |
| \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 3910 | 3702 | -5.3% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 10442 | 10450 | +0.1% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 40960 | 57344 | +40.0% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 3 | 778240 | 434176 | -44.2% |
| \| str \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 4 | 150 | 142 | -5.3% |
| \| str \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # | \| str \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 202 | 190 | -5.9% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 5 | 182 | 190 | +4.4% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 342 | 330 | -3.5% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 370 | 350 | -5.4% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 542 | 562 | +3.7% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 3522 | 3842 | +9.1% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 57344 | 40960 | -28.6% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 12450 | 11650 | -6.4% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 57344 | 73728 | +28.6% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 385024 | 368640 | -4.3% |
| \| rand \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 130 | 122 | -6.2% |
| \| rand \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \|  | \| rand \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 142 | 130 | -8.5% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 170 | 162 | -4.7% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 350 | 622 | +77.7% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 342 | 530 | +55.0% |
| \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 390 | 402 | +3.1% |
| \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 2330 | 1370 | -41.2% |
| \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 13970 | 24576 | +75.9% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 522 | 542 | +3.8% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 3050 | 4222 | +38.4% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 24576 | 40960 | +66.7% |
| \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 11002 | 10842 | -1.5% |
| \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 3 | 57344 | 139264 | +142.9% |
| \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 417792 | 401408 | -3.9% |
| \| dense \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 150 | 182 | +21.3% |
| \| dense \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| | \| dense \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 150 | 162 | +8.0% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 6 | 122 | 130 | +6.6% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 170 | 150 | -11.8% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 322 | 382 | +18.6% |
| \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 390 | 402 | +3.1% |
| \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 1190 | 1222 | +2.7% |
| \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 24576 | 15750 | -35.9% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 522 | 542 | +3.8% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 3330 | 4590 | +37.8% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 40960 | 24576 | -40.0% |
| \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 10802 | 10790 | -0.1% |
| \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 417792 | 401408 | -3.9% |
| \| enum \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 122 | 130 | +6.6% |
| \| enum \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \|  | \| enum \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 142 | 130 | -8.5% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 3 | 162 | 150 | -7.4% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 170 | 162 | -4.7% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 290 | 330 | +13.8% |
| \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 3 | 570 | 750 | +31.6% |
| \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 3002 | 7430 | +147.5% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 10670 | 11002 | +3.1% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 40960 | 57344 | +40.0% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 319488 | 335872 | +5.1% |
| \| str \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 150 | 142 | -5.3% |
| \| str \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # | \| str \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 202 | 190 | -5.9% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 170 | 162 | -4.7% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 8 | 510 | 482 | -5.5% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 622 | 602 | -3.2% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 550 | 562 | +2.2% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 3150 | 3362 | +6.7% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 57344 | 40960 | -28.6% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 12602 | 11982 | -4.9% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 73728 | 57344 | -22.2% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 450560 | 434176 | -3.6% |
| \| rand \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 150 | 190 | +26.7% |
| \| rand \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \|  | \| rand \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 170 | 182 | +7.1% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 162 | 170 | +4.9% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 242 | 250 | +3.3% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 562 | 502 | -10.7% |
| \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 430 | 502 | +16.7% |
| \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 1142 | 2242 | +96.3% |
| \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 7 | 24576 | 40960 | +66.7% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 530 | 542 | +2.3% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 3530 | 3562 | +0.9% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 24576 | 40960 | +66.7% |
| \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 11850 | 12110 | +2.2% |
| \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 876544 | 794624 | -9.3% |
| \| dense \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 122 | 130 | +6.6% |
| \| dense \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| | \| dense \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 150 | 162 | +8.0% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 162 | 150 | -7.4% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 210 | 202 | -3.8% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 322 | 370 | +14.9% |
| \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 5 | 442 | 430 | -2.7% |
| \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 1110 | 2430 | +118.9% |
| \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| served \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 24576 | 40960 | +66.7% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 522 | 542 | +3.8% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 3510 | 3550 | +1.1% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 40960 | 24576 | -40.0% |
| \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 12030 | 11962 | -0.6% |
| \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 778240 | 745472 | -4.2% |
| \| enum \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 122 | 130 | +6.6% |
| \| enum \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \|  | \| enum \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 3 | 162 | 150 | -7.4% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 3 | 162 | 222 | +37.0% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 202 | 230 | +13.9% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 342 | 542 | +58.5% |
| \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 522 | 550 | +5.4% |
| \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 3130 | 4530 | +44.7% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 11522 | 11582 | +0.5% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 3 | 57344 | 73728 | +28.6% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 3 | 385024 | 778240 | +102.1% |
| \| str \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 182 | 190 | +4.4% |
| \| str \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # | \| str \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 202 | 242 | +19.8% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 4 | 170 | 162 | -4.7% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 350 | 462 | +32.0% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 510 | 582 | +14.1% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 550 | 570 | +3.6% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 6570 | 3630 | -44.7% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 14 | 40960 | 24576 | -40.0% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 14170 | 13390 | -5.5% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 942080 | 811008 | -13.9% |
| \| native \| seq \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \|  | \| native \| seq \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \| # \| | 4 | 3.1 | 3.2 | +3.2% |
| \| native \| seq \| # \| Set \| # \| \| # \| # \| # \| # \| # \| | \| native \| seq \| # \| Set \| # \| \| # \| # \| # \| # \| # \| | 4 | 66.5 | 66.6 | +0.2% |
| \| native \| seq \| # \| shared Set \| # \| #x \| # \| # \| # \| # \| # | \| native \| seq \| # \| shared Set \| # \| #x \| # \| # \| # \| # \| # \| | 4 | 3.1 | 3.2 | +3.2% |
| \| native \| seq \| # \| Dict \| # \| \| # \| # \| # \| # \| # \| | \| native \| seq \| # \| Dict \| # \| \| # \| # \| # \| # \| # \| | 2 | 91 | 92 | +1.1% |
| \| native \| seq \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \|  | \| native \| seq \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \| # \| | 3 | 1.08 | 1.07 | -0.9% |
| \| native \| seq \| # \| Set \| # \| \| # \| # \| # \| # \| # \| | \| native \| seq \| # \| Set \| # \| \| # \| # \| # \| # \| # \| | 3 | 3.1 | 3.2 | +3.2% |
| \| native \| rand \| # \| Dict \| # \| \| # \| # \| # \| # \| # \| | \| native \| rand \| # \| Dict \| # \| \| # \| # \| # \| # \| # \| | 4 | 82.2 | 82.3 | +0.1% |
| \| native \| rand \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \| | \| native \| rand \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \| # \| | 6 | 32.6 | 32.7 | +0.3% |
| \| native \| rand \| # \| Set \| # \| \| # \| # \| # \| # \| # \| | \| native \| rand \| # \| Set \| # \| \| # \| # \| # \| # \| # \| | 4 | 66.5 | 66.6 | +0.2% |
| \| native \| rand \| # \| shared Set \| # \| #x \| # \| # \| # \| # \|  | \| native \| rand \| # \| shared Set \| # \| #x \| # \| # \| # \| # \| # \| | 4 | 3.1 | 3.2 | +3.2% |
| \| native \| rand \| # \| Dict \| # \| \| # \| # \| # \| # \| # \| | \| native \| rand \| # \| Dict \| # \| \| # \| # \| # \| # \| # \| | 2 | 91 | 92 | +1.1% |
| \| native \| rand \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \| | \| native \| rand \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \| # \| | 2 | 125 | 122 | -2.4% |
| \| native \| rand \| # \| shared Set \| # \| #x \| # \| # \| # \| # \|  | \| native \| rand \| # \| shared Set \| # \| #x \| # \| # \| # \| # \| # \| | 4 | 3.1 | 3.3 | +6.5% |
| \| vm \| seq \| # \| Dict \| # \| \| # \| # \| # \| # \| # \| | \| vm \| seq \| # \| Dict \| # \| \| # \| # \| # \| # \| # \| | 3 | 18.1 | 18.6 | +2.8% |
| \| vm \| seq \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \| # \| | \| vm \| seq \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \| # \| | 4 | 18.2 | 18.6 | +2.2% |
| \| vm \| seq \| # \| Set \| # \| \| # \| # \| # \| # \| # \| | \| vm \| seq \| # \| Set \| # \| \| # \| # \| # \| # \| # \| | 3 | 18.2 | 18.6 | +2.2% |
| \| vm \| seq \| # \| shared Set \| # \| #x \| # \| # \| # \| # \| # \| | \| vm \| seq \| # \| shared Set \| # \| #x \| # \| # \| # \| # \| # \| | 4 | 18.1 | 18.5 | +2.2% |
| \| vm \| seq \| # \| Dict \| # \| \| # \| # \| # \| # \| # \| | \| vm \| seq \| # \| Dict \| # \| \| # \| # \| # \| # \| # \| | 3 | 18.1 | 18.4 | +1.7% |
| \| vm \| seq \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \| # \| | \| vm \| seq \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \| # \| | 4 | 18.3 | 18.6 | +1.6% |
| \| vm \| seq \| # \| Set \| # \| \| # \| # \| # \| # \| # \| | \| vm \| seq \| # \| Set \| # \| \| # \| # \| # \| # \| # \| | 3 | 18.1 | 18.5 | +2.2% |
| \| vm \| seq \| # \| shared Set \| # \| #x \| # \| # \| # \| # \| # \| | \| vm \| seq \| # \| shared Set \| # \| #x \| # \| # \| # \| # \| # \| | 4 | 18.2 | 18.5 | +1.6% |
| \| vm \| rand \| # \| Dict \| # \| \| # \| # \| # \| # \| # \| | \| vm \| rand \| # \| Dict \| # \| \| # \| # \| # \| # \| # \| | 3 | 18.1 | 18.6 | +2.8% |
| \| vm \| rand \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \| # \| | \| vm \| rand \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \| # \| | 4 | 18.3 | 18.6 | +1.6% |
| \| vm \| rand \| # \| Set \| # \| \| # \| # \| # \| # \| # \| | \| vm \| rand \| # \| Set \| # \| \| # \| # \| # \| # \| # \| | 3 | 18.3 | 18.7 | +2.2% |
| \| vm \| rand \| # \| shared Set \| # \| #x \| # \| # \| # \| # \| # \| | \| vm \| rand \| # \| shared Set \| # \| #x \| # \| # \| # \| # \| # \| | 4 | 18.1 | 18.5 | +2.2% |
| \| vm \| rand \| # \| Dict \| # \| \| # \| # \| # \| # \| # \| | \| vm \| rand \| # \| Dict \| # \| \| # \| # \| # \| # \| # \| | 3 | 18.3 | 18.5 | +1.1% |
| \| vm \| rand \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \| # \| | \| vm \| rand \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \| # \| | 2 | 123 | 126 | +2.4% |
| \| vm \| rand \| # \| Set \| # \| \| # \| # \| # \| # \| # \| | \| vm \| rand \| # \| Set \| # \| \| # \| # \| # \| # \| # \| | 3 | 18.3 | 18.5 | +1.1% |
| \| vm \| rand \| # \| shared Set \| # \| #x \| # \| # \| # \| # \| # \| | \| vm \| rand \| # \| shared Set \| # \| #x \| # \| # \| # \| # \| # \| | 4 | 18.1 | 18.6 | +2.8% |
| \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.90 | 4.62 | -5.7% |
| \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.90 | 4.62 | -5.7% |
| \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.90 | 4.62 | -5.7% |
| \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.90 | 4.62 | -5.7% |
| \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.90 | 4.62 | -5.7% |
| \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 5.13 | 4.53 | -11.7% |
| \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 5.13 | 4.53 | -11.7% |
| \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 5.13 | 4.53 | -11.7% |
| \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 5.13 | 4.53 | -11.7% |
| \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 5.13 | 4.53 | -11.7% |
| \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.73 | 4.17 | -11.8% |
| \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.73 | 4.17 | -11.8% |
| \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.73 | 4.17 | -11.8% |
| \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.73 | 4.17 | -11.8% |
| \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.73 | 4.17 | -11.8% |
| \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.40 | 4.16 | -5.5% |
| \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.40 | 4.16 | -5.5% |
| \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.40 | 4.16 | -5.5% |
| \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.40 | 4.16 | -5.5% |
| \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.40 | 4.16 | -5.5% |
| \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 3.74 | 4.51 | +20.6% |
| \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 3.74 | 4.51 | +20.6% |
| \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 3.74 | 4.51 | +20.6% |
| \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 3.74 | 4.51 | +20.6% |
| \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 3.74 | 4.51 | +20.6% |
| \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.65 | 4.66 | +0.2% |
| \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.65 | 4.66 | +0.2% |
| \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.65 | 4.66 | +0.2% |
| \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.65 | 4.66 | +0.2% |
| \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.65 | 4.66 | +0.2% |
| \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 3.61 | 3.58 | -0.8% |
| \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 3.61 | 3.58 | -0.8% |
| \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 3.61 | 3.58 | -0.8% |
| \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 3.61 | 3.58 | -0.8% |
| \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 3.61 | 3.58 | -0.8% |
| \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 3.57 | 3.58 | +0.3% |
| \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 3.57 | 3.58 | +0.3% |
| \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 3.57 | 3.58 | +0.3% |
| \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 3.57 | 3.58 | +0.3% |
| \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 3.57 | 3.58 | +0.3% |
| \| native \| # \| # \| # \| # \| | \| native \| # \| # \| # \| # \| | 2 | 1.19 | 1.17 | -1.7% |
| \| native \| # \| # \| # \| # \| | \| native \| # \| # \| # \| # \| | 2 | 1.05 | 0.91 | -13.3% |
| \| native \| # \| # \| # \| # \| | \| native \| # \| # \| # \| # \| | 2 | 0.53 | 0.54 | +1.9% |
| \| vm \| # \| # \| # \| # \| | \| vm \| # \| # \| # \| # \| | 2 | 0.62 | 0.64 | +3.2% |
| \| vm \| # \| # \| # \| # \| | \| vm \| # \| # \| # \| # \| | 2 | 0.54 | 0.53 | -1.9% |
| \| vm \| # \| # \| # \| # \| | \| vm \| # \| # \| # \| # \| | 3 | 0.54 | 0.56 | +3.7% |
| \| native \| fair \| # \| # \| # \| | \| native \| fair \| # \| # \| # \| | 2 | 3.63 | 3.66 | +0.8% |
| \| native \| fair \| # \| # \| # \| | \| native \| fair \| # \| # \| # \| | 2 | 2.35 | 1.68 | -28.5% |
| \| native \| fair \| # \| # \| # \| | \| native \| fair \| # \| # \| # \| | 2 | 0.90 | 0.88 | -2.2% |
| \| native \| long \| # \| # \| # \| | \| native \| long \| # \| # \| # \| | 3 | 70.6 | 71.4 | +1.1% |
| \| native \| long \| # \| # \| # \| | \| native \| long \| # \| # \| # \| | 2 | 0.86 | 0.84 | -2.3% |
| \| native \| long \| # \| # \| # \| | \| native \| long \| # \| # \| # \| | 2 | 0.74 | 1.36 | +83.8% |
| \| vm \| fair \| # \| # \| # \| | \| vm \| fair \| # \| # \| # \| | 2 | 2.27 | 1.82 | -19.8% |
| \| vm \| fair \| # \| # \| # \| | \| vm \| fair \| # \| # \| # \| | 3 | 13.9 | 14.6 | +5.0% |
| \| vm \| fair \| # \| # \| # \| | \| vm \| fair \| # \| # \| # \| | 2 | 0.95 | 0.94 | -1.1% |
| \| vm \| long \| # \| # \| # \| | \| vm \| long \| # \| # \| # \| | 3 | 317.7 | 330.1 | +3.9% |
| \| vm \| long \| # \| # \| # \| | \| vm \| long \| # \| # \| # \| | 3 | 414.6 | 417.9 | +0.8% |
| \| vm \| long \| # \| # \| # \| | \| vm \| long \| # \| # \| # \| | 3 | 989.9 | 979.4 | -1.1% |
| \| native \| # \| # \| # \| # \| # \| # \| # \| # \| #% \| | \| native \| # \| # \| # \| # \| # \| # \| # \| # \| #% \| | 2 | 539 | 510 | -5.4% |
| \| native \| # \| # \| # \| # \| # \| # \| # \| # \| #% \| | \| native \| # \| # \| # \| # \| # \| # \| # \| # \| #% \| | 2 | 472 | 421 | -10.8% |
| \| native \| # \| # \| # \| # \| # \| # \| # \| # \| #% \| | \| native \| # \| # \| # \| # \| # \| # \| # \| # \| #% \| | 2 | 273 | 271 | -0.7% |
| \| vm \| # \| # \| # \| # \| # \| # \| # \| # \| #% \| | \| vm \| # \| # \| # \| # \| # \| # \| # \| # \| #% \| | 2 | 70 | 72 | +2.9% |
| \| vm \| # \| # \| # \| # \| # \| # \| # \| # \| #% \| | \| vm \| # \| # \| # \| # \| # \| # \| # \| # \| #% \| | 2 | 293 | 268 | -8.5% |
| \| vm \| # \| # \| # \| # \| # \| # \| # \| # \| #% \| | \| vm \| # \| # \| # \| # \| # \| # \| # \| # \| #% \| | 2 | 208 | 170 | -18.3% |

568 line(s) paired (66 unchanged and omitted; a row shows the FIRST number that differs on its line), 2 current line(s) with no baseline partner.

##### bench_sodium

(no baseline raw output in 0.1.4)

##### bench_task_park

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| total : # s | total : # s | 1 | 0.0176 | 0.0174 | -1.1% |
| per cycle : # ns | per cycle : # ns | 1 | 88.2 | 86.8 | -1.6% |

3 line(s) paired (1 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

#### How to reproduce

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build build-rel -j8
tools/bench_report.sh --build-dir build-rel --out docs/reports/0.1.5/bench --cpus 2,4
```

Every bench binary above was run under `tools/memcap.sh`'s cage (8 GiB / 600s by default -- VELO_BENCH_REPORT_MEM_KB / VELO_BENCH_REPORT_TIMEOUT_S override it), matching this repo's "cage anything that runs generated or known-broken code" rule (bench_lang_eval compiles AND runs ~23 embedded domain.velo programs, both interpreted and natively-compiled).

## memory

Status: ok, 2802s.

Full output: [`memory-20261219T053155Z.md`](memory-20261219T053155Z.md)

| Field | Value |
|---|---|
| Per-run cage | 4194304 KB RSS cap (cgroup MemoryMax), 60s clock |
| Live at exit | LSan, ASan build /var/tmp/velo-scratch/lane-offs/build-asan |
| Delta baseline | 0.1.4 |

Peak RSS is the process's high-water INCLUDING the runtime's startup
floor (read by `velo_memcap_measure`, tools/memcap.sh). **Arena** is
`used/reserved`: the largest single arena's in-use bytes at a
sampling point, over the process-wide peak of live arena chunk bytes.
**Pools** lists each value pool's peak live-item count (zero ones
omitted); both come from a second `VELO_MEMSTATS=1` run of the VM and
of the native binary. **Live at exit** is the bytes LeakSanitizer reports
still allocated at exit, VM / native, from one instrumented run each
(0 = clean; n/a = no ASan build, or the backend did not run; a word
= the instrumented run could not judge). **Delta**
is this run's peak minus the baseline release's, VM / native, in KB.
Times are one run each; on a box that was not idle they are
indicative only.

#### Set: examples

| program | VM peak KB | native peak KB | arena VM | arena native | pools (VM) | live at exit | VM s | native s | delta KB (VM / native) | notes |
|---|---:|---:|---|---|---|---|---:|---:|---|---|
| ack | 12316 | 2188 | 3848/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | -1244 / +160 | VM exit 61; native exit 61 |
| align | 12384 | 2272 | 104/131072 | 128/132096 | struct 272B, future 1 | 0 / 0 | 0.00 | 0.00 | -712 / +228 | VM exit 78; native exit 78 |
| args_echo | - | - | - | - | - | - | - | - | - | skipped: main takes arguments |
| arithmetic | 12584 | 2260 | 40/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | -608 / +164 |  |
| array | 13272 | 2216 | 440/66560 | 1120/65536 | array 5, range 1 | 0 / 0 | 0.00 | 0.00 | -476 / -28 | VM exit 18; native exit 18 |
| array_cross_container | 13436 | 2192 | 488/196864 | 848/133120 | list 1, array 4, struct 56B, string 1, dict 1, future 8 | 0 / 0 | 0.01 | 0.00 | -348 / -68 | VM exit 205; native exit 205 |
| array_cross_region | 12708 | 2240 | 104/131072 | 648/131584 | array 4, struct 32B, future 4 | 0 / 0 | 0.00 | 0.00 | -856 / -20 | VM exit 194; native exit 194 |
| array_iteration | 12860 | 2272 | 176/66560 | 616/65536 | array 3 | 0 / 0 | 0.00 | 0.00 | -572 / +228 | VM exit 20; native exit 20 |
| async_await_loop | 13280 | 2268 | 168/131072 | 0/0 | future 1 | 0 / 0 | 0.00 | 0.00 | +100 / +36 | VM exit 146; native exit 146 |
| async_await_reread | 12452 | 2268 | 104/131072 | 0/0 | future 1 | 0 / 0 | 0.00 | 0.00 | -984 / +228 | VM exit 63; native exit 63 |
| async_await_scalar | 13264 | 2204 | 112/131072 | 0/0 | future 2 | 0 / 0 | 0.00 | 0.00 | -420 / -96 | VM exit 47; native exit 47 |
| async_await_string | 12964 | 2268 | 88/131072 | 48/131584 | string 1, future 1 | 0 / 0 | 0.00 | 0.00 | -856 / +32 | VM exit 12; native exit 12 |
| async_bare_container | 12816 | 2216 | 184/132096 | 320/132096 | string 2, dict 1, set 1, future 1 | 0 / 0 | 0.00 | 0.00 | -916 / +32 | VM exit 33; native exit 33 |
| async_bare_list | 12748 | 2204 | 104/131072 | 144/66560 | list 2, string 2, future 1 | 0 / 0 | 0.00 | 0.00 | -656 / -96 | VM exit 7; native exit 7 |
| async_bare_struct_containers | 12800 | 2220 | 200/131584 | 600/132096 | list 1, struct 120B, string 2, dict 1, future 2 | 0 / 0 | 0.00 | 0.00 | -868 / +264 | VM exit 24; native exit 24 |
| async_file | 12972 | 2208 | 296/66560 | 288/65536 | list 1, string 3 | 0 / 0 | 0.00 | 0.00 | -620 / -92 | VM exit 3; native exit 3 |
| async_grandchild_byref_arg | 12956 | 2276 | 96/196608 | 96/66048 | list 1, future 1 | 0 / 0 | 0.01 | 0.00 | -688 / +36 | VM exit 7; native exit 7 |
| async_grandchildren | 12492 | 2212 | 88/262144 | 0/0 | future 1 | 0 / 0 | 0.01 | 0.00 | -1092 / -92 | VM exit 4; native exit 4 |
| async_guard | 13208 | 2204 | 336/65536 | 88/65536 | list 1, struct 24B | 0 / 0 | 0.00 | 0.00 | -644 / -92 | VM exit 22; native exit 22 |
| async_match_collection | 12740 | 2272 | 248/65792 | 400/65536 | list 1, dict 1 | 0 / 0 | 0.00 | 0.00 | -1024 / -28 | VM exit 27; native exit 27 |
| async_math | 12832 | 2908 | 152/65536 | 0/0 | range 1 | 0 / 0 | 0.01 | 0.00 | -616 / +340 | VM exit 30; native exit 30 |
| async_method | 12976 | 2208 | 176/66560 | 8/65536 | struct 24B | 0 / 0 | 0.00 | 0.00 | -228 / +36 |  |
| async_nested_domains | 12188 | 2204 | 128/262144 | 0/0 | future 3 | 0 / 0 | 0.01 | 0.00 | -1064 / -96 | VM exit 112; native exit 112 |
| async_range | 12556 | 2260 | 160/65536 | 0/0 | range 2 | 0 / 0 | 0.00 | 0.00 | -1216 / -32 | VM exit 39; native exit 39 |
| async_struct | 12628 | 2264 | 152/65536 | 16/65536 | struct 32B, range 1 | 0 / 0 | 0.01 | 0.00 | -912 / +36 | VM exit 50; native exit 50 |
| async_struct_boundary | 12496 | 2272 | 96/131072 | 16/132096 | struct 64B, future 1 | 0 / 0 | 0.00 | 0.00 | -1080 / -28 | VM exit 100; native exit 100 |
| async_struct_container | 13076 | 2276 | 184/132096 | 792/66560 | struct 32B, string 2, dict 1, set 1, future 1 | 0 / 0 | 0.00 | 0.00 | -148 / +28 | VM exit 33; native exit 33 |
| async_struct_dict | 12964 | 2280 | 184/131584 | 616/132096 | struct 80B, string 2, dict 1, future 1 | 0 / 0 | 0.00 | 0.00 | -892 / +32 | VM exit 10; native exit 10 |
| async_struct_graph | 13132 | 2280 | 168/131072 | 304/66048 | struct 96B, future 1 | 0 / 0 | 0.00 | 0.00 | -564 / +40 | VM exit 12; native exit 12 |
| async_struct_list | 12736 | 2280 | 96/131072 | 496/66048 | list 2, struct 32B, string 2, future 1 | 0 / 0 | 0.00 | 0.00 | -736 / +36 | VM exit 8; native exit 8 |
| async_struct_str | 12448 | 2272 | 96/131072 | 48/132096 | struct 64B, string 1, future 1 | 0 / 0 | 0.00 | 0.00 | -612 / -24 | VM exit 9; native exit 9 |
| async_struct_tree | 13052 | 2216 | 160/131072 | 896/66560 | list 4, struct 128B, future 1 | 0 / 0 | 0.00 | 0.00 | -412 / -92 | VM exit 16; native exit 16 |
| async_tally | 12740 | 2208 | 184/65792 | 304/65536 | dict 1, range 1 | 0 / 0 | 0.01 | 0.00 | -804 / -92 | VM exit 6; native exit 6 |
| autograd_basic | 34060 | 2276 | 3744/67856 | 784/65536 | list 217, array 3, struct 13344B, string 87, range 1 | 0 / 0 | 0.06 | 0.00 | +2456 / +228 |  |
| axis_reductions | 13348 | 2288 | 352/67584 | 2208/66560 | array 7, string 12 | 0 / 0 | 0.00 | 0.00 | -52 / +36 | VM exit 39; native exit 39 |
| binary_trees | 12692 | 2272 | 240/65536 | 8176/65536 | struct 16352B | 0 / 0 | 0.00 | 0.00 | -696 / +232 | VM exit 255; native exit 255 |
| bits | 13044 | 2268 | 3344/69632 | 304/65536 | - | 0 / 0 | 0.00 | 0.00 | -852 / +220 | VM exit 8; native exit 8 |
| booleans | 12740 | 2260 | 32/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | -724 / +224 | VM exit 1; native exit 1 |
| bubblesort | 13184 | 2264 | 128/65536 | 560/65536 | list 1 | 0 / 0 | 0.00 | 0.00 | -364 / +224 | VM exit 93; native exit 93 |
| bytes_basics | 13000 | 2208 | 440/66560 | 288/65536 | list 1, struct 32B, string 5 | 0 / 0 | 0.00 | 0.00 | -516 / -28 | VM exit 42; native exit 42 |
| calc_flat | 13292 | 2232 | 81984/148904 | 83872/131072 | list 1, struct 440B, string 18, dict 1, range 1 | 0 / 0 | 0.25 | 0.09 | -592 / +168 |  |
| chan_bounded | 13228 | 2272 | 168/196608 | 0/0 | future 2 | 0 / 0 | 0.00 | 0.00 | +80 / +228 | VM exit 42; native exit 42 |
| chan_close | 12728 | 2196 | 104/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | -308 / +96 | VM exit 3; native exit 3 |
| chan_domain_match | 12676 | 2276 | 88/131072 | 16/65536 | future 2 | 0 / 0 | 0.00 | 0.00 | -632 / +36 | VM exit 42; native exit 42 |
| chan_forwarder | 12944 | 2216 | 176/196608 | 32/67072 | string 1, future 2 | 0 / 0 | 0.00 | 0.00 | -236 / +16 | VM exit 9; native exit 9 |
| chan_owner_backpressure | 12736 | 2268 | 168/131072 | 0/0 | future 1 | 0 / 0 | 0.00 | 0.00 | -796 / +228 | VM exit 10; native exit 10 |
| chan_owner_feeds | 13064 | 2208 | 168/131072 | 0/0 | future 1 | 0 / 0 | 0.00 | 0.00 | -612 / +168 | VM exit 42; native exit 42 |
| chan_owner_recv | 12556 | 2260 | 88/196608 | 0/0 | future 2 | 0 / 0 | 0.00 | 0.00 | -952 / +28 | VM exit 42; native exit 42 |
| chan_producer_branches | 13204 | 2268 | 168/196608 | 0/0 | future 2 | 0 / 0 | 0.00 | 0.00 | -160 / +224 | VM exit 22; native exit 22 |
| chan_recv_byref | 12172 | 2276 | 88/196608 | 32/66048 | string 1, future 2 | 0 / 0 | 0.00 | 0.00 | -1292 / +232 | VM exit 11; native exit 11 |
| chan_sync_helper | 12584 | 2080 | 168/131072 | 0/0 | future 1 | 0 / 0 | 0.00 | 0.00 | -852 / +40 | VM exit 42; native exit 42 |
| chan_two_consumers | 12956 | 2208 | 168/327680 | 0/0 | future 4 | 0 / 0 | 0.00 | 0.00 | -492 / +164 | VM exit 100; native exit 100 |
| channels | 13236 | 2208 | 168/327680 | 0/0 | future 4 | 0 / 0 | 0.00 | 0.00 | -200 / +164 | VM exit 6; native exit 6 |
| char_result | 12464 | 2252 | 80/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | -792 / +224 | VM exit 228; native exit 228 |
| chart_page | 24980 | 3072 | 3112/70880 | 138224/197632 | list 201, struct 23216B, string 562 | 0 / 0 | 0.04 | 0.00 | +1336 / +44 |  |
| chart_svg | 25164 | 2960 | 1560/68736 | 62432/132096 | list 99, struct 12360B, string 417 | 0 / 0 | 0.04 | 0.00 | +1432 / -56 |  |
| classifier_serve | - | - | - | - | - | - | - | - | - | skipped: main takes arguments |
| classifier_train | - | - | - | - | - | - | - | - | - | skipped: main takes arguments |
| closures | 12556 | 2272 | 704/66560 | 160/65536 | struct 64B | 0 / 0 | 0.00 | 0.00 | -1908 / +228 | VM exit 42; native exit 42 |
| command_args | 12608 | 2260 | 256/65536 | 416/65536 | list 4 | 0 / 0 | 0.00 | 0.00 | -872 / +224 | VM exit 7; native exit 7 |
| command_dispatch | 12464 | 2260 | 96/65536 | 48/65536 | - | 0 / 0 | 0.00 | 0.00 | -1220 / -32 | VM exit 200; native exit 200 |
| compile_reflection | 13024 | 2204 | 184/67584 | 24/65536 | struct 56B | 0 / 0 | 0.00 | 0.00 | -660 / +164 | VM exit 42; native exit 42 |
| comprehension_iterables | 12708 | 2272 | 184/66304 | 1090/65536 | list 2, string 6, dict 1, set 2 | 0 / 0 | 0.00 | 0.00 | -776 / +228 | VM exit 31; native exit 31 |
| comprehensions | 12508 | 2268 | 384/66304 | 768/65536 | list 1, dict 1, set 1, range 3 | 0 / 0 | 0.00 | 0.00 | -1168 / -24 | VM exit 145; native exit 145 |
| concurrency | 12548 | 2260 | 80/196608 | 0/0 | future 2 | 0 / 0 | 0.00 | 0.00 | -1140 / -36 | VM exit 42; native exit 42 |
| const_generics | 13328 | 2200 | 264/66560 | 192/66560 | list 1 | 0 / 0 | 0.00 | 0.00 | -1876 / +168 | VM exit 8; native exit 8 |
| const_tables | 13048 | 2272 | 328/66304 | 1288/65536 | list 2, string 1, dict 3, set 1 | 0 / 0 | 0.00 | 0.00 | -456 / +228 | VM exit 30; native exit 30 |
| control_flow | 12520 | 2252 | 40/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | -988 / +224 | VM exit 120; native exit 120 |
| coop_for | 12692 | 2252 | 152/65536 | 0/0 | range 1 | 0 / 0 | 0.00 | 0.00 | -136 / +36 | VM exit 68; native exit 68 |
| coop_for_list | 12424 | 2260 | 176/65536 | 16432/65536 | list 1, range 1 | 0 / 0 | 0.00 | 0.00 | -1304 / +48 | VM exit 152; native exit 152 |
| coop_index_scan | 12248 | 2264 | 160/65536 | 80/65536 | list 1, range 1 | 0 / 0 | 0.00 | 0.00 | -904 / +228 | VM exit 100; native exit 100 |
| coop_loop | 12692 | 2252 | 152/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | -440 / +224 | VM exit 68; native exit 68 |
| coop_scan | 12524 | 2260 | 160/65536 | 34/65536 | string 1 | 0 / 0 | 0.00 | 0.00 | -1084 / +160 | VM exit 13; native exit 13 |
| coop_search | 12432 | 2260 | 152/65536 | 0/0 | range 1 | 0 / 0 | 0.00 | 0.00 | -972 / +224 | VM exit 42; native exit 42 |
| coop_set | 12180 | 2272 | 160/65792 | 200/65536 | set 1 | 0 / 0 | 0.00 | 0.00 | -1224 / +232 | VM exit 100; native exit 100 |
| copy_on_write | 12716 | 2268 | 96/131072 | 72/131584 | list 1, future 1 | 0 / 0 | 0.00 | 0.00 | -1128 / +224 | VM exit 7; native exit 7 |
| cuda_hello | 183208 | 147760 | 520/67584 | 12590154/12845245 | list 15, array 6, struct 232B, string 18, range 1 | 0 / 0 | 0.65 | 0.22 | -88 / +396 |  |
| dataflow | 12136 | 2264 | 104/196608 | 0/0 | future 2 | 0 / 0 | 0.00 | 0.00 | -1096 / -36 | VM exit 60; native exit 60 |
| datasets_demo | 16292 | 2280 | 1232/68608 | 192/65536 | list 2, struct 32B | 0 / 0 | 0.01 | 0.00 | -52 / +44 | VM exit 3; native exit 3 |
| datetime | 15088 | 2260 | 336/65536 | 344/65536 | struct 344B, string 1 | 0 / 0 | 0.01 | 0.00 | +488 / -24 | VM exit 210; native exit 210 |
| default_args | 12628 | 2268 | 440/66560 | 480/65536 | string 5, range 1 | 0 / 0 | 0.00 | 0.00 | -772 / +172 | VM exit 54; native exit 54 |
| deferred_gate | 12576 | 2208 | 264/199680 | 16/131072 | future 2 | 0 / 0 | 0.01 | 0.01 | -1168 / +32 |  |
| derive | 14520 | 2208 | 352/66560 | 248/65536 | struct 184B | 0 / 0 | 0.00 | 0.00 | +500 / +164 | VM exit 42; native exit 42 |
| derive_iter | 15172 | 2236 | 544/68608 | 3384/132096 | list 15, struct 784B, set 5 | 0 / 0 | 0.00 | 0.00 | +688 / -20 | VM exit 42; native exit 42 |
| derive_name | 14468 | 2268 | 168/66560 | 304/65536 | string 3 | 0 / 0 | 0.00 | 0.00 | +1076 / +228 | VM exit 10; native exit 10 |
| dict_compare | 12256 | 2272 | 792/67840 | 1632/65536 | string 4, dict 5 | 0 / 0 | 0.00 | 0.00 | -1284 / +36 | VM exit 42; native exit 42 |
| dict_int_match | 12536 | 2264 | 240/65792 | 248/65536 | dict 1 | 0 / 0 | 0.00 | 0.00 | -1000 / +160 | VM exit 42; native exit 42 |
| dict_int_mutate | 12784 | 2272 | 184/65792 | 248/65536 | dict 1 | 0 / 0 | 0.00 | 0.00 | -224 / +232 | VM exit 21; native exit 21 |
| dicts | 12472 | 2272 | 184/65792 | 368/65536 | dict 1 | 0 / 0 | 0.00 | 0.00 | -420 / +104 | VM exit 19; native exit 19 |
| domain_deadline | 12608 | 2276 | 96/197632 | 0/0 | future 2 | 0 / 0 | 0.05 | 0.05 | -400 / +100 | VM exit 7; native exit 7 |
| domain_escape_error | 12496 | 2228 | 352/199680 | 112/131072 | struct 32B, string 1, future 1 | 0 / 0 | 0.20 | 0.20 | -1144 / -28 | VM exit 3; native exit 3 |
| domain_in_loop | 12472 | 2264 | 160/131072 | 0/0 | range 1, future 1 | 0 / 0 | 0.00 | 0.00 | -768 / +224 | VM exit 42; native exit 42 |
| domain_sleep | 12804 | 2268 | 96/131072 | 0/0 | future 1 | 0 / 0 | 0.00 | 0.00 | -1016 / +100 | VM exit 9; native exit 9 |
| dotted | 13288 | 2640 | 160/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | -768 / +56 | VM exit 11; native exit 11 |
| double_buffer | 13012 | 2276 | 176/198656 | 128/131072 | string 2, future 2 | 0 / 0 | 0.00 | 0.00 | -392 / +36 | VM exit 60; native exit 60 |
| echo_server | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| elementwise_kernels | 21156 | 2904 | 7256/66560 | 3600/65536 | list 75, array 9, struct 3072B, string 28, range 1 | 0 / 0 | 0.02 | 0.00 | +460 / +112 |  |
| entry_fallible_str_faults | 12768 | 2204 | 96/131072 | 112/65536 | list 1, struct 24B | 0 / 0 | 0.00 | 0.00 | -484 / +164 | VM exit 1; native exit 1 |
| entry_none_result | 12760 | 2260 | 88/66560 | 16/65536 | - | 0 / 0 | 0.00 | 0.00 | -760 / +164 |  |
| enum_main | 13024 | 1996 | 32/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | -304 / -224 | VM exit 2; native exit 2 |
| enums | 12752 | 2248 | 32/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | -788 / +220 | VM exit 2; native exit 2 |
| errors | 13276 | 1980 | 336/66560 | 80/65536 | struct 48B | 0 / 0 | 0.00 | 0.00 | -260 / -60 | VM exit 106; native exit 106 |
| escape_join | 12980 | 2296 | 160/263168 | 72/131072 | struct 24B, future 2 | 0 / 0 | 0.01 | 0.00 | -636 / +40 | VM exit 7; native exit 7 |
| expr_tree | 12864 | 2276 | 488/65616 | 352/65536 | list 2, struct 160B | 0 / 0 | 0.00 | 0.00 | -692 / +236 | VM exit 9; native exit 9 |
| extern_bool | 12744 | 2276 | 440/66560 | 64/65536 | - | 0 / 0 | 0.00 | 0.00 | -816 / +32 | VM exit 1; native exit 1 |
| extern_out | 12664 | 2752 | 56/65536 | 16/65536 | list 2 | 0 / 0 | 0.00 | 0.00 | -880 / +304 | VM exit 192; native exit 192 |
| extern_view | 12272 | 2212 | 352/66560 | 96/65536 | string 3 | 0 / 0 | 0.00 | 0.00 | -1152 / -32 | VM exit 127; native exit 127 |
| fallible_generator | 13228 | 2276 | 384/65536 | 144/65536 | list 1, struct 24B, range 1 | 0 / 0 | 0.00 | 0.00 | -756 / +232 | VM exit 23; native exit 23 |
| fallible_tuple | 13020 | 2288 | 320/131072 | 128/132096 | list 2, struct 80B, string 3, future 2 | 0 / 0 | 0.00 | 0.00 | -664 / +32 | VM exit 117; native exit 117 |
| fanout | 12784 | 2268 | 168/131072 | 0/0 | range 1, future 1 | 0 / 0 | 0.00 | 0.00 | -784 / +228 | VM exit 29; native exit 29 |
| fanout_list | 12664 | 2272 | 176/131072 | 72/65536 | list 1, future 1 | 0 / 0 | 0.00 | 0.00 | -796 / +36 | VM exit 120; native exit 120 |
| field_defaults | 12484 | 2256 | 112/65536 | 136/65536 | struct 120B | 0 / 0 | 0.00 | 0.00 | -992 / +220 | VM exit 160; native exit 160 |
| flags_enum | 13212 | 2252 | 40/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | -456 / +32 | VM exit 37; native exit 37 |
| fs_seek | 17928 | 2252 | 376/67584 | 272/65536 | string 4 | 0 / 0 | 0.01 | 0.00 | +2828 / -4 | VM exit 32; native exit 32 |
| function_value_tables | 13044 | 2284 | 528/67840 | 1984/65536 | list 3, struct 224B, string 18, dict 1, range 1 | 0 / 0 | 0.00 | 0.00 | -1312 / +44 |  |
| functions | 12772 | 2188 | 176/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | -984 / +96 | VM exit 66; native exit 66 |
| gather_sum | 12688 | 2264 | 160/131072 | 0/0 | range 1, future 1 | 0 / 0 | 0.00 | 0.00 | -168 / +32 | VM exit 29; native exit 29 |
| generator_tasks | 12620 | 2268 | 160/65536 | 112/65536 | list 1, range 1 | 0 / 0 | 0.00 | 0.00 | -856 / +228 | VM exit 34; native exit 34 |
| generic_struct_cross | 12588 | 2272 | 88/131072 | 8/132096 | struct 48B, future 1 | 0 / 0 | 0.00 | 0.00 | -964 / -12 | VM exit 30; native exit 30 |
| generic_struct_graph_cross | 12776 | 2276 | 104/131072 | 304/66048 | struct 128B, future 1 | 0 / 0 | 0.00 | 0.00 | -844 / +32 | VM exit 60; native exit 60 |
| generics | 12924 | 2264 | 112/65536 | 128/65536 | list 1, struct 80B | 0 / 0 | 0.00 | 0.00 | -628 / +164 | VM exit 65; native exit 65 |
| grad_descent | 38108 | 6864 | 4536/67872 | 197392/262144 | list 318, array 1009, struct 14872B, string 122, range 2 | 0 / 0 | 0.07 | 0.00 | +3388 / -156 |  |
| grade_book | - | - | - | - | - | - | - | - | - | skipped: reads stdin |
| html_cached | 58768 | 3268 | 3296/331600 | 235245/464896 | list 605, struct 46960B, string 963, set 5, range 1, future 5 | 0 / 0 | 0.37 | 0.00 | +8168 / +284 |  |
| html_page | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| http_counter | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| http_hello | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| http_parse | 30204 | 2264 | 1128/66560 | 3136/132096 | list 8, struct 432B, string 32 | 0 / 0 | 0.06 | 0.00 | +5912 / -20 | VM exit 15; native exit 15 |
| http_response | 30176 | 2312 | 1240/66560 | 1936/66560 | list 4, struct 424B, string 19 | 0 / 0 | 0.06 | 0.00 | +5828 / -24 | VM exit 161; native exit 161 |
| http_routes | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| http_stats | - | - | - | - | - | - | - | - | - | skipped: main takes arguments |
| image | 27732 | 2992 | 1496/67616 | 7088/65536 | list 13, array 26, struct 224B, dict 4, range 3 | 0 / 0 | 0.04 | 0.00 | n/a / n/a |  |
| inline_await | 12412 | 2268 | 160/131072 | 0/0 | range 1, future 1 | 0 / 0 | 0.00 | 0.00 | -1064 / +104 | VM exit 30; native exit 30 |
| inventory | 15896 | 2264 | 7128/74288 | 3840/132096 | list 36, struct 200B, string 5, dict 1, set 1, range 1 | 0 / 0 | 0.01 | 0.00 | -936 / -28 |  |
| json_orders | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| lambda_in_async | 12664 | 2276 | 120/131072 | 40/65536 | struct 32B, future 1 | 0 / 0 | 0.00 | 0.00 | -2292 / -32 | VM exit 120; native exit 120 |
| linked_list | 12680 | 2272 | 144/65536 | 48/65536 | struct 96B | 0 / 0 | 0.00 | 0.00 | -744 / +232 | VM exit 60; native exit 60 |
| list_of_sums | 12948 | 2288 | 288/131184 | 432/66048 | list 1, struct 88B, future 1 | 0 / 0 | 0.00 | 0.00 | -780 / +40 | VM exit 59; native exit 59 |
| list_str_compare | 12716 | 2260 | 352/66560 | 592/65536 | list 3, string 4 | 0 / 0 | 0.00 | 0.00 | -284 / +228 | VM exit 42; native exit 42 |
| lists | 12624 | 2260 | 112/65536 | 96/65536 | list 1 | 0 / 0 | 0.00 | 0.00 | -892 / +32 | VM exit 118; native exit 118 |
| logging_basics | 13068 | 2212 | 360/66560 | 576/65536 | list 1, struct 48B, string 3 | 0 / 0 | 0.00 | 0.00 | -972 / -32 |  |
| macro_item | 22284 | 2268 | 184/66560 | 64/65536 | list 36, struct 1216B, string 7 | 0 / 0 | 0.02 | 0.00 | +736 / +228 | VM exit 34; native exit 34 |
| macro_procedural | 22292 | 2260 | 96/66560 | 240/65536 | list 3, struct 192B, string 3 | 0 / 0 | 0.02 | 0.00 | +748 / +224 | VM exit 20; native exit 20 |
| macro_template | 15248 | 2260 | 264/66560 | 496/65536 | string 7 | 0 / 0 | 0.00 | 0.00 | +524 / +224 |  |
| mandelbrot | 12740 | 2260 | 80/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | -812 / +224 | VM exit 174; native exit 174 |
| match_captures | 12812 | 2272 | 288/65536 | 160/65536 | list 1, struct 32B | 0 / 0 | 0.00 | 0.00 | -628 / +40 | VM exit 30; native exit 30 |
| match_park | 12784 | 2324 | 96/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | -592 / +32 | VM exit 42; native exit 42 |
| match_strings | 12328 | 2200 | 176/65536 | 240/65536 | - | 0 / 0 | 0.00 | 0.00 | -1056 / +164 | VM exit 14; native exit 14 |
| math | 14076 | 2572 | 176/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | -1068 / -256 | VM exit 11; native exit 11 |
| matmul | 14292 | 2220 | 304/69632 | 1920/65536 | array 7, string 15 | 0 / 0 | 0.00 | 0.00 | -1036 / -24 | VM exit 164; native exit 164 |
| metal_hello | 14612 | 1964 | 264/67584 | 16/65536 | - | 0 / 0 | 0.00 | 0.00 | -240 / -344 | VM exit 77; native exit 77 |
| mixed_native | 12236 | 2256 | 240/65536 | 16/65536 | struct 32B, range 1 | 0 / 0 | 0.00 | 0.00 | -1184 / -32 | VM exit 10; native exit 10 |
| model_roundtrip | 35352 | 2552 | 2688/73856 | 33960/200704 | list 57, array 15, struct 3288B, string 398, dict 5, set 1, range 2 | 0 / 0 | 0.07 | 0.00 | +16660 / +252 | VM exit 2; native exit 2 |
| multi_generic_struct_cross | 12608 | 2272 | 96/131072 | 40/132096 | struct 72B, future 1 | 0 / 0 | 0.00 | 0.00 | -620 / -28 | VM exit 32; native exit 32 |
| mutable_lists | 12432 | 2260 | 104/65536 | 96/65536 | list 1 | 0 / 0 | 0.00 | 0.00 | -812 / +156 | VM exit 171; native exit 171 |
| named_loop_async | 12508 | 2280 | 1584/134144 | 32/131072 | range 2, future 2 | 0 / 0 | 0.00 | 0.00 | -844 / +232 |  |
| named_loop_sync | 12688 | 2276 | 1936/68608 | 112/65536 | range 2 | 0 / 0 | 0.00 | 0.00 | -792 / +228 |  |
| nested_generic_box | 12972 | 2208 | 176/66560 | 40/65536 | struct 72B | 0 / 0 | 0.00 | 0.00 | -308 / +164 |  |
| nested_generics | 13020 | 2272 | 248/65792 | 688/65536 | list 5, struct 64B, dict 1 | 0 / 0 | 0.00 | 0.00 | -560 / +228 | VM exit 42; native exit 42 |
| nqueens | 13204 | 2268 | 664/65536 | 112/65536 | list 1 | 0 / 0 | 0.00 | 0.00 | -484 / +232 | VM exit 92; native exit 92 |
| one_liners | 13220 | 2260 | 192/65536 | 80/65536 | list 1 | 0 / 0 | 0.00 | 0.00 | -324 / +224 | VM exit 87; native exit 87 |
| opencl_hello | 202316 | 188760 | 656/67584 | 12588906/12845245 | list 43, array 5, struct 296B, string 16, range 1 | 4293 / 0 | 0.52 | 0.24 | -1776 / -640 |  |
| operators | 12004 | 2260 | 56/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | -1296 / +160 | VM exit 6; native exit 6 |
| os_sessions | 18844 | 2172 | 544/66560 | 864/66560 | list 2, struct 48B, string 16, dict 1 | 0 / 0 | 0.02 | 0.00 | +2268 / -132 |  |
| parallel_for_capture | 12892 | 2272 | 192/720896 | 544/65536 | array 2, range 1, future 10 | 0 / 0 | 0.00 | 0.00 | -556 / +36 | VM exit 165; native exit 165 |
| parallel_for_min | 12788 | 2268 | 176/720896 | 304/65536 | array 1, range 1, future 10 | 0 / 0 | 0.00 | 0.00 | -748 / +224 | VM exit 29; native exit 29 |
| parallel_for_nd | 12940 | 2212 | 216/262144 | 256/131072 | array 1, range 2, future 3 | 0 / 0 | 0.00 | 0.00 | -584 / +164 | VM exit 66; native exit 66 |
| paths | 14976 | 2296 | 1672/134144 | 4152/132096 | list 1, struct 480B, string 58 | 0 / 0 | 0.01 | 0.00 | +316 / +32 | VM exit 3; native exit 3 |
| pattern_matching | 13080 | 2272 | 216/65792 | 384/65536 | list 1, struct 56B, dict 1 | 0 / 0 | 0.00 | 0.00 | -44 / +232 | VM exit 30; native exit 30 |
| poll_loop | 12512 | 2260 | 152/65536 | 0/0 | range 1 | 0 / 0 | 0.01 | 0.01 | -1200 / -32 | VM exit 45; native exit 45 |
| print | 12452 | 2280 | 2288/134656 | 1120/65536 | list 5, struct 96B, string 3, dict 1, set 1 | 0 / 0 | 0.00 | 0.00 | -916 / +228 |  |
| priority | 13568 | 2232 | 192/533504 | 32/131072 | future 9 | 0 / 0 | 0.01 | 0.00 | -1844 / -28 | VM exit 13; native exit 13 |
| protocol_await_result | 12756 | 2224 | 112/131072 | 264/66048 | struct 32B, future 1 | 0 / 0 | 0.00 | 0.00 | -776 / -88 | VM exit 20; native exit 20 |
| protocol_in_async | 12992 | 2280 | 224/131072 | 32/65536 | struct 56B, future 1 | 0 / 0 | 0.00 | 0.00 | -328 / +100 | VM exit 42; native exit 42 |
| protocol_list | 13020 | 2204 | 272/65568 | 128/65536 | list 1, struct 56B | 0 / 0 | 0.00 | 0.00 | -604 / +160 | VM exit 34; native exit 34 |
| protocol_select | 12824 | 2288 | 128/131072 | 264/66048 | struct 32B, future 1 | 0 / 0 | 0.00 | 0.00 | -940 / +104 | VM exit 12; native exit 12 |
| protocol_spawn_arg | 13016 | 2224 | 112/131072 | 264/66048 | struct 24B, future 1 | 0 / 0 | 0.00 | 0.00 | -452 / -20 | VM exit 36; native exit 36 |
| query_as_demo | 30860 | 6912 | 1376/66560 | 528/65536 | list 227, struct 7608B, string 177 | 0 / 0 | 0.05 | 0.00 | +1880 / -12 |  |
| random | 13652 | 2268 | 344/65536 | 8/65536 | struct 24B | 0 / 0 | 0.00 | 0.00 | -596 / +228 | VM exit 40; native exit 40 |
| range | 12776 | 2260 | 104/65536 | 0/0 | range 1 | 0 / 0 | 0.00 | 0.00 | -768 / +32 | VM exit 141; native exit 141 |
| raw_socket | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| read_input | 12496 | 2268 | 176/66560 | 128/65536 | list 1, string 3 | 0 / 0 | 0.00 | 0.00 | -1120 / +228 | VM exit 3; native exit 3 |
| refine_narrow | 13044 | 2260 | 288/65536 | 352/65536 | list 3, struct 64B | 0 / 0 | 0.00 | 0.00 | -236 / +32 | VM exit 163; native exit 163 |
| refine_of | 12992 | 2196 | 408/65536 | 368/65536 | list 2, struct 192B | 0 / 0 | 0.00 | 0.00 | -736 / -36 | VM exit 172; native exit 172 |
| reflection | 12452 | 2196 | 96/65536 | 32/65536 | - | 0 / 0 | 0.00 | 0.00 | -2320 / +160 | VM exit 31; native exit 31 |
| regex | 14936 | 2172 | 424/65536 | 1925/132096 | list 9, string 25 | 0 / 0 | 0.01 | 0.00 | +212 / -108 | VM exit 21; native exit 21 |
| safetensors_train_roundtrip | 96732 | 41964 | 5104/88176 | 36662760/36833280 | list 2117, array 178037, struct 70952B, string 530, dict 4, set 1, range 3 | 0 / 0 | 0.17 | 0.03 | n/a / n/a |  |
| secrets | 13576 | 2200 | 384/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | +108 / +160 | VM exit 42; native exit 42 |
| select | 12172 | 2272 | 112/196608 | 0/0 | future 2 | 0 / 0 | 0.05 | 0.05 | -1324 / -28 | VM exit 200; native exit 200 |
| select_multi_byref | 12744 | 2276 | 96/197632 | 48/132096 | string 1, future 2 | 0 / 0 | 0.20 | 0.20 | -144 / -24 |  |
| select_multi_byref_loop | 12564 | 2212 | 176/263168 | 64/132608 | string 2, range 1, future 4 | 0 / 0 | 0.07 | 0.06 | -732 / -88 |  |
| select_typed_cases | 12712 | 2276 | 112/196608 | 80/66048 | string 2, future 2 | 0 / 0 | 0.03 | 0.03 | -720 / +36 | VM exit 27; native exit 27 |
| served_counter | 13508 | 2620 | 264/328704 | 80/327680 | string 2, range 1, future 4 | 0 / 0 | 0.00 | 0.00 | +40 / +96 |  |
| sets | 12776 | 2200 | 152/65792 | 200/65536 | set 1 | 0 / 0 | 0.00 | 0.00 | -804 / +96 | VM exit 14; native exit 14 |
| shapes | 12184 | 2272 | 192/65536 | 32/65536 | struct 56B | 0 / 0 | 0.00 | 0.00 | -1312 / +236 | VM exit 37; native exit 37 |
| shared_counter | 13308 | 3276 | 264/328704 | 0/0 | range 1, future 4 | 0 / 0 | 0.00 | 0.00 | -612 / +8 |  |
| sim_world | 18900 | 2516 | 880/67648 | 624/66560 | list 1, struct 208B, string 9, range 1 | 0 / 0 | 0.02 | 0.00 | +1684 / -4 |  |
| sizeof | 12656 | 2260 | 88/65536 | 16/65536 | struct 32B | 0 / 0 | 0.00 | 0.00 | -892 / +160 | VM exit 45; native exit 45 |
| socket_accept_if | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| socket_owner_child | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| socket_struct_helper | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| socket_write_after_close | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| sodium | 84232 | 68288 | 968/132096 | 4816/65536 | array 10, struct 280B, string 20 | 0 / 0 | 0.07 | 0.05 | n/a / n/a | VM exit 32; native exit 32 |
| sort | 13712 | 2276 | 368/65536 | 2944/65536 | list 36 | 0 / 0 | 0.00 | 0.00 | -328 / +232 | VM exit 42; native exit 42 |
| sql_parse_demo | 15308 | 2280 | 832/67584 | 61160/132096 | list 13, struct 6960B, string 590 | 0 / 0 | 0.01 | 0.00 | -1116 / -20 |  |
| sqlite3 | 15348 | 4224 | 432/66560 | 1216/66560 | list 11, string 11, range 1 | 0 / 0 | 0.00 | 0.00 | -556 / +76 | VM exit 244; native exit 244 |
| str_comprehensions | 12540 | 2272 | 384/66560 | 1648/65536 | string 23, dict 2, set 1, range 3 | 0 / 0 | 0.00 | 0.00 | -936 / +228 | VM exit 41; native exit 41 |
| str_enum | 14352 | 2268 | 344/66560 | 264/65536 | list 1, string 1 | 0 / 0 | 0.00 | 0.00 | +752 / +164 | VM exit 3; native exit 3 |
| string_methods | 12692 | 2264 | 136/65536 | 336/65536 | string 6 | 0 / 0 | 0.00 | 0.00 | -748 / +160 | VM exit 95; native exit 95 |
| strings | 12764 | 2200 | 184/65536 | 112/65536 | string 2 | 0 / 0 | 0.00 | 0.00 | -632 / +96 | VM exit 12; native exit 12 |
| struct_invariant | 13472 | 2212 | 568/65536 | 944/65536 | list 10, struct 480B | 0 / 0 | 0.00 | 0.00 | -480 / -24 | VM exit 255; native exit 255 |
| structs | 12728 | 2260 | 128/66560 | 24/65536 | struct 56B | 0 / 0 | 0.00 | 0.00 | -996 / +160 | VM exit 23; native exit 23 |
| subprocess | 16344 | 2272 | 576/328704 | 65601/524801 | list 4, struct 368B, string 3, dict 1, future 4 | 0 / 0 | 0.01 | 0.00 | +228 / -16 | VM exit 3; native exit 3 |
| sum_await_result | 12952 | 2220 | 192/131072 | 264/66048 | struct 24B, future 1 | 0 / 0 | 0.00 | 0.00 | -584 / -88 | VM exit 25; native exit 25 |
| sum_in_async | 12876 | 2216 | 200/131072 | 8/65536 | struct 24B, future 1 | 0 / 0 | 0.00 | 0.00 | -812 / -84 | VM exit 26; native exit 26 |
| sum_select | 12152 | 2216 | 192/131072 | 264/66048 | struct 32B, future 1 | 0 / 0 | 0.01 | 0.00 | -1484 / -96 | VM exit 12; native exit 12 |
| sum_spawn_arg | 12764 | 2220 | 176/196608 | 264/66560 | struct 56B, future 2 | 0 / 0 | 0.00 | 0.00 | -1208 / -28 | VM exit 37; native exit 37 |
| sys | 13228 | 2204 | 192/65536 | 112/65536 | list 1, string 1 | 0 / 0 | 0.00 | 0.00 | -888 / +156 |  |
| task_result | 12984 | 2272 | 168/131072 | 112/66048 | list 1, future 1 | 0 / 0 | 0.00 | 0.00 | -340 / +36 | VM exit 60; native exit 60 |
| tcp_echo | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| tensor_kernels | 13276 | 6556 | 616/67584 | 6320/65536 | array 17, string 23 | 0 / 0 | 0.00 | 0.00 | -736 / -416 | VM exit 152; native exit 152 |
| tensor_views | 12980 | 2276 | 352/67584 | 2352/65536 | array 5, string 14 | 0 / 0 | 0.00 | 0.00 | -996 / +36 | VM exit 99; native exit 99 |
| term_progress | 16796 | 2284 | 616/66560 | 912/66560 | list 1, struct 200B, string 31, range 2 | 0 / 0 | 0.09 | 0.08 | -444 / +52 |  |
| text_report | 13872 | 2172 | 2640/68608 | 6240/65536 | list 32, struct 64B, string 65, range 1 | 0 / 0 | 0.00 | 0.00 | -524 / -100 |  |
| text_scan | 13020 | 2264 | 184/65536 | 34/65536 | string 1 | 0 / 0 | 0.00 | 0.00 | -548 / +36 | VM exit 236; native exit 236 |
| tls_echo | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| tls_no_session | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| toml_settings | 49708 | 2572 | 1920/134976 | 22746/200704 | list 97, struct 5632B, string 156, dict 13 | 0 / 0 | 0.13 | 0.00 | n/a / n/a |  |
| traffic_light | 12696 | 2260 | 96/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | -472 / +160 | VM exit 30; native exit 30 |
| tui_top | - | - | - | - | - | - | - | - | - | skipped: reads stdin |
| tuples | 12716 | 2260 | 192/65536 | 88/65536 | list 2, struct 24B | 0 / 0 | 0.00 | 0.00 | -772 / +156 | VM exit 76; native exit 76 |
| types | 12292 | 2260 | 112/65536 | 72/65536 | list 1 | 0 / 0 | 0.00 | 0.00 | -1144 / +224 |  |
| valuetask_in_async | 13288 | 2272 | 96/131072 | 0/0 | future 1 | 0 / 0 | 0.00 | 0.00 | -1556 / +228 | VM exit 71; native exit 71 |
| varargs | 12716 | 2272 | 296/67072 | 992/65536 | list 4, dict 4 | 0 / 0 | 0.00 | 0.00 | -736 / +36 | VM exit 96; native exit 96 |
| write_file | 12888 | 2208 | 296/67584 | 272/65536 | list 1, string 3 | 0 / 0 | 0.00 | 0.00 | -668 / -28 | VM exit 3; native exit 3 |
| ws_echo | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| xml_feed | 35304 | 2536 | 4056/71104 | 33728/211968 | list 132, struct 8320B, string 125, dict 1 | 0 / 0 | 0.08 | 0.00 | n/a / n/a |  |
| zlib | 14356 | 2712 | 704/66560 | 303496/426495 | array 2, struct 48B, string 11, range 1 | 0 / 0 | 0.01 | 0.00 | n/a / n/a | VM exit 21; native exit 21 |

#### Set: apps

| program | VM peak KB | native peak KB | arena VM | arena native | pools (VM) | live at exit | VM s | native s | delta KB (VM / native) | notes |
|---|---:|---:|---|---|---|---|---:|---:|---|---|
| httpbench | - | - | - | - | - | - | - | - | - | skipped: main takes arguments |
| ide | - | - | - | - | - | - | - | - | - | skipped: reads stdin |
| ide_shell | - | - | - | - | - | - | - | - | - | skipped: reads stdin |
| ide_test | 113212 | - | 352/1024 | - | - | 0 / n/a | 0.54 | - | n/a / n/a | native declined; VM exit 1 |
| landq | - | - | - | - | - | - | - | - | - | skipped: main takes arguments |
| landq_capacity | 50156 | - | 616/7168 | - | - | 0 / n/a | 0.13 | - | +6340 / n/a | native declined; VM exit 1 |
| landq_daemon | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| landq_growth | 58500 | - | 616/8192 | - | - | 0 / n/a | 0.22 | - | +7032 / n/a | native declined; VM exit 1 |
| landq_land | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| landq_lease | 47728 | - | 616/7168 | - | - | 0 / n/a | 0.15 | - | +6636 / n/a | native declined; VM exit 1 |
| landq_resolve | 25984 | - | 88/1024 | - | - | 0 / n/a | 0.04 | - | +5152 / n/a | native declined; VM exit 1 |
| landq_selftest | - | - | - | - | - | - | - | - | - | skipped: main takes arguments |
| landq_store | 23396 | - | 88/1024 | - | - | 0 / n/a | 0.04 | - | +3704 / n/a | native declined; VM exit 1 |
| loopboard | - | - | - | - | - | - | - | - | - | skipped: reads stdin |
| loopboard_box | 20920 | - | 0/0 | - | - | 0 / n/a | 0.02 | - | +1124 / n/a | native declined; VM exit 1 |
| loopboard_box_test | 22424 | - | 0/0 | - | - | 0 / n/a | 0.03 | - | +1100 / n/a | native declined; VM exit 1 |
| loopboard_hygiene | 70492 | - | 0/0 | - | - | 0 / n/a | 0.26 | - | +3296 / n/a | native declined; VM exit 1 |
| loopboard_hygiene_test | 71168 | - | 0/0 | - | - | 0 / n/a | 0.27 | - | +4676 / n/a | native declined; VM exit 1 |
| loopboard_issue | 84280 | - | 0/0 | - | - | 0 / n/a | 0.34 | - | +8464 / n/a | native declined; VM exit 1 |
| loopboard_issue_test | 199916 | - | 704/11264 | - | - | 0 / n/a | 1.22 | - | +17756 / n/a | native declined; VM exit 1 |
| loopboard_landq | 113068 | - | 616/7168 | - | - | 0 / n/a | 0.46 | - | +9044 / n/a | native declined; VM exit 1 |
| loopboard_landq_test | 113396 | - | 616/7168 | - | - | 0 / n/a | 0.47 | - | +8960 / n/a | native declined; VM exit 1 |
| loopboard_lanes | 62836 | - | 0/0 | - | - | 0 / n/a | 0.24 | - | +3512 / n/a | native declined; VM exit 1 |
| loopboard_lanes_test | 63968 | - | 0/0 | - | - | 0 / n/a | 0.22 | - | +3776 / n/a | native declined; VM exit 1 |
| loopboard_load | 68432 | - | 0/0 | - | - | 0 / n/a | 0.24 | - | +4380 / n/a | native declined; VM exit 1 |
| loopboard_load_test | 69756 | - | 0/0 | - | - | 0 / n/a | 0.24 | - | +4004 / n/a | native declined; VM exit 1 |
| loopboard_nightly | 52644 | - | 0/0 | - | - | 0 / n/a | 0.13 | - | +5416 / n/a | native declined; VM exit 1 |
| loopboard_page | 37380 | - | 0/0 | - | - | 0 / n/a | 0.10 | - | +3072 / n/a | native declined; VM exit 1 |
| loopboard_page_test | 49528 | - | 0/0 | - | - | 0 / n/a | 0.12 | - | +4156 / n/a | native declined; VM exit 1 |
| loopboard_plan | 111544 | - | 0/0 | - | - | 0 / n/a | 0.44 | - | +13392 / n/a | native declined; VM exit 1 |
| loopboard_plan_test | 202052 | - | 704/11264 | - | - | 0 / n/a | 1.29 | - | +18100 / n/a | native declined; VM exit 1 |
| loopboard_records | 34364 | - | 0/0 | - | - | 0 / n/a | 0.07 | - | +72 / n/a | native declined; VM exit 1 |
| loopboard_reports | 82340 | - | 0/0 | - | - | 0 / n/a | 0.29 | - | +5908 / n/a | native declined; VM exit 1 |
| loopboard_reports_test | 83568 | - | 0/0 | - | - | 0 / n/a | 0.30 | - | +5024 / n/a | native declined; VM exit 1 |
| loopboard_scan | 79736 | - | 0/0 | - | - | 0 / n/a | 0.32 | - | +9136 / n/a | native declined; VM exit 1 |
| loopboard_scan_test | 79628 | - | 0/0 | - | - | 0 / n/a | 0.32 | - | +9412 / n/a | native declined; VM exit 1 |
| loopboard_selftest | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| loopboard_stats | 124160 | - | 616/7168 | - | - | 0 / n/a | 0.50 | - | +9428 / n/a | native declined; VM exit 1 |
| loopboard_stats_test | 124252 | - | 616/7168 | - | - | 0 / n/a | 0.55 | - | +7608 / n/a | native declined; VM exit 1 |
| loopboard_store | 55960 | - | 0/0 | - | - | 0 / n/a | 0.16 | - | +6656 / n/a | native declined; VM exit 1 |
| loopboard_trends | 68876 | - | 0/0 | - | - | 0 / n/a | 0.24 | - | +4772 / n/a | native declined; VM exit 1 |
| loopboard_trends_test | 69844 | - | 0/0 | - | - | 0 / n/a | 0.25 | - | +3964 / n/a | native declined; VM exit 1 |
| velo_load | - | - | - | - | - | - | - | - | - | skipped: main takes arguments |
| velo_load_ctl | 18672 | - | 0/0 | - | - | 0 / n/a | 0.02 | - | +2408 / n/a | native declined; VM exit 1 |
| velo_load_ctl_test | 19860 | - | 0/0 | - | - | 0 / n/a | 0.03 | - | +2912 / n/a | native declined; VM exit 1 |
| velodump | 20424 | 2244 | 760/66560 | 20624/138240 | list 2, struct 3312B, string 133 | 0 / 0 | 0.02 | 0.00 | -60 / -88 |  |
| velofmt | 22376 | 2276 | 968/69632 | 11458/138240 | list 4, struct 3312B, string 165 | 0 / 0 | 0.02 | 0.00 | +724 / +12 |  |
| veloscan | 17872 | - | 0/0 | - | - | 0 / n/a | 0.01 | - | +1412 / n/a | native declined; VM exit 1 |

#### Set: workloads

| program | VM peak KB | native peak KB | arena VM | arena native | pools (VM) | live at exit | VM s | native s | delta KB (VM / native) | notes |
|---|---:|---:|---|---|---|---|---:|---:|---|---|
| accept_spawn_loop | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| access_logger_loop | 12988 | 2288 | 416/132096 | - | string 3, range 1, future 1 | 0 / 0 | 0.11 | 0.08 | n/a / n/a |  |
| awaited_spawn_carried | 16600 | 4324 | 96/132096 | 8304/74764 | string 3, future 1 | 0 / 0 | 0.56 | 0.59 | n/a / n/a |  |
| awaited_spawn_local | 15792 | 4324 | 160/132096 | 8304/74764 | string 3, range 1, future 1 | 0 / 0 | 0.56 | 0.60 | n/a / n/a |  |
| awaited_spawn_rebound | 16128 | 4260 | 160/132096 | 8304/79374 | string 3, range 1, future 2 | 0 / 0 | 0.56 | 0.60 | n/a / n/a |  |
| call_scope_loop | 12476 | 2276 | 81984/148904 | 82432/131072 | list 1, string 4, dict 1, range 1 | 0 / 0 | 0.40 | 0.31 | -780 / -84 |  |
| carried_field | 12388 | 2268 | 176/66560 | 192/65536 | struct 32B, string 3, range 1 | 0 / 0 | 0.16 | 0.10 | -1132 / +228 |  |
| carry_64k | 13204 | 3036 | 272/66560 | 260144/720902 | string 3 | 0 / 0 | 0.07 | 0.16 | -716 / +168 |  |
| carry_inner_kept | 12460 | 2272 | 240/66560 | 327680/393216 | list 1, string 1, range 2 | 0 / 0 | 0.00 | 0.00 | -1444 / -88 |  |
| coop_for_fstring_loop | 12616 | 2260 | 160/66560 | 128/65536 | string 2, range 1 | 0 / 0 | 0.08 | 0.05 | -124 / +164 |  |
| cycle_widen_trees | 12368 | 2272 | 240/66560 | 240/65536 | struct 480B, range 1 | 0 / 0 | 0.37 | 0.06 | -1036 / +228 |  |
| deepcopy_loop | 15360 | 3300 | 200/132096 | 327680/713728 | list 2, range 1, future 1 | 0 / 0 | 1.46 | 0.19 | -712 / +36 |  |
| dict_cell_loop | 13048 | 2268 | 2600/69656 | 3328/65536 | struct 992B, dict 1 | 0 / 0 | 0.45 | 0.28 | +112 / -88 |  |
| dict_counting_loop | 12528 | 2212 | 184/67072 | 736/65536 | list 1, dict 2, range 1 | 0 / 0 | 0.36 | 0.34 | -372 / -28 |  |
| dunder_unrelated_loop | 12736 | 2268 | 168/66560 | 224/65536 | list 1, struct 48B, string 2 | 0 / 0 | 0.24 | 0.16 | -804 / +228 |  |
| exit_edge_loop | 12908 | 2276 | 360/66560 | 816/65536 | struct 48B, string 8, range 2 | 0 / 0 | 0.31 | 0.22 | -664 / -80 |  |
| extern_borrow_loop | 29548 | 2228 | 352/67584 | 528/65536 | string 7, range 1 | 0 / 0 | 0.53 | 0.33 | +2820 / -28 |  |
| fan_out | 95088 | 6292 | 144/655426560 | 0/0 | future 10000 | 0 / 0 | 0.10 | 0.00 | +3288 / +92 |  |
| field_append | 47540 | 25812 | 320000/590848 | 17728988/25135620 | list 20003, struct 3040440B, string 280001, range 1 | 0 / 0 | 0.13 | 0.05 | -6208 / -5900 |  |
| frame_depth | 117440 | 10132 | 57600144/57607168 | 0/0 | - | 0 / 0 | 0.06 | 0.00 | -1184 / +164 | native exit 1 |
| gen_body_loop | 13224 | 2196 | 152/66560 | 176/65536 | string 3 | 0 / 0 | 0.12 | 0.09 | -176 / +160 |  |
| gen_carry_loop | 12916 | 2272 | 176/66560 | 256/65536 | list 1, string 3 | 0 / 0 | 0.09 | 0.09 | -620 / +228 |  |
| gen_fallible_pull | 13188 | 2272 | 304/66560 | 1208/65536 | struct 24B, string 17, range 1 | 0 / 0 | 0.12 | 0.07 | -248 / +228 |  |
| gen_instance_break | 13060 | 2268 | 232/66560 | 2048/131072 | list 1, string 4 | 0 / 0 | 0.05 | 0.03 | -400 / +36 |  |
| gen_instance_carry | 23276 | 8612 | 176/66560 | 6400692/6422528 | string 200015, range 1 | 0 / 0 | 0.22 | 0.16 | -600 / +228 |  |
| gen_instance_only | 12824 | 2200 | 232/66560 | 2048/131072 | list 1, string 4 | 0 / 0 | 0.04 | 0.02 | -856 / +160 |  |
| gen_instance_propagate | 12968 | 2268 | 288/66560 | 184/65536 | struct 24B, string 3 | 0 / 0 | 0.04 | 0.02 | -216 / -84 |  |
| gen_instance_return | 13004 | 2268 | 248/66560 | 176/65536 | string 3 | 0 / 0 | 0.04 | 0.01 | -152 / -80 |  |
| gen_instances | 12780 | 2076 | 224/66560 | 224/65536 | string 4 | 0 / 0 | 0.04 | 0.02 | +36 / -276 |  |
| header_range_break_loop | 12616 | 2272 | 81984/148904 | 82104/131072 | dict 1, range 2 | 0 / 0 | 0.14 | 0.09 | -956 / +232 |  |
| header_range_fail_loop | 12544 | 2208 | 81984/148904 | 82040/196608 | struct 24B, dict 1, range 2 | 0 / 0 | 0.16 | 0.05 | -964 / +168 |  |
| header_range_loop | 11964 | 2272 | 81984/148904 | 82104/131072 | dict 1, range 2 | 0 / 0 | 0.17 | 0.13 | -1460 / -80 |  |
| header_range_return_loop | 12444 | 2272 | 81984/148904 | 82104/131072 | dict 1, range 2 | 0 / 0 | 0.08 | 0.03 | -1068 / +292 |  |
| http_gzip_stream_keepalive | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| http_keepalive | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| http_keepalive_parking | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| http_keepalive_site | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| interleaved_appends | 38404 | 25596 | 352/66560 | 22942464/24174159 | string 240006, range 1 | 0 / 0 | 0.03 | 0.01 | -832 / +24 |  |
| keyed_loop | 13200 | 2268 | 4040/74080 | 7248/65536 | dict 1, set 1 | 0 / 0 | 1.03 | 0.94 | -260 / -88 |  |
| list_cell_append_1m | 36744 | 25820 | 16000000/16843776 | 24454112/24576000 | list 1, struct 24B | 0 / 0 | 0.11 | 0.01 | -920 / +32 |  |
| list_cell_replace_loop | 13144 | 17892 | 16000/82944 | 16032352/16121856 | list 1, struct 24B | 0 / 0 | 0.06 | 0.01 | -200 / -76 |  |
| list_grow_turns | 28396 | 17812 | 120/66560 | 16908320/16973824 | list 2 | 0 / 0 | 0.14 | 0.00 | -604 / -96 |  |
| list_slice_loop | 13148 | 2780 | 176/66560 | 455008/553216 | list 2 | 0 / 0 | 0.07 | 0.06 | -1024 / +228 |  |
| list_slots_1m | 75080 | 65236 | 120/66560 | 67371536/67633152 | list 9 | 0 / 0 | 0.55 | 0.03 | -696 / +224 |  |
| ll_accumulator | 13396 | 2268 | 328/66560 | 113712/326656 | string 2000, range 1 | 0 / 0 | 0.10 | 0.08 | -296 / -28 |  |
| ll_accumulator_param | 25936 | 9180 | 208/66560 | 7426983/7863221 | list 1, string 200000, range 1 | 0 / 0 | 0.01 | 0.00 | -1016 / +232 |  |
| ll_call_fall_off | 12584 | 2276 | 536/67328 | 28336/66560 | list 301, string 7, dict 1, range 2 | 0 / 0 | 0.68 | 0.63 | -788 / +232 |  |
| ll_call_list | 12464 | 2268 | 184/66560 | 64189/130048 | list 1, string 1000, range 1 | 0 / 0 | 0.14 | 0.13 | -624 / +228 |  |
| ll_call_scope | 12700 | 2208 | 536/67328 | 28336/66560 | list 301, string 7, dict 1, range 2 | 0 / 0 | 0.68 | 0.65 | -548 / +164 |  |
| ll_callee_build | 12776 | 2212 | 16000/82944 | 128704/196608 | list 2, struct 60064B, string 1000, range 1 | 0 / 0 | 0.16 | 0.14 | -8 / -96 |  |
| ll_callee_chain | 12704 | 2468 | 81984/148904 | 210784/327680 | list 1, string 3000, dict 1, range 2 | 0 / 0 | 0.42 | 0.31 | -1140 / -32 |  |
| ll_callee_param | 13060 | 2532 | 65632/132264 | 146048/262144 | list 1, string 2000, set 1, range 1 | 0 / 0 | 0.26 | 0.23 | -768 / -88 |  |
| ll_carry_cap_parking | 13456 | 3824 | 336/197632 | 3991/68615 | struct 96B, string 19, range 1, future 2 | 0 / 0 | 0.64 | 0.65 | n/a / n/a |  |
| ll_dest_append_no_region | 21448 | 9692 | 264/66560 | 6578061/8443294 | list 1, struct 152B, string 120008, range 1 | 0 / 0 | 0.02 | 0.00 | n/a / n/a |  |
| ll_dict_str_keys | 12884 | 2464 | 81984/148904 | 114048/196608 | string 1000, dict 1, range 1 | 0 / 0 | 0.13 | 0.10 | -596 / -148 |  |
| ll_factory_local | 12816 | 2272 | 192/66560 | 1216/65536 | struct 32B, string 5, range 1 | 0 / 0 | 0.07 | 0.05 | n/a / n/a |  |
| ll_field_path | 13396 | 2536 | 528/66560 | 98456/326656 | list 2, struct 96B, string 2004, range 1 | 0 / 0 | 0.06 | 0.05 | n/a / n/a |  |
| ll_frame_twin_reuse | 12752 | 2200 | 360/66560 | 4352/72704 | list 1, struct 2208B, string 2, range 2 | 0 / 0 | 0.24 | 0.08 | -244 / +32 |  |
| ll_index_ring | 12708 | 2260 | 264/66560 | 53216/131072 | list 1, string 1000, range 1 | 0 / 0 | 0.09 | 0.07 | -596 / +92 |  |
| ll_lexer_tokens | 13420 | 2272 | 440/66560 | 214800/327680 | list 2, struct 112160B, string 1000, range 1 | 0 / 0 | 0.22 | 0.18 | +68 / -28 |  |
| ll_list_append | 12728 | 2268 | 176/66560 | 64192/131072 | list 1, string 1000, range 1 | 0 / 0 | 0.16 | 0.13 | -836 / +228 |  |
| ll_method_loop | 12872 | 2268 | 264/66560 | 48448/130048 | list 1, struct 32B, string 1001, range 2 | 0 / 0 | 0.14 | 0.05 | n/a / n/a |  |
| ll_none_test | 12428 | 2272 | 208/66560 | 1216/65536 | struct 32B, string 6, range 1 | 0 / 0 | 0.08 | 0.06 | n/a / n/a |  |
| ll_param_list | 12476 | 2204 | 208/66560 | 64189/130048 | list 1, string 1000, range 1 | 0 / 0 | 0.14 | 0.12 | -1008 / -28 |  |
| ll_park_dest | 15784 | 5552 | 264/132096 | 1600040/1702912 | struct 40B, string 50000, range 1, future 1 | 0 / 0 | 0.02 | 0.03 | n/a / n/a |  |
| ll_parking_callee | 13164 | 2472 | 528/66560 | 193568/408064 | list 2, string 4000, range 1 | 0 / 0 | 0.03 | 0.02 | n/a / n/a |  |
| ll_path_carry | 12792 | 2280 | 240/66560 | 4496/65536 | struct 128B, string 7, range 1 | 0 / 0 | 0.80 | 0.87 | n/a / n/a |  |
| ll_receiver_dest | 12816 | 2468 | 440/66560 | 193472/262144 | list 2, struct 88B, string 4000, range 1 | 0 / 0 | 0.03 | 0.02 | n/a / n/a |  |
| ll_recv_carry_events | 13228 | 2532 | 328/66560 | 226118/262144 | struct 32B, string 306 | 0 / 0 | 0.11 | 0.12 | n/a / n/a |  |
| ll_recv_carry_factory | 13208 | 2480 | 416/66560 | 131640/134144 | list 1, struct 64B, string 55 | 0 / 0 | 0.20 | 0.23 | n/a / n/a |  |
| ll_recv_carry_feed | 12960 | 2268 | 264/66560 | 15696/65536 | struct 48B, string 6, range 1 | 0 / 0 | 0.08 | 0.08 | n/a / n/a |  |
| ll_recv_carry_parking | 12964 | 3056 | 240/132096 | 32959/176165 | struct 32B, string 6, range 1, future 1 | 0 / 0 | 0.09 | 0.09 | n/a / n/a |  |
| ll_recv_carry_parking_chan | 12764 | 2992 | 240/132096 | 16592/208957 | struct 32B, string 6, range 1, future 1 | 0 / 0 | 0.08 | 0.09 | n/a / n/a |  |
| ll_recv_parking_mint | 12708 | 4080 | 240/132096 | 32960/184368 | struct 32B, string 6, range 1, future 1 | 0 / 0 | 1.10 | 1.13 | n/a / n/a |  |
| ll_returned_param | 13680 | 2476 | 400/66560 | 168359/195584 | list 1, struct 128128B, string 1500, range 1 | 0 / 0 | 0.91 | 0.43 | n/a / n/a |  |
| ll_scan_call | 12440 | 2272 | 352/66560 | 80432/195584 | list 1, struct 40200B, string 1000, range 1 | 0 / 0 | 0.17 | 0.13 | -1308 / +220 |  |
| ll_set_add | 12188 | 2524 | 65632/132264 | 97696/196608 | string 1000, set 1, range 1 | 0 / 0 | 0.15 | 0.10 | -1180 / +224 |  |
| ll_stack_pop | 12560 | 2216 | 440/67072 | 368/131072 | list 2, string 2, dict 1, set 1, range 1 | 0 / 0 | 0.25 | 0.17 | -900 / -28 |  |
| ll_struct_append | 12536 | 2200 | 440/66560 | 80112/196608 | list 1, struct 32000B, string 1000, range 1 | 0 / 0 | 0.17 | 0.13 | -1016 / +32 |  |
| ll_struct_index_ring | 12604 | 2268 | 352/66560 | 70808/196608 | list 1, struct 35200B, string 1000, range 1 | 0 / 0 | 0.08 | 0.07 | -1096 / +40 |  |
| ll_struct_nested | 12764 | 2212 | 704/66560 | 144112/262144 | list 2, struct 80176B, string 1000, range 1 | 0 / 0 | 0.17 | 0.13 | -1296 / -288 |  |
| ll_struct_restore | 12680 | 2200 | 192/66560 | 73568/196608 | list 2, struct 32000B, string 1000, range 1 | 0 / 0 | 0.16 | 0.11 | -532 / -152 |  |
| ll_sum_restore | 12744 | 2532 | 160912/260400 | 433632/524288 | list 3, struct 28072B, string 1000, dict 1, range 1 | 0 / 0 | 0.18 | 0.15 | -788 / +288 |  |
| macro_arg_stdin_loop | - | - | - | - | - | - | - | - | - | skipped: reads stdin |
| nested_index_callee | 13676 | 2280 | 88/66560 | 3312/65536 | list 41, struct 1312B, string 1 | 0 / 0 | 0.00 | 0.00 | -1632 / +36 |  |
| nested_inner_rewind | 12636 | 2216 | 10232/77152 | 31904/131072 | list 1, string 100, dict 1, range 2 | 0 / 0 | 0.16 | 0.16 | -1180 / +168 |  |
| nested_str_calls | 12872 | 2260 | 88/66560 | 1312/65536 | string 80 | 0 / 0 | 0.00 | 0.00 | -764 / +224 |  |
| read_chunk_stdin | - | - | - | - | - | - | - | - | - | skipped: reads stdin |
| recv_loop | 16804 | 6668 | 160/132096 | 176/65536 | string 3, range 1, future 1 | 0 / 0 | 0.05 | 0.03 | -524 / +240 |  |
| select_loop | 16384 | 3612 | 168/132096 | 0/0 | future 1 | 0 / 0 | 0.67 | 0.30 | -424 / +288 |  |
| self_call_loop | 12964 | 2268 | 1832/66560 | 2400/65536 | string 30, range 10 | 0 / 0 | 0.32 | 0.25 | -352 / +164 |  |
| served_churn | 13604 | 2964 | 264/66560 | 48352/131072 | list 1, string 1000, range 1 | 0 / 0 | 0.73 | 0.66 | +252 / +204 |  |
| served_grow_1m | 118992 | 108772 | 352/66560 | 0/0 | range 1 | 0 / 0 | 2.51 | 2.27 | +376 / +220 |  |
| served_overwrite_10m | 13140 | 3492 | 256/66560 | 564928/655360 | list 2, string 11000, range 1 | 0 / 0 | 4.80 | 3.79 | -648 / +176 |  |
| shared_dict_str_keys | 13296 | 3880 | 152/66560 | 128/65536 | string 2, range 1 | 0 / 0 | 0.29 | 0.24 | -1152 / -208 |  |
| spawn_await_loop | 16348 | 4064 | 168/132096 | 0/0 | future 1 | 0 / 0 | 1.54 | 0.62 | -492 / +360 |  |
| spawn_await_str_loop | 16236 | 4004 | 168/132096 | 128/66560 | string 2, future 1 | 0 / 0 | 1.89 | 0.99 | -672 / +40 |  |
| spawn_copy_mut_call | 15012 | 2788 | 240/132096 | 360448/619264 | list 3, range 1, future 1 | 0 / 0 | 0.97 | 0.06 | -964 / -28 |  |
| stdin_read_twice | - | - | - | - | - | - | - | - | - | skipped: reads stdin |
| stdin_redirect | - | - | - | - | - | - | - | - | - | skipped: reads stdin |
| stdout_redirect_fds | 15200 | 2752 | 632/66560 | 357120/458752 | list 1, string 10005, range 1 | 0 / 0 | 0.01 | 0.00 | +36 / +168 |  |
| stdout_slot_loop | 12732 | 2268 | 160/66560 | 336/65536 | string 3, range 1 | 0 / 0 | 0.21 | 0.17 | -692 / +100 |  |
| str_append_loop | 22328 | 7120 | 264/66560 | 5559256/5816280 | string 200000 | 0 / 0 | 0.02 | 0.00 | -500 / +220 |  |
| str_loop | 12872 | 2260 | 176/66560 | 240/65536 | string 4 | 0 / 0 | 0.26 | 0.20 | -800 / +224 |  |
| struct_cells_1m | 83708 | 57312 | 232/66560 | 56448232/56623104 | list 1, struct 64000000B | 0 / 0 | 0.20 | 0.03 | -772 / +288 |  |
| struct_chan_inflight_1m | 112688 | 759688 | 160/132096 | 32/512065536 | struct 48B, range 1, future 1 | 0 / 0 | 0.18 | 0.33 | -407784 / +15276 |  |
| struct_slots_1m | 52104 | 25756 | 168/66560 | 24454112/24576000 | list 1, struct 32000000B | 0 / 0 | 0.13 | 0.01 | -204 / +100 |  |
| svg_render_10k | 95096 | 40864 | 160000/394240 | 37675219/38533290 | list 80014, struct 6263664B, string 289416, dict 2, set 5 | 0 / 0 | 0.52 | 0.09 | n/a / n/a |  |
| svg_render_10k_vm | 95296 | 40948 | 160000/394240 | 37675219/38533290 | list 80014, struct 6263664B, string 289416, dict 2, set 5 | 0 / 0 | 0.69 | 0.10 | n/a / n/a |  |
| tls_write_loop | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| tuple_pairs | 40880 | 10204 | 168/66560 | 8562704/8650752 | list 200001 | 0 / 0 | 0.04 | 0.00 | -160 / +292 |  |
| xml_parse_10m | 316648 | 225768 | 1600016/24563968 | - | list 500021, struct 35338312B, string 1200009, dict 1, range 1 | 0 / 0 | 4.23 | 1.20 | n/a / n/a |  |
| xml_parse_10m_vm | 316068 | 225292 | 1600016/24563968 | - | list 500021, struct 35338312B, string 1200009, dict 1, range 1 | 0 / 0 | 3.47 | 1.10 | n/a / n/a |  |
| xml_stream_100m | 35376 | 3572 | 1544/67840 | 271994/1312056 | list 17, struct 1024B, string 304, dict 1 | timeout / 0 | 38.87 | 12.22 | n/a / n/a |  |
| xml_stream_10m | 34992 | 3052 | 1512/67840 | 264216/786474 | list 17, struct 1024B, string 18, dict 1 | 0 / 0 | 3.97 | 1.27 | n/a / n/a |  |
| xml_stream_2m_vm | 35196 | 3284 | 1512/67840 | 264176/786474 | list 17, struct 1024B, string 18, dict 1 | 0 / 0 | 0.85 | 0.25 | n/a / n/a |  |
| xml_write_100m | 34724 | 2548 | 1080/67840 | 72557/265216 | list 21, struct 568B, string 59, dict 1 | timeout / 0 | 20.94 | 7.07 | n/a / n/a |  |

Machine form: `memory-20261219T053155Z.tsv`; per-program stats-run stderr under `raw/memory-20261219T053155Z/`.

## latency

Status: ok, 227s.

Full output: [`latency-20261219T061837Z.md`](latency-20261219T061837Z.md)

| Field | Value |
|---|---|
| Slice budget | 50 ms (VELO_CONFIG_SLICE_BUDGET_NS) |

Percentiles are log2-bucket upper bounds clamped to the exact max
(overstate by under 2x). Slice = one `run_fn` call; wait = enqueue to
dispatch. A report, not a gate. Probe jitter and the delta column are
pass 2. Raw numbers: `latency-20261219T061837Z.tsv`.

| Program | Backend | Status | Slice p50 | p99 | max | Over budget | Wait p50 | p99 | max |
|---|---|---|---|---|---|---|---|---|---|
| examples/ack.velo | vm | ok | 2.0 us | 78.6 us | 78.6 us | 0 | - | - | - |
| examples/ack.velo | native | ok | 7.1 us | 7.1 us | 7.1 us | 0 | - | - | - |
| examples/align.velo | vm | ok | 4.1 us | 23.2 us | 23.2 us | 0 | 1.0 us | 1.1 us | 1.1 us |
| examples/align.velo | native | ok | 2.0 us | 6.3 us | 6.3 us | 0 | 1.0 us | 1.5 us | 1.5 us |
| examples/arithmetic.velo | vm | ok | 4.1 us | 16.1 us | 16.1 us | 0 | - | - | - |
| examples/arithmetic.velo | native | ok | 990 ns | 990 ns | 990 ns | 0 | - | - | - |
| examples/array.velo | vm | ok | 4.1 us | 44.4 us | 44.4 us | 0 | - | - | - |
| examples/array.velo | native | ok | 18.3 us | 18.3 us | 18.3 us | 0 | - | - | - |
| examples/array_cross_container.velo | vm | ok | 2.0 us | 27.1 us | 27.1 us | 0 | 128 ns | 2.1 us | 2.1 us |
| examples/array_cross_container.velo | native | ok | 1.0 us | 11.8 us | 11.8 us | 0 | 256 ns | 1.5 us | 1.5 us |
| examples/array_cross_region.velo | vm | ok | 4.1 us | 23.9 us | 23.9 us | 0 | 128 ns | 1.2 us | 1.2 us |
| examples/array_cross_region.velo | native | ok | 1.0 us | 6.1 us | 6.1 us | 0 | 128 ns | 1.3 us | 1.3 us |
| examples/array_iteration.velo | vm | ok | 4.1 us | 34.7 us | 34.7 us | 0 | - | - | - |
| examples/array_iteration.velo | native | ok | 16.8 us | 16.8 us | 16.8 us | 0 | - | - | - |
| examples/async_await_loop.velo | vm | ok | 512 ns | 8.2 us | 15.4 us | 0 | 128 ns | 1.0 us | 1.5 us |
| examples/async_await_loop.velo | native | ok | 256 ns | 1.0 us | 4.4 us | 0 | 128 ns | 970 ns | 970 ns |
| examples/async_await_reread.velo | vm | ok | 8.2 us | 15.6 us | 15.6 us | 0 | 1.9 us | 1.9 us | 1.9 us |
| examples/async_await_reread.velo | native | ok | 2.0 us | 4.1 us | 4.1 us | 0 | 900 ns | 900 ns | 900 ns |
| examples/async_await_scalar.velo | vm | ok | 8.2 us | 19.8 us | 19.8 us | 0 | 256 ns | 1.9 us | 1.9 us |
| examples/async_await_scalar.velo | native | ok | 512 ns | 4.5 us | 4.5 us | 0 | 256 ns | 1.2 us | 1.2 us |
| examples/async_await_string.velo | vm | ok | 8.2 us | 14.6 us | 14.6 us | 0 | 1.6 us | 1.6 us | 1.6 us |
| examples/async_await_string.velo | native | ok | 4.1 us | 7.1 us | 7.1 us | 0 | 512 ns | 3.6 us | 3.6 us |
| examples/async_bare_container.velo | vm | ok | 8.2 us | 21.9 us | 21.9 us | 0 | 1.3 us | 1.3 us | 1.3 us |
| examples/async_bare_container.velo | native | ok | 4.1 us | 8.1 us | 8.1 us | 0 | 512 ns | 1.5 us | 1.5 us |
| examples/async_bare_list.velo | vm | ok | 8.2 us | 26.6 us | 26.6 us | 0 | 1.0 us | 1.9 us | 1.9 us |
| examples/async_bare_list.velo | native | ok | 1.0 us | 7.1 us | 7.1 us | 0 | 512 ns | 1.7 us | 1.7 us |
| examples/async_bare_struct_containers.velo | vm | ok | 4.1 us | 21.1 us | 21.1 us | 0 | 256 ns | 1.6 us | 1.6 us |
| examples/async_bare_struct_containers.velo | native | ok | 2.0 us | 7.7 us | 7.7 us | 0 | 256 ns | 2.8 us | 2.8 us |
| examples/async_file.velo | vm | ok | 16.4 us | 49.4 us | 49.4 us | 0 | - | - | - |
| examples/async_file.velo | native | ok | 4.1 us | 53.6 us | 53.6 us | 0 | - | - | - |
| examples/async_grandchild_byref_arg.velo | vm | ok | 4.1 us | 24.1 us | 24.1 us | 0 | 512 ns | 3.5 us | 3.5 us |
| examples/async_grandchild_byref_arg.velo | native | ok | 1.0 us | 7.1 us | 7.1 us | 0 | 256 ns | 2.0 us | 2.0 us |
| examples/async_grandchildren.velo | vm | ok | 4.1 us | 18.0 us | 18.0 us | 0 | 256 ns | 1.5 us | 1.5 us |
| examples/async_grandchildren.velo | native | ok | 1.0 us | 4.3 us | 4.3 us | 0 | 1.0 us | 3.8 us | 3.8 us |
| examples/async_guard.velo | vm | ok | 8.2 us | 11.7 us | 11.7 us | 0 | - | - | - |
| examples/async_guard.velo | native | ok | 512 ns | 2.8 us | 2.8 us | 0 | - | - | - |
| examples/async_match_collection.velo | vm | ok | 8.2 us | 10.3 us | 10.3 us | 0 | - | - | - |
| examples/async_match_collection.velo | native | ok | 3.1 us | 3.1 us | 3.1 us | 0 | - | - | - |
| examples/async_math.velo | vm | ok | 2.0 us | 9.8 us | 9.8 us | 0 | - | - | - |
| examples/async_math.velo | native | ok | 512 ns | 3.8 us | 3.8 us | 0 | - | - | - |
| examples/async_method.velo | vm | ok | 15.6 us | 15.6 us | 15.6 us | 0 | - | - | - |
| examples/async_method.velo | native | ok | 512 ns | 4.2 us | 4.2 us | 0 | 512 ns | 1.4 us | 1.4 us |
| examples/async_nested_domains.velo | vm | ok | 2.0 us | 22.6 us | 22.6 us | 0 | 8.2 us | 8.5 us | 8.5 us |
| examples/async_nested_domains.velo | native | ok | 128 ns | 5.6 us | 5.6 us | 0 | 1.9 us | 1.9 us | 1.9 us |
| examples/async_range.velo | vm | ok | 4.1 us | 7.2 us | 7.2 us | 0 | - | - | - |
| examples/async_range.velo | native | ok | 256 ns | 1.3 us | 1.3 us | 0 | - | - | - |
| examples/async_struct.velo | vm | ok | 4.1 us | 10.5 us | 10.5 us | 0 | - | - | - |
| examples/async_struct.velo | native | ok | 128 ns | 2.6 us | 2.6 us | 0 | - | - | - |
| examples/async_struct_boundary.velo | vm | ok | 4.1 us | 18.6 us | 18.6 us | 0 | 1.8 us | 1.8 us | 1.8 us |
| examples/async_struct_boundary.velo | native | ok | 4.1 us | 6.8 us | 6.8 us | 0 | 512 ns | 2.8 us | 2.8 us |
| examples/async_struct_container.velo | vm | ok | 8.2 us | 18.2 us | 18.2 us | 0 | 1.2 us | 1.2 us | 1.2 us |
| examples/async_struct_container.velo | native | ok | 4.1 us | 6.3 us | 6.3 us | 0 | 512 ns | 1.6 us | 1.6 us |
| examples/async_struct_dict.velo | vm | ok | 8.2 us | 21.1 us | 21.1 us | 0 | 1.3 us | 1.3 us | 1.3 us |
| examples/async_struct_dict.velo | native | ok | 2.0 us | 7.9 us | 7.9 us | 0 | 512 ns | 1.4 us | 1.4 us |
| examples/async_struct_graph.velo | vm | ok | 4.1 us | 21.5 us | 21.5 us | 0 | 1.0 us | 1.4 us | 1.4 us |
| examples/async_struct_graph.velo | native | ok | 2.0 us | 5.5 us | 5.5 us | 0 | 512 ns | 2.2 us | 2.2 us |
| examples/async_struct_list.velo | vm | ok | 8.2 us | 19.0 us | 19.0 us | 0 | 1.2 us | 1.2 us | 1.2 us |
| examples/async_struct_list.velo | native | ok | 2.0 us | 3.9 us | 3.9 us | 0 | 512 ns | 2.2 us | 2.2 us |
| examples/async_struct_str.velo | vm | ok | 8.2 us | 19.2 us | 19.2 us | 0 | 1.0 us | 1.3 us | 1.3 us |
| examples/async_struct_str.velo | native | ok | 2.0 us | 4.9 us | 4.9 us | 0 | 512 ns | 2.1 us | 2.1 us |
| examples/async_struct_tree.velo | vm | ok | 4.1 us | 24.1 us | 24.1 us | 0 | 1.0 us | 1.2 us | 1.2 us |
| examples/async_struct_tree.velo | native | ok | 1.0 us | 6.2 us | 6.2 us | 0 | 512 ns | 1.5 us | 1.5 us |
| examples/async_tally.velo | vm | ok | 512 ns | 9.8 us | 9.8 us | 0 | - | - | - |
| examples/async_tally.velo | native | ok | 256 ns | 3.3 us | 3.3 us | 0 | - | - | - |
| examples/autograd_basic.velo | vm | ok | 4.1 us | 26.3 us | 26.3 us | 0 | - | - | - |
| examples/autograd_basic.velo | native | ok | 11.8 us | 11.8 us | 11.8 us | 0 | - | - | - |
| examples/axis_reductions.velo | vm | ok | 4.1 us | 54.9 us | 54.9 us | 0 | - | - | - |
| examples/axis_reductions.velo | native | ok | 25.5 us | 25.5 us | 25.5 us | 0 | - | - | - |
| examples/binary_trees.velo | vm | ok | 4.1 us | 83.5 us | 83.5 us | 0 | - | - | - |
| examples/binary_trees.velo | native | ok | 13.8 us | 13.8 us | 13.8 us | 0 | - | - | - |
| examples/bits.velo | vm | ok | 8.2 us | 28.7 us | 28.7 us | 0 | - | - | - |
| examples/bits.velo | native | ok | 8.2 us | 8.2 us | 8.2 us | 0 | - | - | - |
| examples/booleans.velo | vm | ok | 2.0 us | 14.0 us | 14.0 us | 0 | - | - | - |
| examples/booleans.velo | native | ok | 180 ns | 180 ns | 180 ns | 0 | - | - | - |
| examples/bubblesort.velo | vm | ok | 4.1 us | 76.8 us | 76.8 us | 0 | - | - | - |
| examples/bubblesort.velo | native | ok | 17.6 us | 17.6 us | 17.6 us | 0 | - | - | - |
| examples/bytes_basics.velo | vm | ok | 4.1 us | 32.8 us | 32.8 us | 0 | - | - | - |
| examples/bytes_basics.velo | native | ok | 8.0 us | 8.0 us | 8.0 us | 0 | - | - | - |
| examples/calc_flat.velo | vm | ok | 4.1 us | 251.5 ms | 251.5 ms | 1 | - | - | - |
| examples/calc_flat.velo | native | ok | 97.1 ms | 97.1 ms | 97.1 ms | 1 | - | - | - |
| examples/chan_bounded.velo | vm | ok | 4.1 us | 18.6 us | 18.6 us | 0 | 4.1 us | 6.4 us | 6.4 us |
| examples/chan_bounded.velo | native | ok | 1.0 us | 4.7 us | 4.7 us | 0 | 1.0 us | 1.6 us | 1.6 us |
| examples/chan_close.velo | vm | ok | 2.0 us | 18.3 us | 18.3 us | 0 | - | - | - |
| examples/chan_close.velo | native | ok | 1.8 us | 1.8 us | 1.8 us | 0 | - | - | - |
| examples/chan_domain_match.velo | vm | ok | 4.1 us | 19.2 us | 19.2 us | 0 | 2.0 us | 2.1 us | 2.1 us |
| examples/chan_domain_match.velo | native | ok | 2.0 us | 5.4 us | 5.4 us | 0 | 512 ns | 1.4 us | 1.4 us |
| examples/chan_forwarder.velo | vm | ok | 4.1 us | 35.1 us | 35.1 us | 0 | 8.2 us | 22.6 us | 22.6 us |
| examples/chan_forwarder.velo | native | ok | 1.0 us | 4.0 us | 4.0 us | 0 | 2.0 us | 6.5 us | 6.5 us |
| examples/chan_owner_backpressure.velo | vm | ok | 1.0 us | 24.2 us | 24.2 us | 0 | 512 ns | 10.4 us | 10.4 us |
| examples/chan_owner_backpressure.velo | native | ok | 512 ns | 5.4 us | 5.4 us | 0 | 256 ns | 1.8 us | 1.8 us |
| examples/chan_owner_feeds.velo | vm | ok | 4.1 us | 17.6 us | 17.6 us | 0 | 2.0 us | 3.0 us | 3.0 us |
| examples/chan_owner_feeds.velo | native | ok | 2.0 us | 4.5 us | 4.5 us | 0 | 1.0 us | 2.1 us | 2.1 us |
| examples/chan_owner_recv.velo | vm | ok | 4.1 us | 23.9 us | 23.9 us | 0 | 8.2 us | 11.4 us | 11.4 us |
| examples/chan_owner_recv.velo | native | ok | 1.0 us | 4.6 us | 4.6 us | 0 | 4.1 us | 4.4 us | 4.4 us |
| examples/chan_producer_branches.velo | vm | ok | 4.1 us | 18.3 us | 18.3 us | 0 | 4.1 us | 8.6 us | 8.6 us |
| examples/chan_producer_branches.velo | native | ok | 2.0 us | 4.5 us | 4.5 us | 0 | 1.8 us | 1.8 us | 1.8 us |
| examples/chan_recv_byref.velo | vm | ok | 4.1 us | 18.2 us | 18.2 us | 0 | 4.1 us | 9.5 us | 9.5 us |
| examples/chan_recv_byref.velo | native | ok | 2.0 us | 3.9 us | 3.9 us | 0 | 2.0 us | 2.5 us | 2.5 us |
| examples/chan_sync_helper.velo | vm | ok | 4.1 us | 19.4 us | 19.4 us | 0 | 2.0 us | 5.5 us | 5.5 us |
| examples/chan_sync_helper.velo | native | ok | 1.0 us | 4.9 us | 4.9 us | 0 | 1.0 us | 1.0 us | 1.0 us |
| examples/chan_two_consumers.velo | vm | ok | 4.1 us | 26.3 us | 26.3 us | 0 | 14.9 us | 14.9 us | 14.9 us |
| examples/chan_two_consumers.velo | native | ok | 256 ns | 5.2 us | 5.2 us | 0 | 2.0 us | 3.2 us | 3.2 us |
| examples/channels.velo | vm | ok | 4.1 us | 22.9 us | 22.9 us | 0 | 8.2 us | 15.3 us | 15.3 us |
| examples/channels.velo | native | ok | 1.0 us | 4.6 us | 4.6 us | 0 | 2.0 us | 4.2 us | 4.2 us |
| examples/char_result.velo | vm | ok | 4.1 us | 18.4 us | 18.4 us | 0 | - | - | - |
| examples/char_result.velo | native | ok | 300 ns | 300 ns | 300 ns | 0 | - | - | - |
| examples/chart_page.velo | vm | ok | 4.1 us | 1.6 ms | 1.6 ms | 0 | - | - | - |
| examples/chart_page.velo | native | ok | 547.7 us | 547.7 us | 547.7 us | 0 | - | - | - |
| examples/chart_svg.velo | vm | ok | 4.1 us | 1.0 ms | 1.0 ms | 0 | - | - | - |
| examples/chart_svg.velo | native | ok | 274.7 us | 274.7 us | 274.7 us | 0 | - | - | - |
| examples/closures.velo | vm | ok | 4.1 us | 24.9 us | 24.9 us | 0 | - | - | - |
| examples/closures.velo | native | ok | 6.7 us | 6.7 us | 6.7 us | 0 | - | - | - |
| examples/command_args.velo | vm | ok | 4.1 us | 23.4 us | 23.4 us | 0 | - | - | - |
| examples/command_args.velo | native | ok | 2.5 us | 2.5 us | 2.5 us | 0 | - | - | - |
| examples/command_dispatch.velo | vm | ok | 8.2 us | 8.8 us | 8.8 us | 0 | - | - | - |
| examples/command_dispatch.velo | native | ok | 512 ns | 2.0 us | 2.0 us | 0 | - | - | - |
| examples/compile_reflection.velo | vm | ok | 4.1 us | 27.6 us | 27.6 us | 0 | - | - | - |
| examples/compile_reflection.velo | native | ok | 4.2 us | 4.2 us | 4.2 us | 0 | - | - | - |
| examples/comprehension_iterables.velo | vm | ok | 8.2 us | 25.2 us | 25.2 us | 0 | - | - | - |
| examples/comprehension_iterables.velo | native | ok | 4.4 us | 4.4 us | 4.4 us | 0 | - | - | - |
| examples/comprehensions.velo | vm | ok | 2.0 us | 24.0 us | 24.0 us | 0 | - | - | - |
| examples/comprehensions.velo | native | ok | 7.9 us | 7.9 us | 7.9 us | 0 | - | - | - |
| examples/concurrency.velo | vm | ok | 2.0 us | 17.5 us | 17.5 us | 0 | 4.1 us | 12.2 us | 12.2 us |
| examples/concurrency.velo | native | ok | 128 ns | 4.9 us | 4.9 us | 0 | 1.0 us | 1.3 us | 1.3 us |
| examples/const_generics.velo | vm | ok | 4.1 us | 26.9 us | 26.9 us | 0 | - | - | - |
| examples/const_generics.velo | native | ok | 5.9 us | 5.9 us | 5.9 us | 0 | - | - | - |
| examples/const_tables.velo | vm | ok | 4.1 us | 27.7 us | 27.7 us | 0 | - | - | - |
| examples/const_tables.velo | native | ok | 7.6 us | 7.6 us | 7.6 us | 0 | - | - | - |
| examples/control_flow.velo | vm | ok | 4.1 us | 17.5 us | 17.5 us | 0 | - | - | - |
| examples/control_flow.velo | native | ok | 210 ns | 210 ns | 210 ns | 0 | - | - | - |
| examples/coop_for.velo | vm | ok | 31.1 us | 31.1 us | 31.1 us | 0 | - | - | - |
| examples/coop_for.velo | native | ok | 2.0 us | 2.1 us | 2.1 us | 0 | - | - | - |
| examples/coop_for_list.velo | vm | ok | 32.8 us | 106.2 us | 106.2 us | 0 | - | - | - |
| examples/coop_for_list.velo | native | ok | 4.1 us | 13.4 us | 13.4 us | 0 | - | - | - |
| examples/coop_index_scan.velo | vm | ok | 4.1 us | 18.1 us | 18.1 us | 0 | - | - | - |
| examples/coop_index_scan.velo | native | ok | 2.3 us | 2.3 us | 2.3 us | 0 | - | - | - |
| examples/coop_loop.velo | vm | ok | 32.8 us | 37.1 us | 37.1 us | 0 | - | - | - |
| examples/coop_loop.velo | native | ok | 3.0 us | 3.0 us | 3.0 us | 0 | - | - | - |
| examples/coop_scan.velo | vm | ok | 4.1 us | 14.8 us | 14.8 us | 0 | - | - | - |
| examples/coop_scan.velo | native | ok | 2.6 us | 2.6 us | 2.6 us | 0 | - | - | - |
| examples/coop_search.velo | vm | ok | 4.1 us | 18.3 us | 18.3 us | 0 | - | - | - |
| examples/coop_search.velo | native | ok | 620 ns | 620 ns | 620 ns | 0 | - | - | - |
| examples/coop_set.velo | vm | ok | 4.1 us | 19.3 us | 19.3 us | 0 | - | - | - |
| examples/coop_set.velo | native | ok | 4.4 us | 4.4 us | 4.4 us | 0 | - | - | - |
| examples/copy_on_write.velo | vm | ok | 4.1 us | 20.6 us | 20.6 us | 0 | 1.2 us | 1.2 us | 1.2 us |
| examples/copy_on_write.velo | native | ok | 4.1 us | 5.4 us | 5.4 us | 0 | 512 ns | 1.5 us | 1.5 us |
| examples/cuda_hello.velo | vm | ok | 4.1 us | 607.6 ms | 607.6 ms | 1 | - | - | - |
| examples/cuda_hello.velo | native | ok | 191.2 ms | 191.2 ms | 191.2 ms | 1 | - | - | - |
| examples/dataflow.velo | vm | ok | 4.1 us | 17.7 us | 17.7 us | 0 | 4.1 us | 10.9 us | 10.9 us |
| examples/dataflow.velo | native | ok | 256 ns | 4.6 us | 4.6 us | 0 | 1.0 us | 3.4 us | 3.4 us |
| examples/datasets_demo.velo | vm | ok | 8.2 us | 36.3 us | 36.3 us | 0 | - | - | - |
| examples/datasets_demo.velo | native | ok | 6.8 us | 6.8 us | 6.8 us | 0 | - | - | - |
| examples/datetime.velo | vm | ok | 8.2 us | 46.2 us | 46.2 us | 0 | - | - | - |
| examples/datetime.velo | native | ok | 14.1 us | 14.1 us | 14.1 us | 0 | - | - | - |
| examples/default_args.velo | vm | ok | 4.1 us | 29.6 us | 29.6 us | 0 | - | - | - |
| examples/default_args.velo | native | ok | 6.0 us | 6.0 us | 6.0 us | 0 | - | - | - |
| examples/deferred_gate.velo | vm | ok | 4.1 us | 24.9 us | 24.9 us | 0 | 1.0 us | 10.0 ms | 10.0 ms |
| examples/deferred_gate.velo | native | ok | 1.0 us | 8.9 us | 8.9 us | 0 | 512 ns | 10.0 ms | 10.0 ms |
| examples/derive.velo | vm | ok | 4.1 us | 27.6 us | 27.6 us | 0 | - | - | - |
| examples/derive.velo | native | ok | 7.8 us | 7.8 us | 7.8 us | 0 | - | - | - |
| examples/derive_iter.velo | vm | ok | 4.1 us | 63.3 us | 63.3 us | 0 | - | - | - |
| examples/derive_iter.velo | native | ok | 18.3 us | 18.3 us | 18.3 us | 0 | - | - | - |
| examples/derive_name.velo | vm | ok | 4.1 us | 21.8 us | 21.8 us | 0 | - | - | - |
| examples/derive_name.velo | native | ok | 4.5 us | 4.5 us | 4.5 us | 0 | - | - | - |
| examples/dict_compare.velo | vm | ok | 4.1 us | 24.6 us | 24.6 us | 0 | - | - | - |
| examples/dict_compare.velo | native | ok | 4.7 us | 4.7 us | 4.7 us | 0 | - | - | - |
| examples/dict_int_match.velo | vm | ok | 4.1 us | 21.0 us | 21.0 us | 0 | - | - | - |
| examples/dict_int_match.velo | native | ok | 3.6 us | 3.6 us | 3.6 us | 0 | - | - | - |
| examples/dict_int_mutate.velo | vm | ok | 4.1 us | 22.8 us | 22.8 us | 0 | - | - | - |
| examples/dict_int_mutate.velo | native | ok | 3.1 us | 3.1 us | 3.1 us | 0 | - | - | - |
| examples/dicts.velo | vm | ok | 4.1 us | 22.9 us | 22.9 us | 0 | - | - | - |
| examples/dicts.velo | native | ok | 4.4 us | 4.4 us | 4.4 us | 0 | - | - | - |
| examples/domain_deadline.velo | vm | ok | 4.1 us | 17.5 us | 17.5 us | 0 | 1.0 us | 2.8 us | 2.8 us |
| examples/domain_deadline.velo | native | ok | 1.0 us | 4.8 us | 4.8 us | 0 | 1.8 us | 1.8 us | 1.8 us |
| examples/domain_escape_error.velo | vm | ok | 8.2 us | 22.7 us | 22.7 us | 0 | 2.0 us | 3.3 us | 3.3 us |
| examples/domain_escape_error.velo | native | ok | 4.1 us | 10.6 us | 10.6 us | 0 | 1.0 us | 2.8 us | 2.8 us |
| examples/domain_in_loop.velo | vm | ok | 2.0 us | 17.8 us | 17.8 us | 0 | 128 ns | 1.5 us | 1.5 us |
| examples/domain_in_loop.velo | native | ok | 512 ns | 7.0 us | 7.0 us | 0 | 128 ns | 1.2 us | 1.2 us |
| examples/domain_sleep.velo | vm | ok | 4.1 us | 19.9 us | 19.9 us | 0 | 512 ns | 1.2 us | 1.2 us |
| examples/domain_sleep.velo | native | ok | 2.0 us | 5.9 us | 5.9 us | 0 | 512 ns | 830 ns | 830 ns |
| examples/dotted.velo | vm | ok | 2.0 us | 18.2 us | 18.2 us | 0 | - | - | - |
| examples/dotted.velo | native | ok | 2.6 us | 2.6 us | 2.6 us | 0 | - | - | - |
| examples/double_buffer.velo | vm | ok | 2.0 us | 17.9 us | 17.9 us | 0 | 2.0 us | 10.4 us | 10.4 us |
| examples/double_buffer.velo | native | ok | 1.0 us | 5.9 us | 5.9 us | 0 | 1.0 us | 5.2 us | 5.2 us |
| examples/elementwise_kernels.velo | vm | ok | 4.1 us | 40.6 us | 40.6 us | 0 | - | - | - |
| examples/elementwise_kernels.velo | native | ok | 28.6 us | 28.6 us | 28.6 us | 0 | - | - | - |
| examples/entry_fallible_str_faults.velo | vm | ok | 4.1 us | 27.0 us | 27.0 us | 0 | - | - | - |
| examples/entry_fallible_str_faults.velo | native | ok | 4.5 us | 4.5 us | 4.5 us | 0 | - | - | - |
| examples/entry_none_result.velo | vm | ok | 2.0 us | 18.0 us | 18.0 us | 0 | - | - | - |
| examples/entry_none_result.velo | native | ok | 3.2 us | 3.2 us | 3.2 us | 0 | - | - | - |
| examples/enum_main.velo | vm | ok | 4.1 us | 15.8 us | 15.8 us | 0 | - | - | - |
| examples/enum_main.velo | native | ok | 120 ns | 120 ns | 120 ns | 0 | - | - | - |
| examples/enums.velo | vm | ok | 4.1 us | 14.8 us | 14.8 us | 0 | - | - | - |
| examples/enums.velo | native | ok | 130 ns | 130 ns | 130 ns | 0 | - | - | - |
| examples/errors.velo | vm | ok | 8.2 us | 23.0 us | 23.0 us | 0 | - | - | - |
| examples/errors.velo | native | ok | 5.3 us | 5.3 us | 5.3 us | 0 | - | - | - |
| examples/escape_join.velo | vm | ok | 8.2 us | 17.0 us | 17.0 us | 0 | 2.0 us | 11.2 us | 11.2 us |
| examples/escape_join.velo | native | ok | 2.0 us | 6.4 us | 6.4 us | 0 | 1.0 us | 2.5 us | 2.5 us |
| examples/expr_tree.velo | vm | ok | 4.1 us | 22.3 us | 22.3 us | 0 | - | - | - |
| examples/expr_tree.velo | native | ok | 1.7 us | 1.7 us | 1.7 us | 0 | - | - | - |
| examples/extern_bool.velo | vm | ok | 4.1 us | 29.0 us | 29.0 us | 0 | - | - | - |
| examples/extern_bool.velo | native | ok | 6.8 us | 6.8 us | 6.8 us | 0 | - | - | - |
| examples/extern_out.velo | vm | ok | 4.1 us | 27.3 us | 27.3 us | 0 | - | - | - |
| examples/extern_out.velo | native | ok | 2.6 us | 2.6 us | 2.6 us | 0 | - | - | - |
| examples/extern_view.velo | vm | ok | 4.1 us | 30.9 us | 30.9 us | 0 | - | - | - |
| examples/extern_view.velo | native | ok | 5.1 us | 5.1 us | 5.1 us | 0 | - | - | - |
| examples/fallible_generator.velo | vm | ok | 8.2 us | 33.4 us | 33.4 us | 0 | - | - | - |
| examples/fallible_generator.velo | native | ok | 3.8 us | 3.8 us | 3.8 us | 0 | - | - | - |
| examples/fallible_tuple.velo | vm | ok | 4.1 us | 23.1 us | 23.1 us | 0 | 256 ns | 1.7 us | 1.7 us |
| examples/fallible_tuple.velo | native | ok | 2.0 us | 5.3 us | 5.3 us | 0 | 256 ns | 1.5 us | 1.5 us |
| examples/fanout.velo | vm | ok | 512 ns | 20.0 us | 20.0 us | 0 | 128 ns | 1.1 us | 1.1 us |
| examples/fanout.velo | native | ok | 256 ns | 10.5 us | 10.5 us | 0 | 128 ns | 1.2 us | 1.2 us |
| examples/fanout_list.velo | vm | ok | 2.0 us | 16.1 us | 16.1 us | 0 | 128 ns | 1.3 us | 1.3 us |
| examples/fanout_list.velo | native | ok | 512 ns | 5.5 us | 5.5 us | 0 | 128 ns | 1.3 us | 1.3 us |
| examples/field_defaults.velo | vm | ok | 4.1 us | 17.2 us | 17.2 us | 0 | - | - | - |
| examples/field_defaults.velo | native | ok | 1.9 us | 1.9 us | 1.9 us | 0 | - | - | - |
| examples/flags_enum.velo | vm | ok | 8.2 us | 17.0 us | 17.0 us | 0 | - | - | - |
| examples/flags_enum.velo | native | ok | 180 ns | 180 ns | 180 ns | 0 | - | - | - |
| examples/fs_seek.velo | vm | ok | 4.1 us | 68.1 us | 68.1 us | 0 | - | - | - |
| examples/fs_seek.velo | native | ok | 58.0 us | 58.0 us | 58.0 us | 0 | - | - | - |
| examples/function_value_tables.velo | vm | ok | 4.1 us | 37.6 us | 37.6 us | 0 | - | - | - |
| examples/function_value_tables.velo | native | ok | 15.1 us | 15.1 us | 15.1 us | 0 | - | - | - |
| examples/functions.velo | vm | ok | 4.1 us | 17.4 us | 17.4 us | 0 | - | - | - |
| examples/functions.velo | native | ok | 930 ns | 930 ns | 930 ns | 0 | - | - | - |
| examples/gather_sum.velo | vm | ok | 512 ns | 19.3 us | 19.3 us | 0 | 128 ns | 1.3 us | 1.3 us |
| examples/gather_sum.velo | native | ok | 256 ns | 5.3 us | 5.3 us | 0 | 128 ns | 870 ns | 870 ns |
| examples/generator_tasks.velo | vm | ok | 4.1 us | 26.2 us | 26.2 us | 0 | - | - | - |
| examples/generator_tasks.velo | native | ok | 3.8 us | 3.8 us | 3.8 us | 0 | - | - | - |
| examples/generic_struct_cross.velo | vm | ok | 4.1 us | 20.5 us | 20.5 us | 0 | 1.3 us | 1.3 us | 1.3 us |
| examples/generic_struct_cross.velo | native | ok | 4.1 us | 7.1 us | 7.1 us | 0 | 512 ns | 3.6 us | 3.6 us |
| examples/generic_struct_graph_cross.velo | vm | ok | 8.2 us | 21.3 us | 21.3 us | 0 | 1.3 us | 1.3 us | 1.3 us |
| examples/generic_struct_graph_cross.velo | native | ok | 512 ns | 5.5 us | 5.5 us | 0 | 512 ns | 1.8 us | 1.8 us |
| examples/generics.velo | vm | ok | 4.1 us | 20.7 us | 20.7 us | 0 | - | - | - |
| examples/generics.velo | native | ok | 2.4 us | 2.4 us | 2.4 us | 0 | - | - | - |
| examples/grad_descent.velo | vm | ok | 8.2 us | 212.0 us | 212.0 us | 0 | - | - | - |
| examples/grad_descent.velo | native | ok | 159.2 us | 159.2 us | 159.2 us | 0 | - | - | - |
| examples/image.velo | vm | ok | 4.1 us | 130.8 us | 130.8 us | 0 | - | - | - |
| examples/image.velo | native | ok | 23.6 us | 23.6 us | 23.6 us | 0 | - | - | - |
| examples/inline_await.velo | vm | ok | 1.0 us | 18.2 us | 18.2 us | 0 | 128 ns | 1.4 us | 1.4 us |
| examples/inline_await.velo | native | ok | 256 ns | 3.1 us | 3.1 us | 0 | 128 ns | 790 ns | 790 ns |
| examples/inventory.velo | vm | ok | 4.1 us | 100.3 us | 100.3 us | 0 | - | - | - |
| examples/inventory.velo | native | ok | 37.8 us | 37.8 us | 37.8 us | 0 | - | - | - |
| examples/lambda_in_async.velo | vm | ok | 8.2 us | 19.5 us | 19.5 us | 0 | 1.0 us | 1.3 us | 1.3 us |
| examples/lambda_in_async.velo | native | ok | 512 ns | 2.5 us | 2.5 us | 0 | 512 ns | 4.4 us | 4.4 us |
| examples/linked_list.velo | vm | ok | 4.1 us | 15.1 us | 15.1 us | 0 | - | - | - |
| examples/linked_list.velo | native | ok | 1.4 us | 1.4 us | 1.4 us | 0 | - | - | - |
| examples/list_of_sums.velo | vm | ok | 4.1 us | 22.4 us | 22.4 us | 0 | 1.0 us | 1.4 us | 1.4 us |
| examples/list_of_sums.velo | native | ok | 1.0 us | 7.6 us | 7.6 us | 0 | 512 ns | 1.4 us | 1.4 us |
| examples/list_str_compare.velo | vm | ok | 4.1 us | 20.8 us | 20.8 us | 0 | - | - | - |
| examples/list_str_compare.velo | native | ok | 2.0 us | 2.0 us | 2.0 us | 0 | - | - | - |
| examples/lists.velo | vm | ok | 2.0 us | 16.8 us | 16.8 us | 0 | - | - | - |
| examples/lists.velo | native | ok | 3.0 us | 3.0 us | 3.0 us | 0 | - | - | - |
| examples/logging_basics.velo | vm | ok | 2.0 us | 49.5 us | 49.5 us | 0 | - | - | - |
| examples/logging_basics.velo | native | ok | 25.8 us | 25.8 us | 25.8 us | 0 | - | - | - |
| examples/macro_item.velo | vm | ok | 4.1 us | 15.3 us | 15.3 us | 0 | - | - | - |
| examples/macro_item.velo | native | ok | 3.5 us | 3.5 us | 3.5 us | 0 | - | - | - |
| examples/macro_procedural.velo | vm | ok | 4.1 us | 15.5 us | 15.5 us | 0 | - | - | - |
| examples/macro_procedural.velo | native | ok | 5.3 us | 5.3 us | 5.3 us | 0 | - | - | - |
| examples/macro_template.velo | vm | ok | 4.1 us | 21.5 us | 21.5 us | 0 | - | - | - |
| examples/macro_template.velo | native | ok | 4.5 us | 4.5 us | 4.5 us | 0 | - | - | - |
| examples/mandelbrot.velo | vm | ok | 4.1 us | 557.2 us | 557.2 us | 0 | - | - | - |
| examples/mandelbrot.velo | native | ok | 70.8 us | 70.8 us | 70.8 us | 0 | - | - | - |
| examples/match_captures.velo | vm | ok | 4.1 us | 18.9 us | 18.9 us | 0 | - | - | - |
| examples/match_captures.velo | native | ok | 2.2 us | 2.2 us | 2.2 us | 0 | - | - | - |
| examples/match_park.velo | vm | ok | 8.2 us | 10.0 us | 10.0 us | 0 | - | - | - |
| examples/match_park.velo | native | ok | 128 ns | 950 ns | 950 ns | 0 | - | - | - |
| examples/match_strings.velo | vm | ok | 2.0 us | 18.6 us | 18.6 us | 0 | - | - | - |
| examples/match_strings.velo | native | ok | 3.0 us | 3.0 us | 3.0 us | 0 | - | - | - |
| examples/math.velo | vm | ok | 4.1 us | 24.5 us | 24.5 us | 0 | - | - | - |
| examples/math.velo | native | ok | 4.5 us | 4.5 us | 4.5 us | 0 | - | - | - |
| examples/matmul.velo | vm | ok | 8.2 us | 68.0 us | 68.0 us | 0 | - | - | - |
| examples/matmul.velo | native | ok | 38.6 us | 38.6 us | 38.6 us | 0 | - | - | - |
| examples/metal_hello.velo | vm | ok | 8.2 us | 28.4 us | 28.4 us | 0 | - | - | - |
| examples/metal_hello.velo | native | ok | 3.9 us | 3.9 us | 3.9 us | 0 | - | - | - |
| examples/mixed_native.velo | vm | ok | 4.1 us | 13.0 us | 13.0 us | 0 | - | - | - |
| examples/mixed_native.velo | native | ok | 512 ns | 4.6 us | 4.6 us | 0 | - | - | - |
| examples/model_roundtrip.velo | vm | ok | 4.1 us | 450.3 us | 450.3 us | 0 | - | - | - |
| examples/model_roundtrip.velo | native | ok | 149.4 us | 149.4 us | 149.4 us | 0 | - | - | - |
| examples/multi_generic_struct_cross.velo | vm | ok | 8.2 us | 20.8 us | 20.8 us | 0 | 1.3 us | 1.3 us | 1.3 us |
| examples/multi_generic_struct_cross.velo | native | ok | 2.0 us | 4.8 us | 4.8 us | 0 | 512 ns | 1.5 us | 1.5 us |
| examples/mutable_lists.velo | vm | ok | 4.1 us | 21.2 us | 21.2 us | 0 | - | - | - |
| examples/mutable_lists.velo | native | ok | 2.3 us | 2.3 us | 2.3 us | 0 | - | - | - |
| examples/named_loop_async.velo | vm | ok | 1.0 us | 15.0 us | 15.0 us | 0 | 128 ns | 1.0 us | 1.0 us |
| examples/named_loop_async.velo | native | ok | 1.0 us | 7.0 us | 7.0 us | 0 | 128 ns | 1.4 us | 1.4 us |
| examples/named_loop_sync.velo | vm | ok | 8.2 us | 95.3 us | 95.3 us | 0 | - | - | - |
| examples/named_loop_sync.velo | native | ok | 271.2 us | 271.2 us | 271.2 us | 0 | - | - | - |
| examples/nested_generic_box.velo | vm | ok | 4.1 us | 20.5 us | 20.5 us | 0 | - | - | - |
| examples/nested_generic_box.velo | native | ok | 5.8 us | 5.8 us | 5.8 us | 0 | - | - | - |
| examples/nested_generics.velo | vm | ok | 4.1 us | 25.3 us | 25.3 us | 0 | - | - | - |
| examples/nested_generics.velo | native | ok | 2.9 us | 2.9 us | 2.9 us | 0 | - | - | - |
| examples/nqueens.velo | vm | ok | 4.1 us | 2.3 ms | 2.3 ms | 0 | - | - | - |
| examples/nqueens.velo | native | ok | 503.4 us | 503.4 us | 503.4 us | 0 | - | - | - |
| examples/one_liners.velo | vm | ok | 4.1 us | 20.0 us | 20.0 us | 0 | - | - | - |
| examples/one_liners.velo | native | ok | 1.6 us | 1.6 us | 1.6 us | 0 | - | - | - |
| examples/opencl_hello.velo | vm | ok | 4.1 us | 420.3 ms | 420.3 ms | 1 | - | - | - |
| examples/opencl_hello.velo | native | ok | 210.2 ms | 210.2 ms | 210.2 ms | 1 | - | - | - |
| examples/operators.velo | vm | ok | 4.1 us | 11.4 us | 11.4 us | 0 | - | - | - |
| examples/operators.velo | native | ok | 810 ns | 810 ns | 810 ns | 0 | - | - | - |
| examples/os_sessions.velo | vm | ok | 4.1 us | 4.3 ms | 4.3 ms | 0 | - | - | - |
| examples/os_sessions.velo | native | ok | 3.5 ms | 3.5 ms | 3.5 ms | 0 | - | - | - |
| examples/parallel_for_capture.velo | vm | ok | 512 ns | 42.1 us | 42.1 us | 0 | 22.6 us | 22.6 us | 22.6 us |
| examples/parallel_for_capture.velo | native | ok | 64 ns | 5.0 us | 5.0 us | 0 | 3.6 us | 3.6 us | 3.6 us |
| examples/parallel_for_min.velo | vm | ok | 512 ns | 32.0 us | 32.0 us | 0 | 28.8 us | 28.8 us | 28.8 us |
| examples/parallel_for_min.velo | native | ok | 64 ns | 8.2 us | 8.2 us | 0 | 4.7 us | 4.7 us | 4.7 us |
| examples/parallel_for_nd.velo | vm | ok | 4.1 us | 23.5 us | 23.5 us | 0 | 8.2 us | 18.2 us | 18.2 us |
| examples/parallel_for_nd.velo | native | ok | 2.0 us | 11.0 us | 11.0 us | 0 | 8.2 us | 12.0 us | 12.0 us |
| examples/paths.velo | vm | ok | 4.1 us | 141.2 us | 141.2 us | 0 | - | - | - |
| examples/paths.velo | native | ok | 127.5 us | 127.5 us | 127.5 us | 0 | - | - | - |
| examples/pattern_matching.velo | vm | ok | 4.1 us | 26.2 us | 26.2 us | 0 | - | - | - |
| examples/pattern_matching.velo | native | ok | 2.9 us | 2.9 us | 2.9 us | 0 | - | - | - |
| examples/poll_loop.velo | vm | ok | 128 ns | 9.1 us | 9.1 us | 0 | - | - | - |
| examples/poll_loop.velo | native | ok | 64 ns | 3.8 us | 3.8 us | 0 | - | - | - |
| examples/print.velo | vm | ok | 4.1 us | 49.5 us | 49.5 us | 0 | - | - | - |
| examples/print.velo | native | ok | 15.5 us | 15.5 us | 15.5 us | 0 | - | - | - |
| examples/priority.velo | vm | ok | 1.0 us | 23.8 us | 23.8 us | 0 | 1.0 us | 31.0 us | 31.0 us |
| examples/priority.velo | native | ok | 512 ns | 4.0 us | 4.0 us | 0 | 512 ns | 13.5 us | 13.5 us |
| examples/protocol_await_result.velo | vm | ok | 8.2 us | 14.2 us | 14.2 us | 0 | 1.8 us | 1.8 us | 1.8 us |
| examples/protocol_await_result.velo | native | ok | 2.0 us | 3.7 us | 3.7 us | 0 | 512 ns | 1.7 us | 1.7 us |
| examples/protocol_in_async.velo | vm | ok | 8.2 us | 16.1 us | 16.1 us | 0 | 1.6 us | 1.6 us | 1.6 us |
| examples/protocol_in_async.velo | native | ok | 512 ns | 4.8 us | 4.8 us | 0 | 512 ns | 2.8 us | 2.8 us |
| examples/protocol_list.velo | vm | ok | 4.1 us | 21.1 us | 21.1 us | 0 | - | - | - |
| examples/protocol_list.velo | native | ok | 1.9 us | 1.9 us | 1.9 us | 0 | - | - | - |
| examples/protocol_select.velo | vm | ok | 8.2 us | 21.5 us | 21.5 us | 0 | 1.8 us | 1.8 us | 1.8 us |
| examples/protocol_select.velo | native | ok | 2.0 us | 3.3 us | 3.3 us | 0 | 1.0 us | 2.7 us | 2.7 us |
| examples/protocol_spawn_arg.velo | vm | ok | 4.1 us | 22.6 us | 22.6 us | 0 | 1.0 us | 1.7 us | 1.7 us |
| examples/protocol_spawn_arg.velo | native | ok | 1.0 us | 6.1 us | 6.1 us | 0 | 512 ns | 1.5 us | 1.5 us |
| examples/query_as_demo.velo | vm | ok | 8.2 us | 844.9 us | 844.9 us | 0 | - | - | - |
| examples/query_as_demo.velo | native | ok | 244.9 us | 244.9 us | 244.9 us | 0 | - | - | - |
| examples/random.velo | vm | ok | 4.1 us | 21.9 us | 21.9 us | 0 | - | - | - |
| examples/random.velo | native | ok | 2.8 us | 2.8 us | 2.8 us | 0 | - | - | - |
| examples/range.velo | vm | ok | 4.1 us | 19.4 us | 19.4 us | 0 | - | - | - |
| examples/range.velo | native | ok | 770 ns | 770 ns | 770 ns | 0 | - | - | - |
| examples/refine_narrow.velo | vm | ok | 4.1 us | 24.3 us | 24.3 us | 0 | - | - | - |
| examples/refine_narrow.velo | native | ok | 1.9 us | 1.9 us | 1.9 us | 0 | - | - | - |
| examples/refine_of.velo | vm | ok | 4.1 us | 27.1 us | 27.1 us | 0 | - | - | - |
| examples/refine_of.velo | native | ok | 2.3 us | 2.3 us | 2.3 us | 0 | - | - | - |
| examples/reflection.velo | vm | ok | 2.0 us | 14.4 us | 14.4 us | 0 | - | - | - |
| examples/reflection.velo | native | ok | 1.5 us | 1.5 us | 1.5 us | 0 | - | - | - |
| examples/regex.velo | vm | ok | 8.2 us | 64.4 us | 64.4 us | 0 | - | - | - |
| examples/regex.velo | native | ok | 26.8 us | 26.8 us | 26.8 us | 0 | - | - | - |
| examples/safetensors_train_roundtrip.velo | vm | ok | 4.1 us | 29.7 ms | 29.7 ms | 0 | - | - | - |
| examples/safetensors_train_roundtrip.velo | native | ok | 28.5 ms | 28.5 ms | 28.5 ms | 0 | - | - | - |
| examples/secrets.velo | vm | ok | 4.1 us | 105.3 us | 105.3 us | 0 | - | - | - |
| examples/secrets.velo | native | ok | 18.4 us | 18.4 us | 18.4 us | 0 | - | - | - |
| examples/select.velo | vm | ok | 2.0 us | 19.3 us | 19.3 us | 0 | 1.0 us | 4.1 us | 4.1 us |
| examples/select.velo | native | ok | 256 ns | 4.2 us | 4.2 us | 0 | 512 ns | 1.3 us | 1.3 us |
| examples/select_multi_byref.velo | vm | ok | 4.1 us | 15.5 us | 15.5 us | 0 | 2.0 us | 2.9 us | 2.9 us |
| examples/select_multi_byref.velo | native | ok | 4.1 us | 5.9 us | 5.9 us | 0 | 512 ns | 2.9 us | 2.9 us |
| examples/select_multi_byref_loop.velo | vm | ok | 1.0 us | 21.1 us | 21.1 us | 0 | 256 ns | 2.9 us | 2.9 us |
| examples/select_multi_byref_loop.velo | native | ok | 1.0 us | 5.1 us | 5.1 us | 0 | 512 ns | 1.5 us | 1.5 us |
| examples/select_typed_cases.velo | vm | ok | 2.0 us | 21.4 us | 21.4 us | 0 | 1.0 us | 3.0 us | 3.0 us |
| examples/select_typed_cases.velo | native | ok | 2.0 us | 6.9 us | 6.9 us | 0 | 512 ns | 3.1 us | 3.1 us |
| examples/served_counter.velo | vm | ok | 256 ns | 512 ns | 16.7 us | 0 | 1.0 us | 1.0 us | 6.1 us |
| examples/served_counter.velo | native | ok | 256 ns | 512 ns | 4.5 us | 0 | 1.0 us | 1.0 us | 4.3 us |
| examples/sets.velo | vm | ok | 2.0 us | 18.5 us | 18.5 us | 0 | - | - | - |
| examples/sets.velo | native | ok | 3.8 us | 3.8 us | 3.8 us | 0 | - | - | - |
| examples/shapes.velo | vm | ok | 4.1 us | 14.2 us | 14.2 us | 0 | - | - | - |
| examples/shapes.velo | native | ok | 1.5 us | 1.5 us | 1.5 us | 0 | - | - | - |
| examples/shared_counter.velo | vm | ok | 65.5 us | 113.2 us | 113.2 us | 0 | 262.1 us | 326.5 us | 326.5 us |
| examples/shared_counter.velo | native | ok | 32.8 us | 88.3 us | 88.3 us | 0 | 251.6 us | 251.6 us | 251.6 us |
| examples/sizeof.velo | vm | ok | 4.1 us | 15.4 us | 15.4 us | 0 | - | - | - |
| examples/sizeof.velo | native | ok | 1.3 us | 1.3 us | 1.3 us | 0 | - | - | - |
| examples/sodium.velo | vm | ok | 8.2 us | 55.3 ms | 55.3 ms | 1 | - | - | - |
| examples/sodium.velo | native | ok | 54.3 ms | 54.3 ms | 54.3 ms | 1 | - | - | - |
| examples/sort.velo | vm | ok | 2.0 us | 49.1 us | 49.1 us | 0 | - | - | - |
| examples/sort.velo | native | ok | 6.7 us | 6.7 us | 6.7 us | 0 | - | - | - |
| examples/sql_parse_demo.velo | vm | ok | 4.1 us | 306.0 us | 306.0 us | 0 | - | - | - |
| examples/sql_parse_demo.velo | native | ok | 89.7 us | 89.7 us | 89.7 us | 0 | - | - | - |
| examples/sqlite3.velo | vm | ok | 8.2 us | 382.9 us | 382.9 us | 0 | - | - | - |
| examples/sqlite3.velo | native | ok | 215.5 us | 215.5 us | 215.5 us | 0 | - | - | - |
| examples/str_comprehensions.velo | vm | ok | 4.1 us | 32.5 us | 32.5 us | 0 | - | - | - |
| examples/str_comprehensions.velo | native | ok | 6.1 us | 6.1 us | 6.1 us | 0 | - | - | - |
| examples/str_enum.velo | vm | ok | 8.2 us | 29.8 us | 29.8 us | 0 | - | - | - |
| examples/str_enum.velo | native | ok | 6.2 us | 6.2 us | 6.2 us | 0 | - | - | - |
| examples/string_methods.velo | vm | ok | 8.2 us | 18.6 us | 18.6 us | 0 | - | - | - |
| examples/string_methods.velo | native | ok | 3.5 us | 3.5 us | 3.5 us | 0 | - | - | - |
| examples/strings.velo | vm | ok | 2.0 us | 20.4 us | 20.4 us | 0 | - | - | - |
| examples/strings.velo | native | ok | 2.1 us | 2.1 us | 2.1 us | 0 | - | - | - |
| examples/struct_invariant.velo | vm | ok | 4.1 us | 27.5 us | 27.5 us | 0 | - | - | - |
| examples/struct_invariant.velo | native | ok | 4.8 us | 4.8 us | 4.8 us | 0 | - | - | - |
| examples/structs.velo | vm | ok | 4.1 us | 34.9 us | 34.9 us | 0 | - | - | - |
| examples/structs.velo | native | ok | 5.7 us | 5.7 us | 5.7 us | 0 | - | - | - |
| examples/subprocess.velo | vm | ok | 4.1 us | 69.1 us | 69.1 us | 0 | 4.1 us | 15.4 us | 15.4 us |
| examples/subprocess.velo | native | ok | 8.2 us | 24.8 us | 24.8 us | 0 | 1.0 us | 22.9 us | 22.9 us |
| examples/sum_await_result.velo | vm | ok | 8.2 us | 12.3 us | 12.3 us | 0 | 1.6 us | 1.6 us | 1.6 us |
| examples/sum_await_result.velo | native | ok | 4.1 us | 8.2 us | 8.2 us | 0 | 1.0 us | 3.7 us | 3.7 us |
| examples/sum_in_async.velo | vm | ok | 8.2 us | 17.7 us | 17.7 us | 0 | 1.0 us | 1.3 us | 1.3 us |
| examples/sum_in_async.velo | native | ok | 512 ns | 6.3 us | 6.3 us | 0 | 512 ns | 2.0 us | 2.0 us |
| examples/sum_select.velo | vm | ok | 8.2 us | 16.3 us | 16.3 us | 0 | 1.9 us | 1.9 us | 1.9 us |
| examples/sum_select.velo | native | ok | 2.0 us | 5.6 us | 5.6 us | 0 | 1.0 us | 1.9 us | 1.9 us |
| examples/sum_spawn_arg.velo | vm | ok | 4.1 us | 19.7 us | 19.7 us | 0 | 4.1 us | 11.0 us | 11.0 us |
| examples/sum_spawn_arg.velo | native | ok | 512 ns | 7.5 us | 7.5 us | 0 | 2.0 us | 3.9 us | 3.9 us |
| examples/sys.velo | vm | ok | 2.0 us | 23.1 us | 23.1 us | 0 | - | - | - |
| examples/sys.velo | native | ok | 3.4 us | 3.4 us | 3.4 us | 0 | - | - | - |
| examples/task_result.velo | vm | ok | 8.2 us | 17.3 us | 17.3 us | 0 | 1.8 us | 1.8 us | 1.8 us |
| examples/task_result.velo | native | ok | 2.0 us | 2.5 us | 2.5 us | 0 | 512 ns | 1.4 us | 1.4 us |
| examples/tensor_kernels.velo | vm | ok | 4.1 us | 82.4 us | 82.4 us | 0 | - | - | - |
| examples/tensor_kernels.velo | native | ok | 47.3 us | 47.3 us | 47.3 us | 0 | - | - | - |
| examples/tensor_views.velo | vm | ok | 4.1 us | 34.9 us | 34.9 us | 0 | - | - | - |
| examples/tensor_views.velo | native | ok | 10.7 us | 10.7 us | 10.7 us | 0 | - | - | - |
| examples/term_progress.velo | vm | ok | 4.1 us | 45.8 us | 45.8 us | 0 | - | - | - |
| examples/term_progress.velo | native | ok | 4.1 us | 15.4 us | 15.4 us | 0 | - | - | - |
| examples/text_report.velo | vm | ok | 4.1 us | 77.4 us | 77.4 us | 0 | - | - | - |
| examples/text_report.velo | native | ok | 28.4 us | 28.4 us | 28.4 us | 0 | - | - | - |
| examples/text_scan.velo | vm | ok | 4.1 us | 18.4 us | 18.4 us | 0 | - | - | - |
| examples/text_scan.velo | native | ok | 3.4 us | 3.4 us | 3.4 us | 0 | - | - | - |
| examples/toml_settings.velo | vm | ok | 4.1 us | 326.0 us | 326.0 us | 0 | - | - | - |
| examples/toml_settings.velo | native | ok | 67.6 us | 67.6 us | 67.6 us | 0 | - | - | - |
| examples/traffic_light.velo | vm | ok | 8.2 us | 10.2 us | 10.2 us | 0 | - | - | - |
| examples/traffic_light.velo | native | ok | 256 ns | 1.3 us | 1.3 us | 0 | - | - | - |
| examples/tuples.velo | vm | ok | 4.1 us | 19.7 us | 19.7 us | 0 | - | - | - |
| examples/tuples.velo | native | ok | 2.4 us | 2.4 us | 2.4 us | 0 | - | - | - |
| examples/types.velo | vm | ok | 2.0 us | 18.9 us | 18.9 us | 0 | - | - | - |
| examples/types.velo | native | ok | 1.4 us | 1.4 us | 1.4 us | 0 | - | - | - |
| examples/valuetask_in_async.velo | vm | ok | 8.2 us | 17.3 us | 17.3 us | 0 | 1.0 us | 1.1 us | 1.1 us |
| examples/valuetask_in_async.velo | native | ok | 512 ns | 2.7 us | 2.7 us | 0 | 512 ns | 3.0 us | 3.0 us |
| examples/varargs.velo | vm | ok | 2.0 us | 28.9 us | 28.9 us | 0 | - | - | - |
| examples/varargs.velo | native | ok | 7.9 us | 7.9 us | 7.9 us | 0 | - | - | - |
| examples/write_file.velo | vm | ok | 4.1 us | 58.6 us | 58.6 us | 0 | - | - | - |
| examples/write_file.velo | native | ok | 57.1 us | 57.1 us | 57.1 us | 0 | - | - | - |
| examples/xml_feed.velo | vm | ok | 8.2 us | 640.8 us | 640.8 us | 0 | - | - | - |
| examples/xml_feed.velo | native | ok | 225.9 us | 225.9 us | 225.9 us | 0 | - | - | - |
| examples/zlib.velo | vm | ok | 4.1 us | 118.1 us | 118.1 us | 0 | - | - | - |
| examples/zlib.velo | native | ok | 84.6 us | 84.6 us | 84.6 us | 0 | - | - | - |
| tests/rss/access_logger_loop.velo | vm | ok | 32.8 us | 32.8 us | 58.4 us | 0 | 32.8 us | 32.8 us | 38.4 us |
| tests/rss/access_logger_loop.velo | native | ok | 16.4 us | 32.8 us | 56.2 us | 0 | 16.4 us | 32.8 us | 56.9 us |
| tests/rss/awaited_spawn_carried.velo | vm | ok | 8.2 us | 8.2 us | 174.7 us | 0 | 128 ns | 128 ns | 20.9 us |
| tests/rss/awaited_spawn_carried.velo | native | ok | 8.2 us | 8.2 us | 44.0 us | 0 | 128 ns | 128 ns | 14.3 us |
| tests/rss/awaited_spawn_local.velo | vm | ok | 8.2 us | 8.2 us | 54.9 us | 0 | 128 ns | 128 ns | 14.3 us |
| tests/rss/awaited_spawn_local.velo | native | ok | 8.2 us | 8.2 us | 31.5 us | 0 | 128 ns | 128 ns | 36.2 us |
| tests/rss/awaited_spawn_rebound.velo | vm | ok | 8.2 us | 8.2 us | 185.8 us | 0 | 128 ns | 128 ns | 13.0 us |
| tests/rss/awaited_spawn_rebound.velo | native | ok | 8.2 us | 8.2 us | 50.4 us | 0 | 128 ns | 128 ns | 34.3 us |
| tests/rss/call_scope_loop.velo | vm | ok | 2.0 us | 417.1 ms | 417.1 ms | 1 | - | - | - |
| tests/rss/call_scope_loop.velo | native | ok | 317.8 ms | 317.8 ms | 317.8 ms | 1 | - | - | - |
| tests/rss/carried_field.velo | vm | ok | 2.0 us | 150.3 ms | 150.3 ms | 1 | - | - | - |
| tests/rss/carried_field.velo | native | ok | 104.3 ms | 104.3 ms | 104.3 ms | 1 | - | - | - |
| tests/rss/carry_64k.velo | vm | ok | 4.1 us | 72.4 ms | 72.4 ms | 1 | - | - | - |
| tests/rss/carry_64k.velo | native | ok | 162.5 ms | 162.5 ms | 162.5 ms | 1 | - | - | - |
| tests/rss/carry_inner_kept.velo | vm | ok | 4.1 us | 3.7 ms | 3.7 ms | 0 | - | - | - |
| tests/rss/carry_inner_kept.velo | native | ok | 964.1 us | 964.1 us | 964.1 us | 0 | - | - | - |
| tests/rss/coop_for_fstring_loop.velo | vm | ok | 122.8 us | 122.8 us | 122.8 us | 0 | - | - | - |
| tests/rss/coop_for_fstring_loop.velo | native | ok | 79.9 us | 79.9 us | 79.9 us | 0 | - | - | - |
| tests/rss/cycle_widen_trees.velo | vm | ok | 2.0 us | 356.1 ms | 356.1 ms | 1 | - | - | - |
| tests/rss/cycle_widen_trees.velo | native | ok | 70.2 ms | 70.2 ms | 70.2 ms | 1 | - | - | - |
| tests/rss/deepcopy_loop.velo | vm | ok | 16.4 us | 524.3 us | 468.3 ms | 1 | 128 ns | 256 ns | 49.5 us |
| tests/rss/deepcopy_loop.velo | native | ok | 32.8 us | 65.5 us | 66.4 ms | 1 | 128 ns | 256 ns | 30.4 us |
| tests/rss/dict_cell_loop.velo | vm | ok | 4.1 us | 454.8 ms | 454.8 ms | 1 | - | - | - |
| tests/rss/dict_cell_loop.velo | native | ok | 267.5 ms | 267.5 ms | 267.5 ms | 1 | - | - | - |
| tests/rss/dict_counting_loop.velo | vm | ok | 4.1 us | 350.4 ms | 350.4 ms | 1 | - | - | - |
| tests/rss/dict_counting_loop.velo | native | ok | 338.4 ms | 338.4 ms | 338.4 ms | 1 | - | - | - |
| tests/rss/dunder_unrelated_loop.velo | vm | ok | 4.1 us | 236.3 ms | 236.3 ms | 1 | - | - | - |
| tests/rss/dunder_unrelated_loop.velo | native | ok | 161.8 ms | 161.8 ms | 161.8 ms | 1 | - | - | - |
| tests/rss/exit_edge_loop.velo | vm | ok | 4.1 us | 312.8 ms | 312.8 ms | 1 | - | - | - |
| tests/rss/exit_edge_loop.velo | native | ok | 225.6 ms | 225.6 ms | 225.6 ms | 1 | - | - | - |
| tests/rss/extern_borrow_loop.velo | vm | ok | 2.0 us | 481.0 ms | 481.0 ms | 1 | - | - | - |
| tests/rss/extern_borrow_loop.velo | native | ok | 336.2 ms | 336.2 ms | 336.2 ms | 1 | - | - | - |
| tests/rss/fan_out.velo | vm | ok | 256 ns | 1.0 us | 85.7 ms | 1 | 4.2 ms | 85.7 ms | 85.7 ms |
| tests/rss/fan_out.velo | native | ok | 64 ns | 64 ns | 1.4 ms | 0 | 1.4 ms | 1.4 ms | 1.4 ms |
| tests/rss/field_append.velo | vm | ok | 8.2 us | 109.8 ms | 109.8 ms | 1 | - | - | - |
| tests/rss/field_append.velo | native | ok | 53.2 ms | 53.2 ms | 53.2 ms | 1 | - | - | - |
| tests/rss/frame_depth.velo | vm | ok | 4.1 us | 60.5 ms | 60.5 ms | 1 | - | - | - |
| tests/rss/frame_depth.velo | native | ok | 2.4 ms | 2.4 ms | 2.4 ms | 0 | - | - | - |
| tests/rss/gen_body_loop.velo | vm | ok | 4.1 us | 112.8 ms | 112.8 ms | 1 | - | - | - |
| tests/rss/gen_body_loop.velo | native | ok | 84.2 ms | 84.2 ms | 84.2 ms | 1 | - | - | - |
| tests/rss/gen_carry_loop.velo | vm | ok | 4.1 us | 86.8 ms | 86.8 ms | 1 | - | - | - |
| tests/rss/gen_carry_loop.velo | native | ok | 97.0 ms | 97.0 ms | 97.0 ms | 1 | - | - | - |
| tests/rss/gen_fallible_pull.velo | vm | ok | 4.1 us | 117.3 ms | 117.3 ms | 1 | - | - | - |
| tests/rss/gen_fallible_pull.velo | native | ok | 78.1 ms | 78.1 ms | 78.1 ms | 1 | - | - | - |
| tests/rss/gen_instance_break.velo | vm | ok | 4.1 us | 49.7 ms | 49.7 ms | 0 | - | - | - |
| tests/rss/gen_instance_break.velo | native | ok | 30.6 ms | 30.6 ms | 30.6 ms | 0 | - | - | - |
| tests/rss/gen_instance_carry.velo | vm | ok | 4.1 us | 212.2 ms | 212.2 ms | 1 | - | - | - |
| tests/rss/gen_instance_carry.velo | native | ok | 159.8 ms | 159.8 ms | 159.8 ms | 1 | - | - | - |
| tests/rss/gen_instance_only.velo | vm | ok | 2.0 us | 41.1 ms | 41.1 ms | 0 | - | - | - |
| tests/rss/gen_instance_only.velo | native | ok | 23.8 ms | 23.8 ms | 23.8 ms | 0 | - | - | - |
| tests/rss/gen_instance_propagate.velo | vm | ok | 4.1 us | 42.5 ms | 42.5 ms | 0 | - | - | - |
| tests/rss/gen_instance_propagate.velo | native | ok | 20.3 ms | 20.3 ms | 20.3 ms | 0 | - | - | - |
| tests/rss/gen_instance_return.velo | vm | ok | 2.0 us | 35.5 ms | 35.5 ms | 0 | - | - | - |
| tests/rss/gen_instance_return.velo | native | ok | 19.6 ms | 19.6 ms | 19.6 ms | 0 | - | - | - |
| tests/rss/gen_instances.velo | vm | ok | 4.1 us | 38.9 ms | 38.9 ms | 0 | - | - | - |
| tests/rss/gen_instances.velo | native | ok | 24.0 ms | 24.0 ms | 24.0 ms | 0 | - | - | - |
| tests/rss/header_range_break_loop.velo | vm | ok | 2.0 us | 136.4 ms | 136.4 ms | 1 | - | - | - |
| tests/rss/header_range_break_loop.velo | native | ok | 96.5 ms | 96.5 ms | 96.5 ms | 1 | - | - | - |
| tests/rss/header_range_fail_loop.velo | vm | ok | 4.1 us | 159.9 ms | 159.9 ms | 1 | - | - | - |
| tests/rss/header_range_fail_loop.velo | native | ok | 52.0 ms | 52.0 ms | 52.0 ms | 1 | - | - | - |
| tests/rss/header_range_loop.velo | vm | ok | 4.1 us | 168.1 ms | 168.1 ms | 1 | - | - | - |
| tests/rss/header_range_loop.velo | native | ok | 128.2 ms | 128.2 ms | 128.2 ms | 1 | - | - | - |
| tests/rss/header_range_return_loop.velo | vm | ok | 2.0 us | 85.4 ms | 85.4 ms | 1 | - | - | - |
| tests/rss/header_range_return_loop.velo | native | ok | 36.1 ms | 36.1 ms | 36.1 ms | 0 | - | - | - |
| tests/rss/interleaved_appends.velo | vm | ok | 4.1 us | 30.8 ms | 30.8 ms | 0 | - | - | - |
| tests/rss/interleaved_appends.velo | native | ok | 15.3 ms | 15.3 ms | 15.3 ms | 0 | - | - | - |
| tests/rss/keyed_loop.velo | vm | ok | 4.1 us | 1045.1 ms | 1045.1 ms | 1 | - | - | - |
| tests/rss/keyed_loop.velo | native | ok | 935.3 ms | 935.3 ms | 935.3 ms | 1 | - | - | - |
| tests/rss/list_cell_append_1m.velo | vm | ok | 4.1 us | 104.7 ms | 104.7 ms | 1 | - | - | - |
| tests/rss/list_cell_append_1m.velo | native | ok | 15.5 ms | 15.5 ms | 15.5 ms | 0 | - | - | - |
| tests/rss/list_cell_replace_loop.velo | vm | ok | 4.1 us | 55.3 ms | 55.3 ms | 1 | - | - | - |
| tests/rss/list_cell_replace_loop.velo | native | ok | 16.2 ms | 16.2 ms | 16.2 ms | 0 | - | - | - |
| tests/rss/list_grow_turns.velo | vm | ok | 4.1 us | 134.4 ms | 134.4 ms | 1 | - | - | - |
| tests/rss/list_grow_turns.velo | native | ok | 8.6 ms | 8.6 ms | 8.6 ms | 0 | - | - | - |
| tests/rss/list_slice_loop.velo | vm | ok | 4.1 us | 68.3 ms | 68.3 ms | 1 | - | - | - |
| tests/rss/list_slice_loop.velo | native | ok | 65.0 ms | 65.0 ms | 65.0 ms | 1 | - | - | - |
| tests/rss/list_slots_1m.velo | vm | ok | 2.0 us | 531.6 ms | 531.6 ms | 1 | - | - | - |
| tests/rss/list_slots_1m.velo | native | ok | 34.2 ms | 34.2 ms | 34.2 ms | 0 | - | - | - |
| tests/rss/ll_accumulator.velo | vm | ok | 2.0 us | 98.0 ms | 98.0 ms | 1 | - | - | - |
| tests/rss/ll_accumulator.velo | native | ok | 89.3 ms | 89.3 ms | 89.3 ms | 1 | - | - | - |
| tests/rss/ll_accumulator_param.velo | vm | ok | 2.0 us | 12.9 ms | 12.9 ms | 0 | - | - | - |
| tests/rss/ll_accumulator_param.velo | native | ok | 5.1 ms | 5.1 ms | 5.1 ms | 0 | - | - | - |
| tests/rss/ll_call_fall_off.velo | vm | ok | 2.0 us | 674.7 ms | 674.7 ms | 1 | - | - | - |
| tests/rss/ll_call_fall_off.velo | native | ok | 628.0 ms | 628.0 ms | 628.0 ms | 1 | - | - | - |
| tests/rss/ll_call_list.velo | vm | ok | 4.1 us | 135.3 ms | 135.3 ms | 1 | - | - | - |
| tests/rss/ll_call_list.velo | native | ok | 130.6 ms | 130.6 ms | 130.6 ms | 1 | - | - | - |
| tests/rss/ll_call_scope.velo | vm | ok | 4.1 us | 703.2 ms | 703.2 ms | 1 | - | - | - |
| tests/rss/ll_call_scope.velo | native | ok | 632.9 ms | 632.9 ms | 632.9 ms | 1 | - | - | - |
| tests/rss/ll_callee_build.velo | vm | ok | 4.1 us | 163.3 ms | 163.3 ms | 1 | - | - | - |
| tests/rss/ll_callee_build.velo | native | ok | 136.0 ms | 136.0 ms | 136.0 ms | 1 | - | - | - |
| tests/rss/ll_callee_chain.velo | vm | ok | 4.1 us | 418.0 ms | 418.0 ms | 1 | - | - | - |
| tests/rss/ll_callee_chain.velo | native | ok | 312.8 ms | 312.8 ms | 312.8 ms | 1 | - | - | - |
| tests/rss/ll_callee_param.velo | vm | ok | 4.1 us | 260.0 ms | 260.0 ms | 1 | - | - | - |
| tests/rss/ll_callee_param.velo | native | ok | 229.6 ms | 229.6 ms | 229.6 ms | 1 | - | - | - |
| tests/rss/ll_carry_cap_parking.velo | vm | ok | 8.2 us | 192.3 us | 192.3 us | 0 | 8.2 us | 192.4 us | 192.4 us |
| tests/rss/ll_carry_cap_parking.velo | native | ok | 1.0 us | 2.0 us | 15.3 us | 0 | 128 ns | 1.0 us | 164.8 us |
| tests/rss/ll_dest_append_no_region.velo | vm | ok | 4.1 us | 15.4 ms | 15.4 ms | 0 | - | - | - |
| tests/rss/ll_dest_append_no_region.velo | native | ok | 7.8 ms | 7.8 ms | 7.8 ms | 0 | - | - | - |
| tests/rss/ll_dict_str_keys.velo | vm | ok | 4.1 us | 126.2 ms | 126.2 ms | 1 | - | - | - |
| tests/rss/ll_dict_str_keys.velo | native | ok | 106.3 ms | 106.3 ms | 106.3 ms | 1 | - | - | - |
| tests/rss/ll_factory_local.velo | vm | ok | 4.1 us | 70.8 ms | 70.8 ms | 1 | - | - | - |
| tests/rss/ll_factory_local.velo | native | ok | 58.0 ms | 58.0 ms | 58.0 ms | 1 | - | - | - |
| tests/rss/ll_field_path.velo | vm | ok | 4.1 us | 52.9 ms | 52.9 ms | 1 | - | - | - |
| tests/rss/ll_field_path.velo | native | ok | 51.7 ms | 51.7 ms | 51.7 ms | 1 | - | - | - |
| tests/rss/ll_frame_twin_reuse.velo | vm | ok | 4.1 us | 242.4 ms | 242.4 ms | 1 | - | - | - |
| tests/rss/ll_frame_twin_reuse.velo | native | ok | 83.3 ms | 83.3 ms | 83.3 ms | 1 | - | - | - |
| tests/rss/ll_index_ring.velo | vm | ok | 4.1 us | 84.1 ms | 84.1 ms | 1 | - | - | - |
| tests/rss/ll_index_ring.velo | native | ok | 73.6 ms | 73.6 ms | 73.6 ms | 1 | - | - | - |
| tests/rss/ll_lexer_tokens.velo | vm | ok | 4.1 us | 221.6 ms | 221.6 ms | 1 | - | - | - |
| tests/rss/ll_lexer_tokens.velo | native | ok | 189.5 ms | 189.5 ms | 189.5 ms | 1 | - | - | - |
| tests/rss/ll_list_append.velo | vm | ok | 4.1 us | 162.1 ms | 162.1 ms | 1 | - | - | - |
| tests/rss/ll_list_append.velo | native | ok | 135.7 ms | 135.7 ms | 135.7 ms | 1 | - | - | - |
| tests/rss/ll_method_loop.velo | vm | ok | 4.1 us | 135.0 ms | 135.0 ms | 1 | - | - | - |
| tests/rss/ll_method_loop.velo | native | ok | 57.8 ms | 57.8 ms | 57.8 ms | 1 | - | - | - |
| tests/rss/ll_none_test.velo | vm | ok | 2.0 us | 77.5 ms | 77.5 ms | 1 | - | - | - |
| tests/rss/ll_none_test.velo | native | ok | 63.6 ms | 63.6 ms | 63.6 ms | 1 | - | - | - |
| tests/rss/ll_param_list.velo | vm | ok | 2.0 us | 136.4 ms | 136.4 ms | 1 | - | - | - |
| tests/rss/ll_param_list.velo | native | ok | 130.7 ms | 130.7 ms | 130.7 ms | 1 | - | - | - |
| tests/rss/ll_park_dest.velo | vm | ok | 8.2 us | 32.8 us | 704.8 us | 0 | 8.2 us | 32.8 us | 57.6 us |
| tests/rss/ll_park_dest.velo | native | ok | 512 ns | 1.0 us | 6.7 us | 0 | 128 ns | 1.0 us | 62.0 us |
| tests/rss/ll_parking_callee.velo | vm | ok | 32.8 us | 65.5 us | 91.9 us | 0 | - | - | - |
| tests/rss/ll_parking_callee.velo | native | ok | 32.8 us | 32.8 us | 64.2 us | 0 | 64 ns | 128 ns | 3.1 us |
| tests/rss/ll_path_carry.velo | vm | ok | 2.0 us | 809.8 ms | 809.8 ms | 1 | - | - | - |
| tests/rss/ll_path_carry.velo | native | ok | 915.7 ms | 915.7 ms | 915.7 ms | 1 | - | - | - |
| tests/rss/ll_receiver_dest.velo | vm | ok | 4.1 us | 30.9 ms | 30.9 ms | 0 | - | - | - |
| tests/rss/ll_receiver_dest.velo | native | ok | 25.5 ms | 25.5 ms | 25.5 ms | 0 | - | - | - |
| tests/rss/ll_recv_carry_events.velo | vm | ok | 8.2 us | 110.2 ms | 110.2 ms | 1 | - | - | - |
| tests/rss/ll_recv_carry_events.velo | native | ok | 128.4 ms | 128.4 ms | 128.4 ms | 1 | - | - | - |
| tests/rss/ll_recv_carry_factory.velo | vm | ok | 4.1 us | 185.4 ms | 185.4 ms | 1 | - | - | - |
| tests/rss/ll_recv_carry_factory.velo | native | ok | 233.7 ms | 233.7 ms | 233.7 ms | 1 | - | - | - |
| tests/rss/ll_recv_carry_feed.velo | vm | ok | 8.2 us | 75.7 ms | 75.7 ms | 1 | - | - | - |
| tests/rss/ll_recv_carry_feed.velo | native | ok | 83.4 ms | 83.4 ms | 83.4 ms | 1 | - | - | - |
| tests/rss/ll_recv_carry_parking.velo | vm | ok | 8.2 us | 65.5 us | 68.4 us | 0 | 4.1 us | 65.5 us | 69.1 us |
| tests/rss/ll_recv_carry_parking.velo | native | ok | 1.0 us | 16.4 us | 42.2 us | 0 | 128 ns | 65.5 us | 115.4 us |
| tests/rss/ll_recv_carry_parking_chan.velo | vm | ok | 8.2 us | 65.5 us | 83.6 us | 0 | 16.4 us | 65.5 us | 69.5 us |
| tests/rss/ll_recv_carry_parking_chan.velo | native | ok | 512 ns | 65.5 us | 106.6 us | 0 | 128 ns | 32.8 us | 87.8 us |
| tests/rss/ll_recv_parking_mint.velo | vm | ok | 8.2 us | 65.5 us | 85.4 us | 0 | 8.2 us | 65.5 us | 86.2 us |
| tests/rss/ll_recv_parking_mint.velo | native | ok | 1.0 us | 16.4 us | 59.7 us | 0 | 128 ns | 65.5 us | 119.9 us |
| tests/rss/ll_returned_param.velo | vm | ok | 4.1 us | 906.6 ms | 906.6 ms | 1 | - | - | - |
| tests/rss/ll_returned_param.velo | native | ok | 437.9 ms | 437.9 ms | 437.9 ms | 1 | - | - | - |
| tests/rss/ll_scan_call.velo | vm | ok | 4.1 us | 163.6 ms | 163.6 ms | 1 | - | - | - |
| tests/rss/ll_scan_call.velo | native | ok | 134.3 ms | 134.3 ms | 134.3 ms | 1 | - | - | - |
| tests/rss/ll_set_add.velo | vm | ok | 4.1 us | 150.7 ms | 150.7 ms | 1 | - | - | - |
| tests/rss/ll_set_add.velo | native | ok | 103.2 ms | 103.2 ms | 103.2 ms | 1 | - | - | - |
| tests/rss/ll_stack_pop.velo | vm | ok | 4.1 us | 245.2 ms | 245.2 ms | 1 | - | - | - |
| tests/rss/ll_stack_pop.velo | native | ok | 168.1 ms | 168.1 ms | 168.1 ms | 1 | - | - | - |
| tests/rss/ll_struct_append.velo | vm | ok | 2.0 us | 158.7 ms | 158.7 ms | 1 | - | - | - |
| tests/rss/ll_struct_append.velo | native | ok | 132.1 ms | 132.1 ms | 132.1 ms | 1 | - | - | - |
| tests/rss/ll_struct_index_ring.velo | vm | ok | 4.1 us | 85.9 ms | 85.9 ms | 1 | - | - | - |
| tests/rss/ll_struct_index_ring.velo | native | ok | 78.2 ms | 78.2 ms | 78.2 ms | 1 | - | - | - |
| tests/rss/ll_struct_nested.velo | vm | ok | 4.1 us | 160.2 ms | 160.2 ms | 1 | - | - | - |
| tests/rss/ll_struct_nested.velo | native | ok | 132.4 ms | 132.4 ms | 132.4 ms | 1 | - | - | - |
| tests/rss/ll_struct_restore.velo | vm | ok | 4.1 us | 153.7 ms | 153.7 ms | 1 | - | - | - |
| tests/rss/ll_struct_restore.velo | native | ok | 113.7 ms | 113.7 ms | 113.7 ms | 1 | - | - | - |
| tests/rss/ll_sum_restore.velo | vm | ok | 4.1 us | 178.1 ms | 178.1 ms | 1 | - | - | - |
| tests/rss/ll_sum_restore.velo | native | ok | 151.8 ms | 151.8 ms | 151.8 ms | 1 | - | - | - |
| tests/rss/nested_index_callee.velo | vm | ok | 4.1 us | 27.7 us | 27.7 us | 0 | - | - | - |
| tests/rss/nested_index_callee.velo | native | ok | 8.1 us | 8.1 us | 8.1 us | 0 | - | - | - |
| tests/rss/nested_inner_rewind.velo | vm | ok | 4.1 us | 160.0 ms | 160.0 ms | 1 | - | - | - |
| tests/rss/nested_inner_rewind.velo | native | ok | 156.7 ms | 156.7 ms | 156.7 ms | 1 | - | - | - |
| tests/rss/nested_str_calls.velo | vm | ok | 4.1 us | 42.7 us | 42.7 us | 0 | - | - | - |
| tests/rss/nested_str_calls.velo | native | ok | 5.6 us | 5.6 us | 5.6 us | 0 | - | - | - |
| tests/rss/recv_loop.velo | vm | ok | 32.8 us | 38.3 ms | 38.3 ms | 0 | 4.1 us | 9.4 ms | 9.4 ms |
| tests/rss/recv_loop.velo | native | ok | 4.2 ms | 26.7 ms | 26.7 ms | 0 | 1.0 us | 3.9 ms | 3.9 ms |
| tests/rss/select_loop.velo | vm | ok | 512 ns | 1.0 us | 44.3 us | 0 | 128 ns | 128 ns | 33.2 us |
| tests/rss/select_loop.velo | native | ok | 128 ns | 256 ns | 5.1 us | 0 | 128 ns | 128 ns | 17.1 us |
| tests/rss/self_call_loop.velo | vm | ok | 2.0 us | 319.2 ms | 319.2 ms | 1 | - | - | - |
| tests/rss/self_call_loop.velo | native | ok | 258.3 ms | 258.3 ms | 258.3 ms | 1 | - | - | - |
| tests/rss/served_churn.velo | vm | ok | 256 ns | 256 ns | 161.0 us | 0 | - | - | - |
| tests/rss/served_churn.velo | native | ok | 256 ns | 256 ns | 60.0 us | 0 | - | - | - |
| tests/rss/served_grow_1m.velo | vm | ok | 128 ns | 512 ns | 15.1 ms | 0 | - | - | - |
| tests/rss/served_grow_1m.velo | native | ok | 128 ns | 512 ns | 14.2 ms | 0 | 128 ns | 128 ns | 23.4 us |
| tests/rss/served_overwrite_10m.velo | vm | ok | 256 ns | 256 ns | 1.5 ms | 0 | - | - | - |
| tests/rss/served_overwrite_10m.velo | native | ok | 128 ns | 256 ns | 654.4 us | 0 | - | - | - |
| tests/rss/shared_dict_str_keys.velo | vm | ok | 32.8 us | 262.1 us | 430.3 us | 0 | - | - | - |
| tests/rss/shared_dict_str_keys.velo | native | ok | 32.8 us | 262.1 us | 362.6 us | 0 | - | - | - |
| tests/rss/spawn_await_loop.velo | vm | ok | 256 ns | 1.0 us | 42.3 us | 0 | 128 ns | 128 ns | 60.0 us |
| tests/rss/spawn_await_loop.velo | native | ok | 128 ns | 256 ns | 22.5 us | 0 | 128 ns | 128 ns | 21.6 us |
| tests/rss/spawn_await_str_loop.velo | vm | ok | 512 ns | 1.0 us | 16.2 us | 0 | 128 ns | 128 ns | 211.3 us |
| tests/rss/spawn_await_str_loop.velo | native | ok | 256 ns | 512 ns | 26.5 us | 0 | 128 ns | 128 ns | 24.6 us |
| tests/rss/spawn_copy_mut_call.velo | vm | ok | 32.8 us | 524.3 us | 1.6 ms | 0 | 128 ns | 256 ns | 33.7 us |
| tests/rss/spawn_copy_mut_call.velo | native | ok | 16.4 us | 32.8 us | 156.7 us | 0 | 128 ns | 256 ns | 20.2 us |
| tests/rss/stdout_redirect_fds.velo | vm | ok | 4.1 us | 4.0 ms | 4.0 ms | 0 | - | - | - |
| tests/rss/stdout_redirect_fds.velo | native | ok | 3.1 ms | 3.1 ms | 3.1 ms | 0 | - | - | - |
| tests/rss/stdout_slot_loop.velo | vm | ok | 4.1 us | 194.8 ms | 194.8 ms | 1 | - | - | - |
| tests/rss/stdout_slot_loop.velo | native | ok | 168.1 ms | 168.1 ms | 168.1 ms | 1 | - | - | - |
| tests/rss/str_append_loop.velo | vm | ok | 4.1 us | 17.9 ms | 17.9 ms | 0 | - | - | - |
| tests/rss/str_append_loop.velo | native | ok | 7.6 ms | 7.6 ms | 7.6 ms | 0 | - | - | - |
| tests/rss/str_loop.velo | vm | ok | 4.1 us | 253.3 ms | 253.3 ms | 1 | - | - | - |
| tests/rss/str_loop.velo | native | ok | 198.2 ms | 198.2 ms | 198.2 ms | 1 | - | - | - |
| tests/rss/struct_cells_1m.velo | vm | ok | 4.1 us | 172.8 ms | 172.8 ms | 1 | - | - | - |
| tests/rss/struct_cells_1m.velo | native | ok | 35.6 ms | 35.6 ms | 35.6 ms | 0 | - | - | - |
| tests/rss/struct_chan_inflight_1m.velo | vm | ok | 32.8 us | 84.9 ms | 84.9 ms | 2 | 4.1 us | 85.0 ms | 85.0 ms |
| tests/rss/struct_chan_inflight_1m.velo | native | ok | 134.2 ms | 161.8 ms | 161.8 ms | 2 | 1.0 us | 161.9 ms | 161.9 ms |
| tests/rss/struct_slots_1m.velo | vm | ok | 4.1 us | 108.8 ms | 108.8 ms | 1 | - | - | - |
| tests/rss/struct_slots_1m.velo | native | ok | 14.7 ms | 14.7 ms | 14.7 ms | 0 | - | - | - |
| tests/rss/svg_render_10k.velo | vm | ok | 2.0 us | 289.9 ms | 289.9 ms | 1 | - | - | - |
| tests/rss/svg_render_10k.velo | native | ok | 85.6 ms | 85.6 ms | 85.6 ms | 1 | - | - | - |
| tests/rss/svg_render_10k_vm.velo | vm | ok | 4.1 us | 286.3 ms | 286.3 ms | 1 | - | - | - |
| tests/rss/svg_render_10k_vm.velo | native | ok | 85.8 ms | 85.8 ms | 85.8 ms | 1 | - | - | - |
| tests/rss/tuple_pairs.velo | vm | ok | 2.0 us | 32.2 ms | 32.2 ms | 0 | - | - | - |
| tests/rss/tuple_pairs.velo | native | ok | 5.0 ms | 5.0 ms | 5.0 ms | 0 | - | - | - |
| tests/rss/xml_parse_10m.velo | vm | ok | 4.1 us | 3319.9 ms | 3319.9 ms | 1 | - | - | - |
| tests/rss/xml_parse_10m.velo | native | ok | 1080.6 ms | 1080.6 ms | 1080.6 ms | 1 | - | - | - |
| tests/rss/xml_parse_10m_vm.velo | vm | ok | 4.1 us | 3342.9 ms | 3342.9 ms | 1 | - | - | - |
| tests/rss/xml_parse_10m_vm.velo | native | ok | 1080.0 ms | 1080.0 ms | 1080.0 ms | 1 | - | - | - |
| tests/rss/xml_stream_100m.velo | vm | ok | 8.2 us | 39764.5 ms | 39764.5 ms | 1 | - | - | - |
| tests/rss/xml_stream_100m.velo | native | ok | 12631.7 ms | 12631.7 ms | 12631.7 ms | 1 | - | - | - |
| tests/rss/xml_stream_10m.velo | vm | ok | 4.1 us | 3856.6 ms | 3856.6 ms | 1 | - | - | - |
| tests/rss/xml_stream_10m.velo | native | ok | 1253.1 ms | 1253.1 ms | 1253.1 ms | 1 | - | - | - |
| tests/rss/xml_stream_2m_vm.velo | vm | ok | 4.1 us | 789.1 ms | 789.1 ms | 1 | - | - | - |
| tests/rss/xml_stream_2m_vm.velo | native | ok | 257.1 ms | 257.1 ms | 257.1 ms | 1 | - | - | - |
| tests/rss/xml_write_100m.velo | vm | ok | 4.1 us | 20633.0 ms | 20633.0 ms | 1 | - | - | - |
| tests/rss/xml_write_100m.velo | native | ok | 6978.7 ms | 6978.7 ms | 6978.7 ms | 1 | - | - | - |

#### Skipped

- `examples/args_echo.velo`: args
- `examples/classifier_serve.velo`: network
- `examples/classifier_train.velo`: args
- `examples/echo_server.velo`: network
- `examples/grade_book.velo`: stdin
- `examples/html_cached.velo`: network
- `examples/html_page.velo`: network
- `examples/http_counter.velo`: network
- `examples/http_hello.velo`: network
- `examples/http_parse.velo`: network
- `examples/http_response.velo`: network
- `examples/http_routes.velo`: network
- `examples/http_stats.velo`: network
- `examples/json_orders.velo`: network
- `examples/raw_socket.velo`: network
- `examples/read_input.velo`: stdin
- `examples/sim_world.velo`: network
- `examples/socket_accept_if.velo`: network
- `examples/socket_owner_child.velo`: network
- `examples/socket_struct_helper.velo`: network
- `examples/socket_write_after_close.velo`: network
- `examples/tcp_echo.velo`: network
- `examples/tls_echo.velo`: network
- `examples/tls_no_session.velo`: network
- `examples/tui_top.velo`: stdin
- `examples/ws_echo.velo`: network
- `tests/rss/accept_spawn_loop.velo`: network
- `tests/rss/http_gzip_stream_keepalive.velo`: network
- `tests/rss/http_keepalive.velo`: network
- `tests/rss/http_keepalive_parking.velo`: network
- `tests/rss/http_keepalive_site.velo`: network
- `tests/rss/macro_arg_stdin_loop.velo`: stdin
- `tests/rss/read_chunk_stdin.velo`: stdin
- `tests/rss/stdin_read_twice.velo`: stdin
- `tests/rss/stdin_redirect.velo`: stdin
- `tests/rss/tls_write_loop.velo`: network

#### Delta vs 0.1.4

Baseline: `latency-20261202T052044Z.tsv`. Cells are baseline -> current in ns (overruns: a count). A report, not a gate.

| Key | slice_p99_ns | slice_max_ns | overruns | wait_p99_ns |
|---|---|---|---|---|
| examples/ack.velo / vm | 70211 -> 78600 (+11.9%) | 70211 -> 78600 (+11.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/ack.velo / native | 6700 -> 7070 (+5.5%) | 6700 -> 7070 (+5.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/align.velo / vm | 23330 -> 23210 (-0.5%) | 23330 -> 23210 (-0.5%) | 0 -> 0 (0.0%) | 1690 -> 1140 (-32.5%) |
| examples/align.velo / native | 4010 -> 6340 (+58.1%) | 4010 -> 6340 (+58.1%) | 0 -> 0 (0.0%) | 1670 -> 1540 (-7.8%) |
| examples/arithmetic.velo / vm | 11990 -> 16110 (+34.4%) | 11990 -> 16110 (+34.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/arithmetic.velo / native | 310 -> 990 (+219.4%) | 310 -> 990 (+219.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/array.velo / vm | 41530 -> 44430 (+7.0%) | 41530 -> 44430 (+7.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/array.velo / native | 17080 -> 18260 (+6.9%) | 17080 -> 18260 (+6.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/array_cross_container.velo / vm | 24790 -> 27120 (+9.4%) | 24790 -> 27120 (+9.4%) | 0 -> 0 (0.0%) | 2570 -> 2150 (-16.3%) |
| examples/array_cross_container.velo / native | 6580 -> 11771 (+78.9%) | 6580 -> 11771 (+78.9%) | 0 -> 0 (0.0%) | 1280 -> 1470 (+14.8%) |
| examples/array_cross_region.velo / vm | 22850 -> 23870 (+4.5%) | 22850 -> 23870 (+4.5%) | 0 -> 0 (0.0%) | 1300 -> 1160 (-10.8%) |
| examples/array_cross_region.velo / native | 9660 -> 6080 (-37.1%) | 9660 -> 6080 (-37.1%) | 0 -> 0 (0.0%) | 1460 -> 1270 (-13.0%) |
| examples/array_iteration.velo / vm | 30241 -> 34720 (+14.8%) | 30241 -> 34720 (+14.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/array_iteration.velo / native | 12830 -> 16820 (+31.1%) | 12830 -> 16820 (+31.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_await_loop.velo / vm | 8192 -> 8192 (+0.0%) | 13480 -> 15430 (+14.5%) | 0 -> 0 (0.0%) | 1024 -> 1024 (+0.0%) |
| examples/async_await_loop.velo / native | 3720 -> 1024 (-72.5%) | 3720 -> 4410 (+18.5%) | 0 -> 0 (0.0%) | 512 -> 970 (+89.5%) |
| examples/async_await_reread.velo / vm | 14520 -> 15591 (+7.4%) | 14520 -> 15591 (+7.4%) | 0 -> 0 (0.0%) | 1280 -> 1920 (+50.0%) |
| examples/async_await_reread.velo / native | 8320 -> 4130 (-50.4%) | 8320 -> 4130 (-50.4%) | 0 -> 0 (0.0%) | 1320 -> 900 (-31.8%) |
| examples/async_await_scalar.velo / vm | 13610 -> 19770 (+45.3%) | 13610 -> 19770 (+45.3%) | 0 -> 0 (0.0%) | 1320 -> 1920 (+45.5%) |
| examples/async_await_scalar.velo / native | 3960 -> 4460 (+12.6%) | 3960 -> 4460 (+12.6%) | 0 -> 0 (0.0%) | 2270 -> 1170 (-48.5%) |
| examples/async_await_string.velo / vm | 14540 -> 14610 (+0.5%) | 14540 -> 14610 (+0.5%) | 0 -> 0 (0.0%) | 1400 -> 1600 (+14.3%) |
| examples/async_await_string.velo / native | 4830 -> 7100 (+47.0%) | 4830 -> 7100 (+47.0%) | 0 -> 0 (0.0%) | 2150 -> 3610 (+67.9%) |
| examples/async_bare_container.velo / vm | 23761 -> 21910 (-7.8%) | 23761 -> 21910 (-7.8%) | 0 -> 0 (0.0%) | 1730 -> 1280 (-26.0%) |
| examples/async_bare_container.velo / native | 7180 -> 8090 (+12.7%) | 7180 -> 8090 (+12.7%) | 0 -> 0 (0.0%) | 1610 -> 1520 (-5.6%) |
| examples/async_bare_list.velo / vm | 22510 -> 26630 (+18.3%) | 22510 -> 26630 (+18.3%) | 0 -> 0 (0.0%) | 2090 -> 1870 (-10.5%) |
| examples/async_bare_list.velo / native | 3930 -> 7070 (+79.9%) | 3930 -> 7070 (+79.9%) | 0 -> 0 (0.0%) | 1350 -> 1680 (+24.4%) |
| examples/async_bare_struct_containers.velo / vm | 17850 -> 21130 (+18.4%) | 17850 -> 21130 (+18.4%) | 0 -> 0 (0.0%) | 1820 -> 1570 (-13.7%) |
| examples/async_bare_struct_containers.velo / native | 12850 -> 7710 (-40.0%) | 12850 -> 7710 (-40.0%) | 0 -> 0 (0.0%) | 2230 -> 2840 (+27.4%) |
| examples/async_file.velo / vm | 64880 -> 49380 (-23.9%) | 64880 -> 49380 (-23.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_file.velo / native | 54780 -> 53620 (-2.1%) | 54780 -> 53620 (-2.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_grandchild_byref_arg.velo / vm | 20050 -> 24090 (+20.1%) | 20050 -> 24090 (+20.1%) | 0 -> 0 (0.0%) | 3180 -> 3550 (+11.6%) |
| examples/async_grandchild_byref_arg.velo / native | 7050 -> 7080 (+0.4%) | 7050 -> 7080 (+0.4%) | 0 -> 0 (0.0%) | 1550 -> 2030 (+31.0%) |
| examples/async_grandchildren.velo / vm | 17460 -> 17960 (+2.9%) | 17460 -> 17960 (+2.9%) | 0 -> 0 (0.0%) | 1230 -> 1530 (+24.4%) |
| examples/async_grandchildren.velo / native | 3810 -> 4260 (+11.8%) | 3810 -> 4260 (+11.8%) | 0 -> 0 (0.0%) | 1160 -> 3840 (+231.0%) |
| examples/async_guard.velo / vm | 8060 -> 11680 (+44.9%) | 8060 -> 11680 (+44.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_guard.velo / native | 3070 -> 2820 (-8.1%) | 3070 -> 2820 (-8.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_match_collection.velo / vm | 9530 -> 10290 (+8.0%) | 9530 -> 10290 (+8.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_match_collection.velo / native | 1870 -> 3070 (+64.2%) | 1870 -> 3070 (+64.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_math.velo / vm | 7370 -> 9750 (+32.3%) | 7370 -> 9750 (+32.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_math.velo / native | 4720 -> 3840 (-18.6%) | 4720 -> 3840 (-18.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_method.velo / vm | 11430 -> 15560 (+36.1%) | 11430 -> 15560 (+36.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_method.velo / native | 4760 -> 4220 (-11.3%) | 4760 -> 4220 (-11.3%) | 0 -> 0 (0.0%) | 1350 -> 1370 (+1.5%) |
| examples/async_nested_domains.velo / vm | 21361 -> 22560 (+5.6%) | 21361 -> 22560 (+5.6%) | 0 -> 0 (0.0%) | 7600 -> 8520 (+12.1%) |
| examples/async_nested_domains.velo / native | 11090 -> 5590 (-49.6%) | 11090 -> 5590 (-49.6%) | 0 -> 0 (0.0%) | 4750 -> 1920 (-59.6%) |
| examples/async_range.velo / vm | 11380 -> 7210 (-36.6%) | 11380 -> 7210 (-36.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_range.velo / native | 2440 -> 1330 (-45.5%) | 2440 -> 1330 (-45.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_struct.velo / vm | 9280 -> 10520 (+13.4%) | 9280 -> 10520 (+13.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_struct.velo / native | 4220 -> 2590 (-38.6%) | 4220 -> 2590 (-38.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_struct_boundary.velo / vm | 16900 -> 18620 (+10.2%) | 16900 -> 18620 (+10.2%) | 0 -> 0 (0.0%) | 1550 -> 1821 (+17.5%) |
| examples/async_struct_boundary.velo / native | 5250 -> 6840 (+30.3%) | 5250 -> 6840 (+30.3%) | 0 -> 0 (0.0%) | 3400 -> 2770 (-18.5%) |
| examples/async_struct_container.velo / vm | 17500 -> 18170 (+3.8%) | 17500 -> 18170 (+3.8%) | 0 -> 0 (0.0%) | 1360 -> 1230 (-9.6%) |
| examples/async_struct_container.velo / native | 7290 -> 6290 (-13.7%) | 7290 -> 6290 (-13.7%) | 0 -> 0 (0.0%) | 1650 -> 1640 (-0.6%) |
| examples/async_struct_dict.velo / vm | 29360 -> 21130 (-28.0%) | 29360 -> 21130 (-28.0%) | 0 -> 0 (0.0%) | 1440 -> 1290 (-10.4%) |
| examples/async_struct_dict.velo / native | 5940 -> 7900 (+33.0%) | 5940 -> 7900 (+33.0%) | 0 -> 0 (0.0%) | 1360 -> 1420 (+4.4%) |
| examples/async_struct_graph.velo / vm | 18640 -> 21500 (+15.3%) | 18640 -> 21500 (+15.3%) | 0 -> 0 (0.0%) | 1780 -> 1440 (-19.1%) |
| examples/async_struct_graph.velo / native | 4870 -> 5550 (+14.0%) | 4870 -> 5550 (+14.0%) | 0 -> 0 (0.0%) | 1410 -> 2220 (+57.4%) |
| examples/async_struct_list.velo / vm | 17620 -> 18960 (+7.6%) | 17620 -> 18960 (+7.6%) | 0 -> 0 (0.0%) | 1460 -> 1240 (-15.1%) |
| examples/async_struct_list.velo / native | 8270 -> 3860 (-53.3%) | 8270 -> 3860 (-53.3%) | 0 -> 0 (0.0%) | 6610 -> 2250 (-66.0%) |
| examples/async_struct_str.velo / vm | 19280 -> 19230 (-0.3%) | 19280 -> 19230 (-0.3%) | 0 -> 0 (0.0%) | 1440 -> 1300 (-9.7%) |
| examples/async_struct_str.velo / native | 5200 -> 4920 (-5.4%) | 5200 -> 4920 (-5.4%) | 0 -> 0 (0.0%) | 1980 -> 2090 (+5.6%) |
| examples/async_struct_tree.velo / vm | 21390 -> 24150 (+12.9%) | 21390 -> 24150 (+12.9%) | 0 -> 0 (0.0%) | 1830 -> 1220 (-33.3%) |
| examples/async_struct_tree.velo / native | 8330 -> 6200 (-25.6%) | 8330 -> 6200 (-25.6%) | 0 -> 0 (0.0%) | 1520 -> 1500 (-1.3%) |
| examples/async_tally.velo / vm | 9930 -> 9840 (-0.9%) | 9930 -> 9840 (-0.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_tally.velo / native | 2560 -> 3280 (+28.1%) | 2560 -> 3280 (+28.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/autograd_basic.velo / vm | 27170 -> 26290 (-3.2%) | 27170 -> 26290 (-3.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/autograd_basic.velo / native | 12460 -> 11810 (-5.2%) | 12460 -> 11810 (-5.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/axis_reductions.velo / vm | 48620 -> 54880 (+12.9%) | 48620 -> 54880 (+12.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/axis_reductions.velo / native | 23120 -> 25500 (+10.3%) | 23120 -> 25500 (+10.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/binary_trees.velo / vm | 81160 -> 83471 (+2.8%) | 81160 -> 83471 (+2.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/binary_trees.velo / native | 14640 -> 13790 (-5.8%) | 14640 -> 13790 (-5.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/bits.velo / vm | 19560 -> 28711 (+46.8%) | 19560 -> 28711 (+46.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/bits.velo / native | 8120 -> 8230 (+1.4%) | 8120 -> 8230 (+1.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/booleans.velo / vm | 10230 -> 13960 (+36.5%) | 10230 -> 13960 (+36.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/booleans.velo / native | 330 -> 180 (-45.5%) | 330 -> 180 (-45.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/bubblesort.velo / vm | 74491 -> 76780 (+3.1%) | 74491 -> 76780 (+3.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/bubblesort.velo / native | 15970 -> 17580 (+10.1%) | 15970 -> 17580 (+10.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/bytes_basics.velo / vm | 27510 -> 32791 (+19.2%) | 27510 -> 32791 (+19.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/bytes_basics.velo / native | 7950 -> 8020 (+0.9%) | 7950 -> 8020 (+0.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/calc_flat.velo / vm | 251088955 -> 251510095 (+0.2%) | 251088955 -> 251510095 (+0.2%) | 1 -> 1 (+0.0%) | - -> - |
| examples/calc_flat.velo / native | 98287986 -> 97135585 (-1.2%) | 98287986 -> 97135585 (-1.2%) | 1 -> 1 (+0.0%) | - -> - |
| examples/chan_bounded.velo / vm | 18960 -> 18621 (-1.8%) | 18960 -> 18621 (-1.8%) | 0 -> 0 (0.0%) | 4940 -> 6430 (+30.2%) |
| examples/chan_bounded.velo / native | 6960 -> 4650 (-33.2%) | 6960 -> 4650 (-33.2%) | 0 -> 0 (0.0%) | 1630 -> 1650 (+1.2%) |
| examples/chan_close.velo / vm | 16410 -> 18340 (+11.8%) | 16410 -> 18340 (+11.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/chan_close.velo / native | 1120 -> 1810 (+61.6%) | 1120 -> 1810 (+61.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/chan_domain_match.velo / vm | 20180 -> 19250 (-4.6%) | 20180 -> 19250 (-4.6%) | 0 -> 0 (0.0%) | 1980 -> 2070 (+4.5%) |
| examples/chan_domain_match.velo / native | 6390 -> 5420 (-15.2%) | 6390 -> 5420 (-15.2%) | 0 -> 0 (0.0%) | 1530 -> 1360 (-11.1%) |
| examples/chan_forwarder.velo / vm | 18890 -> 35090 (+85.8%) | 18890 -> 35090 (+85.8%) | 0 -> 0 (0.0%) | 19950 -> 22610 (+13.3%) |
| examples/chan_forwarder.velo / native | 5020 -> 4030 (-19.7%) | 5020 -> 4030 (-19.7%) | 0 -> 0 (0.0%) | 7960 -> 6480 (-18.6%) |
| examples/chan_owner_backpressure.velo / vm | 17460 -> 24180 (+38.5%) | 17460 -> 24180 (+38.5%) | 0 -> 0 (0.0%) | 4960 -> 10430 (+110.3%) |
| examples/chan_owner_backpressure.velo / native | 4070 -> 5410 (+32.9%) | 4070 -> 5410 (+32.9%) | 0 -> 0 (0.0%) | 1040 -> 1750 (+68.3%) |
| examples/chan_owner_feeds.velo / vm | 17720 -> 17620 (-0.6%) | 17720 -> 17620 (-0.6%) | 0 -> 0 (0.0%) | 2420 -> 3000 (+24.0%) |
| examples/chan_owner_feeds.velo / native | 8240 -> 4550 (-44.8%) | 8240 -> 4550 (-44.8%) | 0 -> 0 (0.0%) | 1130 -> 2090 (+85.0%) |
| examples/chan_owner_recv.velo / vm | 23160 -> 23860 (+3.0%) | 23160 -> 23860 (+3.0%) | 0 -> 0 (0.0%) | 15141 -> 11390 (-24.8%) |
| examples/chan_owner_recv.velo / native | 4870 -> 4630 (-4.9%) | 4870 -> 4630 (-4.9%) | 0 -> 0 (0.0%) | 2740 -> 4410 (+60.9%) |
| examples/chan_producer_branches.velo / vm | 15630 -> 18280 (+17.0%) | 15630 -> 18280 (+17.0%) | 0 -> 0 (0.0%) | 9561 -> 8620 (-9.8%) |
| examples/chan_producer_branches.velo / native | 5290 -> 4520 (-14.6%) | 5290 -> 4520 (-14.6%) | 0 -> 0 (0.0%) | 1970 -> 1770 (-10.2%) |
| examples/chan_recv_byref.velo / vm | 21900 -> 18200 (-16.9%) | 21900 -> 18200 (-16.9%) | 0 -> 0 (0.0%) | 8670 -> 9490 (+9.5%) |
| examples/chan_recv_byref.velo / native | 4060 -> 3900 (-3.9%) | 4060 -> 3900 (-3.9%) | 0 -> 0 (0.0%) | 2580 -> 2460 (-4.7%) |
| examples/chan_sync_helper.velo / vm | 22820 -> 19401 (-15.0%) | 22820 -> 19401 (-15.0%) | 0 -> 0 (0.0%) | 6960 -> 5510 (-20.8%) |
| examples/chan_sync_helper.velo / native | 7950 -> 4920 (-38.1%) | 7950 -> 4920 (-38.1%) | 0 -> 0 (0.0%) | 1180 -> 1030 (-12.7%) |
| examples/chan_two_consumers.velo / vm | 18440 -> 26320 (+42.7%) | 18440 -> 26320 (+42.7%) | 0 -> 0 (0.0%) | 12240 -> 14930 (+22.0%) |
| examples/chan_two_consumers.velo / native | 6080 -> 5180 (-14.8%) | 6080 -> 5180 (-14.8%) | 0 -> 0 (0.0%) | 4320 -> 3250 (-24.8%) |
| examples/channels.velo / vm | 22060 -> 22930 (+3.9%) | 22060 -> 22930 (+3.9%) | 0 -> 0 (0.0%) | 12770 -> 15280 (+19.7%) |
| examples/channels.velo / native | 8760 -> 4590 (-47.6%) | 8760 -> 4590 (-47.6%) | 0 -> 0 (0.0%) | 4040 -> 4190 (+3.7%) |
| examples/char_result.velo / vm | 14380 -> 18390 (+27.9%) | 14380 -> 18390 (+27.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/char_result.velo / native | 300 -> 300 (+0.0%) | 300 -> 300 (+0.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/chart_page.velo / vm | 1400535 -> 1566145 (+11.8%) | 1400535 -> 1566145 (+11.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/chart_page.velo / native | 442282 -> 547702 (+23.8%) | 442282 -> 547702 (+23.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/chart_svg.velo / vm | 789434 -> 1018964 (+29.1%) | 789434 -> 1018964 (+29.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/chart_svg.velo / native | 256461 -> 274671 (+7.1%) | 256461 -> 274671 (+7.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/closures.velo / vm | 20090 -> 24880 (+23.8%) | 20090 -> 24880 (+23.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/closures.velo / native | 10250 -> 6690 (-34.7%) | 10250 -> 6690 (-34.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/command_args.velo / vm | 17741 -> 23440 (+32.1%) | 17741 -> 23440 (+32.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/command_args.velo / native | 2230 -> 2510 (+12.6%) | 2230 -> 2510 (+12.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/command_dispatch.velo / vm | 8080 -> 8760 (+8.4%) | 8080 -> 8760 (+8.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/command_dispatch.velo / native | 2080 -> 1960 (-5.8%) | 2080 -> 1960 (-5.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/compile_reflection.velo / vm | 22210 -> 27560 (+24.1%) | 22210 -> 27560 (+24.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/compile_reflection.velo / native | 5700 -> 4240 (-25.6%) | 5700 -> 4240 (-25.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/comprehension_iterables.velo / vm | 20300 -> 25240 (+24.3%) | 20300 -> 25240 (+24.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/comprehension_iterables.velo / native | 5100 -> 4410 (-13.5%) | 5100 -> 4410 (-13.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/comprehensions.velo / vm | 22050 -> 23980 (+8.8%) | 22050 -> 23980 (+8.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/comprehensions.velo / native | 3600 -> 7910 (+119.7%) | 3600 -> 7910 (+119.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/concurrency.velo / vm | 16310 -> 17480 (+7.2%) | 16310 -> 17480 (+7.2%) | 0 -> 0 (0.0%) | 10880 -> 12210 (+12.2%) |
| examples/concurrency.velo / native | 4250 -> 4880 (+14.8%) | 4250 -> 4880 (+14.8%) | 0 -> 0 (0.0%) | 3340 -> 1290 (-61.4%) |
| examples/const_generics.velo / vm | 23830 -> 26850 (+12.7%) | 23830 -> 26850 (+12.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/const_generics.velo / native | 5680 -> 5920 (+4.2%) | 5680 -> 5920 (+4.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/const_tables.velo / vm | 24280 -> 27740 (+14.3%) | 24280 -> 27740 (+14.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/const_tables.velo / native | 6790 -> 7560 (+11.3%) | 6790 -> 7560 (+11.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/control_flow.velo / vm | 16550 -> 17480 (+5.6%) | 16550 -> 17480 (+5.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/control_flow.velo / native | 190 -> 210 (+10.5%) | 190 -> 210 (+10.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_for.velo / vm | 30540 -> 31071 (+1.7%) | 30540 -> 31071 (+1.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_for.velo / native | 960 -> 2150 (+124.0%) | 960 -> 2150 (+124.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_for_list.velo / vm | 102790 -> 106210 (+3.3%) | 102790 -> 106210 (+3.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_for_list.velo / native | 11650 -> 13390 (+14.9%) | 11650 -> 13390 (+14.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_index_scan.velo / vm | 14671 -> 18070 (+23.2%) | 14671 -> 18070 (+23.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_index_scan.velo / native | 2860 -> 2280 (-20.3%) | 2860 -> 2280 (-20.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_loop.velo / vm | 35631 -> 37070 (+4.0%) | 35631 -> 37070 (+4.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_loop.velo / native | 1570 -> 3020 (+92.4%) | 1570 -> 3020 (+92.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_scan.velo / vm | 13580 -> 14850 (+9.4%) | 13580 -> 14850 (+9.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_scan.velo / native | 2520 -> 2620 (+4.0%) | 2520 -> 2620 (+4.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_search.velo / vm | 16880 -> 18270 (+8.2%) | 16880 -> 18270 (+8.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_search.velo / native | 680 -> 620 (-8.8%) | 680 -> 620 (-8.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_set.velo / vm | 14330 -> 19320 (+34.8%) | 14330 -> 19320 (+34.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_set.velo / native | 4370 -> 4400 (+0.7%) | 4370 -> 4400 (+0.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/copy_on_write.velo / vm | 23170 -> 20590 (-11.1%) | 23170 -> 20590 (-11.1%) | 0 -> 0 (0.0%) | 1160 -> 1180 (+1.7%) |
| examples/copy_on_write.velo / native | 5470 -> 5370 (-1.8%) | 5470 -> 5370 (-1.8%) | 0 -> 0 (0.0%) | 1340 -> 1460 (+9.0%) |
| examples/cuda_hello.velo / vm | 357478862 -> 607565001 (+70.0%) | 357478862 -> 607565001 (+70.0%) | 1 -> 1 (+0.0%) | - -> - |
| examples/cuda_hello.velo / native | 190263818 -> 191179389 (+0.5%) | 190263818 -> 191179389 (+0.5%) | 1 -> 1 (+0.0%) | - -> - |
| examples/dataflow.velo / vm | 15980 -> 17690 (+10.7%) | 15980 -> 17690 (+10.7%) | 0 -> 0 (0.0%) | 10880 -> 10910 (+0.3%) |
| examples/dataflow.velo / native | 4660 -> 4580 (-1.7%) | 4660 -> 4580 (-1.7%) | 0 -> 0 (0.0%) | 2180 -> 3410 (+56.4%) |
| examples/datasets_demo.velo / vm | 28080 -> 36280 (+29.2%) | 28080 -> 36280 (+29.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/datasets_demo.velo / native | 7650 -> 6750 (-11.8%) | 7650 -> 6750 (-11.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/datetime.velo / vm | 41190 -> 46220 (+12.2%) | 41190 -> 46220 (+12.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/datetime.velo / native | 15640 -> 14110 (-9.8%) | 15640 -> 14110 (-9.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/default_args.velo / vm | 24220 -> 29610 (+22.3%) | 24220 -> 29610 (+22.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/default_args.velo / native | 5490 -> 6030 (+9.8%) | 5490 -> 6030 (+9.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/deferred_gate.velo / vm | 20920 -> 24920 (+19.1%) | 20920 -> 24920 (+19.1%) | 0 -> 0 (0.0%) | 10022609 -> 10020726 (-0.0%) |
| examples/deferred_gate.velo / native | 10290 -> 8870 (-13.8%) | 10290 -> 8870 (-13.8%) | 0 -> 0 (0.0%) | 10018969 -> 10015905 (-0.0%) |
| examples/derive.velo / vm | 26250 -> 27600 (+5.1%) | 26250 -> 27600 (+5.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/derive.velo / native | 8280 -> 7820 (-5.6%) | 8280 -> 7820 (-5.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/derive_iter.velo / vm | 55900 -> 63260 (+13.2%) | 55900 -> 63260 (+13.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/derive_iter.velo / native | 23180 -> 18270 (-21.2%) | 23180 -> 18270 (-21.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/derive_name.velo / vm | 19820 -> 21760 (+9.8%) | 19820 -> 21760 (+9.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/derive_name.velo / native | 5900 -> 4500 (-23.7%) | 5900 -> 4500 (-23.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/dict_compare.velo / vm | 19380 -> 24560 (+26.7%) | 19380 -> 24560 (+26.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/dict_compare.velo / native | 5490 -> 4740 (-13.7%) | 5490 -> 4740 (-13.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/dict_int_match.velo / vm | 17150 -> 20980 (+22.3%) | 17150 -> 20980 (+22.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/dict_int_match.velo / native | 2530 -> 3560 (+40.7%) | 2530 -> 3560 (+40.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/dict_int_mutate.velo / vm | 19190 -> 22820 (+18.9%) | 19190 -> 22820 (+18.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/dict_int_mutate.velo / native | 4160 -> 3130 (-24.8%) | 4160 -> 3130 (-24.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/dicts.velo / vm | 20200 -> 22870 (+13.2%) | 20200 -> 22870 (+13.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/dicts.velo / native | 2610 -> 4420 (+69.3%) | 2610 -> 4420 (+69.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/domain_deadline.velo / vm | 16310 -> 17460 (+7.1%) | 16310 -> 17460 (+7.1%) | 0 -> 0 (0.0%) | 3220 -> 2820 (-12.4%) |
| examples/domain_deadline.velo / native | 4620 -> 4770 (+3.2%) | 4620 -> 4770 (+3.2%) | 0 -> 0 (0.0%) | 1730 -> 1780 (+2.9%) |
| examples/domain_escape_error.velo / vm | 21820 -> 22720 (+4.1%) | 21820 -> 22720 (+4.1%) | 0 -> 0 (0.0%) | 2740 -> 3280 (+19.7%) |
| examples/domain_escape_error.velo / native | 20350 -> 10620 (-47.8%) | 20350 -> 10620 (-47.8%) | 0 -> 0 (0.0%) | 4550 -> 2800 (-38.5%) |
| examples/domain_in_loop.velo / vm | 16580 -> 17840 (+7.6%) | 16580 -> 17840 (+7.6%) | 0 -> 0 (0.0%) | 1690 -> 1520 (-10.1%) |
| examples/domain_in_loop.velo / native | 3460 -> 7000 (+102.3%) | 3460 -> 7000 (+102.3%) | 0 -> 0 (0.0%) | 790 -> 1200 (+51.9%) |
| examples/domain_sleep.velo / vm | 15520 -> 19860 (+28.0%) | 15520 -> 19860 (+28.0%) | 0 -> 0 (0.0%) | 2500 -> 1170 (-53.2%) |
| examples/domain_sleep.velo / native | 3640 -> 5860 (+61.0%) | 3640 -> 5860 (+61.0%) | 0 -> 0 (0.0%) | 540 -> 830 (+53.7%) |
| examples/dotted.velo / vm | 16080 -> 18250 (+13.5%) | 16080 -> 18250 (+13.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/dotted.velo / native | 1930 -> 2560 (+32.6%) | 1930 -> 2560 (+32.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/double_buffer.velo / vm | 19170 -> 17950 (-6.4%) | 19170 -> 17950 (-6.4%) | 0 -> 0 (0.0%) | 8630 -> 10380 (+20.3%) |
| examples/double_buffer.velo / native | 5480 -> 5860 (+6.9%) | 5480 -> 5860 (+6.9%) | 0 -> 0 (0.0%) | 4700 -> 5200 (+10.6%) |
| examples/elementwise_kernels.velo / vm | 41521 -> 40560 (-2.3%) | 41521 -> 40560 (-2.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/elementwise_kernels.velo / native | 24520 -> 28630 (+16.8%) | 24520 -> 28630 (+16.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/entry_fallible_str_faults.velo / vm | 21351 -> 27040 (+26.6%) | 21351 -> 27040 (+26.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/entry_fallible_str_faults.velo / native | 3020 -> 4520 (+49.7%) | 3020 -> 4520 (+49.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/entry_none_result.velo / vm | 19420 -> 18001 (-7.3%) | 19420 -> 18001 (-7.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/entry_none_result.velo / native | 2820 -> 3240 (+14.9%) | 2820 -> 3240 (+14.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/enum_main.velo / vm | 12700 -> 15760 (+24.1%) | 12700 -> 15760 (+24.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/enum_main.velo / native | 110 -> 120 (+9.1%) | 110 -> 120 (+9.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/enums.velo / vm | 13561 -> 14810 (+9.2%) | 13561 -> 14810 (+9.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/enums.velo / native | 120 -> 130 (+8.3%) | 120 -> 130 (+8.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/errors.velo / vm | 18800 -> 22970 (+22.2%) | 18800 -> 22970 (+22.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/errors.velo / native | 3840 -> 5300 (+38.0%) | 3840 -> 5300 (+38.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/escape_join.velo / vm | 15170 -> 16970 (+11.9%) | 15170 -> 16970 (+11.9%) | 0 -> 0 (0.0%) | 6860 -> 11240 (+63.8%) |
| examples/escape_join.velo / native | 7440 -> 6360 (-14.5%) | 7440 -> 6360 (-14.5%) | 0 -> 0 (0.0%) | 2540 -> 2490 (-2.0%) |
| examples/expr_tree.velo / vm | 20150 -> 22300 (+10.7%) | 20150 -> 22300 (+10.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/expr_tree.velo / native | 1850 -> 1700 (-8.1%) | 1850 -> 1700 (-8.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/extern_bool.velo / vm | 30780 -> 29021 (-5.7%) | 30780 -> 29021 (-5.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/extern_bool.velo / native | 6580 -> 6760 (+2.7%) | 6580 -> 6760 (+2.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/extern_out.velo / vm | 26540 -> 27330 (+3.0%) | 26540 -> 27330 (+3.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/extern_out.velo / native | 5370 -> 2580 (-52.0%) | 5370 -> 2580 (-52.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/extern_view.velo / vm | 28470 -> 30950 (+8.7%) | 28470 -> 30950 (+8.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/extern_view.velo / native | 4780 -> 5090 (+6.5%) | 4780 -> 5090 (+6.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/fallible_generator.velo / vm | 27771 -> 33370 (+20.2%) | 27771 -> 33370 (+20.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/fallible_generator.velo / native | 4030 -> 3780 (-6.2%) | 4030 -> 3780 (-6.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/fallible_tuple.velo / vm | 24710 -> 23110 (-6.5%) | 24710 -> 23110 (-6.5%) | 0 -> 0 (0.0%) | 1230 -> 1710 (+39.0%) |
| examples/fallible_tuple.velo / native | 5820 -> 5270 (-9.5%) | 5820 -> 5270 (-9.5%) | 0 -> 0 (0.0%) | 1620 -> 1510 (-6.8%) |
| examples/fanout.velo / vm | 15790 -> 19980 (+26.5%) | 15790 -> 19980 (+26.5%) | 0 -> 0 (0.0%) | 1790 -> 1150 (-35.8%) |
| examples/fanout.velo / native | 4290 -> 10500 (+144.8%) | 4290 -> 10500 (+144.8%) | 0 -> 0 (0.0%) | 2060 -> 1180 (-42.7%) |
| examples/fanout_list.velo / vm | 15060 -> 16051 (+6.6%) | 15060 -> 16051 (+6.6%) | 0 -> 0 (0.0%) | 1780 -> 1300 (-27.0%) |
| examples/fanout_list.velo / native | 3810 -> 5470 (+43.6%) | 3810 -> 5470 (+43.6%) | 0 -> 0 (0.0%) | 1280 -> 1320 (+3.1%) |
| examples/field_defaults.velo / vm | 12031 -> 17210 (+43.0%) | 12031 -> 17210 (+43.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/field_defaults.velo / native | 1560 -> 1860 (+19.2%) | 1560 -> 1860 (+19.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/flags_enum.velo / vm | 15090 -> 17020 (+12.8%) | 15090 -> 17020 (+12.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/flags_enum.velo / native | 170 -> 180 (+5.9%) | 170 -> 180 (+5.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/fs_seek.velo / vm | 61360 -> 68070 (+10.9%) | 61360 -> 68070 (+10.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/fs_seek.velo / native | 59211 -> 57950 (-2.1%) | 59211 -> 57950 (-2.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/function_value_tables.velo / vm | 33801 -> 37640 (+11.4%) | 33801 -> 37640 (+11.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/function_value_tables.velo / native | 10360 -> 15050 (+45.3%) | 10360 -> 15050 (+45.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/functions.velo / vm | 13710 -> 17390 (+26.8%) | 13710 -> 17390 (+26.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/functions.velo / native | 1060 -> 930 (-12.3%) | 1060 -> 930 (-12.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/gather_sum.velo / vm | 13960 -> 19290 (+38.2%) | 13960 -> 19290 (+38.2%) | 0 -> 0 (0.0%) | 1610 -> 1260 (-21.7%) |
| examples/gather_sum.velo / native | 8460 -> 5290 (-37.5%) | 8460 -> 5290 (-37.5%) | 0 -> 0 (0.0%) | 1050 -> 870 (-17.1%) |
| examples/generator_tasks.velo / vm | 23700 -> 26200 (+10.5%) | 23700 -> 26200 (+10.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/generator_tasks.velo / native | 2200 -> 3780 (+71.8%) | 2200 -> 3780 (+71.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/generic_struct_cross.velo / vm | 18541 -> 20480 (+10.5%) | 18541 -> 20480 (+10.5%) | 0 -> 0 (0.0%) | 1350 -> 1300 (-3.7%) |
| examples/generic_struct_cross.velo / native | 7930 -> 7110 (-10.3%) | 7930 -> 7110 (-10.3%) | 0 -> 0 (0.0%) | 6190 -> 3630 (-41.4%) |
| examples/generic_struct_graph_cross.velo / vm | 16360 -> 21340 (+30.4%) | 16360 -> 21340 (+30.4%) | 0 -> 0 (0.0%) | 1270 -> 1320 (+3.9%) |
| examples/generic_struct_graph_cross.velo / native | 7090 -> 5450 (-23.1%) | 7090 -> 5450 (-23.1%) | 0 -> 0 (0.0%) | 1980 -> 1820 (-8.1%) |
| examples/generics.velo / vm | 17680 -> 20660 (+16.9%) | 17680 -> 20660 (+16.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/generics.velo / native | 2580 -> 2400 (-7.0%) | 2580 -> 2400 (-7.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/grad_descent.velo / vm | 224621 -> 212041 (-5.6%) | 224621 -> 212041 (-5.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/grad_descent.velo / native | 150491 -> 159220 (+5.8%) | 150491 -> 159220 (+5.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/image.velo / vm | new | new | new | new |
| examples/image.velo / native | new | new | new | new |
| examples/inline_await.velo / vm | 19180 -> 18180 (-5.2%) | 19180 -> 18180 (-5.2%) | 0 -> 0 (0.0%) | 1710 -> 1380 (-19.3%) |
| examples/inline_await.velo / native | 3590 -> 3110 (-13.4%) | 3590 -> 3110 (-13.4%) | 0 -> 0 (0.0%) | 770 -> 790 (+2.6%) |
| examples/inventory.velo / vm | 84720 -> 100340 (+18.4%) | 84720 -> 100340 (+18.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/inventory.velo / native | 40720 -> 37780 (-7.2%) | 40720 -> 37780 (-7.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/lambda_in_async.velo / vm | 14980 -> 19470 (+30.0%) | 14980 -> 19470 (+30.0%) | 0 -> 0 (0.0%) | 1440 -> 1320 (-8.3%) |
| examples/lambda_in_async.velo / native | 4180 -> 2540 (-39.2%) | 4180 -> 2540 (-39.2%) | 0 -> 0 (0.0%) | 1920 -> 4380 (+128.1%) |
| examples/linked_list.velo / vm | 13190 -> 15080 (+14.3%) | 13190 -> 15080 (+14.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/linked_list.velo / native | 2180 -> 1360 (-37.6%) | 2180 -> 1360 (-37.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/list_of_sums.velo / vm | 25010 -> 22411 (-10.4%) | 25010 -> 22411 (-10.4%) | 0 -> 0 (0.0%) | 1330 -> 1390 (+4.5%) |
| examples/list_of_sums.velo / native | 5510 -> 7620 (+38.3%) | 5510 -> 7620 (+38.3%) | 0 -> 0 (0.0%) | 3660 -> 1450 (-60.4%) |
| examples/list_str_compare.velo / vm | 19071 -> 20820 (+9.2%) | 19071 -> 20820 (+9.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/list_str_compare.velo / native | 2540 -> 1980 (-22.0%) | 2540 -> 1980 (-22.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/lists.velo / vm | 18100 -> 16800 (-7.2%) | 18100 -> 16800 (-7.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/lists.velo / native | 2320 -> 2950 (+27.2%) | 2320 -> 2950 (+27.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/logging_basics.velo / vm | 48530 -> 49461 (+1.9%) | 48530 -> 49461 (+1.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/logging_basics.velo / native | 24480 -> 25760 (+5.2%) | 24480 -> 25760 (+5.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/macro_item.velo / vm | 15500 -> 15310 (-1.2%) | 15500 -> 15310 (-1.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/macro_item.velo / native | 3390 -> 3480 (+2.7%) | 3390 -> 3480 (+2.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/macro_procedural.velo / vm | 14730 -> 15460 (+5.0%) | 14730 -> 15460 (+5.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/macro_procedural.velo / native | 5360 -> 5290 (-1.3%) | 5360 -> 5290 (-1.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/macro_template.velo / vm | 19900 -> 21520 (+8.1%) | 19900 -> 21520 (+8.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/macro_template.velo / native | 5070 -> 4550 (-10.3%) | 5070 -> 4550 (-10.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/mandelbrot.velo / vm | 569052 -> 557212 (-2.1%) | 569052 -> 557212 (-2.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/mandelbrot.velo / native | 72160 -> 70800 (-1.9%) | 72160 -> 70800 (-1.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/match_captures.velo / vm | 20860 -> 18900 (-9.4%) | 20860 -> 18900 (-9.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/match_captures.velo / native | 2450 -> 2170 (-11.4%) | 2450 -> 2170 (-11.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/match_park.velo / vm | 6390 -> 9960 (+55.9%) | 6390 -> 9960 (+55.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/match_park.velo / native | 930 -> 950 (+2.2%) | 930 -> 950 (+2.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/match_strings.velo / vm | 16760 -> 18630 (+11.2%) | 16760 -> 18630 (+11.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/match_strings.velo / native | 3060 -> 3030 (-1.0%) | 3060 -> 3030 (-1.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/math.velo / vm | 19910 -> 24470 (+22.9%) | 19910 -> 24470 (+22.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/math.velo / native | 5260 -> 4500 (-14.4%) | 5260 -> 4500 (-14.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/matmul.velo / vm | 64230 -> 68020 (+5.9%) | 64230 -> 68020 (+5.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/matmul.velo / native | 43710 -> 38640 (-11.6%) | 43710 -> 38640 (-11.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/metal_hello.velo / vm | 21840 -> 28350 (+29.8%) | 21840 -> 28350 (+29.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/metal_hello.velo / native | 3740 -> 3940 (+5.3%) | 3740 -> 3940 (+5.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/mixed_native.velo / vm | 12390 -> 13020 (+5.1%) | 12390 -> 13020 (+5.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/mixed_native.velo / native | 3180 -> 4590 (+44.3%) | 3180 -> 4590 (+44.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/model_roundtrip.velo / vm | 110361 -> 450332 (+308.1%) | 110361 -> 450332 (+308.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/model_roundtrip.velo / native | 86600 -> 149351 (+72.5%) | 86600 -> 149351 (+72.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/multi_generic_struct_cross.velo / vm | 17410 -> 20810 (+19.5%) | 17410 -> 20810 (+19.5%) | 0 -> 0 (0.0%) | 1300 -> 1280 (-1.5%) |
| examples/multi_generic_struct_cross.velo / native | 6020 -> 4810 (-20.1%) | 6020 -> 4810 (-20.1%) | 0 -> 0 (0.0%) | 1760 -> 1470 (-16.5%) |
| examples/mutable_lists.velo / vm | 15660 -> 21200 (+35.4%) | 15660 -> 21200 (+35.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/mutable_lists.velo / native | 3880 -> 2260 (-41.8%) | 3880 -> 2260 (-41.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/named_loop_async.velo / vm | 14930 -> 15001 (+0.5%) | 14930 -> 15001 (+0.5%) | 0 -> 0 (0.0%) | 1780 -> 1030 (-42.1%) |
| examples/named_loop_async.velo / native | 5650 -> 6990 (+23.7%) | 5650 -> 6990 (+23.7%) | 0 -> 0 (0.0%) | 1290 -> 1400 (+8.5%) |
| examples/named_loop_sync.velo / vm | 85290 -> 95280 (+11.7%) | 85290 -> 95280 (+11.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/named_loop_sync.velo / native | 269521 -> 271241 (+0.6%) | 269521 -> 271241 (+0.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/nested_generic_box.velo / vm | 20790 -> 20480 (-1.5%) | 20790 -> 20480 (-1.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/nested_generic_box.velo / native | 5760 -> 5820 (+1.0%) | 5760 -> 5820 (+1.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/nested_generics.velo / vm | 22870 -> 25300 (+10.6%) | 22870 -> 25300 (+10.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/nested_generics.velo / native | 5410 -> 2890 (-46.6%) | 5410 -> 2890 (-46.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/nqueens.velo / vm | 2616651 -> 2331278 (-10.9%) | 2616651 -> 2331278 (-10.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/nqueens.velo / native | 526112 -> 503352 (-4.3%) | 526112 -> 503352 (-4.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/one_liners.velo / vm | 16950 -> 20030 (+18.2%) | 16950 -> 20030 (+18.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/one_liners.velo / native | 1961 -> 1580 (-19.4%) | 1961 -> 1580 (-19.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/opencl_hello.velo / vm | 377280631 -> 420322685 (+11.4%) | 377280631 -> 420322685 (+11.4%) | 1 -> 1 (+0.0%) | - -> - |
| examples/opencl_hello.velo / native | 199142892 -> 210159448 (+5.5%) | 199142892 -> 210159448 (+5.5%) | 1 -> 1 (+0.0%) | - -> - |
| examples/operators.velo / vm | 11950 -> 11370 (-4.9%) | 11950 -> 11370 (-4.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/operators.velo / native | 680 -> 810 (+19.1%) | 680 -> 810 (+19.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/os_sessions.velo / vm | 3760875 -> 4324606 (+15.0%) | 3760875 -> 4324606 (+15.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/os_sessions.velo / native | 3577234 -> 3485152 (-2.6%) | 3577234 -> 3485152 (-2.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/parallel_for_capture.velo / vm | 35440 -> 42081 (+18.7%) | 35440 -> 42081 (+18.7%) | 0 -> 0 (0.0%) | 19470 -> 22600 (+16.1%) |
| examples/parallel_for_capture.velo / native | 7110 -> 4960 (-30.2%) | 7110 -> 4960 (-30.2%) | 0 -> 0 (0.0%) | 4120 -> 3600 (-12.6%) |
| examples/parallel_for_min.velo / vm | 28800 -> 32050 (+11.3%) | 28800 -> 32050 (+11.3%) | 0 -> 0 (0.0%) | 22590 -> 28780 (+27.4%) |
| examples/parallel_for_min.velo / native | 7010 -> 8220 (+17.3%) | 7010 -> 8220 (+17.3%) | 0 -> 0 (0.0%) | 4490 -> 4730 (+5.3%) |
| examples/parallel_for_nd.velo / vm | 24290 -> 23490 (-3.3%) | 24290 -> 23490 (-3.3%) | 0 -> 0 (0.0%) | 16151 -> 18160 (+12.4%) |
| examples/parallel_for_nd.velo / native | 6790 -> 10960 (+61.4%) | 6790 -> 10960 (+61.4%) | 0 -> 0 (0.0%) | 8090 -> 12000 (+48.3%) |
| examples/paths.velo / vm | 138520 -> 141200 (+1.9%) | 138520 -> 141200 (+1.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/paths.velo / native | 58651 -> 127491 (+117.4%) | 58651 -> 127491 (+117.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/pattern_matching.velo / vm | 19730 -> 26220 (+32.9%) | 19730 -> 26220 (+32.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/pattern_matching.velo / native | 2470 -> 2930 (+18.6%) | 2470 -> 2930 (+18.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/poll_loop.velo / vm | 8230 -> 9070 (+10.2%) | 8230 -> 9070 (+10.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/poll_loop.velo / native | 1220 -> 3770 (+209.0%) | 1220 -> 3770 (+209.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/print.velo / vm | 42350 -> 49470 (+16.8%) | 42350 -> 49470 (+16.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/print.velo / native | 17430 -> 15510 (-11.0%) | 17430 -> 15510 (-11.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/priority.velo / vm | 23680 -> 23760 (+0.3%) | 23680 -> 23760 (+0.3%) | 0 -> 0 (0.0%) | 32550 -> 30960 (-4.9%) |
| examples/priority.velo / native | 4790 -> 4020 (-16.1%) | 4790 -> 4020 (-16.1%) | 0 -> 0 (0.0%) | 15620 -> 13540 (-13.3%) |
| examples/protocol_await_result.velo / vm | 16350 -> 14220 (-13.0%) | 16350 -> 14220 (-13.0%) | 0 -> 0 (0.0%) | 1290 -> 1820 (+41.1%) |
| examples/protocol_await_result.velo / native | 7680 -> 3670 (-52.2%) | 7680 -> 3670 (-52.2%) | 0 -> 0 (0.0%) | 2850 -> 1720 (-39.6%) |
| examples/protocol_in_async.velo / vm | 17460 -> 16150 (-7.5%) | 17460 -> 16150 (-7.5%) | 0 -> 0 (0.0%) | 1270 -> 1590 (+25.2%) |
| examples/protocol_in_async.velo / native | 6060 -> 4810 (-20.6%) | 6060 -> 4810 (-20.6%) | 0 -> 0 (0.0%) | 3680 -> 2830 (-23.1%) |
| examples/protocol_list.velo / vm | 20490 -> 21080 (+2.9%) | 20490 -> 21080 (+2.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/protocol_list.velo / native | 3010 -> 1890 (-37.2%) | 3010 -> 1890 (-37.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/protocol_select.velo / vm | 16080 -> 21520 (+33.8%) | 16080 -> 21520 (+33.8%) | 0 -> 0 (0.0%) | 1870 -> 1810 (-3.2%) |
| examples/protocol_select.velo / native | 3960 -> 3260 (-17.7%) | 3960 -> 3260 (-17.7%) | 0 -> 0 (0.0%) | 1380 -> 2720 (+97.1%) |
| examples/protocol_spawn_arg.velo / vm | 22891 -> 22551 (-1.5%) | 22891 -> 22551 (-1.5%) | 0 -> 0 (0.0%) | 1730 -> 1700 (-1.7%) |
| examples/protocol_spawn_arg.velo / native | 7250 -> 6070 (-16.3%) | 7250 -> 6070 (-16.3%) | 0 -> 0 (0.0%) | 1630 -> 1470 (-9.8%) |
| examples/query_as_demo.velo / vm | 7152358 -> 844873 (-88.2%) | 7152358 -> 844873 (-88.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/query_as_demo.velo / native | 232371 -> 244881 (+5.4%) | 232371 -> 244881 (+5.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/random.velo / vm | 19280 -> 21870 (+13.4%) | 19280 -> 21870 (+13.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/random.velo / native | 3620 -> 2820 (-22.1%) | 3620 -> 2820 (-22.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/range.velo / vm | 15230 -> 19360 (+27.1%) | 15230 -> 19360 (+27.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/range.velo / native | 700 -> 770 (+10.0%) | 700 -> 770 (+10.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/refine_narrow.velo / vm | 20831 -> 24300 (+16.7%) | 20831 -> 24300 (+16.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/refine_narrow.velo / native | 2850 -> 1920 (-32.6%) | 2850 -> 1920 (-32.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/refine_of.velo / vm | 24390 -> 27110 (+11.2%) | 24390 -> 27110 (+11.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/refine_of.velo / native | 2200 -> 2270 (+3.2%) | 2200 -> 2270 (+3.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/reflection.velo / vm | 9930 -> 14440 (+45.4%) | 9930 -> 14440 (+45.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/reflection.velo / native | 1870 -> 1460 (-21.9%) | 1870 -> 1460 (-21.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/regex.velo / vm | 44870 -> 64430 (+43.6%) | 44870 -> 64430 (+43.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/regex.velo / native | 18720 -> 26800 (+43.2%) | 18720 -> 26800 (+43.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/safetensors_train_roundtrip.velo / vm | new | new | new | new |
| examples/safetensors_train_roundtrip.velo / native | new | new | new | new |
| examples/secrets.velo / vm | 93840 -> 105340 (+12.3%) | 93840 -> 105340 (+12.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/secrets.velo / native | 25550 -> 18360 (-28.1%) | 25550 -> 18360 (-28.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/select.velo / vm | 22410 -> 19260 (-14.1%) | 22410 -> 19260 (-14.1%) | 0 -> 0 (0.0%) | 3660 -> 4060 (+10.9%) |
| examples/select.velo / native | 5460 -> 4150 (-24.0%) | 5460 -> 4150 (-24.0%) | 0 -> 0 (0.0%) | 1350 -> 1280 (-5.2%) |
| examples/select_multi_byref.velo / vm | 15640 -> 15490 (-1.0%) | 15640 -> 15490 (-1.0%) | 0 -> 0 (0.0%) | 2730 -> 2920 (+7.0%) |
| examples/select_multi_byref.velo / native | 5970 -> 5870 (-1.7%) | 5970 -> 5870 (-1.7%) | 0 -> 0 (0.0%) | 1730 -> 2890 (+67.1%) |
| examples/select_multi_byref_loop.velo / vm | 17980 -> 21150 (+17.6%) | 17980 -> 21150 (+17.6%) | 0 -> 0 (0.0%) | 2940 -> 2920 (-0.7%) |
| examples/select_multi_byref_loop.velo / native | 4050 -> 5120 (+26.4%) | 4050 -> 5120 (+26.4%) | 0 -> 0 (0.0%) | 2710 -> 1520 (-43.9%) |
| examples/select_typed_cases.velo / vm | 17011 -> 21440 (+26.0%) | 17011 -> 21440 (+26.0%) | 0 -> 0 (0.0%) | 2800 -> 2960 (+5.7%) |
| examples/select_typed_cases.velo / native | 6630 -> 6910 (+4.2%) | 6630 -> 6910 (+4.2%) | 0 -> 0 (0.0%) | 3100 -> 3150 (+1.6%) |
| examples/served_counter.velo / vm | 512 -> 512 (+0.0%) | 15250 -> 16710 (+9.6%) | 0 -> 0 (0.0%) | 1024 -> 1024 (+0.0%) |
| examples/served_counter.velo / native | 512 -> 512 (+0.0%) | 4200 -> 4520 (+7.6%) | 0 -> 0 (0.0%) | 1024 -> 1024 (+0.0%) |
| examples/sets.velo / vm | 17200 -> 18481 (+7.4%) | 17200 -> 18481 (+7.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/sets.velo / native | 3080 -> 3800 (+23.4%) | 3080 -> 3800 (+23.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/shapes.velo / vm | 16630 -> 14230 (-14.4%) | 16630 -> 14230 (-14.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/shapes.velo / native | 2610 -> 1460 (-44.1%) | 2610 -> 1460 (-44.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/shared_counter.velo / vm | 113211 -> 113201 (-0.0%) | 113211 -> 113201 (-0.0%) | 0 -> 0 (0.0%) | 321922 -> 326511 (+1.4%) |
| examples/shared_counter.velo / native | 89081 -> 88340 (-0.8%) | 89081 -> 88340 (-0.8%) | 0 -> 0 (0.0%) | 254021 -> 251561 (-1.0%) |
| examples/sizeof.velo / vm | 13640 -> 15390 (+12.8%) | 13640 -> 15390 (+12.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/sizeof.velo / native | 1230 -> 1300 (+5.7%) | 1230 -> 1300 (+5.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/sodium.velo / vm | new | new | new | new |
| examples/sodium.velo / native | new | new | new | new |
| examples/sort.velo / vm | 36390 -> 49140 (+35.0%) | 36390 -> 49140 (+35.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/sort.velo / native | 5450 -> 6650 (+22.0%) | 5450 -> 6650 (+22.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/sql_parse_demo.velo / vm | 294851 -> 306021 (+3.8%) | 294851 -> 306021 (+3.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/sql_parse_demo.velo / native | 88391 -> 89650 (+1.4%) | 88391 -> 89650 (+1.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/sqlite3.velo / vm | 385651 -> 382881 (-0.7%) | 385651 -> 382881 (-0.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/sqlite3.velo / native | 214651 -> 215471 (+0.4%) | 214651 -> 215471 (+0.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/str_comprehensions.velo / vm | 21050 -> 32511 (+54.4%) | 21050 -> 32511 (+54.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/str_comprehensions.velo / native | 6670 -> 6140 (-7.9%) | 6670 -> 6140 (-7.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/str_enum.velo / vm | 21820 -> 29820 (+36.7%) | 21820 -> 29820 (+36.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/str_enum.velo / native | 6540 -> 6190 (-5.4%) | 6540 -> 6190 (-5.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/string_methods.velo / vm | 17540 -> 18550 (+5.8%) | 17540 -> 18550 (+5.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/string_methods.velo / native | 2850 -> 3490 (+22.5%) | 2850 -> 3490 (+22.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/strings.velo / vm | 16120 -> 20360 (+26.3%) | 16120 -> 20360 (+26.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/strings.velo / native | 3330 -> 2100 (-36.9%) | 3330 -> 2100 (-36.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/struct_invariant.velo / vm | 27820 -> 27490 (-1.2%) | 27820 -> 27490 (-1.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/struct_invariant.velo / native | 4350 -> 4750 (+9.2%) | 4350 -> 4750 (+9.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/structs.velo / vm | 26110 -> 34890 (+33.6%) | 26110 -> 34890 (+33.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/structs.velo / native | 5690 -> 5660 (-0.5%) | 5690 -> 5660 (-0.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/subprocess.velo / vm | 61240 -> 69070 (+12.8%) | 61240 -> 69070 (+12.8%) | 0 -> 0 (0.0%) | 12650 -> 15380 (+21.6%) |
| examples/subprocess.velo / native | 19180 -> 24810 (+29.4%) | 19180 -> 24810 (+29.4%) | 0 -> 0 (0.0%) | 4831 -> 22920 (+374.4%) |
| examples/sum_await_result.velo / vm | 15980 -> 12350 (-22.7%) | 15980 -> 12350 (-22.7%) | 0 -> 0 (0.0%) | 1210 -> 1610 (+33.1%) |
| examples/sum_await_result.velo / native | 7800 -> 8160 (+4.6%) | 7800 -> 8160 (+4.6%) | 0 -> 0 (0.0%) | 3740 -> 3720 (-0.5%) |
| examples/sum_in_async.velo / vm | 20110 -> 17741 (-11.8%) | 20110 -> 17741 (-11.8%) | 0 -> 0 (0.0%) | 2120 -> 1320 (-37.7%) |
| examples/sum_in_async.velo / native | 3550 -> 6281 (+76.9%) | 3550 -> 6281 (+76.9%) | 0 -> 0 (0.0%) | 4300 -> 2030 (-52.8%) |
| examples/sum_select.velo / vm | 14620 -> 16290 (+11.4%) | 14620 -> 16290 (+11.4%) | 0 -> 0 (0.0%) | 2360 -> 1850 (-21.6%) |
| examples/sum_select.velo / native | 3260 -> 5560 (+70.6%) | 3260 -> 5560 (+70.6%) | 0 -> 0 (0.0%) | 1820 -> 1940 (+6.6%) |
| examples/sum_spawn_arg.velo / vm | 21750 -> 19680 (-9.5%) | 21750 -> 19680 (-9.5%) | 0 -> 0 (0.0%) | 11450 -> 11020 (-3.8%) |
| examples/sum_spawn_arg.velo / native | 7090 -> 7480 (+5.5%) | 7090 -> 7480 (+5.5%) | 0 -> 0 (0.0%) | 2650 -> 3920 (+47.9%) |
| examples/sys.velo / vm | 19740 -> 23120 (+17.1%) | 19740 -> 23120 (+17.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/sys.velo / native | 2260 -> 3380 (+49.6%) | 2260 -> 3380 (+49.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/task_result.velo / vm | 13570 -> 17280 (+27.3%) | 13570 -> 17280 (+27.3%) | 0 -> 0 (0.0%) | 1520 -> 1770 (+16.4%) |
| examples/task_result.velo / native | 2940 -> 2520 (-14.3%) | 2940 -> 2520 (-14.3%) | 0 -> 0 (0.0%) | 1330 -> 1440 (+8.3%) |
| examples/tensor_kernels.velo / vm | 77301 -> 82430 (+6.6%) | 77301 -> 82430 (+6.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/tensor_kernels.velo / native | 50490 -> 47270 (-6.4%) | 50490 -> 47270 (-6.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/tensor_views.velo / vm | 29960 -> 34890 (+16.5%) | 29960 -> 34890 (+16.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/tensor_views.velo / native | 8330 -> 10740 (+28.9%) | 8330 -> 10740 (+28.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/term_progress.velo / vm | 37150 -> 45840 (+23.4%) | 37150 -> 45840 (+23.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/term_progress.velo / native | 13590 -> 15360 (+13.0%) | 13590 -> 15360 (+13.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/text_report.velo / vm | 66410 -> 77440 (+16.6%) | 66410 -> 77440 (+16.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/text_report.velo / native | 26100 -> 28400 (+8.8%) | 26100 -> 28400 (+8.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/text_scan.velo / vm | 15640 -> 18450 (+18.0%) | 15640 -> 18450 (+18.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/text_scan.velo / native | 3760 -> 3420 (-9.0%) | 3760 -> 3420 (-9.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/toml_settings.velo / vm | new | new | new | new |
| examples/toml_settings.velo / native | new | new | new | new |
| examples/traffic_light.velo / vm | 8360 -> 10170 (+21.7%) | 8360 -> 10170 (+21.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/traffic_light.velo / native | 1100 -> 1340 (+21.8%) | 1100 -> 1340 (+21.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/tuples.velo / vm | 17310 -> 19710 (+13.9%) | 17310 -> 19710 (+13.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/tuples.velo / native | 2050 -> 2440 (+19.0%) | 2050 -> 2440 (+19.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/types.velo / vm | 12440 -> 18930 (+52.2%) | 12440 -> 18930 (+52.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/types.velo / native | 2260 -> 1440 (-36.3%) | 2260 -> 1440 (-36.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/valuetask_in_async.velo / vm | 11130 -> 17340 (+55.8%) | 11130 -> 17340 (+55.8%) | 0 -> 0 (0.0%) | 1730 -> 1150 (-33.5%) |
| examples/valuetask_in_async.velo / native | 2860 -> 2700 (-5.6%) | 2860 -> 2700 (-5.6%) | 0 -> 0 (0.0%) | 1450 -> 3010 (+107.6%) |
| examples/varargs.velo / vm | 25750 -> 28930 (+12.3%) | 25750 -> 28930 (+12.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/varargs.velo / native | 5910 -> 7920 (+34.0%) | 5910 -> 7920 (+34.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/write_file.velo / vm | 64170 -> 58600 (-8.7%) | 64170 -> 58600 (-8.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/write_file.velo / native | 54730 -> 57080 (+4.3%) | 54730 -> 57080 (+4.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/xml_feed.velo / vm | new | new | new | new |
| examples/xml_feed.velo / native | new | new | new | new |
| examples/zlib.velo / vm | new | new | new | new |
| examples/zlib.velo / native | new | new | new | new |
| tests/rss/access_logger_loop.velo / vm | new | new | new | new |
| tests/rss/access_logger_loop.velo / native | new | new | new | new |
| tests/rss/awaited_spawn_carried.velo / vm | new | new | new | new |
| tests/rss/awaited_spawn_carried.velo / native | new | new | new | new |
| tests/rss/awaited_spawn_local.velo / vm | new | new | new | new |
| tests/rss/awaited_spawn_local.velo / native | new | new | new | new |
| tests/rss/awaited_spawn_rebound.velo / vm | new | new | new | new |
| tests/rss/awaited_spawn_rebound.velo / native | new | new | new | new |
| tests/rss/call_scope_loop.velo / vm | 393022603 -> 417141274 (+6.1%) | 393022603 -> 417141274 (+6.1%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/call_scope_loop.velo / native | 304141524 -> 317805320 (+4.5%) | 304141524 -> 317805320 (+4.5%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/carried_field.velo / vm | 160002538 -> 150336864 (-6.0%) | 160002538 -> 150336864 (-6.0%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/carried_field.velo / native | 93347856 -> 104347962 (+11.8%) | 93347856 -> 104347962 (+11.8%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/carry_64k.velo / vm | 330876849 -> 72400047 (-78.1%) | 330876849 -> 72400047 (-78.1%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/carry_64k.velo / native | 165814581 -> 162451538 (-2.0%) | 165814581 -> 162451538 (-2.0%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/carry_inner_kept.velo / vm | 3755635 -> 3665363 (-2.4%) | 3755635 -> 3665363 (-2.4%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/carry_inner_kept.velo / native | 870393 -> 964064 (+10.8%) | 870393 -> 964064 (+10.8%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/coop_for_fstring_loop.velo / vm | 131072 -> 122801 (-6.3%) | 182111 -> 122801 (-32.6%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/coop_for_fstring_loop.velo / native | 131072 -> 79870 (-39.1%) | 392651 -> 79870 (-79.7%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/cycle_widen_trees.velo / vm | 365988916 -> 356141537 (-2.7%) | 365988916 -> 356141537 (-2.7%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/cycle_widen_trees.velo / native | 68544369 -> 70233060 (+2.5%) | 68544369 -> 70233060 (+2.5%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/deepcopy_loop.velo / vm | 524288 -> 524288 (+0.0%) | 473637729 -> 468341846 (-1.1%) | 1 -> 1 (+0.0%) | 256 -> 256 (+0.0%) |
| tests/rss/deepcopy_loop.velo / native | 65536 -> 65536 (+0.0%) | 65627458 -> 66407277 (+1.2%) | 1 -> 1 (+0.0%) | 128 -> 256 (+100.0%) |
| tests/rss/dict_cell_loop.velo / vm | 449009723 -> 454783978 (+1.3%) | 449009723 -> 454783978 (+1.3%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/dict_cell_loop.velo / native | 230354315 -> 267525352 (+16.1%) | 230354315 -> 267525352 (+16.1%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/dict_counting_loop.velo / vm | 338002617 -> 350408756 (+3.7%) | 338002617 -> 350408756 (+3.7%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/dict_counting_loop.velo / native | 287652689 -> 338433684 (+17.7%) | 287652689 -> 338433684 (+17.7%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/dunder_unrelated_loop.velo / vm | 232980514 -> 236348030 (+1.4%) | 232980514 -> 236348030 (+1.4%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/dunder_unrelated_loop.velo / native | 161423033 -> 161839046 (+0.3%) | 161423033 -> 161839046 (+0.3%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/exit_edge_loop.velo / vm | 301674874 -> 312803943 (+3.7%) | 301674874 -> 312803943 (+3.7%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/exit_edge_loop.velo / native | 226272918 -> 225603693 (-0.3%) | 226272918 -> 225603693 (-0.3%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/extern_borrow_loop.velo / vm | 463753130 -> 480977811 (+3.7%) | 463753130 -> 480977811 (+3.7%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/extern_borrow_loop.velo / native | 330167556 -> 336185876 (+1.8%) | 330167556 -> 336185876 (+1.8%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/fan_out.velo / vm | 1024 -> 1024 (+0.0%) | 89850143 -> 85687445 (-4.6%) | 1 -> 1 (+0.0%) | 89884913 -> 85729455 (-4.6%) |
| tests/rss/fan_out.velo / native | 64 -> 64 (+0.0%) | 1447435 -> 1400095 (-3.3%) | 0 -> 0 (0.0%) | 1444525 -> 1393585 (-3.5%) |
| tests/rss/field_append.velo / vm | 116802429 -> 109816681 (-6.0%) | 116802429 -> 109816681 (-6.0%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/field_append.velo / native | 53673071 -> 53200330 (-0.9%) | 53673071 -> 53200330 (-0.9%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/frame_depth.velo / vm | 645788755 -> 60458485 (-90.6%) | 645788755 -> 60458485 (-90.6%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/frame_depth.velo / native | 2366109 -> 2414258 (+2.0%) | 2366109 -> 2414258 (+2.0%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/gen_body_loop.velo / vm | 116640858 -> 112796251 (-3.3%) | 116640858 -> 112796251 (-3.3%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/gen_body_loop.velo / native | 87641294 -> 84214459 (-3.9%) | 87641294 -> 84214459 (-3.9%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/gen_carry_loop.velo / vm | 92646864 -> 86829449 (-6.3%) | 92646864 -> 86829449 (-6.3%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/gen_carry_loop.velo / native | 89004329 -> 96953915 (+8.9%) | 89004329 -> 96953915 (+8.9%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/gen_fallible_pull.velo / vm | 120778584 -> 117340927 (-2.8%) | 120778584 -> 117340927 (-2.8%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/gen_fallible_pull.velo / native | 79389662 -> 78081088 (-1.6%) | 79389662 -> 78081088 (-1.6%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/gen_instance_break.velo / vm | 49980206 -> 49680746 (-0.6%) | 49980206 -> 49680746 (-0.6%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/gen_instance_break.velo / native | 31652984 -> 30559529 (-3.5%) | 31652984 -> 30559529 (-3.5%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/gen_instance_carry.velo / vm | 208386358 -> 212220515 (+1.8%) | 208386358 -> 212220515 (+1.8%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/gen_instance_carry.velo / native | 159782637 -> 159821999 (+0.0%) | 159782637 -> 159821999 (+0.0%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/gen_instance_only.velo / vm | 40816650 -> 41094096 (+0.7%) | 40816650 -> 41094096 (+0.7%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/gen_instance_only.velo / native | 25417070 -> 23784275 (-6.4%) | 25417070 -> 23784275 (-6.4%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/gen_instance_propagate.velo / vm | 43213570 -> 42507641 (-1.6%) | 43213570 -> 42507641 (-1.6%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/gen_instance_propagate.velo / native | 21484094 -> 20291732 (-5.5%) | 21484094 -> 20291732 (-5.5%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/gen_instance_return.velo / vm | 35077588 -> 35473236 (+1.1%) | 35077588 -> 35473236 (+1.1%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/gen_instance_return.velo / native | 20783232 -> 19627710 (-5.6%) | 20783232 -> 19627710 (-5.6%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/gen_instances.velo / vm | 38693972 -> 38874528 (+0.5%) | 38693972 -> 38874528 (+0.5%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/gen_instances.velo / native | 23144641 -> 24005636 (+3.7%) | 23144641 -> 24005636 (+3.7%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/header_range_break_loop.velo / vm | 137973772 -> 136354256 (-1.2%) | 137973772 -> 136354256 (-1.2%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/header_range_break_loop.velo / native | 73063347 -> 96536753 (+32.1%) | 73063347 -> 96536753 (+32.1%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/header_range_fail_loop.velo / vm | 160113799 -> 159859559 (-0.2%) | 160113799 -> 159859559 (-0.2%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/header_range_fail_loop.velo / native | 44048483 -> 51965465 (+18.0%) | 44048483 -> 51965465 (+18.0%) | 0 -> 1 (n/a) | - -> - |
| tests/rss/header_range_loop.velo / vm | 167115666 -> 168093598 (+0.6%) | 167115666 -> 168093598 (+0.6%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/header_range_loop.velo / native | 103878437 -> 128191186 (+23.4%) | 103878437 -> 128191186 (+23.4%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/header_range_return_loop.velo / vm | 85453235 -> 85435523 (-0.0%) | 85453235 -> 85435523 (-0.0%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/header_range_return_loop.velo / native | 30275169 -> 36146039 (+19.4%) | 30275169 -> 36146039 (+19.4%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/interleaved_appends.velo / vm | 30646780 -> 30775699 (+0.4%) | 30646780 -> 30775699 (+0.4%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/interleaved_appends.velo / native | 19793728 -> 15268664 (-22.9%) | 19793728 -> 15268664 (-22.9%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/keyed_loop.velo / vm | 1010787888 -> 1045055128 (+3.4%) | 1010787888 -> 1045055128 (+3.4%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/keyed_loop.velo / native | 717544636 -> 935307047 (+30.3%) | 717544636 -> 935307047 (+30.3%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/list_cell_append_1m.velo / vm | 108090865 -> 104738412 (-3.1%) | 108090865 -> 104738412 (-3.1%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/list_cell_append_1m.velo / native | 16224614 -> 15496395 (-4.5%) | 16224614 -> 15496395 (-4.5%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/list_cell_replace_loop.velo / vm | 58186729 -> 55310017 (-4.9%) | 58186729 -> 55310017 (-4.9%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/list_cell_replace_loop.velo / native | 14324517 -> 16246838 (+13.4%) | 14324517 -> 16246838 (+13.4%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/list_grow_turns.velo / vm | 142913461 -> 134417998 (-5.9%) | 142913461 -> 134417998 (-5.9%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/list_grow_turns.velo / native | 7564790 -> 8553881 (+13.1%) | 7564790 -> 8553881 (+13.1%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/list_slice_loop.velo / vm | 70186986 -> 68344343 (-2.6%) | 70186986 -> 68344343 (-2.6%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/list_slice_loop.velo / native | 66410890 -> 65048831 (-2.1%) | 66410890 -> 65048831 (-2.1%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/list_slots_1m.velo / vm | 550299401 -> 531648401 (-3.4%) | 550299401 -> 531648401 (-3.4%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/list_slots_1m.velo / native | 34448825 -> 34199312 (-0.7%) | 34448825 -> 34199312 (-0.7%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/ll_accumulator.velo / vm | 94918183 -> 97989869 (+3.2%) | 94918183 -> 97989869 (+3.2%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_accumulator.velo / native | 90253184 -> 89252478 (-1.1%) | 90253184 -> 89252478 (-1.1%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_accumulator_param.velo / vm | 12326648 -> 12866626 (+4.4%) | 12326648 -> 12866626 (+4.4%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/ll_accumulator_param.velo / native | 5065020 -> 5070918 (+0.1%) | 5065020 -> 5070918 (+0.1%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/ll_call_fall_off.velo / vm | 642012041 -> 674735480 (+5.1%) | 642012041 -> 674735480 (+5.1%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_call_fall_off.velo / native | 599242493 -> 627953854 (+4.8%) | 599242493 -> 627953854 (+4.8%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_call_list.velo / vm | 133709484 -> 135344672 (+1.2%) | 133709484 -> 135344672 (+1.2%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_call_list.velo / native | 133512125 -> 130627715 (-2.2%) | 133512125 -> 130627715 (-2.2%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_call_scope.velo / vm | 648824957 -> 703209642 (+8.4%) | 648824957 -> 703209642 (+8.4%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_call_scope.velo / native | 599851005 -> 632899931 (+5.5%) | 599851005 -> 632899931 (+5.5%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_callee_build.velo / vm | 157706819 -> 163320151 (+3.6%) | 157706819 -> 163320151 (+3.6%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_callee_build.velo / native | 141924347 -> 136014433 (-4.2%) | 141924347 -> 136014433 (-4.2%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_callee_chain.velo / vm | 403869456 -> 417976737 (+3.5%) | 403869456 -> 417976737 (+3.5%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_callee_chain.velo / native | 313757601 -> 312788923 (-0.3%) | 313757601 -> 312788923 (-0.3%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_callee_param.velo / vm | 247818203 -> 260035015 (+4.9%) | 247818203 -> 260035015 (+4.9%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_callee_param.velo / native | 228392527 -> 229609307 (+0.5%) | 228392527 -> 229609307 (+0.5%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_carry_cap_parking.velo / vm | new | new | new | new |
| tests/rss/ll_carry_cap_parking.velo / native | new | new | new | new |
| tests/rss/ll_dest_append_no_region.velo / vm | new | new | new | new |
| tests/rss/ll_dest_append_no_region.velo / native | new | new | new | new |
| tests/rss/ll_dict_str_keys.velo / vm | 119076448 -> 126247719 (+6.0%) | 119076448 -> 126247719 (+6.0%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_dict_str_keys.velo / native | 100366014 -> 106282658 (+5.9%) | 100366014 -> 106282658 (+5.9%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_factory_local.velo / vm | new | new | new | new |
| tests/rss/ll_factory_local.velo / native | new | new | new | new |
| tests/rss/ll_field_path.velo / vm | new | new | new | new |
| tests/rss/ll_field_path.velo / native | new | new | new | new |
| tests/rss/ll_frame_twin_reuse.velo / vm | 241496968 -> 242412093 (+0.4%) | 241496968 -> 242412093 (+0.4%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_frame_twin_reuse.velo / native | 81990872 -> 83263516 (+1.6%) | 81990872 -> 83263516 (+1.6%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_index_ring.velo / vm | 79131061 -> 84082220 (+6.3%) | 79131061 -> 84082220 (+6.3%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_index_ring.velo / native | 72483575 -> 73629392 (+1.6%) | 72483575 -> 73629392 (+1.6%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_lexer_tokens.velo / vm | 221724981 -> 221620088 (-0.0%) | 221724981 -> 221620088 (-0.0%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_lexer_tokens.velo / native | 194308623 -> 189450224 (-2.5%) | 194308623 -> 189450224 (-2.5%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_list_append.velo / vm | 158935594 -> 162095207 (+2.0%) | 158935594 -> 162095207 (+2.0%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_list_append.velo / native | 137073748 -> 135673263 (-1.0%) | 137073748 -> 135673263 (-1.0%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_method_loop.velo / vm | new | new | new | new |
| tests/rss/ll_method_loop.velo / native | new | new | new | new |
| tests/rss/ll_none_test.velo / vm | new | new | new | new |
| tests/rss/ll_none_test.velo / native | new | new | new | new |
| tests/rss/ll_param_list.velo / vm | 137858992 -> 136429736 (-1.0%) | 137858992 -> 136429736 (-1.0%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_param_list.velo / native | 132682491 -> 130669234 (-1.5%) | 132682491 -> 130669234 (-1.5%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_park_dest.velo / vm | new | new | new | new |
| tests/rss/ll_park_dest.velo / native | new | new | new | new |
| tests/rss/ll_parking_callee.velo / vm | new | new | new | new |
| tests/rss/ll_parking_callee.velo / native | new | new | new | new |
| tests/rss/ll_path_carry.velo / vm | new | new | new | new |
| tests/rss/ll_path_carry.velo / native | new | new | new | new |
| tests/rss/ll_receiver_dest.velo / vm | new | new | new | new |
| tests/rss/ll_receiver_dest.velo / native | new | new | new | new |
| tests/rss/ll_recv_carry_events.velo / vm | new | new | new | new |
| tests/rss/ll_recv_carry_events.velo / native | new | new | new | new |
| tests/rss/ll_recv_carry_factory.velo / vm | new | new | new | new |
| tests/rss/ll_recv_carry_factory.velo / native | new | new | new | new |
| tests/rss/ll_recv_carry_feed.velo / vm | new | new | new | new |
| tests/rss/ll_recv_carry_feed.velo / native | new | new | new | new |
| tests/rss/ll_recv_carry_parking.velo / vm | new | new | new | new |
| tests/rss/ll_recv_carry_parking.velo / native | new | new | new | new |
| tests/rss/ll_recv_carry_parking_chan.velo / vm | new | new | new | new |
| tests/rss/ll_recv_carry_parking_chan.velo / native | new | new | new | new |
| tests/rss/ll_recv_parking_mint.velo / vm | new | new | new | new |
| tests/rss/ll_recv_parking_mint.velo / native | new | new | new | new |
| tests/rss/ll_returned_param.velo / vm | new | new | new | new |
| tests/rss/ll_returned_param.velo / native | new | new | new | new |
| tests/rss/ll_scan_call.velo / vm | 156488585 -> 163643022 (+4.6%) | 156488585 -> 163643022 (+4.6%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_scan_call.velo / native | 132545650 -> 134337478 (+1.4%) | 132545650 -> 134337478 (+1.4%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_set_add.velo / vm | 135386772 -> 150718827 (+11.3%) | 135386772 -> 150718827 (+11.3%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_set_add.velo / native | 91340618 -> 103159197 (+12.9%) | 91340618 -> 103159197 (+12.9%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_stack_pop.velo / vm | 241779209 -> 245192162 (+1.4%) | 241779209 -> 245192162 (+1.4%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_stack_pop.velo / native | 142914371 -> 168112558 (+17.6%) | 142914371 -> 168112558 (+17.6%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_struct_append.velo / vm | 156402804 -> 158746815 (+1.5%) | 156402804 -> 158746815 (+1.5%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_struct_append.velo / native | 132563770 -> 132080780 (-0.4%) | 132563770 -> 132080780 (-0.4%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_struct_index_ring.velo / vm | 79720782 -> 85884866 (+7.7%) | 79720782 -> 85884866 (+7.7%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_struct_index_ring.velo / native | 72892716 -> 78235509 (+7.3%) | 72892716 -> 78235509 (+7.3%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_struct_nested.velo / vm | 160995842 -> 160228610 (-0.5%) | 160995842 -> 160228610 (-0.5%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_struct_nested.velo / native | 136700936 -> 132441521 (-3.1%) | 136700936 -> 132441521 (-3.1%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_struct_restore.velo / vm | 147234638 -> 153731787 (+4.4%) | 147234638 -> 153731787 (+4.4%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_struct_restore.velo / native | 113348675 -> 113689325 (+0.3%) | 113348675 -> 113689325 (+0.3%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_sum_restore.velo / vm | 175642550 -> 178065593 (+1.4%) | 175642550 -> 178065593 (+1.4%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_sum_restore.velo / native | 151544115 -> 151780470 (+0.2%) | 151544115 -> 151780470 (+0.2%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/nested_index_callee.velo / vm | 24360 -> 27740 (+13.9%) | 24360 -> 27740 (+13.9%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/nested_index_callee.velo / native | 8730 -> 8080 (-7.4%) | 8730 -> 8080 (-7.4%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/nested_inner_rewind.velo / vm | 162966609 -> 160012719 (-1.8%) | 162966609 -> 160012719 (-1.8%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/nested_inner_rewind.velo / native | 152268218 -> 156749637 (+2.9%) | 152268218 -> 156749637 (+2.9%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/nested_str_calls.velo / vm | 25440 -> 42670 (+67.7%) | 25440 -> 42670 (+67.7%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/nested_str_calls.velo / native | 6910 -> 5640 (-18.4%) | 6910 -> 5640 (-18.4%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/recv_loop.velo / vm | 39528305 -> 38265726 (-3.2%) | 39528305 -> 38265726 (-3.2%) | 0 -> 0 (0.0%) | 9286827 -> 9369563 (+0.9%) |
| tests/rss/recv_loop.velo / native | 28107230 -> 26668665 (-5.1%) | 28107230 -> 26668665 (-5.1%) | 0 -> 0 (0.0%) | 3885116 -> 3887813 (+0.1%) |
| tests/rss/select_loop.velo / vm | 1024 -> 1024 (+0.0%) | 166860 -> 44340 (-73.4%) | 0 -> 0 (0.0%) | 128 -> 128 (+0.0%) |
| tests/rss/select_loop.velo / native | 256 -> 256 (+0.0%) | 22940 -> 5100 (-77.8%) | 0 -> 0 (0.0%) | 128 -> 128 (+0.0%) |
| tests/rss/self_call_loop.velo / vm | 311892095 -> 319201645 (+2.3%) | 311892095 -> 319201645 (+2.3%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/self_call_loop.velo / native | 259572939 -> 258285399 (-0.5%) | 259572939 -> 258285399 (-0.5%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/served_churn.velo / vm | 256 -> 256 (+0.0%) | 150020 -> 161040 (+7.3%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/served_churn.velo / native | 256 -> 256 (+0.0%) | 65621 -> 59950 (-8.6%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/served_grow_1m.velo / vm | 512 -> 512 (+0.0%) | 14937598 -> 15055614 (+0.8%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/served_grow_1m.velo / native | 512 -> 512 (+0.0%) | 14091735 -> 14221450 (+0.9%) | 0 -> 0 (0.0%) | 128 -> 128 (+0.0%) |
| tests/rss/served_overwrite_10m.velo / vm | 256 -> 256 (+0.0%) | 1483986 -> 1532565 (+3.3%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/served_overwrite_10m.velo / native | 256 -> 256 (+0.0%) | 654253 -> 654412 (+0.0%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/shared_dict_str_keys.velo / vm | 262144 -> 262144 (+0.0%) | 413581 -> 430251 (+4.0%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/shared_dict_str_keys.velo / native | 262144 -> 262144 (+0.0%) | 568152 -> 362552 (-36.2%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/spawn_await_loop.velo / vm | 1024 -> 1024 (+0.0%) | 196321 -> 42340 (-78.4%) | 0 -> 0 (0.0%) | 128 -> 128 (+0.0%) |
| tests/rss/spawn_await_loop.velo / native | 256 -> 256 (+0.0%) | 22110 -> 22480 (+1.7%) | 0 -> 0 (0.0%) | 128 -> 128 (+0.0%) |
| tests/rss/spawn_await_str_loop.velo / vm | 2048 -> 1024 (-50.0%) | 41200 -> 16160 (-60.8%) | 0 -> 0 (0.0%) | 128 -> 128 (+0.0%) |
| tests/rss/spawn_await_str_loop.velo / native | 1024 -> 512 (-50.0%) | 45520 -> 26500 (-41.8%) | 0 -> 0 (0.0%) | 128 -> 128 (+0.0%) |
| tests/rss/spawn_copy_mut_call.velo / vm | 524288 -> 524288 (+0.0%) | 1553036 -> 1591456 (+2.5%) | 0 -> 0 (0.0%) | 128 -> 256 (+100.0%) |
| tests/rss/spawn_copy_mut_call.velo / native | 65536 -> 32768 (-50.0%) | 131970 -> 156651 (+18.7%) | 0 -> 0 (0.0%) | 256 -> 256 (+0.0%) |
| tests/rss/stdout_redirect_fds.velo / vm | 3916986 -> 4047864 (+3.3%) | 3916986 -> 4047864 (+3.3%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/stdout_redirect_fds.velo / native | 2991001 -> 3113022 (+4.1%) | 2991001 -> 3113022 (+4.1%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/stdout_slot_loop.velo / vm | 187270926 -> 194762623 (+4.0%) | 187270926 -> 194762623 (+4.0%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/stdout_slot_loop.velo / native | 162912350 -> 168124678 (+3.2%) | 162912350 -> 168124678 (+3.2%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/str_append_loop.velo / vm | 18342262 -> 17940084 (-2.2%) | 18342262 -> 17940084 (-2.2%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/str_append_loop.velo / native | 7458250 -> 7560257 (+1.4%) | 7458250 -> 7560257 (+1.4%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/str_loop.velo / vm | 262535020 -> 253303332 (-3.5%) | 262535020 -> 253303332 (-3.5%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/str_loop.velo / native | 221164458 -> 198241625 (-10.4%) | 221164458 -> 198241625 (-10.4%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/struct_cells_1m.velo / vm | 180183047 -> 172811795 (-4.1%) | 180183047 -> 172811795 (-4.1%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/struct_cells_1m.velo / native | 34996317 -> 35646587 (+1.9%) | 34996317 -> 35646587 (+1.9%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/struct_chan_inflight_1m.velo / vm | 191086430 -> 84902162 (-55.6%) | 191086430 -> 84902162 (-55.6%) | 2 -> 2 (+0.0%) | 191143520 -> 84962382 (-55.6%) |
| tests/rss/struct_chan_inflight_1m.velo / native | 168971093 -> 161802996 (-4.2%) | 168971093 -> 161802996 (-4.2%) | 2 -> 2 (+0.0%) | 169033703 -> 161855546 (-4.2%) |
| tests/rss/struct_slots_1m.velo / vm | 115216392 -> 108849257 (-5.5%) | 115216392 -> 108849257 (-5.5%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/struct_slots_1m.velo / native | 15516521 -> 14694902 (-5.3%) | 15516521 -> 14694902 (-5.3%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/svg_render_10k.velo / vm | new | new | new | new |
| tests/rss/svg_render_10k.velo / native | new | new | new | new |
| tests/rss/svg_render_10k_vm.velo / vm | new | new | new | new |
| tests/rss/svg_render_10k_vm.velo / native | new | new | new | new |
| tests/rss/tuple_pairs.velo / vm | 31078672 -> 32165035 (+3.5%) | 31078672 -> 32165035 (+3.5%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/tuple_pairs.velo / native | 4339677 -> 5021308 (+15.7%) | 4339677 -> 5021308 (+15.7%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/xml_parse_10m.velo / vm | new | new | new | new |
| tests/rss/xml_parse_10m.velo / native | new | new | new | new |
| tests/rss/xml_parse_10m_vm.velo / vm | new | new | new | new |
| tests/rss/xml_parse_10m_vm.velo / native | new | new | new | new |
| tests/rss/xml_stream_100m.velo / vm | new | new | new | new |
| tests/rss/xml_stream_100m.velo / native | new | new | new | new |
| tests/rss/xml_stream_10m.velo / vm | new | new | new | new |
| tests/rss/xml_stream_10m.velo / native | new | new | new | new |
| tests/rss/xml_stream_2m_vm.velo / vm | new | new | new | new |
| tests/rss/xml_stream_2m_vm.velo / native | new | new | new | new |
| tests/rss/xml_write_100m.velo / vm | new | new | new | new |
| tests/rss/xml_write_100m.velo / native | new | new | new | new |

## declines

Status: ok, 22s.

Full output: [`declines-20261219T052459Z.md`](declines-20261219T052459Z.md)

### domain.velo C-backend decline census (gitea #326)

Programs considered: **341**
  - native (fully lowers): **267**
  - declined (at least one gate refused): **0**
  - other outcome (skipped/error/killed): **74**

#### By category

| category | native | declined | other | total |
|---|---|---|---|---|
| apps_velo | 9 | 0 | 0 | 9 |
| examples | 238 | 0 | 0 | 238 |
| lang_cases | 0 | 0 | 1 | 1 |
| modules | 20 | 0 | 0 | 20 |
| stdlib | 0 | 0 | 73 | 73 |

#### Outcomes

| outcome | count |
|---|---|
| native | 267 |
| skip_no_entrypoint | 73 |
| skip_not_swept_this_run | 1 |

#### Decline rules, by DECLINE-RECORD count (a program's cascade counts once per gate, not once per program)

| rule | count | message | example programs |
|---|---|---|---|



## compiler

Status: ok, 192s.

Full output: [`compiler-20261219T062246Z.md`](compiler-20261219T062246Z.md)

| Field | Value |
|---|---|
| Timed emit repeats | 3 (median) |
| C compile | cc, tools/codegen_parity.cflags + -O2, compile+link |

check_ms is the front end plus the recording check (`--why-not-rewind`, no backend); emit_ms adds the C backend; cc_ms is one caged compile+link of the emitted C plus the codegen driver (it includes the cage's ~100 ms scope startup). A report, not a gate. Raw numbers: `compiler-20261219T062246Z.tsv`.

Totals over 238 compiled program(s): check 3956 ms, emit 4543 ms, C 585311 lines / 27056573 bytes, cc 131576 ms, binaries 56176360 bytes. 0 declined, 0 other non-ok.

| Program | Status | Check ms | Emit ms | C lines | C bytes | cc ms | Binary bytes |
|---|---|---|---|---|---|---|---|
| examples/ack.velo | ok | 6 | 6 | 79 | 2422 | 192 | 166352 |
| examples/align.velo | ok | 6 | 6 | 565 | 21166 | 289 | 202976 |
| examples/args_echo.velo | ok | 6 | 6 | 132 | 5315 | 285 | 180664 |
| examples/arithmetic.velo | ok | 6 | 6 | 123 | 4227 | 192 | 166344 |
| examples/array.velo | ok | 6 | 7 | 586 | 24103 | 354 | 193352 |
| examples/array_cross_container.velo | ok | 6 | 8 | 2126 | 83681 | 709 | 255568 |
| examples/array_cross_region.velo | ok | 6 | 7 | 1306 | 50412 | 515 | 233608 |
| examples/array_iteration.velo | ok | 6 | 6 | 341 | 13319 | 326 | 188936 |
| examples/async_await_loop.velo | ok | 6 | 7 | 388 | 13913 | 243 | 193488 |
| examples/async_await_reread.velo | ok | 5 | 6 | 376 | 13397 | 243 | 193384 |
| examples/async_await_scalar.velo | ok | 6 | 6 | 569 | 20841 | 262 | 197664 |
| examples/async_await_string.velo | ok | 6 | 6 | 464 | 17350 | 262 | 202928 |
| examples/async_bare_container.velo | ok | 6 | 6 | 494 | 18891 | 405 | 216320 |
| examples/async_bare_list.velo | ok | 6 | 7 | 489 | 18520 | 296 | 207512 |
| examples/async_bare_struct_containers.velo | ok | 6 | 7 | 854 | 33670 | 464 | 225224 |
| examples/async_file.velo | ok | 6 | 7 | 465 | 18361 | 340 | 262544 |
| examples/async_grandchild_byref_arg.velo | ok | 6 | 6 | 737 | 28145 | 325 | 207320 |
| examples/async_grandchildren.velo | ok | 6 | 6 | 818 | 31164 | 312 | 201840 |
| examples/async_guard.velo | ok | 6 | 6 | 399 | 13570 | 241 | 179912 |
| examples/async_match_collection.velo | ok | 6 | 6 | 274 | 9360 | 319 | 184464 |
| examples/async_math.velo | ok | 6 | 7 | 169 | 5360 | 203 | 166616 |
| examples/async_method.velo | ok | 6 | 6 | 579 | 22027 | 337 | 207392 |
| examples/async_nested_domains.velo | ok | 6 | 6 | 581 | 21342 | 279 | 197672 |
| examples/async_range.velo | ok | 5 | 6 | 180 | 5801 | 202 | 166616 |
| examples/async_struct.velo | ok | 6 | 6 | 264 | 9013 | 228 | 171520 |
| examples/async_struct_boundary.velo | ok | 6 | 6 | 510 | 19232 | 278 | 203000 |
| examples/async_struct_container.velo | ok | 6 | 6 | 531 | 20804 | 428 | 216472 |
| examples/async_struct_dict.velo | ok | 6 | 7 | 592 | 23322 | 410 | 216256 |
| examples/async_struct_graph.velo | ok | 6 | 7 | 651 | 23899 | 354 | 207576 |
| examples/async_struct_list.velo | ok | 6 | 6 | 510 | 20365 | 379 | 216136 |
| examples/async_struct_str.velo | ok | 6 | 6 | 515 | 19521 | 290 | 203128 |
| examples/async_struct_tree.velo | ok | 6 | 6 | 609 | 23062 | 375 | 215912 |
| examples/async_tally.velo | ok | 6 | 6 | 216 | 7584 | 317 | 188872 |
| examples/autograd_basic.velo | ok | 60 | 61 | 454 | 17789 | 364 | 189112 |
| examples/axis_reductions.velo | ok | 7 | 7 | 783 | 33067 | 474 | 206400 |
| examples/binary_trees.velo | ok | 6 | 6 | 216 | 8241 | 224 | 175352 |
| examples/bits.velo | ok | 6 | 7 | 324 | 15089 | 288 | 193496 |
| examples/booleans.velo | ok | 5 | 6 | 111 | 3839 | 193 | 166344 |
| examples/bubblesort.velo | ok | 7 | 6 | 245 | 10134 | 231 | 171416 |
| examples/bytes_basics.velo | ok | 6 | 6 | 445 | 17227 | 318 | 189088 |
| examples/calc_flat.velo | ok | 7 | 7 | 1097 | 48074 | 539 | 219400 |
| examples/chan_bounded.velo | ok | 6 | 7 | 559 | 20336 | 263 | 202392 |
| examples/chan_close.velo | ok | 6 | 6 | 187 | 6239 | 210 | 171048 |
| examples/chan_domain_match.velo | ok | 5 | 7 | 893 | 33192 | 306 | 207552 |
| examples/chan_forwarder.velo | ok | 6 | 7 | 846 | 32326 | 318 | 212072 |
| examples/chan_owner_backpressure.velo | ok | 6 | 6 | 476 | 17186 | 259 | 198280 |
| examples/chan_owner_feeds.velo | ok | 6 | 7 | 463 | 16676 | 256 | 197904 |
| examples/chan_owner_recv.velo | ok | 6 | 6 | 391 | 13673 | 231 | 184968 |
| examples/chan_producer_branches.velo | ok | 6 | 6 | 601 | 22071 | 265 | 202336 |
| examples/chan_recv_byref.velo | ok | 6 | 6 | 656 | 24861 | 298 | 207848 |
| examples/chan_sync_helper.velo | ok | 6 | 6 | 448 | 16124 | 249 | 197904 |
| examples/chan_two_consumers.velo | ok | 6 | 7 | 664 | 24520 | 274 | 202240 |
| examples/channels.velo | ok | 6 | 7 | 592 | 22030 | 264 | 202200 |
| examples/char_result.velo | ok | 5 | 6 | 64 | 1948 | 196 | 166176 |
| examples/chart_page.velo | ok | 37 | 50 | 9719 | 454461 | 1542 | 350000 |
| examples/chart_svg.velo | ok | 35 | 47 | 9288 | 430060 | 1448 | 333016 |
| examples/classifier_serve.velo | ok | 252 | 285 | 39833 | 1944820 | 5088 | 931928 |
| examples/classifier_train.velo | ok | 173 | 189 | 17129 | 875733 | 2314 | 503664 |
| examples/closures.velo | ok | 6 | 6 | 500 | 21922 | 388 | 197928 |
| examples/command_args.velo | ok | 5 | 6 | 151 | 6016 | 277 | 179488 |
| examples/command_dispatch.velo | ok | 6 | 6 | 217 | 7242 | 225 | 171400 |
| examples/compile_reflection.velo | ok | 5 | 6 | 355 | 12504 | 294 | 188720 |
| examples/comprehension_iterables.velo | ok | 5 | 6 | 219 | 9032 | 329 | 189064 |
| examples/comprehensions.velo | ok | 6 | 6 | 224 | 8775 | 313 | 184424 |
| examples/concurrency.velo | ok | 6 | 6 | 303 | 10948 | 239 | 184528 |
| examples/const_generics.velo | ok | 6 | 6 | 189 | 7328 | 301 | 185048 |
| examples/const_tables.velo | ok | 6 | 6 | 248 | 10375 | 352 | 192728 |
| examples/control_flow.velo | ok | 6 | 6 | 83 | 2264 | 181 | 166128 |
| examples/coop_for.velo | ok | 5 | 6 | 88 | 2674 | 184 | 166256 |
| examples/coop_for_list.velo | ok | 6 | 6 | 148 | 5207 | 220 | 171680 |
| examples/coop_index_scan.velo | ok | 6 | 6 | 199 | 6742 | 228 | 171480 |
| examples/coop_loop.velo | ok | 6 | 6 | 88 | 2664 | 187 | 166256 |
| examples/coop_scan.velo | ok | 6 | 6 | 137 | 4516 | 213 | 171392 |
| examples/coop_search.velo | ok | 6 | 6 | 162 | 5315 | 205 | 166480 |
| examples/coop_set.velo | ok | 5 | 6 | 189 | 6716 | 284 | 184248 |
| examples/copy_on_write.velo | ok | 6 | 6 | 464 | 17296 | 283 | 203032 |
| examples/cuda_hello.velo | ok | 12 | 15 | 5251 | 252428 | 750 | 256448 |
| examples/dataflow.velo | ok | 6 | 6 | 426 | 15577 | 250 | 193488 |
| examples/datasets_demo.velo | ok | 15 | 17 | 3502 | 161055 | 868 | 323320 |
| examples/datetime.velo | ok | 11 | 14 | 2987 | 132050 | 550 | 201280 |
| examples/default_args.velo | ok | 6 | 6 | 185 | 8220 | 296 | 184728 |
| examples/deferred_gate.velo | ok | 6 | 7 | 767 | 29369 | 358 | 216480 |
| examples/derive.velo | ok | 7 | 7 | 544 | 21438 | 353 | 193656 |
| examples/derive_iter.velo | ok | 10 | 11 | 2103 | 101948 | 540 | 211312 |
| examples/derive_name.velo | ok | 7 | 7 | 213 | 8677 | 320 | 184584 |
| examples/dict_compare.velo | ok | 6 | 6 | 242 | 9485 | 355 | 188784 |
| examples/dict_int_match.velo | ok | 6 | 6 | 125 | 4288 | 282 | 179888 |
| examples/dict_int_mutate.velo | ok | 6 | 6 | 175 | 6758 | 294 | 179904 |
| examples/dicts.velo | ok | 6 | 6 | 145 | 5271 | 319 | 188336 |
| examples/domain_deadline.velo | ok | 6 | 6 | 677 | 26052 | 356 | 211952 |
| examples/domain_escape_error.velo | ok | 6 | 6 | 1113 | 44477 | 418 | 220624 |
| examples/domain_in_loop.velo | ok | 6 | 6 | 374 | 13570 | 244 | 193496 |
| examples/domain_sleep.velo | ok | 6 | 6 | 386 | 13797 | 249 | 193488 |
| examples/dotted.velo | ok | 6 | 6 | 126 | 4321 | 192 | 166392 |
| examples/double_buffer.velo | ok | 6 | 7 | 802 | 30490 | 399 | 221064 |
| examples/echo_server.velo | ok | 6 | 7 | 1675 | 68469 | 521 | 262184 |
| examples/elementwise_kernels.velo | ok | 21 | 21 | 567 | 25214 | 381 | 193416 |
| examples/entry_fallible_str_faults.velo | ok | 6 | 6 | 287 | 10660 | 320 | 188080 |
| examples/entry_none_result.velo | ok | 6 | 6 | 103 | 4032 | 262 | 180016 |
| examples/enum_main.velo | ok | 6 | 7 | 67 | 1998 | 182 | 166128 |
| examples/enums.velo | ok | 6 | 6 | 78 | 2516 | 185 | 166128 |
| examples/errors.velo | ok | 6 | 6 | 386 | 14567 | 300 | 180240 |
| examples/escape_join.velo | ok | 6 | 7 | 1252 | 48958 | 439 | 220648 |
| examples/expr_tree.velo | ok | 6 | 6 | 354 | 14464 | 221 | 171208 |
| examples/extern_bool.velo | ok | 6 | 6 | 280 | 12284 | 321 | 189400 |
| examples/extern_out.velo | ok | 6 | 6 | 364 | 12502 | 227 | 171712 |
| examples/extern_view.velo | ok | 6 | 6 | 387 | 21361 | 290 | 185064 |
| examples/fallible_generator.velo | ok | 6 | 7 | 774 | 28942 | 283 | 180080 |
| examples/fallible_tuple.velo | ok | 7 | 7 | 1218 | 49238 | 389 | 211232 |
| examples/fanout.velo | ok | 6 | 6 | 384 | 13805 | 243 | 193496 |
| examples/fanout_list.velo | ok | 6 | 6 | 477 | 17666 | 280 | 202760 |
| examples/field_defaults.velo | ok | 6 | 6 | 189 | 6573 | 232 | 171208 |
| examples/flags_enum.velo | ok | 6 | 6 | 90 | 2877 | 193 | 166128 |
| examples/fs_seek.velo | ok | 18 | 17 | 898 | 34873 | 384 | 275032 |
| examples/function_value_tables.velo | ok | 6 | 7 | 835 | 40046 | 460 | 207208 |
| examples/functions.velo | ok | 6 | 6 | 83 | 2631 | 189 | 166304 |
| examples/gather_sum.velo | ok | 6 | 6 | 375 | 13646 | 246 | 193496 |
| examples/generator_tasks.velo | ok | 6 | 6 | 374 | 13254 | 247 | 175856 |
| examples/generic_struct_cross.velo | ok | 6 | 6 | 488 | 18266 | 271 | 202856 |
| examples/generic_struct_graph_cross.velo | ok | 6 | 6 | 571 | 23305 | 349 | 207432 |
| examples/generics.velo | ok | 6 | 6 | 222 | 7550 | 232 | 171200 |
| examples/grad_descent.velo | ok | 68 | 69 | 806 | 35422 | 520 | 202272 |
| examples/grade_book.velo | ok | 7 | 8 | 1510 | 72668 | 621 | 301456 |
| examples/html_cached.velo | ok | 320 | 329 | 8939 | 417479 | 1384 | 459712 |
| examples/html_page.velo | ok | 140 | 187 | 36343 | 1725503 | 4954 | 899768 |
| examples/http_counter.velo | ok | 90 | 128 | 30645 | 1411745 | 4137 | 874960 |
| examples/http_hello.velo | ok | 84 | 112 | 25079 | 1153885 | 3363 | 772784 |
| examples/http_parse.velo | ok | 51 | 52 | 3391 | 174819 | 703 | 240048 |
| examples/http_response.velo | ok | 49 | 54 | 6498 | 285375 | 756 | 253408 |
| examples/http_routes.velo | ok | 88 | 127 | 29656 | 1368289 | 3959 | 853800 |
| examples/http_stats.velo | ok | 90 | 124 | 28997 | 1327287 | 3957 | 844960 |
| examples/image.velo | ok | 44 | 47 | 4557 | 227075 | 845 | 228752 |
| examples/inline_await.velo | ok | 6 | 6 | 383 | 13994 | 244 | 193496 |
| examples/inventory.velo | ok | 12 | 14 | 3267 | 145205 | 836 | 250984 |
| examples/json_orders.velo | ok | 124 | 169 | 34290 | 1615795 | 4622 | 884336 |
| examples/lambda_in_async.velo | ok | 6 | 7 | 672 | 27340 | 345 | 207600 |
| examples/linked_list.velo | ok | 6 | 6 | 236 | 8460 | 219 | 175384 |
| examples/list_of_sums.velo | ok | 6 | 7 | 816 | 31947 | 407 | 216072 |
| examples/list_str_compare.velo | ok | 6 | 6 | 86 | 3726 | 230 | 171424 |
| examples/lists.velo | ok | 6 | 6 | 147 | 5138 | 212 | 171104 |
| examples/logging_basics.velo | ok | 7 | 8 | 899 | 35157 | 449 | 206752 |
| examples/macro_item.velo | ok | 20 | 21 | 327 | 11687 | 324 | 188696 |
| examples/macro_procedural.velo | ok | 20 | 21 | 120 | 4946 | 295 | 180144 |
| examples/macro_template.velo | ok | 7 | 7 | 147 | 6312 | 312 | 184384 |
| examples/mandelbrot.velo | ok | 6 | 6 | 210 | 8402 | 197 | 166344 |
| examples/match_captures.velo | ok | 6 | 7 | 288 | 9914 | 215 | 171072 |
| examples/match_park.velo | ok | 5 | 6 | 179 | 5694 | 201 | 166392 |
| examples/match_strings.velo | ok | 6 | 6 | 170 | 6788 | 239 | 171408 |
| examples/math.velo | ok | 7 | 7 | 136 | 4653 | 204 | 166448 |
| examples/matmul.velo | ok | 7 | 8 | 1064 | 45314 | 532 | 214520 |
| examples/metal_hello.velo | ok | 10 | 12 | 3414 | 173796 | 655 | 233592 |
| examples/mixed_native.velo | ok | 6 | 6 | 266 | 8717 | 234 | 175632 |
| examples/model_roundtrip.velo | ok | 72 | 87 | 15925 | 834072 | 2213 | 509096 |
| examples/multi_generic_struct_cross.velo | ok | 6 | 7 | 537 | 20122 | 284 | 202840 |
| examples/mutable_lists.velo | ok | 6 | 6 | 225 | 8354 | 227 | 171416 |
| examples/named_loop_async.velo | ok | 6 | 6 | 965 | 38187 | 390 | 216696 |
| examples/named_loop_sync.velo | ok | 6 | 7 | 867 | 49143 | 362 | 257400 |
| examples/nested_generic_box.velo | ok | 7 | 6 | 347 | 13888 | 299 | 188456 |
| examples/nested_generics.velo | ok | 6 | 7 | 293 | 11073 | 338 | 188512 |
| examples/nqueens.velo | ok | 6 | 6 | 311 | 11799 | 243 | 180072 |
| examples/one_liners.velo | ok | 6 | 6 | 113 | 3567 | 214 | 171080 |
| examples/opencl_hello.velo | ok | 14 | 17 | 6090 | 300017 | 845 | 273384 |
| examples/operators.velo | ok | 5 | 6 | 145 | 4894 | 198 | 166344 |
| examples/os_sessions.velo | ok | 19 | 22 | 2630 | 107628 | 632 | 327880 |
| examples/parallel_for_capture.velo | ok | 6 | 7 | 554 | 20940 | 279 | 194024 |
| examples/parallel_for_min.velo | ok | 6 | 7 | 494 | 18362 | 279 | 189832 |
| examples/parallel_for_nd.velo | ok | 6 | 7 | 606 | 23002 | 300 | 198192 |
| examples/paths.velo | ok | 10 | 12 | 2273 | 93531 | 561 | 224232 |
| examples/pattern_matching.velo | ok | 6 | 7 | 392 | 12662 | 284 | 176016 |
| examples/poll_loop.velo | ok | 6 | 6 | 145 | 4526 | 208 | 166392 |
| examples/print.velo | ok | 6 | 6 | 410 | 17857 | 448 | 206904 |
| examples/priority.velo | ok | 7 | 7 | 2474 | 94374 | 543 | 242824 |
| examples/protocol_await_result.velo | ok | 6 | 6 | 741 | 28821 | 350 | 211808 |
| examples/protocol_in_async.velo | ok | 6 | 7 | 633 | 23772 | 282 | 202824 |
| examples/protocol_list.velo | ok | 6 | 7 | 340 | 12394 | 244 | 179536 |
| examples/protocol_select.velo | ok | 6 | 6 | 795 | 30794 | 356 | 211752 |
| examples/protocol_spawn_arg.velo | ok | 6 | 6 | 727 | 27986 | 338 | 207536 |
| examples/query_as_demo.velo | ok | 36 | 35 | 1667 | 72555 | 587 | 219552 |
| examples/random.velo | ok | 7 | 7 | 453 | 17433 | 248 | 175800 |
| examples/range.velo | ok | 6 | 6 | 175 | 6610 | 197 | 166392 |
| examples/raw_socket.velo | ok | 6 | 7 | 1962 | 81296 | 502 | 262288 |
| examples/read_input.velo | ok | 6 | 6 | 204 | 8282 | 317 | 207848 |
| examples/refine_narrow.velo | ok | 6 | 6 | 238 | 8976 | 266 | 175320 |
| examples/refine_of.velo | ok | 7 | 7 | 531 | 20950 | 270 | 183864 |
| examples/reflection.velo | ok | 6 | 6 | 89 | 2868 | 209 | 170992 |
| examples/regex.velo | ok | 10 | 12 | 1085 | 45852 | 474 | 239696 |
| examples/safetensors_train_roundtrip.velo | ok | 140 | 147 | 15786 | 832364 | 2252 | 521792 |
| examples/secrets.velo | ok | 7 | 7 | 454 | 16089 | 208 | 166560 |
| examples/select.velo | ok | 6 | 7 | 468 | 17100 | 258 | 197528 |
| examples/select_multi_byref.velo | ok | 6 | 6 | 600 | 23223 | 344 | 211984 |
| examples/select_multi_byref_loop.velo | ok | 5 | 6 | 609 | 23759 | 345 | 212104 |
| examples/select_typed_cases.velo | ok | 6 | 6 | 676 | 25577 | 308 | 202960 |
| examples/served_counter.velo | ok | 6 | 7 | 818 | 30656 | 415 | 238072 |
| examples/sets.velo | ok | 5 | 5 | 73 | 2465 | 277 | 175776 |
| examples/shapes.velo | ok | 5 | 5 | 298 | 10692 | 239 | 175344 |
| examples/shared_counter.velo | ok | 6 | 7 | 477 | 18675 | 347 | 296152 |
| examples/sim_world.velo | ok | 21 | 24 | 3517 | 146775 | 651 | 324088 |
| examples/sizeof.velo | ok | 6 | 6 | 149 | 4594 | 194 | 166816 |
| examples/socket_accept_if.velo | ok | 7 | 7 | 1684 | 69161 | 523 | 266424 |
| examples/socket_owner_child.velo | ok | 6 | 8 | 1756 | 70853 | 512 | 257752 |
| examples/socket_struct_helper.velo | ok | 6 | 6 | 1356 | 56440 | 541 | 267944 |
| examples/socket_write_after_close.velo | ok | 6 | 7 | 1719 | 72131 | 422 | 253160 |
| examples/sodium.velo | ok | 21 | 23 | 3683 | 159681 | 743 | 502456 |
| examples/sort.velo | ok | 7 | 7 | 748 | 29248 | 326 | 188160 |
| examples/sql_parse_demo.velo | ok | 13 | 18 | 4036 | 212365 | 757 | 255208 |
| examples/sqlite3.velo | ok | 8 | 9 | 1232 | 49931 | 373 | 207616 |
| examples/str_comprehensions.velo | ok | 6 | 6 | 195 | 8039 | 310 | 180496 |
| examples/str_enum.velo | ok | 7 | 7 | 260 | 10429 | 320 | 184808 |
| examples/string_methods.velo | ok | 5 | 6 | 201 | 7301 | 276 | 179472 |
| examples/strings.velo | ok | 6 | 6 | 169 | 6037 | 271 | 175720 |
| examples/struct_invariant.velo | ok | 7 | 8 | 1007 | 44625 | 304 | 184152 |
| examples/structs.velo | ok | 6 | 6 | 345 | 12237 | 288 | 184272 |
| examples/subprocess.velo | ok | 15 | 21 | 6318 | 266791 | 1022 | 333720 |
| examples/sum_await_result.velo | ok | 6 | 7 | 730 | 28028 | 350 | 211808 |
| examples/sum_in_async.velo | ok | 6 | 7 | 610 | 22082 | 264 | 198400 |
| examples/sum_select.velo | ok | 6 | 6 | 762 | 29390 | 354 | 211760 |
| examples/sum_spawn_arg.velo | ok | 6 | 7 | 799 | 30645 | 349 | 211656 |
| examples/sys.velo | ok | 6 | 6 | 170 | 6235 | 269 | 180776 |
| examples/task_result.velo | ok | 6 | 7 | 495 | 18517 | 283 | 203240 |
| examples/tcp_echo.velo | ok | 6 | 7 | 1648 | 67718 | 525 | 262328 |
| examples/tensor_kernels.velo | ok | 7 | 8 | 905 | 43320 | 613 | 219240 |
| examples/tensor_views.velo | ok | 6 | 7 | 499 | 23755 | 418 | 197400 |
| examples/term_progress.velo | ok | 13 | 19 | 2129 | 94349 | 561 | 234040 |
| examples/text_report.velo | ok | 8 | 9 | 1977 | 86057 | 738 | 232088 |
| examples/text_scan.velo | ok | 5 | 6 | 201 | 7550 | 237 | 171192 |
| examples/tls_echo.velo | ok | 10 | 12 | 4389 | 183048 | 783 | 325864 |
| examples/tls_no_session.velo | ok | 7 | 7 | 714 | 28338 | 346 | 198408 |
| examples/toml_settings.velo | ok | 187 | 221 | 28534 | 1521268 | 3659 | 480288 |
| examples/traffic_light.velo | ok | 6 | 6 | 208 | 6661 | 197 | 166472 |
| examples/tui_top.velo | ok | 106 | 130 | 22954 | 1132551 | 2698 | 553920 |
| examples/tuples.velo | ok | 6 | 6 | 253 | 8900 | 224 | 171248 |
| examples/types.velo | ok | 6 | 6 | 138 | 4791 | 223 | 171160 |
| examples/valuetask_in_async.velo | ok | 7 | 6 | 638 | 25954 | 261 | 198288 |
| examples/varargs.velo | ok | 6 | 6 | 290 | 11816 | 409 | 201592 |
| examples/write_file.velo | ok | 6 | 6 | 531 | 21452 | 354 | 266560 |
| examples/ws_echo.velo | ok | 135 | 178 | 38131 | 1746714 | 5081 | 1004128 |
| examples/xml_feed.velo | ok | 96 | 117 | 17422 | 838469 | 2282 | 443520 |
| examples/zlib.velo | ok | 10 | 12 | 1715 | 73229 | 505 | 288224 |

#### Front-end time per pass

Self time of each front-end phase (`VELO_CHECK_STATS=1`, the fastest of 3 `--why-not-rewind` runs per program), in us, over the programs that checked; a nested phase (a macro's sub-check, an f-string's sub-lex) is counted in its own row, never twice. Raw numbers: `frontend-20261219T062246Z.tsv`.

| Pass | Programs | Sum us | p50 us | p99 us |
|---|---|---|---|---|
| lex | 238 | 333590.3 | 90.1 | 18649.2 |
| parse | 238 | 105364.6 | 36.0 | 5476.2 |
| load | 238 | 25875.6 | 65.0 | 552.5 |
| meta_actions | 238 | 29.2 | 0.1 | 0.4 |
| decls | 238 | 8878.2 | 3.7 | 535.9 |
| synth | 238 | 63799.3 | 10.5 | 7082.7 |
| sigs | 238 | 97574.0 | 19.3 | 9143.2 |
| infer | 238 | 561019.3 | 5.1 | 39052.4 |
| bodies | 238 | 559514.5 | 72.6 | 23071.5 |
| mono | 238 | 7307.4 | 1.5 | 685.0 |
| defer_waits | 238 | 79229.0 | 15.8 | 5551.5 |
| gen_waits | 238 | 180.4 | 0.2 | 7.4 |
| dunder_waits | 238 | 389.8 | 0.2 | 21.1 |
| dunder_readonly | 238 | 36151.8 | 6.8 | 2178.8 |
| tls_ctx | 238 | 23487.5 | 3.4 | 1533.0 |
| place | 238 | 86004.8 | 11.9 | 7963.4 |
| meta_check | 238 | 824.9 | 0.4 | 39.5 |
| check | 238 | 140509.7 | 26.1 | 11830.1 |
| emit_c | 238 | 302416.2 | 113.8 | 25901.4 |
| compile | 9 | 78702.9 | 7765.4 | 24982.0 |
| total | 238 | 2510850.5 | 506.3 | 173796.8 |

#### Front-end budget vs 0.1.4

**FLAG: front-end total (us) grew +97.7% vs the baseline (1049587.8 -> 2075518.2 over 232 programs; budget 25%).** A flag, not a failure.

#### Delta vs 0.1.4

Baseline: `compiler-20261202T052244Z.tsv`. Cells are baseline -> current. A report, not a gate.

| Key | check_ms | emit_ms | c_bytes | cc_ms | bin_bytes |
|---|---|---|---|---|---|
| examples/ack.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 2356 -> 2422 (+2.8%) | 196 -> 192 (-2.0%) | 156216 -> 166352 (+6.5%) |
| examples/align.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 21114 -> 21166 (+0.2%) | 290 -> 289 (-0.3%) | 196864 -> 202976 (+3.1%) |
| examples/args_echo.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 5158 -> 5315 (+3.0%) | 279 -> 285 (+2.2%) | 174360 -> 180664 (+3.6%) |
| examples/arithmetic.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 4169 -> 4227 (+1.4%) | 195 -> 192 (-1.5%) | 152112 -> 166344 (+9.4%) |
| examples/array.velo | 7 -> 6 (-14.3%) | 7 -> 7 (+0.0%) | 24113 -> 24103 (-0.0%) | 350 -> 354 (+1.1%) | 187184 -> 193352 (+3.3%) |
| examples/array_cross_container.velo | 7 -> 6 (-14.3%) | 8 -> 8 (+0.0%) | 83679 -> 83681 (+0.0%) | 670 -> 709 (+5.8%) | 240040 -> 255568 (+6.5%) |
| examples/array_cross_region.velo | 7 -> 6 (-14.3%) | 7 -> 7 (+0.0%) | 50400 -> 50412 (+0.0%) | 497 -> 515 (+3.6%) | 218768 -> 233608 (+6.8%) |
| examples/array_iteration.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 13194 -> 13319 (+0.9%) | 327 -> 326 (-0.3%) | 178672 -> 188936 (+5.7%) |
| examples/async_await_loop.velo | 6 -> 6 (+0.0%) | 7 -> 7 (+0.0%) | 13865 -> 13913 (+0.3%) | 248 -> 243 (-2.0%) | 183352 -> 193488 (+5.5%) |
| examples/async_await_reread.velo | 7 -> 5 (-28.6%) | 7 -> 6 (-14.3%) | 13349 -> 13397 (+0.4%) | 239 -> 243 (+1.7%) | 183248 -> 193384 (+5.5%) |
| examples/async_await_scalar.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 20801 -> 20841 (+0.2%) | 265 -> 262 (-1.1%) | 187528 -> 197664 (+5.4%) |
| examples/async_await_string.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 17298 -> 17350 (+0.3%) | 270 -> 262 (-3.0%) | 196848 -> 202928 (+3.1%) |
| examples/async_bare_container.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 18841 -> 18891 (+0.3%) | 384 -> 405 (+5.5%) | 205384 -> 216320 (+5.3%) |
| examples/async_bare_list.velo | 6 -> 6 (+0.0%) | 7 -> 7 (+0.0%) | 18470 -> 18520 (+0.3%) | 298 -> 296 (-0.7%) | 197152 -> 207512 (+5.3%) |
| examples/async_bare_struct_containers.velo | 6 -> 6 (+0.0%) | 8 -> 7 (-12.5%) | 33543 -> 33670 (+0.4%) | 432 -> 464 (+7.4%) | 214104 -> 225224 (+5.2%) |
| examples/async_file.velo | 6 -> 6 (+0.0%) | 7 -> 7 (+0.0%) | 18078 -> 18361 (+1.6%) | 339 -> 340 (+0.3%) | 260136 -> 262544 (+0.9%) |
| examples/async_grandchild_byref_arg.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 28105 -> 28145 (+0.1%) | 321 -> 325 (+1.2%) | 201024 -> 207320 (+3.1%) |
| examples/async_grandchildren.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 31130 -> 31164 (+0.1%) | 308 -> 312 (+1.3%) | 191704 -> 201840 (+5.3%) |
| examples/async_guard.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 13382 -> 13570 (+1.4%) | 238 -> 241 (+1.3%) | 169512 -> 179912 (+6.1%) |
| examples/async_match_collection.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 9316 -> 9360 (+0.5%) | 292 -> 319 (+9.2%) | 173680 -> 184464 (+6.2%) |
| examples/async_math.velo | 7 -> 6 (-14.3%) | 7 -> 7 (+0.0%) | 5353 -> 5360 (+0.1%) | 200 -> 203 (+1.5%) | 156344 -> 166616 (+6.6%) |
| examples/async_method.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 21951 -> 22027 (+0.3%) | 329 -> 337 (+2.4%) | 197136 -> 207392 (+5.2%) |
| examples/async_nested_domains.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 21306 -> 21342 (+0.2%) | 270 -> 279 (+3.3%) | 187536 -> 197672 (+5.4%) |
| examples/async_range.velo | 7 -> 5 (-28.6%) | 8 -> 6 (-25.0%) | 5796 -> 5801 (+0.1%) | 200 -> 202 (+1.0%) | 156344 -> 166616 (+6.6%) |
| examples/async_struct.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 8901 -> 9013 (+1.3%) | 215 -> 228 (+6.0%) | 165224 -> 171520 (+3.8%) |
| examples/async_struct_boundary.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 19180 -> 19232 (+0.3%) | 262 -> 278 (+6.1%) | 196888 -> 203000 (+3.1%) |
| examples/async_struct_container.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 20756 -> 20804 (+0.2%) | 394 -> 428 (+8.6%) | 205440 -> 216472 (+5.4%) |
| examples/async_struct_dict.velo | 6 -> 6 (+0.0%) | 8 -> 7 (-12.5%) | 23272 -> 23322 (+0.2%) | 378 -> 410 (+8.5%) | 205312 -> 216256 (+5.3%) |
| examples/async_struct_graph.velo | 7 -> 6 (-14.3%) | 7 -> 7 (+0.0%) | 23873 -> 23899 (+0.1%) | 329 -> 354 (+7.6%) | 200912 -> 207576 (+3.3%) |
| examples/async_struct_list.velo | 7 -> 6 (-14.3%) | 8 -> 6 (-25.0%) | 20313 -> 20365 (+0.3%) | 369 -> 379 (+2.7%) | 205224 -> 216136 (+5.3%) |
| examples/async_struct_str.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 19469 -> 19521 (+0.3%) | 292 -> 290 (-0.7%) | 197048 -> 203128 (+3.1%) |
| examples/async_struct_tree.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 22927 -> 23062 (+0.6%) | 354 -> 375 (+5.9%) | 205112 -> 215912 (+5.3%) |
| examples/async_tally.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 7470 -> 7584 (+1.5%) | 302 -> 317 (+5.0%) | 177872 -> 188872 (+6.2%) |
| examples/autograd_basic.velo | 51 -> 60 (+17.6%) | 52 -> 61 (+17.3%) | 17749 -> 17789 (+0.2%) | 341 -> 364 (+6.7%) | 182944 -> 189112 (+3.4%) |
| examples/axis_reductions.velo | 7 -> 7 (+0.0%) | 8 -> 7 (-12.5%) | 33036 -> 33067 (+0.1%) | 462 -> 474 (+2.6%) | 196136 -> 206400 (+5.2%) |
| examples/binary_trees.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 8189 -> 8241 (+0.6%) | 218 -> 224 (+2.8%) | 165136 -> 175352 (+6.2%) |
| examples/bits.velo | 7 -> 6 (-14.3%) | 7 -> 7 (+0.0%) | 15021 -> 15089 (+0.5%) | 300 -> 288 (-4.0%) | 179176 -> 193496 (+8.0%) |
| examples/booleans.velo | 7 -> 5 (-28.6%) | 7 -> 6 (-14.3%) | 3779 -> 3839 (+1.6%) | 192 -> 193 (+0.5%) | 152112 -> 166344 (+9.4%) |
| examples/bubblesort.velo | 6 -> 7 (+16.7%) | 7 -> 6 (-14.3%) | 10104 -> 10134 (+0.3%) | 235 -> 231 (-1.7%) | 165120 -> 171416 (+3.8%) |
| examples/bytes_basics.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 17064 -> 17227 (+1.0%) | 323 -> 318 (-1.5%) | 186920 -> 189088 (+1.2%) |
| examples/calc_flat.velo | 7 -> 7 (+0.0%) | 8 -> 7 (-12.5%) | 47937 -> 48074 (+0.3%) | 515 -> 539 (+4.7%) | 204288 -> 219400 (+7.4%) |
| examples/chan_bounded.velo | 6 -> 6 (+0.0%) | 7 -> 7 (+0.0%) | 20298 -> 20336 (+0.2%) | 259 -> 263 (+1.5%) | 196360 -> 202392 (+3.1%) |
| examples/chan_close.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 6191 -> 6239 (+0.8%) | 203 -> 210 (+3.4%) | 160920 -> 171048 (+6.3%) |
| examples/chan_domain_match.velo | 7 -> 5 (-28.6%) | 8 -> 7 (-12.5%) | 33158 -> 33192 (+0.1%) | 305 -> 306 (+0.3%) | 201424 -> 207552 (+3.0%) |
| examples/chan_forwarder.velo | 7 -> 6 (-14.3%) | 7 -> 7 (+0.0%) | 31466 -> 32326 (+2.7%) | 319 -> 318 (-0.3%) | 205840 -> 212072 (+3.0%) |
| examples/chan_owner_backpressure.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 17201 -> 17186 (-0.1%) | 245 -> 259 (+5.7%) | 192112 -> 198280 (+3.2%) |
| examples/chan_owner_feeds.velo | 7 -> 6 (-14.3%) | 8 -> 7 (-12.5%) | 16644 -> 16676 (+0.2%) | 257 -> 256 (-0.4%) | 191872 -> 197904 (+3.1%) |
| examples/chan_owner_recv.velo | 7 -> 6 (-14.3%) | 6 -> 6 (+0.0%) | 13625 -> 13673 (+0.4%) | 237 -> 231 (-2.5%) | 183032 -> 184968 (+1.1%) |
| examples/chan_producer_branches.velo | 6 -> 6 (+0.0%) | 8 -> 6 (-25.0%) | 22052 -> 22071 (+0.1%) | 264 -> 265 (+0.4%) | 196168 -> 202336 (+3.1%) |
| examples/chan_recv_byref.velo | 7 -> 6 (-14.3%) | 8 -> 6 (-25.0%) | 24763 -> 24861 (+0.4%) | 303 -> 298 (-1.7%) | 201720 -> 207848 (+3.0%) |
| examples/chan_sync_helper.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 16086 -> 16124 (+0.2%) | 245 -> 249 (+1.6%) | 191872 -> 197904 (+3.1%) |
| examples/chan_two_consumers.velo | 7 -> 6 (-14.3%) | 7 -> 7 (+0.0%) | 24490 -> 24520 (+0.1%) | 273 -> 274 (+0.4%) | 196208 -> 202240 (+3.1%) |
| examples/channels.velo | 7 -> 6 (-14.3%) | 7 -> 7 (+0.0%) | 21992 -> 22030 (+0.2%) | 263 -> 264 (+0.4%) | 196168 -> 202200 (+3.1%) |
| examples/char_result.velo | 6 -> 5 (-16.7%) | 7 -> 6 (-14.3%) | 1880 -> 1948 (+3.6%) | 189 -> 196 (+3.7%) | 151944 -> 166176 (+9.4%) |
| examples/chart_page.velo | 26 -> 37 (+42.3%) | 42 -> 50 (+19.0%) | 376575 -> 454461 (+20.7%) | 1260 -> 1542 (+22.4%) | 310400 -> 350000 (+12.8%) |
| examples/chart_svg.velo | 26 -> 35 (+34.6%) | 40 -> 47 (+17.5%) | 352159 -> 430060 (+22.1%) | 1183 -> 1448 (+22.4%) | 297456 -> 333016 (+12.0%) |
| examples/classifier_serve.velo | 107 -> 252 (+135.5%) | 149 -> 285 (+91.3%) | 1417052 -> 1944820 (+37.2%) | 3785 -> 5088 (+34.4%) | 750176 -> 931928 (+24.2%) |
| examples/classifier_train.velo | 75 -> 173 (+130.7%) | 95 -> 189 (+98.9%) | 587215 -> 875733 (+49.1%) | 1681 -> 2314 (+37.7%) | 417608 -> 503664 (+20.6%) |
| examples/closures.velo | 7 -> 6 (-14.3%) | 8 -> 6 (-25.0%) | 21769 -> 21922 (+0.7%) | 359 -> 388 (+8.1%) | 187240 -> 197928 (+5.7%) |
| examples/command_args.velo | 6 -> 5 (-16.7%) | 8 -> 6 (-25.0%) | 5948 -> 6016 (+1.1%) | 271 -> 277 (+2.2%) | 169256 -> 179488 (+6.0%) |
| examples/command_dispatch.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 7192 -> 7242 (+0.7%) | 217 -> 225 (+3.7%) | 165320 -> 171400 (+3.7%) |
| examples/compile_reflection.velo | 6 -> 5 (-16.7%) | 7 -> 6 (-14.3%) | 12450 -> 12504 (+0.4%) | 286 -> 294 (+2.8%) | 178456 -> 188720 (+5.8%) |
| examples/comprehension_iterables.velo | 6 -> 5 (-16.7%) | 7 -> 6 (-14.3%) | 8982 -> 9032 (+0.6%) | 308 -> 329 (+6.8%) | 173856 -> 189064 (+8.7%) |
| examples/comprehensions.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 8725 -> 8775 (+0.6%) | 281 -> 313 (+11.4%) | 169360 -> 184424 (+8.9%) |
| examples/concurrency.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 10892 -> 10948 (+0.5%) | 225 -> 239 (+6.2%) | 174392 -> 184528 (+5.8%) |
| examples/const_generics.velo | 7 -> 6 (-14.3%) | 8 -> 6 (-25.0%) | 7171 -> 7328 (+2.2%) | 300 -> 301 (+0.3%) | 174648 -> 185048 (+6.0%) |
| examples/const_tables.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 10143 -> 10375 (+2.3%) | 338 -> 352 (+4.1%) | 177760 -> 192728 (+8.4%) |
| examples/control_flow.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 2196 -> 2264 (+3.1%) | 192 -> 181 (-5.7%) | 151896 -> 166128 (+9.4%) |
| examples/coop_for.velo | 7 -> 5 (-28.6%) | 7 -> 6 (-14.3%) | 2657 -> 2674 (+0.6%) | 195 -> 184 (-5.6%) | 151896 -> 166256 (+9.5%) |
| examples/coop_for_list.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 5083 -> 5207 (+2.4%) | 224 -> 220 (-1.8%) | 161112 -> 171680 (+6.6%) |
| examples/coop_index_scan.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 6628 -> 6742 (+1.7%) | 237 -> 228 (-3.8%) | 165184 -> 171480 (+3.8%) |
| examples/coop_loop.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 2647 -> 2664 (+0.6%) | 185 -> 187 (+1.1%) | 151896 -> 166256 (+9.5%) |
| examples/coop_scan.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 4392 -> 4516 (+2.8%) | 223 -> 213 (-4.5%) | 161032 -> 171392 (+6.4%) |
| examples/coop_search.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 5314 -> 5315 (+0.0%) | 197 -> 205 (+4.1%) | 152064 -> 166480 (+9.5%) |
| examples/coop_set.velo | 6 -> 5 (-16.7%) | 7 -> 6 (-14.3%) | 6602 -> 6716 (+1.7%) | 263 -> 284 (+8.0%) | 165184 -> 184248 (+11.5%) |
| examples/copy_on_write.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 17242 -> 17296 (+0.3%) | 278 -> 283 (+1.8%) | 192640 -> 203032 (+5.4%) |
| examples/cuda_hello.velo | 11 -> 12 (+9.1%) | 16 -> 15 (-6.2%) | 248975 -> 252428 (+1.4%) | 741 -> 750 (+1.2%) | 245840 -> 256448 (+4.3%) |
| examples/dataflow.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 15525 -> 15577 (+0.3%) | 249 -> 250 (+0.4%) | 183352 -> 193488 (+5.5%) |
| examples/datasets_demo.velo | 11 -> 15 (+36.4%) | 17 -> 17 (+0.0%) | 155382 -> 161055 (+3.7%) | 863 -> 868 (+0.6%) | 307704 -> 323320 (+5.1%) |
| examples/datetime.velo | 9 -> 11 (+22.2%) | 12 -> 14 (+16.7%) | 130252 -> 132050 (+1.4%) | 542 -> 550 (+1.5%) | 195136 -> 201280 (+3.1%) |
| examples/default_args.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 8143 -> 8220 (+0.9%) | 304 -> 296 (-2.6%) | 174368 -> 184728 (+5.9%) |
| examples/deferred_gate.velo | 7 -> 6 (-14.3%) | 7 -> 7 (+0.0%) | 29333 -> 29369 (+0.1%) | 367 -> 358 (-2.5%) | 210352 -> 216480 (+2.9%) |
| examples/derive.velo | 7 -> 7 (+0.0%) | 7 -> 7 (+0.0%) | 21398 -> 21438 (+0.2%) | 359 -> 353 (-1.7%) | 187568 -> 193656 (+3.2%) |
| examples/derive_iter.velo | 26 -> 10 (-61.5%) | 28 -> 11 (-60.7%) | 94853 -> 101948 (+7.5%) | 497 -> 540 (+8.7%) | 199648 -> 211312 (+5.8%) |
| examples/derive_name.velo | 6 -> 7 (+16.7%) | 7 -> 7 (+0.0%) | 8564 -> 8677 (+1.3%) | 312 -> 320 (+2.6%) | 174216 -> 184584 (+6.0%) |
| examples/dict_compare.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 9451 -> 9485 (+0.4%) | 323 -> 355 (+9.9%) | 173744 -> 188784 (+8.7%) |
| examples/dict_int_match.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 4220 -> 4288 (+1.6%) | 266 -> 282 (+6.0%) | 164960 -> 179888 (+9.0%) |
| examples/dict_int_mutate.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 6708 -> 6758 (+0.7%) | 268 -> 294 (+9.7%) | 169128 -> 179904 (+6.4%) |
| examples/dicts.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 5211 -> 5271 (+1.2%) | 302 -> 319 (+5.6%) | 173464 -> 188336 (+8.6%) |
| examples/domain_deadline.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 26056 -> 26052 (-0.0%) | 346 -> 356 (+2.9%) | 205864 -> 211952 (+3.0%) |
| examples/domain_escape_error.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 44403 -> 44477 (+0.2%) | 404 -> 418 (+3.5%) | 210440 -> 220624 (+4.8%) |
| examples/domain_in_loop.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 13516 -> 13570 (+0.4%) | 236 -> 244 (+3.4%) | 183360 -> 193496 (+5.5%) |
| examples/domain_sleep.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 13747 -> 13797 (+0.4%) | 241 -> 249 (+3.3%) | 183352 -> 193488 (+5.5%) |
| examples/dotted.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 4257 -> 4321 (+1.5%) | 206 -> 192 (-6.8%) | 156256 -> 166392 (+6.5%) |
| examples/double_buffer.velo | 7 -> 6 (-14.3%) | 7 -> 7 (+0.0%) | 30350 -> 30490 (+0.5%) | 386 -> 399 (+3.4%) | 214848 -> 221064 (+2.9%) |
| examples/echo_server.velo | 6 -> 6 (+0.0%) | 7 -> 7 (+0.0%) | 53692 -> 68469 (+27.5%) | 460 -> 521 (+13.3%) | 243432 -> 262184 (+7.7%) |
| examples/elementwise_kernels.velo | 20 -> 21 (+5.0%) | 21 -> 21 (+0.0%) | 25087 -> 25214 (+0.5%) | 381 -> 381 (+0.0%) | 191352 -> 193416 (+1.1%) |
| examples/entry_fallible_str_faults.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 10551 -> 10660 (+1.0%) | 324 -> 320 (-1.2%) | 173616 -> 188080 (+8.3%) |
| examples/entry_none_result.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 3964 -> 4032 (+1.7%) | 264 -> 262 (-0.8%) | 169832 -> 180016 (+6.0%) |
| examples/enum_main.velo | 7 -> 6 (-14.3%) | 7 -> 7 (+0.0%) | 1930 -> 1998 (+3.5%) | 187 -> 182 (-2.7%) | 151896 -> 166128 (+9.4%) |
| examples/enums.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 2448 -> 2516 (+2.8%) | 182 -> 185 (+1.6%) | 151896 -> 166128 (+9.4%) |
| examples/errors.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 14461 -> 14567 (+0.7%) | 299 -> 300 (+0.3%) | 174152 -> 180240 (+3.5%) |
| examples/escape_join.velo | 6 -> 6 (+0.0%) | 7 -> 7 (+0.0%) | 48898 -> 48958 (+0.1%) | 422 -> 439 (+4.0%) | 214568 -> 220648 (+2.8%) |
| examples/expr_tree.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 14360 -> 14464 (+0.7%) | 214 -> 221 (+3.3%) | 161024 -> 171208 (+6.3%) |
| examples/extern_bool.velo | 7 -> 6 (-14.3%) | 6 -> 6 (+0.0%) | 12022 -> 12284 (+2.2%) | 312 -> 321 (+2.9%) | 179224 -> 189400 (+5.7%) |
| examples/extern_out.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 12345 -> 12502 (+1.3%) | 227 -> 227 (+0.0%) | 165568 -> 171712 (+3.7%) |
| examples/extern_view.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 21305 -> 21361 (+0.3%) | 291 -> 290 (-0.3%) | 178984 -> 185064 (+3.4%) |
| examples/fallible_generator.velo | 7 -> 6 (-14.3%) | 8 -> 7 (-12.5%) | 28506 -> 28942 (+1.5%) | 283 -> 283 (+0.0%) | 173736 -> 180080 (+3.7%) |
| examples/fallible_tuple.velo | 7 -> 7 (+0.0%) | 8 -> 7 (-12.5%) | 49054 -> 49238 (+0.4%) | 367 -> 389 (+6.0%) | 205144 -> 211232 (+3.0%) |
| examples/fanout.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 13753 -> 13805 (+0.4%) | 237 -> 243 (+2.5%) | 183360 -> 193496 (+5.5%) |
| examples/fanout_list.velo | 7 -> 6 (-14.3%) | 8 -> 6 (-25.0%) | 17323 -> 17666 (+2.0%) | 273 -> 280 (+2.6%) | 192392 -> 202760 (+5.4%) |
| examples/field_defaults.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 6515 -> 6573 (+0.9%) | 225 -> 232 (+3.1%) | 161024 -> 171208 (+6.3%) |
| examples/flags_enum.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 2809 -> 2877 (+2.4%) | 188 -> 193 (+2.7%) | 151896 -> 166128 (+9.4%) |
| examples/fs_seek.velo | 9 -> 18 (+100.0%) | 10 -> 17 (+70.0%) | 34741 -> 34873 (+0.4%) | 383 -> 384 (+0.3%) | 264568 -> 275032 (+4.0%) |
| examples/function_value_tables.velo | 8 -> 6 (-25.0%) | 8 -> 7 (-12.5%) | 39879 -> 40046 (+0.4%) | 436 -> 460 (+5.5%) | 196200 -> 207208 (+5.6%) |
| examples/functions.velo | 7 -> 6 (-14.3%) | 6 -> 6 (+0.0%) | 2567 -> 2631 (+2.5%) | 186 -> 189 (+1.6%) | 152072 -> 166304 (+9.4%) |
| examples/gather_sum.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 13592 -> 13646 (+0.4%) | 239 -> 246 (+2.9%) | 183360 -> 193496 (+5.5%) |
| examples/generator_tasks.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 13113 -> 13254 (+1.1%) | 248 -> 247 (-0.4%) | 169512 -> 175856 (+3.7%) |
| examples/generic_struct_cross.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 18210 -> 18266 (+0.3%) | 270 -> 271 (+0.4%) | 196736 -> 202856 (+3.1%) |
| examples/generic_struct_graph_cross.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 23253 -> 23305 (+0.2%) | 325 -> 349 (+7.4%) | 200792 -> 207432 (+3.3%) |
| examples/generics.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 7492 -> 7550 (+0.8%) | 237 -> 232 (-2.1%) | 161016 -> 171200 (+6.3%) |
| examples/grad_descent.velo | 63 -> 68 (+7.9%) | 63 -> 69 (+9.5%) | 35431 -> 35422 (-0.0%) | 502 -> 520 (+3.6%) | 196096 -> 202272 (+3.1%) |
| examples/grade_book.velo | 7 -> 7 (+0.0%) | 9 -> 8 (-11.1%) | 71760 -> 72668 (+1.3%) | 606 -> 621 (+2.5%) | 294344 -> 301456 (+2.4%) |
| examples/html_cached.velo | 99 -> 320 (+223.2%) | 108 -> 329 (+204.6%) | 341961 -> 417479 (+22.1%) | 1140 -> 1384 (+21.4%) | 415256 -> 459712 (+10.7%) |
| examples/html_page.velo | 69 -> 140 (+102.9%) | 130 -> 187 (+43.8%) | 1407962 -> 1725503 (+22.6%) | 3792 -> 4954 (+30.6%) | 628792 -> 899768 (+43.1%) |
| examples/http_counter.velo | 34 -> 90 (+164.7%) | 77 -> 128 (+66.2%) | 1172248 -> 1411745 (+20.4%) | 3134 -> 4137 (+32.0%) | 608448 -> 874960 (+43.8%) |
| examples/http_hello.velo | 35 -> 84 (+140.0%) | 68 -> 112 (+64.7%) | 933833 -> 1153885 (+23.6%) | 2538 -> 3363 (+32.5%) | 526808 -> 772784 (+46.7%) |
| examples/http_parse.velo | 34 -> 51 (+50.0%) | 36 -> 52 (+44.4%) | 167063 -> 174819 (+4.6%) | 689 -> 703 (+2.0%) | 229312 -> 240048 (+4.7%) |
| examples/http_response.velo | 33 -> 49 (+48.5%) | 38 -> 54 (+42.1%) | 281246 -> 285375 (+1.5%) | 742 -> 756 (+1.9%) | 246912 -> 253408 (+2.6%) |
| examples/http_routes.velo | 35 -> 88 (+151.4%) | 76 -> 127 (+67.1%) | 1134604 -> 1368289 (+20.6%) | 3041 -> 3959 (+30.2%) | 591440 -> 853800 (+44.4%) |
| examples/http_stats.velo | 34 -> 90 (+164.7%) | 79 -> 124 (+57.0%) | 1096813 -> 1327287 (+21.0%) | 2998 -> 3957 (+32.0%) | 683912 -> 844960 (+23.5%) |
| examples/image.velo | new | new | new | new | new |
| examples/inline_await.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 13940 -> 13994 (+0.4%) | 244 -> 244 (+0.0%) | 183360 -> 193496 (+5.5%) |
| examples/inventory.velo | 11 -> 12 (+9.1%) | 16 -> 14 (-12.5%) | 144443 -> 145205 (+0.5%) | 838 -> 836 (-0.2%) | 239728 -> 250984 (+4.7%) |
| examples/json_orders.velo | 57 -> 124 (+117.5%) | 117 -> 169 (+44.4%) | 1373648 -> 1615795 (+17.6%) | 3653 -> 4622 (+26.5%) | 629288 -> 884336 (+40.5%) |
| examples/lambda_in_async.velo | 7 -> 6 (-14.3%) | 8 -> 7 (-12.5%) | 27192 -> 27340 (+0.5%) | 318 -> 345 (+8.5%) | 196912 -> 207600 (+5.4%) |
| examples/linked_list.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 8410 -> 8460 (+0.6%) | 223 -> 219 (-1.8%) | 165168 -> 175384 (+6.2%) |
| examples/list_of_sums.velo | 6 -> 6 (+0.0%) | 8 -> 7 (-12.5%) | 31778 -> 31947 (+0.5%) | 379 -> 407 (+7.4%) | 205112 -> 216072 (+5.3%) |
| examples/list_str_compare.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 3658 -> 3726 (+1.9%) | 237 -> 230 (-3.0%) | 161064 -> 171424 (+6.4%) |
| examples/lists.velo | 7 -> 6 (-14.3%) | 6 -> 6 (+0.0%) | 5082 -> 5138 (+1.1%) | 219 -> 212 (-3.2%) | 160888 -> 171104 (+6.3%) |
| examples/logging_basics.velo | 7 -> 7 (+0.0%) | 8 -> 8 (+0.0%) | 34610 -> 35157 (+1.6%) | 447 -> 449 (+0.4%) | 200568 -> 206752 (+3.1%) |
| examples/macro_item.velo | 20 -> 20 (+0.0%) | 20 -> 21 (+5.0%) | 11622 -> 11687 (+0.6%) | 305 -> 324 (+6.2%) | 178336 -> 188696 (+5.8%) |
| examples/macro_procedural.velo | 21 -> 20 (-4.8%) | 21 -> 21 (+0.0%) | 4878 -> 4946 (+1.4%) | 293 -> 295 (+0.7%) | 169960 -> 180144 (+6.0%) |
| examples/macro_template.velo | 7 -> 7 (+0.0%) | 7 -> 7 (+0.0%) | 6244 -> 6312 (+1.1%) | 304 -> 312 (+2.6%) | 174208 -> 184384 (+5.8%) |
| examples/mandelbrot.velo | 6 -> 6 (+0.0%) | 8 -> 6 (-25.0%) | 8374 -> 8402 (+0.3%) | 197 -> 197 (+0.0%) | 160304 -> 166344 (+3.8%) |
| examples/match_captures.velo | 6 -> 6 (+0.0%) | 7 -> 7 (+0.0%) | 9808 -> 9914 (+1.1%) | 215 -> 215 (+0.0%) | 160888 -> 171072 (+6.3%) |
| examples/match_park.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 5644 -> 5694 (+0.9%) | 202 -> 201 (-0.5%) | 156256 -> 166392 (+6.5%) |
| examples/match_strings.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 6684 -> 6788 (+1.6%) | 248 -> 239 (-3.6%) | 165144 -> 171408 (+3.8%) |
| examples/math.velo | 7 -> 7 (+0.0%) | 8 -> 7 (-12.5%) | 4591 -> 4653 (+1.4%) | 201 -> 204 (+1.5%) | 156312 -> 166448 (+6.5%) |
| examples/matmul.velo | 8 -> 7 (-12.5%) | 9 -> 8 (-11.1%) | 45061 -> 45314 (+0.6%) | 529 -> 532 (+0.6%) | 204256 -> 214520 (+5.0%) |
| examples/metal_hello.velo | 9 -> 10 (+11.1%) | 12 -> 12 (+0.0%) | 170528 -> 173796 (+1.9%) | 637 -> 655 (+2.8%) | 227104 -> 233592 (+2.9%) |
| examples/mixed_native.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 8609 -> 8717 (+1.3%) | 219 -> 234 (+6.8%) | 169336 -> 175632 (+3.7%) |
| examples/model_roundtrip.velo | 17 -> 72 (+323.5%) | 20 -> 87 (+335.0%) | 141144 -> 834072 (+490.9%) | 829 -> 2213 (+166.9%) | 303584 -> 509096 (+67.7%) |
| examples/multi_generic_struct_cross.velo | 6 -> 6 (+0.0%) | 6 -> 7 (+16.7%) | 20068 -> 20122 (+0.3%) | 282 -> 284 (+0.7%) | 196760 -> 202840 (+3.1%) |
| examples/mutable_lists.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 8308 -> 8354 (+0.6%) | 235 -> 227 (-3.4%) | 165120 -> 171416 (+3.8%) |
| examples/named_loop_async.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 37491 -> 38187 (+1.9%) | 384 -> 390 (+1.6%) | 210456 -> 216696 (+3.0%) |
| examples/named_loop_sync.velo | 6 -> 6 (+0.0%) | 7 -> 7 (+0.0%) | 48781 -> 49143 (+0.7%) | 355 -> 362 (+2.0%) | 251032 -> 257400 (+2.5%) |
| examples/nested_generic_box.velo | 6 -> 7 (+16.7%) | 7 -> 6 (-14.3%) | 13826 -> 13888 (+0.4%) | 294 -> 299 (+1.7%) | 174096 -> 188456 (+8.2%) |
| examples/nested_generics.velo | 6 -> 6 (+0.0%) | 7 -> 7 (+0.0%) | 10942 -> 11073 (+1.2%) | 309 -> 338 (+9.4%) | 177648 -> 188512 (+6.1%) |
| examples/nqueens.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 11785 -> 11799 (+0.1%) | 237 -> 243 (+2.5%) | 173776 -> 180072 (+3.6%) |
| examples/one_liners.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 3410 -> 3567 (+4.6%) | 220 -> 214 (-2.7%) | 160824 -> 171080 (+6.4%) |
| examples/opencl_hello.velo | 11 -> 14 (+27.3%) | 17 -> 17 (+0.0%) | 296424 -> 300017 (+1.2%) | 842 -> 845 (+0.4%) | 267104 -> 273384 (+2.4%) |
| examples/operators.velo | 7 -> 5 (-28.6%) | 7 -> 6 (-14.3%) | 4840 -> 4894 (+1.1%) | 193 -> 198 (+2.6%) | 152112 -> 166344 (+9.4%) |
| examples/os_sessions.velo | 13 -> 19 (+46.2%) | 16 -> 22 (+37.5%) | 105338 -> 107628 (+2.2%) | 605 -> 632 (+4.5%) | 307600 -> 327880 (+6.6%) |
| examples/parallel_for_capture.velo | 7 -> 6 (-14.3%) | 7 -> 7 (+0.0%) | 17615 -> 20940 (+18.9%) | 282 -> 279 (-1.1%) | 183648 -> 194024 (+5.6%) |
| examples/parallel_for_min.velo | 6 -> 6 (+0.0%) | 7 -> 7 (+0.0%) | 15049 -> 18362 (+22.0%) | 265 -> 279 (+5.3%) | 183552 -> 189832 (+3.4%) |
| examples/parallel_for_nd.velo | 7 -> 6 (-14.3%) | 7 -> 7 (+0.0%) | 19509 -> 23002 (+17.9%) | 287 -> 300 (+4.5%) | 187896 -> 198192 (+5.5%) |
| examples/paths.velo | 9 -> 10 (+11.1%) | 12 -> 12 (+0.0%) | 93606 -> 93531 (-0.1%) | 564 -> 561 (-0.5%) | 213688 -> 224232 (+4.9%) |
| examples/pattern_matching.velo | 7 -> 6 (-14.3%) | 7 -> 7 (+0.0%) | 12556 -> 12662 (+0.8%) | 269 -> 284 (+5.6%) | 165216 -> 176016 (+6.5%) |
| examples/poll_loop.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 4468 -> 4526 (+1.3%) | 193 -> 208 (+7.8%) | 156256 -> 166392 (+6.5%) |
| examples/print.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 17739 -> 17857 (+0.7%) | 422 -> 448 (+6.2%) | 195920 -> 206904 (+5.6%) |
| examples/priority.velo | 7 -> 7 (+0.0%) | 8 -> 7 (-12.5%) | 94275 -> 94374 (+0.1%) | 543 -> 543 (+0.0%) | 236696 -> 242824 (+2.6%) |
| examples/protocol_await_result.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 28735 -> 28821 (+0.3%) | 333 -> 350 (+5.1%) | 201064 -> 211808 (+5.3%) |
| examples/protocol_in_async.velo | 6 -> 6 (+0.0%) | 7 -> 7 (+0.0%) | 23688 -> 23772 (+0.4%) | 277 -> 282 (+1.8%) | 192568 -> 202824 (+5.3%) |
| examples/protocol_list.velo | 7 -> 6 (-14.3%) | 8 -> 7 (-12.5%) | 12207 -> 12394 (+1.5%) | 243 -> 244 (+0.4%) | 169272 -> 179536 (+6.1%) |
| examples/protocol_select.velo | 6 -> 6 (+0.0%) | 8 -> 6 (-25.0%) | 30421 -> 30794 (+1.2%) | 341 -> 356 (+4.4%) | 201016 -> 211752 (+5.3%) |
| examples/protocol_spawn_arg.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 27898 -> 27986 (+0.3%) | 320 -> 338 (+5.6%) | 196800 -> 207536 (+5.5%) |
| examples/query_as_demo.velo | 31 -> 36 (+16.1%) | 34 -> 35 (+2.9%) | 45240 -> 72555 (+60.4%) | 442 -> 587 (+32.8%) | 196488 -> 219552 (+11.7%) |
| examples/random.velo | 7 -> 7 (+0.0%) | 8 -> 7 (-12.5%) | 14689 -> 17433 (+18.7%) | 238 -> 248 (+4.2%) | 169232 -> 175800 (+3.9%) |
| examples/range.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 6564 -> 6610 (+0.7%) | 195 -> 197 (+1.0%) | 160352 -> 166392 (+3.8%) |
| examples/raw_socket.velo | 6 -> 6 (+0.0%) | 7 -> 7 (+0.0%) | 67592 -> 81296 (+20.3%) | 507 -> 502 (-1.0%) | 256008 -> 262288 (+2.5%) |
| examples/read_input.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 8127 -> 8282 (+1.9%) | 309 -> 317 (+2.6%) | 201456 -> 207848 (+3.2%) |
| examples/refine_narrow.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 8641 -> 8976 (+3.9%) | 266 -> 266 (+0.0%) | 169184 -> 175320 (+3.6%) |
| examples/refine_of.velo | 7 -> 7 (+0.0%) | 7 -> 7 (+0.0%) | 20577 -> 20950 (+1.8%) | 272 -> 270 (-0.7%) | 173632 -> 183864 (+5.9%) |
| examples/reflection.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 2800 -> 2868 (+2.4%) | 206 -> 209 (+1.5%) | 160808 -> 170992 (+6.3%) |
| examples/regex.velo | 9 -> 10 (+11.1%) | 10 -> 12 (+20.0%) | 18964 -> 45852 (+141.8%) | 302 -> 474 (+57.0%) | 212480 -> 239696 (+12.8%) |
| examples/safetensors_train_roundtrip.velo | new | new | new | new | new |
| examples/secrets.velo | 8 -> 7 (-12.5%) | 8 -> 7 (-12.5%) | 16049 -> 16089 (+0.2%) | 213 -> 208 (-2.3%) | 160776 -> 166560 (+3.6%) |
| examples/select.velo | 7 -> 6 (-14.3%) | 7 -> 7 (+0.0%) | 16762 -> 17100 (+2.0%) | 250 -> 258 (+3.2%) | 187392 -> 197528 (+5.4%) |
| examples/select_multi_byref.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 23177 -> 23223 (+0.2%) | 346 -> 344 (-0.6%) | 205896 -> 211984 (+3.0%) |
| examples/select_multi_byref_loop.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 23711 -> 23759 (+0.2%) | 345 -> 345 (+0.0%) | 206016 -> 212104 (+3.0%) |
| examples/select_typed_cases.velo | 7 -> 6 (-14.3%) | 6 -> 6 (+0.0%) | 25533 -> 25577 (+0.2%) | 285 -> 308 (+8.1%) | 196872 -> 202960 (+3.1%) |
| examples/served_counter.velo | 7 -> 6 (-14.3%) | 7 -> 7 (+0.0%) | 30192 -> 30656 (+1.5%) | 409 -> 415 (+1.5%) | 231456 -> 238072 (+2.9%) |
| examples/sets.velo | 6 -> 5 (-16.7%) | 7 -> 5 (-28.6%) | 2397 -> 2465 (+2.8%) | 257 -> 277 (+7.8%) | 164976 -> 175776 (+6.5%) |
| examples/shapes.velo | 7 -> 5 (-28.6%) | 7 -> 5 (-28.6%) | 10594 -> 10692 (+0.9%) | 232 -> 239 (+3.0%) | 165080 -> 175344 (+6.2%) |
| examples/shared_counter.velo | 6 -> 6 (+0.0%) | 7 -> 7 (+0.0%) | 18635 -> 18675 (+0.2%) | 329 -> 347 (+5.5%) | 290240 -> 296152 (+2.0%) |
| examples/sim_world.velo | 15 -> 21 (+40.0%) | 18 -> 24 (+33.3%) | 143584 -> 146775 (+2.2%) | 626 -> 651 (+4.0%) | 304064 -> 324088 (+6.6%) |
| examples/sizeof.velo | 7 -> 6 (-14.3%) | 6 -> 6 (+0.0%) | 4526 -> 4594 (+1.5%) | 204 -> 194 (-4.9%) | 160696 -> 166816 (+3.8%) |
| examples/socket_accept_if.velo | 7 -> 7 (+0.0%) | 8 -> 7 (-12.5%) | 54396 -> 69161 (+27.1%) | 460 -> 523 (+13.7%) | 247712 -> 266424 (+7.6%) |
| examples/socket_owner_child.velo | 7 -> 6 (-14.3%) | 8 -> 8 (+0.0%) | 50665 -> 70853 (+39.8%) | 388 -> 512 (+32.0%) | 234544 -> 257752 (+9.9%) |
| examples/socket_struct_helper.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 45354 -> 56440 (+24.4%) | 482 -> 541 (+12.2%) | 256544 -> 267944 (+4.4%) |
| examples/socket_write_after_close.velo | 7 -> 6 (-14.3%) | 7 -> 7 (+0.0%) | 52727 -> 72131 (+36.8%) | 391 -> 422 (+7.9%) | 238728 -> 253160 (+6.0%) |
| examples/sodium.velo | new | new | new | new | new |
| examples/sort.velo | 7 -> 7 (+0.0%) | 7 -> 7 (+0.0%) | 29190 -> 29248 (+0.2%) | 316 -> 326 (+3.2%) | 181864 -> 188160 (+3.5%) |
| examples/sql_parse_demo.velo | 11 -> 13 (+18.2%) | 16 -> 18 (+12.5%) | 191458 -> 212365 (+10.9%) | 722 -> 757 (+4.8%) | 238608 -> 255208 (+7.0%) |
| examples/sqlite3.velo | 8 -> 8 (+0.0%) | 10 -> 9 (-10.0%) | 49345 -> 49931 (+1.2%) | 371 -> 373 (+0.5%) | 197072 -> 207616 (+5.4%) |
| examples/str_comprehensions.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 7979 -> 8039 (+0.8%) | 302 -> 310 (+2.6%) | 173768 -> 180496 (+3.9%) |
| examples/str_enum.velo | 7 -> 7 (+0.0%) | 7 -> 7 (+0.0%) | 10227 -> 10429 (+2.0%) | 323 -> 320 (-0.9%) | 174448 -> 184808 (+5.9%) |
| examples/string_methods.velo | 7 -> 5 (-28.6%) | 7 -> 6 (-14.3%) | 7255 -> 7301 (+0.6%) | 267 -> 276 (+3.4%) | 169288 -> 179472 (+6.0%) |
| examples/strings.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 5972 -> 6037 (+1.1%) | 272 -> 271 (-0.4%) | 173544 -> 175720 (+1.3%) |
| examples/struct_invariant.velo | 7 -> 7 (+0.0%) | 9 -> 8 (-11.1%) | 44219 -> 44625 (+0.9%) | 301 -> 304 (+1.0%) | 182112 -> 184152 (+1.1%) |
| examples/structs.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 12187 -> 12237 (+0.4%) | 292 -> 288 (-1.4%) | 174064 -> 184272 (+5.9%) |
| examples/subprocess.velo | 12 -> 15 (+25.0%) | 17 -> 21 (+23.5%) | 224094 -> 266791 (+19.1%) | 877 -> 1022 (+16.5%) | 305480 -> 333720 (+9.2%) |
| examples/sum_await_result.velo | 6 -> 6 (+0.0%) | 7 -> 7 (+0.0%) | 27946 -> 28028 (+0.3%) | 333 -> 350 (+5.1%) | 201072 -> 211808 (+5.3%) |
| examples/sum_in_async.velo | 7 -> 6 (-14.3%) | 6 -> 7 (+16.7%) | 22002 -> 22082 (+0.4%) | 265 -> 264 (-0.4%) | 188184 -> 198400 (+5.4%) |
| examples/sum_select.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 29018 -> 29390 (+1.3%) | 333 -> 354 (+6.3%) | 201016 -> 211760 (+5.3%) |
| examples/sum_spawn_arg.velo | 7 -> 6 (-14.3%) | 7 -> 7 (+0.0%) | 30565 -> 30645 (+0.3%) | 335 -> 349 (+4.2%) | 200920 -> 211656 (+5.3%) |
| examples/sys.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 6060 -> 6235 (+2.9%) | 265 -> 269 (+1.5%) | 174376 -> 180776 (+3.7%) |
| examples/task_result.velo | 7 -> 6 (-14.3%) | 7 -> 7 (+0.0%) | 18475 -> 18517 (+0.2%) | 288 -> 283 (-1.7%) | 196944 -> 203240 (+3.2%) |
| examples/tcp_echo.velo | 6 -> 6 (+0.0%) | 8 -> 7 (-12.5%) | 53123 -> 67718 (+27.5%) | 465 -> 525 (+12.9%) | 247712 -> 262328 (+5.9%) |
| examples/tensor_kernels.velo | 7 -> 7 (+0.0%) | 8 -> 8 (+0.0%) | 43287 -> 43320 (+0.1%) | 585 -> 613 (+4.8%) | 208848 -> 219240 (+5.0%) |
| examples/tensor_views.velo | 6 -> 6 (+0.0%) | 7 -> 7 (+0.0%) | 23650 -> 23755 (+0.4%) | 408 -> 418 (+2.5%) | 195336 -> 197400 (+1.1%) |
| examples/term_progress.velo | 12 -> 13 (+8.3%) | 15 -> 19 (+26.7%) | 93757 -> 94349 (+0.6%) | 564 -> 561 (-0.5%) | 227592 -> 234040 (+2.8%) |
| examples/text_report.velo | 8 -> 8 (+0.0%) | 9 -> 9 (+0.0%) | 85303 -> 86057 (+0.9%) | 725 -> 738 (+1.8%) | 225776 -> 232088 (+2.8%) |
| examples/text_scan.velo | 6 -> 5 (-16.7%) | 7 -> 6 (-14.3%) | 7415 -> 7550 (+1.8%) | 239 -> 237 (-0.8%) | 169160 -> 171192 (+1.2%) |
| examples/tls_echo.velo | 9 -> 10 (+11.1%) | 13 -> 12 (-7.7%) | 161605 -> 183048 (+13.3%) | 756 -> 783 (+3.6%) | 310816 -> 325864 (+4.8%) |
| examples/tls_no_session.velo | 7 -> 7 (+0.0%) | 7 -> 7 (+0.0%) | 26710 -> 28338 (+6.1%) | 345 -> 346 (+0.3%) | 188024 -> 198408 (+5.5%) |
| examples/toml_settings.velo | new | new | new | new | new |
| examples/traffic_light.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 6613 -> 6661 (+0.7%) | 185 -> 197 (+6.5%) | 156336 -> 166472 (+6.5%) |
| examples/tui_top.velo | 57 -> 106 (+86.0%) | 108 -> 130 (+20.4%) | 873341 -> 1132551 (+29.7%) | 2126 -> 2698 (+26.9%) | 480776 -> 553920 (+15.2%) |
| examples/tuples.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 8751 -> 8900 (+1.7%) | 218 -> 224 (+2.8%) | 169184 -> 171248 (+1.2%) |
| examples/types.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 4733 -> 4791 (+1.2%) | 222 -> 223 (+0.5%) | 160944 -> 171160 (+6.3%) |
| examples/valuetask_in_async.velo | 7 -> 7 (+0.0%) | 8 -> 6 (-25.0%) | 25883 -> 25954 (+0.3%) | 260 -> 261 (+0.4%) | 188152 -> 198288 (+5.4%) |
| examples/varargs.velo | 7 -> 6 (-14.3%) | 7 -> 6 (-14.3%) | 11675 -> 11816 (+1.2%) | 382 -> 409 (+7.1%) | 190800 -> 201592 (+5.7%) |
| examples/write_file.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 21215 -> 21452 (+1.1%) | 356 -> 354 (-0.6%) | 260056 -> 266560 (+2.5%) |
| examples/ws_echo.velo | 58 -> 135 (+132.8%) | 108 -> 178 (+64.8%) | 1417168 -> 1746714 (+23.3%) | 3844 -> 5081 (+32.2%) | 708312 -> 1004128 (+41.8%) |
| examples/xml_feed.velo | new | new | new | new | new |
| examples/zlib.velo | new | new | new | new | new |

## static

Status: ok, 45s.

Full output: [`static-20261219T062558Z.md`](static-20261219T062558Z.md)

| Field | Value |
|---|---|
| Opaque census | ran (exit 0; 0 = holds, 1 = baseline regressed or a round-trip issue, 77 = no corpus) |
| Corpus root | lane-offs |

How static and how native the language is, as numbers over time. Native declines by `--why-not-native` rule are the `declines` section (tools/decline_census.sh). A report, not a gate. Raw: `static-20261219T062558Z.tsv`.

#### Counters

| Metric | Value |
|---|---|
| vm.tag_read_sites | 11 |
| velo.passes | 1 |
| velo.pass_lines | 177 |
| velo.stdlib_lines | 50767 |
| velo.apps | 48 |
| velo.modules | 24 |
| gen.units | 2 |
| c.lang_lines | 313204 |

#### Rewind eligibility (`--why-not-rewind`, first escape reason per scope)

(programs_swept / programs_not_checking: programs run; a program that does not check, or a velo without the verb, counts as not checking.)

| Verdict | Scopes |
|---|---|
| await-outer-future | 1 |
| callee-cycle | 2 |
| dict-set-store | 3 |
| eligible | 755 |
| extern-arg | 59 |
| func-value-call | 9 |
| lazy-pull | 9 |
| mints-handle | 43 |
| outer-binding | 22 |
| outer-mutation | 104 |
| outer-receiver | 6 |
| parallel-loop | 6 |
| retaining-builtin | 6 |
| return | 334 |
| shared-arg | 1 |
| spawn-shares | 25 |
| unknown-callee | 75 |
| yield-in-scope | 10 |
| programs_swept | 247 |
| programs_not_checking | 0 |

#### Opaque census (AST nodes outside the curated `ast` surface)

| Kind | Now | Checked-in baseline | Change |
|---|---|---|---|
| AWAIT | 217 | 217 | +0 |
| CANCEL | 79 | 79 | +0 |
| COMPREHENSION | 40 | 40 | +0 |
| LAMBDA | 11 | 11 | +0 |
| MATCH | 46 | 46 | +0 |
| SELECT | 20 | 20 | +0 |
| SPAWN | 424 | 424 | +0 |
| TYPE | 1 | 1 | +0 |
| WITH | 3 | 3 | +0 |
| YIELD | 10 | 10 | +0 |

#### Delta vs 0.1.4

Baseline: `static-20261202T052514Z.tsv`. A report, not a gate.

| Key | value |
|---|---|
| vm.tag_read_sites | 11 -> 11 (+0.0%) |
| velo.passes | 1 -> 1 (+0.0%) |
| velo.pass_lines | 177 -> 177 (+0.0%) |
| velo.stdlib_lines | 31375 -> 50767 (+61.8%) |
| velo.apps | 45 -> 48 (+6.7%) |
| velo.modules | 26 -> 24 (-7.7%) |
| gen.units | 2 -> 2 (+0.0%) |
| c.lang_lines | 279255 -> 313204 (+12.2%) |
| rewind.await-outer-future | 1 -> 1 (+0.0%) |
| rewind.callee-cycle | 2 -> 2 (+0.0%) |
| rewind.dict-set-store | 3 -> 3 (+0.0%) |
| rewind.eligible | 649 -> 755 (+16.3%) |
| rewind.extern-arg | 60 -> 59 (-1.7%) |
| rewind.func-value-call | 7 -> 9 (+28.6%) |
| rewind.lazy-pull | 9 -> 9 (+0.0%) |
| rewind.mints-handle | 41 -> 43 (+4.9%) |
| rewind.outer-binding | 29 -> 22 (-24.1%) |
| rewind.outer-mutation | 107 -> 104 (-2.8%) |
| rewind.outer-receiver | 9 -> 6 (-33.3%) |
| rewind.parallel-loop | 6 -> 6 (+0.0%) |
| rewind.retaining-builtin | 6 -> 6 (+0.0%) |
| rewind.return | 284 -> 334 (+17.6%) |
| rewind.shared-arg | new |
| rewind.spawn-shares | 25 -> 25 (+0.0%) |
| rewind.unknown-callee | 55 -> 75 (+36.4%) |
| rewind.yield-in-scope | 10 -> 10 (+0.0%) |
| rewind.programs_swept | 240 -> 247 (+2.9%) |
| rewind.programs_not_checking | 0 -> 0 (0.0%) |
| opaque.AWAIT | 203 -> 217 (+6.9%) |
| opaque.CANCEL | 70 -> 79 (+12.9%) |
| opaque.COMPREHENSION | 35 -> 40 (+14.3%) |
| opaque.LAMBDA | 11 -> 11 (+0.0%) |
| opaque.MATCH | 102 -> 46 (-54.9%) |
| opaque.SELECT | 17 -> 20 (+17.6%) |
| opaque.SPAWN | 317 -> 424 (+33.8%) |
| opaque.TYPE | new |
| opaque.WITH | 3 -> 3 (+0.0%) |
| opaque.YIELD | 8 -> 10 (+25.0%) |
| rewind.budget | gone |

## binsize

Status: ok, 0s.

Full output: [`binsize-20261219T052459Z.md`](binsize-20261219T052459Z.md)

| Field | Value |
|---|---|
| binsize verdict | within the ceiling |

```
bin_size: examples/ack.velo (Release) 112274 <= 112800
```

## How to reproduce

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build build-rel -j8
tools/release_report.sh --build-dir build-rel --cpus 2,4
```
