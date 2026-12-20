<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.4 benchmark report

| Field | Value |
|---|---|
| Timestamp (UTC) | 2026-12-02T05:39:35Z |
| Timestamp (local) | 2026-12-02 07:39:35 +0200 |
| Velo version | 0.1.4 |
| CPU | Apple M6 (12 cores / 12 threads) |
| Cache | L1d 128 KiB / L2 20480 KiB / L3 n/a (sysctl reports no L3 cache) |
| Memory | 16.0 GB |
| OS | macOS 27.0 (26A425) (kernel 27.0.0) |
| Compiler | Apple clang version 21.0.0 (clang-2100.4.1.1) |
| libc | libSystem (macOS 27.0) (dynamic) |
| Git hash | 1ce017285 (clean) |
| Git hash (full) | 1ce01728504ff0885ea5e69a0c835b5d327a45fc |
| Build type | Release |
| VELO_TENSOR_ACCEL | ON |
| VELO_HAVE_CBLAS | 1 |
| VELO_EXTERN (FFI) | ON |
| VELO_HAVE_SQLITE3 | 1 |
| CPU affinity | off |
| Load average (1/5/15m) | 1.99 3.85 4.29 |
| Bench CPUs | unpinned (macOS: foreground role, macos_qos) |


## bench_bulk

```
into M=10000 N=1000 single          340.8 ns/key
into M=10000 N=1000 auto            228.9 ns/key
into M=10000 N=1000 attempt         190.6 ns/key
into M=10000 N=1000 merge_walk      196.6 ns/key
into M=10000 N=1000 rebuild         545.4 ns/key
into M=10000 N=20000 single          266.1 ns/key
into M=10000 N=20000 auto            119.7 ns/key
into M=10000 N=20000 attempt         145.0 ns/key
into M=10000 N=20000 merge_walk       99.2 ns/key
into M=10000 N=20000 rebuild         104.7 ns/key
sets M=20000 overlap=50% union      single           1.98 ms
sets M=20000 overlap=50% union      auto             0.67 ms
sets M=20000 overlap=50% union      attempt          1.27 ms
sets M=20000 overlap=50% union      merge_walk       0.55 ms
sets M=20000 overlap=50% union      rebuild          0.58 ms
sets M=20000 overlap=50% intersect  single           1.49 ms
sets M=20000 overlap=50% intersect  auto             0.38 ms
sets M=20000 overlap=50% intersect  attempt          1.13 ms
sets M=20000 overlap=50% intersect  rebuild          0.36 ms
sets M=20000 overlap=50% difference single           1.40 ms
sets M=20000 overlap=50% difference auto             0.38 ms
sets M=20000 overlap=50% difference attempt          1.00 ms
sets M=20000 overlap=50% difference rebuild          0.37 ms
into M=10000 N=500 single          135.5 ns/key
into M=10000 N=500 auto            111.9 ns/key
```

## bench_collections

```
hashmap  n=1000     insert    25.2   hit     5.3   miss     3.9   iterate     0.9   ns/op
hashmap  n=10000    insert    14.9   hit     5.1   miss     4.3   iterate     1.0   ns/op
hashmap  n=100000   insert    26.6   hit     5.3   miss     4.3   iterate     4.0   ns/op
hashmap  n=1000000  insert    36.6   hit     9.7   miss     8.4   iterate     7.0   ns/op
spsc     single-thread        push+pop     2.6 ns/pair
spsc     cross-thread (2 OS)  push+pop    49.7 ns/item
mailbox  ring (capacity 1024 ) push+pop     0.6 ns/pair
region    1 chunk(s) of 512 B   create+fill+destroy    32.5 ns/region
region    8 chunk(s) of 512 B   create+fill+destroy   195.2 ns/region
bench_collections: all results verified
```

## bench_lang_eval

