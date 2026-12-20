<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.5 benchmark report

| Field | Value |
|---|---|
| Timestamp (UTC) | 2026-12-18T19:57:37Z |
| Timestamp (local) | 2026-12-18 21:57:37 +0200 |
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
| Load average (1/5/15m) | 1.18 1.31 2.14 |
| Bench CPUs | unpinned |


## bench_bulk

```
into M=10000 N=1000 single          144.8 ns/key
into M=10000 N=1000 auto            116.5 ns/key
into M=10000 N=1000 attempt         101.3 ns/key
into M=10000 N=1000 merge_walk      141.9 ns/key
into M=10000 N=1000 rebuild         354.2 ns/key
into M=10000 N=20000 single          153.5 ns/key
into M=10000 N=20000 auto            113.7 ns/key
into M=10000 N=20000 attempt          97.9 ns/key
into M=10000 N=20000 merge_walk      104.5 ns/key
into M=10000 N=20000 rebuild         111.3 ns/key
sets M=20000 overlap=50% union      single           1.84 ms
sets M=20000 overlap=50% union      auto             0.75 ms
sets M=20000 overlap=50% union      attempt          1.26 ms
sets M=20000 overlap=50% union      merge_walk       0.72 ms
sets M=20000 overlap=50% union      rebuild          1.06 ms
sets M=20000 overlap=50% intersect  single           1.95 ms
sets M=20000 overlap=50% intersect  auto             0.54 ms
sets M=20000 overlap=50% intersect  attempt          1.25 ms
sets M=20000 overlap=50% intersect  rebuild          0.48 ms
sets M=20000 overlap=50% difference single           1.69 ms
sets M=20000 overlap=50% difference auto             0.48 ms
sets M=20000 overlap=50% difference attempt          1.12 ms
sets M=20000 overlap=50% difference rebuild          0.48 ms
into M=10000 N=500 single          145.5 ns/key
into M=10000 N=500 auto            123.0 ns/key
```

## bench_collections

```
hashmap  n=1000     insert    18.4   hit     4.6   miss     3.7   iterate     0.6   ns/op
hashmap  n=10000    insert    19.7   hit     5.7   miss     5.2   iterate     0.7   ns/op
hashmap  n=100000   insert    34.6   hit     8.2   miss     6.7   iterate     6.2   ns/op
hashmap  n=1000000  insert    77.8   hit    18.9   miss    18.5   iterate    14.3   ns/op
spsc     single-thread        push+pop     0.9 ns/pair
spsc     cross-thread (2 OS)  push+pop    10.5 ns/item
mailbox  ring (capacity 1024 ) push+pop     1.0 ns/pair
region    1 chunk(s) of 512 B   create+fill+destroy    29.2 ns/region
region    8 chunk(s) of 512 B   create+fill+destroy   149.0 ns/region
bench_collections: all results verified
```

## bench_csv

```
# csv benchmark (report)

| Field | Value |
|---|---|
| Timestamp (UTC) | 2026-12-18T19:57:59Z |
| Timestamp (local) | 2026-12-18 21:57:59 +0200 |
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
| Load average (1/5/15m) | 1.12 1.28 2.10 |

Each row is one run's read of one file: wall time of the read
alone (process start excluded), MB/s over the file's bytes, and
the process's peak resident size.

| Contender | Shape | Mode | MB | Trial | s | MB/s | rows/s | Peak MB |
|---|---|---|---|---|---|---|---|---|
| velo-native | narrow | rows | 64.0 | 1 | 0.412 | 155.3 | 4636964 | 3.8 |
| velo-vm | narrow | rows | 8.0 | 1 | 0.669 | 12.0 | 366112 | 34.7 |
| py-reader | narrow | rows | 64.0 | 1 | 0.544 | 117.6 | 3511818 | 10.0 |
| py-reader | narrow | rows | 8.0 | 1 | 0.068 | 117.6 | 3601897 | 10.0 |
| velo-native | narrow | typed | 64.0 | 1 | 0.761 | 84.1 | 2510418 | 4.1 |
| velo-vm | narrow | typed | 8.0 | 1 | 0.897 | 8.9 | 273052 | 34.6 |
| py-typed | narrow | typed | 64.0 | 1 | 0.565 | 113.3 | 3381288 | 10.6 |
| py-typed | narrow | typed | 8.0 | 1 | 0.073 | 109.6 | 3355178 | 10.4 |
| py-dictreader | narrow | typed | 64.0 | 1 | 1.386 | 46.2 | 1378375 | 10.6 |
| py-dictreader | narrow | typed | 8.0 | 1 | 0.177 | 45.2 | 1383774 | 10.1 |
| py-pandas | narrow | typed | 64.0 | 1 | 0.432 | 148.1 | 4422287 | 309.3 |
| py-pandas | narrow | typed | 8.0 | 1 | 0.060 | 133.3 | 4082133 | 107.3 |
| velo-native | quoted | rows | 64.0 | 1 | 0.387 | 165.4 | 4145625 | 4.0 |
| velo-vm | quoted | rows | 8.0 | 1 | 0.575 | 13.9 | 355976 | 34.3 |
| py-reader | quoted | rows | 64.0 | 1 | 0.559 | 114.5 | 2870048 | 10.1 |
| py-reader | quoted | rows | 8.0 | 1 | 0.072 | 111.1 | 2842861 | 10.3 |
| velo-native | quoted | typed | 64.0 | 1 | 0.675 | 94.8 | 2376824 | 4.0 |
| velo-vm | quoted | typed | 8.0 | 1 | 0.754 | 10.6 | 271466 | 34.6 |
| py-typed | quoted | typed | 64.0 | 1 | 0.580 | 110.3 | 2766131 | 10.3 |
| py-typed | quoted | typed | 8.0 | 1 | 0.073 | 109.6 | 2803904 | 10.3 |
| py-dictreader | quoted | typed | 64.0 | 1 | 1.260 | 50.8 | 1273298 | 10.6 |
| py-dictreader | quoted | typed | 8.0 | 1 | 0.154 | 51.9 | 1329123 | 10.1 |
| py-pandas | quoted | typed | 64.0 | 1 | 0.434 | 147.5 | 3696673 | 297.3 |
| py-pandas | quoted | typed | 8.0 | 1 | 0.060 | 133.3 | 3411417 | 105.0 |
| velo-native | wide | rows | 64.0 | 1 | 0.251 | 255.0 | 453247 | 3.9 |
| velo-vm | wide | rows | 8.0 | 1 | 0.367 | 21.8 | 38749 | 34.5 |
| py-reader | wide | rows | 64.0 | 1 | 0.457 | 140.0 | 248939 | 10.3 |
| py-reader | wide | rows | 8.0 | 1 | 0.057 | 140.4 | 249491 | 10.3 |
```

## bench_lang_eval

