<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.4 benchmark report

| Field | Value |
|---|---|
| Timestamp (UTC) | 2026-12-02T05:12:20Z |
| Timestamp (local) | 2026-12-02 07:12:20 +0200 |
| Velo version | 0.1.4 |
| CPU | AMD Ryzen 9 9950X 16-Core Processor (16 cores / 32 threads) |
| Cache | L1d 768 KiB (16 instances) / L2 16 MiB (16 instances) / L3 64 MiB (2 instances) |
| Memory | 30.0 GB |
| OS | Ubuntu 26.04.1 LTS (kernel 7.0.0-38-generic) |
| Compiler | cc (Ubuntu 15.2.0-16ubuntu1) 15.2.0 |
| libc | ldd (Ubuntu GLIBC 2.43-2ubuntu2.7) 2.43 (dynamic) |
| Git hash | 1ce017285 (clean) |
| Git hash (full) | 1ce01728504ff0885ea5e69a0c835b5d327a45fc |
| Build type | Release |
| VELO_TENSOR_ACCEL | ON |
| VELO_HAVE_CBLAS | 1 |
| VELO_EXTERN (FFI) | ON |
| VELO_HAVE_SQLITE3 | 1 |
| CPU affinity | off |
| Load average (1/5/15m) | 0.69 3.25 4.45 |
| Bench CPUs | `taskset -c 2,4` (not: bench_multicore bench_ptrie_writers bench_ptrie_attempts bench_shared_coll) |


## bench_bulk

```
into M=10000 N=1000 single          176.4 ns/key
into M=10000 N=1000 auto            143.3 ns/key
into M=10000 N=1000 attempt         122.8 ns/key
into M=10000 N=1000 merge_walk      178.2 ns/key
into M=10000 N=1000 rebuild         412.8 ns/key
into M=10000 N=20000 single          184.0 ns/key
into M=10000 N=20000 auto            135.8 ns/key
into M=10000 N=20000 attempt         117.8 ns/key
into M=10000 N=20000 merge_walk      126.3 ns/key
into M=10000 N=20000 rebuild         133.7 ns/key
sets M=20000 overlap=50% union      single           2.18 ms
sets M=20000 overlap=50% union      auto             0.88 ms
sets M=20000 overlap=50% union      attempt          1.51 ms
sets M=20000 overlap=50% union      merge_walk       0.86 ms
sets M=20000 overlap=50% union      rebuild          0.95 ms
sets M=20000 overlap=50% intersect  single           2.19 ms
sets M=20000 overlap=50% intersect  auto             0.54 ms
sets M=20000 overlap=50% intersect  attempt          1.24 ms
sets M=20000 overlap=50% intersect  rebuild          0.47 ms
sets M=20000 overlap=50% difference single           1.66 ms
sets M=20000 overlap=50% difference auto             0.47 ms
sets M=20000 overlap=50% difference attempt          1.10 ms
sets M=20000 overlap=50% difference rebuild          0.47 ms
into M=10000 N=500 single          148.2 ns/key
into M=10000 N=500 auto            119.2 ns/key
```

## bench_collections

```
hashmap  n=1000     insert    17.5   hit     4.5   miss     3.5   iterate     0.6   ns/op
hashmap  n=10000    insert    19.8   hit     5.7   miss     5.2   iterate     0.8   ns/op
hashmap  n=100000   insert    34.5   hit     8.2   miss     6.7   iterate     6.1   ns/op
hashmap  n=1000000  insert    75.3   hit    19.3   miss    17.8   iterate    14.7   ns/op
spsc     single-thread        push+pop     0.9 ns/pair
spsc     cross-thread (2 OS)  push+pop     2.4 ns/item
mailbox  ring (capacity 1024 ) push+pop     1.0 ns/pair
region    1 chunk(s) of 512 B   create+fill+destroy    27.1 ns/region
region    8 chunk(s) of 512 B   create+fill+destroy   129.5 ns/region
bench_collections: all results verified
```

## bench_lang_eval

```
domain.velo backend benchmark: bytecode VM vs native C
============================================================
bench method: 2 (docs/bench-method.md)
steady state: >= 200 ms per row and backend in 10 batches, 50 ms warm-up; median / min per run, cv = stddev/mean

---- engine phases (single core, 64 engine lives after 24138 warm-up) ----
  boot: scheduler create                 median     0.41 us  min     0.40 us
  boot: cluster boot + worker attach     median     0.08 us  min     0.08 us
  run: queue + run one trivial task      median     0.14 us  min     0.14 us
  shutdown: settle + cluster join        median     0.08 us  min     0.07 us
  shutdown: scheduler destroy            median     0.46 us  min     0.45 us
  boot + shutdown (no run)               median     1.03 us  min     1.02 us
  primitives (each on its own):
  wakeup pipe create + close             median     0.73 us  min     0.72 us
  thread spawn + join                    median     6.06 us  min     5.41 us
  map + first touch + unmap 256 KiB      median    24.17 us  min    23.83 us

---- process start (this harness = the VM's process; 10 spawns) ----
  start: exec to main                    median  1173.50 us  min  1149.86 us
  exit: main to the parent's waitpid     median    88.22 us  min    84.56 us

---- daemon mode (velo --serve; whole requests, 20 each, after 3 discarded) ----
  trivial: velo prog.velo (a process)              median    2365.4 us  min    2304.3 us
  trivial: velo --attach (a client process)        median    1798.7 us  min    1764.4 us
  trivial: veloattach (the small client)           median     553.8 us  min     543.5 us
  trivial: client half, cache warm                 median     366.5 us  min     358.6 us
  trivial: client half, uncached                   median    1194.0 us  min    1092.3 us
  stdlib imports: velo prog.velo (a process)       median   92821.0 us  min   91759.3 us
  stdlib imports: velo --attach (a client process) median    5580.4 us  min    5454.1 us
  stdlib imports: veloattach (the small client)    median    3948.1 us  min    3895.8 us
  stdlib imports: client half, cache warm          median    3710.4 us  min    3588.8 us
  stdlib imports: client half, uncached            median   91023.8 us  min   89064.1 us

1. straight-line arithmetic (2000 statements/run, no loop/call)
  bytecode VM : median      12.33 us/run  min      12.32 us/run  cv   0.6%  (K=2400 x 10)  162188340 stmts/s
                (first check 9948.7 us; best of 7: check 1173.6 us, bytecode compile 523.6 us)
  native C    : median       0.00 us/run  min       0.00 us/run  cv   1.2%  (K=10000000 x 10)  [K at its cap: the C compiler folded the work away]
                (process: start 137.8 us, exit 27.0 us; compile+link 100 ms, -O2, /usr/bin/cc)
  C speedup   :   n/a (work folded away)

2. compute  (nested loop L=100 => 10000 iters/run, sq() call each)
  bytecode VM : median     444.48 us/run  min     443.20 us/run  cv   0.3%  (K=55 x 10)  22497961 iters/s
                (first check 339.5 us; best of 7: check 128.6 us, bytecode compile 60.0 us)
  native C    : median       9.85 us/run  min       9.84 us/run  cv   0.2%  (K=2542 x 10)  1015524217 iters/s
                (process: start 137.9 us, exit 27.8 us; compile+link 122 ms, -O2, /usr/bin/cc)
  C speedup   :  45.14x vs VM (medians)

3. run rate (trivial task: return 1) -- per-run floor, one engine life per run
  VM floor    : median       2.35 us/run  min       2.35 us/run  cv   0.8%  (K=10000 x 10)
                (first check 195.8 us; best of 7: check 29.5 us, bytecode compile 21.6 us)
  native floor: median       1.95 us/run  min       1.95 us/run  cv   0.6%  (K=10000 x 10)
                (process: start 135.9 us, exit 28.4 us; compile+link 82 ms, -O2, /usr/bin/cc)
  C speedup   :   1.20x vs VM (medians)

4. spawn/join (8 children/run; cooperative, single core)
  bytecode VM : median       2.82 us/run  min       2.82 us/run  cv   0.1%  (K=9986 x 10)  2833601 completions/s
                (first check 238.6 us; best of 7: check 52.4 us, bytecode compile 27.4 us)
  native C    : median       1.76 us/run  min       1.75 us/run  cv   1.0%  (K=20000 x 10)  4554745 completions/s
                (process: start 137.1 us, exit 27.6 us; compile+link 169 ms, -O2, /usr/bin/cc)
  C speedup   :   1.61x vs VM (medians)

5. ackermann ack(3,5) (recursion + if)
  bytecode VM : median     974.68 us/run  min     971.47 us/run  cv   0.2%  (K=25 x 10)
                (first check 261.8 us; best of 7: check 55.3 us, bytecode compile 31.7 us)
  native C    : median      34.47 us/run  min      34.46 us/run  cv   0.4%  (K=725 x 10)
                (process: start 137.3 us, exit 27.0 us; compile+link 85 ms, -O2, /usr/bin/cc)
  C speedup   :  28.28x vs VM (medians)

6. bubblesort (mutable list, n=120)
  bytecode VM : median     502.11 us/run  min     501.39 us/run  cv   0.2%  (K=47 x 10)
                (first check 3565.6 us; best of 7: check 48.0 us, bytecode compile 40.5 us)
  native C    : median       3.00 us/run  min       2.97 us/run  cv   0.6%  (K=8161 x 10)
                (process: start 139.2 us, exit 27.5 us; compile+link 143 ms, -O2, /usr/bin/cc)
  C speedup   : 167.10x vs VM (medians)

7. mandelbrot (float kernel, 48x32)
  bytecode VM : median    1482.51 us/run  min    1480.64 us/run  cv   0.2%  (K=17 x 10)
                (first check 254.5 us; best of 7: check 49.3 us, bytecode compile 40.6 us)
  native C    : median      37.72 us/run  min      37.61 us/run  cv   0.2%  (K=661 x 10)
                (process: start 133.8 us, exit 27.1 us; compile+link 102 ms, -O2, /usr/bin/cc)
  C speedup   :  39.30x vs VM (medians)

8. n-queens (recursion + list mutation, n=9)
  bytecode VM : median   12933.65 us/run  min   12923.57 us/run  cv   0.2%  (K=2 x 10)
                (first check 294.3 us; best of 7: check 59.6 us, bytecode compile 47.1 us)
  native C    : median     558.15 us/run  min     556.73 us/run  cv   0.2%  (K=37 x 10)
                (process: start 134.9 us, exit 28.9 us; compile+link 134 ms, -O2, /usr/bin/cc)
  C speedup   :  23.17x vs VM (medians)

9. binary trees (struct alloc, depth 13)
  bytecode VM : median     980.92 us/run  min     973.14 us/run  cv   0.6%  (K=24 x 10)
                (first check 247.7 us; best of 7: check 50.0 us, bytecode compile 32.6 us)
  native C    : median      27.15 us/run  min      26.79 us/run  cv   1.0%  (K=962 x 10)
                (process: start 139.9 us, exit 28.7 us; compile+link 116 ms, -O2, /usr/bin/cc)
  C speedup   :  36.13x vs VM (medians)

10. comprehensions (list/set/dict comp over range(300))
  bytecode VM : median      32.93 us/run  min      32.82 us/run  cv   0.5%  (K=768 x 10)
                (first check 253.6 us; best of 7: check 47.0 us, bytecode compile 34.5 us)
  native C    : median       4.27 us/run  min       4.26 us/run  cv   0.4%  (K=5836 x 10)
                (process: start 136.7 us, exit 27.5 us; compile+link 184 ms, -O2, /usr/bin/cc)
  C speedup   :   7.72x vs VM (medians)

11. list ops (append/index read+write/len, n=3000)
  bytecode VM : median     392.57 us/run  min     391.24 us/run  cv   0.7%  (K=59 x 10)
                (first check 252.0 us; best of 7: check 43.9 us, bytecode compile 33.5 us)
  native C    : median       2.75 us/run  min       2.75 us/run  cv   0.1%  (K=8283 x 10)
                (process: start 135.6 us, exit 28.2 us; compile+link 136 ms, -O2, /usr/bin/cc)
  C speedup   : 142.52x vs VM (medians)

12. dict ops (insert + lookup, n=400, hashed)
  bytecode VM : median      33.54 us/run  min      33.40 us/run  cv   0.3%  (K=757 x 10)
                (first check 239.4 us; best of 7: check 39.4 us, bytecode compile 29.7 us)
  native C    : median       4.33 us/run  min       4.29 us/run  cv   0.6%  (K=5703 x 10)
                (process: start 142.5 us, exit 29.9 us; compile+link 162 ms, -O2, /usr/bin/cc)
  C speedup   :   7.75x vs VM (medians)

13. set ops (add + in, n=400, hashed)
  bytecode VM : median      48.98 us/run  min      48.76 us/run  cv   0.3%  (K=509 x 10)
                (first check 257.4 us; best of 7: check 38.5 us, bytecode compile 32.9 us)
  native C    : median       2.99 us/run  min       2.98 us/run  cv   0.5%  (K=8207 x 10)
                (process: start 138.3 us, exit 28.4 us; compile+link 172 ms, -O2, /usr/bin/cc)
  C speedup   :  16.39x vs VM (medians)

14. pattern matching (sum dispatch + literal/or/guard, 2000x)
  bytecode VM : median     433.24 us/run  min     432.30 us/run  cv   0.2%  (K=55 x 10)
                (first check 274.0 us; best of 7: check 53.9 us, bytecode compile 42.8 us)
  native C    : median       7.11 us/run  min       7.11 us/run  cv   0.6%  (K=3559 x 10)
                (process: start 140.7 us, exit 27.8 us; compile+link 125 ms, -O2, /usr/bin/cc)
  C speedup   :  60.89x vs VM (medians)

15. channels (producer/consumer, 500 send/recv)
  bytecode VM : median      34.38 us/run  min      34.26 us/run  cv   0.2%  (K=741 x 10)  14541554 send/recv/s
                (first check 269.0 us; best of 7: check 53.7 us, bytecode compile 43.0 us)
  native C    : median       6.31 us/run  min       6.30 us/run  cv   0.2%  (K=3756 x 10)  79224167 send/recv/s
                (process: start 140.6 us, exit 29.9 us; compile+link 187 ms, -O2, /usr/bin/cc)
  C speedup   :   5.45x vs VM (medians)

16. strings (concat/str/len/startswith/upper, 500x)
  bytecode VM : median      88.85 us/run  min      88.38 us/run  cv   0.3%  (K=282 x 10)
                (first check 242.9 us; best of 7: check 41.5 us, bytecode compile 34.5 us)
  native C    : median      14.32 us/run  min      14.28 us/run  cv   0.5%  (K=1769 x 10)
                (process: start 136.8 us, exit 28.6 us; compile+link 144 ms, -O2, /usr/bin/cc)
  C speedup   :   6.20x vs VM (medians)

17. HTTP server throughput (50 sequential GET / requests)
  bytecode VM : median    1274.53 us/run  min    1269.45 us/run  cv   0.6%  (K=26 x 10)  39230 req/s
                (first check 9301.9 us; best of 7: check 7115.3 us, bytecode compile 8713.8 us)
  native C    : median     777.29 us/run  min     774.01 us/run  cv   0.5%  (K=48 x 10)  64326 req/s
                (process: start 142.2 us, exit 27.7 us; compile+link 2448 ms, -O2, /usr/bin/cc)
  C speedup   :   1.64x vs VM (medians)

18. HTTPS/TLS round trip (30 fresh handshakes + echo)
  bytecode VM : median   17107.44 us/run  min   17067.74 us/run  cv   0.2%  (K=1 x 10)  1754 handshake+roundtrip/s
                (first check 666.9 us; best of 7: check 271.3 us, bytecode compile 257.6 us)
  native C    : median   17012.98 us/run  min   16959.11 us/run  cv   0.2%  (K=2 x 10)  1763 handshake+roundtrip/s
                (process: start 340.9 us, exit 51.4 us; compile+link 413 ms, -O2, /usr/bin/cc)
  C speedup   :   1.01x vs VM (medians)

19. text classifier: train (logistic regression, 60 epochs)
  bytecode VM : median   20760.26 us/run  min   20700.16 us/run  cv   1.0%  (K=1 x 10)  2890 epoch/s
                (first check 35399.2 us; best of 7: check 5047.4 us, bytecode compile 8820.0 us)
  native C    : median   12165.99 us/run  min   12158.86 us/run  cv   0.2%  (K=2 x 10)  4932 epoch/s
                (process: start 755.9 us, exit 58.5 us; compile+link 898 ms, -O2, /usr/bin/cc)
  C speedup   :   1.71x vs VM (medians)

20. text classifier: predict (single-message batches, 500x)
  bytecode VM : median   23162.44 us/run  min   23042.80 us/run  cv   0.3%  (K=1 x 10)  21587 prediction/s
                (first check 36699.3 us; best of 7: check 5128.2 us, bytecode compile 8924.9 us)
  native C    : median   12830.89 us/run  min   12780.40 us/run  cv   2.3%  (K=2 x 10)  38968 prediction/s
                (process: start 760.1 us, exit 58.7 us; compile+link 911 ms, -O2, /usr/bin/cc)
  C speedup   :   1.81x vs VM (medians)

21. JSON parse (fixed document, 400x)
  bytecode VM : median   14622.87 us/run  min   14568.41 us/run  cv   0.2%  (K=2 x 10)  27354 parse/s
                (first check 3328.0 us; best of 7: check 2834.9 us, bytecode compile 2236.3 us)
  native C    : median     796.63 us/run  min     795.13 us/run  cv   0.3%  (K=29 x 10)  502118 parse/s
                (process: start 140.6 us, exit 30.2 us; compile+link 673 ms, -O2, /usr/bin/cc)
  C speedup   :  18.36x vs VM (medians)

22. tensor matmul 64x64 F32 (pure-C kernel)
  bytecode VM : median     705.20 us/run  min     693.74 us/run  cv   1.4%  (K=32 x 10)
                (first check 279.7 us; best of 7: check 48.7 us, bytecode compile 40.2 us)
  native C    : median     407.89 us/run  min     407.67 us/run  cv   0.1%  (K=53 x 10)
                (process: start 154.2 us, exit 28.1 us; compile+link 175 ms, -O2, /usr/bin/cc)
  C speedup   :   1.73x vs VM (medians)

23. tensor matmul 64x64 F32 (CBLAS-accelerated kernel)
  bytecode VM : median     588.86 us/run  min     582.70 us/run  cv   1.4%  (K=42 x 10)
                (first check 278.2 us; best of 7: check 50.5 us, bytecode compile 39.2 us)
  native C    : median      14.34 us/run  min      14.28 us/run  cv   0.3%  (K=1213 x 10)
                (process: start 756.3 us, exit 58.9 us; compile+link 205 ms, -O2, /usr/bin/cc)
  C speedup   :  41.06x vs VM (medians)

24. keyed: Set[K] hand-written __hash__/__eq__ (n=10k)
  bytecode VM : median    4684.89 us/run  min    4673.60 us/run  cv   0.2%  (K=5 x 10)
                (first check 290.3 us; best of 7: check 54.1 us, bytecode compile 45.6 us)
  native C    : median      75.49 us/run  min      75.42 us/run  cv   0.1%  (K=335 x 10)
                (process: start 140.5 us, exit 27.8 us; compile+link 194 ms, -O2, /usr/bin/cc)
  C speedup   :  62.06x vs VM (medians)

25. keyed: Set[K] @derive[eq, hash] (n=10k)
  bytecode VM : median    1832.03 us/run  min    1787.06 us/run  cv   0.8%  (K=13 x 10)
                (first check 297.6 us; best of 7: check 56.0 us, bytecode compile 46.3 us)
  native C    : median     211.19 us/run  min     210.08 us/run  cv   0.4%  (K=160 x 10)
                (process: start 146.0 us, exit 29.0 us; compile+link 196 ms, -O2, /usr/bin/cc)
  C speedup   :   8.67x vs VM (medians)

26. keyed: Set[int] baseline (n=10k)
  bytecode VM : median    1077.79 us/run  min    1060.93 us/run  cv   0.9%  (K=22 x 10)
                (first check 256.3 us; best of 7: check 42.2 us, bytecode compile 35.9 us)
  native C    : median     133.14 us/run  min     131.27 us/run  cv   1.8%  (K=161 x 10)
                (process: start 137.1 us, exit 28.7 us; compile+link 163 ms, -O2, /usr/bin/cc)
  C speedup   :   8.10x vs VM (medians)

27. keyed: Dict[K, int] hand-written dunders (n=10k)
  bytecode VM : median    4240.32 us/run  min    4223.94 us/run  cv   0.3%  (K=5 x 10)
                (first check 271.5 us; best of 7: check 52.9 us, bytecode compile 45.0 us)
  native C    : median     169.82 us/run  min     167.45 us/run  cv   0.6%  (K=148 x 10)
                (process: start 135.7 us, exit 28.8 us; compile+link 198 ms, -O2, /usr/bin/cc)
  C speedup   :  24.97x vs VM (medians)

28. keyed: control -- K(i) built, Set[int] keyed by k.x (n=10k)
  bytecode VM : median    1588.25 us/run  min    1526.46 us/run  cv   1.4%  (K=16 x 10)
                (first check 294.1 us; best of 7: check 58.0 us, bytecode compile 48.1 us)
  native C    : median     259.08 us/run  min     258.65 us/run  cv   0.1%  (K=122 x 10)
                (process: start 149.2 us, exit 32.6 us; compile+link 184 ms, -O2, /usr/bin/cc)
  C speedup   :   6.13x vs VM (medians)

29. parallel for (CPU-bound, 2000 slots x 300-step LCG; single scheduler)
  bytecode VM : median   14682.88 us/run  min   14197.40 us/run  cv   1.9%  (K=2 x 10)  136213 slots/s
                (first check 297.5 us; best of 7: check 52.4 us, bytecode compile 45.0 us)
  native C    : median    1804.23 us/run  min    1803.21 us/run  cv   0.3%  (K=12 x 10)  1108509 slots/s
                (process: start 133.1 us, exit 27.6 us; compile+link 215 ms, -O2, /usr/bin/cc)
  C speedup   :   8.14x vs VM (medians)

30. spawn fan-out/join in a Domain (500 CPU-bound children; single scheduler)
  bytecode VM : median    3656.61 us/run  min    3646.82 us/run  cv   0.2%  (K=6 x 10)  136739 children/s
                (first check 285.6 us; best of 7: check 54.2 us, bytecode compile 45.4 us)
  native C    : median     455.51 us/run  min     455.26 us/run  cv   0.1%  (K=45 x 10)  1097675 children/s
                (process: start 131.0 us, exit 27.0 us; compile+link 175 ms, -O2, /usr/bin/cc)
  C speedup   :   8.03x vs VM (medians)

31. keyed: Dict[int, int] baseline (n=10k)
  bytecode VM : median     850.34 us/run  min     849.18 us/run  cv   0.1%  (K=27 x 10)
                (first check 248.5 us; best of 7: check 40.9 us, bytecode compile 34.1 us)
  native C    : median     170.48 us/run  min     167.90 us/run  cv   1.3%  (K=131 x 10)
                (process: start 140.9 us, exit 27.8 us; compile+link 159 ms, -O2, /usr/bin/cc)
  C speedup   :   4.99x vs VM (medians)

32. hot int loop (2M iterations: (s + i*3) % 1000003)
  bytecode VM : median   43462.89 us/run  min   43413.21 us/run  cv   0.1%  (K=1 x 10)  46016263 iters/s
                (first check 224.3 us; best of 7: check 34.9 us, bytecode compile 27.3 us)
  native C    : median    4226.04 us/run  min    4203.79 us/run  cv   1.7%  (K=5 x 10)  473256220 iters/s
                (process: start 135.9 us, exit 27.4 us; compile+link 94 ms, -O2, /usr/bin/cc)
  C speedup   :  10.28x vs VM (medians)

33. hot float loop (2M iterations: recurrence + compare + accumulate)
  bytecode VM : median   54266.67 us/run  min   54178.17 us/run  cv   0.4%  (K=1 x 10)  36855036 iters/s
                (first check 241.0 us; best of 7: check 38.5 us, bytecode compile 31.8 us)
  native C    : median    2105.23 us/run  min    2103.64 us/run  cv   0.0%  (K=11 x 10)  950012912 iters/s
                (process: start 135.2 us, exit 27.3 us; compile+link 108 ms, -O2, /usr/bin/cc)
  C speedup   :  25.78x vs VM (medians)

---- size scaling: collections, ns per op (flat = O(1), ~10x per decade = linear) ----

S1. List[int]: append, index read, index write, iterate, slice
  n=1000     VM       28.8 ns/op   native        0.8 ns/op   (35.04x)
  n=10000    VM       29.0 ns/op   native        0.5 ns/op   (55.68x)
  n=100000   VM       29.4 ns/op   native        0.7 ns/op   (42.65x)
  n=1000000  VM       29.3 ns/op   native        0.5 ns/op   (62.03x)

S2. Set[int]: add, lookup (`in`)
  n=1000     VM       50.5 ns/op   native        5.4 ns/op   (9.26x)
  n=10000    VM       51.9 ns/op   native       11.3 ns/op   (4.61x)
  n=100000   VM       59.2 ns/op   native       16.3 ns/op   (3.62x)

S3. Dict[int, int]: set, get, `in`
  n=1000     VM       31.5 ns/op   native        5.1 ns/op   (6.20x)
  n=10000    VM       32.4 ns/op   native        9.0 ns/op   (3.62x)
  n=100000   VM       36.4 ns/op   native       13.4 ns/op   (2.71x)

S4. Dict[str, int]: set, get, `in` (key built by str(i))
  n=1000     VM       86.4 ns/op   native       22.4 ns/op   (3.85x)
  n=10000    VM       87.3 ns/op   native       26.0 ns/op   (3.36x)
  n=100000   VM       91.4 ns/op   native       32.9 ns/op   (2.77x)

S5. str: concat in a loop, split, join
  n=1000     VM       29.1 ns/op   native        5.2 ns/op   (5.64x)
  n=10000    VM       27.7 ns/op   native        8.6 ns/op   (3.23x)
  n=100000   VM       28.3 ns/op   native        5.8 ns/op   (4.87x)

34. JSON encode via to_json() + serialize (order, 400x)
  bytecode VM : median   22565.47 us/run  min   22298.79 us/run  cv   1.0%  (K=1 x 10)  17726 encode/s
                (first check 4950.4 us; best of 7: check 3620.8 us, bytecode compile 2863.4 us)
  native C    : median    3721.75 us/run  min    3717.14 us/run  cv   0.3%  (K=6 x 10)  107476 encode/s
                (process: start 140.3 us, exit 27.8 us; compile+link 1118 ms, -O2, /usr/bin/cc)
  C speedup   :   6.06x vs VM (medians)

35. JSON encode via json.encode, the writer path (order, 400x)
  bytecode VM : median    9253.19 us/run  min    9223.36 us/run  cv   0.3%  (K=4 x 10)  43228 encode/s
                (first check 4888.4 us; best of 7: check 3574.0 us, bytecode compile 2838.3 us)
  native C    : median    2481.73 us/run  min    2476.34 us/run  cv   0.1%  (K=9 x 10)  161178 encode/s
                (process: start 135.4 us, exit 26.8 us; compile+link 986 ms, -O2, /usr/bin/cc)
  C speedup   :   3.73x vs VM (medians)

36. HTML build + render (10k-row table)
  bytecode VM : median  102767.41 us/run  min  102150.24 us/run  cv   0.5%  (K=1 x 10)  97307 rows/s
                (first check 4026.3 us; best of 7: check 3425.2 us, bytecode compile 2450.5 us)
  native C    : median   25952.18 us/run  min   25624.16 us/run  cv   0.8%  (K=2 x 10)  385324 rows/s
                (process: start 138.6 us, exit 29.5 us; compile+link 728 ms, -O2, /usr/bin/cc)
  C speedup   :   3.96x vs VM (medians)

37. HTML 2000 cards, builder chain
  bytecode VM : median   44534.09 us/run  min   44387.44 us/run  cv   1.4%  (K=1 x 10)  44909 cards/s
                (first check 4053.4 us; best of 7: check 3478.0 us, bytecode compile 2538.6 us)
  native C    : median    5346.45 us/run  min    5330.43 us/run  cv   0.1%  (K=5 x 10)  374080 cards/s
                (process: start 139.5 us, exit 27.8 us; compile+link 733 ms, -O2, /usr/bin/cc)
  C speedup   :   8.33x vs VM (medians)

38. HTML 2000 cards, @template
  bytecode VM : median   47543.65 us/run  min   47263.56 us/run  cv   0.9%  (K=1 x 10)  42067 cards/s
                (first check 25453.2 us; best of 7: check 7331.8 us, bytecode compile 12974.2 us)
  native C    : median    5266.83 us/run  min    5251.93 us/run  cv   0.2%  (K=5 x 10)  379735 cards/s
                (process: start 142.0 us, exit 27.8 us; compile+link 724 ms, -O2, /usr/bin/cc)
  C speedup   :   9.03x vs VM (medians)

---- floor-amortized (per-kernel compute, engine floor divided out) ----

A1. integer hash (100-step LCG x repeat)  (3000 kernels per run)
  bytecode VM : median      2.239 us/kernel  min      2.237 us/kernel  cv   0.1%  (K=3 x 10)
                (first check 237.0 us; best of 7: check 39.2 us, bytecode compile 31.3 us)
  native C    : median      0.245 us/kernel  min      0.245 us/kernel  cv   0.1%  (K=31 x 10)
                (process: start 134.0 us, exit 26.8 us; compile+link 94 ms, -O2, /usr/bin/cc)
  C speedup   :   9.13x vs VM (medians)

A2. recursion (fibonacci x repeat)  (1000 kernels per run)
  bytecode VM : median    112.186 us/kernel  min    111.999 us/kernel  cv   0.4%  (K=1 x 10)
                (first check 246.1 us; best of 7: check 44.8 us, bytecode compile 30.4 us)
  native C    : median      2.569 us/kernel  min      2.561 us/kernel  cv   0.5%  (K=9 x 10)
                (process: start 135.6 us, exit 28.1 us; compile+link 99 ms, -O2, /usr/bin/cc)
  C speedup   :  43.68x vs VM (medians)

A3. float kernel (mandelbrot escape x repeat)  (3000 kernels per run)
  bytecode VM : median      3.846 us/kernel  min      3.842 us/kernel  cv   0.1%  (K=2 x 10)
                (first check 265.8 us; best of 7: check 47.5 us, bytecode compile 37.8 us)
  native C    : median      0.119 us/kernel  min      0.119 us/kernel  cv   0.0%  (K=60 x 10)
                (process: start 135.1 us, exit 27.5 us; compile+link 96 ms, -O2, /usr/bin/cc)
  C speedup   :  32.39x vs VM (medians)

A4. list build+sum (50-element x repeat)  (2000 kernels per run)
  bytecode VM : median      4.848 us/kernel  min      4.832 us/kernel  cv   0.5%  (K=4 x 10)
                (first check 257.4 us; best of 7: check 46.9 us, bytecode compile 38.7 us)
  native C    : median      0.056 us/kernel  min      0.056 us/kernel  cv   0.4%  (K=225 x 10)
                (process: start 137.3 us, exit 27.8 us; compile+link 130 ms, -O2, /usr/bin/cc)
  C speedup   :  86.31x vs VM (medians)

note: a steady figure is one call of the program's bench_main inside a running engine; the engine's boot and shutdown are the phases above, row 3 is one whole engine life per run.
      first check is one sample of a fresh AST; the rest are the best of 7, later checks re-reading it. Loading is untimed.
```