```
domain.velo backend benchmark: bytecode VM vs native C
============================================================
bench method: 2 (docs/bench-method.md)
steady state: >= 200 ms per row and backend in 10 batches, 50 ms warm-up; median / min per run, cv = stddev/mean

---- engine phases (single core, 64 engine lives after 9120 warm-up) ----
  boot: scheduler create                 median     1.54 us  min     1.54 us
  boot: cluster boot + worker attach     median     0.08 us  min     0.04 us
  run: queue + run one trivial task      median     0.08 us  min     0.04 us
  shutdown: settle + cluster join        median     0.08 us  min     0.04 us
  shutdown: scheduler destroy            median     0.58 us  min     0.54 us
  boot + shutdown (no run)               median     2.29 us  min     2.25 us
  primitives (each on its own):
  wakeup pipe create + close             median     1.50 us  min     1.46 us
  thread spawn + join                    median     9.21 us  min     7.29 us
  map + first touch + unmap 256 KiB      median     7.23 us  min     6.92 us

---- process start (this harness = the VM's process; 10 spawns) ----
  start: exec to main                    median  2642.06 us  min  2579.88 us
  exit: main to the parent's waitpid     median   196.94 us  min   187.54 us

---- daemon mode (velo --serve; whole requests, 20 each, after 3 discarded) ----
  trivial: velo prog.velo (a process)              median    3433.8 us  min    3398.5 us
  trivial: velo --attach (a client process)        median    3385.7 us  min    3361.9 us
  trivial: veloattach (the small client)           median    2306.2 us  min    1674.0 us
  trivial: client half, cache warm                 median     553.5 us  min     501.4 us
  trivial: client half, uncached                   median    1100.9 us  min     896.7 us
  stdlib imports: velo prog.velo (a process)       median   67318.4 us  min   67007.6 us
  stdlib imports: velo --attach (a client process) median    5046.9 us  min    5005.1 us
  stdlib imports: veloattach (the small client)    median    2896.3 us  min    2817.6 us
  stdlib imports: client half, cache warm          median    2023.2 us  min    1972.4 us
  stdlib imports: client half, uncached            median   64565.1 us  min   64173.2 us

1. straight-line arithmetic (2000 statements/run, no loop/call)
  bytecode VM : median      10.16 us/run  min      10.14 us/run  cv   0.3%  (K=2432 x 10)  196801900 stmts/s
                (first check 1564.3 us; best of 7: check 897.5 us, bytecode compile 435.0 us)
  native C    : median       0.00 us/run  min       0.00 us/run  cv   0.2%  (K=10000000 x 10)  [K at its cap: the C compiler folded the work away]
                (process: start 2493.6 us, exit 194.2 us; compile+link 88 ms, -O2, /usr/bin/cc)
  C speedup   :   n/a (work folded away)

2. compute  (nested loop L=100 => 10000 iters/run, sq() call each)
  bytecode VM : median     384.22 us/run  min     382.33 us/run  cv   1.2%  (K=61 x 10)  26026874 iters/s
                (first check 249.7 us; best of 7: check 94.6 us, bytecode compile 64.4 us)
  native C    : median       5.71 us/run  min       5.61 us/run  cv   3.2%  (K=1745 x 10)  1751704014 iters/s
                (process: start 2516.9 us, exit 201.9 us; compile+link 91 ms, -O2, /usr/bin/cc)
  C speedup   :  67.30x vs VM (medians)

3. run rate (trivial task: return 1) -- per-run floor, one engine life per run
  VM floor    : median       3.03 us/run  min       3.03 us/run  cv   0.2%  (K=7820 x 10)
                (first check 147.3 us; best of 7: check 24.3 us, bytecode compile 19.8 us)
  native floor: median       2.78 us/run  min       2.78 us/run  cv   0.3%  (K=3423 x 10)
                (process: start 2467.8 us, exit 200.4 us; compile+link 75 ms, -O2, /usr/bin/cc)
  C speedup   :   1.09x vs VM (medians)

4. spawn/join (8 children/run; cooperative, single core)
  bytecode VM : median       2.25 us/run  min       2.25 us/run  cv   0.1%  (K=15748 x 10)  3558208 completions/s
                (first check 173.8 us; best of 7: check 40.0 us, bytecode compile 25.7 us)
  native C    : median       0.79 us/run  min       0.77 us/run  cv   1.5%  (K=14888 x 10)  10129403 completions/s
                (process: start 2498.4 us, exit 200.5 us; compile+link 104 ms, -O2, /usr/bin/cc)
  C speedup   :   2.85x vs VM (medians)

5. ackermann ack(3,5) (recursion + if)
  bytecode VM : median     950.46 us/run  min     891.31 us/run  cv   4.3%  (K=27 x 10)
                (first check 209.9 us; best of 7: check 42.9 us, bytecode compile 26.8 us)
  native C    : median      91.86 us/run  min      91.80 us/run  cv   0.0%  (K=160 x 10)
                (process: start 2471.7 us, exit 186.1 us; compile+link 78 ms, -O2, /usr/bin/cc)
  C speedup   :  10.35x vs VM (medians)

6. bubblesort (mutable list, n=120)
  bytecode VM : median     423.07 us/run  min     416.19 us/run  cv   1.3%  (K=53 x 10)
                (first check 190.8 us; best of 7: check 36.2 us, bytecode compile 44.9 us)
  native C    : median       8.08 us/run  min       7.69 us/run  cv   2.7%  (K=1214 x 10)
                (process: start 2505.9 us, exit 199.1 us; compile+link 97 ms, -O2, /usr/bin/cc)
  C speedup   :  52.34x vs VM (medians)

7. mandelbrot (float kernel, 48x32)
  bytecode VM : median    1379.44 us/run  min    1355.27 us/run  cv   1.0%  (K=17 x 10)
                (first check 179.0 us; best of 7: check 36.8 us, bytecode compile 40.6 us)
  native C    : median      22.59 us/run  min      22.58 us/run  cv   0.1%  (K=728 x 10)
                (process: start 2432.3 us, exit 197.1 us; compile+link 81 ms, -O2, /usr/bin/cc)
  C speedup   :  61.06x vs VM (medians)

8. n-queens (recursion + list mutation, n=9)
  bytecode VM : median   13272.17 us/run  min   13201.67 us/run  cv   0.3%  (K=2 x 10)
                (first check 205.3 us; best of 7: check 41.5 us, bytecode compile 43.1 us)
  native C    : median     295.15 us/run  min     230.56 us/run  cv  13.1%  (K=46 x 10)
                (process: start 2519.6 us, exit 192.4 us; compile+link 100 ms, -O2, /usr/bin/cc)
  C speedup   :  44.97x vs VM (medians)

9. binary trees (struct alloc, depth 13)
  bytecode VM : median     884.85 us/run  min     860.10 us/run  cv   2.5%  (K=24 x 10)
                (first check 184.9 us; best of 7: check 35.4 us, bytecode compile 30.3 us)
  native C    : median      37.26 us/run  min      36.35 us/run  cv   5.3%  (K=460 x 10)
                (process: start 2493.5 us, exit 196.2 us; compile+link 93 ms, -O2, /usr/bin/cc)
  C speedup   :  23.75x vs VM (medians)

10. comprehensions (list/set/dict comp over range(300))
  bytecode VM : median      24.81 us/run  min      24.62 us/run  cv   0.4%  (K=1009 x 10)
                (first check 178.8 us; best of 7: check 34.2 us, bytecode compile 32.1 us)
  native C    : median       3.01 us/run  min       2.99 us/run  cv   0.7%  (K=4612 x 10)
                (process: start 2490.3 us, exit 204.1 us; compile+link 109 ms, -O2, /usr/bin/cc)
  C speedup   :   8.24x vs VM (medians)

11. list ops (append/index read+write/len, n=3000)
  bytecode VM : median     296.56 us/run  min     293.45 us/run  cv   0.6%  (K=72 x 10)
                (first check 181.3 us; best of 7: check 30.1 us, bytecode compile 31.1 us)
  native C    : median       4.59 us/run  min       4.59 us/run  cv   0.1%  (K=3474 x 10)
                (process: start 2426.1 us, exit 195.0 us; compile+link 97 ms, -O2, /usr/bin/cc)
  C speedup   :  64.63x vs VM (medians)

12. dict ops (insert + lookup, n=400, hashed)
  bytecode VM : median      29.24 us/run  min      28.78 us/run  cv   1.2%  (K=885 x 10)
                (first check 168.1 us; best of 7: check 30.3 us, bytecode compile 28.7 us)
  native C    : median       2.91 us/run  min       2.90 us/run  cv   0.2%  (K=3000 x 10)
                (process: start 2454.3 us, exit 196.4 us; compile+link 112 ms, -O2, /usr/bin/cc)
  C speedup   :  10.03x vs VM (medians)

13. set ops (add + in, n=400, hashed)
  bytecode VM : median      33.90 us/run  min      33.69 us/run  cv   0.5%  (K=742 x 10)
                (first check 175.7 us; best of 7: check 31.3 us, bytecode compile 30.3 us)
  native C    : median       3.30 us/run  min       3.25 us/run  cv   0.6%  (K=5196 x 10)
                (process: start 2486.2 us, exit 194.8 us; compile+link 105 ms, -O2, /usr/bin/cc)
  C speedup   :  10.28x vs VM (medians)

14. pattern matching (sum dispatch + literal/or/guard, 2000x)
  bytecode VM : median     361.52 us/run  min     356.14 us/run  cv   0.8%  (K=65 x 10)
                (first check 205.3 us; best of 7: check 38.0 us, bytecode compile 35.6 us)
  native C    : median       8.93 us/run  min       8.71 us/run  cv   1.4%  (K=1654 x 10)
                (process: start 2485.5 us, exit 199.9 us; compile+link 96 ms, -O2, /usr/bin/cc)
  C speedup   :  40.48x vs VM (medians)

15. channels (producer/consumer, 500 send/recv)
  bytecode VM : median      29.17 us/run  min      28.79 us/run  cv   1.0%  (K=850 x 10)  17143736 send/recv/s
                (first check 192.2 us; best of 7: check 37.5 us, bytecode compile 36.8 us)
  native C    : median       4.28 us/run  min       4.27 us/run  cv   0.7%  (K=3620 x 10)  116929470 send/recv/s
                (process: start 2437.0 us, exit 206.3 us; compile+link 109 ms, -O2, /usr/bin/cc)
  C speedup   :   6.82x vs VM (medians)

16. strings (concat/str/len/startswith/upper, 500x)
  bytecode VM : median      68.79 us/run  min      67.32 us/run  cv   1.5%  (K=342 x 10)
                (first check 177.6 us; best of 7: check 31.7 us, bytecode compile 34.4 us)
  native C    : median      18.07 us/run  min      17.85 us/run  cv   0.5%  (K=900 x 10)
                (process: start 2438.9 us, exit 192.6 us; compile+link 95 ms, -O2, /usr/bin/cc)
  C speedup   :   3.81x vs VM (medians)

17. HTTP server throughput (50 sequential GET / requests)
  bytecode VM : median    3943.41 us/run  min    3898.15 us/run  cv   0.6%  (K=6 x 10)  12679 req/s
                (first check 6045.5 us; best of 7: check 4674.3 us, bytecode compile 7364.2 us)
  native C    : median    3262.45 us/run  min    3180.84 us/run  cv   1.5%  (K=4 x 10)  15326 req/s
                (process: start 2437.8 us, exit 188.3 us; compile+link 1401 ms, -O2, /usr/bin/cc)
  C speedup   :   1.21x vs VM (medians)

18. HTTPS/TLS round trip (30 fresh handshakes + echo)
  bytecode VM : median   18212.81 us/run  min   18080.75 us/run  cv   0.4%  (K=1 x 10)  1647 handshake+roundtrip/s
                (first check 475.6 us; best of 7: check 165.7 us, bytecode compile 176.6 us)
  native C    : median   21787.67 us/run  min   21688.00 us/run  cv   0.2%  (K=1 x 10)  1377 handshake+roundtrip/s
                (process: start 2442.9 us, exit 201.7 us; compile+link 198 ms, -O2, /usr/bin/cc)
  C speedup   :   0.84x vs VM (medians)

19. text classifier: train (logistic regression, 60 epochs)
  bytecode VM : median   20250.90 us/run  min   19983.75 us/run  cv   0.9%  (K=1 x 10)  2963 epoch/s
                (first check 28948.2 us; best of 7: check 3350.0 us, bytecode compile 7639.5 us)
  native C    : median    9675.48 us/run  min    9655.83 us/run  cv   0.4%  (K=1 x 10)  6201 epoch/s
                (process: start 2493.5 us, exit 191.6 us; compile+link 374 ms, -O2, /usr/bin/cc)
  C speedup   :   2.09x vs VM (medians)

20. text classifier: predict (single-message batches, 500x)
  bytecode VM : median   21969.92 us/run  min   21767.46 us/run  cv   0.4%  (K=1 x 10)  22758 prediction/s
                (first check 28747.5 us; best of 7: check 3353.8 us, bytecode compile 7898.0 us)
  native C    : median   10318.58 us/run  min   10266.17 us/run  cv   0.2%  (K=1 x 10)  48456 prediction/s
                (process: start 2472.9 us, exit 192.5 us; compile+link 376 ms, -O2, /usr/bin/cc)
  C speedup   :   2.13x vs VM (medians)

21. JSON parse (fixed document, 400x)
  bytecode VM : median   11426.28 us/run  min   11378.67 us/run  cv   0.4%  (K=2 x 10)  35007 parse/s
                (first check 2312.0 us; best of 7: check 1617.4 us, bytecode compile 1782.8 us)
  native C    : median     826.61 us/run  min     675.97 us/run  cv   9.0%  (K=22 x 10)  483901 parse/s
                (process: start 2444.4 us, exit 191.8 us; compile+link 229 ms, -O2, /usr/bin/cc)
  C speedup   :  13.82x vs VM (medians)

22. tensor matmul 64x64 F32 (pure-C kernel)
  bytecode VM : median     721.02 us/run  min     718.65 us/run  cv   0.3%  (K=32 x 10)
                (first check 200.7 us; best of 7: check 37.3 us, bytecode compile 34.5 us)
  native C    : median     353.36 us/run  min     353.22 us/run  cv   0.0%  (K=48 x 10)
                (process: start 2513.2 us, exit 198.6 us; compile+link 119 ms, -O2, /usr/bin/cc)
  C speedup   :   2.04x vs VM (medians)

23. tensor matmul 64x64 F32 (CBLAS-accelerated kernel)
  bytecode VM : median     390.18 us/run  min     386.13 us/run  cv   0.6%  (K=55 x 10)
                (first check 196.6 us; best of 7: check 37.0 us, bytecode compile 34.7 us)
  native C    : median      13.63 us/run  min      13.61 us/run  cv   0.1%  (K=1242 x 10)
                (process: start 2502.3 us, exit 195.9 us; compile+link 124 ms, -O2, /usr/bin/cc)
  C speedup   :  28.62x vs VM (medians)

24. keyed: Set[K] hand-written __hash__/__eq__ (n=10k)
  bytecode VM : median    5610.38 us/run  min    5567.62 us/run  cv   0.5%  (K=4 x 10)
                (first check 198.3 us; best of 7: check 40.2 us, bytecode compile 45.5 us)
  native C    : median      89.74 us/run  min      89.41 us/run  cv   0.3%  (K=102 x 10)
                (process: start 2442.4 us, exit 203.3 us; compile+link 113 ms, -O2, /usr/bin/cc)
  C speedup   :  62.52x vs VM (medians)

25. keyed: Set[K] @derive[eq, hash] (n=10k)
  bytecode VM : median    1133.29 us/run  min    1117.94 us/run  cv   1.3%  (K=22 x 10)
                (first check 200.6 us; best of 7: check 41.9 us, bytecode compile 44.8 us)
  native C    : median     114.37 us/run  min     112.51 us/run  cv   1.8%  (K=124 x 10)
                (process: start 2526.8 us, exit 198.7 us; compile+link 115 ms, -O2, /usr/bin/cc)
  C speedup   :   9.91x vs VM (medians)

26. keyed: Set[int] baseline (n=10k)
  bytecode VM : median     833.49 us/run  min     830.26 us/run  cv   0.5%  (K=27 x 10)
                (first check 189.1 us; best of 7: check 31.2 us, bytecode compile 32.5 us)
  native C    : median      80.94 us/run  min      78.17 us/run  cv   3.1%  (K=170 x 10)
                (process: start 2505.6 us, exit 196.0 us; compile+link 105 ms, -O2, /usr/bin/cc)
  C speedup   :  10.30x vs VM (medians)

27. keyed: Dict[K, int] hand-written dunders (n=10k)
  bytecode VM : median    5697.76 us/run  min    5650.11 us/run  cv   0.5%  (K=4 x 10)
                (first check 195.2 us; best of 7: check 40.0 us, bytecode compile 41.6 us)
  native C    : median     137.52 us/run  min      95.47 us/run  cv  16.4%  (K=174 x 10)
                (process: start 2436.0 us, exit 195.6 us; compile+link 117 ms, -O2, /usr/bin/cc)
  C speedup   :  41.43x vs VM (medians)

28. keyed: control -- K(i) built, Set[int] keyed by k.x (n=10k)
  bytecode VM : median    1257.16 us/run  min    1247.42 us/run  cv   0.5%  (K=19 x 10)
                (first check 199.0 us; best of 7: check 42.0 us, bytecode compile 43.3 us)
  native C    : median     210.10 us/run  min     205.67 us/run  cv   1.0%  (K=88 x 10)
                (process: start 2481.6 us, exit 198.9 us; compile+link 112 ms, -O2, /usr/bin/cc)
  C speedup   :   5.98x vs VM (medians)

29. parallel for (CPU-bound, 2000 slots x 300-step LCG; single scheduler)
  bytecode VM : median   13682.86 us/run  min   13505.77 us/run  cv   0.7%  (K=2 x 10)  146168 slots/s
                (first check 203.3 us; best of 7: check 37.9 us, bytecode compile 39.8 us)
  native C    : median    2010.54 us/run  min    2008.20 us/run  cv   0.1%  (K=8 x 10)  994759 slots/s
                (process: start 2473.8 us, exit 197.7 us; compile+link 125 ms, -O2, /usr/bin/cc)
  C speedup   :   6.81x vs VM (medians)

30. spawn fan-out/join in a Domain (500 CPU-bound children; single scheduler)
  bytecode VM : median    3489.58 us/run  min    3432.06 us/run  cv   0.9%  (K=6 x 10)  143284 children/s
                (first check 199.5 us; best of 7: check 40.3 us, bytecode compile 42.6 us)
  native C    : median     505.97 us/run  min     505.84 us/run  cv   0.1%  (K=20 x 10)  988197 children/s
                (process: start 2479.1 us, exit 193.6 us; compile+link 108 ms, -O2, /usr/bin/cc)
  C speedup   :   6.90x vs VM (medians)

31. keyed: Dict[int, int] baseline (n=10k)
  bytecode VM : median     782.56 us/run  min     778.56 us/run  cv   0.8%  (K=29 x 10)
                (first check 176.2 us; best of 7: check 29.3 us, bytecode compile 30.8 us)
  native C    : median      89.02 us/run  min      86.31 us/run  cv   1.8%  (K=140 x 10)
                (process: start 2505.4 us, exit 198.5 us; compile+link 109 ms, -O2, /usr/bin/cc)
  C speedup   :   8.79x vs VM (medians)

32. hot int loop (2M iterations: (s + i*3) % 1000003)
  bytecode VM : median   38564.60 us/run  min   37302.62 us/run  cv   2.4%  (K=1 x 10)  51861028 iters/s
                (first check 162.6 us; best of 7: check 27.8 us, bytecode compile 25.4 us)
  native C    : median    5026.71 us/run  min    5025.20 us/run  cv   0.1%  (K=4 x 10)  397874287 iters/s
                (process: start 2413.7 us, exit 196.1 us; compile+link 82 ms, -O2, /usr/bin/cc)
  C speedup   :   7.67x vs VM (medians)

33. hot float loop (2M iterations: recurrence + compare + accumulate)
  bytecode VM : median   51291.33 us/run  min   49679.08 us/run  cv   2.3%  (K=1 x 10)  38992942 iters/s
                (first check 165.4 us; best of 7: check 31.6 us, bytecode compile 28.5 us)
  native C    : median    3348.07 us/run  min    3346.31 us/run  cv   0.1%  (K=6 x 10)  597358570 iters/s
                (process: start 2423.3 us, exit 195.1 us; compile+link 84 ms, -O2, /usr/bin/cc)
  C speedup   :  15.32x vs VM (medians)

---- size scaling: collections, ns per op (flat = O(1), ~10x per decade = linear) ----

S1. List[int]: append, index read, index write, iterate, slice
  n=1000     VM       25.0 ns/op   native        2.8 ns/op   (8.97x)
  n=10000    VM       58.0 ns/op   native        2.0 ns/op   (29.51x)
  n=100000   VM       54.3 ns/op   native        1.9 ns/op   (29.25x)
  n=1000000  VM       29.0 ns/op   native        1.3 ns/op   (22.09x)

S2. Set[int]: add, lookup (`in`)
  n=1000     VM      100.3 ns/op   native       23.6 ns/op   (4.25x)
  n=10000    VM      111.1 ns/op   native       23.6 ns/op   (4.71x)
  n=100000   VM       97.7 ns/op   native       40.1 ns/op   (2.43x)

S3. Dict[int, int]: set, get, `in`
  n=1000     VM       75.0 ns/op   native       12.6 ns/op   (5.93x)
  n=10000    VM       69.7 ns/op   native       19.5 ns/op   (3.57x)
  n=100000   VM       71.9 ns/op   native       28.8 ns/op   (2.50x)

S4. Dict[str, int]: set, get, `in` (key built by str(i))
  n=1000     VM      164.4 ns/op   native       61.7 ns/op   (2.66x)
  n=10000    VM      133.1 ns/op   native       78.5 ns/op   (1.70x)
  n=100000   VM      118.3 ns/op   native       85.3 ns/op   (1.39x)

S5. str: concat in a loop, split, join
  n=1000     VM       44.1 ns/op   native       14.6 ns/op   (3.03x)
  n=10000    VM       43.1 ns/op   native       38.7 ns/op   (1.11x)
  n=100000   VM       50.6 ns/op   native       18.4 ns/op   (2.75x)

34. JSON encode via to_json() + serialize (order, 400x)
  bytecode VM : median   17710.42 us/run  min   17456.54 us/run  cv   0.7%  (K=2 x 10)  22586 encode/s
                (first check 7453.7 us; best of 7: check 2441.0 us, bytecode compile 2630.9 us)
  native C    : median    3015.89 us/run  min    2959.86 us/run  cv   1.4%  (K=4 x 10)  132631 encode/s
                (process: start 2466.0 us, exit 194.1 us; compile+link 381 ms, -O2, /usr/bin/cc)
  C speedup   :   5.87x vs VM (medians)

35. JSON encode via json.encode, the writer path (order, 400x)
  bytecode VM : median    7237.18 us/run  min    7154.64 us/run  cv   0.6%  (K=3 x 10)  55270 encode/s
                (first check 3419.5 us; best of 7: check 2063.7 us, bytecode compile 2278.4 us)
  native C    : median    1732.00 us/run  min    1717.31 us/run  cv   0.9%  (K=8 x 10)  230947 encode/s
                (process: start 2456.7 us, exit 196.7 us; compile+link 352 ms, -O2, /usr/bin/cc)
  C speedup   :   4.18x vs VM (medians)

36. HTML build + render (10k-row table)
  bytecode VM : median   78791.27 us/run  min   78292.67 us/run  cv   0.3%  (K=1 x 10)  126918 rows/s
                (first check 2739.0 us; best of 7: check 1999.6 us, bytecode compile 1771.5 us)
  native C    : median   11656.46 us/run  min   11554.46 us/run  cv   1.0%  (K=1 x 10)  857894 rows/s
                (process: start 2505.0 us, exit 195.9 us; compile+link 252 ms, -O2, /usr/bin/cc)
  C speedup   :   6.76x vs VM (medians)

37. HTML 2000 cards, builder chain
  bytecode VM : median   35401.48 us/run  min   35309.79 us/run  cv   0.4%  (K=1 x 10)  56495 cards/s
                (first check 2761.7 us; best of 7: check 2037.4 us, bytecode compile 1865.8 us)
  native C    : median   27608.90 us/run  min   26955.62 us/run  cv   1.7%  (K=2 x 10)  72440 cards/s
                (process: start 2489.6 us, exit 192.2 us; compile+link 253 ms, -O2, /usr/bin/cc)
  C speedup   :   1.28x vs VM (medians)

38. HTML 2000 cards, @template
  bytecode VM : median   37111.85 us/run  min   36839.00 us/run  cv   0.8%  (K=1 x 10)  53891 cards/s
                (first check 19599.8 us; best of 7: check 4924.0 us, bytecode compile 11070.2 us)
  native C    : median   24935.74 us/run  min   24736.08 us/run  cv   2.6%  (K=2 x 10)  80206 cards/s
                (process: start 2493.1 us, exit 199.7 us; compile+link 253 ms, -O2, /usr/bin/cc)
  C speedup   :   1.49x vs VM (medians)

---- floor-amortized (per-kernel compute, engine floor divided out) ----

A1. integer hash (100-step LCG x repeat)  (3000 kernels per run)
  bytecode VM : median      1.701 us/kernel  min      1.690 us/kernel  cv   1.3%  (K=4 x 10)
                (first check 179.2 us; best of 7: check 29.2 us, bytecode compile 26.5 us)
  native C    : median      0.293 us/kernel  min      0.293 us/kernel  cv   0.0%  (K=13 x 10)
                (process: start 2508.9 us, exit 203.9 us; compile+link 83 ms, -O2, /usr/bin/cc)
  C speedup   :   5.81x vs VM (medians)

A2. recursion (fibonacci x repeat)  (1000 kernels per run)
  bytecode VM : median     97.973 us/kernel  min     97.496 us/kernel  cv   0.9%  (K=1 x 10)
                (first check 176.0 us; best of 7: check 31.7 us, bytecode compile 26.2 us)
  native C    : median      4.436 us/kernel  min      3.906 us/kernel  cv   7.5%  (K=4 x 10)
                (process: start 2442.7 us, exit 195.1 us; compile+link 84 ms, -O2, /usr/bin/cc)
  C speedup   :  22.08x vs VM (medians)

A3. float kernel (mandelbrot escape x repeat)  (3000 kernels per run)
  bytecode VM : median      3.431 us/kernel  min      3.393 us/kernel  cv   1.7%  (K=2 x 10)
                (first check 183.7 us; best of 7: check 36.7 us, bytecode compile 33.3 us)
  native C    : median      0.090 us/kernel  min      0.090 us/kernel  cv   0.0%  (K=48 x 10)
                (process: start 2523.4 us, exit 200.5 us; compile+link 82 ms, -O2, /usr/bin/cc)
  C speedup   :  38.20x vs VM (medians)

A4. list build+sum (50-element x repeat)  (2000 kernels per run)
  bytecode VM : median      3.369 us/kernel  min      3.352 us/kernel  cv   0.8%  (K=3 x 10)
                (first check 181.6 us; best of 7: check 35.1 us, bytecode compile 36.8 us)
  native C    : median      0.076 us/kernel  min      0.075 us/kernel  cv   0.7%  (K=116 x 10)
                (process: start 2512.6 us, exit 208.7 us; compile+link 96 ms, -O2, /usr/bin/cc)
  C speedup   :  44.17x vs VM (medians)

note: a steady figure is one call of the program's bench_main inside a running engine; the engine's boot and shutdown are the phases above, row 3 is one whole engine life per run.
      first check is one sample of a fresh AST; the rest are the best of 7, later checks re-reading it. Loading is untimed.
```

