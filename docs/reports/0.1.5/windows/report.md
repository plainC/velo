<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.5 benchmark report

| Field | Value |
|---|---|
| Timestamp (UTC) | 2026-12-18T19:54:20Z |
| Timestamp (local) | 2026-12-18 21:54:20 +0200 |
| Velo version | 0.1.5 |
| CPU | 11th Gen Intel(R) Core(TM) i7-11700 @ 2.50GHz (8 cores / 16 threads) |
| Cache | L1d 384 KiB (8 instances) / L2 4096 KiB (8 instances) / L3 16384 KiB (1 instance) |
| Memory | 31.6 GB |
| OS | Microsoft Windows 11 Home (build 26300, 10.0.26300) |
| Compiler | MSVC 19.52.37029.0 |
| libc | Universal CRT (MSVC runtime, dynamic) |
| Git hash | 3f46a6901 (clean) |
| Git hash (full) | 3f46a69016dc954c1295575ecc1c41a53043b056 |
| Build type | Release (multi-config) |
| VELO_TENSOR_ACCEL | ON |
| VELO_HAVE_CBLAS | 1 |
| VELO_EXTERN (FFI) | ON |
| VELO_HAVE_SQLITE3 | 1 |
| CPU affinity | off |
| Load average (1/5/15m) | 1.44 (Windows: busy share x 16 threads, one sample; no load average) |
| Native C | cl /O2 /std:c11 (C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE) |
| Bench CPUs | unpinned |

## bench_bulk

```
into M=10000 N=1000 single          311.6 ns/key
into M=10000 N=1000 auto            258.8 ns/key
into M=10000 N=1000 attempt         234.2 ns/key
into M=10000 N=1000 merge_walk      227.6 ns/key
into M=10000 N=1000 rebuild         665.0 ns/key
into M=10000 N=20000 single          283.6 ns/key
into M=10000 N=20000 auto            163.2 ns/key
into M=10000 N=20000 attempt         176.1 ns/key
into M=10000 N=20000 merge_walk      148.2 ns/key
into M=10000 N=20000 rebuild         171.8 ns/key
sets M=20000 overlap=50% union      single           3.27 ms
sets M=20000 overlap=50% union      auto             1.46 ms
sets M=20000 overlap=50% union      attempt          2.48 ms
sets M=20000 overlap=50% union      merge_walk       1.40 ms
sets M=20000 overlap=50% union      rebuild          1.80 ms
sets M=20000 overlap=50% intersect  single           3.54 ms
sets M=20000 overlap=50% intersect  auto             1.29 ms
sets M=20000 overlap=50% intersect  attempt          2.44 ms
sets M=20000 overlap=50% intersect  rebuild          1.22 ms
sets M=20000 overlap=50% difference single           3.21 ms
sets M=20000 overlap=50% difference auto             1.22 ms
sets M=20000 overlap=50% difference attempt          2.29 ms
sets M=20000 overlap=50% difference rebuild          1.19 ms
into M=10000 N=500 single          290.6 ns/key
into M=10000 N=500 auto            237.8 ns/key
```

## bench_collections

```
hashmap  n=1000     insert    66.3   hit     7.7   miss     6.3   iterate     1.3   ns/op
hashmap  n=10000    insert    78.6   hit     9.7   miss     9.1   iterate     3.9   ns/op
hashmap  n=100000   insert   111.4   hit    11.8   miss    10.0   iterate     9.1   ns/op
hashmap  n=1000000  insert   169.2   hit    40.9   miss    39.0   iterate    17.0   ns/op
spsc     single-thread        push+pop     1.4 ns/pair
spsc     cross-thread (2 OS)  push+pop     5.9 ns/item
mailbox  ring (capacity 1024 ) push+pop     2.0 ns/pair
region    1 chunk(s) of 512 B   create+fill+destroy    89.5 ns/region
region    8 chunk(s) of 512 B   create+fill+destroy   455.0 ns/region
bench_collections: all results verified
```

## bench_lang_eval