## bench_multicore (unpinned: sweeps its own thread count)

```
bench_multicore: 32 logical CPUs, sweep up to 16 schedulers, scale 100%, cpu affinity off
---- paired: every scheduler shares the cluster sync pair ----
yield       n=1  32768 tasks x 20          0.7318 s     0.896 Mops/s  speedup  1.00x
yield       n=2  32768 tasks x 20          0.3689 s     1.776 Mops/s  speedup  1.98x
yield       n=4  32768 tasks x 20          0.1870 s     3.504 Mops/s  speedup  3.91x
yield       n=8  32768 tasks x 20          0.0969 s     6.763 Mops/s  speedup  7.55x
yield       n=16 32768 tasks x 20          0.0492 s    13.308 Mops/s  speedup 14.86x
spawn       n=1  1048575 nodes             0.3969 s     2.642 Mops/s  speedup  1.00x
spawn       n=2  1048575 nodes             0.2290 s     4.579 Mops/s  speedup  1.73x
spawn       n=4  1048575 nodes             0.1413 s     7.420 Mops/s  speedup  2.81x
spawn       n=8  1048575 nodes             0.1034 s    10.138 Mops/s  speedup  3.84x
spawn       n=16 1048575 nodes             0.0749 s    13.997 Mops/s  speedup  5.30x
pingpong    n=1  1 pair x 50000 rt         0.0092 s    10.863 Mops/s  speedup  1.00x  rt latency     184 ns (local mailbox, no bus)
pingpong    n=2  1 pair x 50000 rt         0.2351 s     0.425 Mops/s  speedup  0.04x  rt latency    4701 ns (via bus)
pingpong    n=4  2 pairs x 50000 rt        0.5397 s     0.371 Mops/s  speedup  0.03x  rt latency   10794 ns (via bus)
pingpong    n=8  4 pairs x 50000 rt        0.2588 s     1.545 Mops/s  speedup  0.14x  rt latency    5177 ns (via bus)
pingpong    n=16 8 pairs x 50000 rt        0.3474 s     2.303 Mops/s  speedup  0.21x  rt latency    6948 ns (via bus)
imbalance   n=1  200000 tasks, steal on    0.4186 s     0.478 Mops/s  speedup  1.00x
imbalance   n=2  200000 tasks, steal on    0.2175 s     0.920 Mops/s  speedup  1.92x  steal off 0.4185 s (on/off 1.92x)
imbalance   n=4  200000 tasks, steal on    0.1125 s     1.777 Mops/s  speedup  3.72x  steal off 0.4201 s (on/off 3.73x)
imbalance   n=8  200000 tasks, steal on    0.0652 s     3.067 Mops/s  speedup  6.42x  steal off 0.4170 s (on/off 6.39x)
imbalance   n=16 200000 tasks, steal on    0.0659 s     3.037 Mops/s  speedup  6.36x  steal off 0.4181 s (on/off 6.35x)
---- unpaired (/u): no sync pair, the velo driver's ordinary cores; an idle core parks passive in a termination group ----
yield/u     n=1  32768 tasks x 20          0.7308 s     0.897 Mops/s  speedup  1.00x  vs paired  1.00x  idled-out 0/1
yield/u     n=2  32768 tasks x 20          0.3673 s     1.784 Mops/s  speedup  1.99x  vs paired  1.00x  idled-out 0/2
yield/u     n=4  32768 tasks x 20          0.1836 s     3.570 Mops/s  speedup  3.98x  vs paired  1.02x  idled-out 0/4
yield/u     n=8  32768 tasks x 20          0.0938 s     6.983 Mops/s  speedup  7.79x  vs paired  1.03x  idled-out 0/8
yield/u     n=16 32768 tasks x 20          0.0494 s    13.254 Mops/s  speedup 14.78x  vs paired  1.00x  idled-out 0/16
spawn/u     n=1  1048575 nodes             0.3890 s     2.696 Mops/s  speedup  1.00x  vs paired  1.02x  idled-out 0/1
spawn/u     n=2  1048575 nodes             0.2307 s     4.544 Mops/s  speedup  1.69x  vs paired  0.99x  idled-out 0/2
spawn/u     n=4  1048575 nodes             0.1470 s     7.135 Mops/s  speedup  2.65x  vs paired  0.96x  idled-out 0/4
spawn/u     n=8  1048575 nodes             0.1276 s     8.218 Mops/s  speedup  3.05x  vs paired  0.81x  idled-out 0/8
spawn/u     n=16 1048575 nodes             0.0748 s    14.022 Mops/s  speedup  5.20x  vs paired  1.00x  idled-out 0/16
pingpong/u  n=1  1 pair x 50000 rt         0.0085 s    11.829 Mops/s  speedup  1.00x  vs paired  1.09x  rt latency     169 ns (local mailbox, no bus)
pingpong/u  n=2  1 pair x 50000 rt         0.0857 s     1.167 Mops/s  speedup  0.10x  vs paired  2.74x  rt latency    1714 ns (via bus)
pingpong/u  n=4  2 pairs x 50000 rt        0.1493 s     1.339 Mops/s  speedup  0.11x  vs paired  3.61x  rt latency    2987 ns (via bus)
pingpong/u  n=8  4 pairs x 50000 rt        0.1218 s     3.284 Mops/s  speedup  0.28x  vs paired  2.12x  rt latency    2436 ns (via bus)
pingpong/u  n=16 8 pairs x 50000 rt        0.2172 s     3.684 Mops/s  speedup  0.31x  vs paired  1.60x  rt latency    4343 ns (via bus)
imbalance/u n=1  200000 tasks, steal on    0.4175 s     0.479 Mops/s  speedup  1.00x  vs paired  1.00x
imbalance/u n=2  200000 tasks, steal on    0.2138 s     0.936 Mops/s  speedup  1.95x  vs paired  1.02x  steal off 0.4191 s (on/off 1.96x) idled-out 0/2
imbalance/u n=4  200000 tasks, steal on    0.1197 s     1.671 Mops/s  speedup  3.49x  vs paired  0.94x  steal off 0.4184 s (on/off 3.50x) idled-out 0/4
imbalance/u n=8  200000 tasks, steal on    0.0614 s     3.256 Mops/s  speedup  6.80x  vs paired  1.06x  steal off 0.4178 s (on/off 6.80x) idled-out 0/8
imbalance/u n=16 200000 tasks, steal on    0.0697 s     2.868 Mops/s  speedup  5.99x  vs paired  0.94x  steal off 0.4186 s (on/off 6.00x) idled-out 0/16
bench_multicore: all results verified
```

## bench_ptrie