```
domain.velo backend benchmark: bytecode VM vs native C
============================================================
bench method: 2 (docs/bench-method.md)
steady state: >= 200 ms per row and backend in 10 batches, 50 ms warm-up; median / min per run, cv = stddev/mean

---- engine phases (single core, 64 engine lives after 22896 warm-up) ----
  boot: scheduler create                 median     0.47 us  min     0.42 us
  boot: cluster boot + worker attach     median     0.09 us  min     0.08 us
  run: queue + run one trivial task      median     0.14 us  min     0.13 us
  shutdown: settle + cluster join        median     0.07 us  min     0.06 us
  shutdown: scheduler destroy            median     0.51 us  min     0.50 us
  boot + shutdown (no run)               median     1.14 us  min     1.07 us
  primitives (each on its own):
  wakeup pipe create + close             median     0.76 us  min     0.75 us
  thread spawn + join                    median    13.01 us  min    11.84 us
  map + first touch + unmap 256 KiB      median    24.11 us  min    23.72 us

---- process start (this harness = the VM's process; 10 spawns) ----
  start: exec to main                    median  1411.25 us  min  1305.29 us
  exit: main to the parent's waitpid     median   110.15 us  min    96.17 us

---- daemon mode (velo --serve; whole requests, 20 each, after 3 discarded) ----
  trivial: velo prog.velo (a process)              median    1941.3 us  min    1859.1 us
  trivial: velo --attach (a client process)        median    2052.1 us  min    1997.5 us
  trivial: veloattach (the small client)           median     710.3 us  min     697.3 us
  trivial: client half, cache warm                 median     494.4 us  min     480.6 us
  trivial: client half, uncached                   median     772.5 us  min     747.8 us
  stdlib imports: velo prog.velo (a process)       median  143085.8 us  min  140442.8 us
  stdlib imports: velo --attach (a client process) median    7969.5 us  min    7310.7 us
  stdlib imports: veloattach (the small client)    median    6766.7 us  min    6045.5 us
  stdlib imports: client half, cache warm          median    5725.3 us  min    5569.8 us
  stdlib imports: client half, uncached            median  141581.2 us  min  140006.6 us

1. straight-line arithmetic (2000 statements/run, no loop/call)
  bytecode VM : median      12.42 us/run  min      12.40 us/run  cv   0.1%  (K=2046 x 10)  161076539 stmts/s
                (first check 1956.4 us; best of 7: check 1650.0 us, bytecode compile 630.5 us)
  native C    : median       0.00 us/run  min       0.00 us/run  cv   0.2%  (K=10000000 x 10)  [K at its cap: the C compiler folded the work away]
                (process: start 329.0 us, exit 63.6 us; compile+link 245 ms, -O2, /usr/bin/cc)
  C speedup   :   n/a (work folded away)

2. compute  (nested loop L=100 => 10000 iters/run, sq() call each)
  bytecode VM : median     456.91 us/run  min     455.89 us/run  cv   0.1%  (K=51 x 10)  21886331 iters/s
                (first check 231.8 us; best of 7: check 168.2 us, bytecode compile 77.9 us)
  native C    : median       8.91 us/run  min       8.86 us/run  cv   0.5%  (K=2989 x 10)  1121789739 iters/s
                (process: start 249.3 us, exit 55.0 us; compile+link 195 ms, -O2, /usr/bin/cc)
  C speedup   :  51.26x vs VM (medians)

3. run rate (trivial task: return 1) -- per-run floor, one engine life per run
  VM floor    : median       2.73 us/run  min       2.71 us/run  cv   1.1%  (K=8463 x 10)
                (first check 84.2 us; best of 7: check 35.5 us, bytecode compile 33.7 us)
  native floor: median       2.17 us/run  min       2.16 us/run  cv   1.2%  (K=12740 x 10)
                (process: start 307.2 us, exit 53.6 us; compile+link 167 ms, -O2, /usr/bin/cc)
  C speedup   :   1.26x vs VM (medians)

4. spawn/join (8 children/run; cooperative, single core)
  bytecode VM : median       2.96 us/run  min       2.95 us/run  cv   0.2%  (K=9858 x 10)  2703067 completions/s
                (first check 121.8 us; best of 7: check 66.6 us, bytecode compile 36.8 us)
  native C    : median       1.77 us/run  min       1.76 us/run  cv   2.3%  (K=12985 x 10)  4514085 completions/s
                (process: start 357.2 us, exit 68.0 us; compile+link 266 ms, -O2, /usr/bin/cc)
  C speedup   :   1.67x vs VM (medians)

5. ackermann ack(3,5) (recursion + if)
  bytecode VM : median     948.85 us/run  min     946.73 us/run  cv   0.1%  (K=25 x 10)
                (first check 199.9 us; best of 7: check 75.3 us, bytecode compile 43.6 us)
  native C    : median      42.54 us/run  min      42.50 us/run  cv   0.4%  (K=582 x 10)
                (process: start 327.3 us, exit 60.9 us; compile+link 173 ms, -O2, /usr/bin/cc)
  C speedup   :  22.31x vs VM (medians)

6. bubblesort (mutable list, n=120)
  bytecode VM : median     497.55 us/run  min     497.06 us/run  cv   0.2%  (K=48 x 10)
                (first check 321.4 us; best of 7: check 67.0 us, bytecode compile 51.6 us)
  native C    : median       3.28 us/run  min       3.22 us/run  cv   3.2%  (K=6600 x 10)
                (process: start 287.3 us, exit 57.7 us; compile+link 202 ms, -O2, /usr/bin/cc)
  C speedup   : 151.74x vs VM (medians)

7. mandelbrot (float kernel, 48x32)
  bytecode VM : median    1417.88 us/run  min    1416.66 us/run  cv   0.1%  (K=17 x 10)
                (first check 166.1 us; best of 7: check 69.7 us, bytecode compile 53.1 us)
  native C    : median      37.91 us/run  min      37.65 us/run  cv   0.5%  (K=602 x 10)
                (process: start 362.6 us, exit 73.7 us; compile+link 172 ms, -O2, /usr/bin/cc)
  C speedup   :  37.41x vs VM (medians)

8. n-queens (recursion + list mutation, n=9)
  bytecode VM : median   12137.47 us/run  min   12105.77 us/run  cv   0.1%  (K=2 x 10)
                (first check 233.2 us; best of 7: check 61.8 us, bytecode compile 50.0 us)
  native C    : median     563.55 us/run  min     561.86 us/run  cv   0.3%  (K=48 x 10)
                (process: start 315.3 us, exit 58.8 us; compile+link 198 ms, -O2, /usr/bin/cc)
  C speedup   :  21.54x vs VM (medians)

9. binary trees (struct alloc, depth 13)
  bytecode VM : median    1023.95 us/run  min    1004.94 us/run  cv   1.0%  (K=22 x 10)
                (first check 197.2 us; best of 7: check 68.2 us, bytecode compile 43.5 us)
  native C    : median      27.66 us/run  min      27.57 us/run  cv   0.4%  (K=883 x 10)
                (process: start 339.5 us, exit 57.8 us; compile+link 182 ms, -O2, /usr/bin/cc)
  C speedup   :  37.02x vs VM (medians)

10. comprehensions (list/set/dict comp over range(300))
  bytecode VM : median      33.40 us/run  min      33.38 us/run  cv   0.1%  (K=765 x 10)
                (first check 135.5 us; best of 7: check 61.3 us, bytecode compile 44.5 us)
  native C    : median       3.73 us/run  min       3.71 us/run  cv   0.3%  (K=5459 x 10)
                (process: start 312.1 us, exit 65.7 us; compile+link 267 ms, -O2, /usr/bin/cc)
  C speedup   :   8.96x vs VM (medians)

11. list ops (append/index read+write/len, n=3000)
  bytecode VM : median     385.89 us/run  min     382.40 us/run  cv   0.9%  (K=57 x 10)
                (first check 244.9 us; best of 7: check 63.1 us, bytecode compile 48.1 us)
  native C    : median       3.28 us/run  min       3.27 us/run  cv   2.2%  (K=6189 x 10)
                (process: start 396.8 us, exit 75.2 us; compile+link 198 ms, -O2, /usr/bin/cc)
  C speedup   : 117.60x vs VM (medians)

12. dict ops (insert + lookup, n=400, hashed)
  bytecode VM : median      33.06 us/run  min      32.63 us/run  cv   0.8%  (K=727 x 10)
                (first check 235.8 us; best of 7: check 57.0 us, bytecode compile 42.9 us)
  native C    : median       3.48 us/run  min       3.46 us/run  cv   0.3%  (K=10392 x 10)
                (process: start 343.7 us, exit 65.1 us; compile+link 245 ms, -O2, /usr/bin/cc)
  C speedup   :   9.51x vs VM (medians)

13. set ops (add + in, n=400, hashed)
  bytecode VM : median      47.43 us/run  min      47.30 us/run  cv   0.3%  (K=536 x 10)
                (first check 167.1 us; best of 7: check 53.6 us, bytecode compile 44.3 us)
  native C    : median       3.66 us/run  min       3.63 us/run  cv   1.7%  (K=6638 x 10)
                (process: start 343.9 us, exit 59.7 us; compile+link 243 ms, -O2, /usr/bin/cc)
  C speedup   :  12.96x vs VM (medians)

14. pattern matching (sum dispatch + literal/or/guard, 2000x)
  bytecode VM : median     463.74 us/run  min     452.49 us/run  cv   2.8%  (K=48 x 10)
                (first check 220.4 us; best of 7: check 74.8 us, bytecode compile 57.4 us)
  native C    : median       6.28 us/run  min       6.27 us/run  cv   0.5%  (K=5638 x 10)
                (process: start 354.4 us, exit 68.6 us; compile+link 185 ms, -O2, /usr/bin/cc)
  C speedup   :  73.85x vs VM (medians)

15. channels (producer/consumer, 500 send/recv)
  bytecode VM : median      35.03 us/run  min      34.98 us/run  cv   0.1%  (K=686 x 10)  14272172 send/recv/s
                (first check 190.6 us; best of 7: check 71.2 us, bytecode compile 53.5 us)
  native C    : median       7.36 us/run  min       7.35 us/run  cv   0.1%  (K=3584 x 10)  67942431 send/recv/s
                (process: start 291.6 us, exit 59.7 us; compile+link 285 ms, -O2, /usr/bin/cc)
  C speedup   :   4.76x vs VM (medians)

16. strings (concat/str/len/startswith/upper, 500x)
  bytecode VM : median      94.71 us/run  min      93.34 us/run  cv   0.5%  (K=269 x 10)
                (first check 183.9 us; best of 7: check 64.5 us, bytecode compile 60.6 us)
  native C    : median      13.92 us/run  min      13.86 us/run  cv   0.3%  (K=1872 x 10)
                (process: start 363.8 us, exit 73.0 us; compile+link 209 ms, -O2, /usr/bin/cc)
  C speedup   :   6.80x vs VM (medians)

17. HTTP server throughput (50 sequential GET / requests)
  bytecode VM : median    1465.74 us/run  min    1460.65 us/run  cv   0.3%  (K=26 x 10)  34113 req/s
                (first check 16190.4 us; best of 7: check 14358.1 us, bytecode compile 16445.0 us)
  native C    : median     894.45 us/run  min     870.87 us/run  cv   2.2%  (K=32 x 10)  55900 req/s
                (process: start 360.3 us, exit 57.6 us; compile+link 3387 ms, -O2, /usr/bin/cc)
  C speedup   :   1.64x vs VM (medians)

18. HTTPS/TLS round trip (30 fresh handshakes + echo)
  bytecode VM : median   17894.50 us/run  min   17857.91 us/run  cv   0.5%  (K=1 x 10)  1676 handshake+roundtrip/s
                (first check 642.0 us; best of 7: check 354.7 us, bytecode compile 302.6 us)
  native C    : median   17454.59 us/run  min   17310.68 us/run  cv   2.6%  (K=1 x 10)  1719 handshake+roundtrip/s
                (process: start 557.8 us, exit 71.2 us; compile+link 526 ms, -O2, /usr/bin/cc)
  C speedup   :   1.03x vs VM (medians)

19. text classifier: train (logistic regression, 60 epochs)
  bytecode VM : median   19155.65 us/run  min   19085.67 us/run  cv   0.2%  (K=1 x 10)  3132 epoch/s
                (first check 83790.7 us; best of 7: check 19618.1 us, bytecode compile 30716.1 us)
  native C    : median   11279.11 us/run  min   11234.39 us/run  cv   2.4%  (K=2 x 10)  5320 epoch/s
                (process: start 945.7 us, exit 79.5 us; compile+link 1014 ms, -O2, /usr/bin/cc)
  C speedup   :   1.70x vs VM (medians)

20. text classifier: predict (single-message batches, 500x)
  bytecode VM : median   21607.91 us/run  min   21521.34 us/run  cv   0.2%  (K=1 x 10)  23140 prediction/s
                (first check 74975.4 us; best of 7: check 18058.0 us, bytecode compile 30285.6 us)
  native C    : median   12346.62 us/run  min   11911.31 us/run  cv   2.8%  (K=2 x 10)  40497 prediction/s
                (process: start 1472.9 us, exit 82.8 us; compile+link 1027 ms, -O2, /usr/bin/cc)
  C speedup   :   1.75x vs VM (medians)

21. JSON parse (fixed document, 400x)
  bytecode VM : median   13789.28 us/run  min   13580.07 us/run  cv   0.7%  (K=2 x 10)  29008 parse/s
                (first check 4134.5 us; best of 7: check 3122.6 us, bytecode compile 3411.0 us)
  native C    : median     966.68 us/run  min     962.73 us/run  cv   0.4%  (K=20 x 10)  413786 parse/s
                (process: start 345.8 us, exit 63.7 us; compile+link 768 ms, -O2, /usr/bin/cc)
  C speedup   :  14.26x vs VM (medians)

22. tensor matmul 64x64 F32 (pure-C kernel)
  bytecode VM : median     653.54 us/run  min     648.82 us/run  cv   0.8%  (K=35 x 10)
                (first check 199.9 us; best of 7: check 71.4 us, bytecode compile 50.8 us)
  native C    : median     413.32 us/run  min     412.60 us/run  cv   1.4%  (K=72 x 10)
                (process: start 258.2 us, exit 53.9 us; compile+link 278 ms, -O2, /usr/bin/cc)
  C speedup   :   1.58x vs VM (medians)

23. tensor matmul 64x64 F32 (CBLAS-accelerated kernel)
  bytecode VM : median     512.02 us/run  min     510.04 us/run  cv   0.2%  (K=43 x 10)
                (first check 198.6 us; best of 7: check 72.8 us, bytecode compile 54.3 us)
  native C    : median      15.09 us/run  min      15.08 us/run  cv   0.1%  (K=1169 x 10)
                (process: start 1012.8 us, exit 82.3 us; compile+link 282 ms, -O2, /usr/bin/cc)
  C speedup   :  33.93x vs VM (medians)

24. keyed: Set[K] hand-written __hash__/__eq__ (n=10k)
  bytecode VM : median    4858.30 us/run  min    4841.74 us/run  cv   0.2%  (K=5 x 10)
                (first check 224.1 us; best of 7: check 75.1 us, bytecode compile 54.5 us)
  native C    : median     212.07 us/run  min     209.29 us/run  cv   0.7%  (K=103 x 10)
                (process: start 321.0 us, exit 65.2 us; compile+link 267 ms, -O2, /usr/bin/cc)
  C speedup   :  22.91x vs VM (medians)

25. keyed: Set[K] @derive[eq, hash] (n=10k)
  bytecode VM : median    1873.61 us/run  min    1814.93 us/run  cv   1.8%  (K=12 x 10)
                (first check 421.1 us; best of 7: check 90.3 us, bytecode compile 63.1 us)
  native C    : median     275.79 us/run  min     275.33 us/run  cv   0.2%  (K=84 x 10)
                (process: start 300.8 us, exit 60.3 us; compile+link 268 ms, -O2, /usr/bin/cc)
  C speedup   :   6.79x vs VM (medians)

26. keyed: Set[int] baseline (n=10k)
  bytecode VM : median    1052.21 us/run  min    1051.33 us/run  cv   0.1%  (K=21 x 10)
                (first check 185.4 us; best of 7: check 56.2 us, bytecode compile 45.0 us)
  native C    : median     148.30 us/run  min     142.03 us/run  cv   3.0%  (K=136 x 10)
                (process: start 324.7 us, exit 67.4 us; compile+link 240 ms, -O2, /usr/bin/cc)
  C speedup   :   7.09x vs VM (medians)

27. keyed: Dict[K, int] hand-written dunders (n=10k)
  bytecode VM : median    4881.29 us/run  min    4875.62 us/run  cv   0.1%  (K=4 x 10)
                (first check 204.2 us; best of 7: check 85.0 us, bytecode compile 66.7 us)
  native C    : median     272.80 us/run  min     272.23 us/run  cv   0.1%  (K=86 x 10)
                (process: start 305.5 us, exit 58.9 us; compile+link 274 ms, -O2, /usr/bin/cc)
  C speedup   :  17.89x vs VM (medians)

28. keyed: control -- K(i) built, Set[int] keyed by k.x (n=10k)
  bytecode VM : median    1694.70 us/run  min    1685.74 us/run  cv   0.5%  (K=13 x 10)
                (first check 253.3 us; best of 7: check 84.4 us, bytecode compile 60.1 us)
  native C    : median     224.78 us/run  min     223.78 us/run  cv   0.2%  (K=110 x 10)
                (process: start 337.2 us, exit 61.7 us; compile+link 265 ms, -O2, /usr/bin/cc)
  C speedup   :   7.54x vs VM (medians)

29. parallel for (CPU-bound, 2000 slots x 300-step LCG; single scheduler)
  bytecode VM : median   13536.44 us/run  min   13447.97 us/run  cv   1.6%  (K=2 x 10)  147749 slots/s
                (first check 212.4 us; best of 7: check 84.3 us, bytecode compile 70.2 us)
  native C    : median    1524.87 us/run  min    1523.67 us/run  cv   0.7%  (K=24 x 10)  1311586 slots/s
                (process: start 294.5 us, exit 57.9 us; compile+link 305 ms, -O2, /usr/bin/cc)
  C speedup   :   8.88x vs VM (medians)

30. spawn fan-out/join in a Domain (500 CPU-bound children; single scheduler)
  bytecode VM : median    3741.28 us/run  min    3726.20 us/run  cv   0.7%  (K=6 x 10)  133644 children/s
                (first check 196.3 us; best of 7: check 70.8 us, bytecode compile 56.2 us)
  native C    : median     460.19 us/run  min     459.45 us/run  cv   1.4%  (K=58 x 10)  1086499 children/s
                (process: start 311.0 us, exit 53.1 us; compile+link 285 ms, -O2, /usr/bin/cc)
  C speedup   :   8.13x vs VM (medians)

31. keyed: Dict[int, int] baseline (n=10k)
  bytecode VM : median     854.74 us/run  min     852.62 us/run  cv   0.2%  (K=27 x 10)
                (first check 149.4 us; best of 7: check 55.0 us, bytecode compile 43.0 us)
  native C    : median     181.72 us/run  min     178.54 us/run  cv   1.6%  (K=113 x 10)
                (process: start 299.0 us, exit 58.2 us; compile+link 247 ms, -O2, /usr/bin/cc)
  C speedup   :   4.70x vs VM (medians)

32. hot int loop (2M iterations: (s + i*3) % 1000003)
  bytecode VM : median   42486.08 us/run  min   42351.05 us/run  cv   0.2%  (K=1 x 10)  47074246 iters/s
                (first check 148.2 us; best of 7: check 46.0 us, bytecode compile 39.3 us)
  native C    : median    4205.28 us/run  min    4202.53 us/run  cv   0.2%  (K=5 x 10)  475592882 iters/s
                (process: start 302.2 us, exit 52.6 us; compile+link 179 ms, -O2, /usr/bin/cc)
  C speedup   :  10.10x vs VM (medians)

33. hot float loop (2M iterations: recurrence + compare + accumulate)
  bytecode VM : median   52422.93 us/run  min   52384.57 us/run  cv   0.1%  (K=1 x 10)  38151248 iters/s
                (first check 153.3 us; best of 7: check 54.5 us, bytecode compile 41.6 us)
  native C    : median    2135.52 us/run  min    2105.92 us/run  cv   0.6%  (K=11 x 10)  936540625 iters/s
                (process: start 277.0 us, exit 51.6 us; compile+link 173 ms, -O2, /usr/bin/cc)
  C speedup   :  24.55x vs VM (medians)

---- size scaling: collections, ns per op (flat = O(1), ~10x per decade = linear) ----

S1. List[int]: append, index read, index write, iterate, slice
  n=1000     VM       28.0 ns/op   native        1.1 ns/op   (25.13x)
  n=10000    VM       27.8 ns/op   native        0.9 ns/op   (31.46x)
  n=100000   VM       29.1 ns/op   native        1.1 ns/op   (25.91x)
  n=1000000  VM       28.5 ns/op   native        0.7 ns/op   (39.07x)

S2. Set[int]: add, lookup (`in`)
  n=1000     VM       53.2 ns/op   native        6.7 ns/op   (7.91x)
  n=10000    VM       57.4 ns/op   native       13.5 ns/op   (4.26x)
  n=100000   VM       60.4 ns/op   native       20.7 ns/op   (2.91x)

S3. Dict[int, int]: set, get, `in`
  n=1000     VM       33.8 ns/op   native       10.3 ns/op   (3.26x)
  n=10000    VM       34.1 ns/op   native       10.2 ns/op   (3.33x)
  n=100000   VM       37.7 ns/op   native       17.2 ns/op   (2.19x)

S4. Dict[str, int]: set, get, `in` (key built by str(i))
  n=1000     VM       94.5 ns/op   native       26.1 ns/op   (3.62x)
  n=10000    VM       91.8 ns/op   native       30.5 ns/op   (3.02x)
  n=100000   VM       94.8 ns/op   native       41.2 ns/op   (2.30x)

S5. str: concat in a loop, split, join
  n=1000     VM       29.7 ns/op   native        5.8 ns/op   (5.09x)
  n=10000    VM       32.3 ns/op   native        5.4 ns/op   (6.00x)
  n=100000   VM       31.5 ns/op   native        7.1 ns/op   (4.43x)

34. JSON encode via to_json() + serialize (order, 400x)
  bytecode VM : median   21130.99 us/run  min   21080.26 us/run  cv   0.8%  (K=1 x 10)  18930 encode/s
                (first check 5327.4 us; best of 7: check 3990.8 us, bytecode compile 3979.9 us)
  native C    : median    3842.34 us/run  min    3816.95 us/run  cv   0.5%  (K=6 x 10)  104103 encode/s
                (process: start 341.6 us, exit 67.4 us; compile+link 1283 ms, -O2, /usr/bin/cc)
  C speedup   :   5.50x vs VM (medians)

35. JSON encode via json.encode, the writer path (order, 400x)
  bytecode VM : median    9256.87 us/run  min    9024.28 us/run  cv   1.5%  (K=4 x 10)  43211 encode/s
                (first check 5873.5 us; best of 7: check 4197.9 us, bytecode compile 4094.7 us)
  native C    : median    2275.74 us/run  min    2267.46 us/run  cv   0.2%  (K=10 x 10)  175767 encode/s
                (process: start 280.7 us, exit 54.3 us; compile+link 1079 ms, -O2, /usr/bin/cc)
  C speedup   :   4.07x vs VM (medians)

36. HTML build + render (10k-row table)
  bytecode VM : median  108212.90 us/run  min  107583.47 us/run  cv   2.0%  (K=1 x 10)  92410 rows/s
                (first check 5348.3 us; best of 7: check 4395.2 us, bytecode compile 4932.8 us)
  native C    : median   12405.79 us/run  min   12348.90 us/run  cv   0.3%  (K=2 x 10)  806076 rows/s
                (process: start 282.1 us, exit 48.4 us; compile+link 886 ms, -O2, /usr/bin/cc)
  C speedup   :   8.72x vs VM (medians)

37. HTML 2000 cards, builder chain
  bytecode VM : median   44622.30 us/run  min   44424.47 us/run  cv   0.2%  (K=1 x 10)  44821 cards/s
                (first check 5413.8 us; best of 7: check 4636.2 us, bytecode compile 4957.8 us)
  native C    : median    4168.33 us/run  min    4120.83 us/run  cv   0.5%  (K=5 x 10)  479809 cards/s
                (process: start 381.8 us, exit 62.5 us; compile+link 880 ms, -O2, /usr/bin/cc)
  C speedup   :  10.71x vs VM (medians)

38. HTML 2000 cards, @template
  bytecode VM : median   47427.15 us/run  min   47266.53 us/run  cv   0.2%  (K=1 x 10)  42170 cards/s
                (first check 30334.2 us; best of 7: check 9704.1 us, bytecode compile 17197.5 us)
  native C    : median    4407.84 us/run  min    4371.68 us/run  cv   0.8%  (K=8 x 10)  453737 cards/s
                (process: start 359.9 us, exit 72.2 us; compile+link 886 ms, -O2, /usr/bin/cc)
  C speedup   :  10.76x vs VM (medians)

39. hash fast: Dict[int, int] (row 31, n=10k)
  bytecode VM : median     841.64 us/run  min     837.13 us/run  cv   1.9%  (K=25 x 10)
                (first check 173.6 us; best of 7: check 68.9 us, bytecode compile 55.3 us)
  native C    : median     171.93 us/run  min     167.11 us/run  cv   2.5%  (K=121 x 10)
                (process: start 302.5 us, exit 57.4 us; compile+link 235 ms, -O2, /usr/bin/cc)
  C speedup   :   4.90x vs VM (medians)

39. hash fast: Dict[K, int] hand __hash__ (row 27, n=10k)
  bytecode VM : median    4617.79 us/run  min    4603.46 us/run  cv   0.4%  (K=5 x 10)
                (first check 190.2 us; best of 7: check 72.4 us, bytecode compile 56.6 us)
  native C    : median     177.18 us/run  min     175.31 us/run  cv   1.2%  (K=141 x 10)
                (process: start 397.9 us, exit 77.5 us; compile+link 280 ms, -O2, /usr/bin/cc)
  C speedup   :  26.06x vs VM (medians)

39. hash fast: Dict[str, int] (row S4, n=10k)
  bytecode VM : median    2546.99 us/run  min    2540.54 us/run  cv   0.4%  (K=9 x 10)
                (first check 171.6 us; best of 7: check 67.6 us, bytecode compile 58.2 us)
  native C    : median     702.58 us/run  min     697.30 us/run  cv   0.3%  (K=38 x 10)
                (process: start 324.7 us, exit 63.2 us; compile+link 301 ms, -O2, /usr/bin/cc)
  C speedup   :   3.63x vs VM (medians)

40. hash process: Dict[int, int] (row 31, n=10k)
  bytecode VM : median     851.78 us/run  min     849.80 us/run  cv   0.2%  (K=26 x 10)
                (first check 169.5 us; best of 7: check 54.6 us, bytecode compile 46.3 us)
  native C    : median     177.38 us/run  min     175.21 us/run  cv   2.8%  (K=119 x 10)
                (process: start 341.8 us, exit 63.1 us; compile+link 239 ms, -O2, /usr/bin/cc)
  C speedup   :   4.80x vs VM (medians)

40. hash process: Dict[K, int] hand __hash__ (row 27, n=10k)
  bytecode VM : median    4861.67 us/run  min    4846.81 us/run  cv   0.7%  (K=4 x 10)
                (first check 212.2 us; best of 7: check 71.4 us, bytecode compile 54.5 us)
  native C    : median     278.76 us/run  min     277.45 us/run  cv   1.5%  (K=82 x 10)
                (process: start 312.6 us, exit 62.6 us; compile+link 283 ms, -O2, /usr/bin/cc)
  C speedup   :  17.44x vs VM (medians)

40. hash process: Dict[str, int] (row S4, n=10k)
  bytecode VM : median    2734.98 us/run  min    2725.95 us/run  cv   0.2%  (K=8 x 10)
                (first check 227.3 us; best of 7: check 69.7 us, bytecode compile 65.6 us)
  native C    : median     833.43 us/run  min     831.42 us/run  cv   0.1%  (K=34 x 10)
                (process: start 266.0 us, exit 51.6 us; compile+link 307 ms, -O2, /usr/bin/cc)
  C speedup   :   3.28x vs VM (medians)

41. hash container: Dict[int, int] (row 31, n=10k)
  bytecode VM : median    1070.99 us/run  min    1066.47 us/run  cv   2.6%  (K=21 x 10)
                (first check 232.0 us; best of 7: check 65.4 us, bytecode compile 58.0 us)
  native C    : median     499.64 us/run  min     498.70 us/run  cv   0.2%  (K=48 x 10)
                (process: start 304.8 us, exit 62.3 us; compile+link 244 ms, -O2, /usr/bin/cc)
  C speedup   :   2.14x vs VM (medians)

41. hash container: Dict[K, int] hand __hash__ (row 27, n=10k)
  bytecode VM : median    5146.32 us/run  min    5141.11 us/run  cv   0.1%  (K=4 x 10)
                (first check 255.9 us; best of 7: check 71.4 us, bytecode compile 54.1 us)
  native C    : median     552.95 us/run  min     552.45 us/run  cv   0.1%  (K=43 x 10)
                (process: start 361.6 us, exit 75.5 us; compile+link 290 ms, -O2, /usr/bin/cc)
  C speedup   :   9.31x vs VM (medians)

41. hash container: Dict[str, int] (row S4, n=10k)
  bytecode VM : median    2980.52 us/run  min    2971.33 us/run  cv   0.4%  (K=7 x 10)
                (first check 209.3 us; best of 7: check 65.6 us, bytecode compile 60.3 us)
  native C    : median    1068.13 us/run  min    1066.91 us/run  cv   0.4%  (K=32 x 10)
                (process: start 251.2 us, exit 50.5 us; compile+link 297 ms, -O2, /usr/bin/cc)
  C speedup   :   2.79x vs VM (medians)

42. TOML parse (10 KB settings file, 20x)
  bytecode VM : median  117815.88 us/run  min  116802.52 us/run  cv   1.2%  (K=1 x 10)  170 parse/s
                (first check 34680.2 us; best of 7: check 34207.0 us, bytecode compile 17018.7 us)
  native C    : median    5747.65 us/run  min    5730.31 us/run  cv   0.2%  (K=4 x 10)  3480 parse/s
                (process: start 404.6 us, exit 69.7 us; compile+link 1975 ms, -O2, /usr/bin/cc)
  C speedup   :  20.50x vs VM (medians)

43. SVG build + render (10k rects)
  bytecode VM : median  272136.22 us/run  min  269838.21 us/run  cv   0.4%  (K=1 x 10)  36746 rects/s
                (first check 37776.2 us; best of 7: check 37032.5 us, bytecode compile 45512.6 us)
  native C    : median   23403.82 us/run  min   23324.62 us/run  cv   0.3%  (K=1 x 10)  427281 rects/s
                (process: start 430.3 us, exit 72.1 us; compile+link 2764 ms, -O2, /usr/bin/cc)
  C speedup   :  11.63x vs VM (medians)

44. zlib round trip (1 MB, levels 6 and 1, streamed inflate)
  bytecode VM : median   18224.39 us/run  min   18184.13 us/run  cv   0.2%  (K=2 x 10)
                (first check 1029.3 us; best of 7: check 784.6 us, bytecode compile 614.9 us)
  native C    : median   13105.02 us/run  min   13049.40 us/run  cv   0.6%  (K=2 x 10)
                (process: start 308.9 us, exit 60.9 us; compile+link 442 ms, -O2, /usr/bin/cc)
  C speedup   :   1.39x vs VM (medians)

45. XML parse + walk, then reader events (510 KB)
  bytecode VM : median  282736.88 us/run  min  281579.40 us/run  cv   1.1%  (K=1 x 10)
                (first check 20447.3 us; best of 7: check 18586.1 us, bytecode compile 20564.1 us)
  native C    : median   51826.23 us/run  min   51298.89 us/run  cv   0.5%  (K=1 x 10)
                (process: start 375.9 us, exit 81.8 us; compile+link 2036 ms, -O2, /usr/bin/cc)
  C speedup   :   5.46x vs VM (medians)

46. auto-parallel comprehension (square wave, 2000 x 100 harmonics; single scheduler)
  bytecode VM : median   22965.60 us/run  min   22944.59 us/run  cv   0.1%  (K=1 x 10)  87087 elements/s
                (first check 577.5 us; best of 7: check 156.4 us, bytecode compile 112.8 us)
  native C    : median    1451.96 us/run  min    1451.39 us/run  cv   0.4%  (K=26 x 10)  1377450 elements/s
                (process: start 335.9 us, exit 63.1 us; compile+link 226 ms, -O2, /usr/bin/cc)
  C speedup   :  15.82x vs VM (medians)

47. markdown to_html (60 KB document)
  bytecode VM : median   80580.99 us/run  min   80312.04 us/run  cv   0.3%  (K=1 x 10)
                (first check 60966.6 us; best of 7: check 60966.6 us, bytecode compile 44444.2 us)
  native C    : median    6759.71 us/run  min    6718.57 us/run  cv   0.7%  (K=4 x 10)
                (process: start 418.8 us, exit 78.1 us; compile+link 3764 ms, -O2, /usr/bin/cc)
  C speedup   :  11.92x vs VM (medians)

---- floor-amortized (per-kernel compute, engine floor divided out) ----

A1. integer hash (100-step LCG x repeat)  (3000 kernels per run)
  bytecode VM : median      2.257 us/kernel  min      2.254 us/kernel  cv   0.1%  (K=3 x 10)
                (first check 184.0 us; best of 7: check 57.0 us, bytecode compile 42.8 us)
  native C    : median      0.245 us/kernel  min      0.245 us/kernel  cv   0.1%  (K=30 x 10)
                (process: start 238.7 us, exit 49.0 us; compile+link 176 ms, -O2, /usr/bin/cc)
  C speedup   :   9.21x vs VM (medians)

A2. recursion (fibonacci x repeat)  (1000 kernels per run)
  bytecode VM : median    110.346 us/kernel  min    109.837 us/kernel  cv   0.4%  (K=1 x 10)
                (first check 221.8 us; best of 7: check 57.4 us, bytecode compile 43.6 us)
  native C    : median      2.709 us/kernel  min      2.681 us/kernel  cv   0.6%  (K=8 x 10)
                (process: start 258.3 us, exit 48.6 us; compile+link 184 ms, -O2, /usr/bin/cc)
  C speedup   :  40.74x vs VM (medians)

A3. float kernel (mandelbrot escape x repeat)  (3000 kernels per run)
  bytecode VM : median      3.647 us/kernel  min      3.642 us/kernel  cv   0.2%  (K=2 x 10)
                (first check 160.6 us; best of 7: check 66.7 us, bytecode compile 49.4 us)
  native C    : median      0.119 us/kernel  min      0.119 us/kernel  cv   0.1%  (K=80 x 10)
                (process: start 264.7 us, exit 51.0 us; compile+link 171 ms, -O2, /usr/bin/cc)
  C speedup   :  30.64x vs VM (medians)

A4. list build+sum (50-element x repeat)  (2000 kernels per run)
  bytecode VM : median      4.323 us/kernel  min      4.309 us/kernel  cv   0.2%  (K=4 x 10)
                (first check 293.6 us; best of 7: check 61.4 us, bytecode compile 51.8 us)
  native C    : median      0.056 us/kernel  min      0.055 us/kernel  cv   0.4%  (K=212 x 10)
                (process: start 279.5 us, exit 56.0 us; compile+link 198 ms, -O2, /usr/bin/cc)
  C speedup   :  77.63x vs VM (medians)

note: a steady figure is one call of the program's bench_main inside a running engine; the engine's boot and shutdown are the phases above, row 3 is one whole engine life per run.
      first check is one sample of a fresh AST; the rest are the best of 7, later checks re-reading it. Loading is untimed.
```

