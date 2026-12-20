<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.5 benchmark report

| Field | Value |
|---|---|
| Timestamp (UTC) | 2026-12-19T05:24:59Z |
| Timestamp (local) | 2026-12-19 07:24:59 +0200 |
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
| Bench CPUs | `taskset -c 2,4` (not: bench_multicore bench_ptrie_writers bench_ptrie_attempts bench_shared_coll) |


## bench_bulk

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

## bench_collections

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

## bench_csv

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

## bench_lang_eval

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

## bench_multicore (unpinned: sweeps its own thread count)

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

## bench_ptrie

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

## bench_ptrie_append_off -- not run (takes its sizes as arguments; its own gate runs it)

## bench_ptrie_append_on -- not run (takes its sizes as arguments; its own gate runs it)

## bench_ptrie_attempts (unpinned: sweeps its own thread count)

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

## bench_ptrie_census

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

## bench_ptrie_shapes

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

## bench_ptrie_writers (unpinned: sweeps its own thread count)

```
writers S=4 N=20000 M=20000 own build      9.695 Mops/s      8.3 ms
writers S=4 N=20000 M=20000 own replace   10.473 Mops/s      7.6 ms
writers S=4 N=20000 M=20000 own destroy  915.112 Mops/s      0.1 ms
writers peak RSS 16964 KB, after 16368 KB
```

## bench_regex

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

## bench_served_dict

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

## bench_shared_coll (unpinned: sweeps its own thread count)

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

## bench_sodium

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

## bench_task_park

```
park/wake cycles : 200000
total            : 0.0174 s
per cycle        : 86.8 ns
```

## Delta vs 0.1.4

### bench_bulk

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

### bench_collections

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 2 | 17.5 | 17.6 | +0.6% |
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 2 | 19.8 | 20.5 | +3.5% |
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 2 | 34.5 | 36.7 | +6.4% |
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 2 | 75.3 | 79.1 | +5.0% |
| region # chunk(s) of # B create+fill+destroy # ns/region | region # chunk(s) of # B create+fill+destroy # ns/region | 3 | 27.1 | 29.8 | +10.0% |
| region # chunk(s) of # B create+fill+destroy # ns/region | region # chunk(s) of # B create+fill+destroy # ns/region | 3 | 129.5 | 153.6 | +18.6% |

9 line(s) paired (3 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

### bench_csv

(no baseline raw output in 0.1.4)

### bench_lang_eval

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

### bench_multicore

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

### bench_ptrie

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

### bench_ptrie_attempts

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

### bench_ptrie_census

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

### bench_ptrie_shapes

(no baseline raw output in 0.1.4)

### bench_ptrie_writers

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| writers S=# N=# M=# own build # Mops/s # ms | writers S=# N=# M=# own build # Mops/s # ms | 4 | 10.539 | 9.695 | -8.0% |
| writers S=# N=# M=# own replace # Mops/s # ms | writers S=# N=# M=# own replace # Mops/s # ms | 4 | 11.295 | 10.473 | -7.3% |
| writers S=# N=# M=# own destroy # Mops/s # ms | writers S=# N=# M=# own destroy # Mops/s # ms | 4 | 1051.799 | 915.112 | -13.0% |
| writers peak RSS # KB, after # KB | writers peak RSS # KB, after # KB | 1 | 15984 | 16964 | +6.1% |

4 line(s) paired (0 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

### bench_regex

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

### bench_served_dict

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

### bench_shared_coll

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

### bench_sodium

(no baseline raw output in 0.1.4)

### bench_task_park

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| total : # s | total : # s | 1 | 0.0176 | 0.0174 | -1.1% |
| per cycle : # ns | per cycle : # ns | 1 | 88.2 | 86.8 | -1.6% |

3 line(s) paired (1 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

## How to reproduce

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build build-rel -j8
tools/bench_report.sh --build-dir build-rel --out docs/reports/0.1.5/bench --cpus 2,4
```

Every bench binary above was run under `tools/memcap.sh`'s cage (8 GiB / 600s by default -- VELO_BENCH_REPORT_MEM_KB / VELO_BENCH_REPORT_TIMEOUT_S override it), matching this repo's "cage anything that runs generated or known-broken code" rule (bench_lang_eval compiles AND runs ~23 embedded domain.velo programs, both interpreted and natively-compiled).