```
domain.velo backend benchmark: bytecode VM vs native C
============================================================
bench method: 2 (docs/bench-method.md)
steady state: >= 200 ms per row and backend in 10 batches, 50 ms warm-up; median / min per run, cv = stddev/mean

---- engine phases (single core, 64 engine lives after 277 warm-up) ----
  boot: scheduler create                 median   137.35 us  min   136.20 us
  boot: cluster boot + worker attach     median     0.70 us  min     0.60 us
  run: queue + run one trivial task      median     0.80 us  min     0.80 us
  shutdown: settle + cluster join        median     0.30 us  min     0.30 us
  shutdown: scheduler destroy            median    23.40 us  min    19.40 us
  boot + shutdown (no run)               median   161.80 us  min   158.30 us

---- daemon mode: n/a (no daemon on Windows) ----

1. straight-line arithmetic (2000 statements/run, no loop/call)
  bytecode VM : median      20.94 us/run  min      20.84 us/run  cv   2.8%  (K=1033 x 10)  95509527 stmts/s
                (first check 4582.1 us; best of 7: check 3770.2 us, bytecode compile 1307.7 us)
  native C    : median       0.00 us/run  min       0.00 us/run  cv   0.3%  (K=10000000 x 10)  [K at its cap: the C compiler folded the work away]
                (process: start 6881.5 us, exit 1222.6 us; compile+link 12165 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   n/a (work folded away)

2. compute  (nested loop L=100 => 10000 iters/run, sq() call each)
  bytecode VM : median     956.83 us/run  min     955.26 us/run  cv   0.2%  (K=34 x 10)  10451216 iters/s
                (first check 467.1 us; best of 7: check 340.1 us, bytecode compile 209.3 us)
  native C    : median      16.68 us/run  min      16.62 us/run  cv   0.3%  (K=1263 x 10)  599376415 iters/s
                (process: start 7040.0 us, exit 1102.7 us; compile+link 464 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  57.35x vs VM (medians)

3. run rate (trivial task: return 1) -- per-run floor, one engine life per run
  VM floor    : median     171.48 us/run  min     170.66 us/run  cv   0.3%  (K=137 x 10)
                (first check 140.8 us; best of 7: check 104.2 us, bytecode compile 112.0 us)
  native floor: median     182.26 us/run  min     179.52 us/run  cv   1.0%  (K=144 x 10)
                (process: start 6781.4 us, exit 1111.2 us; compile+link 431 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   0.94x vs VM (medians)

4. spawn/join (8 children/run; cooperative, single core)
  bytecode VM : median      15.85 us/run  min      15.05 us/run  cv   2.6%  (K=700 x 10)  504727 completions/s
                (first check 269.9 us; best of 7: check 172.0 us, bytecode compile 138.5 us)
  native C    : median       4.09 us/run  min       3.96 us/run  cv   4.7%  (K=4729 x 10)  1958289 completions/s
                (process: start 7847.6 us, exit 1555.2 us; compile+link 532 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   3.88x vs VM (medians)

5. ackermann ack(3,5) (recursion + if)
  bytecode VM : median    2154.97 us/run  min    2147.51 us/run  cv   0.4%  (K=9 x 10)
                (first check 288.4 us; best of 7: check 179.9 us, bytecode compile 133.4 us)
  native C    : median      85.11 us/run  min      85.03 us/run  cv   0.1%  (K=310 x 10)
                (process: start 6439.4 us, exit 1123.4 us; compile+link 432 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  25.32x vs VM (medians)

6. bubblesort (mutable list, n=120)
  bytecode VM : median    1303.44 us/run  min    1293.36 us/run  cv   0.5%  (K=14 x 10)
                (first check 370.5 us; best of 7: check 196.3 us, bytecode compile 170.3 us)
  native C    : median      29.61 us/run  min      29.53 us/run  cv   0.6%  (K=676 x 10)
                (process: start 6786.1 us, exit 1196.0 us; compile+link 512 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  44.02x vs VM (medians)

7. mandelbrot (float kernel, 48x32)
  bytecode VM : median    3126.41 us/run  min    3111.66 us/run  cv   0.2%  (K=7 x 10)
                (first check 346.6 us; best of 7: check 175.8 us, bytecode compile 174.0 us)
  native C    : median      71.77 us/run  min      71.70 us/run  cv   0.1%  (K=420 x 10)
                (process: start 7347.6 us, exit 1264.0 us; compile+link 468 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  43.56x vs VM (medians)

8. n-queens (recursion + list mutation, n=9)
  bytecode VM : median   26836.75 us/run  min   26778.40 us/run  cv   0.4%  (K=1 x 10)
                (first check 383.0 us; best of 7: check 214.9 us, bytecode compile 207.7 us)
  native C    : median     966.82 us/run  min     961.66 us/run  cv   0.6%  (K=23 x 10)
                (process: start 6027.6 us, exit 1106.8 us; compile+link 464 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  27.76x vs VM (medians)

9. binary trees (struct alloc, depth 13)
  bytecode VM : median    2096.12 us/run  min    2075.82 us/run  cv   1.6%  (K=9 x 10)
                (first check 728.8 us; best of 7: check 175.4 us, bytecode compile 149.9 us)
  native C    : median      89.57 us/run  min      89.37 us/run  cv   0.2%  (K=234 x 10)
                (process: start 7231.1 us, exit 1296.4 us; compile+link 433 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  23.40x vs VM (medians)

10. comprehensions (list/set/dict comp over range(300))
  bytecode VM : median      64.63 us/run  min      64.51 us/run  cv   0.7%  (K=351 x 10)
                (first check 240.8 us; best of 7: check 163.8 us, bytecode compile 151.1 us)
  native C    : median       7.54 us/run  min       7.50 us/run  cv   0.5%  (K=4168 x 10)
                (process: start 6081.4 us, exit 1140.1 us; compile+link 512 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   8.57x vs VM (medians)

11. list ops (append/index read+write/len, n=3000)
  bytecode VM : median     833.80 us/run  min     831.31 us/run  cv   0.2%  (K=38 x 10)
                (first check 305.0 us; best of 7: check 154.4 us, bytecode compile 147.7 us)
  native C    : median      14.76 us/run  min      14.73 us/run  cv   0.3%  (K=2302 x 10)
                (process: start 6328.4 us, exit 1110.2 us; compile+link 445 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  56.51x vs VM (medians)

12. dict ops (insert + lookup, n=400, hashed)
  bytecode VM : median      76.66 us/run  min      76.54 us/run  cv   0.1%  (K=302 x 10)
                (first check 302.0 us; best of 7: check 143.7 us, bytecode compile 137.8 us)
  native C    : median       9.35 us/run  min       9.29 us/run  cv   0.5%  (K=3180 x 10)
                (process: start 6042.2 us, exit 1101.5 us; compile+link 506 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   8.20x vs VM (medians)

13. set ops (add + in, n=400, hashed)
  bytecode VM : median      96.41 us/run  min      96.26 us/run  cv   0.1%  (K=242 x 10)
                (first check 326.8 us; best of 7: check 151.9 us, bytecode compile 140.5 us)
  native C    : median       8.95 us/run  min       8.84 us/run  cv   0.8%  (K=2492 x 10)
                (process: start 8317.1 us, exit 1184.3 us; compile+link 490 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  10.78x vs VM (medians)

14. pattern matching (sum dispatch + literal/or/guard, 2000x)
  bytecode VM : median    1031.59 us/run  min     984.34 us/run  cv   1.6%  (K=17 x 10)
                (first check 327.3 us; best of 7: check 196.3 us, bytecode compile 188.7 us)
  native C    : median      16.95 us/run  min      16.46 us/run  cv   1.4%  (K=1167 x 10)
                (process: start 7410.3 us, exit 1416.3 us; compile+link 433 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  60.85x vs VM (medians)

15. channels (producer/consumer, 500 send/recv)
  bytecode VM : median      80.50 us/run  min      80.25 us/run  cv   0.3%  (K=291 x 10)  6211021 send/recv/s
                (first check 314.3 us; best of 7: check 195.9 us, bytecode compile 192.3 us)
  native C    : median      12.31 us/run  min      12.20 us/run  cv   1.5%  (K=1818 x 10)  40618255 send/recv/s
                (process: start 7989.2 us, exit 1148.9 us; compile+link 495 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   6.54x vs VM (medians)

16. strings (concat/str/len/startswith/upper, 500x)
  bytecode VM : median     224.43 us/run  min     223.40 us/run  cv   0.8%  (K=106 x 10)
                (first check 326.5 us; best of 7: check 154.8 us, bytecode compile 145.8 us)
  native C    : median      33.67 us/run  min      33.50 us/run  cv   0.9%  (K=608 x 10)
                (process: start 5923.4 us, exit 1151.8 us; compile+link 439 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   6.67x vs VM (medians)

19. text classifier: train (logistic regression, 60 epochs)
  bytecode VM : median   54976.70 us/run  min   54694.50 us/run  cv   0.4%  (K=1 x 10)  1091 epoch/s
                (first check 191707.5 us; best of 7: check 42331.1 us, bytecode compile 67159.0 us)
  native C    : median   20455.15 us/run  min   20294.60 us/run  cv   0.5%  (K=1 x 10)  2933 epoch/s
                (process: start 7005.1 us, exit 1222.1 us; compile+link 1351 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   2.69x vs VM (medians)

20. text classifier: predict (single-message batches, 500x)
  bytecode VM : median   56789.60 us/run  min   56526.30 us/run  cv   0.5%  (K=1 x 10)  8804 prediction/s
                (first check 185888.2 us; best of 7: check 38605.1 us, bytecode compile 66483.6 us)
  native C    : median   22550.15 us/run  min   22455.20 us/run  cv   1.0%  (K=1 x 10)  22173 prediction/s
                (process: start 6416.5 us, exit 1223.8 us; compile+link 1362 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   2.52x vs VM (medians)

21. JSON parse (fixed document, 400x)
  bytecode VM : median   34427.40 us/run  min   34208.80 us/run  cv   0.4%  (K=1 x 10)  11619 parse/s
                (first check 10859.0 us; best of 7: check 6569.1 us, bytecode compile 7357.9 us)
  native C    : median    1993.48 us/run  min    1916.49 us/run  cv   2.1%  (K=10 x 10)  200654 parse/s
                (process: start 6398.4 us, exit 1117.5 us; compile+link 889 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  17.27x vs VM (medians)

22. tensor matmul 64x64 F32 (pure-C kernel)
  bytecode VM : median    1411.26 us/run  min    1398.53 us/run  cv  15.3%  (K=26 x 10)
                (first check 654.1 us; best of 7: check 193.3 us, bytecode compile 168.5 us)
  native C    : median     391.04 us/run  min     389.17 us/run  cv   0.5%  (K=88 x 10)
                (process: start 6124.6 us, exit 1188.6 us; compile+link 486 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   3.61x vs VM (medians)

23. tensor matmul 64x64 F32 (CBLAS-accelerated kernel)
  bytecode VM : median    1079.12 us/run  min    1076.49 us/run  cv   0.5%  (K=32 x 10)
                (first check 372.9 us; best of 7: check 191.0 us, bytecode compile 172.6 us)
  native C    : median     125.17 us/run  min     123.21 us/run  cv   1.1%  (K=158 x 10)
                (process: start 6650.6 us, exit 1223.2 us; compile+link 487 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   8.62x vs VM (medians)

24. keyed: Set[K] hand-written __hash__/__eq__ (n=10k)
  bytecode VM : median   17695.22 us/run  min   17604.80 us/run  cv   0.3%  (K=2 x 10)
                (first check 387.8 us; best of 7: check 191.8 us, bytecode compile 184.5 us)
  native C    : median     533.46 us/run  min     512.28 us/run  cv   2.7%  (K=66 x 10)
                (process: start 5893.6 us, exit 1130.0 us; compile+link 472 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  33.17x vs VM (medians)

25. keyed: Set[K] @derive[eq, hash] (n=10k)
  bytecode VM : median    3350.09 us/run  min    3342.15 us/run  cv   0.4%  (K=6 x 10)
                (first check 748.4 us; best of 7: check 220.8 us, bytecode compile 214.4 us)
  native C    : median     661.90 us/run  min     653.59 us/run  cv   0.7%  (K=58 x 10)
                (process: start 6663.1 us, exit 1163.3 us; compile+link 473 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   5.06x vs VM (medians)

26. keyed: Set[int] baseline (n=10k)
  bytecode VM : median    2183.93 us/run  min    2172.49 us/run  cv   0.3%  (K=16 x 10)
                (first check 290.0 us; best of 7: check 145.8 us, bytecode compile 138.3 us)
  native C    : median     407.77 us/run  min     406.87 us/run  cv   0.1%  (K=74 x 10)
                (process: start 6722.4 us, exit 1257.0 us; compile+link 482 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   5.36x vs VM (medians)

27. keyed: Dict[K, int] hand-written dunders (n=10k)
  bytecode VM : median   17305.25 us/run  min   17259.10 us/run  cv   0.3%  (K=2 x 10)
                (first check 344.1 us; best of 7: check 192.3 us, bytecode compile 179.1 us)
  native C    : median     595.46 us/run  min     587.52 us/run  cv   0.7%  (K=56 x 10)
                (process: start 6708.9 us, exit 1337.8 us; compile+link 519 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  29.06x vs VM (medians)

28. keyed: control -- K(i) built, Set[int] keyed by k.x (n=10k)
  bytecode VM : median    3264.18 us/run  min    3242.93 us/run  cv   0.7%  (K=6 x 10)
                (first check 427.7 us; best of 7: check 201.6 us, bytecode compile 214.8 us)
  native C    : median     529.09 us/run  min     524.08 us/run  cv   0.8%  (K=35 x 10)
                (process: start 7028.3 us, exit 1136.3 us; compile+link 526 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   6.17x vs VM (medians)

29. parallel for (CPU-bound, 2000 slots x 300-step LCG; single scheduler)
  bytecode VM : median   28231.35 us/run  min   27904.20 us/run  cv   0.6%  (K=1 x 10)  70843 slots/s
                (first check 402.9 us; best of 7: check 225.7 us, bytecode compile 244.1 us)
  native C    : median    2367.25 us/run  min    2360.71 us/run  cv   0.2%  (K=9 x 10)  844862 slots/s
                (process: start 6209.4 us, exit 1208.7 us; compile+link 578 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  11.93x vs VM (medians)

30. spawn fan-out/join in a Domain (500 CPU-bound children; single scheduler)
  bytecode VM : median    8648.95 us/run  min    8208.33 us/run  cv   1.8%  (K=4 x 10)  57810 children/s
                (first check 329.6 us; best of 7: check 179.5 us, bytecode compile 189.6 us)
  native C    : median     761.10 us/run  min     756.21 us/run  cv   0.8%  (K=44 x 10)  656944 children/s
                (process: start 6441.4 us, exit 1154.8 us; compile+link 533 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  11.36x vs VM (medians)

31. keyed: Dict[int, int] baseline (n=10k)
  bytecode VM : median    1937.11 us/run  min    1929.29 us/run  cv   0.3%  (K=18 x 10)
                (first check 572.3 us; best of 7: check 160.4 us, bytecode compile 173.4 us)
  native C    : median     439.94 us/run  min     438.30 us/run  cv   0.2%  (K=70 x 10)
                (process: start 6721.5 us, exit 1176.7 us; compile+link 508 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   4.40x vs VM (medians)

32. hot int loop (2M iterations: (s + i*3) % 1000003)
  bytecode VM : median   89656.55 us/run  min   89633.60 us/run  cv   0.3%  (K=1 x 10)  22307350 iters/s
                (first check 284.7 us; best of 7: check 152.4 us, bytecode compile 125.6 us)
  native C    : median    6073.46 us/run  min    6040.95 us/run  cv   0.2%  (K=4 x 10)  329301449 iters/s
                (process: start 5975.5 us, exit 1096.5 us; compile+link 438 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  14.76x vs VM (medians)

33. hot float loop (2M iterations: recurrence + compare + accumulate)
  bytecode VM : median  118554.85 us/run  min  118475.00 us/run  cv   0.1%  (K=1 x 10)  16869829 iters/s
                (first check 258.3 us; best of 7: check 149.3 us, bytecode compile 133.6 us)
  native C    : median    4135.53 us/run  min    4133.18 us/run  cv   0.1%  (K=5 x 10)  483613950 iters/s
                (process: start 6578.7 us, exit 1183.2 us; compile+link 420 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  28.67x vs VM (medians)

---- size scaling: collections, ns per op (flat = O(1), ~10x per decade = linear) ----

S1. List[int]: append, index read, index write, iterate, slice
  n=1000     VM       77.6 ns/op   native       23.4 ns/op   (3.32x)
  n=10000    VM      161.0 ns/op   native       11.8 ns/op   (13.61x)
  n=100000   VM       79.6 ns/op   native        9.1 ns/op   (8.78x)
  n=1000000  VM       67.2 ns/op   native        2.5 ns/op   (27.09x)

S2. Set[int]: add, lookup (`in`)
  n=1000     VM      435.1 ns/op   native       95.3 ns/op   (4.56x)
  n=10000    VM      164.2 ns/op   native       65.0 ns/op   (2.53x)
  n=100000   VM      162.9 ns/op   native       42.1 ns/op   (3.87x)

S3. Dict[int, int]: set, get, `in`
  n=1000     VM      304.5 ns/op   native       69.4 ns/op   (4.39x)
  n=10000    VM      198.2 ns/op   native       45.4 ns/op   (4.36x)
  n=100000   VM      137.0 ns/op   native       40.3 ns/op   (3.40x)

S4. Dict[str, int]: set, get, `in` (key built by str(i))
  n=1000     VM      512.4 ns/op   native      122.1 ns/op   (4.20x)
  n=10000    VM      343.1 ns/op   native       93.1 ns/op   (3.68x)
  n=100000   VM      321.6 ns/op   native       96.4 ns/op   (3.34x)

S5. str: concat in a loop, split, join
  n=1000     VM      250.2 ns/op   native       65.6 ns/op   (3.81x)
  n=10000    VM       79.3 ns/op   native       37.3 ns/op   (2.13x)
  n=100000   VM       79.1 ns/op   native       20.2 ns/op   (3.91x)

34. JSON encode via to_json() + serialize (order, 400x)
  bytecode VM : median   54410.35 us/run  min   54129.20 us/run  cv   0.3%  (K=1 x 10)  7352 encode/s
                (first check 11049.6 us; best of 7: check 8316.9 us, bytecode compile 8622.6 us)
  native C    : median    9638.62 us/run  min    9428.30 us/run  cv   1.6%  (K=2 x 10)  41500 encode/s
                (process: start 5994.3 us, exit 1228.5 us; compile+link 1085 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   5.65x vs VM (medians)

35. JSON encode via json.encode, the writer path (order, 400x)
  bytecode VM : median   22112.95 us/run  min   21946.60 us/run  cv   0.5%  (K=1 x 10)  18089 encode/s
                (first check 11778.3 us; best of 7: check 8217.3 us, bytecode compile 8555.3 us)
  native C    : median    5735.73 us/run  min    5678.73 us/run  cv   0.4%  (K=4 x 10)  69738 encode/s
                (process: start 6839.4 us, exit 1200.6 us; compile+link 1046 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   3.86x vs VM (medians)

36. HTML build + render (10k-row table)
  bytecode VM : median  290204.85 us/run  min  289339.00 us/run  cv   0.3%  (K=1 x 10)  34458 rows/s
                (first check 12970.9 us; best of 7: check 8980.3 us, bytecode compile 10155.7 us)
  native C    : median   29984.05 us/run  min   29423.30 us/run  cv   1.2%  (K=1 x 10)  333511 rows/s
                (process: start 6178.1 us, exit 1123.2 us; compile+link 955 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   9.68x vs VM (medians)

37. HTML 2000 cards, builder chain
  bytecode VM : median  118866.45 us/run  min  118302.30 us/run  cv   0.4%  (K=1 x 10)  16826 cards/s
                (first check 15037.8 us; best of 7: check 8975.6 us, bytecode compile 10332.4 us)
  native C    : median   10659.55 us/run  min   10338.70 us/run  cv   1.3%  (K=2 x 10)  187625 cards/s
                (process: start 6710.7 us, exit 1137.5 us; compile+link 926 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  11.15x vs VM (medians)

38. HTML 2000 cards, @template
  bytecode VM : median  127368.45 us/run  min  126496.60 us/run  cv   0.8%  (K=1 x 10)  15702 cards/s
                (first check 65774.8 us; best of 7: check 18041.5 us, bytecode compile 34154.2 us)
  native C    : median   11334.08 us/run  min   11154.10 us/run  cv   1.3%  (K=2 x 10)  176459 cards/s
                (process: start 6058.7 us, exit 1197.5 us; compile+link 942 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  11.24x vs VM (medians)

39. hash fast: Dict[int, int] (row 31, n=10k)
  bytecode VM : median    1961.17 us/run  min    1957.31 us/run  cv   0.2%  (K=9 x 10)
                (first check 301.1 us; best of 7: check 156.9 us, bytecode compile 152.1 us)
  native C    : median     443.47 us/run  min     439.09 us/run  cv  20.1%  (K=48 x 10)
                (process: start 5258.4 us, exit 1460.5 us; compile+link 528 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   4.42x vs VM (medians)

39. hash fast: Dict[K, int] hand __hash__ (row 27, n=10k)
  bytecode VM : median   18856.15 us/run  min   18808.80 us/run  cv   0.4%  (K=1 x 10)
                (first check 647.5 us; best of 7: check 192.3 us, bytecode compile 184.0 us)
  native C    : median     319.90 us/run  min     315.13 us/run  cv   0.7%  (K=108 x 10)
                (process: start 5114.9 us, exit 1313.8 us; compile+link 518 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  58.94x vs VM (medians)

39. hash fast: Dict[str, int] (row S4, n=10k)
  bytecode VM : median    6623.95 us/run  min    6578.95 us/run  cv   0.8%  (K=4 x 10)
                (first check 339.9 us; best of 7: check 199.2 us, bytecode compile 178.7 us)
  native C    : median    1650.72 us/run  min    1631.57 us/run  cv   0.7%  (K=11 x 10)
                (process: start 5611.5 us, exit 1730.1 us; compile+link 513 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   4.01x vs VM (medians)

40. hash process: Dict[int, int] (row 31, n=10k)
  bytecode VM : median    1949.99 us/run  min    1947.54 us/run  cv   0.1%  (K=9 x 10)
                (first check 350.0 us; best of 7: check 152.8 us, bytecode compile 153.0 us)
  native C    : median     438.54 us/run  min     436.63 us/run  cv   0.3%  (K=74 x 10)
                (process: start 5854.1 us, exit 1133.7 us; compile+link 504 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   4.45x vs VM (medians)

40. hash process: Dict[K, int] hand __hash__ (row 27, n=10k)
  bytecode VM : median   17155.50 us/run  min   17088.85 us/run  cv   0.5%  (K=2 x 10)
                (first check 354.8 us; best of 7: check 180.2 us, bytecode compile 180.0 us)
  native C    : median     589.23 us/run  min     585.67 us/run  cv   0.4%  (K=56 x 10)
                (process: start 6184.3 us, exit 1155.3 us; compile+link 493 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  29.12x vs VM (medians)

40. hash process: Dict[str, int] (row S4, n=10k)
  bytecode VM : median    7043.66 us/run  min    7010.52 us/run  cv   0.6%  (K=4 x 10)
                (first check 344.7 us; best of 7: check 175.2 us, bytecode compile 187.4 us)
  native C    : median    1947.52 us/run  min    1940.43 us/run  cv   0.8%  (K=10 x 10)
                (process: start 7094.2 us, exit 1343.6 us; compile+link 483 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   3.62x vs VM (medians)

41. hash container: Dict[int, int] (row 31, n=10k)
  bytecode VM : median    2427.72 us/run  min    2421.94 us/run  cv   0.2%  (K=14 x 10)
                (first check 262.8 us; best of 7: check 145.1 us, bytecode compile 150.5 us)
  native C    : median     887.28 us/run  min     869.36 us/run  cv   1.6%  (K=36 x 10)
                (process: start 5946.2 us, exit 1143.0 us; compile+link 482 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   2.74x vs VM (medians)

41. hash container: Dict[K, int] hand __hash__ (row 27, n=10k)
  bytecode VM : median   18518.90 us/run  min   18468.00 us/run  cv   0.4%  (K=2 x 10)
                (first check 337.6 us; best of 7: check 199.7 us, bytecode compile 183.2 us)
  native C    : median    1037.60 us/run  min    1024.69 us/run  cv   1.0%  (K=19 x 10)
                (process: start 6524.9 us, exit 1314.8 us; compile+link 511 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  17.85x vs VM (medians)

41. hash container: Dict[str, int] (row S4, n=10k)
  bytecode VM : median    7608.84 us/run  min    7587.05 us/run  cv   0.4%  (K=4 x 10)
                (first check 437.9 us; best of 7: check 181.5 us, bytecode compile 186.2 us)
  native C    : median    2402.57 us/run  min    2367.31 us/run  cv   0.8%  (K=16 x 10)
                (process: start 5847.9 us, exit 1153.7 us; compile+link 495 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   3.17x vs VM (medians)

42. TOML parse (10 KB settings file, 20x)
  bytecode VM : median  286731.20 us/run  min  286025.60 us/run  cv   0.1%  (K=1 x 10)  70 parse/s
                (first check 77490.0 us; best of 7: check 70654.7 us, bytecode compile 34489.7 us)
  native C    : median   18342.00 us/run  min   17736.30 us/run  cv   1.8%  (K=1 x 10)  1090 parse/s
                (process: start 6105.9 us, exit 1110.5 us; compile+link 2909 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  15.63x vs VM (medians)

43. SVG build + render (10k rects)
  bytecode VM : median  691853.15 us/run  min  687418.80 us/run  cv   0.3%  (K=1 x 10)  14454 rects/s
                (first check 89193.1 us; best of 7: check 78488.8 us, bytecode compile 98510.9 us)
  native C    : median   67080.15 us/run  min   66550.70 us/run  cv   0.9%  (K=1 x 10)  149075 rects/s
                (process: start 6379.2 us, exit 1133.7 us; compile+link 2444 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  10.31x vs VM (medians)

44. zlib round trip (1 MB, levels 6 and 1, streamed inflate)
  bytecode VM : median   37131.80 us/run  min   36911.50 us/run  cv   0.3%  (K=1 x 10)
                (first check 7348.2 us; best of 7: check 1607.8 us, bytecode compile 1476.7 us)
  native C    : median   26500.35 us/run  min   26092.50 us/run  cv   0.8%  (K=1 x 10)
                (process: start 6528.8 us, exit 1123.5 us; compile+link 631 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   1.40x vs VM (medians)

45. XML parse + walk, then reader events (510 KB)
  bytecode VM : median  724666.45 us/run  min  723651.10 us/run  cv   0.2%  (K=1 x 10)
                (first check 45009.9 us; best of 7: check 37633.4 us, bytecode compile 41588.5 us)
  native C    : median  106182.45 us/run  min  105604.70 us/run  cv   0.6%  (K=1 x 10)
                (process: start 5728.3 us, exit 1094.8 us; compile+link 2086 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :   6.82x vs VM (medians)

46. auto-parallel comprehension (square wave, 2000 x 100 harmonics; single scheduler)
  bytecode VM : median   38551.05 us/run  min   38238.80 us/run  cv   0.4%  (K=1 x 10)  51879 elements/s
                (first check 2268.4 us; best of 7: check 620.7 us, bytecode compile 782.8 us)
  native C    : median    1637.61 us/run  min    1635.05 us/run  cv   0.1%  (K=12 x 10)  1221290 elements/s
                (process: start 6135.7 us, exit 1143.8 us; compile+link 457 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  23.54x vs VM (medians)

47. markdown to_html (60 KB document)
  bytecode VM : median  199727.55 us/run  min  199104.70 us/run  cv   0.7%  (K=1 x 10)
                (first check 151340.0 us; best of 7: check 129883.1 us, bytecode compile 94054.4 us)
  native C    : median   18981.40 us/run  min   18625.40 us/run  cv   0.8%  (K=1 x 10)
                (process: start 6150.3 us, exit 1144.8 us; compile+link 4051 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  10.52x vs VM (medians)

---- floor-amortized (per-kernel compute, engine floor divided out) ----

A1. integer hash (100-step LCG x repeat)  (3000 kernels per run)
  bytecode VM : median      4.593 us/kernel  min      4.587 us/kernel  cv   0.2%  (K=2 x 10)
                (first check 627.4 us; best of 7: check 142.4 us, bytecode compile 138.7 us)
  native C    : median      0.372 us/kernel  min      0.371 us/kernel  cv   0.1%  (K=21 x 10)
                (process: start 6077.0 us, exit 1143.0 us; compile+link 461 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  12.35x vs VM (medians)

A2. recursion (fibonacci x repeat)  (1000 kernels per run)
  bytecode VM : median    237.002 us/kernel  min    235.342 us/kernel  cv   0.5%  (K=1 x 10)
                (first check 268.0 us; best of 7: check 149.4 us, bytecode compile 144.5 us)
  native C    : median     12.029 us/kernel  min     11.744 us/kernel  cv   1.3%  (K=2 x 10)
                (process: start 7138.9 us, exit 1155.9 us; compile+link 441 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  19.70x vs VM (medians)

A3. float kernel (mandelbrot escape x repeat)  (3000 kernels per run)
  bytecode VM : median      8.321 us/kernel  min      8.312 us/kernel  cv   0.1%  (K=1 x 10)
                (first check 322.1 us; best of 7: check 173.0 us, bytecode compile 158.3 us)
  native C    : median      0.227 us/kernel  min      0.227 us/kernel  cv   0.1%  (K=52 x 10)
                (process: start 7441.9 us, exit 1145.7 us; compile+link 470 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  36.71x vs VM (medians)

A4. list build+sum (50-element x repeat)  (2000 kernels per run)
  bytecode VM : median      9.467 us/kernel  min      9.443 us/kernel  cv   0.1%  (K=1 x 10)
                (first check 558.0 us; best of 7: check 178.4 us, bytecode compile 176.0 us)
  native C    : median      0.177 us/kernel  min      0.173 us/kernel  cv   5.0%  (K=64 x 10)
                (process: start 7452.8 us, exit 1203.0 us; compile+link 422 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)
  C speedup   :  53.54x vs VM (medians)

note: a steady figure is one call of the program's bench_main inside a running engine; the engine's boot and shutdown are the phases above, row 3 is one whole engine life per run.
      first check is one sample of a fresh AST; the rest are the best of 7, later checks re-reading it. Loading is untimed.
```