```
ptrie benchmark (WIDTH=6)  N=500000 keys  M=1000000 churn ops  (bare thread)
------------------------------------------------------------
insert  :   184.2 ns/op        5.43 M/s   (with GC)   ~31 live bytes/key
find hit :    35.4 ns/find     28.23 M/s
find miss:    20.9 ns/find     47.84 M/s
walk    :     4.5 ns/entry   223.09 M/s
replace :   193.7 ns/op        5.16 M/s   (with GC; reclaim is 41.1 ns/op of that)
reclaim : 10521.3 ns/call    over 3907 calls, steady pending ~1328 nodes
insert  :   315.4 ns/op        3.17 M/s   (compute only, no GC)
------------------------------------------------------------
allocation traffic (malloc+free of 48-byte node blocks):
  2 pairs/op :     4.7 ns/op
  4 pairs/op :     9.1 ns/op
  6 pairs/op :    14.0 ns/op
  8 pairs/op :    18.0 ns/op
  (a build/replace path-copies ~4 nodes for N=500000; compare to replace ns/op above)
------------------------------------------------------------
interpretation (is Phase 4 warranted?):
  - reclamation is 21% of write cost (freeing scattered nodes);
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
bench_ptrie_attempts: load1 1.05 at start
one attempt = `body` reads + one increment of a shared counter; a re-run takes the commit gate
  body   W   commits    holds hold-mean-ns  hold-max-ns   reruns/c   limbo-pk  commits/s
     1   1     20000        0            0            0      0.000         64    7271802
     1   2     40000    31689          348         3590      0.792        256    1892274
     1   4     80000    76509          332        22621      0.956        242    2251866
     1   8    160000   156622          447         3870      0.979        226    1587543
    64   1      4000        0            0            0      0.000         64     824731
    64   2      8000     7612         1510         4230      0.952        128     489695
    64   4     16000    15970         1527         4380      0.998        124     591568
    64   8     32000    31921         1459         5320      0.998        128     627050
 10000   1       100        0            0            0      0.000         64       9576
 10000   2       200      198       103141       120311      0.990        128       8028
 10000   4       400      399       103607       222000      0.998        126       9542
 10000   8       800      777       104570       303151      0.971        126       9495
bench_ptrie_attempts: load1 1.05 at end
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

## bench_ptrie_writers (unpinned: sweeps its own thread count)

```
writers S=4 N=20000 M=20000 own build     10.539 Mops/s      7.6 ms
writers S=4 N=20000 M=20000 own replace   11.295 Mops/s      7.1 ms
writers S=4 N=20000 M=20000 own destroy 1051.799 Mops/s      0.1 ms
writers peak RSS 15984 KB, after 15740 KB
```

## bench_regex

```
bench_regex: 1000000-byte subjects, best of 5
row                                       ns/byte    matched
literal-run, group 0 only                    9.89    1000000
alternation*, group 0 only                   8.45    1000000
class+digits, group 0 only                  10.65     999999
non-quantified groups                       26.59    1000000
quantified group (ab)+                      11.83    1000000
quantified group (\d+)(,\d+)*               16.59    1000000
nested quantified ((a|b)c)*                 16.53    1000000
scanner (3 rules)                           12.05    1000000
```

## bench_served_dict

```
tasks per client scheduler: 1
inbox: lanes
served_dict round1 shared S=1 read=95% uniform ops/s 15200594 p50 40 p99 160 p99.9 192 ns scheduler ops/s min 15200594 max 15200594
served_dict round2 shared S=1 read=95% uniform ops/s 15220374 p50 40 p99 160 p99.9 192 ns scheduler ops/s min 15220374 max 15220374
served_dict round3 shared S=1 read=95% uniform ops/s 15210342 p50 40 p99 160 p99.9 192 ns scheduler ops/s min 15210342 max 15210342
served_dict summary shared S=1 read=95% uniform ops/s median 15210342 min 15200594 max 15220374 p99.9 median 192 ns rounds 3
served_dict round1 served S=1 read=95% uniform ops/s 2571740 p50 320 p99 352 p99.9 512 ns scheduler ops/s min 2571740 max 2571740
served_dict round2 served S=1 read=95% uniform ops/s 2589171 p50 320 p99 352 p99.9 512 ns scheduler ops/s min 2589171 max 2589171
served_dict round3 served S=1 read=95% uniform ops/s 2606366 p50 320 p99 352 p99.9 512 ns scheduler ops/s min 2606366 max 2606366
served_dict summary served S=1 read=95% uniform ops/s median 2589171 min 2571740 max 2606366 p99.9 median 512 ns rounds 3
served_dict round1 shared S=1 read=5% uniform ops/s 5075504 p50 160 p99 192 p99.9 2560 ns scheduler ops/s min 5075504 max 5075504
served_dict round2 shared S=1 read=5% uniform ops/s 5077764 p50 160 p99 192 p99.9 2560 ns scheduler ops/s min 5077764 max 5077764
served_dict round3 shared S=1 read=5% uniform ops/s 5077533 p50 160 p99 192 p99.9 2560 ns scheduler ops/s min 5077533 max 5077533
served_dict summary shared S=1 read=5% uniform ops/s median 5077533 min 5075504 max 5077764 p99.9 median 2560 ns rounds 3
served_dict round1 served S=1 read=5% uniform ops/s 2443170 p50 352 p99 384 p99.9 512 ns scheduler ops/s min 2443170 max 2443170
served_dict round2 served S=1 read=5% uniform ops/s 2474010 p50 352 p99 384 p99.9 640 ns scheduler ops/s min 2474010 max 2474010
served_dict round3 served S=1 read=5% uniform ops/s 2456270 p50 352 p99 384 p99.9 512 ns scheduler ops/s min 2456270 max 2456270
served_dict summary served S=1 read=5% uniform ops/s median 2456270 min 2443170 max 2474010 p99.9 median 512 ns rounds 3
served_dict round1 shared S=2 read=95% uniform ops/s 23330166 p50 48 p99 224 p99.9 320 ns scheduler ops/s min 11657020 max 11673146
served_dict round2 shared S=2 read=95% uniform ops/s 23302670 p50 48 p99 224 p99.9 320 ns scheduler ops/s min 11650183 max 11652487
served_dict round3 shared S=2 read=95% uniform ops/s 23281930 p50 48 p99 224 p99.9 320 ns scheduler ops/s min 11632518 max 11649413
served_dict summary shared S=2 read=95% uniform ops/s median 23302670 min 23281930 max 23330166 p99.9 median 320 ns rounds 3
served_dict round1 served S=2 read=95% uniform ops/s 1605411 p50 1152 p99 1408 p99.9 2048 ns scheduler ops/s min 793276 max 812134
served_dict round2 served S=2 read=95% uniform ops/s 1640176 p50 1152 p99 1408 p99.9 2048 ns scheduler ops/s min 777630 max 862546
served_dict round3 served S=2 read=95% uniform ops/s 1650427 p50 1152 p99 1408 p99.9 2048 ns scheduler ops/s min 796393 max 854034
served_dict summary served S=2 read=95% uniform ops/s median 1640176 min 1605411 max 1650427 p99.9 median 2048 ns rounds 3
served_dict round1 shared S=2 read=5% uniform ops/s 5508826 p50 320 p99 512 p99.9 18432 ns scheduler ops/s min 2753901 max 2754925
served_dict round2 shared S=2 read=5% uniform ops/s 5486015 p50 320 p99 512 p99.9 18432 ns scheduler ops/s min 2742751 max 2743263
served_dict round3 shared S=2 read=5% uniform ops/s 5507547 p50 320 p99 512 p99.9 18432 ns scheduler ops/s min 2753389 max 2754157
served_dict summary shared S=2 read=5% uniform ops/s median 5507547 min 5486015 max 5508826 p99.9 median 18432 ns rounds 3
served_dict round1 served S=2 read=5% uniform ops/s 1778153 p50 1152 p99 1792 p99.9 2304 ns scheduler ops/s min 674142 max 1104011
served_dict round2 served S=2 read=5% uniform ops/s 1595498 p50 1152 p99 1536 p99.9 2048 ns scheduler ops/s min 780302 max 815196
served_dict round3 served S=2 read=5% uniform ops/s 1599621 p50 1152 p99 1536 p99.9 2048 ns scheduler ops/s min 776282 max 823339
served_dict summary served S=2 read=5% uniform ops/s median 1599621 min 1595498 max 1778153 p99.9 median 2048 ns rounds 3
served_dict round1 shared S=4 read=95% uniform ops/s 22705568 p50 48 p99 240 p99.9 384 ns scheduler ops/s min 5514750 max 6087402
served_dict round2 shared S=4 read=95% uniform ops/s 22314830 p50 60 p99 256 p99.9 352 ns scheduler ops/s min 5390558 max 5720524
served_dict round3 shared S=4 read=95% uniform ops/s 22245376 p50 60 p99 256 p99.9 384 ns scheduler ops/s min 5380034 max 5827261
served_dict summary shared S=4 read=95% uniform ops/s median 22314830 min 22245376 max 22705568 p99.9 median 384 ns rounds 3
served_dict round1 served S=4 read=95% uniform ops/s 1676270 p50 1152 p99 1408 p99.9 2048 ns scheduler ops/s min 197 max 915568
served_dict round2 served S=4 read=95% uniform ops/s 1778812 p50 1792 p99 2816 p99.9 3584 ns scheduler ops/s min 280062 max 580470
served_dict round3 served S=4 read=95% uniform ops/s 1747646 p50 1792 p99 3072 p99.9 3584 ns scheduler ops/s min 268813 max 569877
served_dict summary served S=4 read=95% uniform ops/s median 1747646 min 1676270 max 1778812 p99.9 median 3584 ns rounds 3
served_dict round1 shared S=4 read=5% uniform ops/s 3150163 p50 448 p99 960 p99.9 61440 ns scheduler ops/s min 751831 max 833234
served_dict round2 shared S=4 read=5% uniform ops/s 3071320 p50 448 p99 960 p99.9 53248 ns scheduler ops/s min 747735 max 818131
served_dict round3 shared S=4 read=5% uniform ops/s 3191118 p50 448 p99 960 p99.9 61440 ns scheduler ops/s min 776149 max 815571
served_dict summary shared S=4 read=5% uniform ops/s median 3150163 min 3071320 max 3191118 p99.9 median 61440 ns rounds 3
served_dict round1 served S=4 read=5% uniform ops/s 1746086 p50 1792 p99 2816 p99.9 3328 ns scheduler ops/s min 347540 max 549918
served_dict round2 served S=4 read=5% uniform ops/s 1727886 p50 1792 p99 2304 p99.9 3328 ns scheduler ops/s min 24065 max 649302
served_dict round3 served S=4 read=5% uniform ops/s 1747039 p50 1920 p99 2816 p99.9 3328 ns scheduler ops/s min 174818 max 574098
served_dict summary served S=4 read=5% uniform ops/s median 1746086 min 1727886 max 1747039 p99.9 median 3328 ns rounds 3
```

## bench_shared_coll (unpinned: sweeps its own thread count)

```
# Shared collections through the language (bench/shared_coll)

| Field | Value |
|---|---|
| Timestamp (UTC) | 2026-12-02T05:17:06Z |
| Timestamp (local) | 2026-12-02 07:17:06 +0200 |
| Velo version | 0.1.4 |
| CPU | AMD Ryzen 9 9950X 16-Core Processor (16 cores / 32 threads) |
| Cache | L1d 768 KiB (16 instances) / L2 16 MiB (16 instances) / L3 64 MiB (2 instances) |
| Memory | 30.0 GB |
| OS | Ubuntu 26.04.1 LTS (kernel 7.0.0-38-generic) |
| Compiler | cc (Ubuntu 15.2.0-16ubuntu1) 15.2.0 |
| libc | ldd (Ubuntu GLIBC 2.43-2ubuntu2.7) 2.43 (dynamic) |
| Git hash | 1ce017285 (DIRTY (uncommitted changes present: docs/reports/0.1.4/)) |
| Git hash (full) | 1ce01728504ff0885ea5e69a0c835b5d327a45fc |
| Build type | Release |
| VELO_TENSOR_ACCEL | ON |
| VELO_HAVE_CBLAS | 1 |
| VELO_EXTERN (FFI) | ON |
| VELO_HAVE_SQLITE3 | 1 |
| CPU affinity | off |
| Load average (1/5/15m) | 3.54 3.19 4.05 |


Profile `report`, build `build-rel`. 1-minute load at run start: min 1.72, max 6.14; at the end 3.54. A row measured above load 1 is not an idle-box number.

## Speed (Mops/s, best of the trials ± spread)