## bench_multicore

```
bench_multicore: 12 logical CPUs, sweep up to 12 schedulers, scale 100%, cpu affinity off
---- paired: every scheduler shares the cluster sync pair ----
yield       n=1  32768 tasks x 20          0.8371 s     0.783 Mops/s  speedup  1.00x
yield       n=2  32768 tasks x 20          0.4208 s     1.557 Mops/s  speedup  1.99x
yield       n=4  32768 tasks x 20          0.2199 s     2.981 Mops/s  speedup  3.81x
yield       n=8  32768 tasks x 20          0.1180 s     5.556 Mops/s  speedup  7.10x
spawn       n=1  1048575 nodes             0.3564 s     2.942 Mops/s  speedup  1.00x
spawn       n=2  1048575 nodes             0.2610 s     4.017 Mops/s  speedup  1.37x
spawn       n=4  1048575 nodes             0.1440 s     7.284 Mops/s  speedup  2.48x
spawn       n=8  1048575 nodes             0.0929 s    11.291 Mops/s  speedup  3.84x
pingpong    n=1  1 pair x 50000 rt         0.0036 s    27.702 Mops/s  speedup  1.00x  rt latency      72 ns (local mailbox, no bus)
pingpong    n=2  1 pair x 50000 rt         0.1984 s     0.504 Mops/s  speedup  0.02x  rt latency    3967 ns (via bus)
pingpong    n=4  2 pairs x 50000 rt        0.6702 s     0.298 Mops/s  speedup  0.01x  rt latency   13405 ns (via bus)
pingpong    n=8  4 pairs x 50000 rt        0.7561 s     0.529 Mops/s  speedup  0.02x  rt latency   15123 ns (via bus)
imbalance   n=1  200000 tasks, steal on    0.4846 s     0.413 Mops/s  speedup  1.00x
imbalance   n=2  200000 tasks, steal on    0.2607 s     0.767 Mops/s  speedup  1.86x  steal off 0.4846 s (on/off 1.86x)
imbalance   n=4  200000 tasks, steal on    0.1342 s     1.490 Mops/s  speedup  3.61x  steal off 0.4847 s (on/off 3.61x)
imbalance   n=8  200000 tasks, steal on    0.0812 s     2.463 Mops/s  speedup  5.97x  steal off 0.4847 s (on/off 5.97x)
---- unpaired (/u): no sync pair, the velo driver's ordinary cores; an idle core parks passive in a termination group ----
yield/u     n=1  32768 tasks x 20          0.8138 s     0.805 Mops/s  speedup  1.00x  vs paired  1.03x  idled-out 0/1
yield/u     n=2  32768 tasks x 20          0.4201 s     1.560 Mops/s  speedup  1.94x  vs paired  1.00x  idled-out 0/2
yield/u     n=4  32768 tasks x 20          0.2202 s     2.977 Mops/s  speedup  3.70x  vs paired  1.00x  idled-out 0/4
yield/u     n=8  32768 tasks x 20          0.1176 s     5.574 Mops/s  speedup  6.92x  vs paired  1.00x  idled-out 0/8
spawn/u     n=1  1048575 nodes             0.3523 s     2.977 Mops/s  speedup  1.00x  vs paired  1.01x  idled-out 0/1
spawn/u     n=2  1048575 nodes             0.2424 s     4.325 Mops/s  speedup  1.45x  vs paired  1.08x  idled-out 0/2
spawn/u     n=4  1048575 nodes             0.1375 s     7.628 Mops/s  speedup  2.56x  vs paired  1.05x  idled-out 0/4
spawn/u     n=8  1048575 nodes             0.0952 s    11.018 Mops/s  speedup  3.70x  vs paired  0.98x  idled-out 0/8
pingpong/u  n=1  1 pair x 50000 rt         0.0034 s    29.471 Mops/s  speedup  1.00x  vs paired  1.06x  rt latency      68 ns (local mailbox, no bus)
pingpong/u  n=2  1 pair x 50000 rt         0.0883 s     1.133 Mops/s  speedup  0.04x  vs paired  2.25x  rt latency    1766 ns (via bus)
pingpong/u  n=4  2 pairs x 50000 rt        0.1636 s     1.222 Mops/s  speedup  0.04x  vs paired  4.10x  rt latency    3272 ns (via bus)
pingpong/u  n=8  4 pairs x 50000 rt        0.2281 s     1.754 Mops/s  speedup  0.06x  vs paired  3.32x  rt latency    4562 ns (via bus)
imbalance/u n=1  200000 tasks, steal on    0.4846 s     0.413 Mops/s  speedup  1.00x  vs paired  1.00x
imbalance/u n=2  200000 tasks, steal on    0.2616 s     0.765 Mops/s  speedup  1.85x  vs paired  1.00x  steal off 0.4847 s (on/off 1.85x) idled-out 0/2
imbalance/u n=4  200000 tasks, steal on    0.1342 s     1.491 Mops/s  speedup  3.61x  vs paired  1.00x  steal off 0.4847 s (on/off 3.61x) idled-out 0/4
imbalance/u n=8  200000 tasks, steal on    0.0808 s     2.474 Mops/s  speedup  5.99x  vs paired  1.00x  steal off 0.4846 s (on/off 6.00x) idled-out 0/8
bench_multicore: all results verified
```

## bench_ptrie

```
ptrie benchmark (WIDTH=6)  N=500000 keys  M=1000000 churn ops  (bare thread)
------------------------------------------------------------
insert  :   193.1 ns/op        5.18 M/s   (with GC)   ~31944 live bytes/key
find hit :    20.6 ns/find     48.49 M/s
find miss:    14.9 ns/find     66.93 M/s
walk    :     3.4 ns/entry   292.23 M/s
replace :   165.3 ns/op        6.05 M/s   (with GC; reclaim is 29.1 ns/op of that)
reclaim :  7445.6 ns/call    over 3907 calls, steady pending ~1328 nodes
insert  :   203.8 ns/op        4.91 M/s   (compute only, no GC)
------------------------------------------------------------
allocation traffic (malloc+free of 48-byte node blocks):
  2 pairs/op :     5.7 ns/op
  4 pairs/op :     5.7 ns/op
  6 pairs/op :     5.5 ns/op
  8 pairs/op :     5.5 ns/op
  (a build/replace path-copies ~4 nodes for N=500000; compare to replace ns/op above)
------------------------------------------------------------
interpretation (is Phase 4 warranted?):
  - reclamation is 18% of write cost (freeing scattered nodes);
    an arena with bulk reset is where Phase 4 would help writes.
  - live overhead ~31944 bytes/key -> memory is NOT a concern,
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
     1   1     20000        0            0            0      0.000         64    4737278
     1   2     40000    19359          306         6542      0.484        192    3259829
     1   4     80000    41148          233         7917      0.514        252    3883040
     1   8    160000    49290          322        13583      0.308        378    3822603
    64   1      4000        0            0            0      0.000         64    1309561
    64   2      8000     7872          904         5125      0.984        128     933035
    64   4     16000    15919         1181         8083      0.995        128     725032
    64   8     32000    31096         1718        11583      0.972        124     466364
 10000   1       100        0            0            0      0.000         64      14678
 10000   2       200      199        66901        83208      0.995        128      12823
 10000   4       400      399        93060       128958      0.998        126      10790
 10000   8       800      799       128217       215916      0.999        126       7818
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
writers S=4 N=20000 M=20000 own build      7.265 Mops/s     11.0 ms
writers S=4 N=20000 M=20000 own replace    7.702 Mops/s     10.4 ms
writers S=4 N=20000 M=20000 own destroy  410.257 Mops/s      0.2 ms
writers peak RSS 24051712 KB, after 0 KB
```

## bench_regex

```
bench_regex: 1000000-byte subjects, best of 5
row                                       ns/byte    matched
literal-run, group 0 only                    9.81    1000000
alternation*, group 0 only                  10.52    1000000
class+digits, group 0 only                   8.00     999999
non-quantified groups                       20.57    1000000
quantified group (ab)+                       9.41    1000000
quantified group (\d+)(,\d+)*               14.95    1000000
nested quantified ((a|b)c)*                 13.99    1000000
scanner (3 rules)                           13.08    1000000
```

## bench_served_dict