## bench_multicore

```
bench_multicore: 16 logical CPUs, sweep up to 16 schedulers, scale 100%, cpu affinity off
---- paired: every scheduler shares the cluster sync pair ----
yield       n=1  32768 tasks x 20          0.9557 s     0.686 Mops/s  speedup  1.00x
yield       n=2  32768 tasks x 20          0.4822 s     1.359 Mops/s  speedup  1.98x
yield       n=4  32768 tasks x 20          0.2440 s     2.686 Mops/s  speedup  3.92x
yield       n=8  32768 tasks x 20          0.1232 s     5.319 Mops/s  speedup  7.76x
yield       n=16 32768 tasks x 20          0.0634 s    10.341 Mops/s  speedup 15.08x
spawn       n=1  1048575 nodes             0.5043 s     2.079 Mops/s  speedup  1.00x
spawn       n=2  1048575 nodes             0.3415 s     3.070 Mops/s  speedup  1.48x
spawn       n=4  1048575 nodes             0.1893 s     5.539 Mops/s  speedup  2.66x
spawn       n=8  1048575 nodes             0.0998 s    10.503 Mops/s  speedup  5.05x
spawn       n=16 1048575 nodes             0.0613 s    17.113 Mops/s  speedup  8.23x
pingpong    n=1  1 pair x 50000 rt         0.0162 s     6.172 Mops/s  speedup  1.00x  rt latency     324 ns (local mailbox, no bus)
pingpong    n=2  1 pair x 50000 rt         0.5520 s     0.181 Mops/s  speedup  0.03x  rt latency   11039 ns (via bus)
pingpong    n=4  2 pairs x 50000 rt        0.4405 s     0.454 Mops/s  speedup  0.07x  rt latency    8810 ns (via bus)
pingpong    n=8  4 pairs x 50000 rt        0.3526 s     1.134 Mops/s  speedup  0.18x  rt latency    7052 ns (via bus)
pingpong    n=16 8 pairs x 50000 rt        0.3539 s     2.261 Mops/s  speedup  0.37x  rt latency    7077 ns (via bus)
imbalance   n=1  200000 tasks, steal on    0.5439 s     0.368 Mops/s  speedup  1.00x
imbalance   n=2  200000 tasks, steal on    0.2819 s     0.710 Mops/s  speedup  1.93x  steal off 0.5428 s (on/off 1.93x)
imbalance   n=4  200000 tasks, steal on    0.1443 s     1.386 Mops/s  speedup  3.77x  steal off 0.5475 s (on/off 3.79x)
imbalance   n=8  200000 tasks, steal on    0.0763 s     2.621 Mops/s  speedup  7.13x  steal off 0.5434 s (on/off 7.12x)
imbalance   n=16 200000 tasks, steal on    0.0422 s     4.738 Mops/s  speedup 12.89x  steal off 0.5433 s (on/off 12.87x)
---- unpaired (/u): no sync pair, the velo driver's ordinary cores; an idle core parks passive in a termination group ----
yield/u     n=1  32768 tasks x 20          0.9531 s     0.688 Mops/s  speedup  1.00x  vs paired  1.00x  idled-out 0/1
yield/u     n=2  32768 tasks x 20          0.4776 s     1.372 Mops/s  speedup  2.00x  vs paired  1.01x  idled-out 0/2
yield/u     n=4  32768 tasks x 20          0.2390 s     2.742 Mops/s  speedup  3.99x  vs paired  1.02x  idled-out 0/4
yield/u     n=8  32768 tasks x 20          0.1221 s     5.367 Mops/s  speedup  7.80x  vs paired  1.01x  idled-out 0/8
yield/u     n=16 32768 tasks x 20          0.0627 s    10.458 Mops/s  speedup 15.21x  vs paired  1.01x  idled-out 0/16
spawn/u     n=1  1048575 nodes             0.4971 s     2.109 Mops/s  speedup  1.00x  vs paired  1.01x  idled-out 0/1
spawn/u     n=2  1048575 nodes             0.4958 s     2.115 Mops/s  speedup  1.00x  vs paired  0.69x  idled-out 0/2
spawn/u     n=4  1048575 nodes             0.1866 s     5.621 Mops/s  speedup  2.66x  vs paired  1.01x  idled-out 0/4
spawn/u     n=8  1048575 nodes             0.0990 s    10.596 Mops/s  speedup  5.02x  vs paired  1.01x  idled-out 0/8
spawn/u     n=16 1048575 nodes             0.0610 s    17.197 Mops/s  speedup  8.15x  vs paired  1.00x  idled-out 0/16
pingpong/u  n=1  1 pair x 50000 rt         0.0145 s     6.890 Mops/s  speedup  1.00x  vs paired  1.12x  rt latency     290 ns (local mailbox, no bus)
pingpong/u  n=2  1 pair x 50000 rt         0.5356 s     0.187 Mops/s  speedup  0.03x  vs paired  1.03x  rt latency   10712 ns (via bus)
pingpong/u  n=4  2 pairs x 50000 rt        0.4154 s     0.481 Mops/s  speedup  0.07x  vs paired  1.06x  rt latency    8308 ns (via bus)
pingpong/u  n=8  4 pairs x 50000 rt        0.3142 s     1.273 Mops/s  speedup  0.18x  vs paired  1.12x  rt latency    6285 ns (via bus)
pingpong/u  n=16 8 pairs x 50000 rt        0.4093 s     1.955 Mops/s  speedup  0.28x  vs paired  0.86x  rt latency    8186 ns (via bus)
imbalance/u n=1  200000 tasks, steal on    0.5495 s     0.364 Mops/s  speedup  1.00x  vs paired  0.99x
imbalance/u n=2  200000 tasks, steal on    0.2814 s     0.711 Mops/s  speedup  1.95x  vs paired  1.00x  steal off 0.5483 s (on/off 1.95x) idled-out 0/2
imbalance/u n=4  200000 tasks, steal on    0.1461 s     1.369 Mops/s  speedup  3.76x  vs paired  0.99x  steal off 0.5509 s (on/off 3.77x) idled-out 0/4
imbalance/u n=8  200000 tasks, steal on    0.0759 s     2.636 Mops/s  speedup  7.24x  vs paired  1.01x  steal off 0.5433 s (on/off 7.16x) idled-out 0/8
imbalance/u n=16 200000 tasks, steal on    0.0708 s     2.825 Mops/s  speedup  7.76x  vs paired  0.60x  steal off 0.5434 s (on/off 7.68x) idled-out 0/16
bench_multicore: all results verified
```