## bench_multicore

```
bench_multicore: 32 logical CPUs, sweep up to 16 schedulers, scale 100%, cpu affinity off
---- paired: every scheduler shares the cluster sync pair ----
yield       n=1  32768 tasks x 20          0.7320 s     0.895 Mops/s  speedup  1.00x
yield       n=2  32768 tasks x 20          0.3685 s     1.778 Mops/s  speedup  1.99x
yield       n=4  32768 tasks x 20          0.1857 s     3.529 Mops/s  speedup  3.94x
yield       n=8  32768 tasks x 20          0.0955 s     6.865 Mops/s  speedup  7.67x
yield       n=16 32768 tasks x 20          0.0494 s    13.273 Mops/s  speedup 14.82x
spawn       n=1  1048575 nodes             0.3941 s     2.661 Mops/s  speedup  1.00x
spawn       n=2  1048575 nodes             0.2397 s     4.375 Mops/s  speedup  1.64x
spawn       n=4  1048575 nodes             0.1411 s     7.433 Mops/s  speedup  2.79x
spawn       n=8  1048575 nodes             0.1149 s     9.125 Mops/s  speedup  3.43x
spawn       n=16 1048575 nodes             0.0790 s    13.280 Mops/s  speedup  4.99x
pingpong    n=1  1 pair x 50000 rt         0.0091 s    10.980 Mops/s  speedup  1.00x  rt latency     182 ns (local mailbox, no bus)
pingpong    n=2  1 pair x 50000 rt         0.1451 s     0.689 Mops/s  speedup  0.06x  rt latency    2902 ns (via bus)
pingpong    n=4  2 pairs x 50000 rt        0.4647 s     0.430 Mops/s  speedup  0.04x  rt latency    9293 ns (via bus)
pingpong    n=8  4 pairs x 50000 rt        0.3033 s     1.319 Mops/s  speedup  0.12x  rt latency    6067 ns (via bus)
pingpong    n=16 8 pairs x 50000 rt        0.3291 s     2.431 Mops/s  speedup  0.22x  rt latency    6582 ns (via bus)
imbalance   n=1  200000 tasks, steal on    0.4205 s     0.476 Mops/s  speedup  1.00x
imbalance   n=2  200000 tasks, steal on    0.2129 s     0.939 Mops/s  speedup  1.98x  steal off 0.4236 s (on/off 1.99x)
imbalance   n=4  200000 tasks, steal on    0.1113 s     1.797 Mops/s  speedup  3.78x  steal off 0.4191 s (on/off 3.77x)
imbalance   n=8  200000 tasks, steal on    0.0689 s     2.901 Mops/s  speedup  6.10x  steal off 0.4187 s (on/off 6.07x)
imbalance   n=16 200000 tasks, steal on    0.0691 s     2.895 Mops/s  speedup  6.09x  steal off 0.4177 s (on/off 6.05x)
---- unpaired (/u): no sync pair, the velo driver's ordinary cores; an idle core parks passive in a termination group ----
yield/u     n=1  32768 tasks x 20          0.7308 s     0.897 Mops/s  speedup  1.00x  vs paired  1.00x  idled-out 0/1
yield/u     n=2  32768 tasks x 20          0.3656 s     1.793 Mops/s  speedup  2.00x  vs paired  1.01x  idled-out 0/2
yield/u     n=4  32768 tasks x 20          0.1848 s     3.547 Mops/s  speedup  3.96x  vs paired  1.01x  idled-out 0/4
yield/u     n=8  32768 tasks x 20          0.0937 s     6.994 Mops/s  speedup  7.80x  vs paired  1.02x  idled-out 0/8
yield/u     n=16 32768 tasks x 20          0.0489 s    13.414 Mops/s  speedup 14.96x  vs paired  1.01x  idled-out 0/16
spawn/u     n=1  1048575 nodes             0.3879 s     2.703 Mops/s  speedup  1.00x  vs paired  1.02x  idled-out 0/1
spawn/u     n=2  1048575 nodes             0.2314 s     4.531 Mops/s  speedup  1.68x  vs paired  1.04x  idled-out 0/2
spawn/u     n=4  1048575 nodes             0.1309 s     8.010 Mops/s  speedup  2.96x  vs paired  1.08x  idled-out 0/4
spawn/u     n=8  1048575 nodes             0.1115 s     9.404 Mops/s  speedup  3.48x  vs paired  1.03x  idled-out 0/8
spawn/u     n=16 1048575 nodes             0.0752 s    13.936 Mops/s  speedup  5.15x  vs paired  1.05x  idled-out 0/16
pingpong/u  n=1  1 pair x 50000 rt         0.0088 s    11.420 Mops/s  speedup  1.00x  vs paired  1.04x  rt latency     175 ns (local mailbox, no bus)
pingpong/u  n=2  1 pair x 50000 rt         0.0974 s     1.027 Mops/s  speedup  0.09x  vs paired  1.49x  rt latency    1948 ns (via bus)
pingpong/u  n=4  2 pairs x 50000 rt        0.0483 s     4.143 Mops/s  speedup  0.36x  vs paired  9.63x  rt latency     965 ns (via bus)
pingpong/u  n=8  4 pairs x 50000 rt        0.1189 s     3.365 Mops/s  speedup  0.29x  vs paired  2.55x  rt latency    2378 ns (via bus)
pingpong/u  n=16 8 pairs x 50000 rt        0.2136 s     3.745 Mops/s  speedup  0.33x  vs paired  1.54x  rt latency    4273 ns (via bus)
imbalance/u n=1  200000 tasks, steal on    0.4197 s     0.477 Mops/s  speedup  1.00x  vs paired  1.00x
imbalance/u n=2  200000 tasks, steal on    0.2149 s     0.931 Mops/s  speedup  1.95x  vs paired  0.99x  steal off 0.4186 s (on/off 1.95x) idled-out 0/2
imbalance/u n=4  200000 tasks, steal on    0.1117 s     1.791 Mops/s  speedup  3.76x  vs paired  1.00x  steal off 0.4215 s (on/off 3.77x) idled-out 0/4
imbalance/u n=8  200000 tasks, steal on    0.0690 s     2.898 Mops/s  speedup  6.08x  vs paired  1.00x  steal off 0.4219 s (on/off 6.11x) idled-out 0/8
imbalance/u n=16 200000 tasks, steal on    0.0540 s     3.702 Mops/s  speedup  7.77x  vs paired  1.28x  steal off 0.4192 s (on/off 7.76x) idled-out 0/16
bench_multicore: all results verified
```

## bench_ptrie

```
ptrie benchmark (WIDTH=6)  N=500000 keys  M=1000000 churn ops  (bare thread)
------------------------------------------------------------
insert  :   190.9 ns/op        5.24 M/s   (with GC)   ~30 live bytes/key
find hit :    36.6 ns/find     27.31 M/s
find miss:    21.4 ns/find     46.82 M/s
walk    :     4.5 ns/entry   222.58 M/s
replace :   194.2 ns/op        5.15 M/s   (with GC; reclaim is 41.7 ns/op of that)
reclaim : 10683.6 ns/call    over 3907 calls, steady pending ~1328 nodes
insert  :   334.5 ns/op        2.99 M/s   (compute only, no GC)
------------------------------------------------------------
allocation traffic (malloc+free of 48-byte node blocks):
  2 pairs/op :     4.8 ns/op
  4 pairs/op :     9.2 ns/op
  6 pairs/op :    13.7 ns/op
  8 pairs/op :    18.1 ns/op
  (a build/replace path-copies ~4 nodes for N=500000; compare to replace ns/op above)
------------------------------------------------------------
interpretation (is Phase 4 warranted?):
  - reclamation is 21% of write cost (freeing scattered nodes);
    an arena with bulk reset is where Phase 4 would help writes.
  - live overhead ~30 bytes/key -> memory is NOT a concern,
    so compaction for footprint is not justified.
  - reads allocate nothing; their cost is cache misses per level,
    addressed by a wider WIDTH (fewer levels), not the allocator.
```

## bench_ptrie_append_off -- not run (takes its sizes as arguments; its own gate runs it)

## bench_ptrie_append_on -- not run (takes its sizes as arguments; its own gate runs it)

## bench_ptrie_attempts