```
tasks per client scheduler: 1
inbox: lanes
qos: USER_INTERACTIVE on every engine thread (no pinning)
served_dict round1 shared S=1 read=95% uniform ops/s 23096946 p50 40 p99 120 p99.9 160 ns scheduler ops/s min 23096946 max 23096946
served_dict round2 shared S=1 read=95% uniform ops/s 23103704 p50 40 p99 120 p99.9 160 ns scheduler ops/s min 23103704 max 23103704
served_dict round3 shared S=1 read=95% uniform ops/s 23022460 p50 40 p99 120 p99.9 160 ns scheduler ops/s min 23022460 max 23022460
served_dict summary shared S=1 read=95% uniform ops/s median 23096946 min 23022460 max 23103704 p99.9 median 160 ns rounds 3
served_dict round1 served S=1 read=95% uniform ops/s 2885725 p50 288 p99 416 p99.9 576 ns scheduler ops/s min 2885725 max 2885725
served_dict round2 served S=1 read=95% uniform ops/s 2839150 p50 288 p99 448 p99.9 512 ns scheduler ops/s min 2839150 max 2839150
served_dict round3 served S=1 read=95% uniform ops/s 2801235 p50 320 p99 448 p99.9 576 ns scheduler ops/s min 2801235 max 2801235
served_dict summary served S=1 read=95% uniform ops/s median 2839150 min 2801235 max 2885725 p99.9 median 576 ns rounds 3
served_dict round1 shared S=1 read=5% uniform ops/s 6512219 p50 120 p99 160 p99.9 3072 ns scheduler ops/s min 6512219 max 6512219
served_dict round2 shared S=1 read=5% uniform ops/s 6485396 p50 120 p99 160 p99.9 3072 ns scheduler ops/s min 6485396 max 6485396
served_dict round3 shared S=1 read=5% uniform ops/s 6493569 p50 120 p99 160 p99.9 3072 ns scheduler ops/s min 6493569 max 6493569
served_dict summary shared S=1 read=5% uniform ops/s median 6493569 min 6485396 max 6512219 p99.9 median 3072 ns rounds 3
served_dict round1 served S=1 read=5% uniform ops/s 2844210 p50 320 p99 416 p99.9 512 ns scheduler ops/s min 2844210 max 2844210
served_dict round2 served S=1 read=5% uniform ops/s 2852681 p50 320 p99 416 p99.9 512 ns scheduler ops/s min 2852681 max 2852681
served_dict round3 served S=1 read=5% uniform ops/s 2839697 p50 320 p99 416 p99.9 512 ns scheduler ops/s min 2839697 max 2839697
served_dict summary served S=1 read=5% uniform ops/s median 2844210 min 2839697 max 2852681 p99.9 median 512 ns rounds 3
served_dict round1 shared S=2 read=95% uniform ops/s 34770655 p50 40 p99 240 p99.9 320 ns scheduler ops/s min 17347007 max 17423648
served_dict round2 shared S=2 read=95% uniform ops/s 34860117 p50 40 p99 240 p99.9 320 ns scheduler ops/s min 17383919 max 17476198
served_dict round3 shared S=2 read=95% uniform ops/s 34854446 p50 40 p99 240 p99.9 320 ns scheduler ops/s min 17378908 max 17475538
served_dict summary shared S=2 read=95% uniform ops/s median 34854446 min 34770655 max 34860117 p99.9 median 320 ns rounds 3
served_dict round1 served S=2 read=95% uniform ops/s 3513448 p50 480 p99 768 p99.9 1280 ns scheduler ops/s min 1748487 max 1764961
served_dict round2 served S=2 read=95% uniform ops/s 3514033 p50 480 p99 768 p99.9 1280 ns scheduler ops/s min 1741764 max 1772269
served_dict round3 served S=2 read=95% uniform ops/s 3515261 p50 480 p99 768 p99.9 1152 ns scheduler ops/s min 1714864 max 1800397
served_dict summary served S=2 read=95% uniform ops/s median 3514033 min 3513448 max 3515261 p99.9 median 1280 ns rounds 3
served_dict round1 shared S=2 read=5% uniform ops/s 6570610 p50 240 p99 448 p99.9 20480 ns scheduler ops/s min 3285177 max 3285433
served_dict round2 shared S=2 read=5% uniform ops/s 6558968 p50 240 p99 448 p99.9 20480 ns scheduler ops/s min 3279356 max 3279612
served_dict round3 shared S=2 read=5% uniform ops/s 6564216 p50 240 p99 448 p99.9 20480 ns scheduler ops/s min 3281980 max 3282236
served_dict summary shared S=2 read=5% uniform ops/s median 6564216 min 6558968 max 6570610 p99.9 median 20480 ns rounds 3
served_dict round1 served S=2 read=5% uniform ops/s 3508283 p50 480 p99 768 p99.9 1280 ns scheduler ops/s min 1720099 max 1788183
served_dict round2 served S=2 read=5% uniform ops/s 3508587 p50 480 p99 768 p99.9 1152 ns scheduler ops/s min 1742815 max 1765772
served_dict round3 served S=2 read=5% uniform ops/s 3505519 p50 480 p99 768 p99.9 1152 ns scheduler ops/s min 1723744 max 1781775
served_dict summary served S=2 read=5% uniform ops/s median 3508283 min 3505519 max 3508587 p99.9 median 1152 ns rounds 3
served_dict round1 shared S=4 read=95% uniform ops/s 56924940 p50 40 p99 320 p99.9 480 ns scheduler ops/s min 14017987 max 14471450
served_dict round2 shared S=4 read=95% uniform ops/s 56900667 p50 40 p99 320 p99.9 480 ns scheduler ops/s min 14097806 max 14311138
served_dict round3 shared S=4 read=95% uniform ops/s 56904962 p50 40 p99 320 p99.9 480 ns scheduler ops/s min 14148813 max 14331266
served_dict summary shared S=4 read=95% uniform ops/s median 56904962 min 56900667 max 56924940 p99.9 median 480 ns rounds 3
served_dict round1 served S=4 read=95% uniform ops/s 5700377 p50 576 p99 1024 p99.9 1408 ns scheduler ops/s min 1397398 max 1471044
served_dict round2 served S=4 read=95% uniform ops/s 5709883 p50 576 p99 1024 p99.9 1408 ns scheduler ops/s min 1390656 max 1454405
served_dict round3 served S=4 read=95% uniform ops/s 5674860 p50 576 p99 1024 p99.9 1792 ns scheduler ops/s min 1384367 max 1465104
served_dict summary served S=4 read=95% uniform ops/s median 5700377 min 5674860 max 5709883 p99.9 median 1408 ns rounds 3
served_dict round1 shared S=4 read=5% uniform ops/s 7554328 p50 448 p99 1152 p99.9 24576 ns scheduler ops/s min 1623727 max 2113986
served_dict round2 shared S=4 read=5% uniform ops/s 7553160 p50 448 p99 1152 p99.9 24576 ns scheduler ops/s min 1618534 max 2132988
served_dict round3 shared S=4 read=5% uniform ops/s 7561544 p50 448 p99 1152 p99.9 24576 ns scheduler ops/s min 1643259 max 2100869
served_dict summary shared S=4 read=5% uniform ops/s median 7554328 min 7553160 max 7561544 p99.9 median 24576 ns rounds 3
served_dict round1 served S=4 read=5% uniform ops/s 5695709 p50 576 p99 1024 p99.9 1408 ns scheduler ops/s min 1385316 max 1474332
served_dict round2 served S=4 read=5% uniform ops/s 5683625 p50 576 p99 1024 p99.9 1408 ns scheduler ops/s min 1387810 max 1474912
served_dict round3 served S=4 read=5% uniform ops/s 5672770 p50 576 p99 1024 p99.9 1536 ns scheduler ops/s min 1381662 max 1455193
served_dict summary served S=4 read=5% uniform ops/s median 5683625 min 5672770 max 5695709 p99.9 median 1408 ns rounds 3
```

## bench_shared_coll