## bench_ptrie

```
ptrie benchmark (WIDTH=6)  N=500000 keys  M=1000000 churn ops  (bare thread)
------------------------------------------------------------
insert  :   362.9 ns/op        2.76 M/s   (with GC)   ~31 live bytes/key
find hit :    86.0 ns/find     11.63 M/s
find miss:    43.4 ns/find     23.02 M/s
walk    :     9.4 ns/entry   105.97 M/s
replace :   456.8 ns/op        2.19 M/s   (with GC; reclaim is 92.7 ns/op of that)
reclaim : 23732.1 ns/call    over 3907 calls, steady pending ~1328 nodes
insert  :   647.1 ns/op        1.55 M/s   (compute only, no GC)
------------------------------------------------------------
allocation traffic (malloc+free of 48-byte node blocks):
  2 pairs/op :    55.9 ns/op
  4 pairs/op :   112.8 ns/op
  6 pairs/op :   169.6 ns/op
  8 pairs/op :   226.0 ns/op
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
     1   1     20000        0            0            0      0.000         64    2036950
     1   2     40000    35653          325         5900      0.891        406    2356434
     1   4     80000    79229          373        16600      0.990        260    2018214
     1   8    160000   157485          399        23500      0.984       1556    1981424
    64   1      4000        0            0            0      0.000         64     370827
    64   2      8000     7953         2706        36000      0.994        120     297156
    64   4     16000    15955         2681        56200      0.997        122     349609
    64   8     32000    31978         2736        21800      0.999        126     346053
 10000   1       100        0            0            0      0.000         64       4546
 10000   2       200      199       211080       362100      0.995        128       4061
 10000   4       400      398       222115       810700      0.995        126       4413
 10000   8       800      799       273255       405900      0.999        126       3633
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

== str keys, unseeded FNV (N=1000): 1 tries, 1000 keys, 269 nodes, 24.6 node B/key, 4.71 children/node
   sparse (1-2 children) 65.4%   dense (missing <= 2) 0.4%   leaf nodes 0.0%
   children  1:0.0% 2:65.4% 3-4:27.1% 5-8:1.1% 9-16:0.4% 17-32:0.0% 33-64:5.9%
   prefix len 0:98.1% 1:1.5% 3:0.4%
   no prefix 98.1%, all-zero prefix 0.0% of nodes
   full 1, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 1 dense + 176 list nodes, saves 5.8%
   (a) L1 expanded child: 18 parents fold 242 children, saves 23.0% (largest parent 1424 B)
   (a) L2 inline pair: 18 parents fold 175 children, saves 22.2% (largest parent 992 B)
   inline: 1000 keys (100.0%) in 268 nodes
   node bytes: headers 17.5% (4.30 B/key), datamap 8.7% (2.14), inline entries 65.1% (16.00), child pointers 8.7% (2.14),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 26.82 B/key (+9.0%: a header-free region saves 8.3% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 23.55 B/key (-4.2% vs node B/key); with a 12-byte header too 23.49 B/key (-4.5% vs node B/key, 0 of 269 nodes wide)
   (d) 4-byte child words: 268 words, saves 4.4%
   (e) variable-width child offsets: 19 nodes, saves 4.7% (no width tag counted)
      width 3B:36.8% 4B:63.2%
   (f) inline key suffix: 1000 entries in 268 nodes, saves 6.5% (no width tag counted)
      key bytes 4B:0.4% 6B:93.7% 7B:6.0%
   (f) padded: suffixes padded to a word: saves 2.1%
   (f) dynamic: per-node suffix width, padded: saves 2.1%
      width 4B:0.4% 5B:0.4% 6B:93.3% 7B:6.0%
   (kb) buckets of 2..2 keys: 175 buckets hold 350 keys (35.0%), net saves 11.4% of node + bucket bytes (2.80 B/key; lost 0.0%)
      tag bytes 6B:1.1% 7B:98.9%
   (kb) buckets of 2..4 keys: 247 buckets hold 585 keys (58.5%), net saves 16.2% of node + bucket bytes (3.98 B/key; lost 0.0%)
      tag bytes 6B:0.4% 7B:99.6%
   (kb) buckets of 2..8 keys: 250 buckets hold 603 keys (60.3%), net saves 16.5% of node + bucket bytes (4.06 B/key; lost 0.0%)
      tag bytes 7B:100.0%
   (kb) buckets of 2..16 keys: 250 buckets hold 603 keys (60.3%), net saves 16.5% of node + bucket bytes (4.06 B/key; lost 0.0%)
      tag bytes 7B:100.0%

== str keys, unseeded FNV (N=1000000): 1 tries, 1000000 keys, 168799 nodes, 21.4 node B/key, 6.92 children/node
   sparse (1-2 children) 56.1%   dense (missing <= 2) 0.6%   leaf nodes 0.0%
   children  1:0.0% 2:56.1% 3-4:4.5% 5-8:2.0% 9-16:29.6% 17-32:7.2% 33-64:0.6%
   prefix len 0:99.2% 1:0.8% 2:0.0%
   no prefix 99.2%, all-zero prefix 0.0% of nodes
   full 1041, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 1041 dense + 94716 list nodes, saves 3.6%
   (a) L1 expanded child: 52043 parents fold 100432 children, saves 9.3% (largest parent 664 B)
   (a) L2 inline pair: 50616 parents fold 94364 children, saves 12.2% (largest parent 560 B)
   inline: 1000000 keys (100.0%) in 167758 nodes
   node bytes: headers 12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 23.01 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.85 B/key (-2.6% vs node B/key); with a 12-byte header too 20.59 B/key (-3.8% vs node B/key, 0 of 168799 nodes wide)
   (d) 4-byte child words: 168798 words, saves 3.2%
   (e) variable-width child offsets: 53433 nodes, saves 3.3% (no width tag counted)
      width 1B:0.0% 2B:0.1% 3B:32.2% 4B:67.7%
   (f) inline key suffix: 1000000 entries in 167758 nodes, saves 10.4% (no width tag counted)
      key bytes 3B:0.0% 4B:1.1% 5B:59.9% 6B:39.1%
   (f) padded: suffixes padded to a word: saves 6.8%
   (f) dynamic: per-node suffix width, padded: saves 6.8%
      width 3B:0.0% 4B:1.3% 5B:59.6% 6B:39.1%
   (kb) buckets of 2..2 keys: 94364 buckets hold 188728 keys (18.9%), net saves 7.1% of node + bucket bytes (1.51 B/key; lost 0.0%)
      tag bytes 4B:0.0% 5B:6.6% 6B:93.4%
   (kb) buckets of 2..4 keys: 101861 buckets hold 212071 keys (21.2%), net saves 7.7% of node + bucket bytes (1.65 B/key; lost 0.0%)
      tag bytes 5B:5.9% 6B:94.1%
   (kb) buckets of 2..8 keys: 103208 buckets hold 225944 keys (22.6%), net saves 8.0% of node + bucket bytes (1.72 B/key; lost 0.0%)
      tag bytes 5B:5.7% 6B:94.3%
   (kb) buckets of 2..16 keys: 97335 buckets hold 655891 keys (65.6%), net saves 18.7% of node + bucket bytes (4.01 B/key; lost 0.0%)
      tag bytes 5B:3.4% 6B:96.6%

== str keys, shared Dict path (N=1000000): 1 tries, 1000000 keys, 169030 nodes, 21.4 node B/key, 6.92 children/node
   sparse (1-2 children) 56.1%   dense (missing <= 2) 0.6%   leaf nodes 0.0%
   children  1:0.0% 2:56.1% 3-4:4.6% 5-8:2.0% 9-16:29.6% 17-32:7.1% 33-64:0.6%
   prefix len 0:99.1% 1:0.8% 2:0.0% 3:0.0%
   no prefix 99.1%, all-zero prefix 0.0% of nodes
   full 1041, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 1041 dense + 94755 list nodes, saves 3.6%
   (a) L1 expanded child: 52007 parents fold 100639 children, saves 9.3% (largest parent 648 B)
   (a) L2 inline pair: 50554 parents fold 94415 children, saves 12.2% (largest parent 592 B)
   inline: 1000000 keys (100.0%) in 167988 nodes
   node bytes: headers 12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 23.01 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.85 B/key (-2.6% vs node B/key); with a 12-byte header too 20.60 B/key (-3.8% vs node B/key, 0 of 169030 nodes wide)
   (d) 4-byte child words: 169029 words, saves 3.2%
   (e) variable-width child offsets: 53410 nodes, saves 3.3% (no width tag counted)
      width 1B:0.0% 2B:0.1% 3B:32.7% 4B:67.2%
   (f) inline key suffix: 1000000 entries in 167988 nodes, saves 10.4% (no width tag counted)
      key bytes 3B:0.0% 4B:1.1% 5B:59.9% 6B:39.0%
   (f) padded: suffixes padded to a word: saves 6.8%
   (f) dynamic: per-node suffix width, padded: saves 6.8%
      width 3B:0.0% 4B:1.3% 5B:59.7% 6B:39.0%
   (kb) buckets of 2..2 keys: 94415 buckets hold 188830 keys (18.9%), net saves 7.1% of node + bucket bytes (1.51 B/key; lost 0.0%)
      tag bytes 4B:0.0% 5B:6.6% 6B:93.4%
   (kb) buckets of 2..4 keys: 102095 buckets hold 212752 keys (21.3%), net saves 7.7% of node + bucket bytes (1.65 B/key; lost 0.0%)
      tag bytes 5B:5.8% 6B:94.2%
   (kb) buckets of 2..8 keys: 103488 buckets hold 226629 keys (22.7%), net saves 8.0% of node + bucket bytes (1.72 B/key; lost 0.0%)
      tag bytes 5B:5.7% 6B:94.3%
   (kb) buckets of 2..16 keys: 97308 buckets hold 658532 keys (65.9%), net saves 18.8% of node + bucket bytes (4.03 B/key; lost 0.0%)
      tag bytes 5B:3.3% 6B:96.7%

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
   (e) variable-width child offsets: 62517 nodes, saves 1.3% (no width tag counted)
      width 1B:0.0% 2B:0.2% 3B:51.5% 4B:48.3%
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
   (e) variable-width child offsets: 46082 nodes, saves 4.5% (no width tag counted)
      width 2B:0.2% 3B:25.5% 4B:74.4%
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
      width 1B:0.1% 2B:0.3% 3B:5.6% 4B:93.9%
   (f) inline key suffix: n/a for 593744 keyed nodes (the stored word is the key; its path, the hash, is not stored)
   (kb) buckets of 2..2 keys: 500000 buckets hold 1000000 keys (100.0%), net saves 26.0% of node + bucket bytes (12.01 B/key; lost 0.0%)
      tag bytes 3B:0.0% 4B:0.2% 5B:11.0% 6B:88.8%
   (kb) buckets of 2..4 keys: 472713 buckets hold 1000000 keys (100.0%), net saves 28.8% of node + bucket bytes (13.31 B/key; lost 0.0%)
      tag bytes 5B:0.7% 6B:99.3%
   (kb) buckets of 2..8 keys: 452932 buckets hold 1000000 keys (100.0%), net saves 30.1% of node + bucket bytes (13.91 B/key; lost 0.0%)
      tag bytes 5B:0.0% 6B:100.0%
   (kb) buckets of 2..16 keys: 271245 buckets hold 1000000 keys (100.0%), net saves 39.8% of node + bucket bytes (18.40 B/key; lost 0.0%)
      tag bytes 6B:100.0%

== keyed str, shared Dict (N=1000): 1 tries, 1000 keys, 275 nodes, 24.8 node B/key, 4.63 children/node
   sparse (1-2 children) 64.4%   dense (missing <= 2) 0.4%   leaf nodes 0.0%
   children  1:0.0% 2:64.4% 3-4:28.0% 5-8:1.5% 9-16:0.4% 17-32:0.0% 33-64:5.8%
   prefix len 0:98.9% 1:1.1%
   no prefix 98.9%, all-zero prefix 0.0% of nodes
   full 1, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 1 dense + 177 list nodes, saves 5.7%
   (a) L1 expanded child: 21 parents fold 247 children, saves 23.2% (largest parent 1312 B)
   (a) L2 inline pair: 21 parents fold 173 children, saves 21.7% (largest parent 1000 B)
   inline: 1000 keys (100.0%) in 274 nodes
   node bytes: headers 17.8% (4.40 B/key), datamap 8.8% (2.19), inline entries 64.6% (16.00), child pointers 8.8% (2.19),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 27.09 B/key (+9.3%: a header-free region saves 8.5% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 23.74 B/key (-4.2% vs node B/key); with a 12-byte header too 23.64 B/key (-4.6% vs node B/key, 0 of 275 nodes wide)
   (d) 4-byte child words: 274 words, saves 4.4%
   (e) variable-width child offsets: 22 nodes, saves 4.4% (no width tag counted)
      width 4B:100.0%
   (f) inline key suffix: n/a for 275 keyed nodes (the stored word is the key; its path, the hash, is not stored)
   (kb) buckets of 2..2 keys: 173 buckets hold 346 keys (34.6%), net saves 5.6% of node + bucket bytes (1.38 B/key; lost 0.0%)
      tag bytes 1B:99.4% 2B:0.6%
   (kb) buckets of 2..4 keys: 250 buckets hold 598 keys (59.8%), net saves 8.6% of node + bucket bytes (2.13 B/key; lost 0.0%)
      tag bytes 1B:98.8% 2B:1.2%
   (kb) buckets of 2..8 keys: 253 buckets hold 617 keys (61.7%), net saves 8.8% of node + bucket bytes (2.18 B/key; lost 0.0%)
      tag bytes 1B:98.4% 2B:1.6%
   (kb) buckets of 2..16 keys: 253 buckets hold 617 keys (61.7%), net saves 8.8% of node + bucket bytes (2.18 B/key; lost 0.0%)
      tag bytes 1B:98.4% 2B:1.6%

== keyed str, shared Dict (N=1000000): 1 tries, 1000000 keys, 169030 nodes, 21.4 node B/key, 6.92 children/node
   sparse (1-2 children) 56.1%   dense (missing <= 2) 0.6%   leaf nodes 0.0%
   children  1:0.0% 2:56.1% 3-4:4.6% 5-8:2.0% 9-16:29.6% 17-32:7.1% 33-64:0.6%
   prefix len 0:99.1% 1:0.8% 2:0.0% 3:0.0%
   no prefix 99.1%, all-zero prefix 0.0% of nodes
   full 1041, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 1041 dense + 94755 list nodes, saves 3.6%
   (a) L1 expanded child: 52007 parents fold 100639 children, saves 9.3% (largest parent 648 B)
   (a) L2 inline pair: 50554 parents fold 94415 children, saves 12.2% (largest parent 592 B)
   inline: 1000000 keys (100.0%) in 167988 nodes
   node bytes: headers 12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 23.01 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.85 B/key (-2.6% vs node B/key); with a 12-byte header too 20.60 B/key (-3.8% vs node B/key, 0 of 169030 nodes wide)
   (d) 4-byte child words: 169029 words, saves 3.2%
   (e) variable-width child offsets: 53410 nodes, saves 3.3% (no width tag counted)
      width 1B:0.0% 2B:0.1% 3B:25.2% 4B:74.7%
   (f) inline key suffix: n/a for 169030 keyed nodes (the stored word is the key; its path, the hash, is not stored)
   (kb) buckets of 2..2 keys: 94415 buckets hold 188830 keys (18.9%), net saves 3.5% of node + bucket bytes (0.76 B/key; lost 0.0%)
      tag bytes 1B:99.6% 2B:0.4% 3B:0.0%
   (kb) buckets of 2..4 keys: 102095 buckets hold 212752 keys (21.3%), net saves 3.9% of node + bucket bytes (0.83 B/key; lost 0.0%)
      tag bytes 1B:99.5% 2B:0.5% 3B:0.0%
   (kb) buckets of 2..8 keys: 103488 buckets hold 226629 keys (22.7%), net saves 4.0% of node + bucket bytes (0.86 B/key; lost 0.0%)
      tag bytes 1B:99.4% 2B:0.6% 3B:0.0%
   (kb) buckets of 2..16 keys: 97308 buckets hold 658532 keys (65.9%), net saves 8.4% of node + bucket bytes (1.81 B/key; lost 0.0%)
      tag bytes 1B:88.1% 2B:11.8% 3B:0.1%

== keyed points, shared Dict (N=1000000): 1 tries, 1000000 keys, 169162 nodes, 21.4 node B/key, 6.91 children/node
   sparse (1-2 children) 56.2%   dense (missing <= 2) 0.6%   leaf nodes 0.0%
   children  1:0.0% 2:56.2% 3-4:4.5% 5-8:2.1% 9-16:29.6% 17-32:7.1% 33-64:0.6%
   prefix len 0:99.1% 1:0.9% 2:0.0%
   no prefix 99.1%, all-zero prefix 0.0% of nodes
   full 1041, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 1041 dense + 95063 list nodes, saves 3.6%
   (a) L1 expanded child: 52030 parents fold 100732 children, saves 9.3% (largest parent 640 B)
   (a) L2 inline pair: 50697 parents fold 94706 children, saves 12.3% (largest parent 560 B)
   inline: 1000000 keys (100.0%) in 168121 nodes
   node bytes: headers 12.6% (2.71 B/key), datamap 6.3% (1.34), inline entries 74.7% (16.00), child pointers 6.3% (1.35),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 23.02 B/key (+7.6%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.86 B/key (-2.6% vs node B/key); with a 12-byte header too 20.60 B/key (-3.8% vs node B/key, 0 of 169162 nodes wide)
   (d) 4-byte child words: 169161 words, saves 3.2%
   (e) variable-width child offsets: 53445 nodes, saves 3.3% (no width tag counted)
      width 1B:0.0% 2B:0.1% 3B:26.1% 4B:73.8%
   (f) inline key suffix: n/a for 169162 keyed nodes (the stored word is the key; its path, the hash, is not stored)
   (kb) buckets of 2..2 keys: 94706 buckets hold 189412 keys (18.9%), net saves 3.5% of node + bucket bytes (0.76 B/key; lost 0.0%)
      tag bytes 1B:99.6% 2B:0.4% 3B:0.0%
   (kb) buckets of 2..4 keys: 102219 buckets hold 212786 keys (21.3%), net saves 3.9% of node + bucket bytes (0.83 B/key; lost 0.0%)
      tag bytes 1B:99.5% 2B:0.5% 3B:0.0%
   (kb) buckets of 2..8 keys: 103604 buckets hold 226610 keys (22.7%), net saves 4.0% of node + bucket bytes (0.86 B/key; lost 0.0%)
      tag bytes 1B:99.4% 2B:0.6% 3B:0.0%
   (kb) buckets of 2..16 keys: 97359 buckets hold 659339 keys (65.9%), net saves 8.5% of node + bucket bytes (1.81 B/key; lost 0.0%)
      tag bytes 1B:88.0% 2B:11.9% 3B:0.1%
```

