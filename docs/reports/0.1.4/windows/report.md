<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.4 benchmark report

| Field | Value |
|---|---|
| Timestamp (UTC) | 2026-12-02T05:35:59Z |
| Timestamp (local) | 2026-12-02 07:35:59 +0200 |
| Velo version | 0.1.4 |
| CPU | 11th Gen Intel(R) Core(TM) i7-11700 @ 2.50GHz (8 cores / 16 threads) |
| Cache | L1d 384 KiB (8 instances) / L2 4096 KiB (8 instances) / L3 16384 KiB (1 instance) |
| Memory | 15.6 GB |
| OS | Microsoft Windows 11 Home (build 26300, 10.0.26300) |
| Compiler | MSVC 19.52.37029.0 |
| libc | Universal CRT (MSVC runtime, dynamic) |
| Git hash | 1ce017285 (clean) |
| Git hash (full) | 1ce01728504ff0885ea5e69a0c835b5d327a45fc |
| Build type | Release (multi-config) |
| VELO_TENSOR_ACCEL | ON |
| VELO_HAVE_CBLAS | 1 |
| VELO_EXTERN (FFI) | ON |
| VELO_HAVE_SQLITE3 | 1 |
| CPU affinity | off |
| Load average (1/5/15m) | 1.60 (Windows: busy share x 16 threads, one sample; no load average) |
| Native C | cl /O2 /std:c11 (C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE) |
| Bench CPUs | unpinned |

## bench_bulk

```
into M=10000 N=1000 single          477.7 ns/key
into M=10000 N=1000 auto            275.8 ns/key
into M=10000 N=1000 attempt         237.7 ns/key
into M=10000 N=1000 merge_walk      248.6 ns/key
into M=10000 N=1000 rebuild         712.9 ns/key
into M=10000 N=20000 single          294.8 ns/key
into M=10000 N=20000 auto            160.2 ns/key
into M=10000 N=20000 attempt         183.6 ns/key
into M=10000 N=20000 merge_walk      151.8 ns/key
into M=10000 N=20000 rebuild         178.4 ns/key
sets M=20000 overlap=50% union      single           3.36 ms
sets M=20000 overlap=50% union      auto             1.43 ms
sets M=20000 overlap=50% union      attempt          2.62 ms
sets M=20000 overlap=50% union      merge_walk       1.41 ms
sets M=20000 overlap=50% union      rebuild          1.83 ms
sets M=20000 overlap=50% intersect  single           3.65 ms
sets M=20000 overlap=50% intersect  auto             1.26 ms
sets M=20000 overlap=50% intersect  attempt          2.56 ms
sets M=20000 overlap=50% intersect  rebuild          1.32 ms
sets M=20000 overlap=50% difference single           3.20 ms
sets M=20000 overlap=50% difference auto             1.24 ms
sets M=20000 overlap=50% difference attempt          2.35 ms
sets M=20000 overlap=50% difference rebuild          1.20 ms
into M=10000 N=500 single          288.7 ns/key
into M=10000 N=500 auto            231.2 ns/key
```

## bench_collections

```
hashmap  n=1000     insert    68.3   hit     8.1   miss     6.3   iterate     1.3   ns/op
hashmap  n=10000    insert    77.3   hit     9.7   miss     9.2   iterate     3.8   ns/op
hashmap  n=100000   insert   110.4   hit    11.8   miss    10.1   iterate     9.1   ns/op
hashmap  n=1000000  insert   171.6   hit    41.5   miss    38.8   iterate    17.0   ns/op
spsc     single-thread        push+pop     1.4 ns/pair
spsc     cross-thread (2 OS)  push+pop    12.2 ns/item
mailbox  ring (capacity 1024 ) push+pop     2.3 ns/pair
region    1 chunk(s) of 512 B   create+fill+destroy    94.4 ns/region
region    8 chunk(s) of 512 B   create+fill+destroy   442.0 ns/region
bench_collections: all results verified
```

## bench_lang_eval