```
bench_ptrie_attempts: scale 100%, up to 8 writers
bench_ptrie_attempts: load1 1.18 at start
one attempt = `body` reads + one increment of a shared counter; a re-run takes the commit gate
  body   W   commits    holds hold-mean-ns  hold-max-ns   reruns/c   limbo-pk  commits/s
     1   1     20000        0            0            0      0.000         64   10250806
     1   2     40000    31969          353         3520      0.799        244    1879915
     1   4     80000    78050          420       146130      0.976        212    1808325
     1   8    160000   156884          470        19720      0.981        192    1512453
    64   1      4000        0            0            0      0.000         64     898819
    64   2      8000     7587         1250         5850      0.948        128     659235
    64   4     16000    15970         1524         9570      0.998        124     599708
    64   8     32000    31901         1572        12680      0.997        128     561658
 10000   1       100        0            0            0      0.000         64       9349
 10000   2       200      191       104532       228680      0.955        124       8064
 10000   4       400      398       106986       231830      0.995        128       9277
 10000   8       800      799       105237       313341      0.999        126       9459
bench_ptrie_attempts: load1 1.73 at end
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

== str keys, unseeded FNV (N=1000): 1 tries, 1000 keys, 291 nodes, 25.3 node B/key, 4.43 children/node
   sparse (1-2 children) 69.1%   dense (missing <= 2) 0.3%   leaf nodes 0.0%
   children  1:0.0% 2:69.1% 3-4:25.1% 5-8:0.0% 9-16:0.3% 17-32:0.0% 33-64:5.5%
   prefix len 0:99.0% 1:1.0%
   no prefix 99.0%, all-zero prefix 0.0% of nodes
   full 1, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 1 dense + 201 list nodes, saves 6.4%
   (a) L1 expanded child: 21 parents fold 266 children, saves 24.6% (largest parent 1344 B)
   (a) L2 inline pair: 21 parents fold 198 children, saves 24.4% (largest parent 1032 B)
   inline: 1000 keys (100.0%) in 290 nodes
   node bytes: headers 18.4% (4.66 B/key), datamap 9.2% (2.32), inline entries 63.3% (16.00), child pointers 9.2% (2.32),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 27.74 B/key (+9.7%: a header-free region saves 8.8% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 24.19 B/key (-4.4% vs node B/key); with a 12-byte header too 24.08 B/key (-4.8% vs node B/key, 0 of 291 nodes wide)
   (d) 4-byte child words: 290 words, saves 4.6%
   (e) variable-width child offsets: 22 nodes, saves 4.8% (no width tag counted)
      width 3B:31.8% 4B:68.2%
   (f) inline key suffix: 1000 entries in 290 nodes, saves 6.4% (no width tag counted)
      key bytes 6B:94.5% 7B:5.5%
   (f) padded: suffixes padded to a word: saves 1.6%
   (f) dynamic: per-node suffix width, padded: saves 1.6%
      width 5B:0.3% 6B:94.1% 7B:5.5%
   (kb) buckets of 2..2 keys: 198 buckets hold 396 keys (39.6%), net saves 12.5% of node + bucket bytes (3.17 B/key; lost 0.0%)
      tag bytes 6B:2.5% 7B:97.5%
   (kb) buckets of 2..4 keys: 269 buckets hold 629 keys (62.9%), net saves 17.6% of node + bucket bytes (4.46 B/key; lost 0.0%)
      tag bytes 7B:100.0%
   (kb) buckets of 2..8 keys: 269 buckets hold 629 keys (62.9%), net saves 17.6% of node + bucket bytes (4.46 B/key; lost 0.0%)
      tag bytes 7B:100.0%
   (kb) buckets of 2..16 keys: 269 buckets hold 629 keys (62.9%), net saves 17.6% of node + bucket bytes (4.46 B/key; lost 0.0%)
      tag bytes 7B:100.0%

== str keys, unseeded FNV (N=1000000): 1 tries, 1000000 keys, 168204 nodes, 21.4 node B/key, 6.95 children/node
   sparse (1-2 children) 55.9%   dense (missing <= 2) 0.6%   leaf nodes 0.0%
   children  1:0.0% 2:55.9% 3-4:4.6% 5-8:2.1% 9-16:29.7% 17-32:7.2% 33-64:0.6%
   prefix len 0:99.2% 1:0.8% 2:0.0%
   no prefix 99.2%, all-zero prefix 0.0% of nodes
   full 1041, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 1041 dense + 93992 list nodes, saves 3.6%
   (a) L1 expanded child: 51745 parents fold 99855 children, saves 9.3% (largest parent 664 B)
   (a) L2 inline pair: 50311 parents fold 93660 children, saves 12.1% (largest parent 560 B)
   inline: 1000000 keys (100.0%) in 167163 nodes
   node bytes: headers 12.6% (2.69 B/key), datamap 6.3% (1.34), inline entries 74.9% (16.00), child pointers 6.3% (1.35),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 22.98 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.83 B/key (-2.6% vs node B/key); with a 12-byte header too 20.57 B/key (-3.7% vs node B/key, 0 of 168204 nodes wide)
   (d) 4-byte child words: 168203 words, saves 3.1%
   (e) variable-width child offsets: 53138 nodes, saves 3.3% (no width tag counted)
      width 1B:0.0% 2B:0.1% 3B:31.7% 4B:68.2%
   (f) inline key suffix: 1000000 entries in 167163 nodes, saves 10.4% (no width tag counted)
      key bytes 3B:0.0% 4B:1.0% 5B:59.7% 6B:39.2%
   (f) padded: suffixes padded to a word: saves 6.8%
   (f) dynamic: per-node suffix width, padded: saves 6.8%
      width 3B:0.0% 4B:1.3% 5B:59.5% 6B:39.2%
   (kb) buckets of 2..2 keys: 93660 buckets hold 187320 keys (18.7%), net saves 7.0% of node + bucket bytes (1.50 B/key; lost 0.0%)
      tag bytes 5B:6.7% 6B:93.3%
   (kb) buckets of 2..4 keys: 101275 buckets hold 211049 keys (21.1%), net saves 7.7% of node + bucket bytes (1.64 B/key; lost 0.0%)
      tag bytes 5B:5.9% 6B:94.1%
   (kb) buckets of 2..8 keys: 102707 buckets hold 225175 keys (22.5%), net saves 8.0% of node + bucket bytes (1.71 B/key; lost 0.0%)
      tag bytes 5B:5.8% 6B:94.2%
   (kb) buckets of 2..16 keys: 97302 buckets hold 658152 keys (65.8%), net saves 18.7% of node + bucket bytes (4.00 B/key; lost 0.0%)
      tag bytes 5B:3.3% 6B:96.7%

== str keys, shared Dict path (N=1000000): 1 tries, 1000000 keys, 168673 nodes, 21.4 node B/key, 6.93 children/node
   sparse (1-2 children) 56.0%   dense (missing <= 2) 0.6%   leaf nodes 0.0%
   children  1:0.0% 2:56.0% 3-4:4.5% 5-8:2.1% 9-16:29.5% 17-32:7.2% 33-64:0.6%
   prefix len 0:99.1% 1:0.9% 2:0.0%
   no prefix 99.1%, all-zero prefix 0.0% of nodes
   full 1041, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 1041 dense + 94501 list nodes, saves 3.6%
   (a) L1 expanded child: 52065 parents fold 100224 children, saves 9.3% (largest parent 680 B)
   (a) L2 inline pair: 50590 parents fold 94154 children, saves 12.2% (largest parent 592 B)
   inline: 1000000 keys (100.0%) in 167632 nodes
   node bytes: headers 12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 23.00 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.84 B/key (-2.6% vs node B/key); with a 12-byte header too 20.59 B/key (-3.7% vs node B/key, 0 of 168673 nodes wide)
   (d) 4-byte child words: 168672 words, saves 3.2%
   (e) variable-width child offsets: 53451 nodes, saves 3.3% (no width tag counted)
      width 1B:0.0% 2B:0.1% 3B:33.2% 4B:66.7%
   (f) inline key suffix: 1000000 entries in 167632 nodes, saves 10.4% (no width tag counted)
      key bytes 3B:0.0% 4B:1.1% 5B:59.8% 6B:39.1%
   (f) padded: suffixes padded to a word: saves 6.8%
   (f) dynamic: per-node suffix width, padded: saves 6.8%
      width 3B:0.0% 4B:1.3% 5B:59.5% 6B:39.1%
   (kb) buckets of 2..2 keys: 94154 buckets hold 188308 keys (18.8%), net saves 7.0% of node + bucket bytes (1.51 B/key; lost 0.0%)
      tag bytes 4B:0.0% 5B:6.8% 6B:93.2%
   (kb) buckets of 2..4 keys: 101723 buckets hold 211943 keys (21.2%), net saves 7.7% of node + bucket bytes (1.65 B/key; lost 0.0%)
      tag bytes 5B:6.0% 6B:94.0%
   (kb) buckets of 2..8 keys: 103075 buckets hold 225875 keys (22.6%), net saves 8.0% of node + bucket bytes (1.72 B/key; lost 0.0%)
      tag bytes 5B:5.9% 6B:94.1%
   (kb) buckets of 2..16 keys: 97015 buckets hold 659054 keys (65.9%), net saves 18.8% of node + bucket bytes (4.03 B/key; lost 0.0%)
      tag bytes 5B:3.3% 6B:96.7%

== json dom (N=1000000): 250001 tries, 1094128 keys, 438494 nodes, 24.5 node B/key, 2.93 children/node
   sparse (1-2 children) 61.7%   dense (missing <= 2) 0.2%   leaf nodes 14.5%
   children  1:2.4% 2:59.4% 3-4:19.1% 5-8:19.0% 9-16:0.0% 17-32:0.0% 33-64:0.2%
   prefix len 0:85.7% 8:0.0% 10:14.3%
   no prefix 85.7%, all-zero prefix 0.0% of nodes
   full 991, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 991 dense + 250000 list nodes, saves 7.5%
   (a) L1 expanded child: 125000 parents fold 187500 children, saves 13.1% (largest parent 160 B)
   (a) L2 inline pair: 125000 parents fold 187500 children, saves 18.7% (largest parent 144 B)
   inline: 812500 keys (74.3%) in 375000 nodes
   node bytes: headers 26.2% (6.41 B/key), datamap 11.2% (2.74), inline entries 48.5% (11.88), child pointers 5.6% (1.38),
      deepest entries 8.4% (2.06), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 28.37 B/key (+15.9%: a header-free region saves 13.7% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 24.01 B/key (-1.9% vs node B/key); with a 12-byte header too 24.01 B/key (-1.9% vs node B/key, 62501 of 438494 nodes wide)
   (d) 4-byte child words: 188493 words, saves 2.8%
   (e) variable-width child offsets: 125017 nodes, saves 3.1% (no width tag counted)
      width 1B:0.0% 2B:0.2% 3B:50.0% 4B:49.8%
   (f) inline key suffix: 812500 entries in 375000 nodes, saves 1.4% (no width tag counted)
      key bytes 7B:50.0% 8B:50.0%
   (f) padded: suffixes padded to a word: saves 0.0%
   (f) dynamic: per-node suffix width, padded: saves 0.0%
      width 7B:50.0% 8B:50.0%
   (kb) buckets of 2..2 keys: 260287 buckets hold 520574 keys (47.6%), net saves 14.6% of node + bucket bytes (3.58 B/key; lost 0.3%)
      tag bytes 8B:100.0%
   (kb) buckets of 2..4 keys: 281333 buckets hold 719230 keys (65.7%), net saves 20.5% of node + bucket bytes (5.02 B/key; lost 1.9%)
      tag bytes 8B:100.0%
   (kb) buckets of 2..8 keys: 239673 buckets hold 1021301 keys (93.3%), net saves 28.9% of node + bucket bytes (7.08 B/key; lost 4.7%)
      tag bytes 8B:100.0%
   (kb) buckets of 2..16 keys: 239673 buckets hold 1021301 keys (93.3%), net saves 28.9% of node + bucket bytes (7.08 B/key; lost 4.7%)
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
      width 3B:1.0% 4B:99.0%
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
      width 2B:0.1% 3B:34.0% 4B:65.9%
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
      width 1B:0.1% 2B:0.4% 3B:5.7% 4B:93.9%
   (f) inline key suffix: n/a for 593744 keyed nodes (the stored word is the key; its path, the hash, is not stored)
   (kb) buckets of 2..2 keys: 500000 buckets hold 1000000 keys (100.0%), net saves 26.0% of node + bucket bytes (12.01 B/key; lost 0.0%)
      tag bytes 3B:0.0% 4B:0.2% 5B:11.0% 6B:88.8%
   (kb) buckets of 2..4 keys: 472713 buckets hold 1000000 keys (100.0%), net saves 28.8% of node + bucket bytes (13.31 B/key; lost 0.0%)
      tag bytes 5B:0.7% 6B:99.3%
   (kb) buckets of 2..8 keys: 452932 buckets hold 1000000 keys (100.0%), net saves 30.1% of node + bucket bytes (13.91 B/key; lost 0.0%)
      tag bytes 5B:0.0% 6B:100.0%
   (kb) buckets of 2..16 keys: 271245 buckets hold 1000000 keys (100.0%), net saves 39.8% of node + bucket bytes (18.40 B/key; lost 0.0%)
      tag bytes 6B:100.0%

== keyed str, shared Dict (N=1000): 1 tries, 1000 keys, 278 nodes, 24.9 node B/key, 4.59 children/node
   sparse (1-2 children) 68.7%   dense (missing <= 2) 0.4%   leaf nodes 0.0%
   children  1:0.0% 2:68.7% 3-4:23.7% 5-8:1.4% 9-16:0.4% 17-32:0.4% 33-64:5.4%
   prefix len 0:98.6% 1:1.4%
   no prefix 98.6%, all-zero prefix 0.0% of nodes
   full 1, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 1 dense + 191 list nodes, saves 6.2%
   (a) L1 expanded child: 19 parents fold 250 children, saves 23.5% (largest parent 1392 B)
   (a) L2 inline pair: 19 parents fold 190 children, saves 23.8% (largest parent 1032 B)
   inline: 1000 keys (100.0%) in 277 nodes
   node bytes: headers 17.9% (4.45 B/key), datamap 8.9% (2.22), inline entries 64.3% (16.00), child pointers 8.9% (2.22),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 27.20 B/key (+9.3%: a header-free region saves 8.5% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 23.82 B/key (-4.3% vs node B/key); with a 12-byte header too 23.73 B/key (-4.6% vs node B/key, 0 of 278 nodes wide)
   (d) 4-byte child words: 277 words, saves 4.5%
   (e) variable-width child offsets: 20 nodes, saves 4.5% (no width tag counted)
      width 3B:10.0% 4B:90.0%
   (f) inline key suffix: n/a for 278 keyed nodes (the stored word is the key; its path, the hash, is not stored)
   (kb) buckets of 2..2 keys: 190 buckets hold 380 keys (38.0%), net saves 6.1% of node + bucket bytes (1.52 B/key; lost 0.0%)
      tag bytes 1B:98.9% 2B:1.1%
   (kb) buckets of 2..4 keys: 254 buckets hold 584 keys (58.4%), net saves 8.4% of node + bucket bytes (2.10 B/key; lost 0.0%)
      tag bytes 1B:99.2% 2B:0.8%
   (kb) buckets of 2..8 keys: 258 buckets hold 609 keys (60.9%), net saves 8.6% of node + bucket bytes (2.15 B/key; lost 0.0%)
      tag bytes 1B:98.8% 2B:1.2%
   (kb) buckets of 2..16 keys: 258 buckets hold 609 keys (60.9%), net saves 8.6% of node + bucket bytes (2.15 B/key; lost 0.0%)
      tag bytes 1B:98.8% 2B:1.2%

== keyed str, shared Dict (N=1000000): 1 tries, 1000000 keys, 168673 nodes, 21.4 node B/key, 6.93 children/node
   sparse (1-2 children) 56.0%   dense (missing <= 2) 0.6%   leaf nodes 0.0%
   children  1:0.0% 2:56.0% 3-4:4.5% 5-8:2.1% 9-16:29.5% 17-32:7.2% 33-64:0.6%
   prefix len 0:99.1% 1:0.9% 2:0.0%
   no prefix 99.1%, all-zero prefix 0.0% of nodes
   full 1041, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 1041 dense + 94501 list nodes, saves 3.6%
   (a) L1 expanded child: 52065 parents fold 100224 children, saves 9.3% (largest parent 680 B)
   (a) L2 inline pair: 50590 parents fold 94154 children, saves 12.2% (largest parent 592 B)
   inline: 1000000 keys (100.0%) in 167632 nodes
   node bytes: headers 12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 23.00 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.84 B/key (-2.6% vs node B/key); with a 12-byte header too 20.59 B/key (-3.7% vs node B/key, 0 of 168673 nodes wide)
   (d) 4-byte child words: 168672 words, saves 3.2%
   (e) variable-width child offsets: 53451 nodes, saves 3.2% (no width tag counted)
      width 1B:0.0% 2B:0.1% 3B:25.4% 4B:74.5%
   (f) inline key suffix: n/a for 168673 keyed nodes (the stored word is the key; its path, the hash, is not stored)
   (kb) buckets of 2..2 keys: 94154 buckets hold 188308 keys (18.8%), net saves 3.5% of node + bucket bytes (0.75 B/key; lost 0.0%)
      tag bytes 1B:99.6% 2B:0.4% 3B:0.0%
   (kb) buckets of 2..4 keys: 101723 buckets hold 211943 keys (21.2%), net saves 3.9% of node + bucket bytes (0.83 B/key; lost 0.0%)
      tag bytes 1B:99.6% 2B:0.4% 3B:0.0%
   (kb) buckets of 2..8 keys: 103075 buckets hold 225875 keys (22.6%), net saves 4.0% of node + bucket bytes (0.86 B/key; lost 0.0%)
      tag bytes 1B:99.4% 2B:0.6% 3B:0.0%
   (kb) buckets of 2..16 keys: 97015 buckets hold 659054 keys (65.9%), net saves 8.4% of node + bucket bytes (1.80 B/key; lost 0.0%)
      tag bytes 1B:88.0% 2B:12.0% 3B:0.1%

== keyed points, shared Dict (N=1000000): 1 tries, 1000000 keys, 168994 nodes, 21.4 node B/key, 6.92 children/node
   sparse (1-2 children) 56.1%   dense (missing <= 2) 0.6%   leaf nodes 0.0%
   children  1:0.0% 2:56.1% 3-4:4.6% 5-8:2.1% 9-16:29.5% 17-32:7.1% 33-64:0.6%
   prefix len 0:99.1% 1:0.8% 2:0.0%
   no prefix 99.1%, all-zero prefix 0.0% of nodes
   full 1041, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 1041 dense + 94761 list nodes, saves 3.6%
   (a) L1 expanded child: 52068 parents fold 100632 children, saves 9.3% (largest parent 648 B)
   (a) L2 inline pair: 50637 parents fold 94427 children, saves 12.2% (largest parent 592 B)
   inline: 1000000 keys (100.0%) in 167953 nodes
   node bytes: headers 12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 23.02 B/key (+7.6%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.85 B/key (-2.6% vs node B/key); with a 12-byte header too 20.60 B/key (-3.8% vs node B/key, 0 of 168994 nodes wide)
   (d) 4-byte child words: 168993 words, saves 3.2%
   (e) variable-width child offsets: 53484 nodes, saves 3.3% (no width tag counted)
      width 1B:0.0% 2B:0.1% 3B:26.6% 4B:73.3%
   (f) inline key suffix: n/a for 168994 keyed nodes (the stored word is the key; its path, the hash, is not stored)
   (kb) buckets of 2..2 keys: 94427 buckets hold 188854 keys (18.9%), net saves 3.5% of node + bucket bytes (0.76 B/key; lost 0.0%)
      tag bytes 1B:99.6% 2B:0.4% 3B:0.0%
   (kb) buckets of 2..4 keys: 102070 buckets hold 212653 keys (21.3%), net saves 3.9% of node + bucket bytes (0.83 B/key; lost 0.0%)
      tag bytes 1B:99.5% 2B:0.5% 3B:0.0%
   (kb) buckets of 2..8 keys: 103441 buckets hold 226477 keys (22.6%), net saves 4.0% of node + bucket bytes (0.86 B/key; lost 0.0%)
      tag bytes 1B:99.4% 2B:0.6% 3B:0.0%
   (kb) buckets of 2..16 keys: 97615 buckets hold 658424 keys (65.8%), net saves 8.4% of node + bucket bytes (1.80 B/key; lost 0.0%)
      tag bytes 1B:88.3% 2B:11.7% 3B:0.1% 4B:0.0%
```

## bench_ptrie_shapes

```
bench_ptrie_shapes (ptrie WIDTH=6)  seed 5220  queries 1000  min clock 50 ms  query budget 300 ms
bytes: the structure's own requested bytes per key, key text excluded (B+text adds the str a key word points at); hash+sort's includes its sorted index (4 B/key)

== words  n=1000  avg len 9.7  max len 22  avg shared prefix with the previous key 2.7  (keys built in 1 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     112.1    115.0     31.3     30.3     41.6     5.49      4.1    17.96     25.1     35.7     87.9
radix             47.8     36.3     28.3     29.0      4.1     0.06      4.1     1.16     49.3     49.3        -
sorted-array      33.4      7.1     66.2     73.4      0.7     0.11      4.1     0.30     16.4     27.1     35.8
btree             21.0     22.4     65.1     67.1      0.7     0.12      4.1     0.34     25.0     35.7        -
hash+sort         12.6     12.6     21.5     25.1      0.7     0.13      4.1     0.36     53.2     63.9     20.8

== urls  n=1000  avg len 53.2  max len 103  avg shared prefix with the previous key 28.0  (keys built in 1 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     127.1    128.0     45.5     41.6     40.3    12.19    134.4    18.88     25.3     79.6     99.1
radix             65.1     56.4     47.0     44.0      4.2     0.61    134.4     1.09     67.1     67.1        -
sorted-array      35.9      6.8     68.8     67.9      0.7     0.40    134.4     0.33     16.4     70.7     35.1
btree             23.2     23.3     65.4     63.1      0.7     0.39    134.4     0.38     26.1     80.4        -
hash+sort         20.8     20.9     35.0     35.5      0.7     0.46    134.4     0.39     53.2    107.4     22.1

== symbols  n=1000  avg len 41.6  max len 78  avg shared prefix with the previous key 21.4  (keys built in 1 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     123.7    124.1     43.5     40.3     41.5    10.58    117.4    18.80     25.7     68.4     98.0
radix             55.3     46.1     40.1     39.5      4.0     0.54    117.4     1.15     61.4     61.4        -
sorted-array      34.8      7.0     67.3     72.1      0.7     0.35    117.4     0.32     16.4     59.1     36.2
btree             22.5     23.4     65.1     65.3      0.7     0.35    117.4     0.37     26.7     69.3        -
hash+sort         18.9     18.8     33.5     34.6      0.7     0.40    117.4     0.38     53.2     95.8     22.2

== ipv4  n=1000  avg len 12.8  max len 14  avg shared prefix with the previous key 9.0  (keys built in 1 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     112.5    112.8     29.2     28.1     41.5     5.69      1.8    18.22     25.3     39.1     88.8
radix             60.5     39.1     34.4     33.5      4.5     0.06      1.8     1.13     47.0     47.0        -
sorted-array      35.2      7.6     67.9     71.8      0.7     0.11      1.8     0.32     16.4     30.3     37.6
btree             22.3     23.6     64.4     65.4      0.7     0.11      1.8     0.36     26.7     40.5        -
hash+sort         14.4     14.5     19.5     23.3      0.7     0.13      1.8     0.38     53.2     67.0     22.0

== u64  n=1000  avg len 8.0  max len 8  avg shared prefix with the previous key 0.0  (keys built in 0 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-plain       95.6     90.1     13.7     14.2      3.2        -        -     2.17     25.3     25.3     44.0
radix             33.3     26.3      9.8      8.0      5.2        -        -     0.96     42.1     42.1        -
sorted-array      25.4      5.0     39.1     33.3      0.7        -        -     0.12     16.4     16.4     36.5
btree             13.3     14.4     39.6     34.6      0.7        -        -     0.13     26.1     26.1        -
hash+sort          4.9      5.0      6.8     12.4      0.7        -        -     0.14     53.2     53.2     15.4

== words  n=100000  avg len 10.8  max len 26  avg shared prefix with the previous key 4.7  (keys built in 56 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     193.7    190.6     53.9     48.2    170.0  1120.07    358.5  1642.26     26.1     37.9    138.4
radix             99.5     71.2     78.6     77.5     18.1     5.87    345.7     2.23     47.2     47.2        -
sorted-array         -      8.7    177.7    180.4      0.7     1.38    345.7     0.54     21.0     32.8    161.7
btree            180.5     59.1    181.8    188.0      0.8     1.50    345.7     0.64     25.5     37.3        -
hash+sort         42.7     44.9     35.3     37.1      0.7     1.98    345.7     0.77     66.9     78.7    166.2

== urls  n=100000  avg len 54.8  max len 123  avg shared prefix with the previous key 30.0  (keys built in 88 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     229.1    228.7     84.7     81.9    191.0  1428.99   1547.8  1710.45     26.1     81.9    184.2
radix            172.2    105.4    133.9    133.5     20.4    20.01   1226.7     2.65     67.5     67.5        -
sorted-array         -     10.6    204.8    215.7      0.7     4.87   1226.7     0.69     21.0     76.8    173.8
btree            200.8     64.3    212.8    230.6      0.8     5.58   1226.7     0.82     25.6     81.4        -
hash+sort         74.5     77.6     64.7     71.3      0.7     7.35   1226.7     1.07     66.9    122.7    185.8

== symbols  n=100000  avg len 41.9  max len 105  avg shared prefix with the previous key 22.3  (keys built in 83 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     222.2    219.6     74.9     71.1    182.1  1343.54   1098.6  1718.54     26.1     69.0    200.0
radix            133.1     93.4    110.0    115.5     20.0    12.37    860.7     2.61     61.2     61.2        -
sorted-array         -      9.9    198.4    204.0      0.7     3.22    860.7     0.65     21.0     63.9    167.8
btree            193.8     61.9    204.7    212.1      0.8     3.58    860.7     0.74     25.6     68.6        -
hash+sort         65.7     70.8     56.5     61.8      0.7     4.89    860.7     0.98     66.9    109.9    179.0

== ipv4  n=100000  avg len 13.3  max len 15  avg shared prefix with the previous key 10.6  (keys built in 48 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     193.9    197.0     52.7     47.0    169.1  1107.59      4.6  1679.34     26.1     40.3    137.4
radix            117.6     69.9     99.1     93.2     13.6     0.16      4.8     1.81     48.5     48.5        -
sorted-array         -      9.1    180.0    183.2      0.7     0.23      4.8     0.54     21.0     35.2    161.6
btree            182.8     57.9    184.8    189.1      0.8     0.25      4.8     0.66     25.5     39.8        -
hash+sort         42.0     41.9     33.9     35.6      0.7     0.30      4.8     0.79     66.9     81.2    167.2

== u64  n=100000  avg len 8.0  max len 8  avg shared prefix with the previous key 0.0  (keys built in 16 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-plain      160.1    140.8     25.5     23.3      6.8        -        -   354.09     26.1     26.1    106.5
radix             39.4     26.8     26.5     22.6     10.0        -        -     1.34     43.7     43.7        -
sorted-array         -      4.6     77.9     76.2      0.7        -        -     0.16     21.0     21.0     86.5
btree             82.9     21.9     79.4     77.9      0.8        -        -     0.20     25.4     25.4        -
hash+sort         22.8     24.1      8.6     12.5      0.7        -        -     0.29     66.9     66.9     91.2

== words  n=1000000  avg len 11.1  max len 27  avg shared prefix with the previous key 6.0  (keys built in 804 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     321.3    321.9    166.1    144.6    274.4 37396.50   2442.1 43184.66     21.4     33.5    265.9
radix            269.7    143.4    347.1    304.2     54.6   137.92   3202.6     6.01     47.7     47.7        -
sorted-array         -     28.8    413.0    416.8      0.7    31.05   3202.6     1.64     16.8     28.9    273.6
btree            389.2    115.7    457.5    460.6      1.2    36.11   3202.6     1.88     25.5     37.6        -
hash+sort        130.2    132.6    136.8    155.1      2.7    57.38   3202.6     3.02     54.3     66.5    291.2

== urls  n=1000000  avg len 53.9  max len 125  avg shared prefix with the previous key 29.2  (keys built in 1105 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     386.1    367.5    227.1    200.3    344.7 39435.47    349.5 45088.58     21.4     76.3    317.2
radix            341.5    193.3    431.6    360.0     75.0   120.57   2622.7     8.79     67.3     67.3        -
sorted-array         -     34.4    511.8    511.9      0.7    15.62   2622.7     2.07     16.8     71.7    308.0
btree            480.1    156.7    571.9    569.7      1.3    18.18   2622.7     2.32     25.5     80.4        -
hash+sort        155.2    159.3    173.1    178.9      2.7    25.79   2622.7     3.40     54.3    109.3    325.4

== symbols  n=1000000  avg len 41.6  max len 108  avg shared prefix with the previous key 22.0  (keys built in 1041 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     365.8    371.5    208.2    183.2    322.0 39019.86    406.9 45342.04     21.4     64.0    295.3
radix            302.3    181.9    393.2    329.5     73.0    53.70   1841.5     8.02     61.0     61.0        -
sorted-array         -     35.5    496.1    502.0      0.7    10.51   1841.5     2.00     16.8     59.3    309.7
btree            469.9    152.9    556.3    564.7      1.3    12.10   1841.5     2.25     25.4     68.0        -
hash+sort        155.9    154.5    171.7    178.0      2.8    18.33   1841.5     3.81     54.3     96.9    319.7

== ipv4  n=1000000  avg len 13.2  max len 15  avg shared prefix with the previous key 10.6  (keys built in 686 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     329.2    333.5    169.9    149.5    283.4 37401.05      3.2 43341.11     21.4     35.6    263.9
radix            292.0    142.0    391.9    312.4     49.0     0.63      5.4     5.61     48.0     48.0        -
sorted-array         -     28.8    438.2    440.4      0.7     0.65      5.4     1.85     16.8     31.0    281.4
btree            421.9    131.8    510.1    494.5      1.3     0.80      5.4     1.92     25.5     39.7        -
hash+sort        124.2    123.4    141.0    153.8      2.8     1.21      5.4     3.24     54.3     68.5    294.7

== u64  n=1000000  avg len 8.0  max len 8  avg shared prefix with the previous key 0.0  (keys built in 242 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-plain      195.4    165.9     62.6     35.7      6.5        -        -  2623.10     21.4     21.4    124.8
radix             65.4     23.8    103.7     36.6     26.6        -        -     2.85     39.0     39.0        -
sorted-array         -      4.3    132.9    114.0      0.7        -        -     0.33     16.8     16.8    110.6
btree            112.1     26.0    140.1    127.9      1.2        -        -     0.33     25.4     25.4        -
hash+sort         32.9     34.7     26.6     39.2      2.7        -        -     1.03     54.3     54.3    124.7

all answers match the oracle
```