```
# Shared collections through the language (bench/shared_coll)

| Field | Value |
|---|---|
| Timestamp (UTC) | 2026-12-02T05:44:39Z |
| Timestamp (local) | 2026-12-02 07:44:39 +0200 |
| Velo version | 0.1.4 |
| CPU | Apple M6 (12 cores / 12 threads) |
| Cache | L1d 128 KiB / L2 20480 KiB / L3 n/a (sysctl reports no L3 cache) |
| Memory | 16.0 GB |
| OS | macOS 27.0 (26A425) (kernel 27.0.0) |
| Compiler | Apple clang version 21.0.0 (clang-2100.4.1.1) |
| libc | libSystem (macOS 27.0) (dynamic) |
| Git hash | 1ce017285 (DIRTY (uncommitted changes present: docs/reports/0.1.4/)) |
| Git hash (full) | 1ce01728504ff0885ea5e69a0c835b5d327a45fc |
| Build type | Release |
| VELO_TENSOR_ACCEL | ON |
| VELO_HAVE_CBLAS | 1 |
| VELO_EXTERN (FFI) | ON |
| VELO_HAVE_SQLITE3 | 1 |
| CPU affinity | off |
| Load average (1/5/15m) | 11.12 7.06 5.41 |


Profile `report`, build `build-rel`. 1-minute load at run start: min 2.22, max 15.17; at the end 11.12. A row measured above load 1 is not an idle-box number.

## Speed (Mops/s, best of the trials ± spread)

W = S client tasks, one per scheduler. `served` is the served Dict (every op one message to its owner task, gitea #1189), `sv/sh` it over the shared Dict; `ratio` is the shared Dict over the best control (owner or batching owner) at the same S; `active` counts the schedulers whose slice time reached a tenth of the busiest one's in the shared Dict run (VELO_SCHEDSTATS). The floor rows are one task: a local `Dict` and a `shared Dict`.

### native, rand keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 55.90 | | | | | | |
| 99 | shared Dict floor | 51.90 | | | | | | |
| 99 | 1 | 51.75 | 8.70 | 0.17x | 6.71 | 46.66 | 1.1x | 1/1 |
| 99 | 8 | 179.38 | 3.15 | 0.02x | 1.02 | 32.74 | 5.5x | 8/8 |
| 99 | 32 | 187.35 | 2.30 | 0.01x | 0.23 | 9.25 | 20.3x | 32/32 |
| 90 | Dict floor | 59.88 | | | | | | |
| 90 | shared Dict floor | 35.97 | | | | | | |
| 90 | 1 | 35.80 | 8.68 | 0.24x | 6.62 | 44.05 | 0.8x | 1/1 |
| 90 | 8 | 49.36 | 3.08 | 0.06x | 1.05 | 17.18 | 2.9x | 8/8 |
| 90 | 32 | 39.09 | 1.86 | 0.05x | 0.26 | 8.19 | 4.8x | 32/32 |
| 50 | Dict floor | 48.38 | | | | | | |
| 50 | shared Dict floor | 14.92 | | | | | | |
| 50 | 1 | 14.99 | 8.50 | 0.57x | 6.29 | 35.18 | 0.4x | 1/1 |
| 50 | 8 | 10.33 | 3.14 | 0.30x | 0.96 | 6.23 | 1.7x | 8/8 |
| 50 | 32 | 7.07 | 2.18 | 0.31x | 0.22 | 3.21 | 2.2x | 32/32 |

### native, dense keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 151.35 | | | | | | |
| 99 | shared Dict floor | 89.86 | | | | | | |
| 99 | 1 | 89.11 | 8.78 | 0.10x | 6.75 | 55.62 | 1.6x | 1/1 |
| 99 | 8 | 267.16 | 3.11 | 0.01x | 1.00 | 37.03 | 7.2x | 8/8 |
| 99 | 32 | 274.88 | 2.36 | 0.01x | 0.32 | 9.20 | 29.9x | 32/32 |
| 90 | Dict floor | 119.45 | | | | | | |
| 90 | shared Dict floor | 55.25 | | | | | | |
| 90 | 1 | 55.16 | 8.75 | 0.16x | 6.68 | 53.16 | 1.0x | 1/1 |
| 90 | 8 | 53.10 | 3.11 | 0.06x | 1.03 | 18.30 | 2.9x | 8/8 |
| 90 | 32 | 23.75 | 2.46 | 0.10x | 0.31 | 8.23 | 2.9x | 32/32 |
| 50 | Dict floor | 63.80 | | | | | | |
| 50 | shared Dict floor | 20.07 | | | | | | |
| 50 | 1 | 20.13 | 8.54 | 0.42x | 6.30 | 38.70 | 0.5x | 1/1 |
| 50 | 8 | 10.48 | 3.11 | 0.30x | 1.01 | 6.45 | 1.6x | 8/8 |
| 50 | 32 | 4.96 | 1.68 | 0.34x | 0.18 | 3.15 | 1.6x | 32/32 |

### native, enum keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 81.95 | | | | | | |
| 99 | shared Dict floor | 95.01 | | | | | | |
| 99 | 1 | 94.68 | - | - | 7.04 | 57.02 | 1.7x | 1/1 |
| 99 | 8 | 286.04 | - | - | 1.02 | 43.90 | 6.5x | 8/8 |
| 99 | 32 | 297.91 | - | - | 0.24 | 10.60 | 28.1x | 32/32 |
| 90 | Dict floor | 117.65 | | | | | | |
| 90 | shared Dict floor | 62.83 | | | | | | |
| 90 | 1 | 63.37 | - | - | 7.04 | 56.16 | 1.1x | 1/1 |
| 90 | 8 | 46.77 | - | - | 1.03 | 42.58 | 1.1x | 8/8 |
| 90 | 32 | 38.17 | - | - | 0.21 | 9.27 | 4.1x | 32/32 |
| 50 | Dict floor | 116.20 | | | | | | |
| 50 | shared Dict floor | 26.24 | | | | | | |
| 50 | 1 | 26.18 | - | - | 7.00 | 58.85 | 0.4x | 1/1 |
| 50 | 8 | 9.21 | - | - | 1.04 | 44.92 | 0.2x | 8/8 |
| 50 | 32 | 5.52 | - | - | 0.24 | 9.91 | 0.6x | 32/32 |

### native, str keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 32.08 | | | | | | |
| 99 | shared Dict floor | 22.87 | | | | | | |
| 99 | 1 | 22.93 | - | - | 6.02 | 28.13 | 0.8x | 1/1 |
| 99 | 8 | 101.78 | - | - | 0.97 | 21.06 | 4.8x | 8/8 |
| 99 | 32 | 118.83 | - | - | 0.29 | 8.84 | 13.4x | 32/32 |
| 90 | Dict floor | 32.85 | | | | | | |
| 90 | shared Dict floor | 18.38 | | | | | | |
| 90 | 1 | 18.33 | - | - | 5.92 | 26.64 | 0.7x | 1/1 |
| 90 | 8 | 42.94 | - | - | 0.97 | 15.08 | 2.8x | 8/8 |
| 90 | 32 | 35.52 | - | - | 0.22 | 8.26 | 4.3x | 32/32 |
| 50 | Dict floor | 26.51 | | | | | | |
| 50 | shared Dict floor | 10.15 | | | | | | |
| 50 | 1 | 10.12 | - | - | 5.56 | 22.01 | 0.5x | 1/1 |
| 50 | 8 | 9.93 | - | - | 1.02 | 7.37 | 1.3x | 8/8 |
| 50 | 32 | 4.69 | - | - | 0.22 | 4.37 | 1.1x | 32/32 |

### vm, rand keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 3.30 | | | | | | |
| 99 | shared Dict floor | 3.11 | | | | | | |
| 99 | 1 | 3.18 | 2.46 | 0.77x | 2.06 | 2.45 | 1.3x | 1/1 |
| 99 | 8 | 16.58 | 2.78 | 0.17x | 1.05 | 5.71 | 2.9x | 8/8 |
| 99 | 32 | 21.22 | 1.73 | 0.08x | 0.43 | 5.73 | 3.7x | 32/32 |
| 90 | Dict floor | 3.20 | | | | | | |
| 90 | shared Dict floor | 3.04 | | | | | | |
| 90 | 1 | 3.08 | 2.52 | 0.82x | 1.97 | 2.37 | 1.3x | 1/1 |
| 90 | 8 | 14.56 | 2.88 | 0.20x | 1.03 | 4.83 | 3.0x | 8/8 |
| 90 | 32 | 17.92 | 1.46 | 0.08x | 0.36 | 4.24 | 4.2x | 32/32 |
| 50 | Dict floor | 3.11 | | | | | | |
| 50 | shared Dict floor | 2.66 | | | | | | |
| 50 | 1 | 2.71 | 2.45 | 0.90x | 1.97 | 2.27 | 1.2x | 1/1 |
| 50 | 8 | 8.72 | 2.85 | 0.33x | 0.90 | 3.13 | 2.8x | 8/8 |
| 50 | 32 | 8.18 | 0.72 | 0.09x | 0.21 | 1.88 | 4.4x | 32/32 |

### vm, dense keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 3.71 | | | | | | |
| 99 | shared Dict floor | 3.76 | | | | | | |
| 99 | 1 | 3.67 | 2.73 | 0.74x | 2.20 | 2.58 | 1.4x | 1/1 |
| 99 | 8 | 18.72 | 2.88 | 0.15x | 1.04 | 5.76 | 3.3x | 8/8 |
| 99 | 32 | 24.69 | 1.79 | 0.07x | 0.26 | 5.89 | 4.2x | 32/32 |
| 90 | Dict floor | 3.64 | | | | | | |
| 90 | shared Dict floor | 3.47 | | | | | | |
| 90 | 1 | 3.52 | 2.65 | 0.75x | 2.12 | 2.47 | 1.4x | 1/1 |
| 90 | 8 | 16.77 | 2.93 | 0.17x | 0.94 | 5.06 | 3.3x | 8/8 |
| 90 | 32 | 19.85 | 1.84 | 0.09x | 0.36 | 4.36 | 4.5x | 32/32 |
| 50 | Dict floor | 3.36 | | | | | | |
| 50 | shared Dict floor | 3.04 | | | | | | |
| 50 | 1 | 3.03 | 2.60 | 0.86x | 1.97 | 2.36 | 1.3x | 1/1 |
| 50 | 8 | 9.23 | 2.88 | 0.31x | 0.90 | 3.21 | 2.9x | 8/8 |
| 50 | 32 | 4.43 | 1.39 | 0.31x | 0.25 | 1.94 | 2.3x | 32/32 |

### vm, enum keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 3.73 | | | | | | |
| 99 | shared Dict floor | 3.54 | | | | | | |
| 99 | 1 | 3.54 | - | - | 2.16 | 2.56 | 1.4x | 1/1 |
| 99 | 8 | 17.48 | - | - | 0.88 | 5.79 | 3.0x | 8/8 |
| 99 | 32 | 23.63 | - | - | 0.19 | 6.00 | 3.9x | 32/32 |
| 90 | Dict floor | 3.84 | | | | | | |
| 90 | shared Dict floor | 3.56 | | | | | | |
| 90 | 1 | 3.46 | - | - | 2.17 | 2.51 | 1.4x | 1/1 |
| 90 | 8 | 16.25 | - | - | 1.10 | 5.73 | 2.8x | 8/8 |
| 90 | 32 | 21.27 | - | - | 0.44 | 6.03 | 3.5x | 32/32 |
| 50 | Dict floor | 3.46 | | | | | | |
| 50 | shared Dict floor | 3.23 | | | | | | |
| 50 | 1 | 3.26 | - | - | 2.10 | 2.49 | 1.3x | 1/1 |
| 50 | 8 | 9.05 | - | - | 0.90 | 5.27 | 1.7x | 8/8 |
| 50 | 32 | 8.16 | - | - | 0.45 | 5.70 | 1.4x | 32/32 |

### vm, str keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 3.46 | | | | | | |
| 99 | shared Dict floor | 3.15 | | | | | | |
| 99 | 1 | 3.16 | - | - | 2.12 | 2.48 | 1.3x | 1/1 |
| 99 | 8 | 14.66 | - | - | 1.03 | 5.10 | 2.9x | 8/8 |
| 99 | 32 | 18.95 | - | - | 0.47 | 5.30 | 3.6x | 32/32 |
| 90 | Dict floor | 3.40 | | | | | | |
| 90 | shared Dict floor | 3.01 | | | | | | |
| 90 | 1 | 3.06 | - | - | 2.02 | 2.38 | 1.3x | 1/1 |
| 90 | 8 | 13.63 | - | - | 1.07 | 4.46 | 3.1x | 8/8 |
| 90 | 32 | 16.31 | - | - | 0.36 | 3.89 | 4.2x | 32/32 |
| 50 | Dict floor | 3.13 | | | | | | |
| 50 | shared Dict floor | 2.61 | | | | | | |
| 50 | 1 | 2.63 | - | - | 1.91 | 2.30 | 1.1x | 1/1 |
| 50 | 8 | 8.96 | - | - | 0.89 | 2.85 | 3.1x | 8/8 |
| 50 | 32 | 7.53 | - | - | 0.20 | 1.79 | 4.2x | 32/32 |

## Latency (ns, p50 / p99, the lowest over the trials)

Every op of the timed phase is bracketed by a `monotonic_ns()` pair, so each value includes one pair's cost (p50 of a bare pair: native 2 ns, vm 42 ns). The histogram's buckets are 4 ns wide below 16 us. `batch` is one batching-owner round trip of 64 ops. del/ins exist only for the int and str key sets (an enum task owns no key to delete).

### native, mix 99

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | 82 / 126 | 2 / 42 | - |
| rand | floor_shared | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 82 / 126 | 126 / 126 | 82 / 126 | 82 / 126 | - |
| rand | shared | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 82 / 126 | 126 / 166 | 82 / 126 | 82 / 126 | - |
| rand | shared | 8 | 42 / 210 | 42 / 210 | 42 / 166 | 250 / 874 | 290 / 918 | 294 / 834 | 290 / 834 | - |
| rand | shared | 32 | 42 / 250 | 42 / 250 | 42 / 250 | 374 / 1502 | 418 / 1042 | 418 / 1794 | 374 / 1042 | - |
| rand | served | 1 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 210 | 126 / 166 | 126 / 166 | 126 / 166 | - |
| rand | served | 8 | 2166 / 4874 | 2166 / 4918 | 2166 / 4918 | 2210 / 4834 | 2166 / 4794 | 2166 / 4374 | 2166 / 4834 | - |
| rand | served | 32 | 3582 / 73728 | 3582 / 73728 | 3582 / 73728 | 3502 / 90112 | 3542 / 73728 | 3582 / 73728 | 3750 / 90112 | - |
| rand | owner | 1 | 166 / 210 | 166 / 210 | 166 / 210 | 166 / 210 | 166 / 210 | 250 / 294 | 166 / 210 | - |
| rand | owner | 8 | 4458 / 24576 | 4458 / 24576 | 4458 / 24576 | 4502 / 24576 | 4750 / 24576 | 6458 / 24576 | 4374 / 24576 | - |
| rand | owner | 32 | 57344 / 286720 | 57344 / 286720 | 57344 / 286720 | 57344 / 303104 | 57344 / 303104 | 57344 / 319488 | 57344 / 303104 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 874 / 1166 |
| rand | batch | 8 | - | - | - | - | - | - | - | 11210 / 57344 |
| rand | batch | 32 | - | - | - | - | - | - | - | 188416 / 286720 |
| dense | floor | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | 86 / 126 | 2 / 42 | - |
| dense | floor_shared | 1 | 42 / 86 | 42 / 86 | 42 / 82 | 86 / 126 | 126 / 166 | 86 / 126 | 86 / 126 | - |
| dense | shared | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 82 / 126 | 86 / 126 | 82 / 126 | 82 / 126 | - |
| dense | shared | 8 | 42 / 210 | 2 / 210 | 2 / 166 | 250 / 958 | 294 / 1002 | 290 / 918 | 250 / 958 | - |
| dense | shared | 32 | 42 / 250 | 42 / 250 | 2 / 210 | 418 / 1458 | 418 / 1334 | 418 / 1334 | 418 / 1874 | - |
| dense | served | 1 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | - |
| dense | served | 8 | 2166 / 4958 | 2166 / 4918 | 2166 / 4918 | 2210 / 5086 | 2166 / 4794 | 2166 / 4666 | 2166 / 4834 | - |
| dense | served | 32 | 2542 / 40960 | 2542 / 40960 | 2542 / 40960 | 2542 / 57344 | 2582 / 40960 | 2626 / 57344 | 2542 / 40960 | - |
| dense | owner | 1 | 166 / 210 | 166 / 210 | 166 / 210 | 166 / 210 | 166 / 210 | 250 / 294 | 166 / 210 | - |
| dense | owner | 8 | 4458 / 24576 | 4458 / 24576 | 4418 / 24576 | 4710 / 24576 | 4334 / 24576 | 6374 / 24576 | 4582 / 24576 | - |
| dense | owner | 32 | 73728 / 319488 | 73728 / 319488 | 73728 / 319488 | 57344 / 303104 | 73728 / 303104 | 73728 / 319488 | 57344 / 319488 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 666 / 874 |
| dense | batch | 8 | - | - | - | - | - | - | - | 9250 / 57344 |
| dense | batch | 32 | - | - | - | - | - | - | - | 204800 / 286720 |
| enum | floor | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | - | - | - |
| enum | floor_shared | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 42 / 86 | 82 / 126 | - | - | - |
| enum | shared | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 42 / 86 | 82 / 126 | - | - | - |
| enum | shared | 8 | 2 / 210 | 2 / 210 | 2 / 166 | 210 / 958 | 210 / 1042 | - | - | - |
| enum | shared | 32 | 2 / 250 | 2 / 250 | 2 / 210 | 210 / 1082 | 250 / 958 | - | - | - |
| enum | owner | 1 | 166 / 166 | 126 / 166 | 166 / 210 | 166 / 210 | 166 / 210 | - | - | - |
| enum | owner | 8 | 4626 / 24576 | 4626 / 24576 | 4626 / 24576 | 4666 / 24576 | 4418 / 24576 | - | - | - |
| enum | owner | 32 | 57344 / 303104 | 57344 / 303104 | 57344 / 303104 | 57344 / 303104 | 57344 / 319488 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 710 / 918 |
| enum | batch | 8 | - | - | - | - | - | - | - | 6290 / 40960 |
| enum | batch | 32 | - | - | - | - | - | - | - | 221184 / 319488 |
| str | floor | 1 | 42 / 42 | 42 / 42 | 42 / 42 | 42 / 42 | 42 / 42 | 126 / 166 | 42 / 3250 | - |
| str | floor_shared | 1 | 42 / 86 | 42 / 86 | 42 / 86 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | - |
| str | shared | 1 | 42 / 86 | 42 / 86 | 42 / 86 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | - |
| str | shared | 8 | 82 / 210 | 82 / 210 | 82 / 210 | 374 / 918 | 334 / 958 | 334 / 834 | 374 / 918 | - |
| str | shared | 32 | 82 / 210 | 82 / 210 | 82 / 210 | 418 / 1210 | 418 / 958 | 418 / 1002 | 418 / 1002 | - |
| str | owner | 1 | 126 / 210 | 126 / 210 | 166 / 210 | 166 / 210 | 166 / 210 | 250 / 294 | 166 / 250 | - |
| str | owner | 8 | 4250 / 24576 | 4210 / 24576 | 4250 / 24576 | 4002 / 24576 | 4418 / 24576 | 6002 / 24576 | 4334 / 24576 | - |
| str | owner | 32 | 57344 / 303104 | 57344 / 303104 | 57344 / 303104 | 57344 / 319488 | 57344 / 335872 | 57344 / 335872 | 57344 / 303104 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 1790 / 2166 |
| str | batch | 8 | - | - | - | - | - | - | - | 24576 / 40960 |
| str | batch | 32 | - | - | - | - | - | - | - | 221184 / 286720 |

### native, mix 90

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | 82 / 126 | 2 / 42 | - |
| rand | floor_shared | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 82 / 126 | 86 / 126 | 82 / 126 | 82 / 126 | - |
| rand | shared | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 82 / 126 | 86 / 126 | 82 / 126 | 82 / 126 | - |
| rand | shared | 8 | 42 / 334 | 42 / 334 | 42 / 334 | 418 / 7542 | 458 / 4874 | 458 / 7250 | 374 / 2582 | - |
| rand | shared | 32 | 126 / 418 | 86 / 418 | 86 / 418 | 834 / 14086 | 834 / 13502 | 834 / 13710 | 710 / 11418 | - |
| rand | served | 1 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | - |
| rand | served | 8 | 2166 / 5042 | 2166 / 5002 | 2166 / 4958 | 2166 / 5086 | 2166 / 5126 | 2166 / 4794 | 2166 / 5166 | - |
| rand | served | 32 | 3582 / 253952 | 3582 / 253952 | 3582 / 253952 | 3582 / 253952 | 3582 / 253952 | 3582 / 253952 | 3586 / 253952 | - |
| rand | owner | 1 | 126 / 210 | 166 / 210 | 166 / 210 | 166 / 210 | 166 / 210 | 210 / 294 | 166 / 210 | - |
| rand | owner | 8 | 4458 / 24576 | 4502 / 24576 | 4458 / 24576 | 4542 / 24576 | 4502 / 24576 | 6166 / 24576 | 4374 / 24576 | - |
| rand | owner | 32 | 122880 / 303104 | 122880 / 303104 | 122880 / 303104 | 155648 / 303104 | 139264 / 319488 | 155648 / 319488 | 139264 / 303104 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 958 / 1250 |
| rand | batch | 8 | - | - | - | - | - | - | - | 24576 / 40960 |
| rand | batch | 32 | - | - | - | - | - | - | - | 237568 / 286720 |
| dense | floor | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | 82 / 126 | 2 / 42 | - |
| dense | floor_shared | 1 | 42 / 86 | 42 / 86 | 42 / 82 | 126 / 126 | 126 / 126 | 86 / 126 | 86 / 126 | - |
| dense | shared | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 82 / 126 | 82 / 126 | 82 / 126 | 82 / 126 | - |
| dense | shared | 8 | 42 / 294 | 42 / 334 | 42 / 250 | 502 / 10334 | 502 / 11210 | 502 / 12750 | 458 / 10166 | - |
| dense | shared | 32 | 42 / 294 | 42 / 294 | 2 / 250 | 2586 / 90112 | 1126 / 73728 | 2002 / 90112 | 794 / 73728 | - |
| dense | served | 1 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | - |
| dense | served | 8 | 2166 / 4958 | 2166 / 5002 | 2166 / 5002 | 2166 / 5002 | 2166 / 5002 | 2166 / 5082 | 2166 / 4918 | - |
| dense | served | 32 | 3502 / 155648 | 3502 / 155648 | 3502 / 155648 | 3542 / 139264 | 3502 / 139264 | 3542 / 155648 | 3502 / 139264 | - |
| dense | owner | 1 | 126 / 210 | 166 / 210 | 166 / 210 | 166 / 210 | 166 / 210 | 210 / 294 | 166 / 210 | - |
| dense | owner | 8 | 4542 / 24576 | 4542 / 24576 | 4542 / 24576 | 4582 / 24576 | 4710 / 24576 | 6294 / 24576 | 4542 / 24576 | - |
| dense | owner | 32 | 90112 / 303104 | 90112 / 303104 | 90112 / 303104 | 90112 / 319488 | 90112 / 303104 | 90112 / 303104 | 90112 / 303104 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 750 / 1002 |
| dense | batch | 8 | - | - | - | - | - | - | - | 24576 / 40960 |
| dense | batch | 32 | - | - | - | - | - | - | - | 237568 / 286720 |
| enum | floor | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | - | - | - |
| enum | floor_shared | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 42 / 86 | 42 / 86 | - | - | - |
| enum | shared | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 42 / 86 | 42 / 86 | - | - | - |
| enum | shared | 8 | 42 / 250 | 42 / 250 | 42 / 210 | 458 / 9958 | 502 / 10418 | - | - | - |
| enum | shared | 32 | 42 / 458 | 42 / 458 | 42 / 418 | 666 / 73728 | 710 / 40960 | - | - | - |
| enum | owner | 1 | 166 / 166 | 166 / 166 | 166 / 210 | 166 / 210 | 166 / 210 | - | - | - |
| enum | owner | 8 | 4666 / 24576 | 4666 / 24576 | 4666 / 24576 | 4582 / 24576 | 4626 / 24576 | - | - | - |
| enum | owner | 32 | 57344 / 303104 | 57344 / 303104 | 57344 / 303104 | 57344 / 303104 | 57344 / 303104 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 666 / 874 |
| enum | batch | 8 | - | - | - | - | - | - | - | 6126 / 40960 |
| enum | batch | 32 | - | - | - | - | - | - | - | 139264 / 286720 |
| str | floor | 1 | 42 / 42 | 42 / 42 | 42 / 42 | 42 / 42 | 42 / 42 | 86 / 126 | 42 / 1126 | - |
| str | floor_shared | 1 | 42 / 86 | 42 / 86 | 42 / 86 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | - |
| str | shared | 1 | 42 / 86 | 42 / 86 | 42 / 86 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | - |
| str | shared | 8 | 82 / 374 | 82 / 374 | 86 / 374 | 418 / 6250 | 418 / 4126 | 418 / 6042 | 374 / 2626 | - |
| str | shared | 32 | 126 / 418 | 126 / 418 | 126 / 418 | 666 / 6082 | 666 / 4626 | 710 / 5710 | 626 / 4418 | - |
| str | owner | 1 | 126 / 210 | 126 / 210 | 166 / 210 | 166 / 210 | 166 / 210 | 250 / 294 | 166 / 210 | - |
| str | owner | 8 | 4418 / 24576 | 4418 / 24576 | 4458 / 24576 | 4458 / 24576 | 4334 / 24576 | 5542 / 24576 | 4374 / 24576 | - |
| str | owner | 32 | 57344 / 303104 | 57344 / 303104 | 57344 / 303104 | 57344 / 286720 | 57344 / 286720 | 57344 / 286720 | 57344 / 286720 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 1918 / 2374 |
| str | batch | 8 | - | - | - | - | - | - | - | 24576 / 57344 |
| str | batch | 32 | - | - | - | - | - | - | - | 237568 / 286720 |

### native, mix 50

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | 42 / 86 | 2 / 42 | - |
| rand | floor_shared | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 82 / 126 | 86 / 126 | 82 / 126 | 82 / 126 | - |
| rand | shared | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 82 / 126 | 86 / 126 | 82 / 126 | 82 / 126 | - |
| rand | shared | 8 | 86 / 374 | 86 / 334 | 82 / 334 | 750 / 24576 | 794 / 24576 | 834 / 24576 | 666 / 9586 | - |
| rand | shared | 32 | 126 / 542 | 126 / 542 | 126 / 542 | 958 / 139264 | 1002 / 155648 | 918 / 155648 | 794 / 122880 | - |
| rand | served | 1 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | - |
| rand | served | 8 | 2166 / 4958 | 2166 / 4874 | 2166 / 4918 | 2166 / 5002 | 2166 / 4874 | 2166 / 4918 | 2166 / 4874 | - |
| rand | served | 32 | 3586 / 253952 | 3626 / 253952 | 3626 / 253952 | 3626 / 253952 | 3626 / 253952 | 3586 / 253952 | 3626 / 253952 | - |
| rand | owner | 1 | 166 / 210 | 166 / 210 | 166 / 210 | 166 / 210 | 166 / 210 | 210 / 250 | 166 / 210 | - |
| rand | owner | 8 | 4750 / 24576 | 4790 / 24576 | 4750 / 24576 | 4918 / 24576 | 4834 / 24576 | 6542 / 24576 | 4750 / 24576 | - |
| rand | owner | 32 | 172032 / 303104 | 172032 / 303104 | 172032 / 303104 | 188416 / 303104 | 188416 / 303104 | 188416 / 303104 | 188416 / 303104 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 1334 / 1750 |
| rand | batch | 8 | - | - | - | - | - | - | - | 73728 / 106496 |
| rand | batch | 32 | - | - | - | - | - | - | - | 647168 / 827392 |
| dense | floor | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | 82 / 126 | 2 / 42 | - |
| dense | floor_shared | 1 | 42 / 86 | 42 / 86 | 42 / 86 | 126 / 126 | 126 / 126 | 126 / 126 | 86 / 126 | - |
| dense | shared | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 82 / 126 | 82 / 126 | 82 / 126 | 82 / 86 | - |
| dense | shared | 8 | 42 / 334 | 82 / 334 | 42 / 250 | 834 / 4666 | 874 / 7374 | 874 / 24576 | 710 / 4790 | - |
| dense | shared | 32 | 42 / 294 | 42 / 294 | 2 / 250 | 2166 / 122880 | 1210 / 106496 | 2002 / 122880 | 834 / 106496 | - |
| dense | served | 1 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | - |
| dense | served | 8 | 2166 / 4918 | 2166 / 4918 | 2166 / 4834 | 2166 / 4918 | 2166 / 4834 | 2166 / 4874 | 2166 / 4874 | - |
| dense | served | 32 | 3458 / 155648 | 3458 / 155648 | 3502 / 155648 | 3502 / 155648 | 3502 / 155648 | 3502 / 155648 | 3502 / 155648 | - |
| dense | owner | 1 | 166 / 210 | 166 / 210 | 166 / 210 | 126 / 210 | 166 / 210 | 210 / 294 | 166 / 210 | - |
| dense | owner | 8 | 4790 / 24576 | 4710 / 24576 | 4750 / 24576 | 4958 / 24576 | 4834 / 24576 | 6582 / 24576 | 4710 / 24576 | - |
| dense | owner | 32 | 172032 / 303104 | 172032 / 303104 | 172032 / 303104 | 188416 / 303104 | 188416 / 303104 | 188416 / 319488 | 188416 / 303104 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 1210 / 1794 |
| dense | batch | 8 | - | - | - | - | - | - | - | 73728 / 106496 |
| dense | batch | 32 | - | - | - | - | - | - | - | 663552 / 811008 |
| enum | floor | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | - | - | - |
| enum | floor_shared | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 42 / 86 | 42 / 86 | - | - | - |
| enum | shared | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 42 / 86 | 42 / 86 | - | - | - |
| enum | shared | 8 | 42 / 290 | 42 / 294 | 42 / 250 | 710 / 8958 | 834 / 24576 | - | - | - |
| enum | shared | 32 | 42 / 418 | 42 / 418 | 42 / 418 | 958 / 106496 | 1042 / 106496 | - | - | - |
| enum | owner | 1 | 166 / 166 | 166 / 210 | 166 / 210 | 166 / 166 | 166 / 166 | - | - | - |
| enum | owner | 8 | 4374 / 24576 | 4374 / 24576 | 4334 / 24576 | 4374 / 24576 | 4374 / 24576 | - | - | - |
| enum | owner | 32 | 57344 / 303104 | 57344 / 303104 | 57344 / 303104 | 57344 / 303104 | 57344 / 303104 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 710 / 918 |
| enum | batch | 8 | - | - | - | - | - | - | - | 5794 / 40960 |
| enum | batch | 32 | - | - | - | - | - | - | - | 237568 / 303104 |
| str | floor | 1 | 42 / 42 | 42 / 42 | 42 / 42 | 42 / 42 | 42 / 42 | 86 / 126 | 42 / 874 | - |
| str | floor_shared | 1 | 42 / 86 | 42 / 86 | 42 / 86 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | - |
| str | shared | 1 | 42 / 86 | 42 / 86 | 42 / 86 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | - |
| str | shared | 8 | 126 / 374 | 126 / 374 | 126 / 374 | 834 / 24576 | 834 / 24576 | 834 / 24576 | 710 / 24576 | - |
| str | shared | 32 | 166 / 542 | 166 / 542 | 166 / 542 | 1126 / 106496 | 1126 / 106496 | 1126 / 106496 | 918 / 57344 | - |
| str | owner | 1 | 166 / 210 | 166 / 210 | 166 / 210 | 166 / 210 | 166 / 210 | 250 / 294 | 166 / 210 | - |
| str | owner | 8 | 4542 / 24576 | 4626 / 24576 | 4542 / 24576 | 4626 / 24576 | 4626 / 24576 | 5710 / 24576 | 4418 / 24576 | - |
| str | owner | 32 | 90112 / 303104 | 90112 / 303104 | 90112 / 303104 | 122880 / 303104 | 122880 / 303104 | 122880 / 303104 | 122880 / 303104 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 2374 / 5918 |
| str | batch | 8 | - | - | - | - | - | - | - | 57344 / 90112 |
| str | batch | 32 | - | - | - | - | - | - | - | 466944 / 614400 |

### vm, mix 99

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 86 / 126 | 126 / 126 | 126 / 126 | 166 / 250 | 210 / 250 | 210 / 250 | 166 / 250 | - |
| rand | floor_shared | 1 | 126 / 126 | 126 / 166 | 126 / 166 | 210 / 374 | 250 / 294 | 210 / 290 | 210 / 250 | - |
| rand | shared | 1 | 126 / 126 | 126 / 166 | 126 / 166 | 210 / 294 | 250 / 294 | 210 / 250 | 210 / 290 | - |
| rand | shared | 8 | 126 / 374 | 166 / 374 | 166 / 374 | 458 / 3126 | 502 / 3582 | 502 / 3210 | 502 / 3210 | - |
| rand | shared | 32 | 166 / 374 | 166 / 374 | 166 / 374 | 502 / 3086 | 502 / 3042 | 458 / 3126 | 458 / 3042 | - |
| rand | served | 1 | 166 / 210 | 166 / 250 | 166 / 250 | 210 / 294 | 250 / 290 | 210 / 250 | 210 / 294 | - |
| rand | served | 8 | 1958 / 4250 | 1958 / 4294 | 1958 / 4418 | 1958 / 4082 | 2002 / 4210 | 1958 / 4166 | 2002 / 4918 | - |
| rand | served | 32 | 2666 / 73728 | 2666 / 73728 | 2666 / 90112 | 2750 / 1810432 | 2710 / 73728 | 2582 / 122880 | 2582 / 73728 | - |
| rand | owner | 1 | 294 / 334 | 294 / 334 | 294 / 334 | 374 / 418 | 374 / 458 | 418 / 458 | 374 / 418 | - |
| rand | owner | 8 | 4042 / 24576 | 4042 / 24576 | 3958 / 24576 | 4502 / 24576 | 4626 / 40960 | 5250 / 24576 | 4002 / 24576 | - |
| rand | owner | 32 | 73728 / 303104 | 73728 / 303104 | 73728 / 303104 | 73728 / 286720 | 90112 / 303104 | 90112 / 335872 | 90112 / 286720 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 7710 / 8418 |
| rand | batch | 8 | - | - | - | - | - | - | - | 40960 / 57344 |
| rand | batch | 32 | - | - | - | - | - | - | - | 286720 / 2809856 |
| dense | floor | 1 | 86 / 126 | 86 / 126 | 126 / 126 | 166 / 250 | 210 / 250 | 210 / 250 | 210 / 210 | - |
| dense | floor_shared | 1 | 86 / 126 | 126 / 126 | 126 / 166 | 210 / 250 | 210 / 294 | 210 / 250 | 210 / 250 | - |
| dense | shared | 1 | 86 / 126 | 126 / 126 | 126 / 126 | 210 / 250 | 210 / 294 | 210 / 250 | 210 / 250 | - |
| dense | shared | 8 | 126 / 294 | 126 / 294 | 126 / 294 | 418 / 3458 | 418 / 3126 | 418 / 3042 | 374 / 3334 | - |
| dense | shared | 32 | 126 / 334 | 166 / 334 | 166 / 294 | 458 / 1502 | 418 / 3042 | 418 / 3086 | 418 / 874 | - |
| dense | served | 1 | 166 / 210 | 166 / 210 | 166 / 210 | 210 / 250 | 210 / 290 | 210 / 250 | 210 / 294 | - |
| dense | served | 8 | 1958 / 4126 | 1958 / 4126 | 1958 / 4166 | 1958 / 3834 | 2002 / 4210 | 2042 / 3834 | 2002 / 4334 | - |
| dense | served | 32 | 3502 / 106496 | 3502 / 106496 | 3502 / 106496 | 3626 / 57344 | 3542 / 122880 | 3582 / 1761280 | 3666 / 73728 | - |
| dense | owner | 1 | 290 / 334 | 294 / 334 | 294 / 334 | 374 / 418 | 374 / 458 | 418 / 502 | 374 / 418 | - |
| dense | owner | 8 | 4042 / 24576 | 4042 / 24576 | 4042 / 24576 | 4166 / 40960 | 4666 / 24576 | 5874 / 24576 | 3834 / 40960 | - |
| dense | owner | 32 | 40960 / 286720 | 40960 / 286720 | 40960 / 286720 | 40960 / 303104 | 40960 / 270336 | 40960 / 237568 | 40960 / 270336 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 7834 / 8290 |
| dense | batch | 8 | - | - | - | - | - | - | - | 40960 / 57344 |
| dense | batch | 32 | - | - | - | - | - | - | - | 286720 / 2334720 |
| enum | floor | 1 | 86 / 126 | 86 / 126 | 126 / 166 | 166 / 210 | 210 / 250 | - | - | - |
| enum | floor_shared | 1 | 126 / 126 | 126 / 126 | 126 / 166 | 166 / 250 | 210 / 250 | - | - | - |
| enum | shared | 1 | 126 / 126 | 126 / 166 | 126 / 126 | 166 / 250 | 210 / 250 | - | - | - |
| enum | shared | 8 | 126 / 294 | 126 / 334 | 166 / 334 | 334 / 3002 | 334 / 3126 | - | - | - |
| enum | shared | 32 | 126 / 334 | 166 / 334 | 166 / 334 | 334 / 3002 | 374 / 3002 | - | - | - |
| enum | owner | 1 | 294 / 334 | 294 / 334 | 294 / 334 | 334 / 418 | 374 / 418 | - | - | - |
| enum | owner | 8 | 4334 / 24576 | 4334 / 24576 | 4334 / 24576 | 4374 / 24576 | 4542 / 40960 | - | - | - |
| enum | owner | 32 | 155648 / 303104 | 155648 / 303104 | 155648 / 303104 | 139264 / 303104 | 155648 / 303104 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 8210 / 8710 |
| enum | batch | 8 | - | - | - | - | - | - | - | 40960 / 57344 |
| enum | batch | 32 | - | - | - | - | - | - | - | 286720 / 2564096 |
| str | floor | 1 | 126 / 166 | 126 / 166 | 126 / 166 | 210 / 294 | 210 / 294 | 250 / 294 | 250 / 294 | - |
| str | floor_shared | 1 | 126 / 166 | 166 / 166 | 166 / 210 | 290 / 334 | 290 / 334 | 250 / 418 | 290 / 374 | - |
| str | shared | 1 | 126 / 166 | 166 / 166 | 166 / 166 | 250 / 502 | 290 / 374 | 250 / 374 | 250 / 374 | - |
| str | shared | 8 | 166 / 418 | 210 / 418 | 210 / 418 | 542 / 3166 | 502 / 5666 | 502 / 3166 | 542 / 3502 | - |
| str | shared | 32 | 210 / 458 | 210 / 458 | 210 / 458 | 586 / 3002 | 542 / 1250 | 582 / 1334 | 542 / 2958 | - |
| str | owner | 1 | 294 / 334 | 294 / 334 | 294 / 334 | 374 / 458 | 374 / 458 | 458 / 542 | 374 / 502 | - |
| str | owner | 8 | 4126 / 24576 | 4082 / 24576 | 4082 / 24576 | 4210 / 24576 | 4294 / 24576 | 5710 / 40960 | 3710 / 24576 | - |
| str | owner | 32 | 73728 / 319488 | 73728 / 303104 | 73728 / 319488 | 57344 / 303104 | 57344 / 303104 | 57344 / 319488 | 90112 / 319488 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 9126 / 9918 |
| str | batch | 8 | - | - | - | - | - | - | - | 40960 / 73728 |
| str | batch | 32 | - | - | - | - | - | - | - | 319488 / 2695168 |

### vm, mix 90

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 86 / 126 | 126 / 126 | 126 / 126 | 126 / 210 | 166 / 210 | 210 / 250 | 166 / 210 | - |
| rand | floor_shared | 1 | 126 / 126 | 126 / 126 | 126 / 166 | 210 / 250 | 210 / 250 | 210 / 250 | 210 / 250 | - |
| rand | shared | 1 | 126 / 126 | 126 / 126 | 126 / 166 | 210 / 250 | 210 / 250 | 210 / 250 | 210 / 250 | - |
| rand | shared | 8 | 166 / 502 | 166 / 502 | 166 / 502 | 418 / 2918 | 418 / 1374 | 418 / 2374 | 418 / 1502 | - |
| rand | shared | 32 | 210 / 502 | 210 / 502 | 210 / 502 | 582 / 1874 | 582 / 1418 | 582 / 1502 | 542 / 1334 | - |
| rand | served | 1 | 166 / 210 | 210 / 250 | 166 / 210 | 210 / 250 | 210 / 250 | 210 / 250 | 210 / 250 | - |
| rand | served | 8 | 1918 / 4002 | 1958 / 4082 | 1918 / 4086 | 1958 / 4126 | 1958 / 4126 | 1958 / 4210 | 1958 / 4210 | - |
| rand | served | 32 | 2666 / 73728 | 2710 / 73728 | 2666 / 73728 | 2666 / 73728 | 2666 / 73728 | 2666 / 73728 | 2666 / 73728 | - |
| rand | owner | 1 | 294 / 334 | 294 / 334 | 294 / 334 | 334 / 374 | 334 / 374 | 374 / 458 | 334 / 374 | - |
| rand | owner | 8 | 4042 / 24576 | 4082 / 24576 | 4082 / 24576 | 4334 / 24576 | 4374 / 24576 | 5958 / 24576 | 3874 / 24576 | - |
| rand | owner | 32 | 90112 / 303104 | 90112 / 303104 | 90112 / 303104 | 106496 / 303104 | 106496 / 303104 | 122880 / 303104 | 122880 / 303104 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 8294 / 8918 |
| rand | batch | 8 | - | - | - | - | - | - | - | 57344 / 73728 |
| rand | batch | 32 | - | - | - | - | - | - | - | 417792 / 2711552 |
| dense | floor | 1 | 86 / 126 | 86 / 126 | 126 / 126 | 126 / 210 | 126 / 166 | 210 / 250 | 126 / 210 | - |
| dense | floor_shared | 1 | 86 / 126 | 126 / 126 | 126 / 126 | 166 / 250 | 210 / 250 | 210 / 250 | 210 / 210 | - |
| dense | shared | 1 | 126 / 126 | 126 / 166 | 126 / 126 | 210 / 250 | 210 / 250 | 210 / 250 | 166 / 210 | - |
| dense | shared | 8 | 126 / 418 | 166 / 418 | 166 / 418 | 374 / 2918 | 374 / 1250 | 374 / 2002 | 374 / 1250 | - |
| dense | shared | 32 | 166 / 458 | 166 / 458 | 166 / 418 | 542 / 1586 | 542 / 1294 | 542 / 1418 | 502 / 1418 | - |
| dense | served | 1 | 166 / 210 | 166 / 210 | 166 / 210 | 210 / 250 | 210 / 250 | 210 / 250 | 210 / 250 | - |
| dense | served | 8 | 1918 / 4002 | 1958 / 4126 | 1918 / 4126 | 1958 / 4166 | 1958 / 4250 | 1958 / 4710 | 1958 / 4250 | - |
| dense | served | 32 | 2750 / 90112 | 2750 / 90112 | 2710 / 90112 | 2710 / 90112 | 2750 / 90112 | 2794 / 90112 | 2790 / 90112 | - |
| dense | owner | 1 | 294 / 334 | 294 / 334 | 294 / 334 | 334 / 374 | 334 / 374 | 374 / 458 | 334 / 374 | - |
| dense | owner | 8 | 4626 / 24576 | 4666 / 24576 | 4626 / 24576 | 4710 / 24576 | 4626 / 24576 | 6418 / 24576 | 4542 / 24576 | - |
| dense | owner | 32 | 73728 / 286720 | 73728 / 286720 | 73728 / 286720 | 73728 / 286720 | 73728 / 286720 | 73728 / 303104 | 90112 / 286720 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 8374 / 8958 |
| dense | batch | 8 | - | - | - | - | - | - | - | 57344 / 90112 |
| dense | batch | 32 | - | - | - | - | - | - | - | 417792 / 2842624 |
| enum | floor | 1 | 86 / 126 | 126 / 126 | 126 / 126 | 126 / 210 | 166 / 166 | - | - | - |
| enum | floor_shared | 1 | 126 / 126 | 126 / 166 | 126 / 166 | 166 / 210 | 210 / 210 | - | - | - |
| enum | shared | 1 | 126 / 126 | 126 / 126 | 126 / 166 | 166 / 210 | 210 / 210 | - | - | - |
| enum | shared | 8 | 126 / 418 | 166 / 418 | 166 / 418 | 334 / 1542 | 334 / 958 | - | - | - |
| enum | shared | 32 | 166 / 458 | 166 / 458 | 166 / 458 | 334 / 1042 | 374 / 958 | - | - | - |
| enum | owner | 1 | 290 / 334 | 294 / 334 | 294 / 334 | 334 / 374 | 334 / 374 | - | - | - |
| enum | owner | 8 | 3790 / 24576 | 3834 / 24576 | 3790 / 24576 | 3874 / 24576 | 3794 / 24576 | - | - | - |
| enum | owner | 32 | 57344 / 303104 | 57344 / 303104 | 57344 / 303104 | 57344 / 303104 | 57344 / 303104 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 8502 / 9042 |
| enum | batch | 8 | - | - | - | - | - | - | - | 40960 / 57344 |
| enum | batch | 32 | - | - | - | - | - | - | - | 286720 / 2924544 |
| str | floor | 1 | 126 / 166 | 126 / 166 | 126 / 166 | 166 / 250 | 166 / 210 | 250 / 250 | 166 / 250 | - |
| str | floor_shared | 1 | 126 / 166 | 166 / 166 | 166 / 166 | 250 / 294 | 250 / 294 | 250 / 294 | 250 / 294 | - |
| str | shared | 1 | 166 / 166 | 166 / 166 | 166 / 166 | 250 / 294 | 250 / 294 | 250 / 294 | 250 / 294 | - |
| str | shared | 8 | 210 / 542 | 210 / 542 | 210 / 542 | 502 / 3002 | 502 / 1542 | 502 / 3042 | 458 / 1418 | - |
| str | shared | 32 | 210 / 582 | 250 / 582 | 250 / 586 | 626 / 1582 | 586 / 1374 | 626 / 1458 | 582 / 1294 | - |
| str | owner | 1 | 294 / 374 | 294 / 334 | 294 / 374 | 334 / 418 | 334 / 418 | 418 / 458 | 374 / 458 | - |
| str | owner | 8 | 4002 / 24576 | 4002 / 24576 | 4042 / 24576 | 4166 / 24576 | 4002 / 24576 | 5874 / 24576 | 4042 / 24576 | - |
| str | owner | 32 | 57344 / 286720 | 57344 / 286720 | 57344 / 270336 | 57344 / 286720 | 57344 / 270336 | 73728 / 286720 | 73728 / 270336 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 9834 / 11126 |
| str | batch | 8 | - | - | - | - | - | - | - | 57344 / 90112 |
| str | batch | 32 | - | - | - | - | - | - | - | 466944 / 2777088 |

### vm, mix 50

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 86 / 126 | 86 / 126 | 126 / 126 | 126 / 166 | 126 / 166 | 166 / 210 | 126 / 166 | - |
| rand | floor_shared | 1 | 126 / 126 | 126 / 126 | 126 / 166 | 210 / 250 | 210 / 250 | 210 / 250 | 210 / 250 | - |
| rand | shared | 1 | 126 / 126 | 126 / 166 | 126 / 166 | 210 / 250 | 210 / 250 | 210 / 250 | 210 / 250 | - |
| rand | shared | 8 | 210 / 586 | 210 / 586 | 210 / 582 | 542 / 3458 | 582 / 3126 | 542 / 3294 | 542 / 2874 | - |
| rand | shared | 32 | 250 / 586 | 250 / 586 | 250 / 582 | 750 / 2710 | 750 / 2710 | 750 / 2790 | 710 / 2790 | - |
| rand | served | 1 | 166 / 210 | 166 / 210 | 166 / 210 | 210 / 250 | 210 / 250 | 166 / 210 | 210 / 250 | - |
| rand | served | 8 | 1918 / 4126 | 1918 / 4166 | 1918 / 4126 | 1958 / 4294 | 1958 / 4126 | 1958 / 4126 | 1958 / 4166 | - |
| rand | served | 32 | 2666 / 90112 | 2710 / 90112 | 2666 / 90112 | 2626 / 90112 | 2666 / 90112 | 2666 / 90112 | 2666 / 90112 | - |
| rand | owner | 1 | 294 / 334 | 290 / 334 | 294 / 334 | 294 / 374 | 334 / 374 | 374 / 418 | 294 / 374 | - |
| rand | owner | 8 | 5002 / 24576 | 4958 / 24576 | 5002 / 24576 | 5166 / 24576 | 5126 / 24576 | 6918 / 40960 | 5250 / 24576 | - |
| rand | owner | 32 | 122880 / 303104 | 122880 / 303104 | 122880 / 303104 | 221184 / 319488 | 221184 / 319488 | 221184 / 319488 | 221184 / 303104 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 9334 / 10458 |
| rand | batch | 8 | - | - | - | - | - | - | - | 106496 / 139264 |
| rand | batch | 32 | - | - | - | - | - | - | - | 1040384 / 2957312 |
| dense | floor | 1 | 86 / 126 | 86 / 126 | 126 / 126 | 126 / 166 | 126 / 166 | 210 / 210 | 126 / 166 | - |
| dense | floor_shared | 1 | 86 / 126 | 126 / 126 | 126 / 126 | 166 / 210 | 210 / 250 | 210 / 210 | 210 / 210 | - |
| dense | shared | 1 | 126 / 126 | 126 / 126 | 126 / 126 | 166 / 210 | 210 / 250 | 210 / 210 | 210 / 210 | - |
| dense | shared | 8 | 166 / 502 | 166 / 502 | 166 / 418 | 502 / 3418 | 542 / 4126 | 502 / 3918 | 502 / 3582 | - |
| dense | shared | 32 | 210 / 502 | 210 / 502 | 210 / 458 | 874 / 3250 | 874 / 3458 | 834 / 3374 | 874 / 3294 | - |
| dense | served | 1 | 166 / 210 | 166 / 210 | 166 / 210 | 166 / 250 | 210 / 250 | 166 / 250 | 210 / 250 | - |
| dense | served | 8 | 1918 / 4542 | 1918 / 4626 | 1918 / 4710 | 1958 / 4418 | 1958 / 4586 | 1958 / 4502 | 1958 / 4710 | - |
| dense | served | 32 | 3502 / 221184 | 3502 / 204800 | 3458 / 204800 | 3502 / 221184 | 3502 / 221184 | 3502 / 204800 | 3542 / 221184 | - |
| dense | owner | 1 | 294 / 334 | 294 / 334 | 294 / 334 | 294 / 374 | 334 / 374 | 374 / 458 | 334 / 374 | - |
| dense | owner | 8 | 4834 / 24576 | 4958 / 24576 | 4874 / 24576 | 5042 / 24576 | 5002 / 24576 | 6790 / 40960 | 5002 / 24576 | - |
| dense | owner | 32 | 155648 / 303104 | 155648 / 303104 | 155648 / 303104 | 221184 / 319488 | 221184 / 319488 | 221184 / 319488 | 221184 / 319488 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 9502 / 10710 |
| dense | batch | 8 | - | - | - | - | - | - | - | 106496 / 139264 |
| dense | batch | 32 | - | - | - | - | - | - | - | 1024000 / 2695168 |
| enum | floor | 1 | 126 / 126 | 126 / 126 | 126 / 126 | 126 / 166 | 166 / 166 | - | - | - |
| enum | floor_shared | 1 | 126 / 126 | 126 / 166 | 126 / 166 | 166 / 210 | 166 / 210 | - | - | - |
| enum | shared | 1 | 126 / 126 | 126 / 166 | 126 / 166 | 166 / 210 | 166 / 210 | - | - | - |
| enum | shared | 8 | 166 / 458 | 210 / 458 | 210 / 458 | 458 / 4166 | 502 / 4042 | - | - | - |
| enum | shared | 32 | 210 / 458 | 210 / 458 | 210 / 458 | 586 / 2290 | 626 / 2374 | - | - | - |
| enum | owner | 1 | 294 / 334 | 294 / 334 | 294 / 334 | 294 / 374 | 334 / 374 | - | - | - |
| enum | owner | 8 | 4958 / 24576 | 4958 / 24576 | 4958 / 24576 | 5002 / 24576 | 5042 / 24576 | - | - | - |
| enum | owner | 32 | 73728 / 286720 | 73728 / 286720 | 73728 / 286720 | 73728 / 286720 | 73728 / 286720 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 9166 / 10126 |
| enum | batch | 8 | - | - | - | - | - | - | - | 40960 / 73728 |
| enum | batch | 32 | - | - | - | - | - | - | - | 319488 / 2416640 |
| str | floor | 1 | 126 / 166 | 126 / 166 | 126 / 166 | 166 / 210 | 166 / 210 | 210 / 250 | 166 / 210 | - |
| str | floor_shared | 1 | 126 / 166 | 166 / 166 | 166 / 210 | 250 / 294 | 250 / 294 | 250 / 294 | 250 / 294 | - |
| str | shared | 1 | 166 / 166 | 166 / 166 | 166 / 166 | 250 / 294 | 250 / 294 | 250 / 294 | 250 / 294 | - |
| str | shared | 8 | 250 / 626 | 250 / 626 | 250 / 626 | 542 / 4294 | 542 / 3790 | 542 / 3874 | 502 / 3042 | - |
| str | shared | 32 | 290 / 666 | 294 / 666 | 294 / 666 | 834 / 2874 | 834 / 2834 | 834 / 2790 | 750 / 2502 | - |
| str | owner | 1 | 294 / 374 | 294 / 334 | 294 / 334 | 334 / 374 | 334 / 418 | 418 / 458 | 334 / 418 | - |
| str | owner | 8 | 5042 / 24576 | 4958 / 24576 | 5042 / 24576 | 5126 / 24576 | 5166 / 24576 | 7042 / 24576 | 5334 / 24576 | - |
| str | owner | 32 | 204800 / 303104 | 204800 / 303104 | 204800 / 303104 | 204800 / 303104 | 204800 / 303104 | 204800 / 319488 | 204800 / 303104 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 11166 / 13210 |
| str | batch | 8 | - | - | - | - | - | - | - | 122880 / 172032 |
| str | batch | 32 | - | - | - | - | - | - | - | 1105920 / 3104768 |

## Memory (one task builds n keys, then deletes them; RSS)

RSS in MiB from /proc/self/statm: `built` after the build, `drained` right after deleting every key, `settled` after a further 50 ms park; `peak` is VmHWM. bytes/key is (built - base) / n. The lowest over the trials.

| backend | keys | n | collection | bytes/key | vs control | base | built | drained | settled | peak |
|---|---|---|---|---|---|---|---|---|---|---|
| native | seq | 1000000 | Dict | 0 |  | - | - | - | - | - |
| native | seq | 1000000 | shared Dict | 0 |  | - | - | - | - | - |
| native | seq | 1000000 | Set | 0 |  | - | - | - | - | - |
| native | seq | 1000000 | shared Set | 0 |  | - | - | - | - | - |
| native | seq | 20000 | Dict | 0 |  | - | - | - | - | - |
| native | seq | 20000 | shared Dict | 0 |  | - | - | - | - | - |
| native | seq | 20000 | Set | 0 |  | - | - | - | - | - |
| native | seq | 20000 | shared Set | 0 |  | - | - | - | - | - |
| native | rand | 1000000 | Dict | 0 |  | - | - | - | - | - |
| native | rand | 1000000 | shared Dict | 0 |  | - | - | - | - | - |
| native | rand | 1000000 | Set | 0 |  | - | - | - | - | - |
| native | rand | 1000000 | shared Set | 0 |  | - | - | - | - | - |
| native | rand | 20000 | Dict | 0 |  | - | - | - | - | - |
| native | rand | 20000 | shared Dict | 0 |  | - | - | - | - | - |
| native | rand | 20000 | Set | 0 |  | - | - | - | - | - |
| native | rand | 20000 | shared Set | 0 |  | - | - | - | - | - |
| vm | seq | 1000000 | Dict | 0 |  | - | - | - | - | - |
| vm | seq | 1000000 | shared Dict | 0 |  | - | - | - | - | - |
| vm | seq | 1000000 | Set | 0 |  | - | - | - | - | - |
| vm | seq | 1000000 | shared Set | 0 |  | - | - | - | - | - |
| vm | seq | 20000 | Dict | 0 |  | - | - | - | - | - |
| vm | seq | 20000 | shared Dict | 0 |  | - | - | - | - | - |
| vm | seq | 20000 | Set | 0 |  | - | - | - | - | - |
| vm | seq | 20000 | shared Set | 0 |  | - | - | - | - | - |
| vm | rand | 1000000 | Dict | 0 |  | - | - | - | - | - |
| vm | rand | 1000000 | shared Dict | 0 |  | - | - | - | - | - |
| vm | rand | 1000000 | Set | 0 |  | - | - | - | - | - |
| vm | rand | 1000000 | shared Set | 0 |  | - | - | - | - | - |
| vm | rand | 20000 | Dict | 0 |  | - | - | - | - | - |
| vm | rand | 20000 | shared Dict | 0 |  | - | - | - | - | - |
| vm | rand | 20000 | Set | 0 |  | - | - | - | - | - |
| vm | rand | 20000 | shared Set | 0 |  | - | - | - | - | - |

## GC effect (shared Dict readers while churn tasks rewrite it)

Phases: 0 readers alone, 1 readers + churn, 2 readers alone, 3 churn again, 4 readers alone. Read latency is one `d[k]` (ns); `block p99` is the slowest 1% of 1024-read blocks (us), which holds the reader's yields and any reclaim its scheduler runs there. RSS (MiB) is the sampler's last reading in each phase: a limbo that is reclaimed and reused stays flat in phase 3; one that is not climbs again; `-` is a phase the sampler took no sample in (it was stranded behind a task that never yields). yield 0 runs the readers' and churners' loops without a `coop` yield, so their schedulers report no quiescent state while they run. The best trial (lowest RSS at the end).

| backend | churn | yield | churn Mops/s | phase | read Mops/s | p50 | p99 | block p99 (us) | RSS end (MiB) |
|---|---|---|---|---|---|---|---|---|---|
| native | delins | 0 | 6.33 | 0 | 78.37 | 42 | 86 | 73 | - |
| native | delins | 0 | 6.33 | 1 | 43.06 | 82 | 166 | 139 | - |
| native | delins | 0 | 6.33 | 2 | 79.84 | 42 | 86 | 73 | - |
| native | delins | 0 | 6.33 | 3 | 41.55 | 82 | 210 | 139 | - |
| native | delins | 0 | 6.33 | 4 | 80.57 | 42 | 86 | 73 | - |
| native | delins | 1 | 6.30 | 0 | 79.55 | 42 | 86 | 57 | - |
| native | delins | 1 | 6.30 | 1 | 43.31 | 82 | 166 | 139 | - |
| native | delins | 1 | 6.30 | 2 | 79.20 | 42 | 86 | 57 | - |
| native | delins | 1 | 6.30 | 3 | 45.08 | 82 | 166 | 139 | - |
| native | delins | 1 | 6.30 | 4 | 77.50 | 42 | 86 | 57 | - |
| native | replace | 0 | 5.66 | 0 | 79.84 | 42 | 86 | 73 | - |
| native | replace | 0 | 5.66 | 1 | 42.39 | 82 | 210 | 139 | - |
| native | replace | 0 | 5.66 | 2 | 77.60 | 42 | 86 | 73 | - |
| native | replace | 0 | 5.66 | 3 | 41.26 | 82 | 210 | 139 | - |
| native | replace | 0 | 5.66 | 4 | 79.10 | 42 | 86 | 73 | - |
| native | replace | 1 | 5.58 | 0 | 71.12 | 42 | 86 | 106 | - |
| native | replace | 1 | 5.58 | 1 | 42.08 | 82 | 210 | 139 | - |
| native | replace | 1 | 5.58 | 2 | 78.28 | 42 | 86 | 57 | - |
| native | replace | 1 | 5.58 | 3 | 42.73 | 82 | 166 | 139 | - |
| native | replace | 1 | 5.58 | 4 | 78.57 | 42 | 86 | 57 | - |
| vm | delins | 0 | 5.13 | 0 | 13.82 | 86 | 166 | 368 | - |
| vm | delins | 0 | 5.13 | 1 | 12.03 | 166 | 250 | 385 | - |
| vm | delins | 0 | 5.13 | 2 | 13.89 | 126 | 166 | 352 | - |
| vm | delins | 0 | 5.13 | 3 | 11.98 | 166 | 250 | 385 | - |
| vm | delins | 0 | 5.13 | 4 | 13.92 | 126 | 166 | 352 | - |
| vm | delins | 1 | 5.05 | 0 | 13.70 | 86 | 126 | 352 | - |
| vm | delins | 1 | 5.05 | 1 | 11.85 | 166 | 250 | 385 | - |
| vm | delins | 1 | 5.05 | 2 | 13.72 | 126 | 166 | 352 | - |
| vm | delins | 1 | 5.05 | 3 | 11.87 | 166 | 250 | 385 | - |
| vm | delins | 1 | 5.05 | 4 | 13.65 | 126 | 166 | 352 | - |
| vm | replace | 0 | 4.02 | 0 | 13.90 | 86 | 126 | 335 | - |
| vm | replace | 0 | 4.02 | 1 | 11.62 | 166 | 250 | 385 | - |
| vm | replace | 0 | 4.02 | 2 | 14.10 | 86 | 166 | 335 | - |
| vm | replace | 0 | 4.02 | 3 | 11.66 | 166 | 250 | 385 | - |
| vm | replace | 0 | 4.02 | 4 | 13.86 | 126 | 166 | 352 | - |
| vm | replace | 1 | 4.27 | 0 | 13.85 | 86 | 126 | 319 | - |
| vm | replace | 1 | 4.27 | 1 | 11.49 | 166 | 250 | 385 | - |
| vm | replace | 1 | 4.27 | 2 | 13.90 | 86 | 126 | 335 | - |
| vm | replace | 1 | 4.27 | 3 | 11.40 | 166 | 250 | 401 | - |
| vm | replace | 1 | 4.27 | 4 | 13.92 | 86 | 126 | 335 | - |

## Transaction blocks (bench_txn.velo)

W = S tasks. `hot`: every block reads 8 of 16 hot keys and increments the other 8; Mblocks/s for the blocks, the owner task running each block on its Dict (one round trip per block) and the batching owner (B=64 blocks per request). `fair` / `long`: one task runs 64-read or 10^4-read blocks among W-1 one-read-one-write ones; Mblocks/s for all of them and the wide task's own µs per block.

| backend | S | blocks | owner | batch (B=64) |
|---|---|---|---|---|
| native | 2 | 1.27 | 1.42 | 18.66 |
| native | 8 | 0.73 | 0.90 | 17.92 |
| native | 32 | 0.83 | 0.43 | 8.89 |
| vm | 2 | 0.73 | 0.43 | 1.19 |
| vm | 8 | 0.43 | 0.74 | 1.22 |
| vm | 32 | 0.52 | 0.16 | 1.23 |

| backend | shape | S | all blocks | wide µs/block |
|---|---|---|---|---|
| native | fair | 2 | 3.30 | 3.0 |
| native | fair | 8 | 2.17 | 10.4 |
| native | fair | 32 | 2.68 | 138.1 |
| native | long | 2 | 0.28 | 60.7 |
| native | long | 8 | 0.94 | 119.5 |
| native | long | 32 | 1.63 | 304.0 |
| vm | fair | 2 | 2.12 | 6.3 |
| vm | fair | 8 | 1.82 | 11.9 |
| vm | fair | 32 | 1.88 | 212.7 |
| vm | long | 2 | 0.06 | 290.7 |
| vm | long | 8 | 0.31 | 361.2 |
| vm | long | 32 | 0.87 | 565.0 |

## SmallBank (bench_smallbank.velo)

T = S terminals running the OLTP-Bench mix (15% each, SendPayment 25%) on one `shared Dict[int, int]`, 1000 customers, 90% of the picks on the first 10. Committed transactions per second for each type (k/s, best of the trials) over the phase's wall time, so the columns follow the mix; `rolled back` (first trial) is the share of the issued transactions that rolled back (TransactSavings below zero, SendPayment short of funds). The program checks money conservation, the write-check rule and the balance snapshot exactly and exits 1 on a violation; how often a body re-ran is not visible to a velo program.

| backend | T | balance | deposit checking | transact savings | amalgamate | write check | send payment | total | rolled back |
|---|---|---|---|---|---|---|---|---|---|
| native | 1 | 446 | 447 | 269 | 447 | 448 | 307 | 2367 | 21% |
| native | 8 | 281 | 281 | 166 | 280 | 281 | 162 | 1454 | 22% |
| native | 16 | 273 | 272 | 160 | 272 | 272 | 160 | 1411 | 22% |
| vm | 1 | 74 | 74 | 47 | 74 | 75 | 59 | 406 | 19% |
| vm | 8 | 218 | 217 | 132 | 220 | 218 | 161 | 1168 | 20% |
| vm | 16 | 139 | 141 | 84 | 140 | 141 | 99 | 748 | 20% |
```

## bench_task_park

```
park/wake cycles : 200000
total            : 0.0217 s
per cycle        : 108.7 ns
```

## How to reproduce

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build build-rel -j8
tools/bench_report.sh --build-dir build-rel --out docs/reports/0.1.4/macos
```

Every bench binary above was run under `tools/memcap.sh`'s cage (8 GiB / 600s by default -- VELO_BENCH_REPORT_MEM_KB / VELO_BENCH_REPORT_TIMEOUT_S override it), matching this repo's "cage anything that runs generated or known-broken code" rule (bench_lang_eval compiles AND runs ~23 embedded domain.velo programs, both interpreted and natively-compiled).