```
domain.velo backend benchmark: bytecode VM vs native C
============================================================
bench method: 2 (docs/bench-method.md)
steady state: >= 200 ms per row and backend in 10 batches, 50 ms warm-up; median / min per run, cv = stddev/mean

---- engine phases (single core, 64 engine lives after 286 warm-up) ----
  boot: scheduler create                 median   131.35 us  min   127.20 us
  boot: cluster boot + worker attach     median     0.70 us  min     0.60 us
  run: queue + run one trivial task      median     0.80 us  min     0.70 us
  shutdown: settle + cluster join        median     0.30 us  min     0.30 us
  shutdown: scheduler destroy            median    20.30 us  min    20.10 us
  boot + shutdown (no run)               median   152.70 us  min   148.30 us

---- daemon mode: n/a (no daemon on Windows) ----

1. straight-line arithmetic (2000 statements/run, no loop/call)
  bytecode VM : median      19.62 us/run  min      18.80 us/run  cv   1.7%  (K=1127 x 10)  101924538 stmts/s
                (first check 12154.2 us; best of 7: check 3300.2 us, bytecode compile 1257.0 us)
  native C    : median       0.00 us/run  min       0.00 us/run  cv   1.6%  (K=10000000 x 10)  [K at its cap: the C compiler folded the work away]
                (process: start 12506.7 us, exit 3716.2 us; compile+link 750 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   n/a (work folded away)

2. compute  (nested loop L=100 => 10000 iters/run, sq() call each)
  bytecode VM : median     853.02 us/run  min     851.13 us/run  cv   0.1%  (K=40 x 10)  11723020 iters/s
                (first check 2643.0 us; best of 7: check 1225.0 us, bytecode compile 771.0 us)
  native C    : median      12.05 us/run  min      12.02 us/run  cv   0.6%  (K=2564 x 10)  829961477 iters/s
                (process: start 8229.5 us, exit 1885.8 us; compile+link 476 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  70.80x vs VM (medians)

3. run rate (trivial task: return 1) -- per-run floor, one engine life per run
  VM floor    : median     151.71 us/run  min     151.24 us/run  cv   0.3%  (K=144 x 10)
                (first check 490.8 us; best of 7: check 135.4 us, bytecode compile 112.9 us)
  native floor: median     161.77 us/run  min     160.76 us/run  cv   0.3%  (K=153 x 10)
                (process: start 4174.4 us, exit 1156.8 us; compile+link 300 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   0.94x vs VM (medians)

4. spawn/join (8 children/run; cooperative, single core)
  bytecode VM : median      13.66 us/run  min      13.29 us/run  cv   2.2%  (K=776 x 10)  585495 completions/s
                (first check 615.9 us; best of 7: check 171.5 us, bytecode compile 137.4 us)
  native C    : median       3.64 us/run  min       3.42 us/run  cv   4.3%  (K=6690 x 10)  2199659 completions/s
                (process: start 12002.6 us, exit 3771.5 us; compile+link 473 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   3.76x vs VM (medians)

5. ackermann ack(3,5) (recursion + if)
  bytecode VM : median    1927.66 us/run  min    1921.03 us/run  cv   0.2%  (K=16 x 10)
                (first check 1697.0 us; best of 7: check 452.6 us, bytecode compile 287.1 us)
  native C    : median      59.68 us/run  min      59.25 us/run  cv   0.4%  (K=438 x 10)
                (process: start 10746.4 us, exit 2928.3 us; compile+link 383 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  32.30x vs VM (medians)

6. bubblesort (mutable list, n=120)
  bytecode VM : median    1239.13 us/run  min    1237.11 us/run  cv   0.5%  (K=24 x 10)
                (first check 1120.5 us; best of 7: check 644.6 us, bytecode compile 453.1 us)
  native C    : median      29.63 us/run  min      29.52 us/run  cv   0.3%  (K=938 x 10)
                (process: start 11218.1 us, exit 3572.3 us; compile+link 506 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  41.81x vs VM (medians)

7. mandelbrot (float kernel, 48x32)
  bytecode VM : median    3057.26 us/run  min    3028.79 us/run  cv   4.7%  (K=8 x 10)
                (first check 1184.3 us; best of 7: check 258.8 us, bytecode compile 221.0 us)
  native C    : median      71.83 us/run  min      71.75 us/run  cv   0.1%  (K=334 x 10)
                (process: start 8492.5 us, exit 3033.2 us; compile+link 427 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  42.56x vs VM (medians)

8. n-queens (recursion + list mutation, n=9)
  bytecode VM : median   24349.80 us/run  min   24298.50 us/run  cv   1.6%  (K=1 x 10)
                (first check 1313.6 us; best of 7: check 529.6 us, bytecode compile 388.3 us)
  native C    : median     953.53 us/run  min     951.46 us/run  cv   0.8%  (K=38 x 10)
                (process: start 9903.0 us, exit 2814.1 us; compile+link 506 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  25.54x vs VM (medians)

9. binary trees (struct alloc, depth 13)
  bytecode VM : median    1929.13 us/run  min    1892.35 us/run  cv   1.0%  (K=10 x 10)
                (first check 1868.6 us; best of 7: check 179.1 us, bytecode compile 136.9 us)
  native C    : median     100.08 us/run  min      99.76 us/run  cv   0.3%  (K=310 x 10)
                (process: start 10186.2 us, exit 2866.8 us; compile+link 439 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  19.28x vs VM (medians)

10. comprehensions (list/set/dict comp over range(300))
  bytecode VM : median      59.34 us/run  min      59.24 us/run  cv   0.3%  (K=392 x 10)
                (first check 1139.4 us; best of 7: check 170.9 us, bytecode compile 150.2 us)
  native C    : median       6.53 us/run  min       6.46 us/run  cv   0.6%  (K=5872 x 10)
                (process: start 4979.1 us, exit 1431.2 us; compile+link 501 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   9.09x vs VM (medians)

11. list ops (append/index read+write/len, n=3000)
  bytecode VM : median     794.22 us/run  min     790.09 us/run  cv   0.3%  (K=21 x 10)
                (first check 605.0 us; best of 7: check 165.7 us, bytecode compile 153.7 us)
  native C    : median      14.81 us/run  min      14.76 us/run  cv   0.5%  (K=1660 x 10)
                (process: start 13280.1 us, exit 4244.6 us; compile+link 525 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  53.64x vs VM (medians)

12. dict ops (insert + lookup, n=400, hashed)
  bytecode VM : median      72.31 us/run  min      72.00 us/run  cv   0.4%  (K=73 x 10)
                (first check 1984.2 us; best of 7: check 197.4 us, bytecode compile 176.6 us)
  native C    : median       7.73 us/run  min       7.62 us/run  cv   1.4%  (K=4726 x 10)
                (process: start 5592.8 us, exit 1619.0 us; compile+link 511 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   9.36x vs VM (medians)

13. set ops (add + in, n=400, hashed)
  bytecode VM : median      88.81 us/run  min      88.60 us/run  cv   0.2%  (K=265 x 10)
                (first check 559.1 us; best of 7: check 169.6 us, bytecode compile 142.7 us)
  native C    : median       7.53 us/run  min       7.44 us/run  cv   0.6%  (K=4730 x 10)
                (process: start 5111.2 us, exit 1423.0 us; compile+link 441 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  11.79x vs VM (medians)

14. pattern matching (sum dispatch + literal/or/guard, 2000x)
  bytecode VM : median     919.86 us/run  min     914.87 us/run  cv   0.6%  (K=19 x 10)
                (first check 617.3 us; best of 7: check 198.1 us, bytecode compile 199.7 us)
  native C    : median      17.11 us/run  min      16.98 us/run  cv   0.6%  (K=1381 x 10)
                (process: start 13196.8 us, exit 3582.2 us; compile+link 453 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  53.77x vs VM (medians)

15. channels (producer/consumer, 500 send/recv)
  bytecode VM : median      68.90 us/run  min      68.76 us/run  cv   0.2%  (K=512 x 10)  7257079 send/recv/s
                (first check 2444.3 us; best of 7: check 720.8 us, bytecode compile 699.3 us)
  native C    : median      10.41 us/run  min      10.32 us/run  cv   0.8%  (K=2051 x 10)  48043925 send/recv/s
                (process: start 12902.7 us, exit 4321.0 us; compile+link 494 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   6.62x vs VM (medians)

16. strings (concat/str/len/startswith/upper, 500x)
  bytecode VM : median     216.23 us/run  min     215.79 us/run  cv   0.3%  (K=97 x 10)
                (first check 2142.8 us; best of 7: check 405.1 us, bytecode compile 435.1 us)
  native C    : median      33.93 us/run  min      33.60 us/run  cv   0.5%  (K=699 x 10)
                (process: start 9167.2 us, exit 3544.3 us; compile+link 472 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   6.37x vs VM (medians)

19. text classifier: train (logistic regression, 60 epochs)
  bytecode VM : median   52286.50 us/run  min   52092.10 us/run  cv   0.3%  (K=1 x 10)  1148 epoch/s
                (first check 81970.0 us; best of 7: check 12376.0 us, bytecode compile 18622.3 us)
  native C    : median   18623.95 us/run  min   18490.30 us/run  cv   0.9%  (K=1 x 10)  3222 epoch/s
                (process: start 9398.2 us, exit 2707.7 us; compile+link 1493 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   2.81x vs VM (medians)

20. text classifier: predict (single-message batches, 500x)
  bytecode VM : median   59272.75 us/run  min   57035.50 us/run  cv   1.6%  (K=1 x 10)  8436 prediction/s
                (first check 85039.9 us; best of 7: check 11141.1 us, bytecode compile 18643.6 us)
  native C    : median   20426.65 us/run  min   19792.60 us/run  cv   1.6%  (K=1 x 10)  24478 prediction/s
                (process: start 10329.9 us, exit 3353.9 us; compile+link 1368 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   2.90x vs VM (medians)

21. JSON parse (fixed document, 400x)
  bytecode VM : median   32791.20 us/run  min   32681.20 us/run  cv   0.5%  (K=1 x 10)  12198 parse/s
                (first check 25727.2 us; best of 7: check 5951.0 us, bytecode compile 5051.7 us)
  native C    : median    1671.03 us/run  min    1624.42 us/run  cv   2.3%  (K=18 x 10)  239374 parse/s
                (process: start 9369.4 us, exit 2875.3 us; compile+link 1004 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  19.62x vs VM (medians)

22. tensor matmul 64x64 F32 (pure-C kernel)
  bytecode VM : median    1341.54 us/run  min    1335.93 us/run  cv   0.3%  (K=9 x 10)
                (first check 776.3 us; best of 7: check 214.6 us, bytecode compile 198.8 us)
  native C    : median     397.93 us/run  min     396.64 us/run  cv   0.6%  (K=72 x 10)
                (process: start 8216.5 us, exit 2395.8 us; compile+link 495 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   3.37x vs VM (medians)

23. tensor matmul 64x64 F32 (CBLAS-accelerated kernel)
  bytecode VM : median    1063.21 us/run  min    1059.76 us/run  cv   0.4%  (K=17 x 10)
                (first check 651.1 us; best of 7: check 232.8 us, bytecode compile 203.7 us)
  native C    : median     123.52 us/run  min     122.73 us/run  cv   0.9%  (K=171 x 10)
                (process: start 10457.2 us, exit 3005.0 us; compile+link 507 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   8.61x vs VM (medians)

24. keyed: Set[K] hand-written __hash__/__eq__ (n=10k)
  bytecode VM : median   16498.35 us/run  min   16395.00 us/run  cv   0.3%  (K=1 x 10)
                (first check 1591.5 us; best of 7: check 519.0 us, bytecode compile 411.7 us)
  native C    : median     202.61 us/run  min     200.89 us/run  cv   0.7%  (K=113 x 10)
                (process: start 13686.6 us, exit 4034.4 us; compile+link 467 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  81.43x vs VM (medians)

25. keyed: Set[K] @derive[eq, hash] (n=10k)
  bytecode VM : median    3164.77 us/run  min    3146.67 us/run  cv   0.4%  (K=6 x 10)
                (first check 2343.5 us; best of 7: check 476.2 us, bytecode compile 478.1 us)
  native C    : median     552.63 us/run  min     544.91 us/run  cv   1.4%  (K=39 x 10)
                (process: start 8275.1 us, exit 2711.5 us; compile+link 497 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   5.73x vs VM (medians)

26. keyed: Set[int] baseline (n=10k)
  bytecode VM : median    1967.81 us/run  min    1962.39 us/run  cv   0.7%  (K=16 x 10)
                (first check 1444.5 us; best of 7: check 462.4 us, bytecode compile 467.7 us)
  native C    : median     358.73 us/run  min     356.90 us/run  cv   0.3%  (K=82 x 10)
                (process: start 9159.1 us, exit 2521.7 us; compile+link 545 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   5.49x vs VM (medians)

27. keyed: Dict[K, int] hand-written dunders (n=10k)
  bytecode VM : median   15883.95 us/run  min   15832.40 us/run  cv   0.3%  (K=1 x 10)
                (first check 638.0 us; best of 7: check 191.7 us, bytecode compile 177.2 us)
  native C    : median     297.21 us/run  min     293.70 us/run  cv   1.2%  (K=71 x 10)
                (process: start 9434.0 us, exit 3133.8 us; compile+link 495 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  53.44x vs VM (medians)

28. keyed: control -- K(i) built, Set[int] keyed by k.x (n=10k)
  bytecode VM : median    3056.51 us/run  min    3048.88 us/run  cv   0.8%  (K=4 x 10)
                (first check 745.5 us; best of 7: check 203.3 us, bytecode compile 187.9 us)
  native C    : median     551.23 us/run  min     547.75 us/run  cv   1.3%  (K=40 x 10)
                (process: start 12683.7 us, exit 3823.1 us; compile+link 519 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   5.54x vs VM (medians)

29. parallel for (CPU-bound, 2000 slots x 300-step LCG; single scheduler)
  bytecode VM : median   34387.35 us/run  min   33896.90 us/run  cv   1.1%  (K=1 x 10)  58161 slots/s
                (first check 1981.7 us; best of 7: check 426.0 us, bytecode compile 376.0 us)
  native C    : median    2908.53 us/run  min    2886.34 us/run  cv   0.4%  (K=12 x 10)  687632 slots/s
                (process: start 4073.9 us, exit 1178.7 us; compile+link 594 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  11.82x vs VM (medians)

30. spawn fan-out/join in a Domain (500 CPU-bound children; single scheduler)
  bytecode VM : median    7468.38 us/run  min    7362.55 us/run  cv   0.7%  (K=2 x 10)  66949 children/s
                (first check 617.3 us; best of 7: check 196.2 us, bytecode compile 196.6 us)
  native C    : median     754.23 us/run  min     746.05 us/run  cv   0.5%  (K=34 x 10)  662931 children/s
                (process: start 11654.8 us, exit 3131.7 us; compile+link 513 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   9.90x vs VM (medians)

31. keyed: Dict[int, int] baseline (n=10k)
  bytecode VM : median    1785.39 us/run  min    1778.22 us/run  cv   1.3%  (K=4 x 10)
                (first check 592.5 us; best of 7: check 151.7 us, bytecode compile 141.5 us)
  native C    : median     383.42 us/run  min     380.81 us/run  cv   0.7%  (K=72 x 10)
                (process: start 13853.6 us, exit 4335.1 us; compile+link 473 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   4.66x vs VM (medians)

32. hot int loop (2M iterations: (s + i*3) % 1000003)
  bytecode VM : median   78093.05 us/run  min   77912.10 us/run  cv   3.4%  (K=1 x 10)  25610474 iters/s
                (first check 526.2 us; best of 7: check 165.1 us, bytecode compile 120.6 us)
  native C    : median    6213.40 us/run  min    6144.20 us/run  cv   0.4%  (K=1 x 10)  321884958 iters/s
                (process: start 12415.8 us, exit 3928.8 us; compile+link 408 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  12.57x vs VM (medians)

33. hot float loop (2M iterations: recurrence + compare + accumulate)
  bytecode VM : median  105860.65 us/run  min  105406.40 us/run  cv   0.4%  (K=1 x 10)  18892761 iters/s
                (first check 1972.2 us; best of 7: check 411.9 us, bytecode compile 385.0 us)
  native C    : median    4133.74 us/run  min    4131.04 us/run  cv   0.1%  (K=5 x 10)  483823366 iters/s
                (process: start 10166.7 us, exit 3235.6 us; compile+link 394 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  25.61x vs VM (medians)

---- size scaling: collections, ns per op (flat = O(1), ~10x per decade = linear) ----

S1. List[int]: append, index read, index write, iterate, slice
  n=1000     VM       74.4 ns/op   native       57.3 ns/op   (1.30x)
  n=10000    VM      173.5 ns/op   native        6.6 ns/op   (26.34x)
  n=100000   VM       70.0 ns/op   native       13.0 ns/op   (5.40x)
  n=1000000  VM       67.6 ns/op   native        5.7 ns/op   (11.89x)

S2. Set[int]: add, lookup (`in`)
  n=1000     VM      425.7 ns/op   native      177.8 ns/op   (2.39x)
  n=10000    VM      338.2 ns/op   native      137.2 ns/op   (2.47x)
  n=100000   VM      230.6 ns/op   native       58.0 ns/op   (3.98x)

S3. Dict[int, int]: set, get, `in`
  n=1000     VM      295.3 ns/op   native      125.1 ns/op   (2.36x)
  n=10000    VM      226.4 ns/op   native       92.6 ns/op   (2.45x)
  n=100000   VM      161.6 ns/op   native       28.2 ns/op   (5.73x)

S4. Dict[str, int]: set, get, `in` (key built by str(i))
  n=1000     VM      644.1 ns/op   native      268.4 ns/op   (2.40x)
  n=10000    VM      392.6 ns/op   native      159.3 ns/op   (2.46x)
  n=100000   VM      312.2 ns/op   native       94.3 ns/op   (3.31x)

S5. str: concat in a loop, split, join
  n=1000     VM      239.3 ns/op   native      113.1 ns/op   (2.12x)
  n=10000    VM      208.3 ns/op   native      104.6 ns/op   (1.99x)
  n=100000   VM      131.2 ns/op   native       63.9 ns/op   (2.06x)

34. JSON encode via to_json() + serialize (order, 400x)
  bytecode VM : median   52604.05 us/run  min   52350.20 us/run  cv   0.3%  (K=1 x 10)  7604 encode/s
                (first check 10189.0 us; best of 7: check 7628.2 us, bytecode compile 6287.0 us)
  native C    : median   10368.20 us/run  min   10232.20 us/run  cv   0.8%  (K=1 x 10)  38580 encode/s
                (process: start 15176.0 us, exit 4534.4 us; compile+link 987 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   5.07x vs VM (medians)

35. JSON encode via json.encode, the writer path (order, 400x)
  bytecode VM : median   21753.95 us/run  min   21588.80 us/run  cv   0.4%  (K=1 x 10)  18387 encode/s
                (first check 13331.2 us; best of 7: check 7530.8 us, bytecode compile 6288.4 us)
  native C    : median    6168.05 us/run  min    6125.60 us/run  cv   0.5%  (K=1 x 10)  64850 encode/s
                (process: start 11134.5 us, exit 3614.8 us; compile+link 963 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   3.53x vs VM (medians)

36. HTML build + render (10k-row table)
  bytecode VM : median  233701.20 us/run  min  232789.60 us/run  cv   0.3%  (K=1 x 10)  42790 rows/s
                (first check 10589.2 us; best of 7: check 7395.4 us, bytecode compile 5302.9 us)
  native C    : median   28645.75 us/run  min   28405.80 us/run  cv   0.7%  (K=1 x 10)  349092 rows/s
                (process: start 12467.8 us, exit 3421.1 us; compile+link 866 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   8.16x vs VM (medians)

37. HTML 2000 cards, builder chain
  bytecode VM : median  101547.00 us/run  min  100921.30 us/run  cv   0.3%  (K=1 x 10)  19695 cards/s
                (first check 9149.6 us; best of 7: check 7478.7 us, bytecode compile 5479.9 us)
  native C    : median   10483.75 us/run  min    9992.30 us/run  cv   2.5%  (K=1 x 10)  190771 cards/s
                (process: start 13228.5 us, exit 3768.3 us; compile+link 850 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   9.69x vs VM (medians)

38. HTML 2000 cards, @template
  bytecode VM : median  108120.30 us/run  min  107629.50 us/run  cv   0.4%  (K=1 x 10)  18498 cards/s
                (first check 58114.4 us; best of 7: check 15929.3 us, bytecode compile 27586.4 us)
  native C    : median   11334.30 us/run  min   10991.10 us/run  cv   2.3%  (K=1 x 10)  176456 cards/s
                (process: start 14555.5 us, exit 4483.6 us; compile+link 813 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   9.54x vs VM (medians)

---- floor-amortized (per-kernel compute, engine floor divided out) ----

A1. integer hash (100-step LCG x repeat)  (3000 kernels per run)
  bytecode VM : median      4.044 us/kernel  min      4.000 us/kernel  cv   3.0%  (K=1 x 10)
                (first check 1040.9 us; best of 7: check 279.3 us, bytecode compile 284.3 us)
  native C    : median      0.371 us/kernel  min      0.371 us/kernel  cv   0.0%  (K=22 x 10)
                (process: start 7549.7 us, exit 2390.5 us; compile+link 432 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  10.90x vs VM (medians)

A2. recursion (fibonacci x repeat)  (1000 kernels per run)
  bytecode VM : median    214.407 us/kernel  min    211.834 us/kernel  cv   0.7%  (K=1 x 10)
                (first check 1349.2 us; best of 7: check 381.8 us, bytecode compile 347.8 us)
  native C    : median     12.324 us/kernel  min     12.308 us/kernel  cv   0.1%  (K=1 x 10)
                (process: start 12314.6 us, exit 3116.7 us; compile+link 422 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  17.40x vs VM (medians)

A3. float kernel (mandelbrot escape x repeat)  (3000 kernels per run)
  bytecode VM : median      7.419 us/kernel  min      7.394 us/kernel  cv   0.2%  (K=1 x 10)
                (first check 2035.3 us; best of 7: check 370.3 us, bytecode compile 322.2 us)
  native C    : median      0.227 us/kernel  min      0.227 us/kernel  cv   0.1%  (K=35 x 10)
                (process: start 11916.7 us, exit 3554.2 us; compile+link 450 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  32.65x vs VM (medians)

A4. list build+sum (50-element x repeat)  (2000 kernels per run)
  bytecode VM : median      9.110 us/kernel  min      9.086 us/kernel  cv   0.1%  (K=1 x 10)
                (first check 1836.0 us; best of 7: check 176.3 us, bytecode compile 176.6 us)
  native C    : median      0.172 us/kernel  min      0.169 us/kernel  cv   1.2%  (K=61 x 10)
                (process: start 11609.5 us, exit 2936.8 us; compile+link 466 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  52.83x vs VM (medians)

note: a steady figure is one call of the program's bench_main inside a running engine; the engine's boot and shutdown are the phases above, row 3 is one whole engine life per run.
      first check is one sample of a fresh AST; the rest are the best of 7, later checks re-reading it. Loading is untimed.
```