## bench_ptrie_writers

```
writers S=4 N=20000 M=20000 own build      9.993 Mops/s      8.0 ms
writers S=4 N=20000 M=20000 own replace   11.108 Mops/s      7.2 ms
writers S=4 N=20000 M=20000 own destroy  753.005 Mops/s      0.1 ms
writers peak RSS 15988 KB, after 16032 KB
```

## bench_regex

```
bench_regex: 1000000-byte subjects, best of 5
row                                       ns/byte    matched
literal-run, group 0 only                   10.93    1000000
alternation*, group 0 only                   9.80    1000000
class+digits, group 0 only                  11.85     999999
non-quantified groups                       27.78    1000000
quantified group (ab)+                      13.15    1000000
quantified group (\d+)(,\d+)*               19.36    1000000
nested quantified ((a|b)c)*                 17.35    1000000
scanner (3 rules)                           13.57    1000000
```

## bench_served_dict

```
tasks per client scheduler: 1
inbox: lanes
served_dict round1 shared S=1 read=95% uniform ops/s 14753592 p50 40 p99 160 p99.9 320 ns scheduler ops/s min 14753592 max 14753592
served_dict round2 shared S=1 read=95% uniform ops/s 15116053 p50 40 p99 160 p99.9 192 ns scheduler ops/s min 15116053 max 15116053
served_dict round3 shared S=1 read=95% uniform ops/s 15083565 p50 40 p99 160 p99.9 208 ns scheduler ops/s min 15083565 max 15083565
served_dict summary shared S=1 read=95% uniform ops/s median 15083565 min 14753592 max 15116053 p99.9 median 208 ns rounds 3
served_dict round1 served S=1 read=95% uniform ops/s 2609924 p50 320 p99 384 p99.9 640 ns scheduler ops/s min 2609924 max 2609924
served_dict round2 served S=1 read=95% uniform ops/s 2609100 p50 320 p99 416 p99.9 640 ns scheduler ops/s min 2609100 max 2609100
served_dict round3 served S=1 read=95% uniform ops/s 2573177 p50 320 p99 352 p99.9 640 ns scheduler ops/s min 2573177 max 2573177
served_dict summary served S=1 read=95% uniform ops/s median 2609100 min 2573177 max 2609924 p99.9 median 640 ns rounds 3
served_dict round1 shared S=1 read=5% uniform ops/s 5058780 p50 160 p99 208 p99.9 2816 ns scheduler ops/s min 5058780 max 5058780
served_dict round2 shared S=1 read=5% uniform ops/s 5016045 p50 160 p99 208 p99.9 2816 ns scheduler ops/s min 5016045 max 5016045
served_dict round3 shared S=1 read=5% uniform ops/s 4958195 p50 160 p99 208 p99.9 4096 ns scheduler ops/s min 4958195 max 4958195
served_dict summary shared S=1 read=5% uniform ops/s median 5016045 min 4958195 max 5058780 p99.9 median 2816 ns rounds 3
served_dict round1 served S=1 read=5% uniform ops/s 2458841 p50 352 p99 384 p99.9 704 ns scheduler ops/s min 2458841 max 2458841
served_dict round2 served S=1 read=5% uniform ops/s 2467123 p50 352 p99 416 p99.9 704 ns scheduler ops/s min 2467123 max 2467123
served_dict round3 served S=1 read=5% uniform ops/s 2438054 p50 352 p99 384 p99.9 1664 ns scheduler ops/s min 2438054 max 2438054
served_dict summary served S=1 read=5% uniform ops/s median 2458841 min 2438054 max 2467123 p99.9 median 704 ns rounds 3
served_dict round1 shared S=2 read=95% uniform ops/s 23180537 p50 48 p99 224 p99.9 320 ns scheduler ops/s min 11563390 max 11617147
served_dict round2 shared S=2 read=95% uniform ops/s 22981178 p50 48 p99 224 p99.9 320 ns scheduler ops/s min 11396258 max 11584920
served_dict round3 shared S=2 read=95% uniform ops/s 23053643 p50 48 p99 240 p99.9 352 ns scheduler ops/s min 11499559 max 11554084
served_dict summary shared S=2 read=95% uniform ops/s median 23053643 min 22981178 max 23180537 p99.9 median 320 ns rounds 3
served_dict round1 served S=2 read=95% uniform ops/s 4467505 p50 384 p99 512 p99.9 2048 ns scheduler ops/s min 2176956 max 2290549
served_dict round2 served S=2 read=95% uniform ops/s 4468178 p50 384 p99 576 p99.9 1408 ns scheduler ops/s min 2134476 max 2333702
served_dict round3 served S=2 read=95% uniform ops/s 4385618 p50 384 p99 512 p99.9 1152 ns scheduler ops/s min 2165360 max 2220258
served_dict summary served S=2 read=95% uniform ops/s median 4467505 min 4385618 max 4468178 p99.9 median 1408 ns rounds 3
served_dict round1 shared S=2 read=5% uniform ops/s 5530578 p50 320 p99 512 p99.9 18432 ns scheduler ops/s min 2736747 max 2793832
served_dict round2 shared S=2 read=5% uniform ops/s 5520792 p50 320 p99 512 p99.9 18432 ns scheduler ops/s min 2741581 max 2779211
served_dict round3 shared S=2 read=5% uniform ops/s 5545929 p50 320 p99 512 p99.9 18432 ns scheduler ops/s min 2741350 max 2804579
served_dict summary shared S=2 read=5% uniform ops/s median 5530578 min 5520792 max 5545929 p99.9 median 18432 ns rounds 3
served_dict round1 served S=2 read=5% uniform ops/s 4197846 p50 416 p99 512 p99.9 768 ns scheduler ops/s min 2066639 max 2131207
served_dict round2 served S=2 read=5% uniform ops/s 4227889 p50 416 p99 512 p99.9 832 ns scheduler ops/s min 2106887 max 2121003
served_dict round3 served S=2 read=5% uniform ops/s 4091557 p50 416 p99 704 p99.9 1536 ns scheduler ops/s min 2029662 max 2061895
served_dict summary served S=2 read=5% uniform ops/s median 4197846 min 4091557 max 4227889 p99.9 median 832 ns rounds 3
served_dict round1 shared S=4 read=95% uniform ops/s 38538445 p50 64 p99 320 p99.9 448 ns scheduler ops/s min 9570743 max 9718446
served_dict round2 shared S=4 read=95% uniform ops/s 38121056 p50 64 p99 320 p99.9 512 ns scheduler ops/s min 9417119 max 9610899
served_dict round3 shared S=4 read=95% uniform ops/s 36560387 p50 64 p99 384 p99.9 768 ns scheduler ops/s min 8654303 max 9401008
served_dict summary shared S=4 read=95% uniform ops/s median 38121056 min 36560387 max 38538445 p99.9 median 512 ns rounds 3
served_dict round1 served S=4 read=95% uniform ops/s 6824580 p50 512 p99 832 p99.9 11264 ns scheduler ops/s min 1603703 max 1795203
served_dict round2 served S=4 read=95% uniform ops/s 7096956 p50 512 p99 768 p99.9 1664 ns scheduler ops/s min 1723036 max 1869055
served_dict round3 served S=4 read=95% uniform ops/s 6974193 p50 512 p99 832 p99.9 1536 ns scheduler ops/s min 1684724 max 1807956
served_dict summary served S=4 read=95% uniform ops/s median 6974193 min 6824580 max 7096956 p99.9 median 1664 ns rounds 3
served_dict round1 shared S=4 read=5% uniform ops/s 7239377 p50 480 p99 896 p99.9 20480 ns scheduler ops/s min 1779894 max 1838771
served_dict round2 shared S=4 read=5% uniform ops/s 7247898 p50 480 p99 896 p99.9 20480 ns scheduler ops/s min 1791880 max 1828485
served_dict round3 shared S=4 read=5% uniform ops/s 6949365 p50 480 p99 1408 p99.9 20480 ns scheduler ops/s min 1722046 max 1763004
served_dict summary shared S=4 read=5% uniform ops/s median 7239377 min 6949365 max 7247898 p99.9 median 20480 ns rounds 3
served_dict round1 served S=4 read=5% uniform ops/s 7095123 p50 512 p99 768 p99.9 1408 ns scheduler ops/s min 1739579 max 1822181
served_dict round2 served S=4 read=5% uniform ops/s 6686477 p50 512 p99 1280 p99.9 2304 ns scheduler ops/s min 1600362 max 1729347
served_dict round3 served S=4 read=5% uniform ops/s 7059289 p50 512 p99 768 p99.9 1536 ns scheduler ops/s min 1665584 max 1855675
served_dict summary served S=4 read=5% uniform ops/s median 7059289 min 6686477 max 7095123 p99.9 median 1536 ns rounds 3
```

## bench_shared_coll