## bench_ptrie_shapes

```
bench_ptrie_shapes (ptrie WIDTH=6)  seed 5220  queries 1000  min clock 50 ms  query budget 300 ms
bytes: the structure's own requested bytes per key, key text excluded (B+text adds the str a key word points at); hash+sort's includes its sorted index (4 B/key)

== words  n=1000  avg len 9.7  max len 22  avg shared prefix with the previous key 2.7  (keys built in 2 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     236.5    286.7     62.8     54.5    149.3    11.08      4.1    29.57     25.1     35.7    191.5
radix            174.7    147.8     79.2     65.3     16.3     0.12      4.1     2.35     49.3     49.3        -
sorted-array     159.2     11.8    104.7     87.9      0.9     0.14      4.1     0.49     16.4     27.1    136.7
btree            114.6     67.6    108.1     91.7      0.9     0.14      4.1     0.56     25.0     35.7        -
hash+sort         25.7     25.6     46.7     42.6      0.9     0.16      4.1     0.54     53.2     63.9    140.6

== urls  n=1000  avg len 53.2  max len 103  avg shared prefix with the previous key 28.0  (keys built in 4 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     267.8    268.9     93.6     79.6    258.7    46.06    134.4    48.13     25.0     79.3    224.7
radix            213.5    165.4    105.1     84.4     10.9     1.27    134.4     2.01     67.1     67.1        -
sorted-array     253.1     14.9    161.1    144.8      0.9     1.18    134.4     1.10     16.4     70.7    234.3
btree            193.9    117.8    170.3    151.5      0.9     1.19    134.4     1.19     26.1     80.4        -
hash+sort         54.0     54.6     75.8     66.3      0.9     1.31    134.4     1.20     53.2    107.4    246.1

== symbols  n=1000  avg len 41.6  max len 78  avg shared prefix with the previous key 21.4  (keys built in 3 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     260.4    260.0     87.6     71.6    204.9    31.34    117.4    36.25     25.2     67.8    212.0
radix            207.1    165.0     89.3     73.2     11.6     1.14    117.4     2.26     61.4     61.4        -
sorted-array     205.5     14.1    153.9    128.1      0.9     0.90    117.4     0.70     16.4     59.1    193.1
btree            163.9    100.4    161.5    134.3      0.9     0.83    117.4     0.81     26.7     69.3        -
hash+sort         39.4     39.9     71.0     60.9      1.0     0.90    117.4     0.79     53.2     95.8    193.3

== ipv4  n=1000  avg len 12.8  max len 14  avg shared prefix with the previous key 9.0  (keys built in 2 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     234.3    236.1     61.2     54.5    209.0    17.06      1.8    38.73     25.1     38.9    187.2
radix            163.7    135.3     76.1     65.8     12.7     0.10      1.8     1.87     47.0     47.0        -
sorted-array     201.1     12.8    123.5    114.3      0.9     0.18      1.8     0.82     16.4     30.3    191.2
btree            144.8     91.1    127.3    117.5      0.9     0.18      1.8     0.91     26.7     40.5        -
hash+sort         28.2     28.3     44.9     42.0      0.9     0.20      1.8     0.88     53.2     67.0    196.5

== u64  n=1000  avg len 8.0  max len 8  avg shared prefix with the previous key 0.0  (keys built in 0 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-plain      195.4    180.8     24.7     22.2      6.6        -        -     4.04     25.3     25.3     82.2
radix             88.5     70.7     27.0     18.5      7.0        -        -     1.14     42.1     42.1        -
sorted-array      91.2      7.0     25.4     25.3      0.9        -        -     0.25     16.4     16.4     53.6
btree             45.5     32.2     40.4     40.7      1.0        -        -     0.27     26.1     26.1        -
hash+sort         12.2     11.8     10.5     15.4      0.9        -        -     0.26     53.2     53.2     43.7

== words  n=100000  avg len 10.8  max len 26  avg shared prefix with the previous key 4.7  (keys built in 100 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     385.0    382.2    115.4     88.5    315.6  1870.94    376.2  3058.01     26.1     37.9    293.2
radix            265.7    180.1    200.4    168.0     26.8     9.27    345.7     3.89     47.2     47.2        -
sorted-array         -     33.8    364.4    355.6      0.9     3.15    345.7     1.40     21.0     32.8    296.9
btree            352.4    158.8    371.3    365.3      1.1     3.42    345.7     1.51     25.5     37.3        -
hash+sort        101.6    102.7     66.2     66.4      1.3     5.28    345.7     2.18     66.9     78.7    337.6

== urls  n=100000  avg len 54.8  max len 123  avg shared prefix with the previous key 30.0  (keys built in 207 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     518.5    498.2    235.8    175.4    525.7  6615.84   1857.8  9035.15     26.1     81.9    411.9
radix            408.0    277.4    341.2    290.8     29.3    33.71   1226.7     4.40     67.5     67.5        -
sorted-array         -     70.8    686.8    707.1      0.9    24.37   1226.7     4.41     21.0     76.8    516.4
btree            625.0    267.2    709.6    753.8      1.1    26.08   1226.7     4.65     25.6     81.4        -
hash+sort        180.9    181.0    201.7    154.5      1.3    40.04   1226.7     7.23     66.9    122.7    626.9

== symbols  n=100000  avg len 41.9  max len 105  avg shared prefix with the previous key 22.3  (keys built in 167 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     472.3    474.0    216.8    147.0    410.2  2851.22   1128.5  4584.23     26.1     69.0    380.9
radix            373.9    247.6    298.5    250.1     28.7    23.46    860.7     4.32     61.2     61.2        -
sorted-array         -     63.7    599.3    596.0      0.9    14.77    860.7     3.02     21.0     63.9    380.9
btree            538.4    226.3    637.8    650.5      1.1    16.00    860.7     3.23     25.6     68.6        -
hash+sort        160.9    162.7    177.2    131.3      1.3    23.78    860.7     5.18     66.9    109.9    445.3

== ipv4  n=100000  avg len 13.3  max len 15  avg shared prefix with the previous key 10.6  (keys built in 99 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     384.5    381.4    121.7     90.0    383.7  2331.36      4.7  3337.47     26.1     40.4    297.4
radix            282.7    171.3    197.1    172.4     21.0     0.23      4.8     3.06     48.5     48.5        -
sorted-array         -     36.0    403.9    406.2      0.9     0.55      4.8     2.21     21.0     35.2    365.1
btree            395.9    190.0    417.4    456.5      1.1     0.92      4.8     2.60     25.5     39.8        -
hash+sort        102.4    102.2     75.1     67.7      1.3     1.08      4.8     3.70     66.9     81.2    422.7

== u64  n=100000  avg len 8.0  max len 8  avg shared prefix with the previous key 0.0  (keys built in 28 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-plain      313.8    285.7     47.6     40.6     10.9        -        -   616.62     26.1     26.1    163.2
radix            119.3     85.9     54.0     34.8     15.3        -        -     1.95     43.7     43.7        -
sorted-array         -     13.9     87.0     98.9      0.9        -        -     0.32     21.0     21.0    107.4
btree            120.0     67.3     98.1     96.1      1.1        -        -     0.36     25.4     25.4        -
hash+sort         60.0     60.9     15.7     19.4      1.3        -        -     0.63     66.9     66.9    121.7

== words  n=1000000  avg len 11.1  max len 27  avg shared prefix with the previous key 6.0  (keys built in 1521 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     599.3    609.6    349.5    255.3    528.9 48639.20   3003.0 123281.87     21.4     33.5    474.9
radix            552.6    282.1    590.8    485.6     70.3   218.37   3202.6     9.89     47.7     47.7        -
sorted-array         -     65.8   1348.7   1436.4      0.9    72.99   3202.6     4.93     16.8     28.9    503.2
btree           1152.7    272.8   1296.9   1377.1      3.7    89.46   3202.6     5.45     25.5     37.6        -
hash+sort        185.4    186.7    243.0    244.5     10.1   153.76   3202.6     9.51     54.3     66.5    657.1

== urls  n=1000000  avg len 53.9  max len 125  avg shared prefix with the previous key 29.2  (keys built in 2458 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     650.6    690.8    478.2    316.5    888.9 87157.15    391.5 152239.03     21.4     76.3    547.8
radix            647.4    329.3    706.2    576.9     80.5   159.76   2622.7    11.18     67.3     67.3        -
sorted-array         -     94.7   1861.6   1959.9      0.9   121.70   2622.7     8.76     16.8     71.7    878.9
btree           1548.9    357.5   1811.2   1933.7      3.7   134.16   2622.7     8.94     25.5     80.4        -
hash+sort        226.4    228.5    388.9    289.0     10.1   262.85   2622.7    15.98     54.3    109.3   1205.7

== symbols  n=1000000  avg len 41.6  max len 108  avg shared prefix with the previous key 22.0  (keys built in 2008 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     636.7    637.0    464.3    296.0    639.6 51362.43    533.8 139569.97     21.4     64.0    530.0
radix            600.2    316.0    654.5    521.6     76.8   103.86   1841.5    10.99     61.0     61.0        -
sorted-array         -     93.5   1910.7   1862.0      0.9    69.69   1841.5     7.19     16.8     59.3    615.6
btree           1459.0    320.7   1728.6   1826.4      3.7    80.22   1841.5     7.57     25.4     68.0        -
hash+sort        217.5    217.7    366.1    282.1     10.1   151.35   1841.5    12.70     54.3     96.9    774.7

== ipv4  n=1000000  avg len 13.2  max len 15  avg shared prefix with the previous key 10.6  (keys built in 1354 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     603.6    594.3    347.8    259.0    619.2 56136.15      3.2 126837.43     21.4     35.6    478.8
radix            558.1    257.8    576.0    482.7     69.8     0.84      5.4     9.47     48.0     48.0        -
sorted-array         -     72.3   1413.4   1524.1      0.9     2.11      5.4     6.20     16.8     31.0    603.3
btree           1237.4    297.3   1355.8   1471.8      3.7     2.17      5.4     6.45     25.5     39.7        -
hash+sort        184.3    182.9    239.6    242.7     10.3     3.79      5.4    11.59     54.3     68.5    777.3

== u64  n=1000000  avg len 8.0  max len 8  avg shared prefix with the previous key 0.0  (keys built in 360 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-plain      410.3    336.9    150.3     96.0     14.9        -        -  7063.24     21.4     21.4    173.4
radix            152.4     76.9    224.1    135.3     34.8        -        -     4.82     39.0     39.0        -
sorted-array         -     10.8    247.8    206.3      0.9        -        -     0.70     16.8     16.8    128.4
btree            187.6     82.4    241.3    227.9      3.6        -        -     0.90     25.4     25.4        -
hash+sort         66.7     68.6     57.7     68.1     10.1        -        -     2.87     54.3     54.3    192.9

all answers match the oracle
```