## bench_multicore

```
bench_multicore: 16 logical CPUs, sweep up to 16 schedulers, scale 100%, cpu affinity off
---- paired: every scheduler shares the cluster sync pair ----
yield       n=1  32768 tasks x 20          0.9707 s     0.675 Mops/s  speedup  1.00x
yield       n=2  32768 tasks x 20          0.4786 s     1.369 Mops/s  speedup  2.03x
yield       n=4  32768 tasks x 20          0.2411 s     2.718 Mops/s  speedup  4.03x
yield       n=8  32768 tasks x 20          0.1223 s     5.361 Mops/s  speedup  7.94x
yield       n=16 32768 tasks x 20          0.0638 s    10.276 Mops/s  speedup 15.22x
spawn       n=1  1048575 nodes             0.5040 s     2.080 Mops/s  speedup  1.00x
spawn       n=2  1048575 nodes             0.3395 s     3.088 Mops/s  speedup  1.48x
spawn       n=4  1048575 nodes             0.1895 s     5.534 Mops/s  speedup  2.66x
spawn       n=8  1048575 nodes             0.0996 s    10.524 Mops/s  speedup  5.06x
spawn       n=16 1048575 nodes             0.0622 s    16.863 Mops/s  speedup  8.11x
pingpong    n=1  1 pair x 50000 rt         0.0153 s     6.544 Mops/s  speedup  1.00x  rt latency     306 ns (local mailbox, no bus)
pingpong    n=2  1 pair x 50000 rt         0.4775 s     0.209 Mops/s  speedup  0.03x  rt latency    9551 ns (via bus)
pingpong    n=4  2 pairs x 50000 rt        0.4984 s     0.401 Mops/s  speedup  0.06x  rt latency    9969 ns (via bus)
pingpong    n=8  4 pairs x 50000 rt        0.4284 s     0.934 Mops/s  speedup  0.14x  rt latency    8568 ns (via bus)
pingpong    n=16 8 pairs x 50000 rt        0.3754 s     2.131 Mops/s  speedup  0.33x  rt latency    7508 ns (via bus)
imbalance   n=1  200000 tasks, steal on    0.5435 s     0.368 Mops/s  speedup  1.00x
imbalance   n=2  200000 tasks, steal on    0.2888 s     0.693 Mops/s  speedup  1.88x  steal off 0.5525 s (on/off 1.91x)
imbalance   n=4  200000 tasks, steal on    0.1476 s     1.355 Mops/s  speedup  3.68x  steal off 0.5465 s (on/off 3.70x)
imbalance   n=8  200000 tasks, steal on    0.0768 s     2.605 Mops/s  speedup  7.08x  steal off 0.5434 s (on/off 7.08x)
imbalance   n=16 200000 tasks, steal on    0.0818 s     2.446 Mops/s  speedup  6.65x  steal off 0.5434 s (on/off 6.65x)
---- unpaired (/u): no sync pair, the velo driver's ordinary cores; an idle core parks passive in a termination group ----
yield/u     n=1  32768 tasks x 20          0.9481 s     0.691 Mops/s  speedup  1.00x  vs paired  1.02x  idled-out 0/1
yield/u     n=2  32768 tasks x 20          0.4816 s     1.361 Mops/s  speedup  1.97x  vs paired  0.99x  idled-out 0/2
yield/u     n=4  32768 tasks x 20          0.2431 s     2.695 Mops/s  speedup  3.90x  vs paired  0.99x  idled-out 0/4
yield/u     n=8  32768 tasks x 20          0.1215 s     5.395 Mops/s  speedup  7.81x  vs paired  1.01x  idled-out 0/8
yield/u     n=16 32768 tasks x 20          0.0630 s    10.404 Mops/s  speedup 15.05x  vs paired  1.01x  idled-out 0/16
spawn/u     n=1  1048575 nodes             0.4947 s     2.119 Mops/s  speedup  1.00x  vs paired  1.02x  idled-out 0/1
spawn/u     n=2  1048575 nodes             0.5085 s     2.062 Mops/s  speedup  0.97x  vs paired  0.67x  idled-out 0/2
spawn/u     n=4  1048575 nodes             0.1878 s     5.584 Mops/s  speedup  2.63x  vs paired  1.01x  idled-out 0/4
spawn/u     n=8  1048575 nodes             0.0987 s    10.627 Mops/s  speedup  5.01x  vs paired  1.01x  idled-out 0/8
spawn/u     n=16 1048575 nodes             0.0612 s    17.131 Mops/s  speedup  8.08x  vs paired  1.02x  idled-out 0/16
pingpong/u  n=1  1 pair x 50000 rt         0.0151 s     6.618 Mops/s  speedup  1.00x  vs paired  1.01x  rt latency     302 ns (local mailbox, no bus)
pingpong/u  n=2  1 pair x 50000 rt         0.5360 s     0.187 Mops/s  speedup  0.03x  vs paired  0.89x  rt latency   10720 ns (via bus)
pingpong/u  n=4  2 pairs x 50000 rt        0.3899 s     0.513 Mops/s  speedup  0.08x  vs paired  1.28x  rt latency    7798 ns (via bus)
pingpong/u  n=8  4 pairs x 50000 rt        0.4198 s     0.953 Mops/s  speedup  0.14x  vs paired  1.02x  rt latency    8396 ns (via bus)
pingpong/u  n=16 8 pairs x 50000 rt        0.3824 s     2.092 Mops/s  speedup  0.32x  vs paired  0.98x  rt latency    7648 ns (via bus)
imbalance/u n=1  200000 tasks, steal on    0.5450 s     0.367 Mops/s  speedup  1.00x  vs paired  1.00x
imbalance/u n=2  200000 tasks, steal on    0.2824 s     0.708 Mops/s  speedup  1.93x  vs paired  1.02x  steal off 0.5468 s (on/off 1.94x) idled-out 0/2
imbalance/u n=4  200000 tasks, steal on    0.1460 s     1.370 Mops/s  speedup  3.73x  vs paired  1.01x  steal off 0.5514 s (on/off 3.78x) idled-out 0/4
imbalance/u n=8  200000 tasks, steal on    0.0755 s     2.648 Mops/s  speedup  7.22x  vs paired  1.02x  steal off 0.5434 s (on/off 7.20x) idled-out 0/8
imbalance/u n=16 200000 tasks, steal on    0.0748 s     2.673 Mops/s  speedup  7.28x  vs paired  1.09x  steal off 0.5436 s (on/off 7.26x) idled-out 0/16
bench_multicore: all results verified
```