```
# Shared collections through the language (bench/shared_coll)

| Field | Value |
|---|---|
| Timestamp (UTC) | 2026-12-18T20:04:31Z |
| Timestamp (local) | 2026-12-18 22:04:31 +0200 |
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
| Load average (1/5/15m) | 6.55 3.42 2.63 |


Profile `report`, build `build-rel`. 1-minute load at run start: min 1.97, max 7.25; at the end 6.55. A row measured above load 1 is not an idle-box number.

## Speed (Mops/s, best of the trials ± spread)

W = S client tasks, one per scheduler. `served` is the served Dict (every op one message to its owner task, gitea #1189), `sv/sh` it over the shared Dict; `ratio` is the shared Dict over the best control (owner or batching owner) at the same S; `active` counts the schedulers whose slice time reached a tenth of the busiest one's in the shared Dict run (VELO_SCHEDSTATS). The floor rows are one task: a local `Dict` and a `shared Dict`.

### native, rand keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 53.55 | | | | | | |
| 99 | shared Dict floor | 42.45 | | | | | | |
| 99 | 1 | 42.67 | 3.03 | 0.07x | 2.74 | 25.51 | 1.7x | 1/1 |
| 99 | 8 | 136.26 | 4.36 | 0.03x | 1.90 | 25.64 | 5.3x | 8/8 |
| 99 | 32 | 152.54 | 1.89 | 0.01x | 1.33 | 17.52 | 8.7x | 32/32 |
| 90 | Dict floor | 48.57 | | | | | | |
| 90 | shared Dict floor | 29.75 | | | | | | |
| 90 | 1 | 29.85 | 3.05 | 0.10x | 2.63 | 24.03 | 1.2x | 1/1 |
| 90 | 8 | 39.02 | 3.29 | 0.08x | 1.18 | 18.09 | 2.2x | 8/8 |
| 90 | 32 | 33.59 | 1.18 | 0.04x | 1.39 | 9.75 | 3.4x | 32/32 |
| 50 | Dict floor | 36.79 | | | | | | |
| 50 | shared Dict floor | 12.81 | | | | | | |
| 50 | 1 | 13.31 | 3.05 | 0.23x | 2.61 | 20.16 | 0.7x | 1/1 |
| 50 | 8 | 7.81 | 3.33 | 0.43x | 1.53 | 8.13 | 1.0x | 8/8 |
| 50 | 32 | 8.53 | 1.16 | 0.14x | 1.23 | 3.43 | 2.5x | 32/32 |

### native, dense keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 86.96 | | | | | | |
| 99 | shared Dict floor | 65.92 | | | | | | |
| 99 | 1 | 66.85 | 2.95 | 0.04x | 2.74 | 29.08 | 2.3x | 1/1 |
| 99 | 8 | 184.51 | 3.55 | 0.02x | 1.75 | 28.58 | 6.5x | 8/8 |
| 99 | 32 | 163.52 | 1.17 | 0.01x | 2.01 | 23.04 | 7.1x | 32/32 |
| 90 | Dict floor | 71.98 | | | | | | |
| 90 | shared Dict floor | 43.53 | | | | | | |
| 90 | 1 | 44.27 | 3.07 | 0.07x | 2.69 | 27.53 | 1.6x | 1/1 |
| 90 | 8 | 35.91 | 3.86 | 0.11x | 1.90 | 19.07 | 1.9x | 8/8 |
| 90 | 32 | 21.87 | 1.47 | 0.07x | 1.72 | 10.03 | 2.2x | 32/32 |
| 50 | Dict floor | 47.09 | | | | | | |
| 50 | shared Dict floor | 17.66 | | | | | | |
| 50 | 1 | 17.50 | 3.02 | 0.17x | 2.57 | 23.23 | 0.8x | 1/1 |
| 50 | 8 | 7.91 | 3.08 | 0.39x | 1.23 | 7.14 | 1.1x | 8/8 |
| 50 | 32 | 4.87 | 1.13 | 0.23x | 1.20 | 3.87 | 1.3x | 32/32 |

### native, enum keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 79.74 | | | | | | |
| 99 | shared Dict floor | 64.10 | | | | | | |
| 99 | 1 | 66.31 | - | - | 2.61 | 26.27 | 2.5x | 1/1 |
| 99 | 8 | 202.49 | - | - | 1.68 | 26.61 | 7.6x | 8/8 |
| 99 | 32 | 157.85 | - | - | 1.59 | 24.99 | 6.3x | 32/32 |
| 90 | Dict floor | 70.03 | | | | | | |
| 90 | shared Dict floor | 49.27 | | | | | | |
| 90 | 1 | 49.30 | - | - | 2.67 | 26.76 | 1.8x | 1/1 |
| 90 | 8 | 30.72 | - | - | 1.46 | 23.07 | 1.3x | 8/8 |
| 90 | 32 | 32.46 | - | - | 1.07 | 21.59 | 1.5x | 32/32 |
| 50 | Dict floor | 69.03 | | | | | | |
| 50 | shared Dict floor | 22.74 | | | | | | |
| 50 | 1 | 23.38 | - | - | 2.62 | 26.13 | 0.9x | 1/1 |
| 50 | 8 | 6.66 | - | - | 1.58 | 28.12 | 0.2x | 8/8 |
| 50 | 32 | 6.15 | - | - | 1.08 | 18.48 | 0.3x | 32/32 |

### native, str keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 31.10 | | | | | | |
| 99 | shared Dict floor | 22.66 | | | | | | |
| 99 | 1 | 22.61 | - | - | 2.56 | 18.87 | 1.2x | 1/1 |
| 99 | 8 | 125.25 | - | - | 1.92 | 18.57 | 6.7x | 8/8 |
| 99 | 32 | 121.50 | - | - | 1.06 | 12.46 | 9.8x | 32/32 |
| 90 | Dict floor | 28.98 | | | | | | |
| 90 | shared Dict floor | 18.01 | | | | | | |
| 90 | 1 | 17.97 | - | - | 2.57 | 17.71 | 1.0x | 1/1 |
| 90 | 8 | 35.05 | - | - | 1.34 | 13.82 | 2.5x | 8/8 |
| 90 | 32 | 25.23 | - | - | 1.48 | 9.66 | 2.6x | 32/32 |
| 50 | Dict floor | 23.97 | | | | | | |
| 50 | shared Dict floor | 9.61 | | | | | | |
| 50 | 1 | 9.51 | - | - | 2.50 | 15.30 | 0.6x | 1/1 |
| 50 | 8 | 7.55 | - | - | 1.51 | 7.05 | 1.1x | 8/8 |
| 50 | 32 | 6.04 | - | - | 0.90 | 3.20 | 1.9x | 32/32 |

### vm, rand keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 3.22 | | | | | | |
| 99 | shared Dict floor | 3.04 | | | | | | |
| 99 | 1 | 3.03 | 1.62 | 0.54x | 1.31 | 1.95 | 1.5x | 1/1 |
| 99 | 8 | 21.31 | 2.04 | 0.10x | 0.91 | 5.06 | 4.2x | 8/8 |
| 99 | 32 | 32.67 | 1.22 | 0.04x | 1.49 | 5.51 | 5.9x | 32/32 |
| 90 | Dict floor | 3.16 | | | | | | |
| 90 | shared Dict floor | 2.94 | | | | | | |
| 90 | 1 | 2.90 | 1.65 | 0.57x | 1.36 | 1.96 | 1.5x | 1/1 |
| 90 | 8 | 17.67 | 2.67 | 0.15x | 1.85 | 4.34 | 4.1x | 8/8 |
| 90 | 32 | 17.12 | 1.95 | 0.11x | 1.14 | 4.59 | 3.7x | 32/32 |
| 50 | Dict floor | 2.96 | | | | | | |
| 50 | shared Dict floor | 2.54 | | | | | | |
| 50 | 1 | 2.53 | 1.64 | 0.65x | 1.31 | 1.82 | 1.4x | 1/1 |
| 50 | 8 | 7.22 | 1.96 | 0.27x | 1.43 | 3.28 | 2.2x | 8/8 |
| 50 | 32 | 5.91 | 1.26 | 0.21x | 0.69 | 2.44 | 2.4x | 32/32 |

### vm, dense keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 3.56 | | | | | | |
| 99 | shared Dict floor | 3.40 | | | | | | |
| 99 | 1 | 3.42 | 1.67 | 0.49x | 1.42 | 2.11 | 1.6x | 1/1 |
| 99 | 8 | 24.28 | 3.51 | 0.14x | 1.58 | 5.09 | 4.8x | 8/8 |
| 99 | 32 | 36.67 | 1.17 | 0.03x | 1.24 | 5.00 | 7.3x | 32/32 |
| 90 | Dict floor | 3.55 | | | | | | |
| 90 | shared Dict floor | 3.28 | | | | | | |
| 90 | 1 | 3.32 | 1.68 | 0.51x | 1.40 | 2.07 | 1.6x | 1/1 |
| 90 | 8 | 16.72 | 2.18 | 0.13x | 1.64 | 4.37 | 3.8x | 8/8 |
| 90 | 32 | 17.16 | 1.31 | 0.08x | 0.82 | 4.23 | 4.1x | 32/32 |
| 50 | Dict floor | 3.17 | | | | | | |
| 50 | shared Dict floor | 2.85 | | | | | | |
| 50 | 1 | 2.85 | 1.73 | 0.60x | 1.38 | 1.96 | 1.5x | 1/1 |
| 50 | 8 | 10.06 | 2.80 | 0.28x | 1.65 | 3.34 | 3.0x | 8/8 |
| 50 | 32 | 4.13 | 1.19 | 0.29x | 0.75 | 2.37 | 1.7x | 32/32 |

### vm, enum keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 3.45 | | | | | | |
| 99 | shared Dict floor | 3.33 | | | | | | |
| 99 | 1 | 3.38 | - | - | 1.35 | 2.08 | 1.6x | 1/1 |
| 99 | 8 | 22.75 | - | - | 1.00 | 4.65 | 4.9x | 8/8 |
| 99 | 32 | 36.91 | - | - | 1.18 | 5.41 | 6.8x | 32/32 |
| 90 | Dict floor | 3.45 | | | | | | |
| 90 | shared Dict floor | 3.25 | | | | | | |
| 90 | 1 | 3.23 | - | - | 1.35 | 2.04 | 1.6x | 1/1 |
| 90 | 8 | 17.68 | - | - | 1.39 | 4.67 | 3.8x | 8/8 |
| 90 | 32 | 15.35 | - | - | 0.92 | 4.94 | 3.1x | 32/32 |
| 50 | Dict floor | 3.31 | | | | | | |
| 50 | shared Dict floor | 3.02 | | | | | | |
| 50 | 1 | 2.95 | - | - | 1.38 | 2.02 | 1.5x | 1/1 |
| 50 | 8 | 7.57 | - | - | 1.18 | 4.47 | 1.7x | 8/8 |
| 50 | 32 | 6.61 | - | - | 0.91 | 5.34 | 1.2x | 32/32 |

### vm, str keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 3.30 | | | | | | |
| 99 | shared Dict floor | 3.03 | | | | | | |
| 99 | 1 | 3.06 | - | - | 1.38 | 1.99 | 1.5x | 1/1 |
| 99 | 8 | 18.32 | - | - | 1.30 | 4.50 | 4.1x | 8/8 |
| 99 | 32 | 34.98 | - | - | 1.02 | 4.91 | 7.1x | 32/32 |
| 90 | Dict floor | 3.24 | | | | | | |
| 90 | shared Dict floor | 2.81 | | | | | | |
| 90 | 1 | 2.86 | - | - | 1.35 | 1.97 | 1.5x | 1/1 |
| 90 | 8 | 13.03 | - | - | 1.62 | 3.95 | 3.3x | 8/8 |
| 90 | 32 | 15.81 | - | - | 0.81 | 3.87 | 4.1x | 32/32 |
| 50 | Dict floor | 2.96 | | | | | | |
| 50 | shared Dict floor | 2.43 | | | | | | |
| 50 | 1 | 2.39 | - | - | 1.29 | 1.88 | 1.3x | 1/1 |
| 50 | 8 | 9.28 | - | - | 1.40 | 3.05 | 3.0x | 8/8 |
| 50 | 32 | 5.53 | - | - | 0.64 | 2.26 | 2.4x | 32/32 |

## Latency (ns, p50 / p99, the lowest over the trials)

Every op of the timed phase is bracketed by a `monotonic_ns()` pair, so each value includes one pair's cost (p50 of a bare pair: native 22 ns, vm 50 ns). The histogram's buckets are 4 ns wide below 16 us. `batch` is one batching-owner round trip of 64 ops. del/ins exist only for the int and str key sets (an enum task owns no key to delete).

### native, mix 99

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 22 / 50 | 22 / 50 | 30 / 50 | 22 / 50 | 22 / 50 | 110 / 182 | 30 / 50 | - |
| rand | floor_shared | 1 | 30 / 42 | 30 / 42 | 30 / 42 | 122 / 182 | 122 / 190 | 110 / 170 | 110 / 170 | - |
| rand | shared | 1 | 30 / 42 | 30 / 42 | 30 / 42 | 122 / 190 | 122 / 182 | 122 / 170 | 110 / 170 | - |
| rand | shared | 8 | 30 / 170 | 30 / 162 | 30 / 150 | 210 / 750 | 210 / 702 | 230 / 662 | 222 / 750 | - |
| rand | shared | 32 | 50 / 610 | 50 / 590 | 50 / 542 | 782 / 2610 | 802 / 3010 | 782 / 2582 | 790 / 2590 | - |
| rand | served | 1 | 310 / 342 | 310 / 350 | 322 / 350 | 330 / 442 | 322 / 422 | 310 / 362 | 330 / 390 | - |
| rand | served | 8 | 1250 / 2810 | 1250 / 2810 | 1250 / 2790 | 1242 / 2990 | 1282 / 3010 | 1242 / 2722 | 1270 / 2830 | - |
| rand | served | 32 | 13670 / 24576 | 13670 / 24576 | 13670 / 24576 | 13690 / 24576 | 13730 / 24576 | 13682 / 24576 | 13662 / 24576 | - |
| rand | owner | 1 | 350 / 410 | 350 / 410 | 362 / 422 | 362 / 410 | 362 / 430 | 462 / 622 | 382 / 450 | - |
| rand | owner | 8 | 3470 / 9762 | 3490 / 9790 | 3490 / 9810 | 3610 / 9502 | 3502 / 9582 | 4642 / 11842 | 3490 / 9790 | - |
| rand | owner | 32 | 14402 / 24576 | 14410 / 24576 | 14410 / 24576 | 14390 / 24576 | 14362 / 24576 | 24576 / 40960 | 14350 / 24576 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 1342 / 1870 |
| rand | batch | 8 | - | - | - | - | - | - | - | 9590 / 14682 |
| rand | batch | 32 | - | - | - | - | - | - | - | 73728 / 139264 |
| dense | floor | 1 | 22 / 42 | 22 / 42 | 22 / 42 | 22 / 50 | 22 / 50 | 102 / 130 | 30 / 50 | - |
| dense | floor_shared | 1 | 22 / 30 | 22 / 42 | 22 / 30 | 102 / 150 | 102 / 182 | 102 / 162 | 90 / 150 | - |
| dense | shared | 1 | 22 / 30 | 22 / 42 | 22 / 30 | 102 / 150 | 102 / 150 | 102 / 150 | 90 / 142 | - |
| dense | shared | 8 | 30 / 350 | 30 / 342 | 22 / 302 | 430 / 1350 | 442 / 1270 | 450 / 1290 | 462 / 1422 | - |
| dense | shared | 32 | 42 / 610 | 30 / 610 | 30 / 470 | 830 / 3770 | 862 / 3942 | 922 / 4410 | 882 / 3542 | - |
| dense | served | 1 | 310 / 342 | 310 / 342 | 310 / 350 | 330 / 422 | 310 / 342 | 310 / 342 | 330 / 402 | - |
| dense | served | 8 | 1250 / 4202 | 1250 / 4122 | 1250 / 4202 | 1270 / 5070 | 1242 / 4222 | 1282 / 3742 | 1290 / 3870 | - |
| dense | served | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | - |
| dense | owner | 1 | 350 / 390 | 350 / 390 | 350 / 402 | 362 / 382 | 350 / 402 | 470 / 570 | 370 / 410 | - |
| dense | owner | 8 | 3702 / 13282 | 3722 / 13210 | 3722 / 12982 | 3690 / 13282 | 3622 / 14670 | 5030 / 14562 | 3690 / 12750 | - |
| dense | owner | 32 | 14910 / 40960 | 14930 / 40960 | 14930 / 40960 | 14870 / 40960 | 14722 / 40960 | 24576 / 57344 | 14902 / 40960 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 1190 / 1690 |
| dense | batch | 8 | - | - | - | - | - | - | - | 9090 / 24576 |
| dense | batch | 32 | - | - | - | - | - | - | - | 57344 / 106496 |
| enum | floor | 1 | 22 / 42 | 22 / 42 | 22 / 22 | 22 / 42 | 22 / 30 | - | - | - |
| enum | floor_shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 70 / 122 | 70 / 122 | - | - | - |
| enum | shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 70 / 122 | 70 / 122 | - | - | - |
| enum | shared | 8 | 30 / 342 | 30 / 342 | 22 / 322 | 222 / 1082 | 230 / 1002 | - | - | - |
| enum | shared | 32 | 42 / 650 | 42 / 642 | 30 / 502 | 570 / 3182 | 622 / 3322 | - | - | - |
| enum | owner | 1 | 350 / 390 | 362 / 390 | 362 / 390 | 362 / 390 | 362 / 390 | - | - | - |
| enum | owner | 8 | 3570 / 9010 | 3582 / 9150 | 3582 / 9022 | 3602 / 8850 | 3530 / 9062 | - | - | - |
| enum | owner | 32 | 14230 / 24576 | 14242 / 24576 | 14230 / 24576 | 14210 / 24576 | 14282 / 24576 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 1302 / 1750 |
| enum | batch | 8 | - | - | - | - | - | - | - | 9770 / 24576 |
| enum | batch | 32 | - | - | - | - | - | - | - | 40960 / 57344 |
| str | floor | 1 | 42 / 70 | 42 / 70 | 42 / 70 | 42 / 70 | 42 / 70 | 130 / 202 | 50 / 82 | - |
| str | floor_shared | 1 | 50 / 70 | 50 / 70 | 50 / 70 | 150 / 230 | 150 / 230 | 162 / 230 | 162 / 222 | - |
| str | shared | 1 | 50 / 70 | 50 / 70 | 50 / 70 | 150 / 250 | 150 / 230 | 162 / 242 | 162 / 250 | - |
| str | shared | 8 | 62 / 262 | 62 / 262 | 62 / 290 | 330 / 1370 | 302 / 1142 | 322 / 1250 | 322 / 1122 | - |
| str | shared | 32 | 82 / 542 | 82 / 542 | 90 / 550 | 862 / 2970 | 802 / 2210 | 870 / 2650 | 830 / 2482 | - |
| str | owner | 1 | 370 / 410 | 370 / 410 | 370 / 410 | 382 / 482 | 382 / 490 | 490 / 662 | 402 / 1090 | - |
| str | owner | 8 | 3542 / 12462 | 3562 / 12210 | 3570 / 12422 | 3402 / 11362 | 3502 / 10770 | 5002 / 14170 | 3650 / 11462 | - |
| str | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 40960 / 73728 | 24576 / 40960 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 2382 / 3090 |
| str | batch | 8 | - | - | - | - | - | - | - | 16130 / 24576 |
| str | batch | 32 | - | - | - | - | - | - | - | 90112 / 204800 |

### native, mix 90

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 22 / 50 | 22 / 50 | 30 / 50 | 22 / 50 | 22 / 50 | 110 / 130 | 30 / 42 | - |
| rand | floor_shared | 1 | 30 / 62 | 30 / 62 | 30 / 62 | 122 / 250 | 122 / 250 | 122 / 250 | 110 / 242 | - |
| rand | shared | 1 | 30 / 42 | 30 / 42 | 30 / 42 | 122 / 162 | 122 / 142 | 110 / 162 | 110 / 130 | - |
| rand | shared | 8 | 110 / 242 | 110 / 230 | 90 / 222 | 462 / 2202 | 482 / 2082 | 462 / 2042 | 450 / 1450 | - |
| rand | shared | 32 | 230 / 782 | 222 / 782 | 170 / 682 | 3950 / 73728 | 4182 / 73728 | 3162 / 57344 | 2982 / 57344 | - |
| rand | served | 1 | 310 / 342 | 310 / 342 | 322 / 350 | 310 / 342 | 322 / 362 | 310 / 342 | 330 / 362 | - |
| rand | served | 8 | 2030 / 4882 | 2042 / 4802 | 2042 / 4882 | 2042 / 4750 | 2030 / 4750 | 2022 / 4810 | 2062 / 4850 | - |
| rand | served | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | - |
| rand | owner | 1 | 342 / 390 | 350 / 390 | 350 / 370 | 350 / 390 | 350 / 382 | 442 / 490 | 362 / 382 | - |
| rand | owner | 8 | 3522 / 11822 | 3522 / 11830 | 3530 / 11862 | 3602 / 12042 | 3522 / 11482 | 4662 / 13410 | 2922 / 11530 | - |
| rand | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 57344 | 24576 / 40960 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 1522 / 2150 |
| rand | batch | 8 | - | - | - | - | - | - | - | 24576 / 24576 |
| rand | batch | 32 | - | - | - | - | - | - | - | 172032 / 221184 |
| dense | floor | 1 | 22 / 42 | 22 / 42 | 22 / 42 | 22 / 50 | 22 / 50 | 110 / 170 | 30 / 42 | - |
| dense | floor_shared | 1 | 30 / 30 | 22 / 42 | 22 / 30 | 102 / 142 | 102 / 122 | 90 / 142 | 90 / 110 | - |
| dense | shared | 1 | 30 / 30 | 22 / 42 | 22 / 30 | 102 / 142 | 90 / 142 | 90 / 142 | 90 / 122 | - |
| dense | shared | 8 | 102 / 250 | 90 / 242 | 70 / 170 | 562 / 2130 | 590 / 2270 | 550 / 2102 | 610 / 2042 | - |
| dense | shared | 32 | 42 / 642 | 42 / 642 | 30 / 450 | 9942 / 122880 | 8190 / 106496 | 9482 / 139264 | 6390 / 106496 | - |
| dense | served | 1 | 310 / 450 | 310 / 430 | 322 / 442 | 310 / 422 | 322 / 482 | 322 / 622 | 330 / 650 | - |
| dense | served | 8 | 1210 / 3150 | 1222 / 3182 | 1222 / 3150 | 1210 / 3162 | 1222 / 3050 | 1210 / 3242 | 1230 / 3310 | - |
| dense | served | 32 | 14010 / 24576 | 14022 / 24576 | 14022 / 24576 | 14042 / 24576 | 14070 / 24576 | 14042 / 24576 | 14070 / 24576 | - |
| dense | owner | 1 | 342 / 382 | 350 / 390 | 350 / 370 | 350 / 390 | 350 / 382 | 442 / 502 | 362 / 382 | - |
| dense | owner | 8 | 3442 / 11222 | 3450 / 11170 | 3462 / 11242 | 3462 / 11410 | 3442 / 11290 | 4682 / 13682 | 2822 / 10942 | - |
| dense | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 57344 | 24576 / 40960 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 1310 / 1850 |
| dense | batch | 8 | - | - | - | - | - | - | - | 24576 / 24576 |
| dense | batch | 32 | - | - | - | - | - | - | - | 172032 / 204800 |
| enum | floor | 1 | 22 / 42 | 22 / 42 | 22 / 30 | 22 / 42 | 22 / 42 | - | - | - |
| enum | floor_shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 70 / 110 | 70 / 90 | - | - | - |
| enum | shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 70 / 122 | 70 / 90 | - | - | - |
| enum | shared | 8 | 102 / 522 | 102 / 522 | 90 / 402 | 662 / 7122 | 730 / 7090 | - | - | - |
| enum | shared | 32 | 42 / 590 | 42 / 602 | 42 / 450 | 3042 / 57344 | 3110 / 57344 | - | - | - |
| enum | owner | 1 | 350 / 382 | 350 / 390 | 350 / 370 | 350 / 382 | 350 / 370 | - | - | - |
| enum | owner | 8 | 3570 / 9902 | 3590 / 9810 | 3582 / 9962 | 3610 / 9662 | 3562 / 10302 | - | - | - |
| enum | owner | 32 | 14810 / 40960 | 14802 / 40960 | 14810 / 40960 | 14782 / 40960 | 14762 / 40960 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 1362 / 1722 |
| enum | batch | 8 | - | - | - | - | - | - | - | 13542 / 24576 |
| enum | batch | 32 | - | - | - | - | - | - | - | 57344 / 204800 |
| str | floor | 1 | 42 / 70 | 42 / 62 | 42 / 62 | 42 / 70 | 42 / 70 | 110 / 142 | 42 / 562 | - |
| str | floor_shared | 1 | 50 / 70 | 50 / 70 | 50 / 70 | 150 / 230 | 142 / 182 | 162 / 210 | 150 / 190 | - |
| str | shared | 1 | 50 / 70 | 50 / 70 | 50 / 70 | 150 / 210 | 142 / 170 | 150 / 202 | 150 / 170 | - |
| str | shared | 8 | 130 / 270 | 130 / 270 | 142 / 282 | 542 / 2110 | 530 / 2022 | 542 / 1982 | 530 / 1722 | - |
| str | shared | 32 | 282 / 822 | 282 / 822 | 290 / 850 | 5822 / 73728 | 5790 / 57344 | 5810 / 57344 | 6130 / 57344 | - |
| str | owner | 1 | 362 / 422 | 362 / 410 | 362 / 410 | 370 / 422 | 370 / 410 | 462 / 542 | 370 / 822 | - |
| str | owner | 8 | 3930 / 15030 | 3922 / 14870 | 3922 / 15082 | 4030 / 14410 | 3970 / 15082 | 5142 / 24576 | 3270 / 15342 | - |
| str | owner | 32 | 15202 / 24576 | 15210 / 24576 | 15210 / 24576 | 24576 / 40960 | 24576 / 40960 | 24576 / 57344 | 24576 / 57344 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 2422 / 3582 |
| str | batch | 8 | - | - | - | - | - | - | - | 24576 / 73728 |
| str | batch | 32 | - | - | - | - | - | - | - | 188416 / 270336 |

### native, mix 50

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 22 / 50 | 22 / 50 | 30 / 50 | 22 / 50 | 22 / 50 | 110 / 130 | 30 / 30 | - |
| rand | floor_shared | 1 | 30 / 42 | 30 / 42 | 30 / 42 | 122 / 162 | 122 / 150 | 122 / 150 | 122 / 142 | - |
| rand | shared | 1 | 30 / 42 | 30 / 42 | 30 / 42 | 122 / 170 | 122 / 162 | 122 / 170 | 110 / 162 | - |
| rand | shared | 8 | 170 / 622 | 170 / 610 | 130 / 530 | 1030 / 10682 | 1022 / 10762 | 1042 / 11262 | 882 / 6062 | - |
| rand | shared | 32 | 270 / 782 | 270 / 770 | 222 / 682 | 4342 / 40960 | 4450 / 40960 | 4302 / 122880 | 4622 / 139264 | - |
| rand | served | 1 | 310 / 342 | 310 / 342 | 322 / 350 | 310 / 342 | 322 / 350 | 310 / 330 | 330 / 362 | - |
| rand | served | 8 | 1242 / 3882 | 1242 / 3870 | 1242 / 3870 | 1242 / 3802 | 1242 / 3842 | 1242 / 3882 | 1262 / 3842 | - |
| rand | served | 32 | 14070 / 24576 | 14082 / 24576 | 14082 / 24576 | 14102 / 24576 | 14122 / 24576 | 14122 / 24576 | 14130 / 24576 | - |
| rand | owner | 1 | 350 / 390 | 362 / 402 | 362 / 382 | 362 / 402 | 350 / 390 | 430 / 482 | 362 / 390 | - |
| rand | owner | 8 | 3362 / 13990 | 3370 / 14350 | 3390 / 14202 | 3210 / 14242 | 3402 / 14222 | 4542 / 24576 | 3182 / 14350 | - |
| rand | owner | 32 | 15822 / 40960 | 15822 / 40960 | 15810 / 40960 | 24576 / 57344 | 24576 / 40960 | 40960 / 57344 | 24576 / 57344 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 2050 / 2770 |
| rand | batch | 8 | - | - | - | - | - | - | - | 57344 / 73728 |
| rand | batch | 32 | - | - | - | - | - | - | - | 614400 / 811008 |
| dense | floor | 1 | 22 / 42 | 22 / 42 | 30 / 42 | 22 / 50 | 22 / 50 | 110 / 122 | 30 / 30 | - |
| dense | floor_shared | 1 | 30 / 42 | 22 / 42 | 22 / 30 | 90 / 130 | 90 / 142 | 90 / 142 | 90 / 122 | - |
| dense | shared | 1 | 30 / 42 | 22 / 42 | 22 / 30 | 90 / 122 | 90 / 122 | 102 / 122 | 90 / 110 | - |
| dense | shared | 8 | 142 / 390 | 130 / 382 | 102 / 270 | 1062 / 13290 | 1062 / 11262 | 1050 / 10442 | 922 / 4650 | - |
| dense | shared | 32 | 50 / 542 | 42 / 542 | 30 / 370 | 7890 / 106496 | 5342 / 90112 | 7042 / 106496 | 3270 / 90112 | - |
| dense | served | 1 | 310 / 342 | 310 / 350 | 322 / 362 | 310 / 342 | 322 / 350 | 322 / 342 | 330 / 362 | - |
| dense | served | 8 | 1710 / 4870 | 1710 / 4750 | 1710 / 4862 | 1710 / 4790 | 1710 / 4762 | 1722 / 4802 | 1722 / 4790 | - |
| dense | served | 32 | 14442 / 40960 | 14442 / 40960 | 14442 / 40960 | 14430 / 40960 | 14442 / 40960 | 14450 / 40960 | 14462 / 40960 | - |
| dense | owner | 1 | 350 / 390 | 350 / 390 | 362 / 382 | 350 / 402 | 350 / 382 | 442 / 482 | 362 / 390 | - |
| dense | owner | 8 | 3742 / 24576 | 3750 / 24576 | 3770 / 24576 | 3710 / 24576 | 3770 / 24576 | 4842 / 24576 | 3422 / 24576 | - |
| dense | owner | 32 | 24576 / 57344 | 24576 / 57344 | 24576 / 57344 | 24576 / 57344 | 24576 / 57344 | 40960 / 57344 | 24576 / 57344 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 1742 / 2502 |
| dense | batch | 8 | - | - | - | - | - | - | - | 57344 / 90112 |
| dense | batch | 32 | - | - | - | - | - | - | - | 548864 / 778240 |
| enum | floor | 1 | 22 / 42 | 22 / 42 | 22 / 30 | 22 / 42 | 22 / 42 | - | - | - |
| enum | floor_shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 70 / 102 | 70 / 90 | - | - | - |
| enum | shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 70 / 102 | 70 / 90 | - | - | - |
| enum | shared | 8 | 110 / 282 | 110 / 270 | 102 / 182 | 942 / 12070 | 982 / 12710 | - | - | - |
| enum | shared | 32 | 70 / 610 | 70 / 610 | 50 / 450 | 4702 / 57344 | 4950 / 57344 | - | - | - |
| enum | owner | 1 | 350 / 382 | 350 / 390 | 350 / 370 | 350 / 382 | 350 / 370 | - | - | - |
| enum | owner | 8 | 3670 / 10610 | 3670 / 10630 | 3662 / 10602 | 3670 / 10662 | 3662 / 10710 | - | - | - |
| enum | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 1330 / 1802 |
| enum | batch | 8 | - | - | - | - | - | - | - | 9362 / 14070 |
| enum | batch | 32 | - | - | - | - | - | - | - | 40960 / 237568 |
| str | floor | 1 | 42 / 70 | 42 / 62 | 42 / 62 | 42 / 70 | 42 / 70 | 110 / 130 | 42 / 542 | - |
| str | floor_shared | 1 | 50 / 70 | 50 / 70 | 50 / 82 | 162 / 242 | 142 / 210 | 142 / 222 | 142 / 210 | - |
| str | shared | 1 | 50 / 70 | 50 / 70 | 50 / 70 | 162 / 222 | 142 / 170 | 150 / 182 | 150 / 182 | - |
| str | shared | 8 | 190 / 622 | 190 / 622 | 202 / 642 | 1050 / 10582 | 1022 / 10042 | 1030 / 10250 | 890 / 8210 | - |
| str | shared | 32 | 342 / 850 | 342 / 850 | 370 / 882 | 7282 / 73728 | 7162 / 73728 | 7222 / 73728 | 7602 / 57344 | - |
| str | owner | 1 | 362 / 402 | 362 / 402 | 362 / 390 | 362 / 402 | 362 / 390 | 462 / 502 | 370 / 890 | - |
| str | owner | 8 | 3522 / 16350 | 3522 / 15510 | 3522 / 16330 | 3390 / 16370 | 3550 / 16150 | 4502 / 24576 | 3310 / 24576 | - |
| str | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 57344 | 24576 / 57344 | 40960 / 57344 | 24576 / 57344 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 2950 / 4150 |
| str | batch | 8 | - | - | - | - | - | - | - | 57344 / 90112 |
| str | batch | 32 | - | - | - | - | - | - | - | 565248 / 843776 |

### vm, mix 99

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 122 / 162 | 122 / 150 | 122 / 142 | 170 / 230 | 182 / 250 | 250 / 402 | 182 / 210 | - |
| rand | floor_shared | 1 | 142 / 162 | 130 / 150 | 142 / 162 | 262 / 402 | 282 / 410 | 270 / 470 | 270 / 350 | - |
| rand | shared | 1 | 142 / 162 | 130 / 150 | 142 / 162 | 262 / 322 | 270 / 330 | 270 / 342 | 270 / 430 | - |
| rand | shared | 8 | 142 / 390 | 142 / 382 | 150 / 390 | 490 / 1382 | 510 / 930 | 602 / 1162 | 590 / 1222 | - |
| rand | shared | 32 | 302 / 642 | 310 / 622 | 310 / 610 | 942 / 2550 | 950 / 1950 | 942 / 1882 | 950 / 1910 | - |
| rand | served | 1 | 390 / 430 | 402 / 442 | 402 / 442 | 430 / 670 | 442 / 630 | 430 / 482 | 442 / 582 | - |
| rand | served | 8 | 2070 / 5650 | 2082 / 5690 | 2050 / 5670 | 2130 / 5622 | 2202 / 6502 | 2090 / 5190 | 2190 / 4602 | - |
| rand | served | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | - |
| rand | owner | 1 | 550 / 602 | 550 / 590 | 542 / 602 | 582 / 842 | 610 / 902 | 670 / 1050 | 610 / 750 | - |
| rand | owner | 8 | 6022 / 24576 | 6110 / 24576 | 6070 / 24576 | 6082 / 90112 | 5882 / 24576 | 7270 / 40960 | 6042 / 24576 | - |
| rand | owner | 32 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 40960 | 24576 / 24576 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 10422 / 13630 |
| rand | batch | 8 | - | - | - | - | - | - | - | 40960 / 57344 |
| rand | batch | 32 | - | - | - | - | - | - | - | 335872 / 368640 |
| dense | floor | 1 | 122 / 162 | 122 / 150 | 130 / 150 | 170 / 202 | 182 / 230 | 250 / 282 | 190 / 222 | - |
| dense | floor_shared | 1 | 130 / 150 | 142 / 150 | 130 / 142 | 250 / 310 | 250 / 350 | 262 / 322 | 250 / 310 | - |
| dense | shared | 1 | 130 / 190 | 130 / 190 | 122 / 182 | 242 / 450 | 250 / 430 | 250 / 322 | 242 / 370 | - |
| dense | shared | 8 | 142 / 210 | 130 / 210 | 142 / 202 | 322 / 1150 | 342 / 722 | 330 / 1042 | 342 / 802 | - |
| dense | shared | 32 | 262 / 582 | 262 / 582 | 262 / 550 | 870 / 2262 | 842 / 1642 | 870 / 1550 | 870 / 1722 | - |
| dense | served | 1 | 390 / 470 | 402 / 462 | 402 / 450 | 490 / 610 | 450 / 722 | 442 / 642 | 450 / 682 | - |
| dense | served | 8 | 1122 / 3450 | 1130 / 3430 | 1130 / 3410 | 1122 / 5290 | 1110 / 4602 | 1170 / 4982 | 1222 / 4370 | - |
| dense | served | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 24576 | - |
| dense | owner | 1 | 530 / 582 | 542 / 582 | 542 / 582 | 582 / 642 | 602 / 702 | 682 / 762 | 610 / 642 | - |
| dense | owner | 8 | 3370 / 15950 | 3370 / 16142 | 3382 / 16042 | 3150 / 13090 | 3330 / 14522 | 4442 / 14610 | 3682 / 24576 | - |
| dense | owner | 32 | 24576 / 57344 | 24576 / 57344 | 24576 / 40960 | 40960 / 40960 | 24576 / 40960 | 40960 / 73728 | 24576 / 40960 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 10370 / 24576 |
| dense | batch | 8 | - | - | - | - | - | - | - | 40960 / 57344 |
| dense | batch | 32 | - | - | - | - | - | - | - | 319488 / 466944 |
| enum | floor | 1 | 130 / 150 | 130 / 150 | 130 / 142 | 170 / 202 | 182 / 222 | - | - | - |
| enum | floor_shared | 1 | 142 / 202 | 142 / 210 | 130 / 202 | 210 / 342 | 230 / 362 | - | - | - |
| enum | shared | 1 | 130 / 142 | 142 / 150 | 130 / 142 | 210 / 270 | 230 / 290 | - | - | - |
| enum | shared | 8 | 142 / 310 | 142 / 330 | 142 / 330 | 350 / 930 | 350 / 1050 | - | - | - |
| enum | shared | 32 | 282 / 530 | 290 / 550 | 290 / 542 | 610 / 1462 | 650 / 1490 | - | - | - |
| enum | owner | 1 | 542 / 710 | 550 / 742 | 542 / 730 | 610 / 830 | 630 / 930 | - | - | - |
| enum | owner | 8 | 5482 / 24576 | 5490 / 24576 | 5522 / 24576 | 5390 / 24576 | 5522 / 40960 | - | - | - |
| enum | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 57344 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 10670 / 14322 |
| enum | batch | 8 | - | - | - | - | - | - | - | 57344 / 73728 |
| enum | batch | 32 | - | - | - | - | - | - | - | 319488 / 450560 |
| str | floor | 1 | 150 / 182 | 142 / 182 | 142 / 182 | 202 / 262 | 210 / 282 | 282 / 350 | 230 / 322 | - |
| str | floor_shared | 1 | 162 / 190 | 162 / 182 | 162 / 190 | 310 / 430 | 310 / 390 | 322 / 422 | 310 / 382 | - |
| str | shared | 1 | 162 / 250 | 162 / 242 | 162 / 242 | 322 / 522 | 322 / 470 | 342 / 610 | 322 / 502 | - |
| str | shared | 8 | 182 / 422 | 182 / 422 | 182 / 450 | 610 / 1490 | 602 / 1262 | 610 / 1502 | 602 / 1542 | - |
| str | shared | 32 | 322 / 670 | 322 / 662 | 330 / 670 | 1110 / 2522 | 1042 / 1982 | 1070 / 1790 | 1062 / 1790 | - |
| str | owner | 1 | 562 / 762 | 562 / 770 | 562 / 770 | 630 / 930 | 662 / 970 | 730 / 922 | 642 / 850 | - |
| str | owner | 8 | 3390 / 11270 | 3402 / 11150 | 3422 / 11150 | 3662 / 10482 | 3690 / 11602 | 4510 / 15030 | 3702 / 13070 | - |
| str | owner | 32 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | 40960 / 40960 | 40960 / 40960 | 40960 / 90112 | 40960 / 57344 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 11722 / 15270 |
| str | batch | 8 | - | - | - | - | - | - | - | 57344 / 73728 |
| str | batch | 32 | - | - | - | - | - | - | - | 401408 / 499712 |

### vm, mix 90

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 122 / 162 | 122 / 150 | 130 / 150 | 162 / 190 | 170 / 222 | 230 / 262 | 162 / 190 | - |
| rand | floor_shared | 1 | 142 / 162 | 130 / 150 | 142 / 162 | 242 / 310 | 262 / 290 | 262 / 322 | 250 / 282 | - |
| rand | shared | 1 | 130 / 162 | 130 / 150 | 142 / 162 | 242 / 310 | 250 / 290 | 250 / 310 | 250 / 282 | - |
| rand | shared | 8 | 190 / 330 | 190 / 342 | 190 / 342 | 482 / 1050 | 482 / 1002 | 470 / 1050 | 450 / 1070 | - |
| rand | shared | 32 | 450 / 930 | 450 / 922 | 410 / 850 | 1530 / 7110 | 1510 / 6250 | 1462 / 6682 | 1390 / 4630 | - |
| rand | served | 1 | 390 / 490 | 390 / 502 | 402 / 502 | 422 / 502 | 422 / 522 | 422 / 510 | 430 / 542 | - |
| rand | served | 8 | 1282 / 2922 | 1282 / 2862 | 1270 / 2942 | 1270 / 3022 | 1262 / 2990 | 1310 / 2782 | 1322 / 2782 | - |
| rand | served | 32 | 14102 / 40960 | 14102 / 40960 | 14102 / 40960 | 14070 / 40960 | 14162 / 40960 | 14110 / 40960 | 14162 / 40960 | - |
| rand | owner | 1 | 542 / 722 | 542 / 730 | 542 / 730 | 570 / 802 | 602 / 830 | 662 / 890 | 582 / 810 | - |
| rand | owner | 8 | 3090 / 12742 | 3122 / 13542 | 3090 / 13102 | 3242 / 13222 | 3002 / 14450 | 4170 / 24576 | 2922 / 15702 | - |
| rand | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 10882 / 12562 |
| rand | batch | 8 | - | - | - | - | - | - | - | 73728 / 172032 |
| rand | batch | 32 | - | - | - | - | - | - | - | 401408 / 483328 |
| dense | floor | 1 | 122 / 162 | 130 / 150 | 130 / 150 | 150 / 190 | 170 / 210 | 222 / 262 | 162 / 190 | - |
| dense | floor_shared | 1 | 130 / 190 | 130 / 202 | 122 / 182 | 230 / 370 | 230 / 390 | 242 / 382 | 222 / 350 | - |
| dense | shared | 1 | 130 / 150 | 130 / 150 | 122 / 142 | 230 / 290 | 230 / 270 | 242 / 302 | 222 / 250 | - |
| dense | shared | 8 | 190 / 322 | 182 / 330 | 182 / 310 | 442 / 1022 | 450 / 942 | 450 / 942 | 450 / 1002 | - |
| dense | shared | 32 | 330 / 790 | 342 / 802 | 310 / 642 | 1222 / 6102 | 1210 / 6722 | 1242 / 6242 | 1190 / 4390 | - |
| dense | served | 1 | 402 / 482 | 402 / 462 | 402 / 462 | 422 / 490 | 430 / 510 | 430 / 510 | 430 / 522 | - |
| dense | served | 8 | 2070 / 5982 | 2082 / 6050 | 2090 / 5902 | 2062 / 5770 | 2090 / 5942 | 2090 / 6110 | 2122 / 6382 | - |
| dense | served | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | - |
| dense | owner | 1 | 530 / 582 | 530 / 562 | 530 / 590 | 570 / 610 | 590 / 650 | 650 / 702 | 582 / 650 | - |
| dense | owner | 8 | 3022 / 14222 | 3042 / 14902 | 3042 / 13450 | 3082 / 24576 | 3030 / 15150 | 4002 / 24576 | 2942 / 14350 | - |
| dense | owner | 32 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 10882 / 12362 |
| dense | batch | 8 | - | - | - | - | - | - | - | 57344 / 73728 |
| dense | batch | 32 | - | - | - | - | - | - | - | 434176 / 581632 |
| enum | floor | 1 | 130 / 150 | 142 / 150 | 130 / 150 | 162 / 190 | 170 / 202 | - | - | - |
| enum | floor_shared | 1 | 142 / 210 | 142 / 222 | 130 / 202 | 210 / 330 | 210 / 330 | - | - | - |
| enum | shared | 1 | 142 / 162 | 150 / 170 | 130 / 162 | 210 / 282 | 210 / 250 | - | - | - |
| enum | shared | 8 | 182 / 310 | 182 / 322 | 190 / 322 | 302 / 742 | 310 / 742 | - | - | - |
| enum | shared | 32 | 330 / 730 | 342 / 730 | 310 / 630 | 822 / 4042 | 822 / 4642 | - | - | - |
| enum | owner | 1 | 562 / 610 | 562 / 622 | 562 / 630 | 602 / 662 | 622 / 702 | - | - | - |
| enum | owner | 8 | 3002 / 14942 | 3002 / 15042 | 2982 / 14250 | 3010 / 12942 | 3042 / 13962 | - | - | - |
| enum | owner | 32 | 40960 / 40960 | 40960 / 40960 | 40960 / 40960 | 40960 / 40960 | 40960 / 40960 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 10862 / 15522 |
| enum | batch | 8 | - | - | - | - | - | - | - | 40960 / 73728 |
| enum | batch | 32 | - | - | - | - | - | - | - | 352256 / 1171456 |
| str | floor | 1 | 142 / 182 | 142 / 170 | 142 / 170 | 202 / 242 | 202 / 250 | 262 / 310 | 210 / 250 | - |
| str | floor_shared | 1 | 170 / 242 | 162 / 242 | 162 / 242 | 290 / 430 | 290 / 470 | 302 / 462 | 290 / 450 | - |
| str | shared | 1 | 162 / 242 | 162 / 242 | 162 / 250 | 290 / 482 | 290 / 450 | 310 / 450 | 290 / 442 | - |
| str | shared | 8 | 230 / 390 | 230 / 390 | 242 / 402 | 590 / 1190 | 562 / 1170 | 582 / 1130 | 570 / 1182 | - |
| str | shared | 32 | 510 / 1042 | 510 / 1022 | 522 / 1050 | 1610 / 6750 | 1602 / 6962 | 1682 / 7290 | 1590 / 5362 | - |
| str | owner | 1 | 562 / 610 | 550 / 602 | 562 / 622 | 602 / 642 | 622 / 702 | 670 / 730 | 602 / 682 | - |
| str | owner | 8 | 3142 / 14690 | 3150 / 15022 | 3150 / 14402 | 3150 / 12982 | 3182 / 16322 | 4110 / 24576 | 3102 / 15062 | - |
| str | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 57344 | 24576 / 57344 | 40960 / 90112 | 24576 / 73728 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 12262 / 24576 |
| str | batch | 8 | - | - | - | - | - | - | - | 57344 / 73728 |
| str | batch | 32 | - | - | - | - | - | - | - | 450560 / 565248 |

### vm, mix 50

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 122 / 162 | 122 / 150 | 130 / 150 | 150 / 182 | 170 / 210 | 242 / 270 | 162 / 182 | - |
| rand | floor_shared | 1 | 142 / 162 | 130 / 162 | 142 / 162 | 242 / 282 | 250 / 282 | 250 / 290 | 250 / 282 | - |
| rand | shared | 1 | 142 / 162 | 130 / 162 | 142 / 162 | 242 / 290 | 250 / 290 | 250 / 302 | 250 / 282 | - |
| rand | shared | 8 | 242 / 382 | 230 / 390 | 230 / 382 | 530 / 1430 | 522 / 1470 | 510 / 1510 | 490 / 1390 | - |
| rand | shared | 32 | 550 / 1082 | 550 / 1082 | 482 / 962 | 2842 / 57344 | 2922 / 57344 | 2630 / 40960 | 2050 / 12002 | - |
| rand | served | 1 | 390 / 450 | 402 / 442 | 402 / 462 | 410 / 442 | 410 / 462 | 410 / 462 | 422 / 482 | - |
| rand | served | 8 | 1802 / 6522 | 1790 / 6062 | 1810 / 6050 | 1810 / 6222 | 1802 / 7682 | 1810 / 6470 | 1842 / 6142 | - |
| rand | served | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | - |
| rand | owner | 1 | 542 / 602 | 530 / 582 | 542 / 602 | 570 / 610 | 590 / 662 | 642 / 690 | 582 / 650 | - |
| rand | owner | 8 | 4222 / 11590 | 4222 / 12142 | 4190 / 11802 | 4210 / 11230 | 4242 / 11790 | 5330 / 12850 | 4070 / 11642 | - |
| rand | owner | 32 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | 40960 / 73728 | 40960 / 73728 | 57344 / 90112 | 40960 / 73728 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 12282 / 14310 |
| rand | batch | 8 | - | - | - | - | - | - | - | 90112 / 122880 |
| rand | batch | 32 | - | - | - | - | - | - | - | 843776 / 1122304 |
| dense | floor | 1 | 122 / 162 | 130 / 150 | 130 / 162 | 150 / 182 | 170 / 210 | 230 / 262 | 162 / 190 | - |
| dense | floor_shared | 1 | 130 / 202 | 130 / 202 | 130 / 190 | 222 / 350 | 222 / 382 | 230 / 370 | 222 / 350 | - |
| dense | shared | 1 | 130 / 190 | 130 / 202 | 130 / 190 | 222 / 350 | 222 / 370 | 230 / 362 | 222 / 342 | - |
| dense | shared | 8 | 210 / 302 | 210 / 290 | 190 / 250 | 482 / 1470 | 470 / 1562 | 482 / 1442 | 470 / 1410 | - |
| dense | shared | 32 | 322 / 710 | 322 / 702 | 290 / 570 | 2162 / 73728 | 2110 / 57344 | 2150 / 73728 | 1850 / 40960 | - |
| dense | served | 1 | 390 / 430 | 390 / 430 | 402 / 442 | 402 / 442 | 422 / 450 | 422 / 450 | 422 / 462 | - |
| dense | served | 8 | 1950 / 6070 | 1942 / 6242 | 1930 / 6190 | 1930 / 6050 | 1942 / 6022 | 1942 / 5982 | 1950 / 5902 | - |
| dense | served | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | - |
| dense | owner | 1 | 542 / 582 | 542 / 582 | 542 / 590 | 570 / 610 | 590 / 650 | 642 / 682 | 582 / 642 | - |
| dense | owner | 8 | 3422 / 12622 | 3350 / 12082 | 3382 / 11610 | 3382 / 10830 | 3390 / 12722 | 4170 / 12502 | 3350 / 11270 | - |
| dense | owner | 32 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 12270 / 15882 |
| dense | batch | 8 | - | - | - | - | - | - | - | 90112 / 122880 |
| dense | batch | 32 | - | - | - | - | - | - | - | 794624 / 1105920 |
| enum | floor | 1 | 122 / 142 | 122 / 150 | 130 / 150 | 150 / 182 | 162 / 182 | - | - | - |
| enum | floor_shared | 1 | 130 / 142 | 142 / 162 | 130 / 150 | 202 / 230 | 190 / 222 | - | - | - |
| enum | shared | 1 | 142 / 270 | 150 / 262 | 130 / 250 | 222 / 410 | 210 / 402 | - | - | - |
| enum | shared | 8 | 202 / 342 | 202 / 350 | 202 / 330 | 362 / 1942 | 370 / 2302 | - | - | - |
| enum | shared | 32 | 342 / 770 | 350 / 790 | 322 / 630 | 2262 / 24576 | 2370 / 24576 | - | - | - |
| enum | owner | 1 | 542 / 570 | 530 / 562 | 530 / 570 | 562 / 602 | 582 / 630 | - | - | - |
| enum | owner | 8 | 3302 / 12582 | 3310 / 12970 | 3390 / 12602 | 3322 / 12350 | 3330 / 12302 | - | - | - |
| enum | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 11690 / 13270 |
| enum | batch | 8 | - | - | - | - | - | - | - | 57344 / 73728 |
| enum | batch | 32 | - | - | - | - | - | - | - | 368640 / 2170880 |
| str | floor | 1 | 150 / 190 | 142 / 190 | 150 / 190 | 202 / 250 | 210 / 262 | 250 / 290 | 210 / 702 | - |
| str | floor_shared | 1 | 170 / 202 | 162 / 202 | 162 / 202 | 302 / 382 | 290 / 342 | 302 / 362 | 282 / 330 | - |
| str | shared | 1 | 170 / 202 | 170 / 202 | 170 / 210 | 310 / 390 | 290 / 350 | 302 / 362 | 282 / 330 | - |
| str | shared | 8 | 270 / 442 | 262 / 442 | 270 / 450 | 582 / 1950 | 562 / 2002 | 590 / 2110 | 542 / 1730 | - |
| str | shared | 32 | 490 / 1042 | 490 / 1030 | 510 / 1062 | 3862 / 73728 | 3862 / 73728 | 3890 / 73728 | 3530 / 40960 | - |
| str | owner | 1 | 562 / 862 | 550 / 830 | 562 / 862 | 590 / 902 | 622 / 990 | 670 / 1010 | 602 / 922 | - |
| str | owner | 8 | 3930 / 13722 | 3902 / 14710 | 3910 / 14770 | 4002 / 14530 | 4010 / 16382 | 4850 / 24576 | 3910 / 15130 | - |
| str | owner | 32 | 40960 / 73728 | 40960 / 73728 | 40960 / 57344 | 40960 / 73728 | 40960 / 73728 | 40960 / 73728 | 40960 / 73728 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 13682 / 24576 |
| str | batch | 8 | - | - | - | - | - | - | - | 122880 / 155648 |
| str | batch | 32 | - | - | - | - | - | - | - | 876544 / 1089536 |

## Memory (one task builds n keys, then deletes them; RSS)

RSS in MiB from /proc/self/statm: `built` after the build, `drained` right after deleting every key, `settled` after a further 50 ms park; `peak` is VmHWM. bytes/key is (built - base) / n. The lowest over the trials.

| backend | keys | n | collection | bytes/key | vs control | base | built | drained | settled | peak |
|---|---|---|---|---|---|---|---|---|---|---|
| native | seq | 1000000 | Dict | 82 |  | 3.3 | 82.3 | 82.3 | 82.4 | 82.4 |
| native | seq | 1000000 | shared Dict | 11 | 0.13x | 3.2 | 14.0 | 14.3 | 14.3 | 14.3 |
| native | seq | 1000000 | Set | 66 |  | 3.3 | 66.6 | 66.6 | 66.7 | 66.7 |
| native | seq | 1000000 | shared Set | 3 | 0.05x | 3.2 | 6.6 | 6.7 | 6.8 | 6.8 |
| native | seq | 20000 | Dict | 92 |  | 3.2 | 5.0 | 5.0 | 5.1 | 5.1 |
| native | seq | 20000 | shared Dict | 95 | 1.03x | 3.2 | 5.1 | 5.1 | 5.1 | 5.1 |
| native | seq | 20000 | Set | 70 |  | 3.3 | 4.6 | 4.6 | 4.7 | 4.7 |
| native | seq | 20000 | shared Set | 74 | 1.06x | 3.3 | 4.7 | 4.7 | 4.8 | 4.8 |
| native | rand | 1000000 | Dict | 82 |  | 3.2 | 82.3 | 82.3 | 82.3 | 82.3 |
| native | rand | 1000000 | shared Dict | 30 | 0.37x | 3.2 | 32.2 | 32.7 | 32.7 | 32.7 |
| native | rand | 1000000 | Set | 66 |  | 3.2 | 66.6 | 66.6 | 66.7 | 66.7 |
| native | rand | 1000000 | shared Set | 21 | 0.32x | 3.2 | 23.6 | 23.7 | 23.7 | 23.7 |
| native | rand | 20000 | Dict | 92 |  | 3.3 | 5.0 | 5.0 | 5.1 | 5.1 |
| native | rand | 20000 | shared Dict | 122 | 1.33x | 3.3 | 5.6 | 5.7 | 5.8 | 5.8 |
| native | rand | 20000 | Set | 70 |  | 3.3 | 4.6 | 4.6 | 4.7 | 4.7 |
| native | rand | 20000 | shared Set | 102 | 1.46x | 3.2 | 5.2 | 5.2 | 5.3 | 5.3 |
| vm | seq | 1000000 | Dict | 82 |  | 19.1 | 98.1 | 98.1 | 98.2 | 98.2 |
| vm | seq | 1000000 | shared Dict | 11 | 0.13x | 18.9 | 29.8 | 30.1 | 30.1 | 30.1 |
| vm | seq | 1000000 | Set | 66 |  | 18.9 | 82.2 | 82.2 | 82.3 | 82.3 |
| vm | seq | 1000000 | shared Set | 3 | 0.05x | 19.0 | 22.3 | 22.4 | 22.5 | 22.5 |
| vm | seq | 20000 | Dict | 88 |  | 19.0 | 20.7 | 20.7 | 20.8 | 20.8 |
| vm | seq | 20000 | shared Dict | 96 | 1.09x | 18.9 | 20.8 | 20.8 | 20.9 | 20.9 |
| vm | seq | 20000 | Set | 66 |  | 18.9 | 20.2 | 20.2 | 20.3 | 20.3 |
| vm | seq | 20000 | shared Set | 78 | 1.18x | 18.7 | 20.2 | 20.2 | 20.3 | 20.3 |
| vm | rand | 1000000 | Dict | 82 |  | 18.9 | 97.9 | 97.9 | 97.9 | 97.9 |
| vm | rand | 1000000 | shared Dict | 30 | 0.37x | 18.8 | 47.8 | 48.2 | 48.3 | 48.3 |
| vm | rand | 1000000 | Set | 66 |  | 18.9 | 82.2 | 82.2 | 82.2 | 82.2 |
| vm | rand | 1000000 | shared Set | 21 | 0.32x | 19.0 | 39.4 | 39.4 | 39.5 | 39.5 |
| vm | rand | 20000 | Dict | 88 |  | 18.9 | 20.6 | 20.6 | 20.6 | 20.6 |
| vm | rand | 20000 | shared Dict | 123 | 1.40x | 18.9 | 21.3 | 21.4 | 21.4 | 21.4 |
| vm | rand | 20000 | Set | 66 |  | 18.9 | 20.2 | 20.2 | 20.2 | 20.2 |
| vm | rand | 20000 | shared Set | 100 | 1.52x | 19.0 | 20.9 | 21.0 | 21.1 | 21.1 |

## GC effect (shared Dict readers while churn tasks rewrite it)

Phases: 0 readers alone, 1 readers + churn, 2 readers alone, 3 churn again, 4 readers alone. Read latency is one `d[k]` (ns); `block p99` is the slowest 1% of 1024-read blocks (us), which holds the reader's yields and any reclaim its scheduler runs there. RSS (MiB) is the sampler's last reading in each phase: a limbo that is reclaimed and reused stays flat in phase 3; one that is not climbs again; `-` is a phase the sampler took no sample in (it was stranded behind a task that never yields). yield 0 runs the readers' and churners' loops without a `coop` yield, so their schedulers report no quiescent state while they run. The best trial (lowest RSS at the end).

| backend | churn | yield | churn Mops/s | phase | read Mops/s | p50 | p99 | block p99 (us) | RSS end (MiB) |
|---|---|---|---|---|---|---|---|---|---|
| native | delins | 0 | 4.50 | 0 | 60.75 | 50 | 62 | 73 | 14.8 |
| native | delins | 0 | 4.50 | 1 | 30.67 | 110 | 210 | 155 | 18.4 |
| native | delins | 0 | 4.50 | 2 | 60.64 | 50 | 62 | 73 | 18.4 |
| native | delins | 0 | 4.50 | 3 | 30.52 | 110 | 210 | 155 | 18.5 |
| native | delins | 0 | 4.50 | 4 | 60.79 | 50 | 62 | 73 | 18.5 |
| native | delins | 1 | 4.49 | 0 | 58.98 | 50 | 70 | 90 | 14.8 |
| native | delins | 1 | 4.49 | 1 | 28.46 | 110 | 310 | 188 | 18.3 |
| native | delins | 1 | 4.49 | 2 | 59.19 | 50 | 62 | 73 | 18.3 |
| native | delins | 1 | 4.49 | 3 | 29.03 | 110 | 210 | 155 | 18.4 |
| native | delins | 1 | 4.49 | 4 | 59.49 | 50 | 62 | 73 | 18.4 |
| native | replace | 0 | 4.05 | 0 | 58.96 | 50 | 70 | 90 | 14.8 |
| native | replace | 0 | 4.05 | 1 | 25.72 | 130 | 310 | 204 | 18.2 |
| native | replace | 0 | 4.05 | 2 | 60.55 | 50 | 62 | 73 | 18.2 |
| native | replace | 0 | 4.05 | 3 | 26.77 | 130 | 222 | 172 | 18.4 |
| native | replace | 0 | 4.05 | 4 | 60.72 | 50 | 62 | 73 | 18.4 |
| native | replace | 1 | 4.12 | 0 | 58.17 | 50 | 70 | 90 | 14.8 |
| native | replace | 1 | 4.12 | 1 | 26.46 | 130 | 222 | 172 | 18.2 |
| native | replace | 1 | 4.12 | 2 | 59.42 | 50 | 62 | 73 | 18.2 |
| native | replace | 1 | 4.12 | 3 | 26.29 | 130 | 222 | 172 | 18.3 |
| native | replace | 1 | 4.12 | 4 | 59.39 | 50 | 62 | 73 | 18.3 |
| vm | delins | 0 | 4.69 | 0 | 12.74 | 110 | 182 | 352 | 30.1 |
| vm | delins | 0 | 4.69 | 1 | 10.29 | 190 | 270 | 417 | 33.6 |
| vm | delins | 0 | 4.69 | 2 | 12.96 | 110 | 182 | 368 | 33.6 |
| vm | delins | 0 | 4.69 | 3 | 10.32 | 190 | 270 | 417 | 33.7 |
| vm | delins | 0 | 4.69 | 4 | 13.04 | 110 | 142 | 335 | 33.7 |
| vm | delins | 1 | 4.67 | 0 | 12.81 | 110 | 182 | 368 | 30.2 |
| vm | delins | 1 | 4.67 | 1 | 10.29 | 190 | 270 | 417 | 33.6 |
| vm | delins | 1 | 4.67 | 2 | 12.98 | 110 | 150 | 352 | 33.6 |
| vm | delins | 1 | 4.67 | 3 | 10.27 | 190 | 270 | 417 | 33.7 |
| vm | delins | 1 | 4.67 | 4 | 12.93 | 110 | 142 | 352 | 33.7 |
| vm | replace | 0 | 3.72 | 0 | 12.76 | 110 | 182 | 368 | 30.2 |
| vm | replace | 0 | 3.72 | 1 | 9.76 | 222 | 282 | 450 | 33.5 |
| vm | replace | 0 | 3.72 | 2 | 13.10 | 110 | 142 | 335 | 33.5 |
| vm | replace | 0 | 3.72 | 3 | 9.77 | 222 | 282 | 434 | 33.6 |
| vm | replace | 0 | 3.72 | 4 | 13.08 | 110 | 142 | 319 | 33.6 |
| vm | replace | 1 | 3.63 | 0 | 12.94 | 110 | 142 | 335 | 30.3 |
| vm | replace | 1 | 3.63 | 1 | 9.85 | 210 | 282 | 434 | 33.5 |
| vm | replace | 1 | 3.63 | 2 | 13.11 | 110 | 142 | 335 | 33.5 |
| vm | replace | 1 | 3.63 | 3 | 9.77 | 222 | 282 | 434 | 33.6 |
| vm | replace | 1 | 3.63 | 4 | 13.07 | 110 | 142 | 335 | 33.6 |

## Transaction blocks (bench_txn.velo)

W = S tasks. `hot`: every block reads 8 of 16 hot keys and increments the other 8; Mblocks/s for the blocks, the owner task running each block on its Dict (one round trip per block) and the batching owner (B=64 blocks per request). `fair` / `long`: one task runs 64-read or 10^4-read blocks among W-1 one-read-one-write ones; Mblocks/s for all of them and the wide task's own µs per block.

| backend | S | blocks | owner | batch (B=64) |
|---|---|---|---|---|
| native | 2 | 1.20 | 2.40 | 12.17 |
| native | 8 | 0.91 | 2.00 | 13.58 |
| native | 32 | 0.47 | 1.01 | 12.36 |
| vm | 2 | 0.62 | 0.71 | 0.98 |
| vm | 8 | 0.51 | 0.61 | 0.99 |
| vm | 32 | 0.32 | 0.57 | 1.00 |

| backend | shape | S | all blocks | wide µs/block |
|---|---|---|---|---|
| native | fair | 2 | 3.57 | 3.2 |
| native | fair | 8 | 2.37 | 9.0 |
| native | fair | 32 | 0.98 | 67.7 |
| native | long | 2 | 0.24 | 71.7 |
| native | long | 8 | 0.91 | 123.7 |
| native | long | 32 | 0.71 | 518.0 |
| vm | fair | 2 | 2.23 | 6.8 |
| vm | fair | 8 | 1.21 | 14.7 |
| vm | fair | 32 | 1.24 | 109.9 |
| vm | long | 2 | 0.05 | 330.3 |
| vm | long | 8 | 0.27 | 422.8 |
| vm | long | 32 | 0.55 | 896.8 |

## SmallBank (bench_smallbank.velo)

T = S terminals running the OLTP-Bench mix (15% each, SendPayment 25%) on one `shared Dict[int, int]`, 1000 customers, 90% of the picks on the first 10. Committed transactions per second for each type (k/s, best of the trials) over the phase's wall time, so the columns follow the mix; `rolled back` (first trial) is the share of the issued transactions that rolled back (TransactSavings below zero, SendPayment short of funds). The program checks money conservation, the write-check rule and the balance snapshot exactly and exits 1 on a violation; how often a body re-ran is not visible to a velo program.

| backend | T | balance | deposit checking | transact savings | amalgamate | write check | send payment | total | rolled back |
|---|---|---|---|---|---|---|---|---|---|
| native | 1 | 523 | 523 | 315 | 524 | 525 | 360 | 2772 | 21% |
| native | 8 | 324 | 324 | 191 | 323 | 325 | 185 | 1674 | 23% |
| native | 16 | 211 | 211 | 121 | 210 | 211 | 105 | 1072 | 24% |
| vm | 1 | 72 | 71 | 45 | 72 | 73 | 57 | 392 | 19% |
| vm | 8 | 215 | 214 | 131 | 217 | 215 | 157 | 1151 | 20% |
| vm | 16 | 169 | 172 | 101 | 170 | 172 | 106 | 893 | 22% |
```