## bench_ptrie_writers

```
writers S=4 N=20000 M=20000 own build      7.862 Mops/s     10.2 ms
writers S=4 N=20000 M=20000 own replace    9.050 Mops/s      8.8 ms
writers S=4 N=20000 M=20000 own destroy  328.003 Mops/s      0.2 ms
writers peak RSS 21284 KB, after 0 KB
```

## bench_regex

```
bench_regex: 1000000-byte subjects, best of 5
row                                       ns/byte    matched
literal-run, group 0 only                   21.50    1000000
alternation*, group 0 only                  20.61    1000000
class+digits, group 0 only                  22.28     999999
non-quantified groups                       48.16    1000000
quantified group (ab)+                      20.96    1000000
quantified group (\d+)(,\d+)*               35.53    1000000
nested quantified ((a|b)c)*                 31.18    1000000
scanner (3 rules)                           28.12    1000000
```

## bench_served_dict

```
tasks per client scheduler: 1
inbox: lanes
served_dict round1 shared S=1 read=95% uniform ops/s 9376707 p50 96 p99 288 p99.9 384 ns scheduler ops/s min 9376707 max 9376707
served_dict round2 shared S=1 read=95% uniform ops/s 9386955 p50 96 p99 288 p99.9 384 ns scheduler ops/s min 9386955 max 9386955
served_dict round3 shared S=1 read=95% uniform ops/s 9412557 p50 96 p99 288 p99.9 384 ns scheduler ops/s min 9412557 max 9412557
served_dict summary shared S=1 read=95% uniform ops/s median 9386955 min 9376707 max 9412557 p99.9 median 384 ns rounds 3
served_dict round1 served S=1 read=95% uniform ops/s 1742914 p50 480 p99 576 p99.9 640 ns scheduler ops/s min 1742914 max 1742914
served_dict round2 served S=1 read=95% uniform ops/s 1766203 p50 480 p99 640 p99.9 640 ns scheduler ops/s min 1766203 max 1766203
served_dict round3 served S=1 read=95% uniform ops/s 1766571 p50 480 p99 640 p99.9 768 ns scheduler ops/s min 1766571 max 1766571
served_dict summary served S=1 read=95% uniform ops/s median 1766203 min 1742914 max 1766571 p99.9 median 640 ns rounds 3
served_dict round1 shared S=1 read=5% uniform ops/s 2809918 p50 288 p99 384 p99.9 5120 ns scheduler ops/s min 2809918 max 2809918
served_dict round2 shared S=1 read=5% uniform ops/s 2762857 p50 288 p99 384 p99.9 5632 ns scheduler ops/s min 2762857 max 2762857
served_dict round3 shared S=1 read=5% uniform ops/s 2784557 p50 288 p99 384 p99.9 5120 ns scheduler ops/s min 2784557 max 2784557
served_dict summary shared S=1 read=5% uniform ops/s median 2784557 min 2762857 max 2809918 p99.9 median 5120 ns rounds 3
served_dict round1 served S=1 read=5% uniform ops/s 1683097 p50 480 p99 640 p99.9 640 ns scheduler ops/s min 1683097 max 1683097
served_dict round2 served S=1 read=5% uniform ops/s 1687551 p50 480 p99 640 p99.9 640 ns scheduler ops/s min 1687551 max 1687551
served_dict round3 served S=1 read=5% uniform ops/s 1670786 p50 480 p99 640 p99.9 896 ns scheduler ops/s min 1670786 max 1670786
served_dict summary served S=1 read=5% uniform ops/s median 1683097 min 1670786 max 1687551 p99.9 median 640 ns rounds 3
served_dict round1 shared S=2 read=95% uniform ops/s 15378221 p50 96 p99 480 p99.9 640 ns scheduler ops/s min 7679258 max 7698963
served_dict round2 shared S=2 read=95% uniform ops/s 15426533 p50 96 p99 480 p99.9 640 ns scheduler ops/s min 7708915 max 7717618
served_dict round3 shared S=2 read=95% uniform ops/s 15426487 p50 96 p99 480 p99.9 640 ns scheduler ops/s min 7692005 max 7734481
served_dict summary shared S=2 read=95% uniform ops/s median 15426487 min 15378221 max 15426533 p99.9 median 640 ns rounds 3
served_dict round1 served S=2 read=95% uniform ops/s 2823218 p50 576 p99 768 p99.9 960 ns scheduler ops/s min 1383975 max 1439243
served_dict round2 served S=2 read=95% uniform ops/s 2765069 p50 576 p99 768 p99.9 960 ns scheduler ops/s min 1357318 max 1407751
served_dict round3 served S=2 read=95% uniform ops/s 2776317 p50 576 p99 768 p99.9 960 ns scheduler ops/s min 1376704 max 1399613
served_dict summary served S=2 read=95% uniform ops/s median 2776317 min 2765069 max 2823218 p99.9 median 960 ns rounds 3
served_dict round1 shared S=2 read=5% uniform ops/s 3100475 p50 576 p99 960 p99.9 36864 ns scheduler ops/s min 1532966 max 1567509
served_dict round2 shared S=2 read=5% uniform ops/s 2906397 p50 576 p99 960 p99.9 36864 ns scheduler ops/s min 1412761 max 1493636
served_dict round3 shared S=2 read=5% uniform ops/s 3092294 p50 576 p99 960 p99.9 36864 ns scheduler ops/s min 1524266 max 1568028
served_dict summary shared S=2 read=5% uniform ops/s median 3092294 min 2906397 max 3100475 p99.9 median 36864 ns rounds 3
served_dict round1 served S=2 read=5% uniform ops/s 2840634 p50 576 p99 768 p99.9 960 ns scheduler ops/s min 1407586 max 1433048
served_dict round2 served S=2 read=5% uniform ops/s 2898453 p50 576 p99 768 p99.9 960 ns scheduler ops/s min 1441419 max 1457034
served_dict round3 served S=2 read=5% uniform ops/s 2786845 p50 576 p99 768 p99.9 960 ns scheduler ops/s min 1391292 max 1395553
served_dict summary served S=2 read=5% uniform ops/s median 2840634 min 2786845 max 2898453 p99.9 median 960 ns rounds 3
served_dict round1 shared S=4 read=95% uniform ops/s 26917928 p50 96 p99 576 p99.9 768 ns scheduler ops/s min 6718284 max 6742344
served_dict round2 shared S=4 read=95% uniform ops/s 24941519 p50 96 p99 640 p99.9 1024 ns scheduler ops/s min 5443447 max 6933120
served_dict round3 shared S=4 read=95% uniform ops/s 26406196 p50 96 p99 576 p99.9 896 ns scheduler ops/s min 6523053 max 6665331
served_dict summary shared S=4 read=95% uniform ops/s median 26406196 min 24941519 max 26917928 p99.9 median 896 ns rounds 3
served_dict round1 served S=4 read=95% uniform ops/s 4366947 p50 768 p99 1280 p99.9 2816 ns scheduler ops/s min 1037515 max 1116351
served_dict round2 served S=4 read=95% uniform ops/s 4489118 p50 768 p99 1152 p99.9 2816 ns scheduler ops/s min 1071831 max 1160285
served_dict round3 served S=4 read=95% uniform ops/s 4412808 p50 768 p99 1280 p99.9 2816 ns scheduler ops/s min 1059085 max 1120880
served_dict summary served S=4 read=95% uniform ops/s median 4412808 min 4366947 max 4489118 p99.9 median 2816 ns rounds 3
served_dict round1 shared S=4 read=5% uniform ops/s 3807240 p50 896 p99 2048 p99.9 36864 ns scheduler ops/s min 924038 max 984957
served_dict round2 shared S=4 read=5% uniform ops/s 3744417 p50 896 p99 2048 p99.9 40960 ns scheduler ops/s min 890687 max 954911
served_dict round3 shared S=4 read=5% uniform ops/s 3824457 p50 896 p99 1920 p99.9 40960 ns scheduler ops/s min 934236 max 976457
served_dict summary shared S=4 read=5% uniform ops/s median 3807240 min 3744417 max 3824457 p99.9 median 40960 ns rounds 3
served_dict round1 served S=4 read=5% uniform ops/s 4321281 p50 768 p99 1280 p99.9 3072 ns scheduler ops/s min 1018513 max 1167684
served_dict round2 served S=4 read=5% uniform ops/s 4509614 p50 768 p99 1280 p99.9 2816 ns scheduler ops/s min 1057979 max 1242412
served_dict round3 served S=4 read=5% uniform ops/s 4412373 p50 768 p99 1280 p99.9 2816 ns scheduler ops/s min 1044007 max 1177310
served_dict summary served S=4 read=5% uniform ops/s median 4412373 min 4321281 max 4509614 p99.9 median 2816 ns rounds 3
```

## bench_task_park

```
park/wake cycles : 200000
total            : 0.0307 s
per cycle        : 153.5 ns
```

## How to reproduce

```bat
cmake -S . -B build-bench -DVELO_BUILD_BENCH=ON -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake -DVCPKG_TARGET_TRIPLET=x64-windows
cmake --build build-bench --config Release -- /m:8
python tools/bench_report.py --build-dir build-bench --config Release --out docs/reports/0.1.5/windows
```

Every bench binary above ran in a Job object, 8 GiB committed per process, with a 600s clock each (VELO_BENCH_REPORT_MEM_KB / VELO_BENCH_REPORT_TIMEOUT_S override them), matching this repo's "cage anything that runs generated or known-broken code" rule.