## bench_ptrie

```
ptrie benchmark (WIDTH=6)  N=500000 keys  M=1000000 churn ops  (bare thread)
------------------------------------------------------------
insert  :   373.1 ns/op        2.68 M/s   (with GC)   ~31 live bytes/key
find hit :    89.8 ns/find     11.13 M/s
find miss:    44.4 ns/find     22.53 M/s
walk    :    10.1 ns/entry    99.02 M/s
replace :   450.0 ns/op        2.22 M/s   (with GC; reclaim is 89.7 ns/op of that)
reclaim : 22947.9 ns/call    over 3907 calls, steady pending ~1328 nodes
insert  :   662.2 ns/op        1.51 M/s   (compute only, no GC)
------------------------------------------------------------
allocation traffic (malloc+free of 48-byte node blocks):
  2 pairs/op :    55.5 ns/op
  4 pairs/op :   110.2 ns/op
  6 pairs/op :   177.1 ns/op
  8 pairs/op :   226.3 ns/op
  (a build/replace path-copies ~4 nodes for N=500000; compare to replace ns/op above)
------------------------------------------------------------
interpretation (is Phase 4 warranted?):
  - reclamation is 20% of write cost (freeing scattered nodes);
    an arena with bulk reset is where Phase 4 would help writes.
  - live overhead ~31 bytes/key -> memory is NOT a concern,
    so compaction for footprint is not justified.
  - reads allocate nothing; their cost is cache misses per level,
    addressed by a wider WIDTH (fewer levels), not the allocator.
```