W = S client tasks, one per scheduler. `served` is the served Dict (every op one message to its owner task, gitea #1189), `sv/sh` it over the shared Dict; `ratio` is the shared Dict over the best control (owner or batching owner) at the same S; `active` counts the schedulers whose slice time reached a tenth of the busiest one's in the shared Dict run (VELO_SCHEDSTATS). The floor rows are one task: a local `Dict` and a `shared Dict`.

### native, rand keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 54.27 | | | | | | |
| 99 | shared Dict floor | 43.29 | | | | | | |
| 99 | 1 | 43.50 | 3.29 | 0.08x | 2.91 | 25.82 | 1.7x | 1/1 |
| 99 | 8 | 137.39 | 4.55 | 0.03x | 1.89 | 23.61 | 5.8x | 8/8 |
| 99 | 32 | 147.03 | 1.51 | 0.01x | 1.20 | 16.79 | 8.8x | 32/32 |
| 90 | Dict floor | 49.62 | | | | | | |
| 90 | shared Dict floor | 28.63 | | | | | | |
| 90 | 1 | 30.68 | 3.30 | 0.11x | 2.89 | 24.92 | 1.2x | 1/1 |
| 90 | 8 | 36.74 | 3.04 | 0.08x | 1.47 | 17.80 | 2.1x | 8/8 |
| 90 | 32 | 31.27 | 2.26 | 0.07x | 1.77 | 9.68 | 3.2x | 32/32 |
| 50 | Dict floor | 38.25 | | | | | | |
| 50 | shared Dict floor | 13.46 | | | | | | |
| 50 | 1 | 13.39 | 3.15 | 0.24x | 2.78 | 21.27 | 0.6x | 1/1 |
| 50 | 8 | 7.74 | 5.51 | 0.71x | 1.27 | 7.10 | 1.1x | 8/8 |
| 50 | 32 | 8.24 | 2.09 | 0.25x | 1.26 | 3.46 | 2.4x | 32/32 |

### native, dense keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 79.19 | | | | | | |
| 99 | shared Dict floor | 68.14 | | | | | | |
| 99 | 1 | 68.16 | 3.34 | 0.05x | 2.93 | 28.38 | 2.4x | 1/1 |
| 99 | 8 | 190.57 | 4.54 | 0.02x | 1.27 | 29.25 | 6.5x | 8/8 |
| 99 | 32 | 161.85 | 1.64 | 0.01x | 1.18 | 17.85 | 9.1x | 32/32 |
| 90 | Dict floor | 70.35 | | | | | | |
| 90 | shared Dict floor | 44.68 | | | | | | |
| 90 | 1 | 45.32 | 3.32 | 0.07x | 2.91 | 27.40 | 1.7x | 1/1 |
| 90 | 8 | 37.70 | 2.94 | 0.08x | 1.79 | 18.05 | 2.1x | 8/8 |
| 90 | 32 | 22.29 | 1.23 | 0.06x | 1.79 | 10.56 | 2.1x | 32/32 |
| 50 | Dict floor | 41.45 | | | | | | |
| 50 | shared Dict floor | 17.98 | | | | | | |
| 50 | 1 | 17.69 | 3.32 | 0.19x | 2.75 | 22.67 | 0.8x | 1/1 |
| 50 | 8 | 8.03 | 2.97 | 0.37x | 1.13 | 7.68 | 1.0x | 8/8 |
| 50 | 32 | 5.13 | 1.92 | 0.37x | 1.15 | 3.46 | 1.5x | 32/32 |

### native, enum keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 78.40 | | | | | | |
| 99 | shared Dict floor | 67.52 | | | | | | |
| 99 | 1 | 68.22 | - | - | 2.94 | 29.03 | 2.3x | 1/1 |
| 99 | 8 | 195.95 | - | - | 1.92 | 23.52 | 8.3x | 8/8 |
| 99 | 32 | 163.97 | - | - | 1.98 | 21.89 | 7.5x | 32/32 |
| 90 | Dict floor | 68.67 | | | | | | |
| 90 | shared Dict floor | 50.81 | | | | | | |
| 90 | 1 | 50.77 | - | - | 2.92 | 29.16 | 1.7x | 1/1 |
| 90 | 8 | 32.02 | - | - | 1.71 | 27.30 | 1.2x | 8/8 |
| 90 | 32 | 29.34 | - | - | 1.13 | 19.69 | 1.5x | 32/32 |
| 50 | Dict floor | 80.30 | | | | | | |
| 50 | shared Dict floor | 23.31 | | | | | | |
| 50 | 1 | 23.57 | - | - | 2.85 | 29.72 | 0.8x | 1/1 |
| 50 | 8 | 6.43 | - | - | 1.89 | 29.38 | 0.2x | 8/8 |
| 50 | 32 | 7.42 | - | - | 1.10 | 26.55 | 0.3x | 32/32 |

### native, str keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 28.57 | | | | | | |
| 99 | shared Dict floor | 20.70 | | | | | | |
| 99 | 1 | 20.84 | - | - | 2.66 | 17.64 | 1.2x | 1/1 |
| 99 | 8 | 85.84 | - | - | 1.28 | 17.86 | 4.8x | 8/8 |
| 99 | 32 | 126.50 | - | - | 1.67 | 14.25 | 8.9x | 32/32 |
| 90 | Dict floor | 27.27 | | | | | | |
| 90 | shared Dict floor | 16.68 | | | | | | |
| 90 | 1 | 16.96 | - | - | 2.70 | 17.15 | 1.0x | 1/1 |
| 90 | 8 | 37.77 | - | - | 1.19 | 13.72 | 2.8x | 8/8 |
| 90 | 32 | 25.64 | - | - | 1.10 | 8.52 | 3.0x | 32/32 |
| 50 | Dict floor | 21.35 | | | | | | |
| 50 | shared Dict floor | 9.24 | | | | | | |
| 50 | 1 | 9.31 | - | - | 2.65 | 14.23 | 0.7x | 1/1 |
| 50 | 8 | 7.94 | - | - | 1.21 | 6.89 | 1.2x | 8/8 |
| 50 | 32 | 6.11 | - | - | 0.84 | 3.13 | 2.0x | 32/32 |

### vm, rand keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 3.17 | | | | | | |
| 99 | shared Dict floor | 3.03 | | | | | | |
| 99 | 1 | 2.95 | 1.60 | 0.54x | 1.36 | 1.92 | 1.5x | 1/1 |
| 99 | 8 | 21.34 | 1.75 | 0.08x | 1.17 | 4.95 | 4.3x | 8/8 |
| 99 | 32 | 30.30 | 1.32 | 0.04x | 0.99 | 5.16 | 5.9x | 32/32 |
| 90 | Dict floor | 3.11 | | | | | | |
| 90 | shared Dict floor | 2.85 | | | | | | |
| 90 | 1 | 2.87 | 1.66 | 0.58x | 1.36 | 1.87 | 1.5x | 1/1 |
| 90 | 8 | 17.28 | 2.34 | 0.14x | 1.37 | 4.52 | 3.8x | 8/8 |
| 90 | 32 | 17.89 | 2.02 | 0.11x | 1.16 | 4.59 | 3.9x | 32/32 |
| 50 | Dict floor | 2.89 | | | | | | |
| 50 | shared Dict floor | 2.44 | | | | | | |
| 50 | 1 | 2.50 | 1.64 | 0.66x | 1.33 | 1.87 | 1.3x | 1/1 |
| 50 | 8 | 8.04 | 2.42 | 0.30x | 1.38 | 3.30 | 2.4x | 8/8 |
| 50 | 32 | 6.66 | 1.20 | 0.18x | 0.81 | 2.50 | 2.7x | 32/32 |

### vm, dense keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 3.51 | | | | | | |
| 99 | shared Dict floor | 3.41 | | | | | | |
| 99 | 1 | 3.40 | 1.76 | 0.52x | 1.45 | 2.03 | 1.7x | 1/1 |
| 99 | 8 | 25.05 | 2.98 | 0.12x | 1.65 | 5.20 | 4.8x | 8/8 |
| 99 | 32 | 39.91 | 1.22 | 0.03x | 0.89 | 5.83 | 6.9x | 32/32 |
| 90 | Dict floor | 3.41 | | | | | | |
| 90 | shared Dict floor | 3.26 | | | | | | |
| 90 | 1 | 3.28 | 1.76 | 0.54x | 1.42 | 2.05 | 1.6x | 1/1 |
| 90 | 8 | 17.30 | 2.13 | 0.12x | 0.98 | 4.31 | 4.0x | 8/8 |
| 90 | 32 | 14.60 | 1.11 | 0.08x | 0.84 | 4.30 | 3.4x | 32/32 |
| 50 | Dict floor | 3.15 | | | | | | |
| 50 | shared Dict floor | 2.81 | | | | | | |
| 50 | 1 | 2.79 | 1.70 | 0.61x | 1.35 | 1.93 | 1.4x | 1/1 |
| 50 | 8 | 7.81 | 2.35 | 0.30x | 1.58 | 3.37 | 2.3x | 8/8 |
| 50 | 32 | 4.37 | 1.19 | 0.27x | 0.83 | 2.56 | 1.7x | 32/32 |

### vm, enum keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 3.42 | | | | | | |
| 99 | shared Dict floor | 3.23 | | | | | | |
| 99 | 1 | 3.29 | - | - | 1.41 | 2.06 | 1.6x | 1/1 |
| 99 | 8 | 23.31 | - | - | 1.19 | 5.08 | 4.6x | 8/8 |
| 99 | 32 | 37.11 | - | - | 1.02 | 6.07 | 6.1x | 32/32 |
| 90 | Dict floor | 3.39 | | | | | | |
| 90 | shared Dict floor | 3.20 | | | | | | |
| 90 | 1 | 3.19 | - | - | 1.42 | 2.03 | 1.6x | 1/1 |
| 90 | 8 | 18.20 | - | - | 1.74 | 5.06 | 3.6x | 8/8 |
| 90 | 32 | 24.82 | - | - | 1.50 | 5.43 | 4.6x | 32/32 |
| 50 | Dict floor | 3.28 | | | | | | |
| 50 | shared Dict floor | 2.89 | | | | | | |
| 50 | 1 | 2.93 | - | - | 1.40 | 1.99 | 1.5x | 1/1 |
| 50 | 8 | 11.45 | - | - | 1.64 | 4.68 | 2.4x | 8/8 |
| 50 | 32 | 7.80 | - | - | 1.30 | 5.15 | 1.5x | 32/32 |

### vm, str keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 3.18 | | | | | | |
| 99 | shared Dict floor | 2.98 | | | | | | |
| 99 | 1 | 2.92 | - | - | 1.39 | 1.95 | 1.5x | 1/1 |
| 99 | 8 | 19.55 | - | - | 1.43 | 4.46 | 4.4x | 8/8 |
| 99 | 32 | 28.00 | - | - | 0.88 | 4.53 | 6.2x | 32/32 |
| 90 | Dict floor | 3.12 | | | | | | |
| 90 | shared Dict floor | 2.83 | | | | | | |
| 90 | 1 | 2.83 | - | - | 1.37 | 1.92 | 1.5x | 1/1 |
| 90 | 8 | 14.01 | - | - | 1.40 | 3.98 | 3.5x | 8/8 |
| 90 | 32 | 16.35 | - | - | 0.81 | 3.81 | 4.3x | 32/32 |
| 50 | Dict floor | 2.83 | | | | | | |
| 50 | shared Dict floor | 2.41 | | | | | | |
| 50 | 1 | 2.41 | - | - | 1.30 | 1.83 | 1.3x | 1/1 |
| 50 | 8 | 6.27 | - | - | 0.90 | 2.91 | 2.2x | 8/8 |
| 50 | 32 | 5.39 | - | - | 0.82 | 2.03 | 2.7x | 32/32 |

## Latency (ns, p50 / p99, the lowest over the trials)

Every op of the timed phase is bracketed by a `monotonic_ns()` pair, so each value includes one pair's cost (p50 of a bare pair: native 22 ns, vm 50 ns). The histogram's buckets are 4 ns wide below 16 us. `batch` is one batching-owner round trip of 64 ops. del/ins exist only for the int and str key sets (an enum task owns no key to delete).

### native, mix 99

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 22 / 50 | 22 / 50 | 22 / 42 | 22 / 50 | 22 / 50 | 102 / 130 | 30 / 50 | - |
| rand | floor_shared | 1 | 30 / 42 | 30 / 42 | 30 / 42 | 122 / 162 | 122 / 162 | 122 / 162 | 122 / 162 | - |
| rand | shared | 1 | 30 / 42 | 30 / 42 | 30 / 42 | 122 / 170 | 122 / 170 | 110 / 162 | 122 / 162 | - |
| rand | shared | 8 | 30 / 162 | 30 / 150 | 30 / 150 | 210 / 650 | 210 / 642 | 202 / 682 | 202 / 610 | - |
| rand | shared | 32 | 50 / 562 | 50 / 562 | 50 / 510 | 790 / 3130 | 842 / 2862 | 762 / 2390 | 782 / 2170 | - |
| rand | served | 1 | 302 / 330 | 310 / 330 | 310 / 330 | 322 / 362 | 310 / 330 | 310 / 330 | 322 / 342 | - |
| rand | served | 8 | 1170 / 2970 | 1170 / 2970 | 1170 / 2970 | 1170 / 2902 | 1170 / 3022 | 1162 / 2982 | 1210 / 2822 | - |
| rand | served | 32 | 15222 / 24576 | 15230 / 24576 | 15230 / 24576 | 15330 / 24576 | 15490 / 24576 | 15202 / 40960 | 15110 / 24576 | - |
| rand | owner | 1 | 342 / 382 | 342 / 370 | 350 / 382 | 350 / 370 | 350 / 382 | 430 / 462 | 362 / 382 | - |
| rand | owner | 8 | 3942 / 11422 | 3962 / 11350 | 3942 / 11302 | 4010 / 11882 | 4290 / 12150 | 5142 / 12890 | 3650 / 10802 | - |
| rand | owner | 32 | 14382 / 24576 | 14382 / 24576 | 14390 / 24576 | 14330 / 24576 | 14290 / 24576 | 24576 / 57344 | 14330 / 24576 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 1370 / 1782 |
| rand | batch | 8 | - | - | - | - | - | - | - | 10110 / 15810 |
| rand | batch | 32 | - | - | - | - | - | - | - | 73728 / 122880 |
| dense | floor | 1 | 22 / 42 | 22 / 42 | 22 / 42 | 22 / 50 | 22 / 50 | 110 / 142 | 30 / 50 | - |
| dense | floor_shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 102 / 150 | 102 / 162 | 102 / 150 | 102 / 150 | - |
| dense | shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 102 / 150 | 102 / 150 | 102 / 150 | 102 / 142 | - |
| dense | shared | 8 | 30 / 162 | 30 / 162 | 22 / 130 | 182 / 670 | 182 / 610 | 202 / 630 | 190 / 610 | - |
| dense | shared | 32 | 42 / 670 | 42 / 670 | 30 / 510 | 1142 / 5042 | 1090 / 4862 | 1262 / 4930 | 1190 / 6702 | - |
| dense | served | 1 | 302 / 330 | 310 / 330 | 310 / 330 | 322 / 362 | 310 / 330 | 310 / 330 | 322 / 350 | - |
| dense | served | 8 | 1150 / 2610 | 1150 / 2642 | 1150 / 2610 | 1142 / 2710 | 1170 / 2702 | 1142 / 2630 | 1190 / 2502 | - |
| dense | served | 32 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 40960 | 24576 / 24576 | 24576 / 40960 | - |
| dense | owner | 1 | 342 / 382 | 342 / 370 | 350 / 370 | 350 / 370 | 350 / 370 | 442 / 470 | 362 / 390 | - |
| dense | owner | 8 | 3950 / 13930 | 3970 / 13642 | 3970 / 13762 | 4002 / 14730 | 4042 / 13702 | 5290 / 24576 | 3782 / 12202 | - |
| dense | owner | 32 | 14342 / 24576 | 14350 / 24576 | 14350 / 24576 | 14202 / 24576 | 14230 / 24576 | 24576 / 40960 | 14342 / 24576 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 1182 / 1702 |
| dense | batch | 8 | - | - | - | - | - | - | - | 9082 / 13410 |
| dense | batch | 32 | - | - | - | - | - | - | - | 73728 / 106496 |
| enum | floor | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 22 / 30 | 22 / 30 | - | - | - |
| enum | floor_shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 70 / 110 | 70 / 122 | - | - | - |
| enum | shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 70 / 122 | 70 / 122 | - | - | - |
| enum | shared | 8 | 22 / 142 | 22 / 142 | 22 / 122 | 110 / 490 | 122 / 522 | - | - | - |
| enum | shared | 32 | 42 / 650 | 42 / 642 | 30 / 502 | 682 / 3382 | 710 / 3570 | - | - | - |
| enum | owner | 1 | 342 / 370 | 342 / 370 | 350 / 382 | 350 / 370 | 350 / 370 | - | - | - |
| enum | owner | 8 | 3050 / 13442 | 3070 / 13202 | 3062 / 13210 | 3090 / 12170 | 3082 / 12190 | - | - | - |
| enum | owner | 32 | 13722 / 24576 | 13722 / 24576 | 13730 / 24576 | 13710 / 24576 | 13762 / 24576 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 1202 / 1682 |
| enum | batch | 8 | - | - | - | - | - | - | - | 9350 / 13002 |
| enum | batch | 32 | - | - | - | - | - | - | - | 57344 / 155648 |
| str | floor | 1 | 42 / 70 | 42 / 70 | 50 / 70 | 42 / 70 | 42 / 70 | 130 / 182 | 70 / 930 | - |
| str | floor_shared | 1 | 50 / 70 | 50 / 70 | 50 / 70 | 150 / 202 | 150 / 202 | 162 / 210 | 162 / 210 | - |
| str | shared | 1 | 50 / 70 | 62 / 70 | 50 / 70 | 150 / 210 | 150 / 190 | 162 / 222 | 162 / 230 | - |
| str | shared | 8 | 62 / 170 | 62 / 170 | 70 / 170 | 282 / 830 | 270 / 730 | 290 / 810 | 302 / 762 | - |
| str | shared | 32 | 122 / 682 | 122 / 690 | 142 / 710 | 1102 / 3362 | 1070 / 3350 | 1182 / 3882 | 1130 / 3422 | - |
| str | owner | 1 | 370 / 402 | 370 / 402 | 370 / 402 | 370 / 402 | 370 / 402 | 462 / 502 | 390 / 882 | - |
| str | owner | 8 | 3290 / 14370 | 3282 / 14762 | 3310 / 14842 | 3362 / 16122 | 3390 / 12490 | 4390 / 13242 | 3410 / 24576 | - |
| str | owner | 32 | 14802 / 24576 | 14810 / 24576 | 14810 / 24576 | 14582 / 24576 | 14610 / 24576 | 24576 / 40960 | 14802 / 24576 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 2490 / 3010 |
| str | batch | 8 | - | - | - | - | - | - | - | 24576 / 24576 |
| str | batch | 32 | - | - | - | - | - | - | - | 106496 / 221184 |

### native, mix 90

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 22 / 50 | 22 / 50 | 22 / 42 | 22 / 50 | 22 / 50 | 102 / 122 | 30 / 30 | - |
| rand | floor_shared | 1 | 30 / 42 | 30 / 42 | 30 / 42 | 122 / 162 | 122 / 130 | 110 / 150 | 110 / 130 | - |
| rand | shared | 1 | 30 / 42 | 30 / 42 | 30 / 42 | 122 / 162 | 110 / 130 | 110 / 150 | 110 / 130 | - |
| rand | shared | 8 | 122 / 262 | 122 / 262 | 90 / 242 | 542 / 2002 | 582 / 2082 | 542 / 2050 | 562 / 1802 | - |
| rand | shared | 32 | 250 / 842 | 242 / 850 | 190 / 730 | 3290 / 90112 | 3402 / 90112 | 2822 / 73728 | 2510 / 57344 | - |
| rand | served | 1 | 302 / 330 | 310 / 330 | 310 / 330 | 302 / 330 | 310 / 342 | 310 / 330 | 310 / 350 | - |
| rand | served | 8 | 1170 / 4202 | 1182 / 4222 | 1182 / 4130 | 1182 / 4010 | 1170 / 4342 | 1182 / 4330 | 1190 / 4430 | - |
| rand | served | 32 | 13910 / 24576 | 13910 / 24576 | 13922 / 24576 | 13970 / 24576 | 14010 / 24576 | 13982 / 24576 | 14022 / 24576 | - |
| rand | owner | 1 | 342 / 382 | 342 / 382 | 350 / 370 | 350 / 382 | 350 / 382 | 422 / 450 | 362 / 382 | - |
| rand | owner | 8 | 3610 / 11062 | 3610 / 11062 | 3602 / 11082 | 3750 / 11450 | 3530 / 10870 | 4650 / 13830 | 2862 / 10810 | - |
| rand | owner | 32 | 14670 / 24576 | 14682 / 24576 | 14682 / 24576 | 24576 / 40960 | 24576 / 40960 | 24576 / 57344 | 24576 / 40960 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 1442 / 1922 |
| rand | batch | 8 | - | - | - | - | - | - | - | 24576 / 24576 |
| rand | batch | 32 | - | - | - | - | - | - | - | 172032 / 221184 |
| dense | floor | 1 | 22 / 42 | 22 / 42 | 22 / 42 | 22 / 50 | 22 / 42 | 110 / 130 | 30 / 30 | - |
| dense | floor_shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 102 / 142 | 102 / 130 | 102 / 130 | 102 / 122 | - |
| dense | shared | 1 | 30 / 30 | 22 / 30 | 22 / 30 | 102 / 142 | 102 / 122 | 102 / 130 | 90 / 110 | - |
| dense | shared | 8 | 90 / 250 | 90 / 250 | 70 / 182 | 502 / 3230 | 530 / 3430 | 502 / 2962 | 510 / 1950 | - |
| dense | shared | 32 | 62 / 742 | 50 / 742 | 42 / 490 | 12442 / 90112 | 12582 / 90112 | 11790 / 90112 | 10002 / 73728 | - |
| dense | served | 1 | 302 / 330 | 310 / 330 | 310 / 330 | 310 / 330 | 310 / 350 | 310 / 342 | 322 / 350 | - |
| dense | served | 8 | 1382 / 4262 | 1390 / 4222 | 1390 / 4222 | 1390 / 4330 | 1402 / 4250 | 1382 / 4170 | 1402 / 4182 | - |
| dense | served | 32 | 14462 / 24576 | 14470 / 24576 | 14470 / 24576 | 14462 / 24576 | 14462 / 24576 | 14462 / 24576 | 14450 / 24576 | - |
| dense | owner | 1 | 342 / 382 | 350 / 382 | 350 / 370 | 350 / 382 | 342 / 370 | 430 / 470 | 362 / 382 | - |
| dense | owner | 8 | 3630 / 10570 | 3622 / 10742 | 3642 / 10562 | 3750 / 10610 | 3582 / 10182 | 4730 / 12570 | 2830 / 10342 | - |
| dense | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 1290 / 1750 |
| dense | batch | 8 | - | - | - | - | - | - | - | 24576 / 24576 |
| dense | batch | 32 | - | - | - | - | - | - | - | 172032 / 221184 |
| enum | floor | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 22 / 30 | 22 / 30 | - | - | - |
| enum | floor_shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 70 / 110 | 70 / 90 | - | - | - |
| enum | shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 70 / 110 | 70 / 90 | - | - | - |
| enum | shared | 8 | 82 / 230 | 82 / 230 | 70 / 170 | 390 / 5810 | 430 / 6282 | - | - | - |
| enum | shared | 32 | 82 / 610 | 82 / 602 | 62 / 450 | 4982 / 40960 | 5222 / 40960 | - | - | - |
| enum | owner | 1 | 342 / 370 | 342 / 370 | 350 / 370 | 342 / 370 | 342 / 370 | - | - | - |
| enum | owner | 8 | 3602 / 14382 | 3590 / 14330 | 3610 / 14090 | 3642 / 14390 | 3590 / 14230 | - | - | - |
| enum | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 1230 / 1690 |
| enum | batch | 8 | - | - | - | - | - | - | - | 8150 / 11662 |
| enum | batch | 32 | - | - | - | - | - | - | - | 57344 / 90112 |
| str | floor | 1 | 50 / 70 | 50 / 70 | 50 / 70 | 50 / 70 | 50 / 70 | 122 / 150 | 62 / 910 | - |
| str | floor_shared | 1 | 62 / 70 | 62 / 70 | 50 / 70 | 150 / 222 | 142 / 182 | 150 / 202 | 150 / 182 | - |
| str | shared | 1 | 62 / 70 | 62 / 70 | 50 / 70 | 150 / 210 | 142 / 182 | 150 / 202 | 150 / 202 | - |
| str | shared | 8 | 130 / 250 | 130 / 250 | 142 / 262 | 502 / 1522 | 502 / 1642 | 522 / 1582 | 510 / 1402 | - |
| str | shared | 32 | 282 / 830 | 282 / 830 | 302 / 850 | 6242 / 57344 | 6162 / 57344 | 6222 / 57344 | 6530 / 57344 | - |
| str | owner | 1 | 370 / 402 | 370 / 402 | 370 / 390 | 370 / 410 | 370 / 402 | 462 / 490 | 382 / 510 | - |
| str | owner | 8 | 3342 / 24576 | 3350 / 24576 | 3350 / 24576 | 3330 / 24576 | 3282 / 15762 | 4322 / 24576 | 3022 / 24576 | - |
| str | owner | 32 | 15230 / 24576 | 15230 / 24576 | 15230 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 40960 | 24576 / 40960 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 2650 / 3282 |
| str | batch | 8 | - | - | - | - | - | - | - | 24576 / 24576 |
| str | batch | 32 | - | - | - | - | - | - | - | 221184 / 270336 |

### native, mix 50

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 22 / 50 | 22 / 50 | 22 / 42 | 22 / 50 | 22 / 50 | 102 / 110 | 30 / 30 | - |
| rand | floor_shared | 1 | 30 / 42 | 30 / 42 | 30 / 42 | 122 / 150 | 122 / 142 | 110 / 150 | 110 / 142 | - |
| rand | shared | 1 | 30 / 42 | 30 / 42 | 30 / 42 | 122 / 162 | 122 / 150 | 110 / 150 | 110 / 142 | - |
| rand | shared | 8 | 150 / 290 | 142 / 290 | 110 / 262 | 682 / 12302 | 690 / 11662 | 690 / 13250 | 622 / 3230 | - |
| rand | shared | 32 | 202 / 742 | 202 / 742 | 170 / 662 | 4050 / 57344 | 4210 / 57344 | 3602 / 57344 | 3562 / 40960 | - |
| rand | served | 1 | 302 / 330 | 310 / 330 | 310 / 342 | 302 / 330 | 310 / 330 | 310 / 330 | 310 / 350 | - |
| rand | served | 8 | 1170 / 2962 | 1182 / 2922 | 1182 / 3010 | 1182 / 2942 | 1182 / 2950 | 1182 / 2950 | 1190 / 2942 | - |
| rand | served | 32 | 13962 / 16302 | 13950 / 16270 | 13962 / 16290 | 13982 / 24576 | 13990 / 24576 | 13990 / 16382 | 14002 / 16370 | - |
| rand | owner | 1 | 342 / 382 | 350 / 382 | 350 / 370 | 350 / 382 | 350 / 370 | 410 / 442 | 362 / 382 | - |
| rand | owner | 8 | 3990 / 24576 | 4010 / 24576 | 4010 / 24576 | 4002 / 24576 | 4010 / 24576 | 4990 / 24576 | 3490 / 24576 | - |
| rand | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 1822 / 2410 |
| rand | batch | 8 | - | - | - | - | - | - | - | 57344 / 90112 |
| rand | batch | 32 | - | - | - | - | - | - | - | 532480 / 794624 |
| dense | floor | 1 | 22 / 42 | 22 / 42 | 22 / 42 | 22 / 50 | 22 / 42 | 110 / 130 | 30 / 30 | - |
| dense | floor_shared | 1 | 30 / 42 | 22 / 42 | 22 / 30 | 90 / 122 | 90 / 130 | 90 / 122 | 90 / 122 | - |
| dense | shared | 1 | 30 / 42 | 22 / 30 | 22 / 30 | 102 / 122 | 102 / 122 | 102 / 122 | 90 / 122 | - |
| dense | shared | 8 | 182 / 590 | 182 / 582 | 122 / 430 | 1602 / 8962 | 1622 / 9050 | 1630 / 8850 | 1442 / 9622 | - |
| dense | shared | 32 | 42 / 402 | 42 / 410 | 30 / 310 | 4542 / 90112 | 1782 / 90112 | 3982 / 90112 | 1222 / 90112 | - |
| dense | served | 1 | 302 / 330 | 310 / 330 | 310 / 342 | 302 / 330 | 310 / 330 | 310 / 330 | 310 / 350 | - |
| dense | served | 8 | 1450 / 4470 | 1450 / 4462 | 1450 / 4502 | 1462 / 4522 | 1462 / 4422 | 1462 / 4450 | 1470 / 4442 | - |
| dense | served | 32 | 14710 / 24576 | 14710 / 24576 | 14722 / 24576 | 14810 / 24576 | 14822 / 24576 | 14822 / 24576 | 14850 / 24576 | - |
| dense | owner | 1 | 342 / 382 | 350 / 382 | 350 / 370 | 350 / 382 | 342 / 370 | 430 / 462 | 362 / 382 | - |
| dense | owner | 8 | 5802 / 24576 | 5830 / 24576 | 5830 / 24576 | 5782 / 24576 | 5870 / 24576 | 7030 / 24576 | 5702 / 24576 | - |
| dense | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 1842 / 2482 |
| dense | batch | 8 | - | - | - | - | - | - | - | 57344 / 90112 |
| dense | batch | 32 | - | - | - | - | - | - | - | 532480 / 647168 |
| enum | floor | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 22 / 30 | 22 / 30 | - | - | - |
| enum | floor_shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 70 / 102 | 70 / 90 | - | - | - |
| enum | shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 70 / 90 | 70 / 90 | - | - | - |
| enum | shared | 8 | 110 / 270 | 122 / 270 | 102 / 170 | 1062 / 11470 | 1070 / 12722 | - | - | - |
| enum | shared | 32 | 50 / 522 | 50 / 510 | 42 / 402 | 3182 / 57344 | 3310 / 57344 | - | - | - |
| enum | owner | 1 | 342 / 370 | 342 / 382 | 350 / 370 | 342 / 370 | 342 / 362 | - | - | - |
| enum | owner | 8 | 3050 / 12530 | 3062 / 12550 | 3062 / 12802 | 3050 / 13110 | 3062 / 12570 | - | - | - |
| enum | owner | 32 | 13822 / 24576 | 13822 / 24576 | 13822 / 24576 | 13810 / 24576 | 13802 / 24576 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 1202 / 1670 |
| enum | batch | 8 | - | - | - | - | - | - | - | 8690 / 11342 |
| enum | batch | 32 | - | - | - | - | - | - | - | 40960 / 57344 |
| str | floor | 1 | 50 / 82 | 50 / 82 | 50 / 70 | 50 / 82 | 50 / 82 | 122 / 142 | 62 / 990 | - |
| str | floor_shared | 1 | 62 / 82 | 62 / 82 | 62 / 82 | 162 / 210 | 142 / 182 | 150 / 190 | 150 / 190 | - |
| str | shared | 1 | 62 / 82 | 62 / 82 | 62 / 82 | 162 / 222 | 142 / 182 | 150 / 182 | 150 / 182 | - |
| str | shared | 8 | 182 / 322 | 182 / 322 | 190 / 342 | 1142 / 7190 | 1102 / 7350 | 1130 / 7702 | 962 / 5282 | - |
| str | shared | 32 | 330 / 830 | 330 / 822 | 362 / 870 | 7422 / 57344 | 7330 / 57344 | 7342 / 57344 | 7990 / 57344 | - |
| str | owner | 1 | 370 / 410 | 370 / 410 | 370 / 390 | 382 / 410 | 362 / 402 | 450 / 490 | 382 / 910 | - |
| str | owner | 8 | 3802 / 13822 | 3770 / 13722 | 3802 / 14422 | 3782 / 13370 | 3802 / 13750 | 4830 / 16142 | 3582 / 14130 | - |
| str | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 57344 | 24576 / 57344 | 40960 / 57344 | 24576 / 57344 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 3242 / 4102 |
| str | batch | 8 | - | - | - | - | - | - | - | 57344 / 73728 |
| str | batch | 32 | - | - | - | - | - | - | - | 614400 / 745472 |

### vm, mix 99

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 110 / 150 | 122 / 142 | 122 / 142 | 162 / 190 | 170 / 222 | 222 / 270 | 162 / 190 | - |
| rand | floor_shared | 1 | 142 / 162 | 130 / 150 | 142 / 150 | 262 / 330 | 270 / 330 | 262 / 350 | 262 / 322 | - |
| rand | shared | 1 | 142 / 162 | 130 / 150 | 142 / 150 | 262 / 322 | 270 / 330 | 270 / 322 | 270 / 322 | - |
| rand | shared | 8 | 142 / 390 | 130 / 370 | 142 / 382 | 490 / 1002 | 502 / 970 | 582 / 1050 | 602 / 1090 | - |
| rand | shared | 32 | 290 / 582 | 302 / 582 | 310 / 582 | 950 / 2462 | 950 / 1722 | 962 / 2050 | 950 / 1850 | - |
| rand | served | 1 | 402 / 690 | 402 / 610 | 402 / 602 | 442 / 802 | 442 / 622 | 442 / 910 | 450 / 830 | - |
| rand | served | 8 | 2022 / 6442 | 2022 / 6410 | 2030 / 6442 | 2102 / 6910 | 2102 / 6290 | 2042 / 6062 | 2082 / 9090 | - |
| rand | served | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 24576 | 24576 / 40960 | - |
| rand | owner | 1 | 510 / 562 | 522 / 562 | 522 / 562 | 582 / 662 | 590 / 682 | 650 / 730 | 582 / 622 | - |
| rand | owner | 8 | 5290 / 24576 | 5290 / 24576 | 5310 / 24576 | 5562 / 15770 | 5462 / 24576 | 6422 / 40960 | 5310 / 24576 | - |
| rand | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 10330 / 11490 |
| rand | batch | 8 | - | - | - | - | - | - | - | 40960 / 73728 |
| rand | batch | 32 | - | - | - | - | - | - | - | 253952 / 778240 |
| dense | floor | 1 | 122 / 150 | 122 / 142 | 122 / 142 | 162 / 190 | 170 / 222 | 242 / 270 | 170 / 190 | - |
| dense | floor_shared | 1 | 130 / 142 | 130 / 150 | 122 / 142 | 230 / 290 | 250 / 310 | 250 / 310 | 242 / 290 | - |
| dense | shared | 1 | 130 / 142 | 130 / 142 | 122 / 142 | 230 / 302 | 230 / 310 | 242 / 310 | 230 / 282 | - |
| dense | shared | 8 | 162 / 230 | 162 / 230 | 162 / 222 | 342 / 822 | 342 / 730 | 370 / 750 | 350 / 810 | - |
| dense | shared | 32 | 250 / 570 | 262 / 562 | 262 / 542 | 870 / 2342 | 882 / 1842 | 870 / 1990 | 882 / 1602 | - |
| dense | served | 1 | 390 / 422 | 390 / 422 | 390 / 422 | 422 / 470 | 422 / 462 | 430 / 470 | 430 / 482 | - |
| dense | served | 8 | 1562 / 5290 | 1570 / 5290 | 1562 / 5310 | 1530 / 5342 | 1562 / 5662 | 1610 / 5202 | 1590 / 7002 | - |
| dense | served | 32 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | - |
| dense | owner | 1 | 530 / 570 | 542 / 582 | 542 / 582 | 590 / 642 | 602 / 702 | 682 / 782 | 602 / 642 | - |
| dense | owner | 8 | 2942 / 11630 | 2982 / 11450 | 2970 / 11290 | 2710 / 9750 | 3070 / 9702 | 4210 / 13942 | 3230 / 24576 | - |
| dense | owner | 32 | 40960 / 40960 | 40960 / 40960 | 40960 / 40960 | 40960 / 40960 | 24576 / 40960 | 40960 / 57344 | 40960 / 40960 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 10370 / 11570 |
| dense | batch | 8 | - | - | - | - | - | - | - | 40960 / 57344 |
| dense | batch | 32 | - | - | - | - | - | - | - | 319488 / 1040384 |
| enum | floor | 1 | 130 / 150 | 122 / 150 | 130 / 150 | 170 / 190 | 182 / 202 | - | - | - |
| enum | floor_shared | 1 | 130 / 150 | 142 / 150 | 130 / 142 | 210 / 270 | 210 / 270 | - | - | - |
| enum | shared | 1 | 142 / 162 | 130 / 150 | 122 / 142 | 202 / 282 | 210 / 282 | - | - | - |
| enum | shared | 8 | 142 / 282 | 142 / 290 | 142 / 290 | 350 / 670 | 350 / 662 | - | - | - |
| enum | shared | 32 | 262 / 502 | 262 / 482 | 270 / 482 | 602 / 1702 | 610 / 1350 | - | - | - |
| enum | owner | 1 | 530 / 570 | 530 / 570 | 542 / 582 | 582 / 630 | 602 / 642 | - | - | - |
| enum | owner | 8 | 3910 / 24576 | 3950 / 15982 | 3930 / 15822 | 4210 / 14422 | 3742 / 24576 | - | - | - |
| enum | owner | 32 | 40960 / 40960 | 40960 / 40960 | 40960 / 40960 | 40960 / 40960 | 40960 / 40960 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 10442 / 11830 |
| enum | batch | 8 | - | - | - | - | - | - | - | 40960 / 90112 |
| enum | batch | 32 | - | - | - | - | - | - | - | 352256 / 778240 |
| str | floor | 1 | 150 / 182 | 150 / 182 | 150 / 182 | 210 / 270 | 222 / 282 | 270 / 402 | 222 / 302 | - |
| str | floor_shared | 1 | 170 / 202 | 170 / 190 | 170 / 190 | 310 / 382 | 310 / 382 | 322 / 382 | 310 / 390 | - |
| str | shared | 1 | 162 / 190 | 162 / 182 | 162 / 182 | 302 / 362 | 302 / 362 | 322 / 410 | 310 / 362 | - |
| str | shared | 8 | 182 / 342 | 170 / 342 | 182 / 342 | 590 / 1542 | 562 / 1782 | 570 / 1202 | 582 / 1450 | - |
| str | shared | 32 | 370 / 722 | 370 / 710 | 370 / 710 | 1170 / 2830 | 1090 / 1782 | 1150 / 2182 | 1210 / 1930 | - |
| str | owner | 1 | 542 / 590 | 550 / 590 | 550 / 602 | 622 / 690 | 630 / 702 | 702 / 790 | 642 / 742 | - |
| str | owner | 8 | 3522 / 9182 | 3522 / 9062 | 3542 / 8830 | 3662 / 7890 | 3722 / 7550 | 5070 / 15310 | 3650 / 11502 | - |
| str | owner | 32 | 40960 / 57344 | 40960 / 40960 | 40960 / 40960 | 40960 / 40960 | 40960 / 40960 | 40960 / 73728 | 40960 / 40960 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 12450 / 24576 |
| str | batch | 8 | - | - | - | - | - | - | - | 57344 / 90112 |
| str | batch | 32 | - | - | - | - | - | - | - | 385024 / 483328 |

### vm, mix 90

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 130 / 162 | 130 / 150 | 130 / 150 | 162 / 190 | 170 / 222 | 222 / 250 | 162 / 190 | - |
| rand | floor_shared | 1 | 142 / 170 | 142 / 162 | 150 / 170 | 250 / 310 | 262 / 302 | 262 / 322 | 250 / 290 | - |
| rand | shared | 1 | 142 / 170 | 142 / 162 | 150 / 162 | 250 / 322 | 262 / 290 | 262 / 322 | 262 / 290 | - |
| rand | shared | 8 | 190 / 350 | 182 / 350 | 182 / 350 | 402 / 1010 | 390 / 842 | 390 / 1062 | 362 / 930 | - |
| rand | shared | 32 | 342 / 770 | 342 / 770 | 330 / 710 | 1082 / 3142 | 1070 / 2982 | 1030 / 3322 | 990 / 2730 | - |
| rand | served | 1 | 390 / 422 | 402 / 430 | 390 / 430 | 410 / 450 | 410 / 450 | 410 / 462 | 422 / 462 | - |
| rand | served | 8 | 2330 / 6062 | 2330 / 5970 | 2322 / 6130 | 2330 / 6190 | 2362 / 6022 | 2410 / 6290 | 2370 / 6170 | - |
| rand | served | 32 | 13970 / 24576 | 13970 / 24576 | 13970 / 24576 | 14010 / 24576 | 14030 / 24576 | 14070 / 24576 | 14090 / 24576 | - |
| rand | owner | 1 | 522 / 562 | 522 / 570 | 522 / 562 | 562 / 622 | 570 / 642 | 630 / 690 | 570 / 630 | - |
| rand | owner | 8 | 3050 / 13290 | 3050 / 13290 | 3042 / 12670 | 3002 / 11822 | 3002 / 13722 | 3870 / 14862 | 2902 / 15902 | - |
| rand | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 57344 | 24576 / 40960 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 11002 / 12330 |
| rand | batch | 8 | - | - | - | - | - | - | - | 57344 / 57344 |
| rand | batch | 32 | - | - | - | - | - | - | - | 417792 / 1024000 |
| dense | floor | 1 | 122 / 150 | 122 / 150 | 130 / 150 | 150 / 182 | 170 / 210 | 222 / 262 | 162 / 182 | - |
| dense | floor_shared | 1 | 130 / 150 | 130 / 150 | 122 / 142 | 222 / 282 | 230 / 270 | 230 / 290 | 230 / 270 | - |
| dense | shared | 1 | 130 / 150 | 130 / 150 | 122 / 142 | 210 / 282 | 222 / 250 | 230 / 290 | 222 / 250 | - |
| dense | shared | 8 | 170 / 250 | 170 / 242 | 170 / 230 | 330 / 670 | 342 / 630 | 342 / 702 | 330 / 702 | - |
| dense | shared | 32 | 322 / 722 | 322 / 722 | 290 / 602 | 1110 / 4210 | 1102 / 3642 | 1122 / 3970 | 1090 / 3310 | - |
| dense | served | 1 | 390 / 422 | 402 / 430 | 390 / 430 | 410 / 450 | 422 / 462 | 422 / 470 | 422 / 462 | - |
| dense | served | 8 | 1190 / 3870 | 1190 / 3790 | 1190 / 3850 | 1210 / 3922 | 1202 / 3862 | 1210 / 3790 | 1210 / 3870 | - |
| dense | served | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | - |
| dense | owner | 1 | 522 / 570 | 522 / 570 | 530 / 570 | 562 / 622 | 582 / 642 | 630 / 710 | 570 / 642 | - |
| dense | owner | 8 | 3330 / 24576 | 3350 / 24576 | 3330 / 24576 | 3242 / 24576 | 3282 / 24576 | 4202 / 24576 | 3102 / 24576 | - |
| dense | owner | 32 | 40960 / 40960 | 40960 / 40960 | 40960 / 40960 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 10802 / 13482 |
| dense | batch | 8 | - | - | - | - | - | - | - | 57344 / 73728 |
| dense | batch | 32 | - | - | - | - | - | - | - | 417792 / 2416640 |
| enum | floor | 1 | 122 / 142 | 122 / 142 | 130 / 150 | 150 / 182 | 162 / 190 | - | - | - |
| enum | floor_shared | 1 | 142 / 162 | 142 / 150 | 130 / 142 | 202 / 270 | 190 / 222 | - | - | - |
| enum | shared | 1 | 142 / 162 | 142 / 150 | 130 / 142 | 202 / 262 | 190 / 222 | - | - | - |
| enum | shared | 8 | 170 / 322 | 162 / 322 | 170 / 322 | 370 / 850 | 382 / 842 | - | - | - |
| enum | shared | 32 | 290 / 602 | 302 / 590 | 290 / 570 | 690 / 2122 | 702 / 2170 | - | - | - |
| enum | owner | 1 | 542 / 570 | 522 / 570 | 530 / 570 | 562 / 610 | 570 / 622 | - | - | - |
| enum | owner | 8 | 3002 / 10910 | 2982 / 10782 | 3010 / 11150 | 3050 / 12470 | 3030 / 12070 | - | - | - |
| enum | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 10670 / 11530 |
| enum | batch | 8 | - | - | - | - | - | - | - | 40960 / 57344 |
| enum | batch | 32 | - | - | - | - | - | - | - | 319488 / 417792 |
| str | floor | 1 | 150 / 182 | 142 / 170 | 150 / 170 | 202 / 242 | 210 / 250 | 250 / 290 | 202 / 250 | - |
| str | floor_shared | 1 | 170 / 202 | 162 / 190 | 162 / 190 | 290 / 370 | 282 / 330 | 290 / 362 | 282 / 342 | - |
| str | shared | 1 | 170 / 202 | 170 / 190 | 170 / 190 | 290 / 382 | 282 / 342 | 302 / 370 | 282 / 342 | - |
| str | shared | 8 | 222 / 390 | 210 / 390 | 222 / 402 | 510 / 1050 | 490 / 1030 | 510 / 1002 | 502 / 1030 | - |
| str | shared | 32 | 622 / 1202 | 610 / 1170 | 622 / 1202 | 2030 / 9022 | 1950 / 9042 | 2050 / 8942 | 1950 / 6870 | - |
| str | owner | 1 | 550 / 602 | 542 / 602 | 550 / 602 | 602 / 670 | 610 / 670 | 662 / 722 | 622 / 702 | - |
| str | owner | 8 | 3150 / 15882 | 3150 / 15482 | 3190 / 24576 | 3170 / 13670 | 3150 / 16010 | 4382 / 24576 | 3130 / 24576 | - |
| str | owner | 32 | 24576 / 57344 | 24576 / 57344 | 24576 / 57344 | 40960 / 73728 | 40960 / 73728 | 40960 / 73728 | 40960 / 73728 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 12602 / 14322 |
| str | batch | 8 | - | - | - | - | - | - | - | 73728 / 73728 |
| str | batch | 32 | - | - | - | - | - | - | - | 450560 / 499712 |

### vm, mix 50

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 122 / 150 | 122 / 150 | 122 / 150 | 150 / 170 | 162 / 202 | 210 / 242 | 150 / 182 | - |
| rand | floor_shared | 1 | 142 / 170 | 130 / 162 | 142 / 162 | 242 / 302 | 250 / 302 | 250 / 302 | 250 / 302 | - |
| rand | shared | 1 | 142 / 162 | 130 / 162 | 142 / 162 | 242 / 310 | 250 / 322 | 250 / 322 | 242 / 310 | - |
| rand | shared | 8 | 242 / 322 | 242 / 310 | 230 / 302 | 550 / 1290 | 530 / 1250 | 530 / 1342 | 510 / 1230 | - |
| rand | shared | 32 | 562 / 1010 | 562 / 1002 | 510 / 922 | 4662 / 40960 | 4622 / 40960 | 4362 / 40960 | 4122 / 24576 | - |
| rand | served | 1 | 390 / 430 | 402 / 442 | 402 / 430 | 402 / 442 | 402 / 442 | 402 / 450 | 410 / 450 | - |
| rand | served | 8 | 1142 / 4342 | 1162 / 4330 | 1150 / 4350 | 1162 / 4442 | 1162 / 4462 | 1162 / 4382 | 1182 / 4330 | - |
| rand | served | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | - |
| rand | owner | 1 | 530 / 570 | 522 / 562 | 522 / 562 | 550 / 602 | 570 / 630 | 610 / 662 | 562 / 610 | - |
| rand | owner | 8 | 3530 / 14490 | 3530 / 15302 | 3530 / 14262 | 3622 / 15802 | 3510 / 16350 | 4310 / 24576 | 3430 / 15290 | - |
| rand | owner | 32 | 24576 / 57344 | 24576 / 57344 | 24576 / 57344 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 11850 / 13222 |
| rand | batch | 8 | - | - | - | - | - | - | - | 90112 / 122880 |
| rand | batch | 32 | - | - | - | - | - | - | - | 876544 / 1122304 |
| dense | floor | 1 | 122 / 150 | 130 / 150 | 130 / 150 | 150 / 182 | 170 / 202 | 230 / 250 | 162 / 182 | - |
| dense | floor_shared | 1 | 130 / 150 | 130 / 150 | 122 / 142 | 222 / 262 | 230 / 262 | 230 / 270 | 222 / 250 | - |
| dense | shared | 1 | 130 / 162 | 130 / 162 | 122 / 150 | 210 / 290 | 222 / 330 | 230 / 302 | 222 / 270 | - |
| dense | shared | 8 | 210 / 290 | 202 / 282 | 190 / 242 | 482 / 1422 | 482 / 1502 | 470 / 1410 | 470 / 1342 | - |
| dense | shared | 32 | 322 / 722 | 322 / 722 | 302 / 582 | 3042 / 106496 | 3030 / 57344 | 2862 / 90112 | 2270 / 57344 | - |
| dense | served | 1 | 390 / 430 | 402 / 442 | 390 / 442 | 402 / 450 | 410 / 450 | 410 / 462 | 410 / 450 | - |
| dense | served | 8 | 1110 / 2662 | 1122 / 2642 | 1122 / 2642 | 1130 / 2610 | 1130 / 2662 | 1130 / 2670 | 1142 / 2690 | - |
| dense | served | 32 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | - |
| dense | owner | 1 | 522 / 570 | 522 / 570 | 522 / 570 | 562 / 610 | 570 / 630 | 622 / 670 | 562 / 622 | - |
| dense | owner | 8 | 3510 / 11502 | 3442 / 10362 | 3482 / 10710 | 3610 / 11190 | 3542 / 11342 | 4310 / 13182 | 3410 / 12102 | - |
| dense | owner | 32 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | 40960 / 73728 | 40960 / 73728 | 40960 / 73728 | 40960 / 73728 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 12030 / 13542 |
| dense | batch | 8 | - | - | - | - | - | - | - | 90112 / 106496 |
| dense | batch | 32 | - | - | - | - | - | - | - | 778240 / 1040384 |
| enum | floor | 1 | 122 / 142 | 122 / 150 | 130 / 150 | 150 / 170 | 162 / 190 | - | - | - |
| enum | floor_shared | 1 | 142 / 162 | 142 / 162 | 130 / 142 | 190 / 222 | 190 / 222 | - | - | - |
| enum | shared | 1 | 150 / 162 | 150 / 162 | 142 / 150 | 202 / 230 | 202 / 222 | - | - | - |
| enum | shared | 8 | 202 / 330 | 190 / 342 | 202 / 342 | 350 / 1242 | 350 / 1250 | - | - | - |
| enum | shared | 32 | 342 / 690 | 350 / 690 | 342 / 662 | 1722 / 73728 | 1762 / 73728 | - | - | - |
| enum | owner | 1 | 522 / 570 | 522 / 562 | 522 / 562 | 542 / 590 | 562 / 622 | - | - | - |
| enum | owner | 8 | 3130 / 12890 | 3142 / 12862 | 3182 / 12430 | 3170 / 13122 | 3190 / 13110 | - | - | - |
| enum | owner | 32 | 40960 / 40960 | 40960 / 40960 | 40960 / 40960 | 40960 / 40960 | 40960 / 40960 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 11522 / 12810 |
| enum | batch | 8 | - | - | - | - | - | - | - | 57344 / 57344 |
| enum | batch | 32 | - | - | - | - | - | - | - | 335872 / 385024 |
| str | floor | 1 | 150 / 182 | 150 / 182 | 150 / 182 | 202 / 230 | 202 / 242 | 250 / 282 | 202 / 742 | - |
| str | floor_shared | 1 | 170 / 202 | 170 / 202 | 170 / 202 | 302 / 382 | 282 / 350 | 290 / 362 | 282 / 350 | - |
| str | shared | 1 | 170 / 202 | 170 / 202 | 170 / 190 | 302 / 370 | 282 / 322 | 290 / 342 | 270 / 322 | - |
| str | shared | 8 | 270 / 350 | 270 / 342 | 282 / 362 | 590 / 1182 | 570 / 1142 | 590 / 1190 | 562 / 1150 | - |
| str | shared | 32 | 510 / 1062 | 510 / 1062 | 542 / 1090 | 4690 / 73728 | 4650 / 57344 | 4730 / 73728 | 4370 / 40960 | - |
| str | owner | 1 | 550 / 602 | 542 / 590 | 542 / 590 | 590 / 650 | 602 / 662 | 650 / 702 | 610 / 1150 | - |
| str | owner | 8 | 6570 / 14862 | 6562 / 14982 | 6550 / 14770 | 6670 / 13982 | 6650 / 14730 | 7502 / 15590 | 6882 / 12470 | - |
| str | owner | 32 | 24576 / 57344 | 24576 / 57344 | 24576 / 57344 | 24576 / 57344 | 24576 / 57344 | 40960 / 57344 | 40960 / 57344 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 14170 / 16142 |
| str | batch | 8 | - | - | - | - | - | - | - | 106496 / 139264 |
| str | batch | 32 | - | - | - | - | - | - | - | 942080 / 1089536 |

## Memory (one task builds n keys, then deletes them; RSS)

RSS in MiB from /proc/self/statm: `built` after the build, `drained` right after deleting every key, `settled` after a further 50 ms park; `peak` is VmHWM. bytes/key is (built - base) / n. The lowest over the trials.

| backend | keys | n | collection | bytes/key | vs control | base | built | drained | settled | peak |
|---|---|---|---|---|---|---|---|---|---|---|
| native | seq | 1000000 | Dict | 82 |  | 3.2 | 82.2 | 82.2 | 82.3 | 82.3 |
| native | seq | 1000000 | shared Dict | 11 | 0.13x | 3.1 | 14.0 | 14.2 | 14.3 | 14.3 |
| native | seq | 1000000 | Set | 66 |  | 3.2 | 66.5 | 66.5 | 66.6 | 66.6 |
| native | seq | 1000000 | shared Set | 3 | 0.05x | 3.1 | 6.5 | 6.6 | 6.6 | 6.6 |
| native | seq | 20000 | Dict | 91 |  | 3.1 | 4.9 | 4.9 | 5.0 | 5.0 |
| native | seq | 20000 | shared Dict | 98 | 1.08x | 3.1 | 5.0 | 5.0 | 5.1 | 5.1 |
| native | seq | 20000 | Set | 70 |  | 3.1 | 4.4 | 4.4 | 4.5 | 4.5 |
| native | seq | 20000 | shared Set | 74 | 1.06x | 3.3 | 4.7 | 4.7 | 4.7 | 4.7 |
| native | rand | 1000000 | Dict | 82 |  | 3.2 | 82.2 | 82.2 | 82.3 | 82.3 |
| native | rand | 1000000 | shared Dict | 30 | 0.37x | 3.2 | 32.2 | 32.6 | 32.7 | 32.7 |
| native | rand | 1000000 | Set | 66 |  | 3.2 | 66.5 | 66.5 | 66.6 | 66.6 |
| native | rand | 1000000 | shared Set | 21 | 0.32x | 3.1 | 23.5 | 23.5 | 23.6 | 23.6 |
| native | rand | 20000 | Dict | 91 |  | 3.2 | 5.0 | 5.0 | 5.0 | 5.0 |
| native | rand | 20000 | shared Dict | 125 | 1.37x | 3.1 | 5.5 | 5.6 | 5.7 | 5.7 |
| native | rand | 20000 | Set | 70 |  | 3.2 | 4.6 | 4.6 | 4.6 | 4.6 |
| native | rand | 20000 | shared Set | 99 | 1.41x | 3.1 | 5.0 | 5.1 | 5.1 | 5.1 |
| vm | seq | 1000000 | Dict | 82 |  | 18.1 | 97.1 | 97.1 | 97.2 | 97.2 |
| vm | seq | 1000000 | shared Dict | 11 | 0.13x | 18.2 | 29.0 | 29.3 | 29.3 | 29.3 |
| vm | seq | 1000000 | Set | 66 |  | 18.2 | 81.5 | 81.5 | 81.6 | 81.6 |
| vm | seq | 1000000 | shared Set | 3 | 0.05x | 18.1 | 21.4 | 21.5 | 21.6 | 21.6 |
| vm | seq | 20000 | Dict | 88 |  | 18.1 | 19.8 | 19.8 | 19.9 | 19.9 |
| vm | seq | 20000 | shared Dict | 96 | 1.09x | 18.3 | 20.1 | 20.2 | 20.2 | 20.2 |
| vm | seq | 20000 | Set | 66 |  | 18.1 | 19.3 | 19.3 | 19.4 | 19.4 |
| vm | seq | 20000 | shared Set | 75 | 1.14x | 18.2 | 19.6 | 19.6 | 19.7 | 19.7 |
| vm | rand | 1000000 | Dict | 82 |  | 18.1 | 97.1 | 97.1 | 97.1 | 97.1 |
| vm | rand | 1000000 | shared Dict | 30 | 0.37x | 18.3 | 47.3 | 47.7 | 47.8 | 47.8 |
| vm | rand | 1000000 | Set | 66 |  | 18.3 | 81.6 | 81.6 | 81.7 | 81.7 |
| vm | rand | 1000000 | shared Set | 21 | 0.32x | 18.1 | 38.5 | 38.6 | 38.7 | 38.7 |
| vm | rand | 20000 | Dict | 88 |  | 18.3 | 20.0 | 20.0 | 20.0 | 20.0 |
| vm | rand | 20000 | shared Dict | 123 | 1.40x | 18.1 | 20.5 | 20.6 | 20.7 | 20.7 |
| vm | rand | 20000 | Set | 66 |  | 18.3 | 19.6 | 19.6 | 19.6 | 19.6 |
| vm | rand | 20000 | shared Set | 100 | 1.52x | 18.1 | 20.0 | 20.1 | 20.2 | 20.2 |

## GC effect (shared Dict readers while churn tasks rewrite it)

Phases: 0 readers alone, 1 readers + churn, 2 readers alone, 3 churn again, 4 readers alone. Read latency is one `d[k]` (ns); `block p99` is the slowest 1% of 1024-read blocks (us), which holds the reader's yields and any reclaim its scheduler runs there. RSS (MiB) is the sampler's last reading in each phase: a limbo that is reclaimed and reused stays flat in phase 3; one that is not climbs again; `-` is a phase the sampler took no sample in (it was stranded behind a task that never yields). yield 0 runs the readers' and churners' loops without a `coop` yield, so their schedulers report no quiescent state while they run. The best trial (lowest RSS at the end).

| backend | churn | yield | churn Mops/s | phase | read Mops/s | p50 | p99 | block p99 (us) | RSS end (MiB) |
|---|---|---|---|---|---|---|---|---|---|
| native | delins | 0 | 4.90 | 0 | 60.20 | 50 | 82 | 90 | 14.7 |
| native | delins | 0 | 4.90 | 1 | 28.01 | 122 | 442 | 434 | 18.1 |
| native | delins | 0 | 4.90 | 2 | 61.30 | 50 | 62 | 73 | 18.1 |
| native | delins | 0 | 4.90 | 3 | 30.05 | 122 | 262 | 172 | 20.2 |
| native | delins | 0 | 4.90 | 4 | 61.05 | 50 | 62 | 73 | 20.2 |
| native | delins | 1 | 5.13 | 0 | 58.46 | 50 | 82 | 90 | 14.8 |
| native | delins | 1 | 5.13 | 1 | 28.85 | 122 | 362 | 368 | 18.2 |
| native | delins | 1 | 5.13 | 2 | 60.21 | 50 | 62 | 73 | 18.2 |
| native | delins | 1 | 5.13 | 3 | 30.11 | 122 | 190 | 139 | 18.3 |
| native | delins | 1 | 5.13 | 4 | 60.22 | 50 | 62 | 73 | 18.3 |
| native | replace | 0 | 4.73 | 0 | 59.89 | 50 | 82 | 90 | 14.8 |
| native | replace | 0 | 4.73 | 1 | 26.98 | 142 | 202 | 172 | 18.2 |
| native | replace | 0 | 4.73 | 2 | 61.23 | 50 | 62 | 73 | 18.2 |
| native | replace | 0 | 4.73 | 3 | 26.74 | 142 | 202 | 172 | 18.2 |
| native | replace | 0 | 4.73 | 4 | 61.08 | 50 | 62 | 73 | 18.2 |
| native | replace | 1 | 4.40 | 0 | 58.31 | 50 | 70 | 90 | 14.8 |
| native | replace | 1 | 4.40 | 1 | 24.26 | 142 | 582 | 581 | 18.2 |
| native | replace | 1 | 4.40 | 2 | 59.80 | 50 | 62 | 73 | 18.2 |
| native | replace | 1 | 4.40 | 3 | 26.52 | 142 | 202 | 172 | 18.2 |
| native | replace | 1 | 4.40 | 4 | 59.88 | 50 | 62 | 73 | 18.2 |
| vm | delins | 0 | 3.74 | 0 | 12.70 | 110 | 202 | 417 | 29.2 |
| vm | delins | 0 | 3.74 | 1 | 8.94 | 210 | 650 | 712 | 32.6 |
| vm | delins | 0 | 3.74 | 2 | 13.14 | 110 | 142 | 335 | 32.6 |
| vm | delins | 0 | 3.74 | 3 | 9.28 | 202 | 642 | 729 | 33.2 |
| vm | delins | 0 | 3.74 | 4 | 13.16 | 110 | 130 | 319 | 33.2 |
| vm | delins | 1 | 4.65 | 0 | 12.62 | 110 | 190 | 385 | 29.4 |
| vm | delins | 1 | 4.65 | 1 | 10.23 | 190 | 362 | 466 | 32.8 |
| vm | delins | 1 | 4.65 | 2 | 13.11 | 110 | 142 | 319 | 32.8 |
| vm | delins | 1 | 4.65 | 3 | 10.32 | 190 | 262 | 401 | 33.0 |
| vm | delins | 1 | 4.65 | 4 | 13.12 | 110 | 130 | 319 | 33.0 |
| vm | replace | 0 | 3.61 | 0 | 12.80 | 110 | 190 | 368 | 29.3 |
| vm | replace | 0 | 3.61 | 1 | 9.85 | 210 | 282 | 434 | 32.7 |
| vm | replace | 0 | 3.61 | 2 | 13.20 | 110 | 130 | 319 | 32.7 |
| vm | replace | 0 | 3.61 | 3 | 9.84 | 210 | 282 | 434 | 32.7 |
| vm | replace | 0 | 3.61 | 4 | 13.18 | 110 | 130 | 319 | 32.7 |
| vm | replace | 1 | 3.57 | 0 | 12.62 | 110 | 182 | 385 | 29.4 |
| vm | replace | 1 | 3.57 | 1 | 9.67 | 210 | 570 | 827 | 32.7 |
| vm | replace | 1 | 3.57 | 2 | 13.21 | 110 | 130 | 319 | 32.7 |
| vm | replace | 1 | 3.57 | 3 | 9.84 | 210 | 270 | 434 | 32.7 |
| vm | replace | 1 | 3.57 | 4 | 13.20 | 110 | 130 | 319 | 32.7 |

## Transaction blocks (bench_txn.velo)

W = S tasks. `hot`: every block reads 8 of 16 hot keys and increments the other 8; Mblocks/s for the blocks, the owner task running each block on its Dict (one round trip per block) and the batching owner (B=64 blocks per request). `fair` / `long`: one task runs 64-read or 10^4-read blocks among W-1 one-read-one-write ones; Mblocks/s for all of them and the wide task's own µs per block.

| backend | S | blocks | owner | batch (B=64) |
|---|---|---|---|---|
| native | 2 | 1.19 | 3.35 | 14.59 |
| native | 8 | 1.05 | 1.47 | 14.34 |
| native | 32 | 0.53 | 1.42 | 10.27 |
| vm | 2 | 0.62 | 0.50 | 1.01 |
| vm | 8 | 0.54 | 0.64 | 1.07 |
| vm | 32 | 0.32 | 0.54 | 1.03 |

| backend | shape | S | all blocks | wide µs/block |
|---|---|---|---|---|
| native | fair | 2 | 3.63 | 3.3 |
| native | fair | 8 | 2.35 | 9.1 |
| native | fair | 32 | 0.90 | 44.8 |
| native | long | 2 | 0.24 | 70.6 |
| native | long | 8 | 0.86 | 131.8 |
| native | long | 32 | 0.74 | 475.2 |
| vm | fair | 2 | 2.27 | 6.5 |
| vm | fair | 8 | 1.22 | 13.9 |
| vm | fair | 32 | 0.95 | 92.5 |
| vm | long | 2 | 0.05 | 317.7 |
| vm | long | 8 | 0.27 | 414.6 |
| vm | long | 32 | 0.50 | 989.9 |

## SmallBank (bench_smallbank.velo)

T = S terminals running the OLTP-Bench mix (15% each, SendPayment 25%) on one `shared Dict[int, int]`, 1000 customers, 90% of the picks on the first 10. Committed transactions per second for each type (k/s, best of the trials) over the phase's wall time, so the columns follow the mix; `rolled back` (first trial) is the share of the issued transactions that rolled back (TransactSavings below zero, SendPayment short of funds). The program checks money conservation, the write-check rule and the balance snapshot exactly and exits 1 on a violation; how often a body re-ran is not visible to a velo program.

| backend | T | balance | deposit checking | transact savings | amalgamate | write check | send payment | total | rolled back |
|---|---|---|---|---|---|---|---|---|---|
| native | 1 | 539 | 539 | 325 | 540 | 541 | 371 | 2857 | 21% |
| native | 8 | 472 | 472 | 278 | 470 | 473 | 272 | 2439 | 23% |
| native | 16 | 273 | 272 | 156 | 271 | 272 | 135 | 1382 | 24% |
| vm | 1 | 70 | 69 | 44 | 70 | 71 | 56 | 382 | 19% |
| vm | 8 | 293 | 291 | 178 | 294 | 292 | 217 | 1567 | 20% |
| vm | 16 | 208 | 212 | 125 | 209 | 211 | 132 | 1100 | 22% |
```

## bench_task_park

```
park/wake cycles : 200000
total            : 0.0176 s
per cycle        : 88.2 ns
```

## Delta vs 0.1.3

### bench_bulk

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| into M=# N=# single # ns/key | into M=# N=# single # ns/key | 3 | 156.3 | 176.4 | +12.9% |
| into M=# N=# auto # ns/key | into M=# N=# auto # ns/key | 3 | 141.9 | 143.3 | +1.0% |
| into M=# N=# attempt # ns/key | into M=# N=# attempt # ns/key | 3 | 122.6 | 122.8 | +0.2% |
| into M=# N=# merge_walk # ns/key | into M=# N=# merge_walk # ns/key | 3 | 170.2 | 178.2 | +4.7% |
| into M=# N=# rebuild # ns/key | into M=# N=# rebuild # ns/key | 3 | 395.7 | 412.8 | +4.3% |
| into M=# N=# single # ns/key | into M=# N=# single # ns/key | 3 | 163.0 | 184.0 | +12.9% |
| into M=# N=# auto # ns/key | into M=# N=# auto # ns/key | 3 | 134.8 | 135.8 | +0.7% |
| into M=# N=# attempt # ns/key | into M=# N=# attempt # ns/key | 3 | 117.3 | 117.8 | +0.4% |
| into M=# N=# merge_walk # ns/key | into M=# N=# merge_walk # ns/key | 3 | 125.6 | 126.3 | +0.6% |
| into M=# N=# rebuild # ns/key | into M=# N=# rebuild # ns/key | 3 | 134.5 | 133.7 | -0.6% |
| sets M=# overlap=#% union single # ms | sets M=# overlap=#% union single # ms | 3 | 1.97 | 2.18 | +10.7% |
| sets M=# overlap=#% union auto # ms | sets M=# overlap=#% union auto # ms | 3 | 0.87 | 0.88 | +1.1% |
| sets M=# overlap=#% union merge_walk # ms | sets M=# overlap=#% union merge_walk # ms | 3 | 0.78 | 0.86 | +10.3% |
| sets M=# overlap=#% union rebuild # ms | sets M=# overlap=#% union rebuild # ms | 3 | 0.77 | 0.95 | +23.4% |
| sets M=# overlap=#% intersect single # ms | sets M=# overlap=#% intersect single # ms | 3 | 1.55 | 2.19 | +41.3% |
| sets M=# overlap=#% intersect auto # ms | sets M=# overlap=#% intersect auto # ms | 3 | 0.46 | 0.54 | +17.4% |
| sets M=# overlap=#% intersect attempt # ms | sets M=# overlap=#% intersect attempt # ms | 3 | 1.21 | 1.24 | +2.5% |
| sets M=# overlap=#% intersect rebuild # ms | sets M=# overlap=#% intersect rebuild # ms | 3 | 0.45 | 0.47 | +4.4% |
| sets M=# overlap=#% difference single # ms | sets M=# overlap=#% difference single # ms | 3 | 1.43 | 1.66 | +16.1% |
| sets M=# overlap=#% difference auto # ms | sets M=# overlap=#% difference auto # ms | 3 | 0.46 | 0.47 | +2.2% |
| sets M=# overlap=#% difference attempt # ms | sets M=# overlap=#% difference attempt # ms | 3 | 1.65 | 1.10 | -33.3% |
| sets M=# overlap=#% difference rebuild # ms | sets M=# overlap=#% difference rebuild # ms | 3 | 0.46 | 0.47 | +2.2% |
| into M=# N=# single # ns/key | into M=# N=# single # ns/key | 3 | 131.7 | 148.2 | +12.5% |
| into M=# N=# auto # ns/key | into M=# N=# auto # ns/key | 3 | 118.4 | 119.2 | +0.7% |

25 line(s) paired (1 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

### bench_collections

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 2 | 17.3 | 17.5 | +1.2% |
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 2 | 19.7 | 19.8 | +0.5% |
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 2 | 34.3 | 34.5 | +0.6% |
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 3 | 18.0 | 19.3 | +7.2% |
| region # chunk(s) of # B create+fill+destroy # ns/region | region # chunk(s) of # B create+fill+destroy # ns/region | 3 | 15.7 | 27.1 | +72.6% |
| region # chunk(s) of # B create+fill+destroy # ns/region | region # chunk(s) of # B create+fill+destroy # ns/region | 3 | 107.3 | 129.5 | +20.7% |

9 line(s) paired (3 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

### bench_lang_eval

(not compared: this run is bench method: 2 (docs/bench-method.md), the baseline
bench method: 1; docs/bench-method.md: a new method is a new
baseline)

### bench_multicore

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| yield n=# # tasks x # # s # Mops/s speedup #x | yield n=# # tasks x # # s # Mops/s speedup #x | 4 | 0.7755 | 0.7318 | -5.6% |
| yield n=# # tasks x # # s # Mops/s speedup #x | yield n=# # tasks x # # s # Mops/s speedup #x | 4 | 0.3967 | 0.3689 | -7.0% |
| yield n=# # tasks x # # s # Mops/s speedup #x | yield n=# # tasks x # # s # Mops/s speedup #x | 4 | 0.2106 | 0.1870 | -11.2% |
| yield n=# # tasks x # # s # Mops/s speedup #x | yield n=# # tasks x # # s # Mops/s speedup #x | 4 | 0.1055 | 0.0969 | -8.2% |
| yield n=# # tasks x # # s # Mops/s speedup #x | yield n=# # tasks x # # s # Mops/s speedup #x | 4 | 0.0620 | 0.0492 | -20.6% |
| spawn n=# # nodes # s # Mops/s speedup #x | spawn n=# # nodes # s # Mops/s speedup #x | 3 | 0.4588 | 0.3969 | -13.5% |
| spawn n=# # nodes # s # Mops/s speedup #x | spawn n=# # nodes # s # Mops/s speedup #x | 3 | 0.3085 | 0.2290 | -25.8% |
| spawn n=# # nodes # s # Mops/s speedup #x | spawn n=# # nodes # s # Mops/s speedup #x | 3 | 0.1642 | 0.1413 | -13.9% |
| spawn n=# # nodes # s # Mops/s speedup #x | spawn n=# # nodes # s # Mops/s speedup #x | 3 | 0.1108 | 0.1034 | -6.7% |
| spawn n=# # nodes # s # Mops/s speedup #x | spawn n=# # nodes # s # Mops/s speedup #x | 3 | 0.1619 | 0.0749 | -53.7% |
| pingpong n=# # pair x # rt # s # Mops/s speedup #x rt latenc | pingpong n=# # pair x # rt # s # Mops/s speedup #x rt latency # ns (local mailbox, no bus) | 4 | 0.0160 | 0.0092 | -42.5% |
| pingpong n=# # pair x # rt # s # Mops/s speedup #x rt latenc | pingpong n=# # pair x # rt # s # Mops/s speedup #x rt latency # ns (via bus) | 4 | 0.7060 | 0.2351 | -66.7% |
| pingpong n=# # pairs x # rt # s # Mops/s speedup #x rt laten | pingpong n=# # pairs x # rt # s # Mops/s speedup #x rt latency # ns (via bus) | 4 | 0.7480 | 0.5397 | -27.8% |
| pingpong n=# # pairs x # rt # s # Mops/s speedup #x rt laten | pingpong n=# # pairs x # rt # s # Mops/s speedup #x rt latency # ns (via bus) | 4 | 0.2798 | 0.2588 | -7.5% |
| pingpong n=# # pairs x # rt # s # Mops/s speedup #x rt laten | pingpong n=# # pairs x # rt # s # Mops/s speedup #x rt latency # ns (via bus) | 4 | 0.5712 | 0.3474 | -39.2% |
| imbalance n=# # tasks, steal on # s # Mops/s speedup #x | imbalance n=# # tasks, steal on # s # Mops/s speedup #x | 3 | 0.4216 | 0.4186 | -0.7% |
| imbalance n=# # tasks, steal on # s # Mops/s speedup #x stea | imbalance n=# # tasks, steal on # s # Mops/s speedup #x steal off # s (on/off #x) | 3 | 0.2158 | 0.2175 | +0.8% |
| imbalance n=# # tasks, steal on # s # Mops/s speedup #x stea | imbalance n=# # tasks, steal on # s # Mops/s speedup #x steal off # s (on/off #x) | 3 | 0.1165 | 0.1125 | -3.4% |
| imbalance n=# # tasks, steal on # s # Mops/s speedup #x stea | imbalance n=# # tasks, steal on # s # Mops/s speedup #x steal off # s (on/off #x) | 3 | 0.0709 | 0.0652 | -8.0% |
| imbalance n=# # tasks, steal on # s # Mops/s speedup #x stea | imbalance n=# # tasks, steal on # s # Mops/s speedup #x steal off # s (on/off #x) | 3 | 0.0714 | 0.0659 | -7.7% |
| yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x | yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x idled-out #/# | 4 | 0.7286 | 0.7308 | +0.3% |
| yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x | yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x idled-out #/# | 4 | 0.3660 | 0.3673 | +0.4% |
| yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x | yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x idled-out #/# | 4 | 0.1851 | 0.1836 | -0.8% |
| yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x | yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x idled-out #/# | 4 | 0.0956 | 0.0938 | -1.9% |
| yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x | yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x idled-out #/# | 4 | 0.0501 | 0.0494 | -1.4% |
| spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idl | spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idled-out #/# | 3 | 0.3870 | 0.3890 | +0.5% |
| spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idl | spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idled-out #/# | 3 | 0.2629 | 0.2307 | -12.2% |
| spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idl | spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idled-out #/# | 3 | 0.1404 | 0.1470 | +4.7% |
| spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idl | spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idled-out #/# | 3 | 0.0902 | 0.1276 | +41.5% |
| spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idl | spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idled-out #/# | 3 | 0.0736 | 0.0748 | +1.6% |
| pingpong/u n=# # pair x # rt # s # Mops/s speedup #x vs pair | pingpong/u n=# # pair x # rt # s # Mops/s speedup #x vs paired #x rt latency # ns (local mailbox, no bus) | 4 | 0.0083 | 0.0085 | +2.4% |
| pingpong/u n=# # pair x # rt # s # Mops/s speedup #x vs pair | pingpong/u n=# # pair x # rt # s # Mops/s speedup #x vs paired #x rt latency # ns (via bus) | 4 | 0.0900 | 0.0857 | -4.8% |
| pingpong/u n=# # pairs x # rt # s # Mops/s speedup #x vs pai | pingpong/u n=# # pairs x # rt # s # Mops/s speedup #x vs paired #x rt latency # ns (via bus) | 4 | 0.0810 | 0.1493 | +84.3% |
| pingpong/u n=# # pairs x # rt # s # Mops/s speedup #x vs pai | pingpong/u n=# # pairs x # rt # s # Mops/s speedup #x vs paired #x rt latency # ns (via bus) | 4 | 0.0893 | 0.1218 | +36.4% |
| pingpong/u n=# # pairs x # rt # s # Mops/s speedup #x vs pai | pingpong/u n=# # pairs x # rt # s # Mops/s speedup #x vs paired #x rt latency # ns (via bus) | 4 | 0.1878 | 0.2172 | +15.7% |
| imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs | imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs paired #x | 3 | 0.4221 | 0.4175 | -1.1% |
| imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs | imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs paired #x steal off # s (on/off #x) idled-out #/# | 3 | 0.2132 | 0.2138 | +0.3% |
| imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs | imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs paired #x steal off # s (on/off #x) idled-out #/# | 3 | 0.1088 | 0.1197 | +10.0% |
| imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs | imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs paired #x steal off # s (on/off #x) idled-out #/# | 3 | 0.0664 | 0.0614 | -7.5% |
| imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs | imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs paired #x steal off # s (on/off #x) idled-out #/# | 3 | 0.0633 | 0.0697 | +10.1% |

41 line(s) paired (1 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

### bench_ptrie

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| insert : # ns/op # M/s (with GC) ~# live bytes/key | insert : # ns/op # M/s (with GC) ~# live bytes/key | 1 | 163.7 | 184.2 | +12.5% |
| find hit : # ns/find # M/s | find hit : # ns/find # M/s | 1 | 32.8 | 35.4 | +7.9% |
| find miss: # ns/find # M/s | find miss: # ns/find # M/s | 1 | 20.4 | 20.9 | +2.5% |
| walk : # ns/entry # M/s | walk : # ns/entry # M/s | 2 | 222.52 | 223.09 | +0.3% |
| replace : # ns/op # M/s (with GC; reclaim is # ns/op of that | replace : # ns/op # M/s (with GC; reclaim is # ns/op of that) | 1 | 174.7 | 193.7 | +10.9% |
| reclaim : # ns/call over # calls, steady pending ~# nodes | reclaim : # ns/call over # calls, steady pending ~# nodes | 1 | 8761.2 | 10521.3 | +20.1% |
| insert : # ns/op # M/s (compute only, no GC) | insert : # ns/op # M/s (compute only, no GC) | 1 | 340.3 | 315.4 | -7.3% |
| allocation traffic (malloc+free of #-byte node blocks): | # pairs/op : # ns/op | 2 | 13.5 | 14.0 | +3.7% |
| allocation traffic (malloc+free of #-byte node blocks): | # pairs/op : # ns/op | 2 | 17.9 | 18.0 | +0.6% |
| interpretation (is Phase # warranted?): | - reclamation is #% of write cost (freeing scattered nodes); | 1 | 20 | 21 | +5.0% |
| interpretation (is Phase # warranted?): | - live overhead ~# bytes/key -> memory is NOT a concern, | 1 | 30 | 31 | +3.3% |

18 line(s) paired (7 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

### bench_ptrie_attempts

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| bench_ptrie_attempts: load# # at start | bench_ptrie_attempts: load# # at start | 2 | 1.00 | 1.05 | +5.0% |
| one attempt = `body` reads + one increment of a shared count | # # # # # # # # # | 8 | 32 | 64 | +100.0% |
| one attempt = `body` reads + one increment of a shared count | # # # # # # # # # | 4 | 35575 | 31689 | -10.9% |
| one attempt = `body` reads + one increment of a shared count | # # # # # # # # # | 4 | 75357 | 76509 | +1.5% |
| one attempt = `body` reads + one increment of a shared count | # # # # # # # # # | 4 | 151041 | 156622 | +3.7% |
| one attempt = `body` reads + one increment of a shared count | # # # # # # # # # | 8 | 32 | 64 | +100.0% |
| one attempt = `body` reads + one increment of a shared count | # # # # # # # # # | 4 | 7923 | 7612 | -3.9% |
| one attempt = `body` reads + one increment of a shared count | # # # # # # # # # | 4 | 15986 | 15970 | -0.1% |
| one attempt = `body` reads + one increment of a shared count | # # # # # # # # # | 4 | 31950 | 31921 | -0.1% |
| one attempt = `body` reads + one increment of a shared count | # # # # # # # # # | 8 | 32 | 64 | +100.0% |
| one attempt = `body` reads + one increment of a shared count | # # # # # # # # # | 4 | 199 | 198 | -0.5% |
| one attempt = `body` reads + one increment of a shared count | # # # # # # # # # | 4 | 398 | 399 | +0.3% |
| one attempt = `body` reads + one increment of a shared count | # # # # # # # # # | 4 | 799 | 777 | -2.8% |
| bench_ptrie_attempts: load# # at end | bench_ptrie_attempts: load# # at end | 2 | 1.00 | 1.05 | +5.0% |

15 line(s) paired (1 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

### bench_ptrie_census

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| == seq ints (N=#): # tries, # keys, # nodes, # node B/key, # | width #B:#% #B:#% | 2 | 93.2 | 96.0 | +3.0% |
| == random ints (N=#): # tries, # keys, # nodes, # node B/key | (e) variable-width child offsets: # nodes, saves #% (no width tag counted) | 2 | 5.3 | 5.4 | +1.9% |
| == random ints (N=#): # tries, # keys, # nodes, # node B/key | width #B:#% #B:#% | 2 | 71.4 | 81.0 | +13.4% |
| == random ints (N=#): # tries, # keys, # nodes, # node B/key | width #B:#% #B:#% #B:#% #B:#% | 1 | 3 | 1 | -66.7% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | width #B:#% #B:#% | 1 | 3 | 5 | +66.7% |
| == str keys, unseeded FNV (N=#): # tries, # keys, # nodes, # | width #B:#% #B:#% #B:#% #B:#% | 4 | 2.5 | 2.2 | -12.0% |
| == str keys, shared Dict path (N=#): # tries, # keys, # node | width #B:#% #B:#% #B:#% #B:#% | 6 | 28.3 | 28.1 | -0.7% |
| == json dom (N=#): # tries, # keys, # nodes, # node B/key, # | width #B:#% #B:#% #B:#% | 4 | 23.7 | 24.6 | +3.8% |
| == small sets (N=#): # tries, # keys, # nodes, # node B/key, | width #B:#% #B:#% #B:#% #B:#% | 1 | 1 | 5 | +400.0% |
| == keyed ints (N=#): # tries, # keys, # nodes, # node B/key, | width #B:#% #B:#% #B:#% #B:#% | 4 | 0.3 | 0.4 | +33.3% |
| == keyed str, shared Dict (N=#): # tries, # keys, # nodes, # | width #B:#% #B:#% #B:#% #B:#% | 6 | 23.2 | 23.0 | -0.9% |
| == keyed points, shared Dict (N=#): # tries, # keys, # nodes | width #B:#% #B:#% #B:#% #B:#% | 6 | 24.5 | 23.7 | -3.3% |

385 line(s) paired (373 unchanged and omitted; a row shows the FIRST number that differs on its line), 4 current line(s) with no baseline partner.

### bench_ptrie_writers

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| writers S=# N=# M=# own build # Mops/s # ms | writers S=# N=# M=# own build # Mops/s # ms | 4 | 11.912 | 10.539 | -11.5% |
| writers S=# N=# M=# own replace # Mops/s # ms | writers S=# N=# M=# own replace # Mops/s # ms | 4 | 12.570 | 11.295 | -10.1% |
| writers S=# N=# M=# own destroy # Mops/s # ms | writers S=# N=# M=# own destroy # Mops/s # ms | 4 | 837.515 | 1051.799 | +25.6% |
| writers peak RSS # KB, after # KB | writers peak RSS # KB, after # KB | 1 | 16256 | 15984 | -1.7% |

4 line(s) paired (0 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

### bench_regex

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| literal-run, group # only # # | literal-run, group # only # # | 2 | 9.75 | 9.89 | +1.4% |
| alternation*, group # only # # | alternation*, group # only # # | 2 | 8.48 | 8.45 | -0.4% |
| class+digits, group # only # # | class+digits, group # only # # | 2 | 10.69 | 10.65 | -0.4% |
| non-quantified groups # # | non-quantified groups # # | 1 | 26.96 | 26.59 | -1.4% |
| quantified group (ab)+ # # | quantified group (ab)+ # # | 1 | 12.57 | 11.83 | -5.9% |
| quantified group (\d+)(,\d+)* # # | quantified group (\d+)(,\d+)* # # | 1 | 16.83 | 16.59 | -1.4% |
| nested quantified ((a\|b)c)* # # | nested quantified ((a\|b)c)* # # | 1 | 16.71 | 16.53 | -1.1% |
| scanner (# rules) # # | scanner (# rules) # # | 2 | 12.09 | 12.05 | -0.3% |

9 line(s) paired (1 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

### bench_served_dict

(no baseline raw output in 0.1.3)

### bench_shared_coll

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| \| Timestamp (UTC) \| #-#-#T#:#:#Z \| | \| Timestamp (UTC) \| #-#-#T#:#:#Z \| | 2 | 11 | 12 | +9.1% |
| \| Timestamp (local) \| #-#-# #:#:# +# \| | \| Timestamp (local) \| #-#-# #:#:# +# \| | 2 | 11 | 12 | +9.1% |
| \| Velo version \| #.# \| | \| Velo version \| #.# \| | 2 | 3 | 4 | +33.3% |
| \| Load average (#/#/#m) \| # # # \| | \| Load average (#/#/#m) \| # # # \| | 4 | 8.04 | 3.54 | -56.0% |
| Profile `report`, build `build-rel`. #-minute load at run st | Profile `report`, build `build-rel`. #-minute load at run start: min #, max #; at the end #. A row measured above load # is not an idle-box number. | 2 | 1.06 | 1.72 | +62.3% |
| \| rand \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 42 | 50 | +19.0% |
| \| rand \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \|  | \| rand \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 8 | 102 | 122 | +19.6% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 5 | 30 | 42 | +40.0% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 7 | 142 | 150 | +5.6% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 510 | 562 | +10.2% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 522 | 382 | -26.8% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 3082 | 3942 | +27.9% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 24576 | 14382 | -41.5% |
| \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 1322 | 1370 | +3.6% |
| \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 9910 | 10110 | +2.0% |
| \| dense \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 11 | 42 | 50 | +19.0% |
| \| dense \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| | \| dense \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 8 | 90 | 102 | +13.3% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 8 | 90 | 102 | +13.3% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 322 | 162 | -49.7% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 582 | 670 | +15.1% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 370 | 382 | +3.2% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 3082 | 3950 | +28.2% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 24576 | 14342 | -41.6% |
| \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 1122 | 1182 | +5.3% |
| \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 7962 | 9082 | +14.1% |
| \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 3 | 139264 | 106496 | -23.5% |
| \| enum \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \|  | \| enum \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 8 | 62 | 70 | +12.9% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 8 | 62 | 70 | +12.9% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 30 | 22 | -26.7% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 3 | 590 | 650 | +10.2% |
| \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 350 | 342 | -2.3% |
| \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 3442 | 3050 | -11.4% |
| \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 24576 | 13722 | -44.2% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 1070 | 1202 | +12.3% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 7322 | 9350 | +27.7% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 3 | 90112 | 155648 | +72.7% |
| \| str \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 6 | 42 | 50 | +19.0% |
| \| str \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # | \| str \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 62 | 50 | -19.4% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 4 | 50 | 62 | +24.0% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 70 | 62 | -11.4% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 90 | 122 | +35.6% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 362 | 370 | +2.2% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 4010 | 3290 | -18.0% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 24576 | 14802 | -39.8% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 2370 | 2490 | +5.1% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 90112 | 106496 | +18.2% |
| \| rand \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 42 | 50 | +19.0% |
| \| rand \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \|  | \| rand \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 62 | 42 | -32.3% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 8 | 102 | 122 | +19.6% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 250 | 262 | +4.8% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 182 | 250 | +37.4% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 370 | 382 | +3.2% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 3210 | 3610 | +12.5% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 24576 | 14670 | -40.3% |
| \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 1410 | 1442 | +2.3% |
| \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 155648 | 172032 | +10.5% |
| \| dense \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 9 | 42 | 50 | +19.0% |
| \| dense \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| | \| dense \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 8 | 90 | 102 | +13.3% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 22 | 30 | +36.4% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 242 | 250 | +3.3% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 50 | 62 | +24.0% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 4 | 342 | 350 | +2.3% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 4182 | 3630 | -13.2% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 13 | 57344 | 40960 | -28.6% |
| \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 1222 | 1290 | +5.6% |
| \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 155648 | 172032 | +10.5% |
| \| enum \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \|  | \| enum \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 8 | 62 | 70 | +12.9% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 8 | 62 | 70 | +12.9% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 62 | 82 | +32.3% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 50 | 82 | +64.0% |
| \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 3 | 362 | 370 | +2.2% |
| \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 3002 | 3602 | +20.0% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 1062 | 1230 | +15.8% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 7362 | 8150 | +10.7% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 40960 | 57344 | +40.0% |
| \| str \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 42 | 50 | +19.0% |
| \| str \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # | \| str \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 8 | 142 | 150 | +5.6% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 8 | 142 | 150 | +5.6% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 122 | 130 | +6.6% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 762 | 830 | +8.9% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 362 | 370 | +2.2% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 3170 | 3342 | +5.4% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 24576 | 15230 | -38.0% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 2450 | 2650 | +8.2% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 3 | 40960 | 24576 | -40.0% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 188416 | 221184 | +17.4% |
| \| rand \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 42 | 50 | +19.0% |
| \| rand \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \|  | \| rand \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 8 | 102 | 122 | +19.6% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 7 | 50 | 42 | -16.0% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 162 | 150 | -7.4% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 270 | 202 | -25.2% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 402 | 382 | -5.0% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 3890 | 3990 | +2.6% |
| \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 1790 | 1822 | +1.8% |
| \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 3 | 73728 | 90112 | +22.2% |
| \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 450560 | 532480 | +18.2% |
| \| dense \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 9 | 42 | 50 | +19.0% |
| \| dense \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| | \| dense \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 22 | 30 | +36.4% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 22 | 30 | +36.4% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 122 | 182 | +49.2% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 490 | 402 | -18.0% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 5 | 390 | 382 | -2.1% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 3870 | 5802 | +49.9% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 57344 | 40960 | -28.6% |
| \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 1670 | 1842 | +10.3% |
| \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 450560 | 532480 | +18.2% |
| \| enum \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \|  | \| enum \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 8 | 62 | 70 | +12.9% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 8 | 62 | 70 | +12.9% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 3 | 530 | 270 | -49.1% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 62 | 50 | -19.4% |
| \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 3 | 362 | 370 | +2.2% |
| \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 3242 | 3050 | -5.9% |
| \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 24576 | 13822 | -43.8% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 1062 | 1202 | +13.2% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 7590 | 8690 | +14.5% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 57344 | 40960 | -28.6% |
| \| str \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 42 | 50 | +19.0% |
| \| str \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # | \| str \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 5 | 70 | 82 | +17.1% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 70 | 82 | +17.1% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 190 | 182 | -4.2% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 282 | 330 | +17.0% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 362 | 370 | +2.2% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 3642 | 3802 | +4.4% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 40960 | 24576 | -40.0% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 2890 | 3242 | +12.2% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 73728 | 57344 | -22.2% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 565248 | 614400 | +8.7% |
| \| rand \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 142 | 150 | +5.6% |
| \| rand \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \|  | \| rand \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 122 | 142 | +16.4% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 122 | 142 | +16.4% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 130 | 142 | +9.2% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 282 | 290 | +2.8% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 550 | 562 | +2.2% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 2482 | 5290 | +113.1% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 9 | 24576 | 40960 | +66.7% |
| \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 10170 | 10330 | +1.6% |
| \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 57344 | 40960 | -28.6% |
| \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 319488 | 253952 | -20.5% |
| \| dense \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 110 | 122 | +10.9% |
| \| dense \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| | \| dense \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 122 | 130 | +6.6% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 122 | 130 | +6.6% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 122 | 162 | +32.8% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 502 | 570 | +13.5% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 510 | 530 | +3.9% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 3610 | 2942 | -18.5% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 24576 | 40960 | +66.7% |
| \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 10190 | 10370 | +1.8% |
| \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 3 | 450560 | 1040384 | +130.9% |
| \| enum \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 110 | 130 | +18.2% |
| \| enum \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \|  | \| enum \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 122 | 130 | +6.6% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 130 | 142 | +9.2% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 130 | 142 | +9.2% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 242 | 262 | +8.3% |
| \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 510 | 530 | +3.9% |
| \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 8002 | 3910 | -51.1% |
| \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 24576 | 40960 | +66.7% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 10390 | 10442 | +0.5% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 3 | 57344 | 90112 | +57.1% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 335872 | 352256 | +4.9% |
| \| str \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 190 | 182 | -4.2% |
| \| str \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # | \| str \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 162 | 170 | +4.9% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 182 | 190 | +4.4% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 162 | 182 | +12.3% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 350 | 370 | +5.7% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 630 | 590 | -6.3% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 3530 | 3522 | -0.2% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 24576 | 40960 | +66.7% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 11622 | 12450 | +7.1% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 3 | 73728 | 90112 | +22.2% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 368640 | 385024 | +4.4% |
| \| rand \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 110 | 130 | +18.2% |
| \| rand \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \|  | \| rand \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 122 | 142 | +16.4% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 122 | 142 | +16.4% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 170 | 190 | +11.8% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 290 | 342 | +17.9% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 510 | 522 | +2.4% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 2682 | 3050 | +13.7% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 3 | 57344 | 40960 | -28.6% |
| \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 10670 | 11002 | +3.1% |
| \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 434176 | 417792 | -3.8% |
| \| dense \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 110 | 122 | +10.9% |
| \| dense \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| | \| dense \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 122 | 130 | +6.6% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 122 | 130 | +6.6% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 142 | 170 | +19.7% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 350 | 322 | -8.0% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 510 | 522 | +2.4% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 3802 | 3330 | -12.4% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 24576 | 40960 | +66.7% |
| \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 10682 | 10802 | +1.1% |
| \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 3 | 57344 | 73728 | +28.6% |
| \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 434176 | 417792 | -3.8% |
| \| enum \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 110 | 122 | +10.9% |
| \| enum \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \|  | \| enum \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 130 | 142 | +9.2% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 122 | 142 | +16.4% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 150 | 170 | +13.3% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 262 | 290 | +10.7% |
| \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 522 | 542 | +3.8% |
| \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 3690 | 3002 | -18.6% |
| \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 40960 | 24576 | -40.0% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 10662 | 10670 | +0.1% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 352256 | 319488 | -9.3% |
| \| str \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 142 | 150 | +5.6% |
| \| str \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # | \| str \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 162 | 170 | +4.9% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 162 | 170 | +4.9% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 202 | 222 | +9.9% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 410 | 622 | +51.7% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 542 | 550 | +1.5% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 3782 | 3150 | -16.7% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 5 | 40960 | 57344 | +40.0% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 12170 | 12602 | +3.5% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 3 | 139264 | 73728 | -47.1% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 483328 | 450560 | -6.8% |
| \| rand \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 110 | 122 | +10.9% |
| \| rand \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \|  | \| rand \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 122 | 142 | +16.4% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 122 | 142 | +16.4% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 210 | 242 | +15.2% |
| \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| rand \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 402 | 562 | +39.8% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 522 | 530 | +1.5% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 4890 | 3530 | -27.8% |
| \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| rand \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 13 | 73728 | 57344 | -22.2% |
| \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 11842 | 11850 | +0.1% |
| \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 106496 | 90112 | -15.4% |
| \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| rand \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 794624 | 876544 | +10.3% |
| \| dense \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 110 | 122 | +10.9% |
| \| dense \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| | \| dense \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 122 | 130 | +6.6% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 122 | 130 | +6.6% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 242 | 210 | -13.2% |
| \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # | \| dense \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 190 | 322 | +69.5% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 510 | 522 | +2.4% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 3530 | 3510 | -0.6% |
| \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| dense \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 24576 | 40960 | +66.7% |
| \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 12042 | 12030 | -0.1% |
| \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 3 | 122880 | 106496 | -13.3% |
| \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| dense \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 761856 | 778240 | +2.2% |
| \| enum \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 110 | 122 | +10.9% |
| \| enum \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \|  | \| enum \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 122 | 142 | +16.4% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 122 | 150 | +23.0% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 170 | 202 | +18.8% |
| \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / #  | \| enum \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 3 | 802 | 690 | -14.0% |
| \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 3 | 582 | 570 | -2.1% |
| \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| enum \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| - \| - \| | 2 | 3562 | 3130 | -12.1% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 11222 | 11522 | +2.7% |
| \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| enum \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 352256 | 335872 | -4.7% |
| \| str \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| floor \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 142 | 150 | +5.6% |
| \| str \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # | \| str \| floor_shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 162 | 170 | +4.9% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 162 | 170 | +4.9% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 242 | 270 | +11.6% |
| \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| | \| str \| shared \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 570 | 510 | -10.5% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 542 | 550 | +1.5% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 2 | 8690 | 6570 | -24.4% |
| \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \|  | \| str \| owner \| # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| # / # \| - \| | 8 | 40960 | 24576 | -40.0% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 13590 | 14170 | +4.3% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 90112 | 106496 | +18.2% |
| \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | \| str \| batch \| # \| - \| - \| - \| - \| - \| - \| - \| # / # \| | 2 | 843776 | 942080 | +11.7% |
| \| native \| seq \| # \| Dict \| # \| \| # \| # \| # \| # \| # \| | \| native \| seq \| # \| Dict \| # \| \| # \| # \| # \| # \| # \| | 3 | 2.8 | 3.2 | +14.3% |
| \| native \| seq \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \|  | \| native \| seq \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \| # \| | 4 | 2.8 | 3.1 | +10.7% |
| \| native \| seq \| # \| Set \| # \| \| # \| # \| # \| # \| # \| | \| native \| seq \| # \| Set \| # \| \| # \| # \| # \| # \| # \| | 3 | 2.9 | 3.2 | +10.3% |
| \| native \| seq \| # \| shared Set \| # \| #x \| # \| # \| # \| # \| # | \| native \| seq \| # \| shared Set \| # \| #x \| # \| # \| # \| # \| # \| | 4 | 2.9 | 3.1 | +6.9% |
| \| native \| seq \| # \| Dict \| # \| \| # \| # \| # \| # \| # \| | \| native \| seq \| # \| Dict \| # \| \| # \| # \| # \| # \| # \| | 3 | 2.8 | 3.1 | +10.7% |
| \| native \| seq \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \|  | \| native \| seq \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \| # \| | 2 | 89 | 98 | +10.1% |
| \| native \| seq \| # \| Set \| # \| \| # \| # \| # \| # \| # \| | \| native \| seq \| # \| Set \| # \| \| # \| # \| # \| # \| # \| | 3 | 2.9 | 3.1 | +6.9% |
| \| native \| seq \| # \| shared Set \| # \| #x \| # \| # \| # \| # \| # | \| native \| seq \| # \| shared Set \| # \| #x \| # \| # \| # \| # \| # \| | 2 | 70 | 74 | +5.7% |
| \| native \| rand \| # \| Dict \| # \| \| # \| # \| # \| # \| # \| | \| native \| rand \| # \| Dict \| # \| \| # \| # \| # \| # \| # \| | 3 | 2.9 | 3.2 | +10.3% |
| \| native \| rand \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \| | \| native \| rand \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \| # \| | 4 | 2.9 | 3.2 | +10.3% |
| \| native \| rand \| # \| Set \| # \| \| # \| # \| # \| # \| # \| | \| native \| rand \| # \| Set \| # \| \| # \| # \| # \| # \| # \| | 3 | 2.8 | 3.2 | +14.3% |
| \| native \| rand \| # \| shared Set \| # \| #x \| # \| # \| # \| # \|  | \| native \| rand \| # \| shared Set \| # \| #x \| # \| # \| # \| # \| # \| | 2 | 20 | 21 | +5.0% |
| \| native \| rand \| # \| Dict \| # \| \| # \| # \| # \| # \| # \| | \| native \| rand \| # \| Dict \| # \| \| # \| # \| # \| # \| # \| | 3 | 2.9 | 3.2 | +10.3% |
| \| native \| rand \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \| | \| native \| rand \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \| # \| | 2 | 124 | 125 | +0.8% |
| \| native \| rand \| # \| Set \| # \| \| # \| # \| # \| # \| # \| | \| native \| rand \| # \| Set \| # \| \| # \| # \| # \| # \| # \| | 3 | 2.9 | 3.2 | +10.3% |
| \| native \| rand \| # \| shared Set \| # \| #x \| # \| # \| # \| # \|  | \| native \| rand \| # \| shared Set \| # \| #x \| # \| # \| # \| # \| # \| | 2 | 100 | 99 | -1.0% |
| \| vm \| seq \| # \| Dict \| # \| \| # \| # \| # \| # \| # \| | \| vm \| seq \| # \| Dict \| # \| \| # \| # \| # \| # \| # \| | 3 | 14.6 | 18.1 | +24.0% |
| \| vm \| seq \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \| # \| | \| vm \| seq \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \| # \| | 4 | 14.7 | 18.2 | +23.8% |
| \| vm \| seq \| # \| Set \| # \| \| # \| # \| # \| # \| # \| | \| vm \| seq \| # \| Set \| # \| \| # \| # \| # \| # \| # \| | 3 | 15.5 | 18.2 | +17.4% |
| \| vm \| seq \| # \| shared Set \| # \| #x \| # \| # \| # \| # \| # \| | \| vm \| seq \| # \| shared Set \| # \| #x \| # \| # \| # \| # \| # \| | 4 | 15.4 | 18.1 | +17.5% |
| \| vm \| seq \| # \| Dict \| # \| \| # \| # \| # \| # \| # \| | \| vm \| seq \| # \| Dict \| # \| \| # \| # \| # \| # \| # \| | 3 | 15.5 | 18.1 | +16.8% |
| \| vm \| seq \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \| # \| | \| vm \| seq \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \| # \| | 2 | 89 | 96 | +7.9% |
| \| vm \| seq \| # \| Set \| # \| \| # \| # \| # \| # \| # \| | \| vm \| seq \| # \| Set \| # \| \| # \| # \| # \| # \| # \| | 3 | 15.5 | 18.1 | +16.8% |
| \| vm \| seq \| # \| shared Set \| # \| #x \| # \| # \| # \| # \| # \| | \| vm \| seq \| # \| shared Set \| # \| #x \| # \| # \| # \| # \| # \| | 2 | 71 | 75 | +5.6% |
| \| vm \| rand \| # \| Dict \| # \| \| # \| # \| # \| # \| # \| | \| vm \| rand \| # \| Dict \| # \| \| # \| # \| # \| # \| # \| | 3 | 14.6 | 18.1 | +24.0% |
| \| vm \| rand \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \| # \| | \| vm \| rand \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \| # \| | 4 | 14.6 | 18.3 | +25.3% |
| \| vm \| rand \| # \| Set \| # \| \| # \| # \| # \| # \| # \| | \| vm \| rand \| # \| Set \| # \| \| # \| # \| # \| # \| # \| | 3 | 15.5 | 18.3 | +18.1% |
| \| vm \| rand \| # \| shared Set \| # \| #x \| # \| # \| # \| # \| # \| | \| vm \| rand \| # \| shared Set \| # \| #x \| # \| # \| # \| # \| # \| | 2 | 20 | 21 | +5.0% |
| \| vm \| rand \| # \| Dict \| # \| \| # \| # \| # \| # \| # \| | \| vm \| rand \| # \| Dict \| # \| \| # \| # \| # \| # \| # \| | 3 | 14.7 | 18.3 | +24.5% |
| \| vm \| rand \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \| # \| | \| vm \| rand \| # \| shared Dict \| # \| #x \| # \| # \| # \| # \| # \| | 2 | 122 | 123 | +0.8% |
| \| vm \| rand \| # \| Set \| # \| \| # \| # \| # \| # \| # \| | \| vm \| rand \| # \| Set \| # \| \| # \| # \| # \| # \| # \| | 3 | 14.7 | 18.3 | +24.5% |
| \| vm \| rand \| # \| shared Set \| # \| #x \| # \| # \| # \| # \| # \| | \| vm \| rand \| # \| shared Set \| # \| #x \| # \| # \| # \| # \| # \| | 4 | 14.7 | 18.1 | +23.1% |
| \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.51 | 4.90 | +8.6% |
| \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.51 | 4.90 | +8.6% |
| \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.51 | 4.90 | +8.6% |
| \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.51 | 4.90 | +8.6% |
| \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.51 | 4.90 | +8.6% |
| \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.58 | 5.13 | +12.0% |
| \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.58 | 5.13 | +12.0% |
| \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.58 | 5.13 | +12.0% |
| \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.58 | 5.13 | +12.0% |
| \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.58 | 5.13 | +12.0% |
| \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.42 | 4.73 | +7.0% |
| \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.42 | 4.73 | +7.0% |
| \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.42 | 4.73 | +7.0% |
| \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.42 | 4.73 | +7.0% |
| \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.42 | 4.73 | +7.0% |
| \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.19 | 4.40 | +5.0% |
| \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.19 | 4.40 | +5.0% |
| \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.19 | 4.40 | +5.0% |
| \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.19 | 4.40 | +5.0% |
| \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| native \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.19 | 4.40 | +5.0% |
| \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.87 | 3.74 | -23.2% |
| \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.87 | 3.74 | -23.2% |
| \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.87 | 3.74 | -23.2% |
| \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.87 | 3.74 | -23.2% |
| \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.87 | 3.74 | -23.2% |
| \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.51 | 4.65 | +3.1% |
| \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.51 | 4.65 | +3.1% |
| \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.51 | 4.65 | +3.1% |
| \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.51 | 4.65 | +3.1% |
| \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| delins \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 4.51 | 4.65 | +3.1% |
| \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 3.68 | 3.61 | -1.9% |
| \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 3.68 | 3.61 | -1.9% |
| \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 3.68 | 3.61 | -1.9% |
| \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 3.68 | 3.61 | -1.9% |
| \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 3.68 | 3.61 | -1.9% |
| \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 3.31 | 3.57 | +7.9% |
| \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 3.31 | 3.57 | +7.9% |
| \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 3.31 | 3.57 | +7.9% |
| \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 3.31 | 3.57 | +7.9% |
| \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | \| vm \| replace \| # \| # \| # \| # \| # \| # \| # \| # \| | 2 | 3.31 | 3.57 | +7.9% |
| \| native \| # \| # \| # \| # \| | \| native \| # \| # \| # \| # \| | 2 | 1.26 | 1.19 | -5.6% |
| \| native \| # \| # \| # \| # \| | \| native \| # \| # \| # \| # \| | 2 | 1.10 | 1.05 | -4.5% |
| \| native \| # \| # \| # \| # \| | \| native \| # \| # \| # \| # \| | 2 | 0.54 | 0.53 | -1.9% |
| \| vm \| # \| # \| # \| # \| | \| vm \| # \| # \| # \| # \| | 2 | 0.72 | 0.62 | -13.9% |
| \| vm \| # \| # \| # \| # \| | \| vm \| # \| # \| # \| # \| | 2 | 0.59 | 0.54 | -8.5% |
| \| vm \| # \| # \| # \| # \| | \| vm \| # \| # \| # \| # \| | 2 | 0.34 | 0.32 | -5.9% |
| \| native \| fair \| # \| # \| # \| | \| native \| fair \| # \| # \| # \| | 2 | 3.40 | 3.63 | +6.8% |
| \| native \| fair \| # \| # \| # \| | \| native \| fair \| # \| # \| # \| | 2 | 1.99 | 2.35 | +18.1% |
| \| native \| fair \| # \| # \| # \| | \| native \| fair \| # \| # \| # \| | 2 | 1.16 | 0.90 | -22.4% |
| \| native \| long \| # \| # \| # \| | \| native \| long \| # \| # \| # \| | 2 | 0.23 | 0.24 | +4.3% |
| \| native \| long \| # \| # \| # \| | \| native \| long \| # \| # \| # \| | 2 | 0.91 | 0.86 | -5.5% |
| \| native \| long \| # \| # \| # \| | \| native \| long \| # \| # \| # \| | 2 | 0.84 | 0.74 | -11.9% |
| \| vm \| fair \| # \| # \| # \| | \| vm \| fair \| # \| # \| # \| | 2 | 2.10 | 2.27 | +8.1% |
| \| vm \| fair \| # \| # \| # \| | \| vm \| fair \| # \| # \| # \| | 2 | 1.24 | 1.22 | -1.6% |
| \| vm \| fair \| # \| # \| # \| | \| vm \| fair \| # \| # \| # \| | 2 | 0.91 | 0.95 | +4.4% |
| \| vm \| long \| # \| # \| # \| | \| vm \| long \| # \| # \| # \| | 3 | 316.8 | 317.7 | +0.3% |
| \| vm \| long \| # \| # \| # \| | \| vm \| long \| # \| # \| # \| | 2 | 0.28 | 0.27 | -3.6% |
| \| vm \| long \| # \| # \| # \| | \| vm \| long \| # \| # \| # \| | 2 | 0.47 | 0.50 | +6.4% |
| \| native \| # \| # \| # \| # \| # \| # \| # \| # \| #% \| | \| native \| # \| # \| # \| # \| # \| # \| # \| # \| #% \| | 2 | 516 | 539 | +4.5% |
| \| native \| # \| # \| # \| # \| # \| # \| # \| # \| #% \| | \| native \| # \| # \| # \| # \| # \| # \| # \| # \| #% \| | 2 | 366 | 472 | +29.0% |
| \| native \| # \| # \| # \| # \| # \| # \| # \| # \| #% \| | \| native \| # \| # \| # \| # \| # \| # \| # \| # \| #% \| | 2 | 264 | 273 | +3.4% |
| \| vm \| # \| # \| # \| # \| # \| # \| # \| # \| #% \| | \| vm \| # \| # \| # \| # \| # \| # \| # \| # \| #% \| | 2 | 73 | 70 | -4.1% |
| \| vm \| # \| # \| # \| # \| # \| # \| # \| # \| #% \| | \| vm \| # \| # \| # \| # \| # \| # \| # \| # \| #% \| | 2 | 221 | 293 | +32.6% |
| \| vm \| # \| # \| # \| # \| # \| # \| # \| # \| #% \| | \| vm \| # \| # \| # \| # \| # \| # \| # \| # \| #% \| | 2 | 175 | 208 | +18.9% |

403 line(s) paired (53 unchanged and omitted; a row shows the FIRST number that differs on its line), 167 current line(s) with no baseline partner.

### bench_task_park

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| total : # s | total : # s | 1 | 0.0177 | 0.0176 | -0.6% |
| per cycle : # ns | per cycle : # ns | 1 | 88.3 | 88.2 | -0.1% |

3 line(s) paired (1 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

## How to reproduce

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build build-rel -j8
tools/bench_report.sh --build-dir build-rel --out docs/reports/0.1.4/bench --cpus 2,4
```

Every bench binary above was run under `tools/memcap.sh`'s cage (8 GiB / 600s by default -- VELO_BENCH_REPORT_MEM_KB / VELO_BENCH_REPORT_TIMEOUT_S override it), matching this repo's "cage anything that runs generated or known-broken code" rule (bench_lang_eval compiles AND runs ~23 embedded domain.velo programs, both interpreted and natively-compiled).