## bench_sodium

```
# sodium benchmark (report)

| Field | Value |
|---|---|
| Timestamp (UTC) | 2026-12-18T20:04:34Z |
| Timestamp (local) | 2026-12-18 22:04:34 +0200 |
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
| Load average (1/5/15m) | 6.10 3.38 2.62 |

Each row is one run of one operation's loop: its wall time alone
(process start excluded), the rate, and the process's peak
resident size. x25519: client sessions (one X25519 and one
BLAKE2b each); argon2: Argon2id derivations, 2 passes over 64 MiB;
aead: XChaCha20-Poly1305 over 64 KiB chunks, as MB/s.

| Contender | Operation | n | Trial | s | Rate | Peak MB |
|---|---|---|---|---|---|---|
| velo-native | x25519 | 4000 | 1 | 0.124 | 32258.1 /s | 2.8 |
| velo-vm | x25519 | 4000 | 1 | 0.124 | 32258.1 /s | 20.4 |
| py-pynacl | x25519 | 4000 | 1 | 0.087 | 45977.0 /s | 13.1 |
| velo-native | argon2 | 10 | 1 | 0.266 | 37.6 /s | 66.8 |
| velo-vm | argon2 | 10 | 1 | 0.256 | 39.1 /s | 83.1 |
| py-pynacl | argon2 | 10 | 1 | 0.262 | 38.2 /s | 77.0 |
| velo-native | aead | 4096 | 1 | 0.134 | 1910.4 MB/s | 3.5 |
| velo-vm | aead | 4096 | 1 | 0.134 | 1910.4 MB/s | 21.2 |
| py-pynacl | aead | 4096 | 1 | 0.139 | 1841.7 MB/s | 13.1 |
```

## bench_task_park

```
park/wake cycles : 200000
total            : 0.0176 s
per cycle        : 88.0 ns
```

## How to reproduce

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build build-rel -j8
tools/bench_report.sh --build-dir build-rel --out docs/reports/0.1.5/linux
```

Every bench binary above was run under `tools/memcap.sh`'s cage (8 GiB / 600s by default -- VELO_BENCH_REPORT_MEM_KB / VELO_BENCH_REPORT_TIMEOUT_S override it), matching this repo's "cage anything that runs generated or known-broken code" rule (bench_lang_eval compiles AND runs ~23 embedded domain.velo programs, both interpreted and natively-compiled).