## bench_ptrie_append_off -- not run (takes its sizes as arguments; its own gate runs it)

## bench_ptrie_append_on -- not run (takes its sizes as arguments; its own gate runs it)

## bench_ptrie_attempts

```
bench_ptrie_attempts: scale 100%, up to 8 writers
bench_ptrie_attempts: load1 n/a at start
one attempt = `body` reads + one increment of a shared counter; a re-run takes the commit gate
  body   W   commits    holds hold-mean-ns  hold-max-ns   reruns/c   limbo-pk  commits/s
     1   1     20000        0            0            0      0.000         64    2760524
     1   2     40000    35906          342         7900      0.898        512    2163074
     1   4     80000    79745          387         5300      0.997        128    2022091
     1   8    160000   154609          451        97400      0.966       2158    1774938
    64   1      4000        0            0            0      0.000         64     365380
    64   2      8000     7945         2699        11600      0.993        128     298076
    64   4     16000    15949         2795        12300      0.997        114     336462
    64   8     32000    31697         3269       189100      0.991        256     292749
 10000   1       100        0            0            0      0.000         64       4579
 10000   2       200      199       211675       289000      0.995        128       4010
 10000   4       400      399       215962       873600      0.998        128       4405
 10000   8       800      798       252282       558600      0.998        124       3925
bench_ptrie_attempts: load1 n/a at end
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

== str keys, unseeded FNV (N=1000): 1 tries, 1000 keys, 423 nodes, 28.9 node B/key, 3.36 children/node
   sparse (1-2 children) 27.9%   dense (missing <= 2) 0.0%   leaf nodes 0.0%
   children  1:0.0% 2:27.9% 3-4:66.2% 5-8:4.7% 9-16:1.2% 17-32:0.0% 33-64:0.0%
   prefix len 0:97.9% 1:2.1%
   no prefix 97.9%, all-zero prefix 0.9% of nodes
   full 0, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 0 dense + 118 list nodes, saves 3.3%
   (a) L1 expanded child: 102 parents fold 289 children, saves 21.2% (largest parent 216 B)
   (a) L2 inline pair: 75 parents fold 104 children, saves 9.5% (largest parent 160 B)
   inline: 1000 keys (100.0%) in 340 nodes
   node bytes: headers 23.4% (6.77 B/key), datamap 9.4% (2.72), inline entries 55.4% (16.00), child pointers 11.7% (3.38),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 32.70 B/key (+13.3%: a header-free region saves 11.7% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 27.47 B/key (-4.8% vs node B/key); with a 12-byte header too 26.88 B/key (-6.9% vs node B/key, 0 of 423 nodes wide)
   (d) 4-byte child words: 422 words, saves 5.8%
   (e) variable-width child offsets: 127 nodes, saves 6.7% (no width tag counted)
      width 2B:0.8% 3B:59.1% 4B:40.2%
   (f) inline key suffix: 1000 entries in 340 nodes, saves 10.1% (no width tag counted)
      key bytes 5B:87.1% 6B:12.9%
   (f) padded: suffixes padded to a word: saves 5.3%
   (f) dynamic: per-node suffix width, padded: saves 5.3%
      width 5B:90.6% 6B:9.4%
   (kb) buckets of 2..2 keys: 104 buckets hold 208 keys (20.8%), net saves 5.8% of node + bucket bytes (1.66 B/key; lost 0.0%)
      tag bytes 6B:100.0%
   (kb) buckets of 2..4 keys: 295 buckets hold 924 keys (92.4%), net saves 20.5% of node + bucket bytes (5.90 B/key; lost 0.0%)
      tag bytes 6B:100.0%
   (kb) buckets of 2..8 keys: 287 buckets hold 932 keys (93.2%), net saves 22.0% of node + bucket bytes (6.34 B/key; lost 0.0%)
      tag bytes 6B:100.0%
   (kb) buckets of 2..16 keys: 109 buckets hold 999 keys (99.9%), net saves 41.9% of node + bucket bytes (12.10 B/key; lost 0.0%)
      tag bytes 6B:98.2% 7B:1.8%

== str keys, unseeded FNV (N=1000000): 1 tries, 1000000 keys, 346020 nodes, 26.9 node B/key, 3.89 children/node
   sparse (1-2 children) 31.0%   dense (missing <= 2) 0.0%   leaf nodes 0.0%
   children  1:0.0% 2:31.0% 3-4:56.5% 5-8:8.0% 9-16:3.9% 17-32:0.3% 33-64:0.3%
   prefix len 0:99.8% 1:0.2%
   no prefix 99.8%, all-zero prefix 0.1% of nodes
   full 20, missing-1 11, missing-2 21
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 52 dense + 107138 list nodes, saves 3.2%
   (a) L1 expanded child: 52164 parents fold 282804 children, saves 23.7% (largest parent 1496 B)
   (a) L2 inline pair: 45144 parents fold 106400 children, saves 11.3% (largest parent 616 B)
   inline: 1000000 keys (100.0%) in 324706 nodes
   node bytes: headers 20.6% (5.54 B/key), datamap 9.7% (2.60), inline entries 59.5% (16.00), child pointers 10.3% (2.77),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 29.88 B/key (+11.1%: a header-free region saves 10.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 25.63 B/key (-4.7% vs node B/key); with a 12-byte header too 25.40 B/key (-5.6% vs node B/key, 0 of 346020 nodes wide)
   (d) 4-byte child words: 346019 words, saves 5.1%
   (e) variable-width child offsets: 53200 nodes, saves 5.3% (no width tag counted)
      width 1B:0.0% 2B:2.2% 3B:21.2% 4B:76.6%
   (f) inline key suffix: 1000000 entries in 324706 nodes, saves 10.9% (no width tag counted)
      key bytes 3B:0.0% 4B:0.4% 5B:89.9% 6B:9.7%
   (f) padded: suffixes padded to a word: saves 6.0%
   (f) dynamic: per-node suffix width, padded: saves 6.4%
      width 3B:0.0% 4B:6.0% 5B:86.6% 6B:7.3%
   (kb) buckets of 2..2 keys: 106400 buckets hold 212800 keys (21.3%), net saves 6.3% of node + bucket bytes (1.70 B/key; lost 0.0%)
      tag bytes 5B:1.4% 6B:98.6%
   (kb) buckets of 2..4 keys: 283321 buckets hold 873235 keys (87.3%), net saves 20.7% of node + bucket bytes (5.58 B/key; lost 0.0%)
      tag bytes 5B:0.5% 6B:99.5%
   (kb) buckets of 2..8 keys: 291144 buckets hold 931431 keys (93.1%), net saves 21.9% of node + bucket bytes (5.88 B/key; lost 0.0%)
      tag bytes 5B:0.1% 6B:99.9%
   (kb) buckets of 2..16 keys: 246742 buckets hold 949198 keys (94.9%), net saves 27.1% of node + bucket bytes (7.30 B/key; lost 0.0%)
      tag bytes 5B:0.1% 6B:99.9%

== str keys, shared Dict path (N=1000000): 1 tries, 1000000 keys, 168497 nodes, 21.4 node B/key, 6.93 children/node
   sparse (1-2 children) 56.0%   dense (missing <= 2) 0.6%   leaf nodes 0.0%
   children  1:0.0% 2:56.0% 3-4:4.6% 5-8:2.0% 9-16:29.7% 17-32:7.2% 33-64:0.6%
   prefix len 0:99.1% 1:0.8% 2:0.0%
   no prefix 99.1%, all-zero prefix 0.0% of nodes
   full 1041, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 1041 dense + 94307 list nodes, saves 3.6%
   (a) L1 expanded child: 51867 parents fold 100133 children, saves 9.3% (largest parent 664 B)
   (a) L2 inline pair: 50402 parents fold 93975 children, saves 12.2% (largest parent 592 B)
   inline: 1000000 keys (100.0%) in 167456 nodes
   node bytes: headers 12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 22.99 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.84 B/key (-2.6% vs node B/key); with a 12-byte header too 20.58 B/key (-3.7% vs node B/key, 0 of 168497 nodes wide)
   (d) 4-byte child words: 168496 words, saves 3.2%
   (e) variable-width child offsets: 53266 nodes, saves 3.3% (no width tag counted)
      width 1B:0.0% 2B:0.1% 3B:28.1% 4B:71.8%
   (f) inline key suffix: 1000000 entries in 167456 nodes, saves 10.4% (no width tag counted)
      key bytes 3B:0.0% 4B:1.1% 5B:59.8% 6B:39.1%
   (f) padded: suffixes padded to a word: saves 6.8%
   (f) dynamic: per-node suffix width, padded: saves 6.8%
      width 3B:0.0% 4B:1.3% 5B:59.6% 6B:39.1%
   (kb) buckets of 2..2 keys: 93975 buckets hold 187950 keys (18.8%), net saves 7.0% of node + bucket bytes (1.50 B/key; lost 0.0%)
      tag bytes 4B:0.0% 5B:6.6% 6B:93.3%
   (kb) buckets of 2..4 keys: 101580 buckets hold 211610 keys (21.2%), net saves 7.7% of node + bucket bytes (1.64 B/key; lost 0.0%)
      tag bytes 5B:5.9% 6B:94.1%
   (kb) buckets of 2..8 keys: 102891 buckets hold 224935 keys (22.5%), net saves 8.0% of node + bucket bytes (1.71 B/key; lost 0.0%)
      tag bytes 5B:5.8% 6B:94.2%
   (kb) buckets of 2..16 keys: 97122 buckets hold 658054 keys (65.8%), net saves 18.8% of node + bucket bytes (4.01 B/key; lost 0.0%)
      tag bytes 5B:3.3% 6B:96.7%

== json dom (N=1000000): 250001 tries, 1094128 keys, 375994 nodes, 22.6 node B/key, 3.25 children/node
   sparse (1-2 children) 38.7%   dense (missing <= 2) 0.3%   leaf nodes 16.9%
   children  1:2.7% 2:36.0% 3-4:55.5% 5-8:5.5% 9-16:0.0% 17-32:0.0% 33-64:0.3%
   prefix len 0:66.8% 1:16.6% 8:0.0% 10:16.6%
   no prefix 66.8%, all-zero prefix 0.0% of nodes
   full 991, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 991 dense + 125000 list nodes, saves 4.1%
   (a) L1 expanded child: 62500 parents fold 125000 children, saves 10.1% (largest parent 160 B)
   (a) L2 inline pair: 62500 parents fold 62500 children, saves 6.1% (largest parent 104 B)
   inline: 812500 keys (74.3%) in 312500 nodes
   node bytes: headers 24.3% (5.50 B/key), datamap 10.1% (2.28), inline entries 52.5% (11.88), child pointers 4.1% (0.92),
      deepest entries 9.1% (2.06), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 25.63 B/key (+13.2%: a header-free region saves 11.6% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 22.18 B/key (-2.0% vs node B/key); with a 12-byte header too 22.64 B/key (-0.0% vs node B/key, 62501 of 375994 nodes wide)
   (d) 4-byte child words: 125993 words, saves 2.0%
   (e) variable-width child offsets: 62517 nodes, saves 2.2% (no width tag counted)
      width 2B:0.0% 3B:24.6% 4B:75.4%
   (f) inline key suffix: 812500 entries in 312500 nodes, saves 1.8% (no width tag counted)
      key bytes 7B:60.0% 8B:40.0%
   (f) padded: suffixes padded to a word: saves 0.0%
   (f) dynamic: per-node suffix width, padded: saves 0.0%
      width 7B:60.0% 8B:40.0%
   (kb) buckets of 2..2 keys: 135287 buckets hold 270574 keys (24.7%), net saves 7.7% of node + bucket bytes (1.75 B/key; lost 0.3%)
      tag bytes 8B:100.0%
   (kb) buckets of 2..4 keys: 281333 buckets hold 781730 keys (71.4%), net saves 14.1% of node + bucket bytes (3.20 B/key; lost 2.0%)
      tag bytes 8B:100.0%
   (kb) buckets of 2..8 keys: 239673 buckets hold 1021301 keys (93.3%), net saves 23.2% of node + bucket bytes (5.25 B/key; lost 5.1%)
      tag bytes 8B:100.0%
   (kb) buckets of 2..16 keys: 239673 buckets hold 1021301 keys (93.3%), net saves 23.2% of node + bucket bytes (5.25 B/key; lost 5.1%)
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
      width 3B:0.7% 4B:99.3%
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
   (e) variable-width child offsets: 46082 nodes, saves 4.4% (no width tag counted)
      width 2B:0.0% 3B:15.7% 4B:84.2%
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
      width 1B:0.1% 2B:0.4% 3B:6.4% 4B:93.2%
   (f) inline key suffix: n/a for 593744 keyed nodes (the stored word is the key; its path, the hash, is not stored)
   (kb) buckets of 2..2 keys: 500000 buckets hold 1000000 keys (100.0%), net saves 26.0% of node + bucket bytes (12.01 B/key; lost 0.0%)
      tag bytes 3B:0.0% 4B:0.2% 5B:11.0% 6B:88.8%
   (kb) buckets of 2..4 keys: 472713 buckets hold 1000000 keys (100.0%), net saves 28.8% of node + bucket bytes (13.31 B/key; lost 0.0%)
      tag bytes 5B:0.7% 6B:99.3%
   (kb) buckets of 2..8 keys: 452932 buckets hold 1000000 keys (100.0%), net saves 30.1% of node + bucket bytes (13.91 B/key; lost 0.0%)
      tag bytes 5B:0.0% 6B:100.0%
   (kb) buckets of 2..16 keys: 271245 buckets hold 1000000 keys (100.0%), net saves 39.8% of node + bucket bytes (18.40 B/key; lost 0.0%)
      tag bytes 6B:100.0%

== keyed str, shared Dict (N=1000): 1 tries, 1000 keys, 277 nodes, 24.8 node B/key, 4.61 children/node
   sparse (1-2 children) 68.2%   dense (missing <= 2) 0.4%   leaf nodes 0.0%
   children  1:0.0% 2:68.2% 3-4:24.5% 5-8:1.1% 9-16:0.4% 17-32:0.7% 33-64:5.1%
   prefix len 0:100.0%
   no prefix 100.0%, all-zero prefix 0.0% of nodes
   full 1, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 1 dense + 189 list nodes, saves 6.1%
   (a) L1 expanded child: 18 parents fold 255 children, saves 24.1% (largest parent 1536 B)
   (a) L2 inline pair: 18 parents fold 188 children, saves 23.6% (largest parent 1080 B)
   inline: 1000 keys (100.0%) in 276 nodes
   node bytes: headers 17.8% (4.43 B/key), datamap 8.9% (2.21), inline entries 64.4% (16.00), child pointers 8.9% (2.21),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 27.14 B/key (+9.2%: a header-free region saves 8.4% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 23.78 B/key (-4.3% vs node B/key); with a 12-byte header too 23.71 B/key (-4.6% vs node B/key, 0 of 277 nodes wide)
   (d) 4-byte child words: 276 words, saves 4.4%
   (e) variable-width child offsets: 19 nodes, saves 4.4% (no width tag counted)
      width 4B:100.0%
   (f) inline key suffix: n/a for 277 keyed nodes (the stored word is the key; its path, the hash, is not stored)
   (kb) buckets of 2..2 keys: 188 buckets hold 376 keys (37.6%), net saves 6.1% of node + bucket bytes (1.50 B/key; lost 0.0%)
      tag bytes 1B:100.0%
   (kb) buckets of 2..4 keys: 255 buckets hold 598 keys (59.8%), net saves 8.5% of node + bucket bytes (2.10 B/key; lost 0.0%)
      tag bytes 1B:99.2% 2B:0.8%
   (kb) buckets of 2..8 keys: 258 buckets hold 613 keys (61.3%), net saves 8.6% of node + bucket bytes (2.13 B/key; lost 0.0%)
      tag bytes 1B:99.2% 2B:0.8%
   (kb) buckets of 2..16 keys: 258 buckets hold 613 keys (61.3%), net saves 8.6% of node + bucket bytes (2.13 B/key; lost 0.0%)
      tag bytes 1B:99.2% 2B:0.8%

== keyed str, shared Dict (N=1000000): 1 tries, 1000000 keys, 168497 nodes, 21.4 node B/key, 6.93 children/node
   sparse (1-2 children) 56.0%   dense (missing <= 2) 0.6%   leaf nodes 0.0%
   children  1:0.0% 2:56.0% 3-4:4.6% 5-8:2.0% 9-16:29.7% 17-32:7.2% 33-64:0.6%
   prefix len 0:99.1% 1:0.8% 2:0.0%
   no prefix 99.1%, all-zero prefix 0.0% of nodes
   full 1041, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 1041 dense + 94307 list nodes, saves 3.6%
   (a) L1 expanded child: 51867 parents fold 100133 children, saves 9.3% (largest parent 664 B)
   (a) L2 inline pair: 50402 parents fold 93975 children, saves 12.2% (largest parent 592 B)
   inline: 1000000 keys (100.0%) in 167456 nodes
   node bytes: headers 12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 22.99 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.84 B/key (-2.6% vs node B/key); with a 12-byte header too 20.58 B/key (-3.7% vs node B/key, 0 of 168497 nodes wide)
   (d) 4-byte child words: 168496 words, saves 3.2%
   (e) variable-width child offsets: 53266 nodes, saves 3.2% (no width tag counted)
      width 1B:0.0% 2B:0.1% 3B:23.0% 4B:76.9%
   (f) inline key suffix: n/a for 168497 keyed nodes (the stored word is the key; its path, the hash, is not stored)
   (kb) buckets of 2..2 keys: 93975 buckets hold 187950 keys (18.8%), net saves 3.5% of node + bucket bytes (0.75 B/key; lost 0.0%)
      tag bytes 1B:99.6% 2B:0.4% 3B:0.0%
   (kb) buckets of 2..4 keys: 101580 buckets hold 211610 keys (21.2%), net saves 3.9% of node + bucket bytes (0.82 B/key; lost 0.0%)
      tag bytes 1B:99.5% 2B:0.5% 3B:0.0%
   (kb) buckets of 2..8 keys: 102891 buckets hold 224935 keys (22.5%), net saves 4.0% of node + bucket bytes (0.86 B/key; lost 0.0%)
      tag bytes 1B:99.3% 2B:0.7% 3B:0.0%
   (kb) buckets of 2..16 keys: 97122 buckets hold 658054 keys (65.8%), net saves 8.4% of node + bucket bytes (1.80 B/key; lost 0.0%)
      tag bytes 1B:88.4% 2B:11.6% 3B:0.1%

== keyed points, shared Dict (N=1000000): 1 tries, 1000000 keys, 168872 nodes, 21.4 node B/key, 6.92 children/node
   sparse (1-2 children) 56.1%   dense (missing <= 2) 0.6%   leaf nodes 0.0%
   children  1:0.0% 2:56.1% 3-4:4.5% 5-8:2.1% 9-16:29.6% 17-32:7.1% 33-64:0.6%
   prefix len 0:99.1% 1:0.9% 2:0.0%
   no prefix 99.1%, all-zero prefix 0.0% of nodes
   full 1041, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 1041 dense + 94680 list nodes, saves 3.6%
   (a) L1 expanded child: 51961 parents fold 100361 children, saves 9.3% (largest parent 648 B)
   (a) L2 inline pair: 50584 parents fold 94320 children, saves 12.2% (largest parent 560 B)
   inline: 1000000 keys (100.0%) in 167831 nodes
   node bytes: headers 12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 23.01 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.85 B/key (-2.6% vs node B/key); with a 12-byte header too 20.59 B/key (-3.8% vs node B/key, 0 of 168872 nodes wide)
   (d) 4-byte child words: 168871 words, saves 3.2%
   (e) variable-width child offsets: 53422 nodes, saves 3.2% (no width tag counted)
      width 1B:0.0% 2B:0.1% 3B:23.7% 4B:76.2%
   (f) inline key suffix: n/a for 168872 keyed nodes (the stored word is the key; its path, the hash, is not stored)
   (kb) buckets of 2..2 keys: 94320 buckets hold 188640 keys (18.9%), net saves 3.5% of node + bucket bytes (0.75 B/key; lost 0.0%)
      tag bytes 1B:99.6% 2B:0.4%
   (kb) buckets of 2..4 keys: 101914 buckets hold 212298 keys (21.2%), net saves 3.9% of node + bucket bytes (0.83 B/key; lost 0.0%)
      tag bytes 1B:99.5% 2B:0.5%
   (kb) buckets of 2..8 keys: 103321 buckets hold 226627 keys (22.7%), net saves 4.0% of node + bucket bytes (0.86 B/key; lost 0.0%)
      tag bytes 1B:99.3% 2B:0.7%
   (kb) buckets of 2..16 keys: 97467 buckets hold 658036 keys (65.8%), net saves 8.4% of node + bucket bytes (1.80 B/key; lost 0.0%)
      tag bytes 1B:88.2% 2B:11.7% 3B:0.1%
```

## bench_ptrie_writers

```
writers S=4 N=20000 M=20000 own build      9.077 Mops/s      8.8 ms
writers S=4 N=20000 M=20000 own replace    9.032 Mops/s      8.9 ms
writers S=4 N=20000 M=20000 own destroy  544.218 Mops/s      0.1 ms
writers peak RSS 19856 KB, after 0 KB
```

## bench_regex

```
bench_regex: 1000000-byte subjects, best of 5
row                                       ns/byte    matched
literal-run, group 0 only                   19.65    1000000
alternation*, group 0 only                  18.38    1000000
class+digits, group 0 only                  24.76     999999
non-quantified groups                       46.36    1000000
quantified group (ab)+                      20.06    1000000
quantified group (\d+)(,\d+)*               31.99    1000000
nested quantified ((a|b)c)*                 29.46    1000000
scanner (3 rules)                           26.18    1000000
```

## bench_served_dict

```
tasks per client scheduler: 1
inbox: lanes
served_dict round1 shared S=1 read=95% uniform ops/s 9459864 p50 96 p99 288 p99.9 384 ns scheduler ops/s min 9459864 max 9459864
served_dict round2 shared S=1 read=95% uniform ops/s 9443469 p50 96 p99 288 p99.9 384 ns scheduler ops/s min 9443469 max 9443469
served_dict round3 shared S=1 read=95% uniform ops/s 9436359 p50 96 p99 288 p99.9 384 ns scheduler ops/s min 9436359 max 9436359
served_dict summary shared S=1 read=95% uniform ops/s median 9443469 min 9436359 max 9459864 p99.9 median 384 ns rounds 3
served_dict round1 served S=1 read=95% uniform ops/s 1761866 p50 480 p99 576 p99.9 640 ns scheduler ops/s min 1761866 max 1761866
served_dict round2 served S=1 read=95% uniform ops/s 1771582 p50 480 p99 576 p99.9 640 ns scheduler ops/s min 1771582 max 1771582
served_dict round3 served S=1 read=95% uniform ops/s 1766320 p50 480 p99 576 p99.9 640 ns scheduler ops/s min 1766320 max 1766320
served_dict summary served S=1 read=95% uniform ops/s median 1766320 min 1761866 max 1771582 p99.9 median 640 ns rounds 3
served_dict round1 shared S=1 read=5% uniform ops/s 2759596 p50 288 p99 384 p99.9 6144 ns scheduler ops/s min 2759596 max 2759596
served_dict round2 shared S=1 read=5% uniform ops/s 2782170 p50 288 p99 384 p99.9 5120 ns scheduler ops/s min 2782170 max 2782170
served_dict round3 shared S=1 read=5% uniform ops/s 2778379 p50 288 p99 384 p99.9 5632 ns scheduler ops/s min 2778379 max 2778379
served_dict summary shared S=1 read=5% uniform ops/s median 2778379 min 2759596 max 2782170 p99.9 median 5632 ns rounds 3
served_dict round1 served S=1 read=5% uniform ops/s 1747786 p50 480 p99 576 p99.9 640 ns scheduler ops/s min 1747786 max 1747786
served_dict round2 served S=1 read=5% uniform ops/s 1751688 p50 480 p99 576 p99.9 640 ns scheduler ops/s min 1751688 max 1751688
served_dict round3 served S=1 read=5% uniform ops/s 1754893 p50 480 p99 640 p99.9 640 ns scheduler ops/s min 1754893 max 1754893
served_dict summary served S=1 read=5% uniform ops/s median 1751688 min 1747786 max 1754893 p99.9 median 640 ns rounds 3
served_dict round1 shared S=2 read=95% uniform ops/s 15455261 p50 96 p99 480 p99.9 640 ns scheduler ops/s min 7713299 max 7741962
served_dict round2 shared S=2 read=95% uniform ops/s 15453928 p50 96 p99 480 p99.9 640 ns scheduler ops/s min 7708284 max 7745644
served_dict round3 shared S=2 read=95% uniform ops/s 15400933 p50 96 p99 480 p99.9 640 ns scheduler ops/s min 7696117 max 7704816
served_dict summary shared S=2 read=95% uniform ops/s median 15453928 min 15400933 max 15455261 p99.9 median 640 ns rounds 3
served_dict round1 served S=2 read=95% uniform ops/s 2797377 p50 576 p99 768 p99.9 1024 ns scheduler ops/s min 1395234 max 1402143
served_dict round2 served S=2 read=95% uniform ops/s 2864205 p50 576 p99 768 p99.9 960 ns scheduler ops/s min 1410593 max 1453612
served_dict round3 served S=2 read=95% uniform ops/s 2809026 p50 576 p99 768 p99.9 960 ns scheduler ops/s min 1379888 max 1429138
served_dict summary served S=2 read=95% uniform ops/s median 2809026 min 2797377 max 2864205 p99.9 median 960 ns rounds 3
served_dict round1 shared S=2 read=5% uniform ops/s 3136880 p50 576 p99 960 p99.9 36864 ns scheduler ops/s min 1547456 max 1589424
served_dict round2 shared S=2 read=5% uniform ops/s 3115603 p50 576 p99 960 p99.9 36864 ns scheduler ops/s min 1533623 max 1581980
served_dict round3 shared S=2 read=5% uniform ops/s 3121119 p50 576 p99 960 p99.9 36864 ns scheduler ops/s min 1532539 max 1588580
served_dict summary shared S=2 read=5% uniform ops/s median 3121119 min 3115603 max 3136880 p99.9 median 36864 ns rounds 3
served_dict round1 served S=2 read=5% uniform ops/s 2839379 p50 576 p99 768 p99.9 960 ns scheduler ops/s min 1390385 max 1448993
served_dict round2 served S=2 read=5% uniform ops/s 2850265 p50 576 p99 768 p99.9 960 ns scheduler ops/s min 1415314 max 1434951
served_dict round3 served S=2 read=5% uniform ops/s 2766380 p50 576 p99 768 p99.9 960 ns scheduler ops/s min 1378491 max 1387889
served_dict summary served S=2 read=5% uniform ops/s median 2839379 min 2766380 max 2850265 p99.9 median 960 ns rounds 3
served_dict round1 shared S=4 read=95% uniform ops/s 27129437 p50 96 p99 576 p99.9 768 ns scheduler ops/s min 6760353 max 6819206
served_dict round2 shared S=4 read=95% uniform ops/s 26316010 p50 96 p99 576 p99.9 896 ns scheduler ops/s min 6373822 max 6786869
served_dict round3 shared S=4 read=95% uniform ops/s 26933643 p50 96 p99 576 p99.9 768 ns scheduler ops/s min 6708207 max 6758614
served_dict summary shared S=4 read=95% uniform ops/s median 26933643 min 26316010 max 27129437 p99.9 median 768 ns rounds 3
served_dict round1 served S=4 read=95% uniform ops/s 4377969 p50 768 p99 1280 p99.9 2816 ns scheduler ops/s min 1027148 max 1181111
served_dict round2 served S=4 read=95% uniform ops/s 4326219 p50 768 p99 1280 p99.9 2816 ns scheduler ops/s min 1053020 max 1131738
served_dict round3 served S=4 read=95% uniform ops/s 4429723 p50 640 p99 1280 p99.9 2816 ns scheduler ops/s min 1065048 max 1149614
served_dict summary served S=4 read=95% uniform ops/s median 4377969 min 4326219 max 4429723 p99.9 median 2816 ns rounds 3
served_dict round1 shared S=4 read=5% uniform ops/s 4276747 p50 768 p99 1664 p99.9 40960 ns scheduler ops/s min 1057800 max 1076735
served_dict round2 shared S=4 read=5% uniform ops/s 4174191 p50 768 p99 1792 p99.9 40960 ns scheduler ops/s min 975599 max 1087951
served_dict round3 shared S=4 read=5% uniform ops/s 4040495 p50 896 p99 1792 p99.9 40960 ns scheduler ops/s min 974295 max 1051583
served_dict summary shared S=4 read=5% uniform ops/s median 4174191 min 4040495 max 4276747 p99.9 median 40960 ns rounds 3
served_dict round1 served S=4 read=5% uniform ops/s 4411527 p50 768 p99 1280 p99.9 2560 ns scheduler ops/s min 1029009 max 1212438
served_dict round2 served S=4 read=5% uniform ops/s 4466118 p50 768 p99 1280 p99.9 2560 ns scheduler ops/s min 1037360 max 1210597
served_dict round3 served S=4 read=5% uniform ops/s 4428346 p50 768 p99 1280 p99.9 2816 ns scheduler ops/s min 1045041 max 1200094
served_dict summary served S=4 read=5% uniform ops/s median 4428346 min 4411527 max 4466118 p99.9 median 2560 ns rounds 3
```

## bench_task_park

```
park/wake cycles : 200000
total            : 0.0353 s
per cycle        : 176.3 ns
```

## How to reproduce

```bat
cmake -S . -B build-vcpkg -DVELO_BUILD_BENCH=ON -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake -DVCPKG_TARGET_TRIPLET=x64-windows
cmake --build build-vcpkg --config Release -- /m:8
python tools/bench_report.py --build-dir build-vcpkg --config Release --out docs/reports/0.1.4/windows
```

Every bench binary above ran in a Job object, 8 GiB committed per process, with a 600s clock each (VELO_BENCH_REPORT_MEM_KB / VELO_BENCH_REPORT_TIMEOUT_S override them), matching this repo's "cage anything that runs generated or known-broken code" rule.
