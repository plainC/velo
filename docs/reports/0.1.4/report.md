<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.4 release report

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
| Previous release | 0.1.3 |
| Idle-box threshold (1m load) | 2.0 |

## Summary

| Section | Status | Delta vs previous | Seconds | Output |
|---|---|---|---|---|
| bench | ok | raw-output line pairing vs 0.1.3 | 286 | bench/report.md |
| memory | ok | per-program KB vs 0.1.3 | 218 | memory-20261202T051706Z.md |
| latency | ok | tsv vs 0.1.3 | 102 | latency-20261202T052044Z.md |
| declines | ok | vs docs/reports/declines-baseline.json | 18 | declines-20261202T051220Z.md |
| compiler | ok | tsv vs 0.1.3 | 150 | compiler-20261202T052244Z.md |
| static | ok | tsv vs 0.1.3 | 33 | static-20261202T052514Z.md |
| binsize | ok | ceiling in tools/bin_size_allow.txt | 0 | binsize-20261202T051220Z.md |

A report, not a gate: nothing here is a threshold. Not yet covered (gitea #390): throughput, server, correctness health, footprint, test-suite health.

## bench

Status: ok, 286s.

Full output: [`bench/report.md`](bench/report.md)

| Field | Value |
|---|---|
| Bench CPUs | `taskset -c 2,4` (not: bench_multicore bench_ptrie_writers bench_ptrie_attempts bench_shared_coll) |


#### bench_bulk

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

#### bench_collections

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

#### bench_lang_eval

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

#### bench_multicore (unpinned: sweeps its own thread count)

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

#### bench_ptrie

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

#### bench_ptrie_append_off -- not run (takes its sizes as arguments; its own gate runs it)

#### bench_ptrie_append_on -- not run (takes its sizes as arguments; its own gate runs it)

#### bench_ptrie_attempts (unpinned: sweeps its own thread count)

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

#### bench_ptrie_writers (unpinned: sweeps its own thread count)

```
writers S=4 N=20000 M=20000 own build     10.539 Mops/s      7.6 ms
writers S=4 N=20000 M=20000 own replace   11.295 Mops/s      7.1 ms
writers S=4 N=20000 M=20000 own destroy 1051.799 Mops/s      0.1 ms
writers peak RSS 15984 KB, after 15740 KB
```

#### bench_regex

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

#### bench_served_dict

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

#### bench_shared_coll (unpinned: sweeps its own thread count)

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

#### bench_task_park

```
park/wake cycles : 200000
total            : 0.0176 s
per cycle        : 88.2 ns
```

#### Delta vs 0.1.3

##### bench_bulk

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

##### bench_collections

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 2 | 17.3 | 17.5 | +1.2% |
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 2 | 19.7 | 19.8 | +0.5% |
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 2 | 34.3 | 34.5 | +0.6% |
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 3 | 18.0 | 19.3 | +7.2% |
| region # chunk(s) of # B create+fill+destroy # ns/region | region # chunk(s) of # B create+fill+destroy # ns/region | 3 | 15.7 | 27.1 | +72.6% |
| region # chunk(s) of # B create+fill+destroy # ns/region | region # chunk(s) of # B create+fill+destroy # ns/region | 3 | 107.3 | 129.5 | +20.7% |

9 line(s) paired (3 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

##### bench_lang_eval

(not compared: this run is bench method: 2 (docs/bench-method.md), the baseline
bench method: 1; docs/bench-method.md: a new method is a new
baseline)

##### bench_multicore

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

##### bench_ptrie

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

##### bench_ptrie_attempts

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

##### bench_ptrie_census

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

##### bench_ptrie_writers

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| writers S=# N=# M=# own build # Mops/s # ms | writers S=# N=# M=# own build # Mops/s # ms | 4 | 11.912 | 10.539 | -11.5% |
| writers S=# N=# M=# own replace # Mops/s # ms | writers S=# N=# M=# own replace # Mops/s # ms | 4 | 12.570 | 11.295 | -10.1% |
| writers S=# N=# M=# own destroy # Mops/s # ms | writers S=# N=# M=# own destroy # Mops/s # ms | 4 | 837.515 | 1051.799 | +25.6% |
| writers peak RSS # KB, after # KB | writers peak RSS # KB, after # KB | 1 | 16256 | 15984 | -1.7% |

4 line(s) paired (0 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

##### bench_regex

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

##### bench_served_dict

(no baseline raw output in 0.1.3)

##### bench_shared_coll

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

##### bench_task_park

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| total : # s | total : # s | 1 | 0.0177 | 0.0176 | -0.6% |
| per cycle : # ns | per cycle : # ns | 1 | 88.3 | 88.2 | -0.1% |

3 line(s) paired (1 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

#### How to reproduce

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build build-rel -j8
tools/bench_report.sh --build-dir build-rel --out docs/reports/0.1.4/bench --cpus 2,4
```

Every bench binary above was run under `tools/memcap.sh`'s cage (8 GiB / 600s by default -- VELO_BENCH_REPORT_MEM_KB / VELO_BENCH_REPORT_TIMEOUT_S override it), matching this repo's "cage anything that runs generated or known-broken code" rule (bench_lang_eval compiles AND runs ~23 embedded domain.velo programs, both interpreted and natively-compiled).

## memory

Status: ok, 218s.

Full output: [`memory-20261202T051706Z.md`](memory-20261202T051706Z.md)

| Field | Value |
|---|---|
| Per-run cage | 4194304 KB RSS cap (cgroup MemoryMax), 60s clock |
| Live at exit | n/a — no ASan build at /var/tmp/velo-scratch/rel014-tree/build-asan (cmake -B build-asan -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_FLAGS="-fsanitize=address -fno-omit-frame-pointer -g" -DCMAKE_EXE_LINKER_FLAGS=-fsanitize=address) |
| Delta baseline | 0.1.3 |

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
| ack | 13560 | 2028 | 3848/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 61; native exit 61 |
| align | 13096 | 2044 | 104/131072 | 112/132096 | struct 336B, future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 78; native exit 78 |
| args_echo | - | - | - | - | - | - | - | - | - | skipped: main takes arguments |
| arithmetic | 13192 | 2096 | 40/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | n/a / n/a |  |
| array | 13748 | 2244 | 440/66560 | 976/65536 | array 5, range 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 18; native exit 18 |
| array_cross_container | 13784 | 2260 | 488/196864 | 768/133120 | list 1, array 4, struct 56B, string 1, dict 1, future 8 | n/a / n/a | 0.01 | 0.00 | n/a / n/a | VM exit 205; native exit 205 |
| array_cross_region | 13564 | 2260 | 104/131072 | 560/131584 | array 4, struct 32B, future 4 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 194; native exit 194 |
| array_iteration | 13432 | 2044 | 176/66560 | 592/65536 | array 3 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 20; native exit 20 |
| async_await_loop | 13180 | 2232 | 168/131072 | 0/0 | future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 146; native exit 146 |
| async_await_reread | 13436 | 2040 | 104/131072 | 0/0 | future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 63; native exit 63 |
| async_await_scalar | 13684 | 2300 | 112/131072 | 0/0 | future 2 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 47; native exit 47 |
| async_await_string | 13820 | 2236 | 88/131072 | 48/131584 | string 1, future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 12; native exit 12 |
| async_bare_container | 13732 | 2184 | 184/132096 | 320/132096 | string 2, dict 1, set 1, future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 33; native exit 33 |
| async_bare_list | 13404 | 2300 | 104/131072 | 144/66560 | list 2, string 2, future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 7; native exit 7 |
| async_bare_struct_containers | 13668 | 1956 | 200/131584 | 600/132096 | list 1, struct 120B, string 2, dict 1, future 2 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 24; native exit 24 |
| async_file | 13592 | 2300 | 296/66560 | 288/65536 | list 1, string 3 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 3; native exit 3 |
| async_grandchild_byref_arg | 13644 | 2240 | 96/196608 | 96/66048 | list 1, future 1 | n/a / n/a | 0.01 | 0.00 | n/a / n/a | VM exit 7; native exit 7 |
| async_grandchildren | 13584 | 2304 | 88/262144 | 0/0 | future 1 | n/a / n/a | 0.01 | 0.00 | n/a / n/a | VM exit 4; native exit 4 |
| async_guard | 13852 | 2296 | 336/65536 | 88/65536 | list 1, struct 24B | n/a / n/a | 0.01 | 0.00 | n/a / n/a | VM exit 22; native exit 22 |
| async_match_collection | 13764 | 2300 | 248/65792 | 400/65536 | list 1, dict 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 27; native exit 27 |
| async_math | 13448 | 2568 | 152/65536 | 0/0 | range 1 | n/a / n/a | 0.01 | 0.00 | n/a / n/a | VM exit 30; native exit 30 |
| async_method | 13204 | 2172 | 176/66560 | 8/65536 | struct 24B | n/a / n/a | 0.00 | 0.00 | n/a / n/a |  |
| async_nested_domains | 13252 | 2300 | 128/262144 | 0/0 | future 3 | n/a / n/a | 0.01 | 0.00 | n/a / n/a | VM exit 112; native exit 112 |
| async_range | 13772 | 2292 | 160/65536 | 0/0 | range 2 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 39; native exit 39 |
| async_struct | 13540 | 2228 | 152/65536 | 16/65536 | struct 32B, range 1 | n/a / n/a | 0.01 | 0.00 | n/a / n/a | VM exit 50; native exit 50 |
| async_struct_boundary | 13576 | 2300 | 96/131072 | 16/132096 | struct 64B, future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 100; native exit 100 |
| async_struct_container | 13224 | 2248 | 184/132096 | 792/66560 | struct 32B, string 2, dict 1, set 1, future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 33; native exit 33 |
| async_struct_dict | 13856 | 2248 | 184/131584 | 616/132096 | struct 80B, string 2, dict 1, future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 10; native exit 10 |
| async_struct_graph | 13696 | 2240 | 168/131072 | 304/66048 | struct 96B, future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 12; native exit 12 |
| async_struct_list | 13472 | 2244 | 96/131072 | 496/66048 | list 2, struct 32B, string 2, future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 8; native exit 8 |
| async_struct_str | 13060 | 2296 | 96/131072 | 48/132096 | struct 64B, string 1, future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 9; native exit 9 |
| async_struct_tree | 13464 | 2308 | 160/131072 | 896/66560 | list 4, struct 128B, future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 16; native exit 16 |
| async_tally | 13544 | 2300 | 184/65792 | 304/65536 | dict 1, range 1 | n/a / n/a | 0.01 | 0.00 | n/a / n/a | VM exit 6; native exit 6 |
| autograd_basic | 31604 | 2048 | 3728/67856 | 768/65536 | list 217, array 3, struct 13344B, string 87, range 1 | n/a / n/a | 0.06 | 0.00 | n/a / n/a |  |
| axis_reductions | 13400 | 2252 | 352/67584 | 2064/66560 | array 7, string 12 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 39; native exit 39 |
| binary_trees | 13388 | 2040 | 240/65536 | 8176/65536 | struct 16352B | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 255; native exit 255 |
| bits | 13896 | 2048 | 3344/69632 | 304/65536 | - | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 8; native exit 8 |
| booleans | 13464 | 2036 | 32/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 1; native exit 1 |
| bubblesort | 13548 | 2040 | 128/65536 | 560/65536 | list 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 93; native exit 93 |
| bytes_basics | 13516 | 2236 | 440/66560 | 288/65536 | list 1, struct 32B, string 5 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| calc_flat | 13884 | 2064 | 81984/148904 | 83872/131072 | list 1, struct 440B, string 18, dict 1, range 1 | n/a / n/a | 0.25 | 0.09 | n/a / n/a |  |
| chan_bounded | 13148 | 2044 | 168/196608 | 0/0 | future 2 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| chan_close | 13036 | 2100 | 104/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 3; native exit 3 |
| chan_domain_match | 13308 | 2240 | 88/131072 | 16/65536 | future 2 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| chan_forwarder | 13180 | 2200 | 176/196608 | 32/67072 | string 1, future 2 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 9; native exit 9 |
| chan_owner_backpressure | 13532 | 2040 | 168/131072 | 0/0 | future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 10; native exit 10 |
| chan_owner_feeds | 13676 | 2040 | 168/131072 | 0/0 | future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| chan_owner_recv | 13508 | 2232 | 88/196608 | 0/0 | future 2 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| chan_producer_branches | 13364 | 2044 | 168/196608 | 0/0 | future 2 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 22; native exit 22 |
| chan_recv_byref | 13464 | 2044 | 88/196608 | 32/66048 | string 1, future 2 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 11; native exit 11 |
| chan_sync_helper | 13436 | 2040 | 168/131072 | 0/0 | future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| chan_two_consumers | 13448 | 2044 | 168/327680 | 0/0 | future 4 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 100; native exit 100 |
| channels | 13436 | 2044 | 168/327680 | 0/0 | future 4 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 6; native exit 6 |
| char_result | 13256 | 2028 | 80/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 228; native exit 228 |
| chart_page | 23644 | 3028 | 1800/70880 | 106981/398336 | list 201, struct 18408B, string 556 | n/a / n/a | 0.03 | 0.00 | n/a / n/a |  |
| chart_svg | 23732 | 3016 | 1112/68736 | 76270/265216 | list 99, struct 9712B, string 410 | n/a / n/a | 0.03 | 0.00 | n/a / n/a |  |
| classifier_serve | - | - | - | - | - | - | - | - | - | skipped: main takes arguments |
| classifier_train | - | - | - | - | - | - | - | - | - | skipped: main takes arguments |
| closures | 14464 | 2044 | 704/66560 | 128/65536 | struct 64B | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| command_args | 13480 | 2036 | 256/65536 | 416/65536 | list 4 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 7; native exit 7 |
| command_dispatch | 13684 | 2292 | 96/65536 | 48/65536 | - | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 200; native exit 200 |
| compile_reflection | 13684 | 2040 | 184/67584 | 24/65536 | struct 56B | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| comprehension_iterables | 13484 | 2044 | 184/66304 | 1090/65536 | list 2, string 6, dict 1, set 2 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 31; native exit 31 |
| comprehensions | 13676 | 2292 | 384/66304 | 768/65536 | list 1, dict 1, set 1, range 3 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 145; native exit 145 |
| concurrency | 13688 | 2296 | 80/196608 | 0/0 | future 2 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| const_generics | 15204 | 2032 | 264/66560 | 192/66560 | list 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 8; native exit 8 |
| const_tables | 13504 | 2044 | 328/66304 | 1288/65536 | list 2, string 1, dict 3, set 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 30; native exit 30 |
| control_flow | 13508 | 2028 | 40/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 120; native exit 120 |
| coop_for | 12828 | 2216 | 152/65536 | 0/0 | range 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 68; native exit 68 |
| coop_for_list | 13728 | 2212 | 176/65536 | 16432/65536 | list 1, range 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 152; native exit 152 |
| coop_index_scan | 13152 | 2036 | 160/65536 | 80/65536 | list 1, range 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 100; native exit 100 |
| coop_loop | 13132 | 2028 | 152/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 68; native exit 68 |
| coop_scan | 13608 | 2100 | 160/65536 | 34/65536 | string 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 13; native exit 13 |
| coop_search | 13404 | 2036 | 152/65536 | 0/0 | range 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| coop_set | 13404 | 2040 | 160/65792 | 200/65536 | set 1 | n/a / n/a | 0.01 | 0.00 | n/a / n/a | VM exit 100; native exit 100 |
| copy_on_write | 13844 | 2044 | 96/131072 | 72/131584 | list 1, future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 7; native exit 7 |
| cuda_hello | 183296 | 147364 | 520/67584 | 12590114/12845245 | list 15, array 6, struct 232B, string 18, range 1 | n/a / n/a | 0.56 | 0.21 | n/a / n/a |  |
| dataflow | 13232 | 2300 | 104/196608 | 0/0 | future 2 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 60; native exit 60 |
| datasets_demo | 16344 | 2236 | 1232/68608 | 192/65536 | list 2, struct 32B | n/a / n/a | 0.01 | 0.00 | n/a / n/a | VM exit 3; native exit 3 |
| datetime | 14600 | 2284 | 336/65536 | 344/65536 | struct 344B, string 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 210; native exit 210 |
| default_args | 13400 | 2096 | 440/66560 | 480/65536 | string 5, range 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 54; native exit 54 |
| deferred_gate | 13744 | 2176 | 264/199680 | 16/131072 | future 2 | n/a / n/a | 0.01 | 0.01 | n/a / n/a |  |
| derive | 14020 | 2044 | 352/66560 | 248/65536 | struct 184B | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| derive_iter | 14484 | 2256 | 440/68608 | 3384/65536 | list 15, struct 784B, set 5 | n/a / n/a | 0.02 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| derive_name | 13392 | 2040 | 168/66560 | 304/65536 | string 3 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 10; native exit 10 |
| dict_compare | 13540 | 2236 | 792/67840 | 1632/65536 | string 4, dict 5 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| dict_int_match | 13536 | 2104 | 240/65792 | 248/65536 | dict 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| dict_int_mutate | 13008 | 2040 | 184/65792 | 248/65536 | dict 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 21; native exit 21 |
| dicts | 12892 | 2168 | 184/65792 | 368/65536 | dict 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 19; native exit 19 |
| domain_deadline | 13008 | 2176 | 96/197632 | 0/0 | future 2 | n/a / n/a | 0.05 | 0.05 | n/a / n/a | VM exit 7; native exit 7 |
| domain_escape_error | 13640 | 2256 | 352/199680 | 112/131072 | struct 32B, string 1, future 1 | n/a / n/a | 0.20 | 0.20 | n/a / n/a | VM exit 3; native exit 3 |
| domain_in_loop | 13240 | 2040 | 160/131072 | 0/0 | range 1, future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| domain_sleep | 13820 | 2168 | 96/131072 | 0/0 | future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 9; native exit 9 |
| dotted | 14056 | 2584 | 160/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 11; native exit 11 |
| double_buffer | 13404 | 2240 | 176/198656 | 128/131072 | string 2, future 2 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 60; native exit 60 |
| echo_server | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| elementwise_kernels | 20696 | 2792 | 7256/66560 | 3536/65536 | list 75, array 9, struct 3072B, string 28, range 1 | n/a / n/a | 0.02 | 0.00 | n/a / n/a |  |
| entry_fallible_str_faults | 13252 | 2040 | 96/131072 | 112/65536 | list 1, struct 24B | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 1; native exit 1 |
| entry_none_result | 13520 | 2096 | 88/66560 | 16/65536 | - | n/a / n/a | 0.00 | 0.00 | n/a / n/a |  |
| enum_main | 13328 | 2220 | 32/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 2; native exit 2 |
| enums | 13540 | 2028 | 32/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 2; native exit 2 |
| errors | 13536 | 2040 | 336/66560 | 80/65536 | struct 48B | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 106; native exit 106 |
| escape_join | 13616 | 2256 | 160/263168 | 72/131072 | struct 24B, future 2 | n/a / n/a | 0.01 | 0.00 | n/a / n/a | VM exit 7; native exit 7 |
| expr_tree | 13556 | 2040 | 488/65616 | 352/65536 | list 2, struct 160B | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 9; native exit 9 |
| extern_bool | 13560 | 2244 | 440/66560 | 64/65536 | - | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 1; native exit 1 |
| extern_out | 13544 | 2448 | 56/65536 | 16/65536 | list 2 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 192; native exit 192 |
| extern_view | 13424 | 2244 | 352/66560 | 96/65536 | string 3 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 127; native exit 127 |
| fallible_generator | 13984 | 2044 | 384/65536 | 144/65536 | list 1, struct 24B, range 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 23; native exit 23 |
| fallible_tuple | 13684 | 2256 | 320/131072 | 128/132096 | list 2, struct 80B, string 3, future 2 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 117; native exit 117 |
| fanout | 13568 | 2040 | 168/131072 | 0/0 | range 1, future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 29; native exit 29 |
| fanout_list | 13460 | 2236 | 176/131072 | 72/65536 | list 1, future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 120; native exit 120 |
| field_defaults | 13476 | 2036 | 112/65536 | 136/65536 | struct 120B | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 160; native exit 160 |
| flags_enum | 13668 | 2220 | 40/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 37; native exit 37 |
| fs_seek | 15100 | 2256 | 376/67584 | 272/65536 | string 4 | n/a / n/a | 0.01 | 0.00 | n/a / n/a | VM exit 32; native exit 32 |
| function_value_tables | 14356 | 2240 | 528/67840 | 1936/65536 | list 3, struct 224B, string 18, dict 1, range 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a |  |
| functions | 13756 | 2092 | 176/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 66; native exit 66 |
| gather_sum | 12856 | 2232 | 160/131072 | 0/0 | range 1, future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 29; native exit 29 |
| generator_tasks | 13476 | 2040 | 160/65536 | 112/65536 | list 1, range 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 34; native exit 34 |
| generic_struct_cross | 13552 | 2284 | 88/131072 | 8/132096 | struct 48B, future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 30; native exit 30 |
| generic_struct_graph_cross | 13620 | 2244 | 104/131072 | 304/66048 | struct 128B, future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 60; native exit 60 |
| generics | 13552 | 2100 | 112/65536 | 128/65536 | list 1, struct 80B | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 65; native exit 65 |
| grad_descent | 34720 | 7020 | 4536/67872 | 190984/196608 | list 318, array 1009, struct 14872B, string 121, range 2 | n/a / n/a | 0.06 | 0.00 | n/a / n/a |  |
| grade_book | - | - | - | - | - | - | - | - | - | skipped: reads stdin |
| html_cached | 50600 | 2984 | 2992/331600 | 226240/332800 | list 605, struct 43976B, string 963, set 5, range 1, future 5 | n/a / n/a | 0.13 | 0.00 | n/a / n/a |  |
| html_page | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| http_counter | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| http_hello | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| http_parse | 24292 | 2284 | 1128/66560 | 3120/132096 | list 8, struct 424B, string 32 | n/a / n/a | 0.04 | 0.00 | n/a / n/a | VM exit 15; native exit 15 |
| http_response | 24348 | 2336 | 1240/66560 | 1872/66560 | list 4, struct 384B, string 19 | n/a / n/a | 0.04 | 0.00 | n/a / n/a | VM exit 161; native exit 161 |
| http_routes | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| http_stats | - | - | - | - | - | - | - | - | - | skipped: main takes arguments |
| inline_await | 13476 | 2164 | 160/131072 | 0/0 | range 1, future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 30; native exit 30 |
| inventory | 16832 | 2292 | 7128/74288 | 3840/132096 | list 36, struct 200B, string 5, dict 1, set 1, range 1 | n/a / n/a | 0.01 | 0.00 | n/a / n/a |  |
| json_orders | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| lambda_in_async | 14956 | 2308 | 120/131072 | 32/65536 | struct 32B, future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 120; native exit 120 |
| linked_list | 13424 | 2040 | 144/65536 | 48/65536 | struct 96B | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 60; native exit 60 |
| list_of_sums | 13728 | 2248 | 288/131184 | 432/66048 | list 1, struct 88B, future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 59; native exit 59 |
| list_str_compare | 13000 | 2032 | 352/66560 | 592/65536 | list 3, string 4 | n/a / n/a | 0.01 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| lists | 13516 | 2228 | 112/65536 | 96/65536 | list 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 118; native exit 118 |
| logging_basics | 14040 | 2244 | 360/66560 | 576/65536 | list 1, struct 48B, string 3 | n/a / n/a | 0.00 | 0.00 | n/a / n/a |  |
| macro_item | 21548 | 2040 | 184/66560 | 64/65536 | list 36, struct 1216B, string 7 | n/a / n/a | 0.02 | 0.00 | n/a / n/a | VM exit 34; native exit 34 |
| macro_procedural | 21544 | 2036 | 96/66560 | 240/65536 | list 3, struct 192B, string 3 | n/a / n/a | 0.02 | 0.00 | n/a / n/a | VM exit 20; native exit 20 |
| macro_template | 14724 | 2036 | 264/66560 | 496/65536 | string 7 | n/a / n/a | 0.00 | 0.00 | n/a / n/a |  |
| mandelbrot | 13552 | 2036 | 80/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 174; native exit 174 |
| match_captures | 13440 | 2232 | 288/65536 | 160/65536 | list 1, struct 32B | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 30; native exit 30 |
| match_park | 13376 | 2292 | 96/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| match_strings | 13384 | 2036 | 176/65536 | 240/65536 | - | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 14; native exit 14 |
| math | 15144 | 2828 | 176/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 11; native exit 11 |
| matmul | 15328 | 2244 | 304/69632 | 1792/65536 | array 7, string 15 | n/a / n/a | 0.01 | 0.00 | n/a / n/a | VM exit 164; native exit 164 |
| metal_hello | 14852 | 2308 | 264/67584 | 16/65536 | - | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 77; native exit 77 |
| mixed_native | 13420 | 2288 | 240/65536 | 16/65536 | struct 32B, range 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 10; native exit 10 |
| model_roundtrip | 18692 | 2300 | 1256/68096 | 5888/66560 | list 6, array 12, struct 192B, string 40, dict 2 | n/a / n/a | 0.01 | 0.00 | n/a / n/a |  |
| multi_generic_struct_cross | 13228 | 2300 | 96/131072 | 40/132096 | struct 72B, future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 32; native exit 32 |
| mutable_lists | 13244 | 2104 | 104/65536 | 96/65536 | list 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 171; native exit 171 |
| named_loop_async | 13352 | 2048 | 1584/134144 | 32/131072 | range 2, future 2 | n/a / n/a | 0.00 | 0.00 | n/a / n/a |  |
| named_loop_sync | 13480 | 2048 | 1936/68608 | 112/65536 | range 2 | n/a / n/a | 0.00 | 0.00 | n/a / n/a |  |
| nested_generic_box | 13280 | 2044 | 176/66560 | 40/65536 | struct 72B | n/a / n/a | 0.00 | 0.00 | n/a / n/a |  |
| nested_generics | 13580 | 2044 | 248/65792 | 688/65536 | list 5, struct 64B, dict 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| nqueens | 13688 | 2036 | 664/65536 | 112/65536 | list 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 92; native exit 92 |
| one_liners | 13544 | 2036 | 192/65536 | 80/65536 | list 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 87; native exit 87 |
| opencl_hello | 204092 | 189400 | 656/67584 | 12588866/12845245 | list 43, array 5, struct 296B, string 16, range 1 | n/a / n/a | 0.40 | 0.25 | n/a / n/a |  |
| operators | 13300 | 2100 | 56/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 6; native exit 6 |
| os_sessions | 16576 | 2304 | 544/66560 | 864/66560 | list 2, struct 48B, string 16, dict 1 | n/a / n/a | 0.01 | 0.00 | n/a / n/a |  |
| parallel_for_capture | 13448 | 2236 | 120/720896 | 544/65536 | array 2, range 1, future 10 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 165; native exit 165 |
| parallel_for_min | 13536 | 2044 | 104/720896 | 240/65536 | array 1, range 1, future 10 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 29; native exit 29 |
| parallel_for_nd | 13524 | 2048 | 176/262144 | 224/131072 | array 1, range 1, future 3 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 66; native exit 66 |
| paths | 14660 | 2264 | 1672/134144 | 3080/69632 | list 1, struct 480B, string 58 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 3; native exit 3 |
| pattern_matching | 13124 | 2040 | 216/65792 | 384/65536 | list 1, struct 56B, dict 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 30; native exit 30 |
| poll_loop | 13712 | 2292 | 152/65536 | 0/0 | range 1 | n/a / n/a | 0.01 | 0.01 | n/a / n/a | VM exit 45; native exit 45 |
| print | 13368 | 2052 | 2288/134656 | 1120/65536 | list 5, struct 96B, string 3, dict 1, set 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a |  |
| priority | 15412 | 2260 | 192/533504 | 32/131072 | future 9 | n/a / n/a | 0.01 | 0.00 | n/a / n/a | VM exit 13; native exit 13 |
| protocol_await_result | 13532 | 2312 | 112/131072 | 264/66048 | struct 32B, future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 20; native exit 20 |
| protocol_in_async | 13320 | 2180 | 224/131072 | 32/65536 | struct 56B, future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| protocol_list | 13624 | 2044 | 272/65568 | 128/65536 | list 1, struct 56B | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 34; native exit 34 |
| protocol_select | 13764 | 2184 | 128/131072 | 264/66048 | struct 32B, future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 12; native exit 12 |
| protocol_spawn_arg | 13468 | 2244 | 112/131072 | 264/66048 | struct 24B, future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 36; native exit 36 |
| query_as_demo | 28980 | 6924 | 1336/66560 | 192/65536 | list 227, struct 7608B, string 177 | n/a / n/a | 0.05 | 0.00 | n/a / n/a |  |
| random | 14248 | 2040 | 328/65536 | 8/65536 | struct 24B | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 40; native exit 40 |
| range | 13544 | 2228 | 104/65536 | 0/0 | range 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 141; native exit 141 |
| raw_socket | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| read_input | 13616 | 2040 | 176/66560 | 128/65536 | list 1, string 3 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 3; native exit 3 |
| refine_narrow | 13280 | 2228 | 288/65536 | 352/65536 | list 3, struct 64B | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 163; native exit 163 |
| refine_of | 13728 | 2232 | 408/65536 | 368/65536 | list 2, struct 192B | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 172; native exit 172 |
| reflection | 14772 | 2036 | 96/65536 | 32/65536 | - | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 31; native exit 31 |
| regex | 14724 | 2280 | 208/65536 | 368/66560 | list 1, string 4 | n/a / n/a | 0.01 | 0.00 | n/a / n/a | VM exit 21; native exit 21 |
| secrets | 13468 | 2040 | 384/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| select | 13496 | 2300 | 112/196608 | 0/0 | future 2 | n/a / n/a | 0.05 | 0.05 | n/a / n/a | VM exit 200; native exit 200 |
| select_multi_byref | 12888 | 2300 | 96/197632 | 48/132096 | string 1, future 2 | n/a / n/a | 0.20 | 0.20 | n/a / n/a |  |
| select_multi_byref_loop | 13296 | 2300 | 176/263168 | 64/132608 | string 2, range 1, future 4 | n/a / n/a | 0.07 | 0.06 | n/a / n/a |  |
| select_typed_cases | 13432 | 2240 | 112/196608 | 80/66048 | string 2, future 2 | n/a / n/a | 0.03 | 0.03 | n/a / n/a | VM exit 27; native exit 27 |
| served_counter | 13468 | 2524 | 264/328704 | 80/327680 | string 2, range 1, future 4 | n/a / n/a | 0.01 | 0.00 | n/a / n/a |  |
| sets | 13580 | 2104 | 152/65792 | 200/65536 | set 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 14; native exit 14 |
| shapes | 13496 | 2036 | 192/65536 | 32/65536 | struct 56B | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 37; native exit 37 |
| shared_counter | 13920 | 3268 | 264/328704 | 0/0 | range 1, future 4 | n/a / n/a | 0.00 | 0.00 | n/a / n/a |  |
| sim_world | 17216 | 2520 | 880/67648 | 624/66560 | list 1, struct 152B, string 9, range 1 | n/a / n/a | 0.01 | 0.00 | n/a / n/a |  |
| sizeof | 13548 | 2100 | 88/65536 | 16/65536 | struct 32B | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 45; native exit 45 |
| socket_accept_if | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| socket_owner_child | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| socket_struct_helper | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| socket_write_after_close | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| sort | 14040 | 2044 | 368/65536 | 2944/65536 | list 36 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| sql_parse_demo | 16424 | 2300 | 792/67584 | 61360/65536 | list 13, struct 6960B, string 594 | n/a / n/a | 0.01 | 0.00 | n/a / n/a |  |
| sqlite3 | 15904 | 4148 | 368/66560 | 1216/66560 | list 11, string 11, range 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 244; native exit 244 |
| str_comprehensions | 13476 | 2044 | 384/66560 | 1648/65536 | string 23, dict 2, set 1, range 3 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 41; native exit 41 |
| str_enum | 13600 | 2104 | 344/66560 | 264/65536 | list 1, string 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 3; native exit 3 |
| string_methods | 13440 | 2104 | 136/65536 | 336/65536 | string 6 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 95; native exit 95 |
| strings | 13396 | 2104 | 184/65536 | 112/65536 | string 2 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 12; native exit 12 |
| struct_invariant | 13952 | 2236 | 568/65536 | 944/65536 | list 10, struct 480B | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 255; native exit 255 |
| structs | 13724 | 2100 | 128/66560 | 24/65536 | struct 56B | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 23; native exit 23 |
| subprocess | 16116 | 2288 | 536/328704 | 65601/524801 | list 4, struct 304B, string 3, dict 1, future 4 | n/a / n/a | 0.01 | 0.00 | n/a / n/a | VM exit 3; native exit 3 |
| sum_await_result | 13536 | 2308 | 192/131072 | 264/66048 | struct 24B, future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 25; native exit 25 |
| sum_in_async | 13688 | 2300 | 200/131072 | 8/65536 | struct 24B, future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 26; native exit 26 |
| sum_select | 13636 | 2312 | 192/131072 | 264/66048 | struct 32B, future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 12; native exit 12 |
| sum_spawn_arg | 13972 | 2248 | 176/196608 | 264/66560 | struct 56B, future 2 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 37; native exit 37 |
| sys | 14116 | 2048 | 192/65536 | 112/65536 | list 1, string 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a |  |
| task_result | 13324 | 2236 | 168/131072 | 112/66048 | list 1, future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 60; native exit 60 |
| tcp_echo | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| tensor_kernels | 14012 | 6972 | 616/67584 | 5920/65536 | array 17, string 23 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 152; native exit 152 |
| tensor_views | 13976 | 2240 | 352/67584 | 2272/65536 | array 5, string 14 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 99; native exit 99 |
| term_progress | 17240 | 2232 | 616/66560 | 912/66560 | list 1, struct 200B, string 31, range 2 | n/a / n/a | 0.09 | 0.08 | n/a / n/a |  |
| text_report | 14396 | 2272 | 2640/68608 | 6240/65536 | list 32, struct 64B, string 65, range 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a |  |
| text_scan | 13568 | 2228 | 184/65536 | 34/65536 | string 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 236; native exit 236 |
| tls_echo | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| tls_no_session | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| traffic_light | 13168 | 2100 | 96/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 30; native exit 30 |
| tui_top | - | - | - | - | - | - | - | - | - | skipped: reads stdin |
| tuples | 13488 | 2104 | 192/65536 | 88/65536 | list 2, struct 24B | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 76; native exit 76 |
| types | 13436 | 2036 | 112/65536 | 72/65536 | list 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a |  |
| valuetask_in_async | 14844 | 2044 | 96/131072 | 0/0 | future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 71; native exit 71 |
| varargs | 13452 | 2236 | 296/67072 | 992/65536 | list 4, dict 4 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 96; native exit 96 |
| write_file | 13556 | 2236 | 296/67584 | 272/65536 | list 1, string 3 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM exit 3; native exit 3 |
| ws_echo | - | - | - | - | - | - | - | - | - | skipped: opens sockets |

#### Set: apps

| program | VM peak KB | native peak KB | arena VM | arena native | pools (VM) | live at exit | VM s | native s | delta KB (VM / native) | notes |
|---|---:|---:|---|---|---|---|---:|---:|---|---|
| httpbench | - | - | - | - | - | - | - | - | - | skipped: main takes arguments |
| landq | - | - | - | - | - | - | - | - | - | skipped: main takes arguments |
| landq_capacity | 43816 | - | 528/7168 | - | - | n/a / n/a | 0.10 | - | n/a / n/a | native declined; VM exit 1 |
| landq_daemon | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| landq_growth | 51468 | - | 528/8192 | - | - | n/a / n/a | 0.14 | - | n/a / n/a | native declined; VM exit 1 |
| landq_land | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| landq_lease | 41092 | - | 528/7168 | - | - | n/a / n/a | 0.09 | - | n/a / n/a | native declined; VM exit 1 |
| landq_resolve | 20832 | - | 88/1024 | - | - | n/a / n/a | 0.02 | - | n/a / n/a | native declined; VM exit 1 |
| landq_selftest | - | - | - | - | - | - | - | - | - | skipped: main takes arguments |
| landq_store | 19692 | - | 88/1024 | - | - | n/a / n/a | 0.02 | - | n/a / n/a | native declined; VM exit 1 |
| loopboard | - | - | - | - | - | - | - | - | - | skipped: reads stdin |
| loopboard_box | 19796 | - | 0/0 | - | - | n/a / n/a | 0.02 | - | n/a / n/a | native declined; VM exit 1 |
| loopboard_box_test | 21324 | - | 0/0 | - | - | n/a / n/a | 0.03 | - | n/a / n/a | native declined; VM exit 1 |
| loopboard_hygiene | 67196 | - | 0/0 | - | - | n/a / n/a | 0.20 | - | n/a / n/a | native declined; VM exit 1 |
| loopboard_hygiene_test | 66492 | - | 0/0 | - | - | n/a / n/a | 0.21 | - | n/a / n/a | native declined; VM exit 1 |
| loopboard_issue | 75816 | - | 0/0 | - | - | n/a / n/a | 0.26 | - | n/a / n/a | native declined; VM exit 1 |
| loopboard_issue_test | 182160 | - | 704/11264 | - | - | n/a / n/a | 0.94 | - | n/a / n/a | native declined; VM exit 1 |
| loopboard_landq | 104024 | - | 528/7168 | - | - | n/a / n/a | 0.38 | - | n/a / n/a | native declined; VM exit 1 |
| loopboard_landq_test | 104436 | - | 528/7168 | - | - | n/a / n/a | 0.39 | - | n/a / n/a | native declined; VM exit 1 |
| loopboard_lanes | 59324 | - | 0/0 | - | - | n/a / n/a | 0.16 | - | n/a / n/a | native declined; VM exit 1 |
| loopboard_lanes_test | 60192 | - | 0/0 | - | - | n/a / n/a | 0.17 | - | n/a / n/a | native declined; VM exit 1 |
| loopboard_load | 64052 | - | 0/0 | - | - | n/a / n/a | 0.20 | - | n/a / n/a | native declined; VM exit 1 |
| loopboard_load_test | 65752 | - | 0/0 | - | - | n/a / n/a | 0.20 | - | n/a / n/a | native declined; VM exit 1 |
| loopboard_nightly | 47228 | - | 0/0 | - | - | n/a / n/a | 0.09 | - | n/a / n/a | native declined; VM exit 1 |
| loopboard_page | 34308 | - | 0/0 | - | - | n/a / n/a | 0.07 | - | n/a / n/a | native declined; VM exit 1 |
| loopboard_page_test | 45372 | - | 0/0 | - | - | n/a / n/a | 0.09 | - | n/a / n/a | native declined; VM exit 1 |
| loopboard_plan | 98152 | - | 0/0 | - | - | n/a / n/a | 0.33 | - | n/a / n/a | native declined; VM exit 1 |
| loopboard_plan_test | 183952 | - | 704/11264 | - | - | n/a / n/a | 0.98 | - | n/a / n/a | native declined; VM exit 1 |
| loopboard_records | 34292 | - | 0/0 | - | - | n/a / n/a | 0.07 | - | n/a / n/a | native declined; VM exit 1 |
| loopboard_reports | 76432 | - | 0/0 | - | - | n/a / n/a | 0.24 | - | n/a / n/a | native declined; VM exit 1 |
| loopboard_reports_test | 78544 | - | 0/0 | - | - | n/a / n/a | 0.23 | - | n/a / n/a | native declined; VM exit 1 |
| loopboard_scan | 70600 | - | 0/0 | - | - | n/a / n/a | 0.23 | - | n/a / n/a | native declined; VM exit 1 |
| loopboard_scan_test | 70216 | - | 0/0 | - | - | n/a / n/a | 0.24 | - | n/a / n/a | native declined; VM exit 1 |
| loopboard_selftest | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| loopboard_stats | 114732 | - | 528/7168 | - | - | n/a / n/a | 0.42 | - | n/a / n/a | native declined; VM exit 1 |
| loopboard_stats_test | 116644 | - | 528/7168 | - | - | n/a / n/a | 0.43 | - | n/a / n/a | native declined; VM exit 1 |
| loopboard_store | 49304 | - | 0/0 | - | - | n/a / n/a | 0.12 | - | n/a / n/a | native declined; VM exit 1 |
| loopboard_trends | 64104 | - | 0/0 | - | - | n/a / n/a | 0.20 | - | n/a / n/a | native declined; VM exit 1 |
| loopboard_trends_test | 65880 | - | 0/0 | - | - | n/a / n/a | 0.20 | - | n/a / n/a | native declined; VM exit 1 |
| velo_load | - | - | - | - | - | - | - | - | - | skipped: main takes arguments |
| velo_load_ctl | 16264 | - | 0/0 | - | - | n/a / n/a | 0.01 | - | n/a / n/a | native declined; VM exit 1 |
| velo_load_ctl_test | 16948 | - | 0/0 | - | - | n/a / n/a | 0.01 | - | n/a / n/a | native declined; VM exit 1 |
| velodump | 20484 | 2332 | 760/66560 | 8576/74752 | list 2, struct 3312B, string 133 | n/a / n/a | 0.02 | 0.00 | n/a / n/a |  |
| velofmt | 21652 | 2264 | 968/69632 | 11458/138240 | list 4, struct 3312B, string 165 | n/a / n/a | 0.02 | 0.00 | n/a / n/a |  |
| veloscan | 16460 | - | 0/0 | - | - | n/a / n/a | 0.01 | - | n/a / n/a | native declined; VM exit 1 |

#### Set: workloads

| program | VM peak KB | native peak KB | arena VM | arena native | pools (VM) | live at exit | VM s | native s | delta KB (VM / native) | notes |
|---|---:|---:|---|---|---|---|---:|---:|---|---|
| accept_spawn_loop | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| call_scope_loop | 13256 | 2360 | 81984/148904 | 82432/131072 | list 1, string 4, dict 1, range 1 | n/a / n/a | 0.40 | 0.30 | n/a / n/a |  |
| carried_field | 13520 | 2040 | 176/66560 | 192/65536 | struct 32B, string 3, range 1 | n/a / n/a | 0.16 | 0.09 | n/a / n/a |  |
| carry_64k | 13920 | 2868 | 272/66560 | 260144/720902 | string 3 | n/a / n/a | 0.35 | 0.16 | n/a / n/a |  |
| carry_inner_kept | 13904 | 2360 | 240/66560 | 327680/393216 | list 1, string 1, range 2 | n/a / n/a | 0.01 | 0.00 | n/a / n/a |  |
| coop_for_fstring_loop | 12740 | 2096 | 160/66560 | 128/65536 | string 2, range 1 | n/a / n/a | 0.08 | 0.05 | n/a / n/a |  |
| cycle_widen_trees | 13404 | 2044 | 240/66560 | 240/65536 | struct 480B, range 1 | n/a / n/a | 0.36 | 0.06 | n/a / n/a |  |
| deepcopy_loop | 16072 | 3264 | 200/132096 | 327680/713728 | list 2, range 1, future 1 | n/a / n/a | 1.42 | 0.19 | n/a / n/a |  |
| dict_cell_loop | 12936 | 2356 | 2600/69656 | 3328/65536 | struct 992B, dict 1 | n/a / n/a | 0.45 | 0.23 | n/a / n/a |  |
| dict_counting_loop | 12900 | 2240 | 184/67072 | 736/65536 | list 1, dict 2, range 1 | n/a / n/a | 0.34 | 0.28 | n/a / n/a |  |
| dunder_unrelated_loop | 13540 | 2040 | 168/66560 | 224/65536 | list 1, struct 48B, string 2 | n/a / n/a | 0.23 | 0.16 | n/a / n/a |  |
| exit_edge_loop | 13572 | 2356 | 360/66560 | 816/65536 | struct 48B, string 8, range 2 | n/a / n/a | 0.31 | 0.22 | n/a / n/a |  |
| extern_borrow_loop | 26728 | 2256 | 352/67584 | 528/65536 | string 7, range 1 | n/a / n/a | 0.52 | 0.32 | n/a / n/a |  |
| fan_out | 91800 | 6200 | 144/655426560 | 0/0 | future 10000 | n/a / n/a | 0.10 | 0.00 | n/a / n/a |  |
| field_append | 53748 | 31712 | 320000/590848 | 23957631/31324676 | list 20003, struct 3040440B, string 400012, range 1 | n/a / n/a | 0.14 | 0.05 | n/a / n/a |  |
| frame_depth | 118624 | 9968 | 57600144/57607168 | 0/0 | - | n/a / n/a | 0.63 | 0.00 | n/a / n/a | native exit 1 |
| gen_body_loop | 13400 | 2036 | 152/66560 | 176/65536 | string 3 | n/a / n/a | 0.12 | 0.08 | n/a / n/a |  |
| gen_carry_loop | 13536 | 2044 | 176/66560 | 256/65536 | list 1, string 3 | n/a / n/a | 0.09 | 0.08 | n/a / n/a |  |
| gen_fallible_pull | 13436 | 2044 | 304/66560 | 1208/65536 | struct 24B, string 17, range 1 | n/a / n/a | 0.12 | 0.08 | n/a / n/a |  |
| gen_instance_break | 13460 | 2232 | 232/66560 | 2048/131072 | list 1, string 4 | n/a / n/a | 0.05 | 0.03 | n/a / n/a |  |
| gen_instance_carry | 23876 | 8384 | 176/66560 | 6400692/6422528 | string 200015, range 1 | n/a / n/a | 0.21 | 0.16 | n/a / n/a |  |
| gen_instance_only | 13680 | 2040 | 232/66560 | 2048/131072 | list 1, string 4 | n/a / n/a | 0.04 | 0.02 | n/a / n/a |  |
| gen_instance_propagate | 13184 | 2352 | 288/66560 | 184/65536 | struct 24B, string 3 | n/a / n/a | 0.05 | 0.02 | n/a / n/a |  |
| gen_instance_return | 13156 | 2348 | 248/66560 | 176/65536 | string 3 | n/a / n/a | 0.04 | 0.02 | n/a / n/a |  |
| gen_instances | 12744 | 2352 | 224/66560 | 224/65536 | string 4 | n/a / n/a | 0.04 | 0.02 | n/a / n/a |  |
| header_range_break_loop | 13572 | 2040 | 81984/148904 | 82104/131072 | dict 1, range 2 | n/a / n/a | 0.14 | 0.07 | n/a / n/a |  |
| header_range_fail_loop | 13508 | 2040 | 81984/148904 | 82040/196608 | struct 24B, dict 1, range 2 | n/a / n/a | 0.17 | 0.04 | n/a / n/a |  |
| header_range_loop | 13424 | 2352 | 81984/148904 | 82104/131072 | dict 1, range 2 | n/a / n/a | 0.17 | 0.10 | n/a / n/a |  |
| header_range_return_loop | 13512 | 1980 | 81984/148904 | 82104/131072 | dict 1, range 2 | n/a / n/a | 0.09 | 0.03 | n/a / n/a |  |
| http_keepalive | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| interleaved_appends | 39236 | 25572 | 352/66560 | 22942464/24174159 | string 240006, range 1 | n/a / n/a | 0.03 | 0.02 | n/a / n/a |  |
| keyed_loop | 13460 | 2356 | 4040/74080 | 7248/65536 | dict 1, set 1 | n/a / n/a | 1.01 | 0.72 | n/a / n/a |  |
| list_cell_append_1m | 37664 | 25788 | 16000000/16843776 | 24454112/24576000 | list 1, struct 24B | n/a / n/a | 0.11 | 0.01 | n/a / n/a |  |
| list_cell_replace_loop | 13344 | 17968 | 16000/82944 | 16032352/16121856 | list 1, struct 24B | n/a / n/a | 0.06 | 0.01 | n/a / n/a |  |
| list_grow_turns | 29000 | 17908 | 120/66560 | 16908320/16973824 | list 2 | n/a / n/a | 0.14 | 0.00 | n/a / n/a |  |
| list_slice_loop | 14172 | 2552 | 176/66560 | 455008/553216 | list 2 | n/a / n/a | 0.07 | 0.06 | n/a / n/a |  |
| list_slots_1m | 75776 | 65012 | 120/66560 | 67371536/67633152 | list 9 | n/a / n/a | 0.55 | 0.03 | n/a / n/a |  |
| ll_accumulator | 13692 | 2296 | 328/66560 | 113712/326656 | string 2000, range 1 | n/a / n/a | 0.10 | 0.08 | n/a / n/a |  |
| ll_accumulator_param | 26952 | 8948 | 208/66560 | 7426983/7863221 | list 1, string 200000, range 1 | n/a / n/a | 0.02 | 0.00 | n/a / n/a |  |
| ll_call_fall_off | 13372 | 2044 | 536/67328 | 28336/66560 | list 301, string 7, dict 1, range 2 | n/a / n/a | 0.65 | 0.61 | n/a / n/a |  |
| ll_call_list | 13088 | 2040 | 184/66560 | 64189/130048 | list 1, string 1000, range 1 | n/a / n/a | 0.14 | 0.13 | n/a / n/a |  |
| ll_call_scope | 13248 | 2044 | 536/67328 | 28336/66560 | list 301, string 7, dict 1, range 2 | n/a / n/a | 0.65 | 0.60 | n/a / n/a |  |
| ll_callee_build | 12784 | 2308 | 16000/82944 | 128704/196608 | list 2, struct 60064B, string 1000, range 1 | n/a / n/a | 0.16 | 0.13 | n/a / n/a |  |
| ll_callee_chain | 13844 | 2500 | 81984/148904 | 210784/327680 | list 1, string 3000, dict 1, range 2 | n/a / n/a | 0.40 | 0.30 | n/a / n/a |  |
| ll_callee_param | 13828 | 2620 | 65632/132264 | 146048/262144 | list 1, string 2000, set 1, range 1 | n/a / n/a | 0.25 | 0.22 | n/a / n/a |  |
| ll_dict_str_keys | 13480 | 2612 | 81984/148904 | 114048/196608 | string 1000, dict 1, range 1 | n/a / n/a | 0.12 | 0.10 | n/a / n/a |  |
| ll_frame_twin_reuse | 12996 | 2168 | 360/66560 | 4352/72704 | list 1, struct 2208B, string 2, range 2 | n/a / n/a | 0.24 | 0.08 | n/a / n/a |  |
| ll_index_ring | 13304 | 2168 | 264/66560 | 53216/131072 | list 1, string 1000, range 1 | n/a / n/a | 0.09 | 0.07 | n/a / n/a |  |
| ll_lexer_tokens | 13352 | 2300 | 440/66560 | 214800/327680 | list 2, struct 112160B, string 1000, range 1 | n/a / n/a | 0.22 | 0.19 | n/a / n/a |  |
| ll_list_append | 13564 | 2040 | 176/66560 | 64192/131072 | list 1, string 1000, range 1 | n/a / n/a | 0.16 | 0.13 | n/a / n/a |  |
| ll_param_list | 13484 | 2232 | 208/66560 | 64189/130048 | list 1, string 1000, range 1 | n/a / n/a | 0.14 | 0.12 | n/a / n/a |  |
| ll_scan_call | 13748 | 2052 | 352/66560 | 80432/195584 | list 1, struct 40200B, string 1000, range 1 | n/a / n/a | 0.16 | 0.13 | n/a / n/a |  |
| ll_set_add | 13368 | 2300 | 65632/132264 | 97696/196608 | string 1000, set 1, range 1 | n/a / n/a | 0.14 | 0.09 | n/a / n/a |  |
| ll_stack_pop | 13460 | 2244 | 440/67072 | 368/131072 | list 2, string 2, dict 1, set 1, range 1 | n/a / n/a | 0.25 | 0.14 | n/a / n/a |  |
| ll_struct_append | 13552 | 2168 | 440/66560 | 80112/196608 | list 1, struct 32000B, string 1000, range 1 | n/a / n/a | 0.16 | 0.13 | n/a / n/a |  |
| ll_struct_index_ring | 13700 | 2228 | 352/66560 | 70808/196608 | list 1, struct 35200B, string 1000, range 1 | n/a / n/a | 0.08 | 0.07 | n/a / n/a |  |
| ll_struct_nested | 14060 | 2500 | 704/66560 | 144112/262144 | list 2, struct 80176B, string 1000, range 1 | n/a / n/a | 0.16 | 0.13 | n/a / n/a |  |
| ll_struct_restore | 13212 | 2352 | 192/66560 | 73568/196608 | list 2, struct 32000B, string 1000, range 1 | n/a / n/a | 0.15 | 0.11 | n/a / n/a |  |
| ll_sum_restore | 13532 | 2244 | 160912/260400 | 433632/524288 | list 3, struct 28072B, string 1000, dict 1, range 1 | n/a / n/a | 0.18 | 0.15 | n/a / n/a |  |
| macro_arg_stdin_loop | - | - | - | - | - | - | - | - | - | skipped: reads stdin |
| nested_index_callee | 15308 | 2244 | 88/66560 | 3312/65536 | list 41, struct 1312B, string 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a |  |
| nested_inner_rewind | 13816 | 2048 | 10232/77152 | 31904/131072 | list 1, string 100, dict 1, range 2 | n/a / n/a | 0.16 | 0.15 | n/a / n/a |  |
| nested_str_calls | 13636 | 2036 | 88/66560 | 1312/65536 | string 80 | n/a / n/a | 0.00 | 0.00 | n/a / n/a |  |
| read_chunk_stdin | - | - | - | - | - | - | - | - | - | skipped: reads stdin |
| recv_loop | 17328 | 6428 | 160/132096 | 176/65536 | string 3, range 1, future 1 | n/a / n/a | 0.05 | 0.03 | n/a / n/a |  |
| select_loop | 16808 | 3324 | 168/132096 | 0/0 | future 1 | n/a / n/a | 0.61 | 0.29 | n/a / n/a |  |
| self_call_loop | 13316 | 2104 | 1832/66560 | 2400/65536 | string 30, range 10 | n/a / n/a | 0.31 | 0.26 | n/a / n/a |  |
| served_churn | 13352 | 2760 | 264/66560 | 48352/131072 | list 1, string 1000, range 1 | n/a / n/a | 0.70 | 0.63 | n/a / n/a |  |
| served_grow_1m | 118616 | 108552 | 352/66560 | 0/0 | range 1 | n/a / n/a | 2.43 | 2.17 | n/a / n/a |  |
| served_overwrite_10m | 13788 | 3316 | 256/66560 | 564928/655360 | list 2, string 11000, range 1 | n/a / n/a | 3.17 | 2.93 | n/a / n/a |  |
| shared_dict_str_keys | 14448 | 4088 | 152/66560 | 128/65536 | string 2, range 1 | n/a / n/a | 0.24 | 0.21 | n/a / n/a |  |
| spawn_await_loop | 16840 | 3704 | 168/132096 | 0/0 | future 1 | n/a / n/a | 1.18 | 0.58 | n/a / n/a |  |
| spawn_await_str_loop | 16908 | 3964 | 168/132096 | 128/66560 | string 2, future 1 | n/a / n/a | 1.73 | 0.98 | n/a / n/a |  |
| spawn_copy_mut_call | 15976 | 2816 | 240/132096 | 360448/619264 | list 3, range 1, future 1 | n/a / n/a | 0.95 | 0.06 | n/a / n/a |  |
| stdin_read_twice | - | - | - | - | - | - | - | - | - | skipped: reads stdin |
| stdin_redirect | - | - | - | - | - | - | - | - | - | skipped: reads stdin |
| stdout_redirect_fds | 15164 | 2584 | 632/66560 | 357120/458752 | list 1, string 10005, range 1 | n/a / n/a | 0.01 | 0.00 | n/a / n/a |  |
| stdout_slot_loop | 13424 | 2168 | 160/66560 | 336/65536 | string 3, range 1 | n/a / n/a | 0.19 | 0.16 | n/a / n/a |  |
| str_append_loop | 22828 | 6900 | 264/66560 | 5559256/5816280 | string 200000 | n/a / n/a | 0.02 | 0.00 | n/a / n/a |  |
| str_loop | 13672 | 2036 | 176/66560 | 240/65536 | string 4 | n/a / n/a | 0.27 | 0.20 | n/a / n/a |  |
| struct_cells_1m | 84480 | 57024 | 232/66560 | 56448232/56623104 | list 1, struct 64000000B | n/a / n/a | 0.18 | 0.03 | n/a / n/a |  |
| struct_chan_inflight_1m | 520472 | 744412 | 160/132096 | 32/512065536 | struct 48B, range 1, future 1 | n/a / n/a | 0.30 | 0.24 | n/a / n/a |  |
| struct_slots_1m | 52308 | 25656 | 168/66560 | 24454112/24576000 | list 1, struct 32000000B | n/a / n/a | 0.12 | 0.01 | n/a / n/a |  |
| tls_write_loop | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| tuple_pairs | 41040 | 9912 | 168/66560 | 8562704/8650752 | list 200001 | n/a / n/a | 0.04 | 0.00 | n/a / n/a |  |

Machine form: `memory-20261202T051706Z.tsv`; per-program stats-run stderr under `raw/memory-20261202T051706Z/`.

## latency

Status: ok, 102s.

Full output: [`latency-20261202T052044Z.md`](latency-20261202T052044Z.md)

| Field | Value |
|---|---|
| Slice budget | 50 ms (VELO_CONFIG_SLICE_BUDGET_NS) |

Percentiles are log2-bucket upper bounds clamped to the exact max
(overstate by under 2x). Slice = one `run_fn` call; wait = enqueue to
dispatch. A report, not a gate. Probe jitter and the delta column are
pass 2. Raw numbers: `latency-20261202T052044Z.tsv`.

| Program | Backend | Status | Slice p50 | p99 | max | Over budget | Wait p50 | p99 | max |
|---|---|---|---|---|---|---|---|---|---|
| examples/ack.velo | vm | ok | 2.0 us | 70.2 us | 70.2 us | 0 | - | - | - |
| examples/ack.velo | native | ok | 6.7 us | 6.7 us | 6.7 us | 0 | - | - | - |
| examples/align.velo | vm | ok | 8.2 us | 23.3 us | 23.3 us | 0 | 1.7 us | 1.7 us | 1.7 us |
| examples/align.velo | native | ok | 4.0 us | 4.0 us | 4.0 us | 0 | 512 ns | 1.7 us | 1.7 us |
| examples/arithmetic.velo | vm | ok | 4.1 us | 12.0 us | 12.0 us | 0 | - | - | - |
| examples/arithmetic.velo | native | ok | 310 ns | 310 ns | 310 ns | 0 | - | - | - |
| examples/array.velo | vm | ok | 4.1 us | 41.5 us | 41.5 us | 0 | - | - | - |
| examples/array.velo | native | ok | 17.1 us | 17.1 us | 17.1 us | 0 | - | - | - |
| examples/array_cross_container.velo | vm | ok | 2.0 us | 24.8 us | 24.8 us | 0 | 128 ns | 2.6 us | 2.6 us |
| examples/array_cross_container.velo | native | ok | 1.0 us | 6.6 us | 6.6 us | 0 | 256 ns | 1.3 us | 1.3 us |
| examples/array_cross_region.velo | vm | ok | 4.1 us | 22.9 us | 22.9 us | 0 | 128 ns | 1.3 us | 1.3 us |
| examples/array_cross_region.velo | native | ok | 2.0 us | 9.7 us | 9.7 us | 0 | 128 ns | 1.5 us | 1.5 us |
| examples/array_iteration.velo | vm | ok | 4.1 us | 30.2 us | 30.2 us | 0 | - | - | - |
| examples/array_iteration.velo | native | ok | 12.8 us | 12.8 us | 12.8 us | 0 | - | - | - |
| examples/async_await_loop.velo | vm | ok | 512 ns | 8.2 us | 13.5 us | 0 | 128 ns | 1.0 us | 1.3 us |
| examples/async_await_loop.velo | native | ok | 256 ns | 3.7 us | 3.7 us | 0 | 128 ns | 512 ns | 770 ns |
| examples/async_await_reread.velo | vm | ok | 8.2 us | 14.5 us | 14.5 us | 0 | 1.3 us | 1.3 us | 1.3 us |
| examples/async_await_reread.velo | native | ok | 2.0 us | 8.3 us | 8.3 us | 0 | 512 ns | 1.3 us | 1.3 us |
| examples/async_await_scalar.velo | vm | ok | 2.0 us | 13.6 us | 13.6 us | 0 | 256 ns | 1.3 us | 1.3 us |
| examples/async_await_scalar.velo | native | ok | 256 ns | 4.0 us | 4.0 us | 0 | 256 ns | 2.3 us | 2.3 us |
| examples/async_await_string.velo | vm | ok | 8.2 us | 14.5 us | 14.5 us | 0 | 1.0 us | 1.4 us | 1.4 us |
| examples/async_await_string.velo | native | ok | 2.0 us | 4.8 us | 4.8 us | 0 | 512 ns | 2.1 us | 2.1 us |
| examples/async_bare_container.velo | vm | ok | 8.2 us | 23.8 us | 23.8 us | 0 | 1.0 us | 1.7 us | 1.7 us |
| examples/async_bare_container.velo | native | ok | 2.0 us | 7.2 us | 7.2 us | 0 | 512 ns | 1.6 us | 1.6 us |
| examples/async_bare_list.velo | vm | ok | 8.2 us | 22.5 us | 22.5 us | 0 | 2.0 us | 2.1 us | 2.1 us |
| examples/async_bare_list.velo | native | ok | 1.0 us | 3.9 us | 3.9 us | 0 | 512 ns | 1.4 us | 1.4 us |
| examples/async_bare_struct_containers.velo | vm | ok | 4.1 us | 17.9 us | 17.9 us | 0 | 256 ns | 1.8 us | 1.8 us |
| examples/async_bare_struct_containers.velo | native | ok | 2.0 us | 12.8 us | 12.8 us | 0 | 256 ns | 2.2 us | 2.2 us |
| examples/async_file.velo | vm | ok | 16.4 us | 64.9 us | 64.9 us | 0 | - | - | - |
| examples/async_file.velo | native | ok | 4.1 us | 54.8 us | 54.8 us | 0 | - | - | - |
| examples/async_grandchild_byref_arg.velo | vm | ok | 4.1 us | 20.1 us | 20.1 us | 0 | 512 ns | 3.2 us | 3.2 us |
| examples/async_grandchild_byref_arg.velo | native | ok | 1.0 us | 7.0 us | 7.0 us | 0 | 256 ns | 1.6 us | 1.6 us |
| examples/async_grandchildren.velo | vm | ok | 4.1 us | 17.5 us | 17.5 us | 0 | 256 ns | 1.2 us | 1.2 us |
| examples/async_grandchildren.velo | native | ok | 512 ns | 3.8 us | 3.8 us | 0 | 256 ns | 1.2 us | 1.2 us |
| examples/async_guard.velo | vm | ok | 4.1 us | 8.1 us | 8.1 us | 0 | - | - | - |
| examples/async_guard.velo | native | ok | 512 ns | 3.1 us | 3.1 us | 0 | - | - | - |
| examples/async_match_collection.velo | vm | ok | 8.2 us | 9.5 us | 9.5 us | 0 | - | - | - |
| examples/async_match_collection.velo | native | ok | 1.9 us | 1.9 us | 1.9 us | 0 | - | - | - |
| examples/async_math.velo | vm | ok | 2.0 us | 7.4 us | 7.4 us | 0 | - | - | - |
| examples/async_math.velo | native | ok | 1.0 us | 4.7 us | 4.7 us | 0 | - | - | - |
| examples/async_method.velo | vm | ok | 8.2 us | 11.4 us | 11.4 us | 0 | - | - | - |
| examples/async_method.velo | native | ok | 1.0 us | 4.8 us | 4.8 us | 0 | 1.0 us | 1.4 us | 1.4 us |
| examples/async_nested_domains.velo | vm | ok | 1.0 us | 21.4 us | 21.4 us | 0 | 7.6 us | 7.6 us | 7.6 us |
| examples/async_nested_domains.velo | native | ok | 256 ns | 11.1 us | 11.1 us | 0 | 4.1 us | 4.8 us | 4.8 us |
| examples/async_range.velo | vm | ok | 4.1 us | 11.4 us | 11.4 us | 0 | - | - | - |
| examples/async_range.velo | native | ok | 128 ns | 2.4 us | 2.4 us | 0 | - | - | - |
| examples/async_struct.velo | vm | ok | 2.0 us | 9.3 us | 9.3 us | 0 | - | - | - |
| examples/async_struct.velo | native | ok | 128 ns | 4.2 us | 4.2 us | 0 | - | - | - |
| examples/async_struct_boundary.velo | vm | ok | 4.1 us | 16.9 us | 16.9 us | 0 | 1.6 us | 1.6 us | 1.6 us |
| examples/async_struct_boundary.velo | native | ok | 2.0 us | 5.2 us | 5.2 us | 0 | 512 ns | 3.4 us | 3.4 us |
| examples/async_struct_container.velo | vm | ok | 8.2 us | 17.5 us | 17.5 us | 0 | 1.4 us | 1.4 us | 1.4 us |
| examples/async_struct_container.velo | native | ok | 7.3 us | 7.3 us | 7.3 us | 0 | 512 ns | 1.6 us | 1.6 us |
| examples/async_struct_dict.velo | vm | ok | 4.1 us | 29.4 us | 29.4 us | 0 | 1.4 us | 1.4 us | 1.4 us |
| examples/async_struct_dict.velo | native | ok | 2.0 us | 5.9 us | 5.9 us | 0 | 512 ns | 1.4 us | 1.4 us |
| examples/async_struct_graph.velo | vm | ok | 4.1 us | 18.6 us | 18.6 us | 0 | 1.0 us | 1.8 us | 1.8 us |
| examples/async_struct_graph.velo | native | ok | 1.0 us | 4.9 us | 4.9 us | 0 | 512 ns | 1.4 us | 1.4 us |
| examples/async_struct_list.velo | vm | ok | 16.4 us | 17.6 us | 17.6 us | 0 | 1.5 us | 1.5 us | 1.5 us |
| examples/async_struct_list.velo | native | ok | 4.1 us | 8.3 us | 8.3 us | 0 | 1.0 us | 6.6 us | 6.6 us |
| examples/async_struct_str.velo | vm | ok | 8.2 us | 19.3 us | 19.3 us | 0 | 1.4 us | 1.4 us | 1.4 us |
| examples/async_struct_str.velo | native | ok | 2.0 us | 5.2 us | 5.2 us | 0 | 1.0 us | 2.0 us | 2.0 us |
| examples/async_struct_tree.velo | vm | ok | 4.1 us | 21.4 us | 21.4 us | 0 | 1.0 us | 1.8 us | 1.8 us |
| examples/async_struct_tree.velo | native | ok | 1.0 us | 8.3 us | 8.3 us | 0 | 512 ns | 1.5 us | 1.5 us |
| examples/async_tally.velo | vm | ok | 512 ns | 9.9 us | 9.9 us | 0 | - | - | - |
| examples/async_tally.velo | native | ok | 1.0 us | 2.6 us | 2.6 us | 0 | - | - | - |
| examples/autograd_basic.velo | vm | ok | 4.1 us | 27.2 us | 27.2 us | 0 | - | - | - |
| examples/autograd_basic.velo | native | ok | 12.5 us | 12.5 us | 12.5 us | 0 | - | - | - |
| examples/axis_reductions.velo | vm | ok | 4.1 us | 48.6 us | 48.6 us | 0 | - | - | - |
| examples/axis_reductions.velo | native | ok | 23.1 us | 23.1 us | 23.1 us | 0 | - | - | - |
| examples/binary_trees.velo | vm | ok | 4.1 us | 81.2 us | 81.2 us | 0 | - | - | - |
| examples/binary_trees.velo | native | ok | 14.6 us | 14.6 us | 14.6 us | 0 | - | - | - |
| examples/bits.velo | vm | ok | 4.1 us | 19.6 us | 19.6 us | 0 | - | - | - |
| examples/bits.velo | native | ok | 8.1 us | 8.1 us | 8.1 us | 0 | - | - | - |
| examples/booleans.velo | vm | ok | 2.0 us | 10.2 us | 10.2 us | 0 | - | - | - |
| examples/booleans.velo | native | ok | 330 ns | 330 ns | 330 ns | 0 | - | - | - |
| examples/bubblesort.velo | vm | ok | 4.1 us | 74.5 us | 74.5 us | 0 | - | - | - |
| examples/bubblesort.velo | native | ok | 16.0 us | 16.0 us | 16.0 us | 0 | - | - | - |
| examples/bytes_basics.velo | vm | ok | 8.2 us | 27.5 us | 27.5 us | 0 | - | - | - |
| examples/bytes_basics.velo | native | ok | 8.0 us | 8.0 us | 8.0 us | 0 | - | - | - |
| examples/calc_flat.velo | vm | ok | 4.1 us | 251.1 ms | 251.1 ms | 1 | - | - | - |
| examples/calc_flat.velo | native | ok | 98.3 ms | 98.3 ms | 98.3 ms | 1 | - | - | - |
| examples/chan_bounded.velo | vm | ok | 4.1 us | 19.0 us | 19.0 us | 0 | 4.1 us | 4.9 us | 4.9 us |
| examples/chan_bounded.velo | native | ok | 512 ns | 7.0 us | 7.0 us | 0 | 1.0 us | 1.6 us | 1.6 us |
| examples/chan_close.velo | vm | ok | 2.0 us | 16.4 us | 16.4 us | 0 | - | - | - |
| examples/chan_close.velo | native | ok | 1.1 us | 1.1 us | 1.1 us | 0 | - | - | - |
| examples/chan_domain_match.velo | vm | ok | 4.1 us | 20.2 us | 20.2 us | 0 | 2.0 us | 2.0 us | 2.0 us |
| examples/chan_domain_match.velo | native | ok | 2.0 us | 6.4 us | 6.4 us | 0 | 1.0 us | 1.5 us | 1.5 us |
| examples/chan_forwarder.velo | vm | ok | 4.1 us | 18.9 us | 18.9 us | 0 | 8.2 us | 19.9 us | 19.9 us |
| examples/chan_forwarder.velo | native | ok | 2.0 us | 5.0 us | 5.0 us | 0 | 2.0 us | 8.0 us | 8.0 us |
| examples/chan_owner_backpressure.velo | vm | ok | 1.0 us | 17.5 us | 17.5 us | 0 | 512 ns | 5.0 us | 5.0 us |
| examples/chan_owner_backpressure.velo | native | ok | 256 ns | 4.1 us | 4.1 us | 0 | 256 ns | 1.0 us | 1.0 us |
| examples/chan_owner_feeds.velo | vm | ok | 4.1 us | 17.7 us | 17.7 us | 0 | 2.0 us | 2.4 us | 2.4 us |
| examples/chan_owner_feeds.velo | native | ok | 2.0 us | 8.2 us | 8.2 us | 0 | 1.0 us | 1.1 us | 1.1 us |
| examples/chan_owner_recv.velo | vm | ok | 4.1 us | 23.2 us | 23.2 us | 0 | 15.1 us | 15.1 us | 15.1 us |
| examples/chan_owner_recv.velo | native | ok | 1.0 us | 4.9 us | 4.9 us | 0 | 2.0 us | 2.7 us | 2.7 us |
| examples/chan_producer_branches.velo | vm | ok | 4.1 us | 15.6 us | 15.6 us | 0 | 4.1 us | 9.6 us | 9.6 us |
| examples/chan_producer_branches.velo | native | ok | 2.0 us | 5.3 us | 5.3 us | 0 | 2.0 us | 2.0 us | 2.0 us |
| examples/chan_recv_byref.velo | vm | ok | 4.1 us | 21.9 us | 21.9 us | 0 | 4.1 us | 8.7 us | 8.7 us |
| examples/chan_recv_byref.velo | native | ok | 2.0 us | 4.1 us | 4.1 us | 0 | 2.0 us | 2.6 us | 2.6 us |
| examples/chan_sync_helper.velo | vm | ok | 4.1 us | 22.8 us | 22.8 us | 0 | 2.0 us | 7.0 us | 7.0 us |
| examples/chan_sync_helper.velo | native | ok | 2.0 us | 8.0 us | 8.0 us | 0 | 1.0 us | 1.2 us | 1.2 us |
| examples/chan_two_consumers.velo | vm | ok | 4.1 us | 18.4 us | 18.4 us | 0 | 8.2 us | 12.2 us | 12.2 us |
| examples/chan_two_consumers.velo | native | ok | 256 ns | 6.1 us | 6.1 us | 0 | 2.0 us | 4.3 us | 4.3 us |
| examples/channels.velo | vm | ok | 4.1 us | 22.1 us | 22.1 us | 0 | 8.2 us | 12.8 us | 12.8 us |
| examples/channels.velo | native | ok | 1.0 us | 8.8 us | 8.8 us | 0 | 4.0 us | 4.0 us | 4.0 us |
| examples/char_result.velo | vm | ok | 4.1 us | 14.4 us | 14.4 us | 0 | - | - | - |
| examples/char_result.velo | native | ok | 300 ns | 300 ns | 300 ns | 0 | - | - | - |
| examples/chart_page.velo | vm | ok | 4.1 us | 1.4 ms | 1.4 ms | 0 | - | - | - |
| examples/chart_page.velo | native | ok | 442.3 us | 442.3 us | 442.3 us | 0 | - | - | - |
| examples/chart_svg.velo | vm | ok | 4.1 us | 789.4 us | 789.4 us | 0 | - | - | - |
| examples/chart_svg.velo | native | ok | 256.5 us | 256.5 us | 256.5 us | 0 | - | - | - |
| examples/closures.velo | vm | ok | 4.1 us | 20.1 us | 20.1 us | 0 | - | - | - |
| examples/closures.velo | native | ok | 10.2 us | 10.2 us | 10.2 us | 0 | - | - | - |
| examples/command_args.velo | vm | ok | 8.2 us | 17.7 us | 17.7 us | 0 | - | - | - |
| examples/command_args.velo | native | ok | 2.2 us | 2.2 us | 2.2 us | 0 | - | - | - |
| examples/command_dispatch.velo | vm | ok | 8.1 us | 8.1 us | 8.1 us | 0 | - | - | - |
| examples/command_dispatch.velo | native | ok | 512 ns | 2.1 us | 2.1 us | 0 | - | - | - |
| examples/compile_reflection.velo | vm | ok | 4.1 us | 22.2 us | 22.2 us | 0 | - | - | - |
| examples/compile_reflection.velo | native | ok | 5.7 us | 5.7 us | 5.7 us | 0 | - | - | - |
| examples/comprehension_iterables.velo | vm | ok | 4.1 us | 20.3 us | 20.3 us | 0 | - | - | - |
| examples/comprehension_iterables.velo | native | ok | 5.1 us | 5.1 us | 5.1 us | 0 | - | - | - |
| examples/comprehensions.velo | vm | ok | 4.1 us | 22.1 us | 22.1 us | 0 | - | - | - |
| examples/comprehensions.velo | native | ok | 3.6 us | 3.6 us | 3.6 us | 0 | - | - | - |
| examples/concurrency.velo | vm | ok | 2.0 us | 16.3 us | 16.3 us | 0 | 4.1 us | 10.9 us | 10.9 us |
| examples/concurrency.velo | native | ok | 512 ns | 4.2 us | 4.2 us | 0 | 2.0 us | 3.3 us | 3.3 us |
| examples/const_generics.velo | vm | ok | 4.1 us | 23.8 us | 23.8 us | 0 | - | - | - |
| examples/const_generics.velo | native | ok | 5.7 us | 5.7 us | 5.7 us | 0 | - | - | - |
| examples/const_tables.velo | vm | ok | 4.1 us | 24.3 us | 24.3 us | 0 | - | - | - |
| examples/const_tables.velo | native | ok | 6.8 us | 6.8 us | 6.8 us | 0 | - | - | - |
| examples/control_flow.velo | vm | ok | 4.1 us | 16.6 us | 16.6 us | 0 | - | - | - |
| examples/control_flow.velo | native | ok | 190 ns | 190 ns | 190 ns | 0 | - | - | - |
| examples/coop_for.velo | vm | ok | 30.5 us | 30.5 us | 30.5 us | 0 | - | - | - |
| examples/coop_for.velo | native | ok | 960 ns | 960 ns | 960 ns | 0 | - | - | - |
| examples/coop_for_list.velo | vm | ok | 65.5 us | 102.8 us | 102.8 us | 0 | - | - | - |
| examples/coop_for_list.velo | native | ok | 4.1 us | 11.7 us | 11.7 us | 0 | - | - | - |
| examples/coop_index_scan.velo | vm | ok | 4.1 us | 14.7 us | 14.7 us | 0 | - | - | - |
| examples/coop_index_scan.velo | native | ok | 2.9 us | 2.9 us | 2.9 us | 0 | - | - | - |
| examples/coop_loop.velo | vm | ok | 32.8 us | 35.6 us | 35.6 us | 0 | - | - | - |
| examples/coop_loop.velo | native | ok | 1.6 us | 1.6 us | 1.6 us | 0 | - | - | - |
| examples/coop_scan.velo | vm | ok | 4.1 us | 13.6 us | 13.6 us | 0 | - | - | - |
| examples/coop_scan.velo | native | ok | 2.5 us | 2.5 us | 2.5 us | 0 | - | - | - |
| examples/coop_search.velo | vm | ok | 4.1 us | 16.9 us | 16.9 us | 0 | - | - | - |
| examples/coop_search.velo | native | ok | 680 ns | 680 ns | 680 ns | 0 | - | - | - |
| examples/coop_set.velo | vm | ok | 4.1 us | 14.3 us | 14.3 us | 0 | - | - | - |
| examples/coop_set.velo | native | ok | 4.4 us | 4.4 us | 4.4 us | 0 | - | - | - |
| examples/copy_on_write.velo | vm | ok | 4.1 us | 23.2 us | 23.2 us | 0 | 1.0 us | 1.2 us | 1.2 us |
| examples/copy_on_write.velo | native | ok | 5.5 us | 5.5 us | 5.5 us | 0 | 512 ns | 1.3 us | 1.3 us |
| examples/cuda_hello.velo | vm | ok | 4.1 us | 357.5 ms | 357.5 ms | 1 | - | - | - |
| examples/cuda_hello.velo | native | ok | 190.3 ms | 190.3 ms | 190.3 ms | 1 | - | - | - |
| examples/dataflow.velo | vm | ok | 2.0 us | 16.0 us | 16.0 us | 0 | 2.0 us | 10.9 us | 10.9 us |
| examples/dataflow.velo | native | ok | 512 ns | 4.7 us | 4.7 us | 0 | 1.0 us | 2.2 us | 2.2 us |
| examples/datasets_demo.velo | vm | ok | 4.1 us | 28.1 us | 28.1 us | 0 | - | - | - |
| examples/datasets_demo.velo | native | ok | 7.7 us | 7.7 us | 7.7 us | 0 | - | - | - |
| examples/datetime.velo | vm | ok | 4.1 us | 41.2 us | 41.2 us | 0 | - | - | - |
| examples/datetime.velo | native | ok | 15.6 us | 15.6 us | 15.6 us | 0 | - | - | - |
| examples/default_args.velo | vm | ok | 4.1 us | 24.2 us | 24.2 us | 0 | - | - | - |
| examples/default_args.velo | native | ok | 5.5 us | 5.5 us | 5.5 us | 0 | - | - | - |
| examples/deferred_gate.velo | vm | ok | 4.1 us | 20.9 us | 20.9 us | 0 | 2.0 us | 10.0 ms | 10.0 ms |
| examples/deferred_gate.velo | native | ok | 1.0 us | 10.3 us | 10.3 us | 0 | 512 ns | 10.0 ms | 10.0 ms |
| examples/derive.velo | vm | ok | 4.1 us | 26.2 us | 26.2 us | 0 | - | - | - |
| examples/derive.velo | native | ok | 8.3 us | 8.3 us | 8.3 us | 0 | - | - | - |
| examples/derive_iter.velo | vm | ok | 4.1 us | 55.9 us | 55.9 us | 0 | - | - | - |
| examples/derive_iter.velo | native | ok | 23.2 us | 23.2 us | 23.2 us | 0 | - | - | - |
| examples/derive_name.velo | vm | ok | 4.1 us | 19.8 us | 19.8 us | 0 | - | - | - |
| examples/derive_name.velo | native | ok | 5.9 us | 5.9 us | 5.9 us | 0 | - | - | - |
| examples/dict_compare.velo | vm | ok | 4.1 us | 19.4 us | 19.4 us | 0 | - | - | - |
| examples/dict_compare.velo | native | ok | 5.5 us | 5.5 us | 5.5 us | 0 | - | - | - |
| examples/dict_int_match.velo | vm | ok | 4.1 us | 17.1 us | 17.1 us | 0 | - | - | - |
| examples/dict_int_match.velo | native | ok | 2.5 us | 2.5 us | 2.5 us | 0 | - | - | - |
| examples/dict_int_mutate.velo | vm | ok | 4.1 us | 19.2 us | 19.2 us | 0 | - | - | - |
| examples/dict_int_mutate.velo | native | ok | 4.2 us | 4.2 us | 4.2 us | 0 | - | - | - |
| examples/dicts.velo | vm | ok | 2.0 us | 20.2 us | 20.2 us | 0 | - | - | - |
| examples/dicts.velo | native | ok | 2.6 us | 2.6 us | 2.6 us | 0 | - | - | - |
| examples/domain_deadline.velo | vm | ok | 2.0 us | 16.3 us | 16.3 us | 0 | 512 ns | 3.2 us | 3.2 us |
| examples/domain_deadline.velo | native | ok | 1.0 us | 4.6 us | 4.6 us | 0 | 1.0 us | 1.7 us | 1.7 us |
| examples/domain_escape_error.velo | vm | ok | 8.2 us | 21.8 us | 21.8 us | 0 | 2.0 us | 2.7 us | 2.7 us |
| examples/domain_escape_error.velo | native | ok | 4.1 us | 20.4 us | 20.4 us | 0 | 1.0 us | 4.5 us | 4.5 us |
| examples/domain_in_loop.velo | vm | ok | 2.0 us | 16.6 us | 16.6 us | 0 | 256 ns | 1.7 us | 1.7 us |
| examples/domain_in_loop.velo | native | ok | 512 ns | 3.5 us | 3.5 us | 0 | 128 ns | 790 ns | 790 ns |
| examples/domain_sleep.velo | vm | ok | 8.2 us | 15.5 us | 15.5 us | 0 | 512 ns | 2.5 us | 2.5 us |
| examples/domain_sleep.velo | native | ok | 3.6 us | 3.6 us | 3.6 us | 0 | 512 ns | 540 ns | 540 ns |
| examples/dotted.velo | vm | ok | 2.0 us | 16.1 us | 16.1 us | 0 | - | - | - |
| examples/dotted.velo | native | ok | 1.9 us | 1.9 us | 1.9 us | 0 | - | - | - |
| examples/double_buffer.velo | vm | ok | 2.0 us | 19.2 us | 19.2 us | 0 | 2.0 us | 8.6 us | 8.6 us |
| examples/double_buffer.velo | native | ok | 1.0 us | 5.5 us | 5.5 us | 0 | 1.0 us | 4.7 us | 4.7 us |
| examples/elementwise_kernels.velo | vm | ok | 4.1 us | 41.5 us | 41.5 us | 0 | - | - | - |
| examples/elementwise_kernels.velo | native | ok | 24.5 us | 24.5 us | 24.5 us | 0 | - | - | - |
| examples/entry_fallible_str_faults.velo | vm | ok | 4.1 us | 21.4 us | 21.4 us | 0 | - | - | - |
| examples/entry_fallible_str_faults.velo | native | ok | 3.0 us | 3.0 us | 3.0 us | 0 | - | - | - |
| examples/entry_none_result.velo | vm | ok | 4.1 us | 19.4 us | 19.4 us | 0 | - | - | - |
| examples/entry_none_result.velo | native | ok | 2.8 us | 2.8 us | 2.8 us | 0 | - | - | - |
| examples/enum_main.velo | vm | ok | 4.1 us | 12.7 us | 12.7 us | 0 | - | - | - |
| examples/enum_main.velo | native | ok | 110 ns | 110 ns | 110 ns | 0 | - | - | - |
| examples/enums.velo | vm | ok | 4.1 us | 13.6 us | 13.6 us | 0 | - | - | - |
| examples/enums.velo | native | ok | 120 ns | 120 ns | 120 ns | 0 | - | - | - |
| examples/errors.velo | vm | ok | 4.1 us | 18.8 us | 18.8 us | 0 | - | - | - |
| examples/errors.velo | native | ok | 3.8 us | 3.8 us | 3.8 us | 0 | - | - | - |
| examples/escape_join.velo | vm | ok | 8.2 us | 15.2 us | 15.2 us | 0 | 2.0 us | 6.9 us | 6.9 us |
| examples/escape_join.velo | native | ok | 2.0 us | 7.4 us | 7.4 us | 0 | 512 ns | 2.5 us | 2.5 us |
| examples/expr_tree.velo | vm | ok | 4.1 us | 20.1 us | 20.1 us | 0 | - | - | - |
| examples/expr_tree.velo | native | ok | 1.9 us | 1.9 us | 1.9 us | 0 | - | - | - |
| examples/extern_bool.velo | vm | ok | 4.1 us | 30.8 us | 30.8 us | 0 | - | - | - |
| examples/extern_bool.velo | native | ok | 6.6 us | 6.6 us | 6.6 us | 0 | - | - | - |
| examples/extern_out.velo | vm | ok | 4.1 us | 26.5 us | 26.5 us | 0 | - | - | - |
| examples/extern_out.velo | native | ok | 5.4 us | 5.4 us | 5.4 us | 0 | - | - | - |
| examples/extern_view.velo | vm | ok | 4.1 us | 28.5 us | 28.5 us | 0 | - | - | - |
| examples/extern_view.velo | native | ok | 4.8 us | 4.8 us | 4.8 us | 0 | - | - | - |
| examples/fallible_generator.velo | vm | ok | 8.2 us | 27.8 us | 27.8 us | 0 | - | - | - |
| examples/fallible_generator.velo | native | ok | 4.0 us | 4.0 us | 4.0 us | 0 | - | - | - |
| examples/fallible_tuple.velo | vm | ok | 4.1 us | 24.7 us | 24.7 us | 0 | 256 ns | 1.2 us | 1.2 us |
| examples/fallible_tuple.velo | native | ok | 2.0 us | 5.8 us | 5.8 us | 0 | 256 ns | 1.6 us | 1.6 us |
| examples/fanout.velo | vm | ok | 512 ns | 15.8 us | 15.8 us | 0 | 128 ns | 1.8 us | 1.8 us |
| examples/fanout.velo | native | ok | 256 ns | 4.3 us | 4.3 us | 0 | 128 ns | 2.1 us | 2.1 us |
| examples/fanout_list.velo | vm | ok | 1.0 us | 15.1 us | 15.1 us | 0 | 128 ns | 1.8 us | 1.8 us |
| examples/fanout_list.velo | native | ok | 512 ns | 3.8 us | 3.8 us | 0 | 128 ns | 1.3 us | 1.3 us |
| examples/field_defaults.velo | vm | ok | 2.0 us | 12.0 us | 12.0 us | 0 | - | - | - |
| examples/field_defaults.velo | native | ok | 1.6 us | 1.6 us | 1.6 us | 0 | - | - | - |
| examples/flags_enum.velo | vm | ok | 4.1 us | 15.1 us | 15.1 us | 0 | - | - | - |
| examples/flags_enum.velo | native | ok | 170 ns | 170 ns | 170 ns | 0 | - | - | - |
| examples/fs_seek.velo | vm | ok | 4.1 us | 61.4 us | 61.4 us | 0 | - | - | - |
| examples/fs_seek.velo | native | ok | 59.2 us | 59.2 us | 59.2 us | 0 | - | - | - |
| examples/function_value_tables.velo | vm | ok | 4.1 us | 33.8 us | 33.8 us | 0 | - | - | - |
| examples/function_value_tables.velo | native | ok | 10.4 us | 10.4 us | 10.4 us | 0 | - | - | - |
| examples/functions.velo | vm | ok | 2.0 us | 13.7 us | 13.7 us | 0 | - | - | - |
| examples/functions.velo | native | ok | 1.1 us | 1.1 us | 1.1 us | 0 | - | - | - |
| examples/gather_sum.velo | vm | ok | 512 ns | 14.0 us | 14.0 us | 0 | 128 ns | 1.6 us | 1.6 us |
| examples/gather_sum.velo | native | ok | 256 ns | 8.5 us | 8.5 us | 0 | 128 ns | 1.1 us | 1.1 us |
| examples/generator_tasks.velo | vm | ok | 4.1 us | 23.7 us | 23.7 us | 0 | - | - | - |
| examples/generator_tasks.velo | native | ok | 2.2 us | 2.2 us | 2.2 us | 0 | - | - | - |
| examples/generic_struct_cross.velo | vm | ok | 4.1 us | 18.5 us | 18.5 us | 0 | 1.4 us | 1.4 us | 1.4 us |
| examples/generic_struct_cross.velo | native | ok | 4.1 us | 7.9 us | 7.9 us | 0 | 512 ns | 6.2 us | 6.2 us |
| examples/generic_struct_graph_cross.velo | vm | ok | 4.1 us | 16.4 us | 16.4 us | 0 | 1.0 us | 1.3 us | 1.3 us |
| examples/generic_struct_graph_cross.velo | native | ok | 1.0 us | 7.1 us | 7.1 us | 0 | 512 ns | 2.0 us | 2.0 us |
| examples/generics.velo | vm | ok | 4.1 us | 17.7 us | 17.7 us | 0 | - | - | - |
| examples/generics.velo | native | ok | 2.6 us | 2.6 us | 2.6 us | 0 | - | - | - |
| examples/grad_descent.velo | vm | ok | 8.2 us | 224.6 us | 224.6 us | 0 | - | - | - |
| examples/grad_descent.velo | native | ok | 150.5 us | 150.5 us | 150.5 us | 0 | - | - | - |
| examples/inline_await.velo | vm | ok | 1.0 us | 19.2 us | 19.2 us | 0 | 128 ns | 1.7 us | 1.7 us |
| examples/inline_await.velo | native | ok | 256 ns | 3.6 us | 3.6 us | 0 | 128 ns | 770 ns | 770 ns |
| examples/inventory.velo | vm | ok | 4.1 us | 84.7 us | 84.7 us | 0 | - | - | - |
| examples/inventory.velo | native | ok | 40.7 us | 40.7 us | 40.7 us | 0 | - | - | - |
| examples/lambda_in_async.velo | vm | ok | 8.2 us | 15.0 us | 15.0 us | 0 | 1.0 us | 1.4 us | 1.4 us |
| examples/lambda_in_async.velo | native | ok | 1.0 us | 4.2 us | 4.2 us | 0 | 512 ns | 1.9 us | 1.9 us |
| examples/linked_list.velo | vm | ok | 2.0 us | 13.2 us | 13.2 us | 0 | - | - | - |
| examples/linked_list.velo | native | ok | 2.2 us | 2.2 us | 2.2 us | 0 | - | - | - |
| examples/list_of_sums.velo | vm | ok | 4.1 us | 25.0 us | 25.0 us | 0 | 1.0 us | 1.3 us | 1.3 us |
| examples/list_of_sums.velo | native | ok | 1.0 us | 5.5 us | 5.5 us | 0 | 512 ns | 3.7 us | 3.7 us |
| examples/list_str_compare.velo | vm | ok | 4.1 us | 19.1 us | 19.1 us | 0 | - | - | - |
| examples/list_str_compare.velo | native | ok | 2.5 us | 2.5 us | 2.5 us | 0 | - | - | - |
| examples/lists.velo | vm | ok | 2.0 us | 18.1 us | 18.1 us | 0 | - | - | - |
| examples/lists.velo | native | ok | 2.3 us | 2.3 us | 2.3 us | 0 | - | - | - |
| examples/logging_basics.velo | vm | ok | 4.1 us | 48.5 us | 48.5 us | 0 | - | - | - |
| examples/logging_basics.velo | native | ok | 24.5 us | 24.5 us | 24.5 us | 0 | - | - | - |
| examples/macro_item.velo | vm | ok | 4.1 us | 15.5 us | 15.5 us | 0 | - | - | - |
| examples/macro_item.velo | native | ok | 3.4 us | 3.4 us | 3.4 us | 0 | - | - | - |
| examples/macro_procedural.velo | vm | ok | 4.1 us | 14.7 us | 14.7 us | 0 | - | - | - |
| examples/macro_procedural.velo | native | ok | 5.4 us | 5.4 us | 5.4 us | 0 | - | - | - |
| examples/macro_template.velo | vm | ok | 4.1 us | 19.9 us | 19.9 us | 0 | - | - | - |
| examples/macro_template.velo | native | ok | 5.1 us | 5.1 us | 5.1 us | 0 | - | - | - |
| examples/mandelbrot.velo | vm | ok | 2.0 us | 569.1 us | 569.1 us | 0 | - | - | - |
| examples/mandelbrot.velo | native | ok | 72.2 us | 72.2 us | 72.2 us | 0 | - | - | - |
| examples/match_captures.velo | vm | ok | 8.2 us | 20.9 us | 20.9 us | 0 | - | - | - |
| examples/match_captures.velo | native | ok | 2.5 us | 2.5 us | 2.5 us | 0 | - | - | - |
| examples/match_park.velo | vm | ok | 6.4 us | 6.4 us | 6.4 us | 0 | - | - | - |
| examples/match_park.velo | native | ok | 128 ns | 930 ns | 930 ns | 0 | - | - | - |
| examples/match_strings.velo | vm | ok | 4.1 us | 16.8 us | 16.8 us | 0 | - | - | - |
| examples/match_strings.velo | native | ok | 3.1 us | 3.1 us | 3.1 us | 0 | - | - | - |
| examples/math.velo | vm | ok | 4.1 us | 19.9 us | 19.9 us | 0 | - | - | - |
| examples/math.velo | native | ok | 5.3 us | 5.3 us | 5.3 us | 0 | - | - | - |
| examples/matmul.velo | vm | ok | 4.1 us | 64.2 us | 64.2 us | 0 | - | - | - |
| examples/matmul.velo | native | ok | 43.7 us | 43.7 us | 43.7 us | 0 | - | - | - |
| examples/metal_hello.velo | vm | ok | 4.1 us | 21.8 us | 21.8 us | 0 | - | - | - |
| examples/metal_hello.velo | native | ok | 3.7 us | 3.7 us | 3.7 us | 0 | - | - | - |
| examples/mixed_native.velo | vm | ok | 4.1 us | 12.4 us | 12.4 us | 0 | - | - | - |
| examples/mixed_native.velo | native | ok | 256 ns | 3.2 us | 3.2 us | 0 | - | - | - |
| examples/model_roundtrip.velo | vm | ok | 4.1 us | 110.4 us | 110.4 us | 0 | - | - | - |
| examples/model_roundtrip.velo | native | ok | 86.6 us | 86.6 us | 86.6 us | 0 | - | - | - |
| examples/multi_generic_struct_cross.velo | vm | ok | 8.2 us | 17.4 us | 17.4 us | 0 | 1.0 us | 1.3 us | 1.3 us |
| examples/multi_generic_struct_cross.velo | native | ok | 2.0 us | 6.0 us | 6.0 us | 0 | 512 ns | 1.8 us | 1.8 us |
| examples/mutable_lists.velo | vm | ok | 2.0 us | 15.7 us | 15.7 us | 0 | - | - | - |
| examples/mutable_lists.velo | native | ok | 3.9 us | 3.9 us | 3.9 us | 0 | - | - | - |
| examples/named_loop_async.velo | vm | ok | 2.0 us | 14.9 us | 14.9 us | 0 | 128 ns | 1.8 us | 1.8 us |
| examples/named_loop_async.velo | native | ok | 1.0 us | 5.7 us | 5.7 us | 0 | 128 ns | 1.3 us | 1.3 us |
| examples/named_loop_sync.velo | vm | ok | 4.1 us | 85.3 us | 85.3 us | 0 | - | - | - |
| examples/named_loop_sync.velo | native | ok | 269.5 us | 269.5 us | 269.5 us | 0 | - | - | - |
| examples/nested_generic_box.velo | vm | ok | 2.0 us | 20.8 us | 20.8 us | 0 | - | - | - |
| examples/nested_generic_box.velo | native | ok | 5.8 us | 5.8 us | 5.8 us | 0 | - | - | - |
| examples/nested_generics.velo | vm | ok | 4.1 us | 22.9 us | 22.9 us | 0 | - | - | - |
| examples/nested_generics.velo | native | ok | 5.4 us | 5.4 us | 5.4 us | 0 | - | - | - |
| examples/nqueens.velo | vm | ok | 4.1 us | 2.6 ms | 2.6 ms | 0 | - | - | - |
| examples/nqueens.velo | native | ok | 526.1 us | 526.1 us | 526.1 us | 0 | - | - | - |
| examples/one_liners.velo | vm | ok | 4.1 us | 16.9 us | 16.9 us | 0 | - | - | - |
| examples/one_liners.velo | native | ok | 2.0 us | 2.0 us | 2.0 us | 0 | - | - | - |
| examples/opencl_hello.velo | vm | ok | 4.1 us | 377.3 ms | 377.3 ms | 1 | - | - | - |
| examples/opencl_hello.velo | native | ok | 199.1 ms | 199.1 ms | 199.1 ms | 1 | - | - | - |
| examples/operators.velo | vm | ok | 2.0 us | 11.9 us | 11.9 us | 0 | - | - | - |
| examples/operators.velo | native | ok | 680 ns | 680 ns | 680 ns | 0 | - | - | - |
| examples/os_sessions.velo | vm | ok | 4.1 us | 3.8 ms | 3.8 ms | 0 | - | - | - |
| examples/os_sessions.velo | native | ok | 3.6 ms | 3.6 ms | 3.6 ms | 0 | - | - | - |
| examples/parallel_for_capture.velo | vm | ok | 128 ns | 35.4 us | 35.4 us | 0 | 16.4 us | 19.5 us | 19.5 us |
| examples/parallel_for_capture.velo | native | ok | 64 ns | 7.1 us | 7.1 us | 0 | 4.1 us | 4.1 us | 4.1 us |
| examples/parallel_for_min.velo | vm | ok | 128 ns | 28.8 us | 28.8 us | 0 | 22.6 us | 22.6 us | 22.6 us |
| examples/parallel_for_min.velo | native | ok | 32 ns | 7.0 us | 7.0 us | 0 | 4.5 us | 4.5 us | 4.5 us |
| examples/parallel_for_nd.velo | vm | ok | 4.1 us | 24.3 us | 24.3 us | 0 | 8.2 us | 16.2 us | 16.2 us |
| examples/parallel_for_nd.velo | native | ok | 2.0 us | 6.8 us | 6.8 us | 0 | 4.1 us | 8.1 us | 8.1 us |
| examples/paths.velo | vm | ok | 4.1 us | 138.5 us | 138.5 us | 0 | - | - | - |
| examples/paths.velo | native | ok | 58.7 us | 58.7 us | 58.7 us | 0 | - | - | - |
| examples/pattern_matching.velo | vm | ok | 8.2 us | 19.7 us | 19.7 us | 0 | - | - | - |
| examples/pattern_matching.velo | native | ok | 2.5 us | 2.5 us | 2.5 us | 0 | - | - | - |
| examples/poll_loop.velo | vm | ok | 256 ns | 8.2 us | 8.2 us | 0 | - | - | - |
| examples/poll_loop.velo | native | ok | 64 ns | 1.2 us | 1.2 us | 0 | - | - | - |
| examples/print.velo | vm | ok | 4.1 us | 42.4 us | 42.4 us | 0 | - | - | - |
| examples/print.velo | native | ok | 17.4 us | 17.4 us | 17.4 us | 0 | - | - | - |
| examples/priority.velo | vm | ok | 1.0 us | 23.7 us | 23.7 us | 0 | 1.0 us | 32.5 us | 32.5 us |
| examples/priority.velo | native | ok | 512 ns | 4.8 us | 4.8 us | 0 | 512 ns | 15.6 us | 15.6 us |
| examples/protocol_await_result.velo | vm | ok | 8.2 us | 16.4 us | 16.4 us | 0 | 1.3 us | 1.3 us | 1.3 us |
| examples/protocol_await_result.velo | native | ok | 4.1 us | 7.7 us | 7.7 us | 0 | 512 ns | 2.9 us | 2.9 us |
| examples/protocol_in_async.velo | vm | ok | 8.2 us | 17.5 us | 17.5 us | 0 | 1.3 us | 1.3 us | 1.3 us |
| examples/protocol_in_async.velo | native | ok | 1.0 us | 6.1 us | 6.1 us | 0 | 1.0 us | 3.7 us | 3.7 us |
| examples/protocol_list.velo | vm | ok | 4.1 us | 20.5 us | 20.5 us | 0 | - | - | - |
| examples/protocol_list.velo | native | ok | 3.0 us | 3.0 us | 3.0 us | 0 | - | - | - |
| examples/protocol_select.velo | vm | ok | 8.2 us | 16.1 us | 16.1 us | 0 | 1.9 us | 1.9 us | 1.9 us |
| examples/protocol_select.velo | native | ok | 2.0 us | 4.0 us | 4.0 us | 0 | 1.0 us | 1.4 us | 1.4 us |
| examples/protocol_spawn_arg.velo | vm | ok | 4.1 us | 22.9 us | 22.9 us | 0 | 1.7 us | 1.7 us | 1.7 us |
| examples/protocol_spawn_arg.velo | native | ok | 1.0 us | 7.2 us | 7.2 us | 0 | 512 ns | 1.6 us | 1.6 us |
| examples/query_as_demo.velo | vm | ok | 8.2 us | 7.2 ms | 7.2 ms | 0 | - | - | - |
| examples/query_as_demo.velo | native | ok | 232.4 us | 232.4 us | 232.4 us | 0 | - | - | - |
| examples/random.velo | vm | ok | 4.1 us | 19.3 us | 19.3 us | 0 | - | - | - |
| examples/random.velo | native | ok | 3.6 us | 3.6 us | 3.6 us | 0 | - | - | - |
| examples/range.velo | vm | ok | 4.1 us | 15.2 us | 15.2 us | 0 | - | - | - |
| examples/range.velo | native | ok | 700 ns | 700 ns | 700 ns | 0 | - | - | - |
| examples/refine_narrow.velo | vm | ok | 4.1 us | 20.8 us | 20.8 us | 0 | - | - | - |
| examples/refine_narrow.velo | native | ok | 2.9 us | 2.9 us | 2.9 us | 0 | - | - | - |
| examples/refine_of.velo | vm | ok | 16.4 us | 24.4 us | 24.4 us | 0 | - | - | - |
| examples/refine_of.velo | native | ok | 2.2 us | 2.2 us | 2.2 us | 0 | - | - | - |
| examples/reflection.velo | vm | ok | 2.0 us | 9.9 us | 9.9 us | 0 | - | - | - |
| examples/reflection.velo | native | ok | 1.9 us | 1.9 us | 1.9 us | 0 | - | - | - |
| examples/regex.velo | vm | ok | 4.1 us | 44.9 us | 44.9 us | 0 | - | - | - |
| examples/regex.velo | native | ok | 18.7 us | 18.7 us | 18.7 us | 0 | - | - | - |
| examples/secrets.velo | vm | ok | 4.1 us | 93.8 us | 93.8 us | 0 | - | - | - |
| examples/secrets.velo | native | ok | 25.6 us | 25.6 us | 25.6 us | 0 | - | - | - |
| examples/select.velo | vm | ok | 2.0 us | 22.4 us | 22.4 us | 0 | 512 ns | 3.7 us | 3.7 us |
| examples/select.velo | native | ok | 256 ns | 5.5 us | 5.5 us | 0 | 512 ns | 1.4 us | 1.4 us |
| examples/select_multi_byref.velo | vm | ok | 4.1 us | 15.6 us | 15.6 us | 0 | 1.0 us | 2.7 us | 2.7 us |
| examples/select_multi_byref.velo | native | ok | 4.1 us | 6.0 us | 6.0 us | 0 | 512 ns | 1.7 us | 1.7 us |
| examples/select_multi_byref_loop.velo | vm | ok | 2.0 us | 18.0 us | 18.0 us | 0 | 256 ns | 2.9 us | 2.9 us |
| examples/select_multi_byref_loop.velo | native | ok | 1.0 us | 4.0 us | 4.0 us | 0 | 256 ns | 2.7 us | 2.7 us |
| examples/select_typed_cases.velo | vm | ok | 2.0 us | 17.0 us | 17.0 us | 0 | 512 ns | 2.8 us | 2.8 us |
| examples/select_typed_cases.velo | native | ok | 2.0 us | 6.6 us | 6.6 us | 0 | 1.0 us | 3.1 us | 3.1 us |
| examples/served_counter.velo | vm | ok | 256 ns | 512 ns | 15.2 us | 0 | 1.0 us | 1.0 us | 7.9 us |
| examples/served_counter.velo | native | ok | 256 ns | 512 ns | 4.2 us | 0 | 1.0 us | 1.0 us | 4.3 us |
| examples/sets.velo | vm | ok | 4.1 us | 17.2 us | 17.2 us | 0 | - | - | - |
| examples/sets.velo | native | ok | 3.1 us | 3.1 us | 3.1 us | 0 | - | - | - |
| examples/shapes.velo | vm | ok | 4.1 us | 16.6 us | 16.6 us | 0 | - | - | - |
| examples/shapes.velo | native | ok | 2.6 us | 2.6 us | 2.6 us | 0 | - | - | - |
| examples/shared_counter.velo | vm | ok | 65.5 us | 113.2 us | 113.2 us | 0 | 262.1 us | 321.9 us | 321.9 us |
| examples/shared_counter.velo | native | ok | 32.8 us | 89.1 us | 89.1 us | 0 | 254.0 us | 254.0 us | 254.0 us |
| examples/sizeof.velo | vm | ok | 4.1 us | 13.6 us | 13.6 us | 0 | - | - | - |
| examples/sizeof.velo | native | ok | 1.2 us | 1.2 us | 1.2 us | 0 | - | - | - |
| examples/sort.velo | vm | ok | 4.1 us | 36.4 us | 36.4 us | 0 | - | - | - |
| examples/sort.velo | native | ok | 5.5 us | 5.5 us | 5.5 us | 0 | - | - | - |
| examples/sql_parse_demo.velo | vm | ok | 4.1 us | 294.9 us | 294.9 us | 0 | - | - | - |
| examples/sql_parse_demo.velo | native | ok | 88.4 us | 88.4 us | 88.4 us | 0 | - | - | - |
| examples/sqlite3.velo | vm | ok | 4.1 us | 385.7 us | 385.7 us | 0 | - | - | - |
| examples/sqlite3.velo | native | ok | 214.7 us | 214.7 us | 214.7 us | 0 | - | - | - |
| examples/str_comprehensions.velo | vm | ok | 4.1 us | 21.1 us | 21.1 us | 0 | - | - | - |
| examples/str_comprehensions.velo | native | ok | 6.7 us | 6.7 us | 6.7 us | 0 | - | - | - |
| examples/str_enum.velo | vm | ok | 8.2 us | 21.8 us | 21.8 us | 0 | - | - | - |
| examples/str_enum.velo | native | ok | 6.5 us | 6.5 us | 6.5 us | 0 | - | - | - |
| examples/string_methods.velo | vm | ok | 4.1 us | 17.5 us | 17.5 us | 0 | - | - | - |
| examples/string_methods.velo | native | ok | 2.9 us | 2.9 us | 2.9 us | 0 | - | - | - |
| examples/strings.velo | vm | ok | 2.0 us | 16.1 us | 16.1 us | 0 | - | - | - |
| examples/strings.velo | native | ok | 3.3 us | 3.3 us | 3.3 us | 0 | - | - | - |
| examples/struct_invariant.velo | vm | ok | 16.4 us | 27.8 us | 27.8 us | 0 | - | - | - |
| examples/struct_invariant.velo | native | ok | 4.3 us | 4.3 us | 4.3 us | 0 | - | - | - |
| examples/structs.velo | vm | ok | 4.1 us | 26.1 us | 26.1 us | 0 | - | - | - |
| examples/structs.velo | native | ok | 5.7 us | 5.7 us | 5.7 us | 0 | - | - | - |
| examples/subprocess.velo | vm | ok | 4.1 us | 61.2 us | 61.2 us | 0 | 2.0 us | 12.7 us | 12.7 us |
| examples/subprocess.velo | native | ok | 4.1 us | 19.2 us | 19.2 us | 0 | 1.0 us | 4.8 us | 4.8 us |
| examples/sum_await_result.velo | vm | ok | 8.2 us | 16.0 us | 16.0 us | 0 | 1.2 us | 1.2 us | 1.2 us |
| examples/sum_await_result.velo | native | ok | 4.1 us | 7.8 us | 7.8 us | 0 | 512 ns | 3.7 us | 3.7 us |
| examples/sum_in_async.velo | vm | ok | 8.2 us | 20.1 us | 20.1 us | 0 | 1.0 us | 2.1 us | 2.1 us |
| examples/sum_in_async.velo | native | ok | 512 ns | 3.5 us | 3.5 us | 0 | 512 ns | 4.3 us | 4.3 us |
| examples/sum_select.velo | vm | ok | 8.2 us | 14.6 us | 14.6 us | 0 | 2.0 us | 2.4 us | 2.4 us |
| examples/sum_select.velo | native | ok | 2.0 us | 3.3 us | 3.3 us | 0 | 1.0 us | 1.8 us | 1.8 us |
| examples/sum_spawn_arg.velo | vm | ok | 4.1 us | 21.8 us | 21.8 us | 0 | 2.0 us | 11.4 us | 11.4 us |
| examples/sum_spawn_arg.velo | native | ok | 1.0 us | 7.1 us | 7.1 us | 0 | 2.0 us | 2.6 us | 2.6 us |
| examples/sys.velo | vm | ok | 4.1 us | 19.7 us | 19.7 us | 0 | - | - | - |
| examples/sys.velo | native | ok | 2.3 us | 2.3 us | 2.3 us | 0 | - | - | - |
| examples/task_result.velo | vm | ok | 8.2 us | 13.6 us | 13.6 us | 0 | 1.5 us | 1.5 us | 1.5 us |
| examples/task_result.velo | native | ok | 2.0 us | 2.9 us | 2.9 us | 0 | 512 ns | 1.3 us | 1.3 us |
| examples/tensor_kernels.velo | vm | ok | 4.1 us | 77.3 us | 77.3 us | 0 | - | - | - |
| examples/tensor_kernels.velo | native | ok | 50.5 us | 50.5 us | 50.5 us | 0 | - | - | - |
| examples/tensor_views.velo | vm | ok | 4.1 us | 30.0 us | 30.0 us | 0 | - | - | - |
| examples/tensor_views.velo | native | ok | 8.3 us | 8.3 us | 8.3 us | 0 | - | - | - |
| examples/term_progress.velo | vm | ok | 4.1 us | 37.1 us | 37.1 us | 0 | - | - | - |
| examples/term_progress.velo | native | ok | 2.0 us | 13.6 us | 13.6 us | 0 | - | - | - |
| examples/text_report.velo | vm | ok | 4.1 us | 66.4 us | 66.4 us | 0 | - | - | - |
| examples/text_report.velo | native | ok | 26.1 us | 26.1 us | 26.1 us | 0 | - | - | - |
| examples/text_scan.velo | vm | ok | 4.1 us | 15.6 us | 15.6 us | 0 | - | - | - |
| examples/text_scan.velo | native | ok | 3.8 us | 3.8 us | 3.8 us | 0 | - | - | - |
| examples/traffic_light.velo | vm | ok | 8.2 us | 8.4 us | 8.4 us | 0 | - | - | - |
| examples/traffic_light.velo | native | ok | 256 ns | 1.1 us | 1.1 us | 0 | - | - | - |
| examples/tuples.velo | vm | ok | 4.1 us | 17.3 us | 17.3 us | 0 | - | - | - |
| examples/tuples.velo | native | ok | 2.0 us | 2.0 us | 2.0 us | 0 | - | - | - |
| examples/types.velo | vm | ok | 2.0 us | 12.4 us | 12.4 us | 0 | - | - | - |
| examples/types.velo | native | ok | 2.3 us | 2.3 us | 2.3 us | 0 | - | - | - |
| examples/valuetask_in_async.velo | vm | ok | 8.2 us | 11.1 us | 11.1 us | 0 | 1.0 us | 1.7 us | 1.7 us |
| examples/valuetask_in_async.velo | native | ok | 512 ns | 2.9 us | 2.9 us | 0 | 512 ns | 1.4 us | 1.4 us |
| examples/varargs.velo | vm | ok | 2.0 us | 25.8 us | 25.8 us | 0 | - | - | - |
| examples/varargs.velo | native | ok | 5.9 us | 5.9 us | 5.9 us | 0 | - | - | - |
| examples/write_file.velo | vm | ok | 4.1 us | 64.2 us | 64.2 us | 0 | - | - | - |
| examples/write_file.velo | native | ok | 54.7 us | 54.7 us | 54.7 us | 0 | - | - | - |
| tests/rss/call_scope_loop.velo | vm | ok | 2.0 us | 393.0 ms | 393.0 ms | 1 | - | - | - |
| tests/rss/call_scope_loop.velo | native | ok | 304.1 ms | 304.1 ms | 304.1 ms | 1 | - | - | - |
| tests/rss/carried_field.velo | vm | ok | 2.0 us | 160.0 ms | 160.0 ms | 1 | - | - | - |
| tests/rss/carried_field.velo | native | ok | 93.3 ms | 93.3 ms | 93.3 ms | 1 | - | - | - |
| tests/rss/carry_64k.velo | vm | ok | 2.0 us | 330.9 ms | 330.9 ms | 1 | - | - | - |
| tests/rss/carry_64k.velo | native | ok | 165.8 ms | 165.8 ms | 165.8 ms | 1 | - | - | - |
| tests/rss/carry_inner_kept.velo | vm | ok | 4.1 us | 3.8 ms | 3.8 ms | 0 | - | - | - |
| tests/rss/carry_inner_kept.velo | native | ok | 870.4 us | 870.4 us | 870.4 us | 0 | - | - | - |
| tests/rss/coop_for_fstring_loop.velo | vm | ok | 131.1 us | 131.1 us | 182.1 us | 0 | - | - | - |
| tests/rss/coop_for_fstring_loop.velo | native | ok | 131.1 us | 131.1 us | 392.7 us | 0 | - | - | - |
| tests/rss/cycle_widen_trees.velo | vm | ok | 4.1 us | 366.0 ms | 366.0 ms | 1 | - | - | - |
| tests/rss/cycle_widen_trees.velo | native | ok | 68.5 ms | 68.5 ms | 68.5 ms | 1 | - | - | - |
| tests/rss/deepcopy_loop.velo | vm | ok | 16.4 us | 524.3 us | 473.6 ms | 1 | 128 ns | 256 ns | 56.0 us |
| tests/rss/deepcopy_loop.velo | native | ok | 32.8 us | 65.5 us | 65.6 ms | 1 | 128 ns | 128 ns | 42.5 us |
| tests/rss/dict_cell_loop.velo | vm | ok | 4.1 us | 449.0 ms | 449.0 ms | 1 | - | - | - |
| tests/rss/dict_cell_loop.velo | native | ok | 230.4 ms | 230.4 ms | 230.4 ms | 1 | - | - | - |
| tests/rss/dict_counting_loop.velo | vm | ok | 4.1 us | 338.0 ms | 338.0 ms | 1 | - | - | - |
| tests/rss/dict_counting_loop.velo | native | ok | 287.7 ms | 287.7 ms | 287.7 ms | 1 | - | - | - |
| tests/rss/dunder_unrelated_loop.velo | vm | ok | 2.0 us | 233.0 ms | 233.0 ms | 1 | - | - | - |
| tests/rss/dunder_unrelated_loop.velo | native | ok | 161.4 ms | 161.4 ms | 161.4 ms | 1 | - | - | - |
| tests/rss/exit_edge_loop.velo | vm | ok | 4.1 us | 301.7 ms | 301.7 ms | 1 | - | - | - |
| tests/rss/exit_edge_loop.velo | native | ok | 226.3 ms | 226.3 ms | 226.3 ms | 1 | - | - | - |
| tests/rss/extern_borrow_loop.velo | vm | ok | 2.0 us | 463.8 ms | 463.8 ms | 1 | - | - | - |
| tests/rss/extern_borrow_loop.velo | native | ok | 330.2 ms | 330.2 ms | 330.2 ms | 1 | - | - | - |
| tests/rss/fan_out.velo | vm | ok | 256 ns | 1.0 us | 89.9 ms | 1 | 4.2 ms | 89.9 ms | 89.9 ms |
| tests/rss/fan_out.velo | native | ok | 64 ns | 64 ns | 1.4 ms | 0 | 1.0 ms | 1.4 ms | 1.4 ms |
| tests/rss/field_append.velo | vm | ok | 4.1 us | 116.8 ms | 116.8 ms | 1 | - | - | - |
| tests/rss/field_append.velo | native | ok | 53.7 ms | 53.7 ms | 53.7 ms | 1 | - | - | - |
| tests/rss/frame_depth.velo | vm | ok | 4.1 us | 645.8 ms | 645.8 ms | 1 | - | - | - |
| tests/rss/frame_depth.velo | native | ok | 2.4 ms | 2.4 ms | 2.4 ms | 0 | - | - | - |
| tests/rss/gen_body_loop.velo | vm | ok | 2.0 us | 116.6 ms | 116.6 ms | 1 | - | - | - |
| tests/rss/gen_body_loop.velo | native | ok | 87.6 ms | 87.6 ms | 87.6 ms | 1 | - | - | - |
| tests/rss/gen_carry_loop.velo | vm | ok | 2.0 us | 92.6 ms | 92.6 ms | 1 | - | - | - |
| tests/rss/gen_carry_loop.velo | native | ok | 89.0 ms | 89.0 ms | 89.0 ms | 1 | - | - | - |
| tests/rss/gen_fallible_pull.velo | vm | ok | 4.1 us | 120.8 ms | 120.8 ms | 1 | - | - | - |
| tests/rss/gen_fallible_pull.velo | native | ok | 79.4 ms | 79.4 ms | 79.4 ms | 1 | - | - | - |
| tests/rss/gen_instance_break.velo | vm | ok | 2.0 us | 50.0 ms | 50.0 ms | 0 | - | - | - |
| tests/rss/gen_instance_break.velo | native | ok | 31.7 ms | 31.7 ms | 31.7 ms | 0 | - | - | - |
| tests/rss/gen_instance_carry.velo | vm | ok | 4.1 us | 208.4 ms | 208.4 ms | 1 | - | - | - |
| tests/rss/gen_instance_carry.velo | native | ok | 159.8 ms | 159.8 ms | 159.8 ms | 1 | - | - | - |
| tests/rss/gen_instance_only.velo | vm | ok | 2.0 us | 40.8 ms | 40.8 ms | 0 | - | - | - |
| tests/rss/gen_instance_only.velo | native | ok | 25.4 ms | 25.4 ms | 25.4 ms | 0 | - | - | - |
| tests/rss/gen_instance_propagate.velo | vm | ok | 4.1 us | 43.2 ms | 43.2 ms | 0 | - | - | - |
| tests/rss/gen_instance_propagate.velo | native | ok | 21.5 ms | 21.5 ms | 21.5 ms | 0 | - | - | - |
| tests/rss/gen_instance_return.velo | vm | ok | 2.0 us | 35.1 ms | 35.1 ms | 0 | - | - | - |
| tests/rss/gen_instance_return.velo | native | ok | 20.8 ms | 20.8 ms | 20.8 ms | 0 | - | - | - |
| tests/rss/gen_instances.velo | vm | ok | 4.1 us | 38.7 ms | 38.7 ms | 0 | - | - | - |
| tests/rss/gen_instances.velo | native | ok | 23.1 ms | 23.1 ms | 23.1 ms | 0 | - | - | - |
| tests/rss/header_range_break_loop.velo | vm | ok | 4.1 us | 138.0 ms | 138.0 ms | 1 | - | - | - |
| tests/rss/header_range_break_loop.velo | native | ok | 73.1 ms | 73.1 ms | 73.1 ms | 1 | - | - | - |
| tests/rss/header_range_fail_loop.velo | vm | ok | 4.1 us | 160.1 ms | 160.1 ms | 1 | - | - | - |
| tests/rss/header_range_fail_loop.velo | native | ok | 44.0 ms | 44.0 ms | 44.0 ms | 0 | - | - | - |
| tests/rss/header_range_loop.velo | vm | ok | 2.0 us | 167.1 ms | 167.1 ms | 1 | - | - | - |
| tests/rss/header_range_loop.velo | native | ok | 103.9 ms | 103.9 ms | 103.9 ms | 1 | - | - | - |
| tests/rss/header_range_return_loop.velo | vm | ok | 2.0 us | 85.5 ms | 85.5 ms | 1 | - | - | - |
| tests/rss/header_range_return_loop.velo | native | ok | 30.3 ms | 30.3 ms | 30.3 ms | 0 | - | - | - |
| tests/rss/interleaved_appends.velo | vm | ok | 4.1 us | 30.6 ms | 30.6 ms | 0 | - | - | - |
| tests/rss/interleaved_appends.velo | native | ok | 19.8 ms | 19.8 ms | 19.8 ms | 0 | - | - | - |
| tests/rss/keyed_loop.velo | vm | ok | 4.1 us | 1010.8 ms | 1010.8 ms | 1 | - | - | - |
| tests/rss/keyed_loop.velo | native | ok | 717.5 ms | 717.5 ms | 717.5 ms | 1 | - | - | - |
| tests/rss/list_cell_append_1m.velo | vm | ok | 4.1 us | 108.1 ms | 108.1 ms | 1 | - | - | - |
| tests/rss/list_cell_append_1m.velo | native | ok | 16.2 ms | 16.2 ms | 16.2 ms | 0 | - | - | - |
| tests/rss/list_cell_replace_loop.velo | vm | ok | 8.2 us | 58.2 ms | 58.2 ms | 1 | - | - | - |
| tests/rss/list_cell_replace_loop.velo | native | ok | 14.3 ms | 14.3 ms | 14.3 ms | 0 | - | - | - |
| tests/rss/list_grow_turns.velo | vm | ok | 4.1 us | 142.9 ms | 142.9 ms | 1 | - | - | - |
| tests/rss/list_grow_turns.velo | native | ok | 7.6 ms | 7.6 ms | 7.6 ms | 0 | - | - | - |
| tests/rss/list_slice_loop.velo | vm | ok | 2.0 us | 70.2 ms | 70.2 ms | 1 | - | - | - |
| tests/rss/list_slice_loop.velo | native | ok | 66.4 ms | 66.4 ms | 66.4 ms | 1 | - | - | - |
| tests/rss/list_slots_1m.velo | vm | ok | 4.1 us | 550.3 ms | 550.3 ms | 1 | - | - | - |
| tests/rss/list_slots_1m.velo | native | ok | 34.4 ms | 34.4 ms | 34.4 ms | 0 | - | - | - |
| tests/rss/ll_accumulator.velo | vm | ok | 2.0 us | 94.9 ms | 94.9 ms | 1 | - | - | - |
| tests/rss/ll_accumulator.velo | native | ok | 90.3 ms | 90.3 ms | 90.3 ms | 1 | - | - | - |
| tests/rss/ll_accumulator_param.velo | vm | ok | 2.0 us | 12.3 ms | 12.3 ms | 0 | - | - | - |
| tests/rss/ll_accumulator_param.velo | native | ok | 5.1 ms | 5.1 ms | 5.1 ms | 0 | - | - | - |
| tests/rss/ll_call_fall_off.velo | vm | ok | 4.1 us | 642.0 ms | 642.0 ms | 1 | - | - | - |
| tests/rss/ll_call_fall_off.velo | native | ok | 599.2 ms | 599.2 ms | 599.2 ms | 1 | - | - | - |
| tests/rss/ll_call_list.velo | vm | ok | 2.0 us | 133.7 ms | 133.7 ms | 1 | - | - | - |
| tests/rss/ll_call_list.velo | native | ok | 133.5 ms | 133.5 ms | 133.5 ms | 1 | - | - | - |
| tests/rss/ll_call_scope.velo | vm | ok | 4.1 us | 648.8 ms | 648.8 ms | 1 | - | - | - |
| tests/rss/ll_call_scope.velo | native | ok | 599.9 ms | 599.9 ms | 599.9 ms | 1 | - | - | - |
| tests/rss/ll_callee_build.velo | vm | ok | 4.1 us | 157.7 ms | 157.7 ms | 1 | - | - | - |
| tests/rss/ll_callee_build.velo | native | ok | 141.9 ms | 141.9 ms | 141.9 ms | 1 | - | - | - |
| tests/rss/ll_callee_chain.velo | vm | ok | 4.1 us | 403.9 ms | 403.9 ms | 1 | - | - | - |
| tests/rss/ll_callee_chain.velo | native | ok | 313.8 ms | 313.8 ms | 313.8 ms | 1 | - | - | - |
| tests/rss/ll_callee_param.velo | vm | ok | 4.1 us | 247.8 ms | 247.8 ms | 1 | - | - | - |
| tests/rss/ll_callee_param.velo | native | ok | 228.4 ms | 228.4 ms | 228.4 ms | 1 | - | - | - |
| tests/rss/ll_dict_str_keys.velo | vm | ok | 4.1 us | 119.1 ms | 119.1 ms | 1 | - | - | - |
| tests/rss/ll_dict_str_keys.velo | native | ok | 100.4 ms | 100.4 ms | 100.4 ms | 1 | - | - | - |
| tests/rss/ll_frame_twin_reuse.velo | vm | ok | 4.1 us | 241.5 ms | 241.5 ms | 1 | - | - | - |
| tests/rss/ll_frame_twin_reuse.velo | native | ok | 82.0 ms | 82.0 ms | 82.0 ms | 1 | - | - | - |
| tests/rss/ll_index_ring.velo | vm | ok | 4.1 us | 79.1 ms | 79.1 ms | 1 | - | - | - |
| tests/rss/ll_index_ring.velo | native | ok | 72.5 ms | 72.5 ms | 72.5 ms | 1 | - | - | - |
| tests/rss/ll_lexer_tokens.velo | vm | ok | 4.1 us | 221.7 ms | 221.7 ms | 1 | - | - | - |
| tests/rss/ll_lexer_tokens.velo | native | ok | 194.3 ms | 194.3 ms | 194.3 ms | 1 | - | - | - |
| tests/rss/ll_list_append.velo | vm | ok | 4.1 us | 158.9 ms | 158.9 ms | 1 | - | - | - |
| tests/rss/ll_list_append.velo | native | ok | 137.1 ms | 137.1 ms | 137.1 ms | 1 | - | - | - |
| tests/rss/ll_param_list.velo | vm | ok | 4.1 us | 137.9 ms | 137.9 ms | 1 | - | - | - |
| tests/rss/ll_param_list.velo | native | ok | 132.7 ms | 132.7 ms | 132.7 ms | 1 | - | - | - |
| tests/rss/ll_scan_call.velo | vm | ok | 4.1 us | 156.5 ms | 156.5 ms | 1 | - | - | - |
| tests/rss/ll_scan_call.velo | native | ok | 132.5 ms | 132.5 ms | 132.5 ms | 1 | - | - | - |
| tests/rss/ll_set_add.velo | vm | ok | 2.0 us | 135.4 ms | 135.4 ms | 1 | - | - | - |
| tests/rss/ll_set_add.velo | native | ok | 91.3 ms | 91.3 ms | 91.3 ms | 1 | - | - | - |
| tests/rss/ll_stack_pop.velo | vm | ok | 4.1 us | 241.8 ms | 241.8 ms | 1 | - | - | - |
| tests/rss/ll_stack_pop.velo | native | ok | 142.9 ms | 142.9 ms | 142.9 ms | 1 | - | - | - |
| tests/rss/ll_struct_append.velo | vm | ok | 2.0 us | 156.4 ms | 156.4 ms | 1 | - | - | - |
| tests/rss/ll_struct_append.velo | native | ok | 132.6 ms | 132.6 ms | 132.6 ms | 1 | - | - | - |
| tests/rss/ll_struct_index_ring.velo | vm | ok | 4.1 us | 79.7 ms | 79.7 ms | 1 | - | - | - |
| tests/rss/ll_struct_index_ring.velo | native | ok | 72.9 ms | 72.9 ms | 72.9 ms | 1 | - | - | - |
| tests/rss/ll_struct_nested.velo | vm | ok | 4.1 us | 161.0 ms | 161.0 ms | 1 | - | - | - |
| tests/rss/ll_struct_nested.velo | native | ok | 136.7 ms | 136.7 ms | 136.7 ms | 1 | - | - | - |
| tests/rss/ll_struct_restore.velo | vm | ok | 2.0 us | 147.2 ms | 147.2 ms | 1 | - | - | - |
| tests/rss/ll_struct_restore.velo | native | ok | 113.3 ms | 113.3 ms | 113.3 ms | 1 | - | - | - |
| tests/rss/ll_sum_restore.velo | vm | ok | 8.2 us | 175.6 ms | 175.6 ms | 1 | - | - | - |
| tests/rss/ll_sum_restore.velo | native | ok | 151.5 ms | 151.5 ms | 151.5 ms | 1 | - | - | - |
| tests/rss/nested_index_callee.velo | vm | ok | 4.1 us | 24.4 us | 24.4 us | 0 | - | - | - |
| tests/rss/nested_index_callee.velo | native | ok | 8.7 us | 8.7 us | 8.7 us | 0 | - | - | - |
| tests/rss/nested_inner_rewind.velo | vm | ok | 4.1 us | 163.0 ms | 163.0 ms | 1 | - | - | - |
| tests/rss/nested_inner_rewind.velo | native | ok | 152.3 ms | 152.3 ms | 152.3 ms | 1 | - | - | - |
| tests/rss/nested_str_calls.velo | vm | ok | 4.1 us | 25.4 us | 25.4 us | 0 | - | - | - |
| tests/rss/nested_str_calls.velo | native | ok | 6.9 us | 6.9 us | 6.9 us | 0 | - | - | - |
| tests/rss/recv_loop.velo | vm | ok | 32.8 us | 39.5 ms | 39.5 ms | 0 | 4.1 us | 9.3 ms | 9.3 ms |
| tests/rss/recv_loop.velo | native | ok | 4.2 ms | 28.1 ms | 28.1 ms | 0 | 2.0 us | 3.9 ms | 3.9 ms |
| tests/rss/select_loop.velo | vm | ok | 256 ns | 1.0 us | 166.9 us | 0 | 128 ns | 128 ns | 54.2 us |
| tests/rss/select_loop.velo | native | ok | 128 ns | 256 ns | 22.9 us | 0 | 128 ns | 128 ns | 40.8 us |
| tests/rss/self_call_loop.velo | vm | ok | 4.1 us | 311.9 ms | 311.9 ms | 1 | - | - | - |
| tests/rss/self_call_loop.velo | native | ok | 259.6 ms | 259.6 ms | 259.6 ms | 1 | - | - | - |
| tests/rss/served_churn.velo | vm | ok | 256 ns | 256 ns | 150.0 us | 0 | - | - | - |
| tests/rss/served_churn.velo | native | ok | 256 ns | 256 ns | 65.6 us | 0 | - | - | - |
| tests/rss/served_grow_1m.velo | vm | ok | 256 ns | 512 ns | 14.9 ms | 0 | - | - | - |
| tests/rss/served_grow_1m.velo | native | ok | 128 ns | 512 ns | 14.1 ms | 0 | 128 ns | 128 ns | 152.7 us |
| tests/rss/served_overwrite_10m.velo | vm | ok | 256 ns | 256 ns | 1.5 ms | 0 | - | - | - |
| tests/rss/served_overwrite_10m.velo | native | ok | 128 ns | 256 ns | 654.3 us | 0 | - | - | - |
| tests/rss/shared_dict_str_keys.velo | vm | ok | 32.8 us | 262.1 us | 413.6 us | 0 | - | - | - |
| tests/rss/shared_dict_str_keys.velo | native | ok | 32.8 us | 262.1 us | 568.2 us | 0 | - | - | - |
| tests/rss/spawn_await_loop.velo | vm | ok | 256 ns | 1.0 us | 196.3 us | 0 | 128 ns | 128 ns | 195.9 us |
| tests/rss/spawn_await_loop.velo | native | ok | 128 ns | 256 ns | 22.1 us | 0 | 128 ns | 128 ns | 36.4 us |
| tests/rss/spawn_await_str_loop.velo | vm | ok | 512 ns | 2.0 us | 41.2 us | 0 | 128 ns | 128 ns | 41.1 us |
| tests/rss/spawn_await_str_loop.velo | native | ok | 256 ns | 1.0 us | 45.5 us | 0 | 128 ns | 128 ns | 33.0 us |
| tests/rss/spawn_copy_mut_call.velo | vm | ok | 16.4 us | 524.3 us | 1.6 ms | 0 | 128 ns | 128 ns | 27.7 us |
| tests/rss/spawn_copy_mut_call.velo | native | ok | 16.4 us | 65.5 us | 132.0 us | 0 | 128 ns | 256 ns | 30.2 us |
| tests/rss/stdout_redirect_fds.velo | vm | ok | 4.1 us | 3.9 ms | 3.9 ms | 0 | - | - | - |
| tests/rss/stdout_redirect_fds.velo | native | ok | 3.0 ms | 3.0 ms | 3.0 ms | 0 | - | - | - |
| tests/rss/stdout_slot_loop.velo | vm | ok | 2.0 us | 187.3 ms | 187.3 ms | 1 | - | - | - |
| tests/rss/stdout_slot_loop.velo | native | ok | 162.9 ms | 162.9 ms | 162.9 ms | 1 | - | - | - |
| tests/rss/str_append_loop.velo | vm | ok | 2.0 us | 18.3 ms | 18.3 ms | 0 | - | - | - |
| tests/rss/str_append_loop.velo | native | ok | 7.5 ms | 7.5 ms | 7.5 ms | 0 | - | - | - |
| tests/rss/str_loop.velo | vm | ok | 4.1 us | 262.5 ms | 262.5 ms | 1 | - | - | - |
| tests/rss/str_loop.velo | native | ok | 221.2 ms | 221.2 ms | 221.2 ms | 1 | - | - | - |
| tests/rss/struct_cells_1m.velo | vm | ok | 4.1 us | 180.2 ms | 180.2 ms | 1 | - | - | - |
| tests/rss/struct_cells_1m.velo | native | ok | 35.0 ms | 35.0 ms | 35.0 ms | 0 | - | - | - |
| tests/rss/struct_chan_inflight_1m.velo | vm | ok | 32.8 us | 191.1 ms | 191.1 ms | 2 | 4.1 us | 191.1 ms | 191.1 ms |
| tests/rss/struct_chan_inflight_1m.velo | native | ok | 134.2 ms | 169.0 ms | 169.0 ms | 2 | 2.0 us | 169.0 ms | 169.0 ms |
| tests/rss/struct_slots_1m.velo | vm | ok | 4.1 us | 115.2 ms | 115.2 ms | 1 | - | - | - |
| tests/rss/struct_slots_1m.velo | native | ok | 15.5 ms | 15.5 ms | 15.5 ms | 0 | - | - | - |
| tests/rss/tuple_pairs.velo | vm | ok | 2.0 us | 31.1 ms | 31.1 ms | 0 | - | - | - |
| tests/rss/tuple_pairs.velo | native | ok | 4.3 ms | 4.3 ms | 4.3 ms | 0 | - | - | - |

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
- `tests/rss/http_keepalive.velo`: network
- `tests/rss/macro_arg_stdin_loop.velo`: stdin
- `tests/rss/read_chunk_stdin.velo`: stdin
- `tests/rss/stdin_read_twice.velo`: stdin
- `tests/rss/stdin_redirect.velo`: stdin
- `tests/rss/tls_write_loop.velo`: network

#### Delta vs 0.1.3

Baseline: `latency-20261115T153144Z.tsv`. Cells are baseline -> current in ns (overruns: a count). A report, not a gate.

| Key | slice_p99_ns | slice_max_ns | overruns | wait_p99_ns |
|---|---|---|---|---|
| examples/ack.velo / vm | 68440 -> 70211 (+2.6%) | 68440 -> 70211 (+2.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/ack.velo / native | 5450 -> 6700 (+22.9%) | 5450 -> 6700 (+22.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/align.velo / vm | 19490 -> 23330 (+19.7%) | 19490 -> 23330 (+19.7%) | 0 -> 0 (0.0%) | 1180 -> 1690 (+43.2%) |
| examples/align.velo / native | 6560 -> 4010 (-38.9%) | 6560 -> 4010 (-38.9%) | 0 -> 0 (0.0%) | 2020 -> 1670 (-17.3%) |
| examples/arithmetic.velo / vm | 9930 -> 11990 (+20.7%) | 9930 -> 11990 (+20.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/arithmetic.velo / native | 310 -> 310 (+0.0%) | 310 -> 310 (+0.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/array.velo / vm | 39110 -> 41530 (+6.2%) | 39110 -> 41530 (+6.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/array.velo / native | 16840 -> 17080 (+1.4%) | 16840 -> 17080 (+1.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/array_cross_container.velo / vm | 27101 -> 24790 (-8.5%) | 27101 -> 24790 (-8.5%) | 0 -> 0 (0.0%) | 2650 -> 2570 (-3.0%) |
| examples/array_cross_container.velo / native | 5800 -> 6580 (+13.4%) | 5800 -> 6580 (+13.4%) | 0 -> 0 (0.0%) | 2730 -> 1280 (-53.1%) |
| examples/array_cross_region.velo / vm | 19130 -> 22850 (+19.4%) | 19130 -> 22850 (+19.4%) | 0 -> 0 (0.0%) | 1210 -> 1300 (+7.4%) |
| examples/array_cross_region.velo / native | 10820 -> 9660 (-10.7%) | 10820 -> 9660 (-10.7%) | 0 -> 0 (0.0%) | 1250 -> 1460 (+16.8%) |
| examples/array_iteration.velo / vm | 26740 -> 30241 (+13.1%) | 26740 -> 30241 (+13.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/array_iteration.velo / native | 14080 -> 12830 (-8.9%) | 14080 -> 12830 (-8.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_await_loop.velo / vm | 8192 -> 8192 (+0.0%) | 16630 -> 13480 (-18.9%) | 0 -> 0 (0.0%) | 1024 -> 1024 (+0.0%) |
| examples/async_await_loop.velo / native | 2048 -> 3720 (+81.6%) | 5761 -> 3720 (-35.4%) | 0 -> 0 (0.0%) | 1024 -> 512 (-50.0%) |
| examples/async_await_reread.velo / vm | 11490 -> 14520 (+26.4%) | 11490 -> 14520 (+26.4%) | 0 -> 0 (0.0%) | 1210 -> 1280 (+5.8%) |
| examples/async_await_reread.velo / native | 2560 -> 8320 (+225.0%) | 2560 -> 8320 (+225.0%) | 0 -> 0 (0.0%) | 990 -> 1320 (+33.3%) |
| examples/async_await_scalar.velo / vm | 13090 -> 13610 (+4.0%) | 13090 -> 13610 (+4.0%) | 0 -> 0 (0.0%) | 1060 -> 1320 (+24.5%) |
| examples/async_await_scalar.velo / native | 5950 -> 3960 (-33.4%) | 5950 -> 3960 (-33.4%) | 0 -> 0 (0.0%) | 1140 -> 2270 (+99.1%) |
| examples/async_await_string.velo / vm | 11480 -> 14540 (+26.7%) | 11480 -> 14540 (+26.7%) | 0 -> 0 (0.0%) | 1370 -> 1400 (+2.2%) |
| examples/async_await_string.velo / native | 5000 -> 4830 (-3.4%) | 5000 -> 4830 (-3.4%) | 0 -> 0 (0.0%) | 1100 -> 2150 (+95.5%) |
| examples/async_bare_container.velo / vm | 23940 -> 23761 (-0.7%) | 23940 -> 23761 (-0.7%) | 0 -> 0 (0.0%) | 1240 -> 1730 (+39.5%) |
| examples/async_bare_container.velo / native | 9270 -> 7180 (-22.5%) | 9270 -> 7180 (-22.5%) | 0 -> 0 (0.0%) | 3180 -> 1610 (-49.4%) |
| examples/async_bare_list.velo / vm | 16330 -> 22510 (+37.8%) | 16330 -> 22510 (+37.8%) | 0 -> 0 (0.0%) | 1210 -> 2090 (+72.7%) |
| examples/async_bare_list.velo / native | 7350 -> 3930 (-46.5%) | 7350 -> 3930 (-46.5%) | 0 -> 0 (0.0%) | 1250 -> 1350 (+8.0%) |
| examples/async_bare_struct_containers.velo / vm | 17690 -> 17850 (+0.9%) | 17690 -> 17850 (+0.9%) | 0 -> 0 (0.0%) | 1310 -> 1820 (+38.9%) |
| examples/async_bare_struct_containers.velo / native | 12340 -> 12850 (+4.1%) | 12340 -> 12850 (+4.1%) | 0 -> 0 (0.0%) | 8440 -> 2230 (-73.6%) |
| examples/async_file.velo / vm | 42730 -> 64880 (+51.8%) | 42730 -> 64880 (+51.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_file.velo / native | 46560 -> 54780 (+17.7%) | 46560 -> 54780 (+17.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_grandchild_byref_arg.velo / vm | 19320 -> 20050 (+3.8%) | 19320 -> 20050 (+3.8%) | 0 -> 0 (0.0%) | 2910 -> 3180 (+9.3%) |
| examples/async_grandchild_byref_arg.velo / native | 3960 -> 7050 (+78.0%) | 3960 -> 7050 (+78.0%) | 0 -> 0 (0.0%) | 1350 -> 1550 (+14.8%) |
| examples/async_grandchildren.velo / vm | 11640 -> 17460 (+50.0%) | 11640 -> 17460 (+50.0%) | 0 -> 0 (0.0%) | 1300 -> 1230 (-5.4%) |
| examples/async_grandchildren.velo / native | 3160 -> 3810 (+20.6%) | 3160 -> 3810 (+20.6%) | 0 -> 0 (0.0%) | 1630 -> 1160 (-28.8%) |
| examples/async_guard.velo / vm | 8350 -> 8060 (-3.5%) | 8350 -> 8060 (-3.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_guard.velo / native | 1620 -> 3070 (+89.5%) | 1620 -> 3070 (+89.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_match_collection.velo / vm | 7440 -> 9530 (+28.1%) | 7440 -> 9530 (+28.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_match_collection.velo / native | 2350 -> 1870 (-20.4%) | 2350 -> 1870 (-20.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_math.velo / vm | 8200 -> 7370 (-10.1%) | 8200 -> 7370 (-10.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_math.velo / native | 3770 -> 4720 (+25.2%) | 3770 -> 4720 (+25.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_method.velo / vm | 11610 -> 11430 (-1.6%) | 11610 -> 11430 (-1.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_method.velo / native | 6310 -> 4760 (-24.6%) | 6310 -> 4760 (-24.6%) | 0 -> 0 (0.0%) | 1030 -> 1350 (+31.1%) |
| examples/async_nested_domains.velo / vm | 17530 -> 21361 (+21.9%) | 17530 -> 21361 (+21.9%) | 0 -> 0 (0.0%) | 9820 -> 7600 (-22.6%) |
| examples/async_nested_domains.velo / native | 3640 -> 11090 (+204.7%) | 3640 -> 11090 (+204.7%) | 0 -> 0 (0.0%) | 2290 -> 4750 (+107.4%) |
| examples/async_range.velo / vm | 10130 -> 11380 (+12.3%) | 10130 -> 11380 (+12.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_range.velo / native | 460 -> 2440 (+430.4%) | 460 -> 2440 (+430.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_struct.velo / vm | 7970 -> 9280 (+16.4%) | 7970 -> 9280 (+16.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_struct.velo / native | 3580 -> 4220 (+17.9%) | 3580 -> 4220 (+17.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_struct_boundary.velo / vm | 15050 -> 16900 (+12.3%) | 15050 -> 16900 (+12.3%) | 0 -> 0 (0.0%) | 1570 -> 1550 (-1.3%) |
| examples/async_struct_boundary.velo / native | 6580 -> 5250 (-20.2%) | 6580 -> 5250 (-20.2%) | 0 -> 0 (0.0%) | 1200 -> 3400 (+183.3%) |
| examples/async_struct_container.velo / vm | 13600 -> 17500 (+28.7%) | 13600 -> 17500 (+28.7%) | 0 -> 0 (0.0%) | 1340 -> 1360 (+1.5%) |
| examples/async_struct_container.velo / native | 7110 -> 7290 (+2.5%) | 7110 -> 7290 (+2.5%) | 0 -> 0 (0.0%) | 1430 -> 1650 (+15.4%) |
| examples/async_struct_dict.velo / vm | 22240 -> 29360 (+32.0%) | 22240 -> 29360 (+32.0%) | 0 -> 0 (0.0%) | 2350 -> 1440 (-38.7%) |
| examples/async_struct_dict.velo / native | 9540 -> 5940 (-37.7%) | 9540 -> 5940 (-37.7%) | 0 -> 0 (0.0%) | 1020 -> 1360 (+33.3%) |
| examples/async_struct_graph.velo / vm | 18331 -> 18640 (+1.7%) | 18331 -> 18640 (+1.7%) | 0 -> 0 (0.0%) | 1180 -> 1780 (+50.8%) |
| examples/async_struct_graph.velo / native | 9030 -> 4870 (-46.1%) | 9030 -> 4870 (-46.1%) | 0 -> 0 (0.0%) | 1220 -> 1410 (+15.6%) |
| examples/async_struct_list.velo / vm | 13200 -> 17620 (+33.5%) | 13200 -> 17620 (+33.5%) | 0 -> 0 (0.0%) | 1470 -> 1460 (-0.7%) |
| examples/async_struct_list.velo / native | 5220 -> 8270 (+58.4%) | 5220 -> 8270 (+58.4%) | 0 -> 0 (0.0%) | 1320 -> 6610 (+400.8%) |
| examples/async_struct_str.velo / vm | 16360 -> 19280 (+17.8%) | 16360 -> 19280 (+17.8%) | 0 -> 0 (0.0%) | 1350 -> 1440 (+6.7%) |
| examples/async_struct_str.velo / native | 6470 -> 5200 (-19.6%) | 6470 -> 5200 (-19.6%) | 0 -> 0 (0.0%) | 1040 -> 1980 (+90.4%) |
| examples/async_struct_tree.velo / vm | 18270 -> 21390 (+17.1%) | 18270 -> 21390 (+17.1%) | 0 -> 0 (0.0%) | 1660 -> 1830 (+10.2%) |
| examples/async_struct_tree.velo / native | 8281 -> 8330 (+0.6%) | 8281 -> 8330 (+0.6%) | 0 -> 0 (0.0%) | 1030 -> 1520 (+47.6%) |
| examples/async_tally.velo / vm | 9820 -> 9930 (+1.1%) | 9820 -> 9930 (+1.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_tally.velo / native | 3190 -> 2560 (-19.7%) | 3190 -> 2560 (-19.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/autograd_basic.velo / vm | 27620 -> 27170 (-1.6%) | 27620 -> 27170 (-1.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/autograd_basic.velo / native | 12070 -> 12460 (+3.2%) | 12070 -> 12460 (+3.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/axis_reductions.velo / vm | 44800 -> 48620 (+8.5%) | 44800 -> 48620 (+8.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/axis_reductions.velo / native | 27700 -> 23120 (-16.5%) | 27700 -> 23120 (-16.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/binary_trees.velo / vm | 73890 -> 81160 (+9.8%) | 73890 -> 81160 (+9.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/binary_trees.velo / native | 9890 -> 14640 (+48.0%) | 9890 -> 14640 (+48.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/bits.velo / vm | 24770 -> 19560 (-21.0%) | 24770 -> 19560 (-21.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/bits.velo / native | 8090 -> 8120 (+0.4%) | 8090 -> 8120 (+0.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/booleans.velo / vm | 10050 -> 10230 (+1.8%) | 10050 -> 10230 (+1.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/booleans.velo / native | 350 -> 330 (-5.7%) | 350 -> 330 (-5.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/bubblesort.velo / vm | 78180 -> 74491 (-4.7%) | 78180 -> 74491 (-4.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/bubblesort.velo / native | 17350 -> 15970 (-8.0%) | 17350 -> 15970 (-8.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/bytes_basics.velo / vm | 23870 -> 27510 (+15.2%) | 23870 -> 27510 (+15.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/bytes_basics.velo / native | 14780 -> 7950 (-46.2%) | 14780 -> 7950 (-46.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/calc_flat.velo / vm | 245222259 -> 251088955 (+2.4%) | 245222259 -> 251088955 (+2.4%) | 1 -> 1 (+0.0%) | - -> - |
| examples/calc_flat.velo / native | 86646922 -> 98287986 (+13.4%) | 86646922 -> 98287986 (+13.4%) | 1 -> 1 (+0.0%) | - -> - |
| examples/chan_bounded.velo / vm | 16060 -> 18960 (+18.1%) | 16060 -> 18960 (+18.1%) | 0 -> 0 (0.0%) | 4430 -> 4940 (+11.5%) |
| examples/chan_bounded.velo / native | 3210 -> 6960 (+116.8%) | 3210 -> 6960 (+116.8%) | 0 -> 0 (0.0%) | 1150 -> 1630 (+41.7%) |
| examples/chan_close.velo / vm | 15190 -> 16410 (+8.0%) | 15190 -> 16410 (+8.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/chan_close.velo / native | 1560 -> 1120 (-28.2%) | 1560 -> 1120 (-28.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/chan_domain_match.velo / vm | 16740 -> 20180 (+20.5%) | 16740 -> 20180 (+20.5%) | 0 -> 0 (0.0%) | 1650 -> 1980 (+20.0%) |
| examples/chan_domain_match.velo / native | 6530 -> 6390 (-2.1%) | 6530 -> 6390 (-2.1%) | 0 -> 0 (0.0%) | 2040 -> 1530 (-25.0%) |
| examples/chan_forwarder.velo / vm | 16460 -> 18890 (+14.8%) | 16460 -> 18890 (+14.8%) | 0 -> 0 (0.0%) | 12390 -> 19950 (+61.0%) |
| examples/chan_forwarder.velo / native | 5530 -> 5020 (-9.2%) | 5530 -> 5020 (-9.2%) | 0 -> 0 (0.0%) | 4940 -> 7960 (+61.1%) |
| examples/chan_owner_backpressure.velo / vm | 17080 -> 17460 (+2.2%) | 17080 -> 17460 (+2.2%) | 0 -> 0 (0.0%) | 4700 -> 4960 (+5.5%) |
| examples/chan_owner_backpressure.velo / native | 3500 -> 4070 (+16.3%) | 3500 -> 4070 (+16.3%) | 0 -> 0 (0.0%) | 2350 -> 1040 (-55.7%) |
| examples/chan_owner_feeds.velo / vm | 14891 -> 17720 (+19.0%) | 14891 -> 17720 (+19.0%) | 0 -> 0 (0.0%) | 2480 -> 2420 (-2.4%) |
| examples/chan_owner_feeds.velo / native | 5070 -> 8240 (+62.5%) | 5070 -> 8240 (+62.5%) | 0 -> 0 (0.0%) | 2190 -> 1130 (-48.4%) |
| examples/chan_owner_recv.velo / vm | 14640 -> 23160 (+58.2%) | 14640 -> 23160 (+58.2%) | 0 -> 0 (0.0%) | 9920 -> 15141 (+52.6%) |
| examples/chan_owner_recv.velo / native | 4740 -> 4870 (+2.7%) | 4740 -> 4870 (+2.7%) | 0 -> 0 (0.0%) | 2880 -> 2740 (-4.9%) |
| examples/chan_producer_branches.velo / vm | 19780 -> 15630 (-21.0%) | 19780 -> 15630 (-21.0%) | 0 -> 0 (0.0%) | 6150 -> 9561 (+55.5%) |
| examples/chan_producer_branches.velo / native | 4290 -> 5290 (+23.3%) | 4290 -> 5290 (+23.3%) | 0 -> 0 (0.0%) | 1260 -> 1970 (+56.3%) |
| examples/chan_recv_byref.velo / vm | 14480 -> 21900 (+51.2%) | 14480 -> 21900 (+51.2%) | 0 -> 0 (0.0%) | 5600 -> 8670 (+54.8%) |
| examples/chan_recv_byref.velo / native | 3160 -> 4060 (+28.5%) | 3160 -> 4060 (+28.5%) | 0 -> 0 (0.0%) | 4530 -> 2580 (-43.0%) |
| examples/chan_sync_helper.velo / vm | 15740 -> 22820 (+45.0%) | 15740 -> 22820 (+45.0%) | 0 -> 0 (0.0%) | 4250 -> 6960 (+63.8%) |
| examples/chan_sync_helper.velo / native | 2990 -> 7950 (+165.9%) | 2990 -> 7950 (+165.9%) | 0 -> 0 (0.0%) | 821 -> 1180 (+43.7%) |
| examples/chan_two_consumers.velo / vm | 17850 -> 18440 (+3.3%) | 17850 -> 18440 (+3.3%) | 0 -> 0 (0.0%) | 10831 -> 12240 (+13.0%) |
| examples/chan_two_consumers.velo / native | 6110 -> 6080 (-0.5%) | 6110 -> 6080 (-0.5%) | 0 -> 0 (0.0%) | 5180 -> 4320 (-16.6%) |
| examples/channels.velo / vm | 23990 -> 22060 (-8.0%) | 23990 -> 22060 (-8.0%) | 0 -> 0 (0.0%) | 11961 -> 12770 (+6.8%) |
| examples/channels.velo / native | 5450 -> 8760 (+60.7%) | 5450 -> 8760 (+60.7%) | 0 -> 0 (0.0%) | 3680 -> 4040 (+9.8%) |
| examples/char_result.velo / vm | 10290 -> 14380 (+39.7%) | 10290 -> 14380 (+39.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/char_result.velo / native | 160 -> 300 (+87.5%) | 160 -> 300 (+87.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/chart_page.velo / vm | new | new | new | new |
| examples/chart_page.velo / native | new | new | new | new |
| examples/chart_svg.velo / vm | new | new | new | new |
| examples/chart_svg.velo / native | new | new | new | new |
| examples/closures.velo / vm | 18810 -> 20090 (+6.8%) | 18810 -> 20090 (+6.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/closures.velo / native | 5661 -> 10250 (+81.1%) | 5661 -> 10250 (+81.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/command_args.velo / vm | 16600 -> 17741 (+6.9%) | 16600 -> 17741 (+6.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/command_args.velo / native | 1880 -> 2230 (+18.6%) | 1880 -> 2230 (+18.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/command_dispatch.velo / vm | 7060 -> 8080 (+14.4%) | 7060 -> 8080 (+14.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/command_dispatch.velo / native | 1370 -> 2080 (+51.8%) | 1370 -> 2080 (+51.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/compile_reflection.velo / vm | 20630 -> 22210 (+7.7%) | 20630 -> 22210 (+7.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/compile_reflection.velo / native | 11530 -> 5700 (-50.6%) | 11530 -> 5700 (-50.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/comprehension_iterables.velo / vm | 24460 -> 20300 (-17.0%) | 24460 -> 20300 (-17.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/comprehension_iterables.velo / native | 4380 -> 5100 (+16.4%) | 4380 -> 5100 (+16.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/comprehensions.velo / vm | 22460 -> 22050 (-1.8%) | 22460 -> 22050 (-1.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/comprehensions.velo / native | 3350 -> 3600 (+7.5%) | 3350 -> 3600 (+7.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/concurrency.velo / vm | 13460 -> 16310 (+21.2%) | 13460 -> 16310 (+21.2%) | 0 -> 0 (0.0%) | 8050 -> 10880 (+35.2%) |
| examples/concurrency.velo / native | 4730 -> 4250 (-10.1%) | 4730 -> 4250 (-10.1%) | 0 -> 0 (0.0%) | 1440 -> 3340 (+131.9%) |
| examples/const_generics.velo / vm | 22350 -> 23830 (+6.6%) | 22350 -> 23830 (+6.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/const_generics.velo / native | 6250 -> 5680 (-9.1%) | 6250 -> 5680 (-9.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/const_tables.velo / vm | 24520 -> 24280 (-1.0%) | 24520 -> 24280 (-1.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/const_tables.velo / native | 5090 -> 6790 (+33.4%) | 5090 -> 6790 (+33.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/control_flow.velo / vm | 11340 -> 16550 (+45.9%) | 11340 -> 16550 (+45.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/control_flow.velo / native | 210 -> 190 (-9.5%) | 210 -> 190 (-9.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_for.velo / vm | 30600 -> 30540 (-0.2%) | 30600 -> 30540 (-0.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_for.velo / native | 980 -> 960 (-2.0%) | 980 -> 960 (-2.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_for_list.velo / vm | 102980 -> 102790 (-0.2%) | 102980 -> 102790 (-0.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_for_list.velo / native | 10790 -> 11650 (+8.0%) | 10790 -> 11650 (+8.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_index_scan.velo / vm | 14480 -> 14671 (+1.3%) | 14480 -> 14671 (+1.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_index_scan.velo / native | 1600 -> 2860 (+78.8%) | 1600 -> 2860 (+78.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_loop.velo / vm | 34690 -> 35631 (+2.7%) | 34690 -> 35631 (+2.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_loop.velo / native | 1650 -> 1570 (-4.8%) | 1650 -> 1570 (-4.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_scan.velo / vm | 13120 -> 13580 (+3.5%) | 13120 -> 13580 (+3.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_scan.velo / native | 2350 -> 2520 (+7.2%) | 2350 -> 2520 (+7.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_search.velo / vm | 12490 -> 16880 (+35.1%) | 12490 -> 16880 (+35.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_search.velo / native | 420 -> 680 (+61.9%) | 420 -> 680 (+61.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_set.velo / vm | 14050 -> 14330 (+2.0%) | 14050 -> 14330 (+2.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_set.velo / native | 2330 -> 4370 (+87.6%) | 2330 -> 4370 (+87.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/copy_on_write.velo / vm | 15800 -> 23170 (+46.6%) | 15800 -> 23170 (+46.6%) | 0 -> 0 (0.0%) | 1170 -> 1160 (-0.9%) |
| examples/copy_on_write.velo / native | 4720 -> 5470 (+15.9%) | 4720 -> 5470 (+15.9%) | 0 -> 0 (0.0%) | 3220 -> 1340 (-58.4%) |
| examples/cuda_hello.velo / vm | 358081727 -> 357478862 (-0.2%) | 358081727 -> 357478862 (-0.2%) | 1 -> 1 (+0.0%) | - -> - |
| examples/cuda_hello.velo / native | 185916686 -> 190263818 (+2.3%) | 185916686 -> 190263818 (+2.3%) | 1 -> 1 (+0.0%) | - -> - |
| examples/dataflow.velo / vm | 15251 -> 15980 (+4.8%) | 15251 -> 15980 (+4.8%) | 0 -> 0 (0.0%) | 8590 -> 10880 (+26.7%) |
| examples/dataflow.velo / native | 4110 -> 4660 (+13.4%) | 4110 -> 4660 (+13.4%) | 0 -> 0 (0.0%) | 2040 -> 2180 (+6.9%) |
| examples/datasets_demo.velo / vm | 26990 -> 28080 (+4.0%) | 26990 -> 28080 (+4.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/datasets_demo.velo / native | 9560 -> 7650 (-20.0%) | 9560 -> 7650 (-20.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/datetime.velo / vm | 42210 -> 41190 (-2.4%) | 42210 -> 41190 (-2.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/datetime.velo / native | 15600 -> 15640 (+0.3%) | 15600 -> 15640 (+0.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/default_args.velo / vm | 23280 -> 24220 (+4.0%) | 23280 -> 24220 (+4.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/default_args.velo / native | 4820 -> 5490 (+13.9%) | 4820 -> 5490 (+13.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/deferred_gate.velo / vm | 20800 -> 20920 (+0.6%) | 20800 -> 20920 (+0.6%) | 0 -> 0 (0.0%) | 10017092 -> 10022609 (+0.1%) |
| examples/deferred_gate.velo / native | 9160 -> 10290 (+12.3%) | 9160 -> 10290 (+12.3%) | 0 -> 0 (0.0%) | 10016193 -> 10018969 (+0.0%) |
| examples/derive.velo / vm | 22220 -> 26250 (+18.1%) | 22220 -> 26250 (+18.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/derive.velo / native | 7210 -> 8280 (+14.8%) | 7210 -> 8280 (+14.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/derive_iter.velo / vm | 53631 -> 55900 (+4.2%) | 53631 -> 55900 (+4.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/derive_iter.velo / native | 15350 -> 23180 (+51.0%) | 15350 -> 23180 (+51.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/derive_name.velo / vm | 18120 -> 19820 (+9.4%) | 18120 -> 19820 (+9.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/derive_name.velo / native | 7060 -> 5900 (-16.4%) | 7060 -> 5900 (-16.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/dict_compare.velo / vm | 19340 -> 19380 (+0.2%) | 19340 -> 19380 (+0.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/dict_compare.velo / native | 4690 -> 5490 (+17.1%) | 4690 -> 5490 (+17.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/dict_int_match.velo / vm | 16060 -> 17150 (+6.8%) | 16060 -> 17150 (+6.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/dict_int_match.velo / native | 1890 -> 2530 (+33.9%) | 1890 -> 2530 (+33.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/dict_int_mutate.velo / vm | 17750 -> 19190 (+8.1%) | 17750 -> 19190 (+8.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/dict_int_mutate.velo / native | 2520 -> 4160 (+65.1%) | 2520 -> 4160 (+65.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/dicts.velo / vm | 18620 -> 20200 (+8.5%) | 18620 -> 20200 (+8.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/dicts.velo / native | 2260 -> 2610 (+15.5%) | 2260 -> 2610 (+15.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/domain_deadline.velo / vm | 19950 -> 16310 (-18.2%) | 19950 -> 16310 (-18.2%) | 0 -> 0 (0.0%) | 3130 -> 3220 (+2.9%) |
| examples/domain_deadline.velo / native | 5200 -> 4620 (-11.2%) | 5200 -> 4620 (-11.2%) | 0 -> 0 (0.0%) | 2170 -> 1730 (-20.3%) |
| examples/domain_escape_error.velo / vm | 17170 -> 21820 (+27.1%) | 17170 -> 21820 (+27.1%) | 0 -> 0 (0.0%) | 2980 -> 2740 (-8.1%) |
| examples/domain_escape_error.velo / native | 12090 -> 20350 (+68.3%) | 12090 -> 20350 (+68.3%) | 0 -> 0 (0.0%) | 2230 -> 4550 (+104.0%) |
| examples/domain_in_loop.velo / vm | 14620 -> 16580 (+13.4%) | 14620 -> 16580 (+13.4%) | 0 -> 0 (0.0%) | 1500 -> 1690 (+12.7%) |
| examples/domain_in_loop.velo / native | 2830 -> 3460 (+22.3%) | 2830 -> 3460 (+22.3%) | 0 -> 0 (0.0%) | 730 -> 790 (+8.2%) |
| examples/domain_sleep.velo / vm | 13250 -> 15520 (+17.1%) | 13250 -> 15520 (+17.1%) | 0 -> 0 (0.0%) | 1320 -> 2500 (+89.4%) |
| examples/domain_sleep.velo / native | 5700 -> 3640 (-36.1%) | 5700 -> 3640 (-36.1%) | 0 -> 0 (0.0%) | 1030 -> 540 (-47.6%) |
| examples/dotted.velo / vm | 22570 -> 16080 (-28.8%) | 22570 -> 16080 (-28.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/dotted.velo / native | 1900 -> 1930 (+1.6%) | 1900 -> 1930 (+1.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/double_buffer.velo / vm | 18580 -> 19170 (+3.2%) | 18580 -> 19170 (+3.2%) | 0 -> 0 (0.0%) | 9520 -> 8630 (-9.3%) |
| examples/double_buffer.velo / native | 6850 -> 5480 (-20.0%) | 6850 -> 5480 (-20.0%) | 0 -> 0 (0.0%) | 6170 -> 4700 (-23.8%) |
| examples/elementwise_kernels.velo / vm | 50450 -> 41521 (-17.7%) | 50450 -> 41521 (-17.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/elementwise_kernels.velo / native | 27700 -> 24520 (-11.5%) | 27700 -> 24520 (-11.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/entry_fallible_str_faults.velo / vm | 17910 -> 21351 (+19.2%) | 17910 -> 21351 (+19.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/entry_fallible_str_faults.velo / native | 3160 -> 3020 (-4.4%) | 3160 -> 3020 (-4.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/entry_none_result.velo / vm | 15040 -> 19420 (+29.1%) | 15040 -> 19420 (+29.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/entry_none_result.velo / native | 3260 -> 2820 (-13.5%) | 3260 -> 2820 (-13.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/enum_main.velo / vm | 10670 -> 12700 (+19.0%) | 10670 -> 12700 (+19.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/enum_main.velo / native | 130 -> 110 (-15.4%) | 130 -> 110 (-15.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/enums.velo / vm | 10050 -> 13561 (+34.9%) | 10050 -> 13561 (+34.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/enums.velo / native | 140 -> 120 (-14.3%) | 140 -> 120 (-14.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/errors.velo / vm | 20700 -> 18800 (-9.2%) | 20700 -> 18800 (-9.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/errors.velo / native | 4370 -> 3840 (-12.1%) | 4370 -> 3840 (-12.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/escape_join.velo / vm | 11820 -> 15170 (+28.3%) | 11820 -> 15170 (+28.3%) | 0 -> 0 (0.0%) | 8330 -> 6860 (-17.6%) |
| examples/escape_join.velo / native | 6060 -> 7440 (+22.8%) | 6060 -> 7440 (+22.8%) | 0 -> 0 (0.0%) | 2830 -> 2540 (-10.2%) |
| examples/expr_tree.velo / vm | 19030 -> 20150 (+5.9%) | 19030 -> 20150 (+5.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/expr_tree.velo / native | 1740 -> 1850 (+6.3%) | 1740 -> 1850 (+6.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/extern_bool.velo / vm | 30930 -> 30780 (-0.5%) | 30930 -> 30780 (-0.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/extern_bool.velo / native | 6030 -> 6580 (+9.1%) | 6030 -> 6580 (+9.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/extern_out.velo / vm | 26390 -> 26540 (+0.6%) | 26390 -> 26540 (+0.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/extern_out.velo / native | 3710 -> 5370 (+44.7%) | 3710 -> 5370 (+44.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/extern_view.velo / vm | 25390 -> 28470 (+12.1%) | 25390 -> 28470 (+12.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/extern_view.velo / native | 5510 -> 4780 (-13.2%) | 5510 -> 4780 (-13.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/fallible_generator.velo / vm | 26520 -> 27771 (+4.7%) | 26520 -> 27771 (+4.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/fallible_generator.velo / native | 3060 -> 4030 (+31.7%) | 3060 -> 4030 (+31.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/fallible_tuple.velo / vm | 18330 -> 24710 (+34.8%) | 18330 -> 24710 (+34.8%) | 0 -> 0 (0.0%) | 1410 -> 1230 (-12.8%) |
| examples/fallible_tuple.velo / native | 5800 -> 5820 (+0.3%) | 5800 -> 5820 (+0.3%) | 0 -> 0 (0.0%) | 2420 -> 1620 (-33.1%) |
| examples/fanout.velo / vm | 19360 -> 15790 (-18.4%) | 19360 -> 15790 (-18.4%) | 0 -> 0 (0.0%) | 1230 -> 1790 (+45.5%) |
| examples/fanout.velo / native | 4630 -> 4290 (-7.3%) | 4630 -> 4290 (-7.3%) | 0 -> 0 (0.0%) | 1820 -> 2060 (+13.2%) |
| examples/fanout_list.velo / vm | 12790 -> 15060 (+17.7%) | 12790 -> 15060 (+17.7%) | 0 -> 0 (0.0%) | 1190 -> 1780 (+49.6%) |
| examples/fanout_list.velo / native | 3310 -> 3810 (+15.1%) | 3310 -> 3810 (+15.1%) | 0 -> 0 (0.0%) | 720 -> 1280 (+77.8%) |
| examples/field_defaults.velo / vm | 14430 -> 12031 (-16.6%) | 14430 -> 12031 (-16.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/field_defaults.velo / native | 1170 -> 1560 (+33.3%) | 1170 -> 1560 (+33.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/flags_enum.velo / vm | 12360 -> 15090 (+22.1%) | 12360 -> 15090 (+22.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/flags_enum.velo / native | 200 -> 170 (-15.0%) | 200 -> 170 (-15.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/fs_seek.velo / vm | new | new | new | new |
| examples/fs_seek.velo / native | new | new | new | new |
| examples/function_value_tables.velo / vm | 33630 -> 33801 (+0.5%) | 33630 -> 33801 (+0.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/function_value_tables.velo / native | 11350 -> 10360 (-8.7%) | 11350 -> 10360 (-8.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/functions.velo / vm | 15330 -> 13710 (-10.6%) | 15330 -> 13710 (-10.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/functions.velo / native | 660 -> 1060 (+60.6%) | 660 -> 1060 (+60.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/gather_sum.velo / vm | 13310 -> 13960 (+4.9%) | 13310 -> 13960 (+4.9%) | 0 -> 0 (0.0%) | 1210 -> 1610 (+33.1%) |
| examples/gather_sum.velo / native | 3380 -> 8460 (+150.3%) | 3380 -> 8460 (+150.3%) | 0 -> 0 (0.0%) | 870 -> 1050 (+20.7%) |
| examples/generator_tasks.velo / vm | 22960 -> 23700 (+3.2%) | 22960 -> 23700 (+3.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/generator_tasks.velo / native | 3190 -> 2200 (-31.0%) | 3190 -> 2200 (-31.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/generic_struct_cross.velo / vm | 17320 -> 18541 (+7.0%) | 17320 -> 18541 (+7.0%) | 0 -> 0 (0.0%) | 1310 -> 1350 (+3.1%) |
| examples/generic_struct_cross.velo / native | 8240 -> 7930 (-3.8%) | 8240 -> 7930 (-3.8%) | 0 -> 0 (0.0%) | 2350 -> 6190 (+163.4%) |
| examples/generic_struct_graph_cross.velo / vm | 18200 -> 16360 (-10.1%) | 18200 -> 16360 (-10.1%) | 0 -> 0 (0.0%) | 1320 -> 1270 (-3.8%) |
| examples/generic_struct_graph_cross.velo / native | 6480 -> 7090 (+9.4%) | 6480 -> 7090 (+9.4%) | 0 -> 0 (0.0%) | 1280 -> 1980 (+54.7%) |
| examples/generics.velo / vm | 14250 -> 17680 (+24.1%) | 14250 -> 17680 (+24.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/generics.velo / native | 1410 -> 2580 (+83.0%) | 1410 -> 2580 (+83.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/grad_descent.velo / vm | 273901 -> 224621 (-18.0%) | 273901 -> 224621 (-18.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/grad_descent.velo / native | 147351 -> 150491 (+2.1%) | 147351 -> 150491 (+2.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/inline_await.velo / vm | 15470 -> 19180 (+24.0%) | 15470 -> 19180 (+24.0%) | 0 -> 0 (0.0%) | 1130 -> 1710 (+51.3%) |
| examples/inline_await.velo / native | 4360 -> 3590 (-17.7%) | 4360 -> 3590 (-17.7%) | 0 -> 0 (0.0%) | 1760 -> 770 (-56.2%) |
| examples/inventory.velo / vm | new | new | new | new |
| examples/inventory.velo / native | new | new | new | new |
| examples/lambda_in_async.velo / vm | 12850 -> 14980 (+16.6%) | 12850 -> 14980 (+16.6%) | 0 -> 0 (0.0%) | 1370 -> 1440 (+5.1%) |
| examples/lambda_in_async.velo / native | 4690 -> 4180 (-10.9%) | 4690 -> 4180 (-10.9%) | 0 -> 0 (0.0%) | 1030 -> 1920 (+86.4%) |
| examples/linked_list.velo / vm | 13330 -> 13190 (-1.1%) | 13330 -> 13190 (-1.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/linked_list.velo / native | 1230 -> 2180 (+77.2%) | 1230 -> 2180 (+77.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/list_of_sums.velo / vm | 21220 -> 25010 (+17.9%) | 21220 -> 25010 (+17.9%) | 0 -> 0 (0.0%) | 1460 -> 1330 (-8.9%) |
| examples/list_of_sums.velo / native | 7390 -> 5510 (-25.4%) | 7390 -> 5510 (-25.4%) | 0 -> 0 (0.0%) | 1330 -> 3660 (+175.2%) |
| examples/list_str_compare.velo / vm | 16790 -> 19071 (+13.6%) | 16790 -> 19071 (+13.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/list_str_compare.velo / native | 2570 -> 2540 (-1.2%) | 2570 -> 2540 (-1.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/lists.velo / vm | 15050 -> 18100 (+20.3%) | 15050 -> 18100 (+20.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/lists.velo / native | 1270 -> 2320 (+82.7%) | 1270 -> 2320 (+82.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/logging_basics.velo / vm | new | new | new | new |
| examples/logging_basics.velo / native | new | new | new | new |
| examples/macro_item.velo / vm | 14610 -> 15500 (+6.1%) | 14610 -> 15500 (+6.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/macro_item.velo / native | 4740 -> 3390 (-28.5%) | 4740 -> 3390 (-28.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/macro_procedural.velo / vm | 15570 -> 14730 (-5.4%) | 15570 -> 14730 (-5.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/macro_procedural.velo / native | 6820 -> 5360 (-21.4%) | 6820 -> 5360 (-21.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/macro_template.velo / vm | 21030 -> 19900 (-5.4%) | 21030 -> 19900 (-5.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/macro_template.velo / native | 6600 -> 5070 (-23.2%) | 6600 -> 5070 (-23.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/mandelbrot.velo / vm | 569722 -> 569052 (-0.1%) | 569722 -> 569052 (-0.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/mandelbrot.velo / native | 56170 -> 72160 (+28.5%) | 56170 -> 72160 (+28.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/match_captures.velo / vm | 15770 -> 20860 (+32.3%) | 15770 -> 20860 (+32.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/match_captures.velo / native | 2180 -> 2450 (+12.4%) | 2180 -> 2450 (+12.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/match_park.velo / vm | 8010 -> 6390 (-20.2%) | 8010 -> 6390 (-20.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/match_park.velo / native | 440 -> 930 (+111.4%) | 440 -> 930 (+111.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/match_strings.velo / vm | 15260 -> 16760 (+9.8%) | 15260 -> 16760 (+9.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/match_strings.velo / native | 2720 -> 3060 (+12.5%) | 2720 -> 3060 (+12.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/math.velo / vm | 30620 -> 19910 (-35.0%) | 30620 -> 19910 (-35.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/math.velo / native | 6590 -> 5260 (-20.2%) | 6590 -> 5260 (-20.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/matmul.velo / vm | 64880 -> 64230 (-1.0%) | 64880 -> 64230 (-1.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/matmul.velo / native | 39620 -> 43710 (+10.3%) | 39620 -> 43710 (+10.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/metal_hello.velo / vm | new | new | new | new |
| examples/metal_hello.velo / native | new | new | new | new |
| examples/mixed_native.velo / vm | 11030 -> 12390 (+12.3%) | 11030 -> 12390 (+12.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/mixed_native.velo / native | 1800 -> 3180 (+76.7%) | 1800 -> 3180 (+76.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/model_roundtrip.velo / vm | 112350 -> 110361 (-1.8%) | 112350 -> 110361 (-1.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/model_roundtrip.velo / native | 89191 -> 86600 (-2.9%) | 89191 -> 86600 (-2.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/multi_generic_struct_cross.velo / vm | 14890 -> 17410 (+16.9%) | 14890 -> 17410 (+16.9%) | 0 -> 0 (0.0%) | 1490 -> 1300 (-12.8%) |
| examples/multi_generic_struct_cross.velo / native | 5430 -> 6020 (+10.9%) | 5430 -> 6020 (+10.9%) | 0 -> 0 (0.0%) | 1000 -> 1760 (+76.0%) |
| examples/mutable_lists.velo / vm | 17450 -> 15660 (-10.3%) | 17450 -> 15660 (-10.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/mutable_lists.velo / native | 1510 -> 3880 (+157.0%) | 1510 -> 3880 (+157.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/named_loop_async.velo / vm | 14590 -> 14930 (+2.3%) | 14590 -> 14930 (+2.3%) | 0 -> 0 (0.0%) | 1110 -> 1780 (+60.4%) |
| examples/named_loop_async.velo / native | 5770 -> 5650 (-2.1%) | 5770 -> 5650 (-2.1%) | 0 -> 0 (0.0%) | 700 -> 1290 (+84.3%) |
| examples/named_loop_sync.velo / vm | 87161 -> 85290 (-2.1%) | 87161 -> 85290 (-2.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/named_loop_sync.velo / native | 268901 -> 269521 (+0.2%) | 268901 -> 269521 (+0.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/nested_generic_box.velo / vm | 18810 -> 20790 (+10.5%) | 18810 -> 20790 (+10.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/nested_generic_box.velo / native | 5220 -> 5760 (+10.3%) | 5220 -> 5760 (+10.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/nested_generics.velo / vm | 21560 -> 22870 (+6.1%) | 21560 -> 22870 (+6.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/nested_generics.velo / native | 2440 -> 5410 (+121.7%) | 2440 -> 5410 (+121.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/nqueens.velo / vm | 2577668 -> 2616651 (+1.5%) | 2577668 -> 2616651 (+1.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/nqueens.velo / native | 512132 -> 526112 (+2.7%) | 512132 -> 526112 (+2.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/one_liners.velo / vm | 16210 -> 16950 (+4.6%) | 16210 -> 16950 (+4.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/one_liners.velo / native | 1390 -> 1961 (+41.1%) | 1390 -> 1961 (+41.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/opencl_hello.velo / vm | new | new | new | new |
| examples/opencl_hello.velo / native | new | new | new | new |
| examples/operators.velo / vm | 11190 -> 11950 (+6.8%) | 11190 -> 11950 (+6.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/operators.velo / native | 450 -> 680 (+51.1%) | 450 -> 680 (+51.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/os_sessions.velo / vm | new | new | new | new |
| examples/os_sessions.velo / native | new | new | new | new |
| examples/parallel_for_capture.velo / vm | 44830 -> 35440 (-20.9%) | 44830 -> 35440 (-20.9%) | 0 -> 0 (0.0%) | 22630 -> 19470 (-14.0%) |
| examples/parallel_for_capture.velo / native | 4840 -> 7110 (+46.9%) | 4840 -> 7110 (+46.9%) | 0 -> 0 (0.0%) | 4070 -> 4120 (+1.2%) |
| examples/parallel_for_min.velo / vm | 30820 -> 28800 (-6.6%) | 30820 -> 28800 (-6.6%) | 0 -> 0 (0.0%) | 22540 -> 22590 (+0.2%) |
| examples/parallel_for_min.velo / native | 7890 -> 7010 (-11.2%) | 7890 -> 7010 (-11.2%) | 0 -> 0 (0.0%) | 5120 -> 4490 (-12.3%) |
| examples/parallel_for_nd.velo / vm | 18180 -> 24290 (+33.6%) | 18180 -> 24290 (+33.6%) | 0 -> 0 (0.0%) | 14880 -> 16151 (+8.5%) |
| examples/parallel_for_nd.velo / native | 6800 -> 6790 (-0.1%) | 6800 -> 6790 (-0.1%) | 0 -> 0 (0.0%) | 9230 -> 8090 (-12.4%) |
| examples/paths.velo / vm | 156461 -> 138520 (-11.5%) | 156461 -> 138520 (-11.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/paths.velo / native | 61950 -> 58651 (-5.3%) | 61950 -> 58651 (-5.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/pattern_matching.velo / vm | 22540 -> 19730 (-12.5%) | 22540 -> 19730 (-12.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/pattern_matching.velo / native | 2200 -> 2470 (+12.3%) | 2200 -> 2470 (+12.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/poll_loop.velo / vm | 9230 -> 8230 (-10.8%) | 9230 -> 8230 (-10.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/poll_loop.velo / native | 400 -> 1220 (+205.0%) | 400 -> 1220 (+205.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/print.velo / vm | 46050 -> 42350 (-8.0%) | 46050 -> 42350 (-8.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/print.velo / native | 18740 -> 17430 (-7.0%) | 18740 -> 17430 (-7.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/priority.velo / vm | 21760 -> 23680 (+8.8%) | 21760 -> 23680 (+8.8%) | 0 -> 0 (0.0%) | 29300 -> 32550 (+11.1%) |
| examples/priority.velo / native | 7560 -> 4790 (-36.6%) | 7560 -> 4790 (-36.6%) | 0 -> 0 (0.0%) | 21050 -> 15620 (-25.8%) |
| examples/protocol_await_result.velo / vm | 13100 -> 16350 (+24.8%) | 13100 -> 16350 (+24.8%) | 0 -> 0 (0.0%) | 1210 -> 1290 (+6.6%) |
| examples/protocol_await_result.velo / native | 4640 -> 7680 (+65.5%) | 4640 -> 7680 (+65.5%) | 0 -> 0 (0.0%) | 1360 -> 2850 (+109.6%) |
| examples/protocol_in_async.velo / vm | 12850 -> 17460 (+35.9%) | 12850 -> 17460 (+35.9%) | 0 -> 0 (0.0%) | 1100 -> 1270 (+15.5%) |
| examples/protocol_in_async.velo / native | 4500 -> 6060 (+34.7%) | 4500 -> 6060 (+34.7%) | 0 -> 0 (0.0%) | 1020 -> 3680 (+260.8%) |
| examples/protocol_list.velo / vm | 15540 -> 20490 (+31.9%) | 15540 -> 20490 (+31.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/protocol_list.velo / native | 2620 -> 3010 (+14.9%) | 2620 -> 3010 (+14.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/protocol_select.velo / vm | 14810 -> 16080 (+8.6%) | 14810 -> 16080 (+8.6%) | 0 -> 0 (0.0%) | 1480 -> 1870 (+26.4%) |
| examples/protocol_select.velo / native | 6000 -> 3960 (-34.0%) | 6000 -> 3960 (-34.0%) | 0 -> 0 (0.0%) | 1220 -> 1380 (+13.1%) |
| examples/protocol_spawn_arg.velo / vm | 17900 -> 22891 (+27.9%) | 17900 -> 22891 (+27.9%) | 0 -> 0 (0.0%) | 1450 -> 1730 (+19.3%) |
| examples/protocol_spawn_arg.velo / native | 4250 -> 7250 (+70.6%) | 4250 -> 7250 (+70.6%) | 0 -> 0 (0.0%) | 2840 -> 1630 (-42.6%) |
| examples/query_as_demo.velo / vm | 729832 -> 7152358 (+880.0%) | 729832 -> 7152358 (+880.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/query_as_demo.velo / native | 237931 -> 232371 (-2.3%) | 237931 -> 232371 (-2.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/random.velo / vm | 19190 -> 19280 (+0.5%) | 19190 -> 19280 (+0.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/random.velo / native | 2910 -> 3620 (+24.4%) | 2910 -> 3620 (+24.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/range.velo / vm | 14010 -> 15230 (+8.7%) | 14010 -> 15230 (+8.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/range.velo / native | 720 -> 700 (-2.8%) | 720 -> 700 (-2.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/refine_narrow.velo / vm | 19390 -> 20831 (+7.4%) | 19390 -> 20831 (+7.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/refine_narrow.velo / native | 1710 -> 2850 (+66.7%) | 1710 -> 2850 (+66.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/refine_of.velo / vm | 20640 -> 24390 (+18.2%) | 20640 -> 24390 (+18.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/refine_of.velo / native | 1940 -> 2200 (+13.4%) | 1940 -> 2200 (+13.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/reflection.velo / vm | 17750 -> 9930 (-44.1%) | 17750 -> 9930 (-44.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/reflection.velo / native | 1320 -> 1870 (+41.7%) | 1320 -> 1870 (+41.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/regex.velo / vm | 45031 -> 44870 (-0.4%) | 45031 -> 44870 (-0.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/regex.velo / native | 18230 -> 18720 (+2.7%) | 18230 -> 18720 (+2.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/secrets.velo / vm | 111950 -> 93840 (-16.2%) | 111950 -> 93840 (-16.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/secrets.velo / native | 24660 -> 25550 (+3.6%) | 24660 -> 25550 (+3.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/select.velo / vm | 14670 -> 22410 (+52.8%) | 14670 -> 22410 (+52.8%) | 0 -> 0 (0.0%) | 3370 -> 3660 (+8.6%) |
| examples/select.velo / native | 5080 -> 5460 (+7.5%) | 5080 -> 5460 (+7.5%) | 0 -> 0 (0.0%) | 1250 -> 1350 (+8.0%) |
| examples/select_multi_byref.velo / vm | 15330 -> 15640 (+2.0%) | 15330 -> 15640 (+2.0%) | 0 -> 0 (0.0%) | 2750 -> 2730 (-0.7%) |
| examples/select_multi_byref.velo / native | 7530 -> 5970 (-20.7%) | 7530 -> 5970 (-20.7%) | 0 -> 0 (0.0%) | 1340 -> 1730 (+29.1%) |
| examples/select_multi_byref_loop.velo / vm | 23370 -> 17980 (-23.1%) | 23370 -> 17980 (-23.1%) | 0 -> 0 (0.0%) | 3240 -> 2940 (-9.3%) |
| examples/select_multi_byref_loop.velo / native | 5430 -> 4050 (-25.4%) | 5430 -> 4050 (-25.4%) | 0 -> 0 (0.0%) | 1440 -> 2710 (+88.2%) |
| examples/select_typed_cases.velo / vm | 23230 -> 17011 (-26.8%) | 23230 -> 17011 (-26.8%) | 0 -> 0 (0.0%) | 4180 -> 2800 (-33.0%) |
| examples/select_typed_cases.velo / native | 5920 -> 6630 (+12.0%) | 5920 -> 6630 (+12.0%) | 0 -> 0 (0.0%) | 2120 -> 3100 (+46.2%) |
| examples/served_counter.velo / vm | new | new | new | new |
| examples/served_counter.velo / native | new | new | new | new |
| examples/sets.velo / vm | 22700 -> 17200 (-24.2%) | 22700 -> 17200 (-24.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/sets.velo / native | 1930 -> 3080 (+59.6%) | 1930 -> 3080 (+59.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/shapes.velo / vm | 13980 -> 16630 (+19.0%) | 13980 -> 16630 (+19.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/shapes.velo / native | 1300 -> 2610 (+100.8%) | 1300 -> 2610 (+100.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/shared_counter.velo / vm | 88630 -> 113211 (+27.7%) | 88630 -> 113211 (+27.7%) | 0 -> 0 (0.0%) | 256250 -> 321922 (+25.6%) |
| examples/shared_counter.velo / native | 63840 -> 89081 (+39.5%) | 63840 -> 89081 (+39.5%) | 0 -> 0 (0.0%) | 190121 -> 254021 (+33.6%) |
| examples/sizeof.velo / vm | 12130 -> 13640 (+12.4%) | 12130 -> 13640 (+12.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/sizeof.velo / native | 950 -> 1230 (+29.5%) | 950 -> 1230 (+29.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/sort.velo / vm | 36451 -> 36390 (-0.2%) | 36451 -> 36390 (-0.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/sort.velo / native | 9110 -> 5450 (-40.2%) | 9110 -> 5450 (-40.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/sql_parse_demo.velo / vm | 314611 -> 294851 (-6.3%) | 314611 -> 294851 (-6.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/sql_parse_demo.velo / native | 114511 -> 88391 (-22.8%) | 114511 -> 88391 (-22.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/sqlite3.velo / vm | 311922 -> 385651 (+23.6%) | 311922 -> 385651 (+23.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/sqlite3.velo / native | 197000 -> 214651 (+9.0%) | 197000 -> 214651 (+9.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/str_comprehensions.velo / vm | 23731 -> 21050 (-11.3%) | 23731 -> 21050 (-11.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/str_comprehensions.velo / native | 5580 -> 6670 (+19.5%) | 5580 -> 6670 (+19.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/str_enum.velo / vm | 20340 -> 21820 (+7.3%) | 20340 -> 21820 (+7.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/str_enum.velo / native | 4750 -> 6540 (+37.7%) | 4750 -> 6540 (+37.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/string_methods.velo / vm | 15320 -> 17540 (+14.5%) | 15320 -> 17540 (+14.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/string_methods.velo / native | 2430 -> 2850 (+17.3%) | 2430 -> 2850 (+17.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/strings.velo / vm | 15410 -> 16120 (+4.6%) | 15410 -> 16120 (+4.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/strings.velo / native | 3500 -> 3330 (-4.9%) | 3500 -> 3330 (-4.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/struct_invariant.velo / vm | 24970 -> 27820 (+11.4%) | 24970 -> 27820 (+11.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/struct_invariant.velo / native | 6440 -> 4350 (-32.5%) | 6440 -> 4350 (-32.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/structs.velo / vm | 21720 -> 26110 (+20.2%) | 21720 -> 26110 (+20.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/structs.velo / native | 5230 -> 5690 (+8.8%) | 5230 -> 5690 (+8.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/subprocess.velo / vm | new | new | new | new |
| examples/subprocess.velo / native | new | new | new | new |
| examples/sum_await_result.velo / vm | 13530 -> 15980 (+18.1%) | 13530 -> 15980 (+18.1%) | 0 -> 0 (0.0%) | 1500 -> 1210 (-19.3%) |
| examples/sum_await_result.velo / native | 4750 -> 7800 (+64.2%) | 4750 -> 7800 (+64.2%) | 0 -> 0 (0.0%) | 1150 -> 3740 (+225.2%) |
| examples/sum_in_async.velo / vm | 15330 -> 20110 (+31.2%) | 15330 -> 20110 (+31.2%) | 0 -> 0 (0.0%) | 1400 -> 2120 (+51.4%) |
| examples/sum_in_async.velo / native | 6250 -> 3550 (-43.2%) | 6250 -> 3550 (-43.2%) | 0 -> 0 (0.0%) | 1050 -> 4300 (+309.5%) |
| examples/sum_select.velo / vm | 14060 -> 14620 (+4.0%) | 14060 -> 14620 (+4.0%) | 0 -> 0 (0.0%) | 1350 -> 2360 (+74.8%) |
| examples/sum_select.velo / native | 6440 -> 3260 (-49.4%) | 6440 -> 3260 (-49.4%) | 0 -> 0 (0.0%) | 2630 -> 1820 (-30.8%) |
| examples/sum_spawn_arg.velo / vm | 23431 -> 21750 (-7.2%) | 23431 -> 21750 (-7.2%) | 0 -> 0 (0.0%) | 9510 -> 11450 (+20.4%) |
| examples/sum_spawn_arg.velo / native | 6940 -> 7090 (+2.2%) | 6940 -> 7090 (+2.2%) | 0 -> 0 (0.0%) | 1530 -> 2650 (+73.2%) |
| examples/sys.velo / vm | 22050 -> 19740 (-10.5%) | 22050 -> 19740 (-10.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/sys.velo / native | 2890 -> 2260 (-21.8%) | 2890 -> 2260 (-21.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/task_result.velo / vm | 12260 -> 13570 (+10.7%) | 12260 -> 13570 (+10.7%) | 0 -> 0 (0.0%) | 1360 -> 1520 (+11.8%) |
| examples/task_result.velo / native | 5610 -> 2940 (-47.6%) | 5610 -> 2940 (-47.6%) | 0 -> 0 (0.0%) | 1200 -> 1330 (+10.8%) |
| examples/tensor_kernels.velo / vm | 72470 -> 77301 (+6.7%) | 72470 -> 77301 (+6.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/tensor_kernels.velo / native | 50130 -> 50490 (+0.7%) | 50130 -> 50490 (+0.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/tensor_views.velo / vm | 29120 -> 29960 (+2.9%) | 29120 -> 29960 (+2.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/tensor_views.velo / native | 9520 -> 8330 (-12.5%) | 9520 -> 8330 (-12.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/term_progress.velo / vm | 35770 -> 37150 (+3.9%) | 35770 -> 37150 (+3.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/term_progress.velo / native | 14840 -> 13590 (-8.4%) | 14840 -> 13590 (-8.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/text_report.velo / vm | new | new | new | new |
| examples/text_report.velo / native | new | new | new | new |
| examples/text_scan.velo / vm | 15490 -> 15640 (+1.0%) | 15490 -> 15640 (+1.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/text_scan.velo / native | 3290 -> 3760 (+14.3%) | 3290 -> 3760 (+14.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/traffic_light.velo / vm | 6680 -> 8360 (+25.1%) | 6680 -> 8360 (+25.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/traffic_light.velo / native | 790 -> 1100 (+39.2%) | 790 -> 1100 (+39.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/tuples.velo / vm | 16460 -> 17310 (+5.2%) | 16460 -> 17310 (+5.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/tuples.velo / native | 2400 -> 2050 (-14.6%) | 2400 -> 2050 (-14.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/types.velo / vm | 14900 -> 12440 (-16.5%) | 14900 -> 12440 (-16.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/types.velo / native | 1690 -> 2260 (+33.7%) | 1690 -> 2260 (+33.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/valuetask_in_async.velo / vm | 18330 -> 11130 (-39.3%) | 18330 -> 11130 (-39.3%) | 0 -> 0 (0.0%) | 1590 -> 1730 (+8.8%) |
| examples/valuetask_in_async.velo / native | 4380 -> 2860 (-34.7%) | 4380 -> 2860 (-34.7%) | 0 -> 0 (0.0%) | 1060 -> 1450 (+36.8%) |
| examples/varargs.velo / vm | 23200 -> 25750 (+11.0%) | 23200 -> 25750 (+11.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/varargs.velo / native | 7400 -> 5910 (-20.1%) | 7400 -> 5910 (-20.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/write_file.velo / vm | 49330 -> 64170 (+30.1%) | 49330 -> 64170 (+30.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/write_file.velo / native | 56650 -> 54730 (-3.4%) | 56650 -> 54730 (-3.4%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/call_scope_loop.velo / vm | 413564927 -> 393022603 (-5.0%) | 413564927 -> 393022603 (-5.0%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/call_scope_loop.velo / native | 301168151 -> 304141524 (+1.0%) | 301168151 -> 304141524 (+1.0%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/carried_field.velo / vm | 152871348 -> 160002538 (+4.7%) | 152871348 -> 160002538 (+4.7%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/carried_field.velo / native | 94538398 -> 93347856 (-1.3%) | 94538398 -> 93347856 (-1.3%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/carry_64k.velo / vm | 356620893 -> 330876849 (-7.2%) | 356620893 -> 330876849 (-7.2%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/carry_64k.velo / native | 157614504 -> 165814581 (+5.2%) | 157614504 -> 165814581 (+5.2%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/carry_inner_kept.velo / vm | 3748832 -> 3755635 (+0.2%) | 3748832 -> 3755635 (+0.2%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/carry_inner_kept.velo / native | 1197754 -> 870393 (-27.3%) | 1197754 -> 870393 (-27.3%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/coop_for_fstring_loop.velo / vm | 209850 -> 131072 (-37.5%) | 209850 -> 182111 (-13.2%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/coop_for_fstring_loop.velo / native | 136400 -> 131072 (-3.9%) | 136400 -> 392651 (+187.9%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/cycle_widen_trees.velo / vm | 330915138 -> 365988916 (+10.6%) | 330915138 -> 365988916 (+10.6%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/cycle_widen_trees.velo / native | 48107486 -> 68544369 (+42.5%) | 48107486 -> 68544369 (+42.5%) | 0 -> 1 (n/a) | - -> - |
| tests/rss/deepcopy_loop.velo / vm | new | new | new | new |
| tests/rss/deepcopy_loop.velo / native | new | new | new | new |
| tests/rss/dict_cell_loop.velo / vm | 422005585 -> 449009723 (+6.4%) | 422005585 -> 449009723 (+6.4%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/dict_cell_loop.velo / native | 223215417 -> 230354315 (+3.2%) | 223215417 -> 230354315 (+3.2%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/dict_counting_loop.velo / vm | new | new | new | new |
| tests/rss/dict_counting_loop.velo / native | new | new | new | new |
| tests/rss/dunder_unrelated_loop.velo / vm | 230812782 -> 232980514 (+0.9%) | 230812782 -> 232980514 (+0.9%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/dunder_unrelated_loop.velo / native | 160603174 -> 161423033 (+0.5%) | 160603174 -> 161423033 (+0.5%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/exit_edge_loop.velo / vm | 300027288 -> 301674874 (+0.5%) | 300027288 -> 301674874 (+0.5%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/exit_edge_loop.velo / native | 225341034 -> 226272918 (+0.4%) | 225341034 -> 226272918 (+0.4%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/extern_borrow_loop.velo / vm | 469330340 -> 463753130 (-1.2%) | 469330340 -> 463753130 (-1.2%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/extern_borrow_loop.velo / native | 311648795 -> 330167556 (+5.9%) | 311648795 -> 330167556 (+5.9%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/fan_out.velo / vm | 512 -> 1024 (+100.0%) | 84635576 -> 89850143 (+6.2%) | 1 -> 1 (+0.0%) | 84673655 -> 89884913 (+6.2%) |
| tests/rss/fan_out.velo / native | 64 -> 64 (+0.0%) | 1388314 -> 1447435 (+4.3%) | 0 -> 0 (0.0%) | 1384364 -> 1444525 (+4.3%) |
| tests/rss/field_append.velo / vm | new | new | new | new |
| tests/rss/field_append.velo / native | new | new | new | new |
| tests/rss/frame_depth.velo / vm | 640343906 -> 645788755 (+0.9%) | 640343906 -> 645788755 (+0.9%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/frame_depth.velo / native | - -> 2366109 | - -> 2366109 | 0 -> 0 (0.0%) | - -> - |
| tests/rss/gen_body_loop.velo / vm | 109221576 -> 116640858 (+6.8%) | 109221576 -> 116640858 (+6.8%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/gen_body_loop.velo / native | 83348941 -> 87641294 (+5.1%) | 83348941 -> 87641294 (+5.1%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/gen_carry_loop.velo / vm | new | new | new | new |
| tests/rss/gen_carry_loop.velo / native | new | new | new | new |
| tests/rss/gen_fallible_pull.velo / vm | 116967411 -> 120778584 (+3.3%) | 116967411 -> 120778584 (+3.3%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/gen_fallible_pull.velo / native | 76867780 -> 79389662 (+3.3%) | 76867780 -> 79389662 (+3.3%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/gen_instance_break.velo / vm | 53697065 -> 49980206 (-6.9%) | 53697065 -> 49980206 (-6.9%) | 1 -> 0 (-100.0%) | - -> - |
| tests/rss/gen_instance_break.velo / native | 31565212 -> 31652984 (+0.3%) | 31565212 -> 31652984 (+0.3%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/gen_instance_carry.velo / vm | new | new | new | new |
| tests/rss/gen_instance_carry.velo / native | new | new | new | new |
| tests/rss/gen_instance_only.velo / vm | 40340002 -> 40816650 (+1.2%) | 40340002 -> 40816650 (+1.2%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/gen_instance_only.velo / native | 24391739 -> 25417070 (+4.2%) | 24391739 -> 25417070 (+4.2%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/gen_instance_propagate.velo / vm | 43076990 -> 43213570 (+0.3%) | 43076990 -> 43213570 (+0.3%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/gen_instance_propagate.velo / native | 19345433 -> 21484094 (+11.1%) | 19345433 -> 21484094 (+11.1%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/gen_instance_return.velo / vm | 36768970 -> 35077588 (-4.6%) | 36768970 -> 35077588 (-4.6%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/gen_instance_return.velo / native | 19232103 -> 20783232 (+8.1%) | 19232103 -> 20783232 (+8.1%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/gen_instances.velo / vm | 39377238 -> 38693972 (-1.7%) | 39377238 -> 38693972 (-1.7%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/gen_instances.velo / native | 23054735 -> 23144641 (+0.4%) | 23054735 -> 23144641 (+0.4%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/header_range_break_loop.velo / vm | 174371298 -> 137973772 (-20.9%) | 174371298 -> 137973772 (-20.9%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/header_range_break_loop.velo / native | 85918490 -> 73063347 (-15.0%) | 85918490 -> 73063347 (-15.0%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/header_range_fail_loop.velo / vm | 153540201 -> 160113799 (+4.3%) | 153540201 -> 160113799 (+4.3%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/header_range_fail_loop.velo / native | 47372474 -> 44048483 (-7.0%) | 47372474 -> 44048483 (-7.0%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/header_range_loop.velo / vm | 214927151 -> 167115666 (-22.2%) | 214927151 -> 167115666 (-22.2%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/header_range_loop.velo / native | 117231841 -> 103878437 (-11.4%) | 117231841 -> 103878437 (-11.4%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/header_range_return_loop.velo / vm | 91977850 -> 85453235 (-7.1%) | 91977850 -> 85453235 (-7.1%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/header_range_return_loop.velo / native | 32709536 -> 30275169 (-7.4%) | 32709536 -> 30275169 (-7.4%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/interleaved_appends.velo / vm | new | new | new | new |
| tests/rss/interleaved_appends.velo / native | new | new | new | new |
| tests/rss/keyed_loop.velo / vm | 982122390 -> 1010787888 (+2.9%) | 982122390 -> 1010787888 (+2.9%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/keyed_loop.velo / native | 714930929 -> 717544636 (+0.4%) | 714930929 -> 717544636 (+0.4%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/list_cell_append_1m.velo / vm | 98813082 -> 108090865 (+9.4%) | 98813082 -> 108090865 (+9.4%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/list_cell_append_1m.velo / native | 14869929 -> 16224614 (+9.1%) | 14869929 -> 16224614 (+9.1%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/list_cell_replace_loop.velo / vm | 48525849 -> 58186729 (+19.9%) | 48525849 -> 58186729 (+19.9%) | 0 -> 1 (n/a) | - -> - |
| tests/rss/list_cell_replace_loop.velo / native | 14579417 -> 14324517 (-1.7%) | 14579417 -> 14324517 (-1.7%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/list_grow_turns.velo / vm | 150899592 -> 142913461 (-5.3%) | 150899592 -> 142913461 (-5.3%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/list_grow_turns.velo / native | 9310820 -> 7564790 (-18.8%) | 9310820 -> 7564790 (-18.8%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/list_slice_loop.velo / vm | 70041518 -> 70186986 (+0.2%) | 70041518 -> 70186986 (+0.2%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/list_slice_loop.velo / native | 68248563 -> 66410890 (-2.7%) | 68248563 -> 66410890 (-2.7%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/list_slots_1m.velo / vm | 546739331 -> 550299401 (+0.7%) | 546739331 -> 550299401 (+0.7%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/list_slots_1m.velo / native | 34328732 -> 34448825 (+0.3%) | 34328732 -> 34448825 (+0.3%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/ll_accumulator.velo / vm | 94104706 -> 94918183 (+0.9%) | 94104706 -> 94918183 (+0.9%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_accumulator.velo / native | 89571342 -> 90253184 (+0.8%) | 89571342 -> 90253184 (+0.8%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_accumulator_param.velo / vm | 12473371 -> 12326648 (-1.2%) | 12473371 -> 12326648 (-1.2%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/ll_accumulator_param.velo / native | 5863330 -> 5065020 (-13.6%) | 5863330 -> 5065020 (-13.6%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/ll_call_fall_off.velo / vm | 651341772 -> 642012041 (-1.4%) | 651341772 -> 642012041 (-1.4%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_call_fall_off.velo / native | 592077649 -> 599242493 (+1.2%) | 592077649 -> 599242493 (+1.2%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_call_list.velo / vm | 133750366 -> 133709484 (-0.0%) | 133750366 -> 133709484 (-0.0%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_call_list.velo / native | 131420889 -> 133512125 (+1.6%) | 131420889 -> 133512125 (+1.6%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_call_scope.velo / vm | 647763510 -> 648824957 (+0.2%) | 647763510 -> 648824957 (+0.2%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_call_scope.velo / native | 603985428 -> 599851005 (-0.7%) | 603985428 -> 599851005 (-0.7%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_callee_build.velo / vm | new | new | new | new |
| tests/rss/ll_callee_build.velo / native | new | new | new | new |
| tests/rss/ll_callee_chain.velo / vm | new | new | new | new |
| tests/rss/ll_callee_chain.velo / native | new | new | new | new |
| tests/rss/ll_callee_param.velo / vm | new | new | new | new |
| tests/rss/ll_callee_param.velo / native | new | new | new | new |
| tests/rss/ll_dict_str_keys.velo / vm | 118302666 -> 119076448 (+0.7%) | 118302666 -> 119076448 (+0.7%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_dict_str_keys.velo / native | 99626825 -> 100366014 (+0.7%) | 99626825 -> 100366014 (+0.7%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_frame_twin_reuse.velo / vm | new | new | new | new |
| tests/rss/ll_frame_twin_reuse.velo / native | new | new | new | new |
| tests/rss/ll_index_ring.velo / vm | 80478292 -> 79131061 (-1.7%) | 80478292 -> 79131061 (-1.7%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_index_ring.velo / native | 75379616 -> 72483575 (-3.8%) | 75379616 -> 72483575 (-3.8%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_lexer_tokens.velo / vm | new | new | new | new |
| tests/rss/ll_lexer_tokens.velo / native | new | new | new | new |
| tests/rss/ll_list_append.velo / vm | 161812828 -> 158935594 (-1.8%) | 161812828 -> 158935594 (-1.8%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_list_append.velo / native | 131868719 -> 137073748 (+3.9%) | 131868719 -> 137073748 (+3.9%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_param_list.velo / vm | 135922553 -> 137858992 (+1.4%) | 135922553 -> 137858992 (+1.4%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_param_list.velo / native | 136932596 -> 132682491 (-3.1%) | 136932596 -> 132682491 (-3.1%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_scan_call.velo / vm | new | new | new | new |
| tests/rss/ll_scan_call.velo / native | new | new | new | new |
| tests/rss/ll_set_add.velo / vm | 139283104 -> 135386772 (-2.8%) | 139283104 -> 135386772 (-2.8%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_set_add.velo / native | 109281806 -> 91340618 (-16.4%) | 109281806 -> 91340618 (-16.4%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/ll_stack_pop.velo / vm | new | new | new | new |
| tests/rss/ll_stack_pop.velo / native | new | new | new | new |
| tests/rss/ll_struct_append.velo / vm | new | new | new | new |
| tests/rss/ll_struct_append.velo / native | new | new | new | new |
| tests/rss/ll_struct_index_ring.velo / vm | new | new | new | new |
| tests/rss/ll_struct_index_ring.velo / native | new | new | new | new |
| tests/rss/ll_struct_nested.velo / vm | new | new | new | new |
| tests/rss/ll_struct_nested.velo / native | new | new | new | new |
| tests/rss/ll_struct_restore.velo / vm | new | new | new | new |
| tests/rss/ll_struct_restore.velo / native | new | new | new | new |
| tests/rss/ll_sum_restore.velo / vm | new | new | new | new |
| tests/rss/ll_sum_restore.velo / native | new | new | new | new |
| tests/rss/nested_index_callee.velo / vm | 23320 -> 24360 (+4.5%) | 23320 -> 24360 (+4.5%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/nested_index_callee.velo / native | 14630 -> 8730 (-40.3%) | 14630 -> 8730 (-40.3%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/nested_inner_rewind.velo / vm | 167139074 -> 162966609 (-2.5%) | 167139074 -> 162966609 (-2.5%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/nested_inner_rewind.velo / native | 149756328 -> 152268218 (+1.7%) | 149756328 -> 152268218 (+1.7%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/nested_str_calls.velo / vm | 25950 -> 25440 (-2.0%) | 25950 -> 25440 (-2.0%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/nested_str_calls.velo / native | 6350 -> 6910 (+8.8%) | 6350 -> 6910 (+8.8%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/recv_loop.velo / vm | 36446589 -> 39528305 (+8.5%) | 36446589 -> 39528305 (+8.5%) | 0 -> 0 (0.0%) | 9489540 -> 9286827 (-2.1%) |
| tests/rss/recv_loop.velo / native | 25861484 -> 28107230 (+8.7%) | 25861484 -> 28107230 (+8.7%) | 0 -> 0 (0.0%) | 4570365 -> 3885116 (-15.0%) |
| tests/rss/select_loop.velo / vm | 1024 -> 1024 (+0.0%) | 23880 -> 166860 (+598.7%) | 0 -> 0 (0.0%) | 128 -> 128 (+0.0%) |
| tests/rss/select_loop.velo / native | 256 -> 256 (+0.0%) | 17370 -> 22940 (+32.1%) | 0 -> 0 (0.0%) | 128 -> 128 (+0.0%) |
| tests/rss/self_call_loop.velo / vm | 308380225 -> 311892095 (+1.1%) | 308380225 -> 311892095 (+1.1%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/self_call_loop.velo / native | 256830367 -> 259572939 (+1.1%) | 256830367 -> 259572939 (+1.1%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/served_churn.velo / vm | new | new | new | new |
| tests/rss/served_churn.velo / native | new | new | new | new |
| tests/rss/served_grow_1m.velo / vm | new | new | new | new |
| tests/rss/served_grow_1m.velo / native | new | new | new | new |
| tests/rss/served_overwrite_10m.velo / vm | new | new | new | new |
| tests/rss/served_overwrite_10m.velo / native | new | new | new | new |
| tests/rss/shared_dict_str_keys.velo / vm | 262144 -> 262144 (+0.0%) | 377681 -> 413581 (+9.5%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/shared_dict_str_keys.velo / native | 262144 -> 262144 (+0.0%) | 467961 -> 568152 (+21.4%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/spawn_await_loop.velo / vm | 1024 -> 1024 (+0.0%) | 155400 -> 196321 (+26.3%) | 0 -> 0 (0.0%) | 128 -> 128 (+0.0%) |
| tests/rss/spawn_await_loop.velo / native | 256 -> 256 (+0.0%) | 21880 -> 22110 (+1.1%) | 0 -> 0 (0.0%) | 128 -> 128 (+0.0%) |
| tests/rss/spawn_await_str_loop.velo / vm | 1024 -> 2048 (+100.0%) | 31501 -> 41200 (+30.8%) | 0 -> 0 (0.0%) | 128 -> 128 (+0.0%) |
| tests/rss/spawn_await_str_loop.velo / native | 512 -> 1024 (+100.0%) | 26090 -> 45520 (+74.5%) | 0 -> 0 (0.0%) | 128 -> 128 (+0.0%) |
| tests/rss/spawn_copy_mut_call.velo / vm | new | new | new | new |
| tests/rss/spawn_copy_mut_call.velo / native | new | new | new | new |
| tests/rss/stdout_redirect_fds.velo / vm | 3687502 -> 3916986 (+6.2%) | 3687502 -> 3916986 (+6.2%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/stdout_redirect_fds.velo / native | 2889289 -> 2991001 (+3.5%) | 2889289 -> 2991001 (+3.5%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/stdout_slot_loop.velo / vm | 200980865 -> 187270926 (-6.8%) | 200980865 -> 187270926 (-6.8%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/stdout_slot_loop.velo / native | 166751534 -> 162912350 (-2.3%) | 166751534 -> 162912350 (-2.3%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/str_append_loop.velo / vm | 18365079 -> 18342262 (-0.1%) | 18365079 -> 18342262 (-0.1%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/str_append_loop.velo / native | 7271703 -> 7458250 (+2.6%) | 7271703 -> 7458250 (+2.6%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/str_loop.velo / vm | 243534963 -> 262535020 (+7.8%) | 243534963 -> 262535020 (+7.8%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/str_loop.velo / native | 199488100 -> 221164458 (+10.9%) | 199488100 -> 221164458 (+10.9%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/struct_cells_1m.velo / vm | 163585253 -> 180183047 (+10.1%) | 163585253 -> 180183047 (+10.1%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/struct_cells_1m.velo / native | 30517329 -> 34996317 (+14.7%) | 30517329 -> 34996317 (+14.7%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/struct_chan_inflight_1m.velo / vm | 169205971 -> 191086430 (+12.9%) | 169205971 -> 191086430 (+12.9%) | 2 -> 2 (+0.0%) | 169275242 -> 191143520 (+12.9%) |
| tests/rss/struct_chan_inflight_1m.velo / native | 150718751 -> 168971093 (+12.1%) | 150718751 -> 168971093 (+12.1%) | 2 -> 2 (+0.0%) | 150723391 -> 169033703 (+12.1%) |
| tests/rss/struct_slots_1m.velo / vm | 98922803 -> 115216392 (+16.5%) | 98922803 -> 115216392 (+16.5%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/struct_slots_1m.velo / native | 13499024 -> 15516521 (+14.9%) | 13499024 -> 15516521 (+14.9%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/tuple_pairs.velo / vm | 32041504 -> 31078672 (-3.0%) | 32041504 -> 31078672 (-3.0%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/tuple_pairs.velo / native | 4265254 -> 4339677 (+1.7%) | 4265254 -> 4339677 (+1.7%) | 0 -> 0 (0.0%) | - -> - |

## declines

Status: ok, 18s.

Full output: [`declines-20261202T051220Z.md`](declines-20261202T051220Z.md)

### domain.velo C-backend decline census (gitea #326)

Programs considered: **314**
  - native (fully lowers): **262**
  - declined (at least one gate refused): **0**
  - other outcome (skipped/error/killed): **52**

#### By category

| category | native | declined | other | total |
|---|---|---|---|---|
| apps_velo | 8 | 0 | 0 | 8 |
| examples | 232 | 0 | 0 | 232 |
| lang_cases | 0 | 0 | 1 | 1 |
| modules | 22 | 0 | 0 | 22 |
| stdlib | 0 | 0 | 51 | 51 |

#### Outcomes

| outcome | count |
|---|---|
| native | 262 |
| skip_no_entrypoint | 51 |
| skip_not_swept_this_run | 1 |

#### Decline rules, by DECLINE-RECORD count (a program's cascade counts once per gate, not once per program)

| rule | count | message | example programs |
|---|---|---|---|



## compiler

Status: ok, 150s.

Full output: [`compiler-20261202T052244Z.md`](compiler-20261202T052244Z.md)

| Field | Value |
|---|---|
| Timed emit repeats | 3 (median) |
| C compile | cc, tools/codegen_parity.cflags + -O2, compile+link |

check_ms is the front end plus the recording check (`--why-not-rewind`, no backend); emit_ms adds the C backend; cc_ms is one caged compile+link of the emitted C plus the codegen driver (it includes the cage's ~100 ms scope startup). A report, not a gate. Raw numbers: `compiler-20261202T052244Z.tsv`.

Totals over 232 compiled program(s): check 2462 ms, emit 3126 ms, C 431726 lines / 19264466 bytes, cc 107150 ms, binaries 49161968 bytes. 0 declined, 0 other non-ok.

| Program | Status | Check ms | Emit ms | C lines | C bytes | cc ms | Binary bytes |
|---|---|---|---|---|---|---|---|
| examples/ack.velo | ok | 6 | 7 | 77 | 2356 | 196 | 156216 |
| examples/align.velo | ok | 6 | 7 | 563 | 21114 | 290 | 196864 |
| examples/args_echo.velo | ok | 7 | 7 | 128 | 5158 | 279 | 174360 |
| examples/arithmetic.velo | ok | 6 | 7 | 121 | 4169 | 195 | 152112 |
| examples/array.velo | ok | 7 | 7 | 584 | 24113 | 350 | 187184 |
| examples/array_cross_container.velo | ok | 7 | 8 | 2123 | 83679 | 670 | 240040 |
| examples/array_cross_region.velo | ok | 7 | 7 | 1304 | 50400 | 497 | 218768 |
| examples/array_iteration.velo | ok | 6 | 7 | 337 | 13194 | 327 | 178672 |
| examples/async_await_loop.velo | ok | 6 | 7 | 386 | 13865 | 248 | 183352 |
| examples/async_await_reread.velo | ok | 7 | 7 | 374 | 13349 | 239 | 183248 |
| examples/async_await_scalar.velo | ok | 6 | 7 | 567 | 20801 | 265 | 187528 |
| examples/async_await_string.velo | ok | 6 | 7 | 462 | 17298 | 270 | 196848 |
| examples/async_bare_container.velo | ok | 6 | 7 | 492 | 18841 | 384 | 205384 |
| examples/async_bare_list.velo | ok | 6 | 7 | 487 | 18470 | 298 | 197152 |
| examples/async_bare_struct_containers.velo | ok | 6 | 8 | 850 | 33543 | 432 | 214104 |
| examples/async_file.velo | ok | 6 | 7 | 454 | 18078 | 339 | 260136 |
| examples/async_grandchild_byref_arg.velo | ok | 7 | 7 | 735 | 28105 | 321 | 201024 |
| examples/async_grandchildren.velo | ok | 7 | 7 | 816 | 31130 | 308 | 191704 |
| examples/async_guard.velo | ok | 6 | 7 | 392 | 13382 | 238 | 169512 |
| examples/async_match_collection.velo | ok | 6 | 7 | 272 | 9316 | 292 | 173680 |
| examples/async_math.velo | ok | 7 | 7 | 168 | 5353 | 200 | 156344 |
| examples/async_method.velo | ok | 6 | 7 | 577 | 21951 | 329 | 197136 |
| examples/async_nested_domains.velo | ok | 6 | 7 | 579 | 21306 | 270 | 187536 |
| examples/async_range.velo | ok | 7 | 8 | 179 | 5796 | 200 | 156344 |
| examples/async_struct.velo | ok | 7 | 7 | 261 | 8901 | 215 | 165224 |
| examples/async_struct_boundary.velo | ok | 6 | 6 | 508 | 19180 | 262 | 196888 |
| examples/async_struct_container.velo | ok | 6 | 6 | 529 | 20756 | 394 | 205440 |
| examples/async_struct_dict.velo | ok | 6 | 8 | 590 | 23272 | 378 | 205312 |
| examples/async_struct_graph.velo | ok | 7 | 7 | 649 | 23873 | 329 | 200912 |
| examples/async_struct_list.velo | ok | 7 | 8 | 508 | 20313 | 369 | 205224 |
| examples/async_struct_str.velo | ok | 6 | 7 | 513 | 19469 | 292 | 197048 |
| examples/async_struct_tree.velo | ok | 7 | 7 | 605 | 22927 | 354 | 205112 |
| examples/async_tally.velo | ok | 6 | 7 | 213 | 7470 | 302 | 177872 |
| examples/autograd_basic.velo | ok | 51 | 52 | 452 | 17749 | 341 | 182944 |
| examples/axis_reductions.velo | ok | 7 | 8 | 779 | 33036 | 462 | 196136 |
| examples/binary_trees.velo | ok | 6 | 7 | 214 | 8189 | 218 | 165136 |
| examples/bits.velo | ok | 7 | 7 | 322 | 15021 | 300 | 179176 |
| examples/booleans.velo | ok | 7 | 7 | 109 | 3779 | 192 | 152112 |
| examples/bubblesort.velo | ok | 6 | 7 | 243 | 10104 | 235 | 165120 |
| examples/bytes_basics.velo | ok | 7 | 7 | 439 | 17064 | 323 | 186920 |
| examples/calc_flat.velo | ok | 7 | 8 | 1092 | 47937 | 515 | 204288 |
| examples/chan_bounded.velo | ok | 6 | 7 | 557 | 20298 | 259 | 196360 |
| examples/chan_close.velo | ok | 6 | 7 | 185 | 6191 | 203 | 160920 |
| examples/chan_domain_match.velo | ok | 7 | 8 | 891 | 33158 | 305 | 201424 |
| examples/chan_forwarder.velo | ok | 7 | 7 | 829 | 31466 | 319 | 205840 |
| examples/chan_owner_backpressure.velo | ok | 6 | 6 | 475 | 17201 | 245 | 192112 |
| examples/chan_owner_feeds.velo | ok | 7 | 8 | 461 | 16644 | 257 | 191872 |
| examples/chan_owner_recv.velo | ok | 7 | 6 | 389 | 13625 | 237 | 183032 |
| examples/chan_producer_branches.velo | ok | 6 | 8 | 597 | 22052 | 264 | 196168 |
| examples/chan_recv_byref.velo | ok | 7 | 8 | 653 | 24763 | 303 | 201720 |
| examples/chan_sync_helper.velo | ok | 6 | 7 | 446 | 16086 | 245 | 191872 |
| examples/chan_two_consumers.velo | ok | 7 | 7 | 662 | 24490 | 273 | 196208 |
| examples/channels.velo | ok | 7 | 7 | 590 | 21992 | 263 | 196168 |
| examples/char_result.velo | ok | 6 | 7 | 62 | 1880 | 189 | 151944 |
| examples/chart_page.velo | ok | 26 | 42 | 8320 | 376575 | 1260 | 310400 |
| examples/chart_svg.velo | ok | 26 | 40 | 7889 | 352159 | 1183 | 297456 |
| examples/classifier_serve.velo | ok | 107 | 149 | 30109 | 1417052 | 3785 | 750176 |
| examples/classifier_train.velo | ok | 75 | 95 | 11332 | 587215 | 1681 | 417608 |
| examples/closures.velo | ok | 7 | 8 | 495 | 21769 | 359 | 187240 |
| examples/command_args.velo | ok | 6 | 8 | 149 | 5948 | 271 | 169256 |
| examples/command_dispatch.velo | ok | 7 | 7 | 215 | 7192 | 217 | 165320 |
| examples/compile_reflection.velo | ok | 6 | 7 | 353 | 12450 | 286 | 178456 |
| examples/comprehension_iterables.velo | ok | 6 | 7 | 217 | 8982 | 308 | 173856 |
| examples/comprehensions.velo | ok | 6 | 7 | 222 | 8725 | 281 | 169360 |
| examples/concurrency.velo | ok | 6 | 7 | 301 | 10892 | 225 | 174392 |
| examples/const_generics.velo | ok | 7 | 8 | 185 | 7171 | 300 | 174648 |
| examples/const_tables.velo | ok | 7 | 7 | 242 | 10143 | 338 | 177760 |
| examples/control_flow.velo | ok | 6 | 7 | 81 | 2196 | 192 | 151896 |
| examples/coop_for.velo | ok | 7 | 7 | 87 | 2657 | 195 | 151896 |
| examples/coop_for_list.velo | ok | 6 | 7 | 145 | 5083 | 224 | 161112 |
| examples/coop_index_scan.velo | ok | 7 | 7 | 196 | 6628 | 237 | 165184 |
| examples/coop_loop.velo | ok | 6 | 7 | 87 | 2647 | 185 | 151896 |
| examples/coop_scan.velo | ok | 6 | 7 | 134 | 4392 | 223 | 161032 |
| examples/coop_search.velo | ok | 6 | 7 | 161 | 5314 | 197 | 152064 |
| examples/coop_set.velo | ok | 6 | 7 | 186 | 6602 | 263 | 165184 |
| examples/copy_on_write.velo | ok | 7 | 7 | 462 | 17242 | 278 | 192640 |
| examples/cuda_hello.velo | ok | 11 | 16 | 5181 | 248975 | 741 | 245840 |
| examples/dataflow.velo | ok | 6 | 6 | 424 | 15525 | 249 | 183352 |
| examples/datasets_demo.velo | ok | 11 | 17 | 3400 | 155382 | 863 | 307704 |
| examples/datetime.velo | ok | 9 | 12 | 2938 | 130252 | 542 | 195136 |
| examples/default_args.velo | ok | 7 | 7 | 183 | 8143 | 304 | 174368 |
| examples/deferred_gate.velo | ok | 7 | 7 | 765 | 29333 | 367 | 210352 |
| examples/derive.velo | ok | 7 | 7 | 542 | 21398 | 359 | 187568 |
| examples/derive_iter.velo | ok | 26 | 28 | 2007 | 94853 | 497 | 199648 |
| examples/derive_name.velo | ok | 6 | 7 | 211 | 8564 | 312 | 174216 |
| examples/dict_compare.velo | ok | 7 | 7 | 240 | 9451 | 323 | 173744 |
| examples/dict_int_match.velo | ok | 6 | 6 | 123 | 4220 | 266 | 164960 |
| examples/dict_int_mutate.velo | ok | 6 | 6 | 173 | 6708 | 268 | 169128 |
| examples/dicts.velo | ok | 6 | 7 | 143 | 5211 | 302 | 173464 |
| examples/domain_deadline.velo | ok | 6 | 7 | 677 | 26056 | 346 | 205864 |
| examples/domain_escape_error.velo | ok | 7 | 7 | 1110 | 44403 | 404 | 210440 |
| examples/domain_in_loop.velo | ok | 7 | 7 | 372 | 13516 | 236 | 183360 |
| examples/domain_sleep.velo | ok | 6 | 7 | 384 | 13747 | 241 | 183352 |
| examples/dotted.velo | ok | 7 | 7 | 124 | 4257 | 206 | 156256 |
| examples/double_buffer.velo | ok | 7 | 7 | 798 | 30350 | 386 | 214848 |
| examples/echo_server.velo | ok | 6 | 7 | 1381 | 53692 | 460 | 243432 |
| examples/elementwise_kernels.velo | ok | 20 | 21 | 563 | 25087 | 381 | 191352 |
| examples/entry_fallible_str_faults.velo | ok | 6 | 6 | 284 | 10551 | 324 | 173616 |
| examples/entry_none_result.velo | ok | 6 | 7 | 101 | 3964 | 264 | 169832 |
| examples/enum_main.velo | ok | 7 | 7 | 65 | 1930 | 187 | 151896 |
| examples/enums.velo | ok | 7 | 7 | 76 | 2448 | 182 | 151896 |
| examples/errors.velo | ok | 6 | 7 | 383 | 14461 | 299 | 174152 |
| examples/escape_join.velo | ok | 6 | 7 | 1249 | 48898 | 422 | 214568 |
| examples/expr_tree.velo | ok | 7 | 7 | 351 | 14360 | 214 | 161024 |
| examples/extern_bool.velo | ok | 7 | 6 | 270 | 12022 | 312 | 179224 |
| examples/extern_out.velo | ok | 7 | 7 | 358 | 12345 | 227 | 165568 |
| examples/extern_view.velo | ok | 6 | 7 | 385 | 21305 | 291 | 178984 |
| examples/fallible_generator.velo | ok | 7 | 8 | 758 | 28506 | 283 | 173736 |
| examples/fallible_tuple.velo | ok | 7 | 8 | 1209 | 49054 | 367 | 205144 |
| examples/fanout.velo | ok | 7 | 7 | 382 | 13753 | 237 | 183360 |
| examples/fanout_list.velo | ok | 7 | 8 | 470 | 17323 | 273 | 192392 |
| examples/field_defaults.velo | ok | 6 | 7 | 187 | 6515 | 225 | 161024 |
| examples/flags_enum.velo | ok | 6 | 7 | 88 | 2809 | 188 | 151896 |
| examples/fs_seek.velo | ok | 9 | 10 | 892 | 34741 | 383 | 264568 |
| examples/function_value_tables.velo | ok | 8 | 8 | 829 | 39879 | 436 | 196200 |
| examples/functions.velo | ok | 7 | 6 | 81 | 2567 | 186 | 152072 |
| examples/gather_sum.velo | ok | 6 | 7 | 373 | 13592 | 239 | 183360 |
| examples/generator_tasks.velo | ok | 7 | 7 | 370 | 13113 | 248 | 169512 |
| examples/generic_struct_cross.velo | ok | 7 | 7 | 486 | 18210 | 270 | 196736 |
| examples/generic_struct_graph_cross.velo | ok | 7 | 7 | 569 | 23253 | 325 | 200792 |
| examples/generics.velo | ok | 6 | 7 | 220 | 7492 | 237 | 161016 |
| examples/grad_descent.velo | ok | 63 | 63 | 804 | 35431 | 502 | 196096 |
| examples/grade_book.velo | ok | 7 | 9 | 1487 | 71760 | 606 | 294344 |
| examples/html_cached.velo | ok | 99 | 108 | 7570 | 341961 | 1140 | 415256 |
| examples/html_page.velo | ok | 69 | 130 | 30166 | 1407962 | 3792 | 628792 |
| examples/http_counter.velo | ok | 34 | 77 | 25695 | 1172248 | 3134 | 608448 |
| examples/http_hello.velo | ok | 35 | 68 | 20503 | 933833 | 2538 | 526808 |
| examples/http_parse.velo | ok | 34 | 36 | 3304 | 167063 | 689 | 229312 |
| examples/http_response.velo | ok | 33 | 38 | 6411 | 281246 | 742 | 246912 |
| examples/http_routes.velo | ok | 35 | 76 | 24830 | 1134604 | 3041 | 591440 |
| examples/http_stats.velo | ok | 34 | 79 | 24138 | 1096813 | 2998 | 683912 |
| examples/inline_await.velo | ok | 7 | 7 | 381 | 13940 | 244 | 183360 |
| examples/inventory.velo | ok | 11 | 16 | 3244 | 144443 | 838 | 239728 |
| examples/json_orders.velo | ok | 57 | 117 | 29438 | 1373648 | 3653 | 629288 |
| examples/lambda_in_async.velo | ok | 7 | 8 | 667 | 27192 | 318 | 196912 |
| examples/linked_list.velo | ok | 7 | 7 | 234 | 8410 | 223 | 165168 |
| examples/list_of_sums.velo | ok | 6 | 8 | 811 | 31778 | 379 | 205112 |
| examples/list_str_compare.velo | ok | 7 | 7 | 84 | 3658 | 237 | 161064 |
| examples/lists.velo | ok | 7 | 6 | 145 | 5082 | 219 | 160888 |
| examples/logging_basics.velo | ok | 7 | 8 | 891 | 34610 | 447 | 200568 |
| examples/macro_item.velo | ok | 20 | 20 | 325 | 11622 | 305 | 178336 |
| examples/macro_procedural.velo | ok | 21 | 21 | 118 | 4878 | 293 | 169960 |
| examples/macro_template.velo | ok | 7 | 7 | 145 | 6244 | 304 | 174208 |
| examples/mandelbrot.velo | ok | 6 | 8 | 208 | 8374 | 197 | 160304 |
| examples/match_captures.velo | ok | 6 | 7 | 285 | 9808 | 215 | 160888 |
| examples/match_park.velo | ok | 6 | 6 | 177 | 5644 | 202 | 156256 |
| examples/match_strings.velo | ok | 6 | 7 | 168 | 6684 | 248 | 165144 |
| examples/math.velo | ok | 7 | 8 | 134 | 4591 | 201 | 156312 |
| examples/matmul.velo | ok | 8 | 9 | 1056 | 45061 | 529 | 204256 |
| examples/metal_hello.velo | ok | 9 | 12 | 3353 | 170528 | 637 | 227104 |
| examples/mixed_native.velo | ok | 6 | 7 | 263 | 8609 | 219 | 169336 |
| examples/model_roundtrip.velo | ok | 17 | 20 | 2968 | 141144 | 829 | 303584 |
| examples/multi_generic_struct_cross.velo | ok | 6 | 6 | 535 | 20068 | 282 | 196760 |
| examples/mutable_lists.velo | ok | 6 | 6 | 223 | 8308 | 235 | 165120 |
| examples/named_loop_async.velo | ok | 6 | 7 | 952 | 37491 | 384 | 210456 |
| examples/named_loop_sync.velo | ok | 6 | 7 | 857 | 48781 | 355 | 251032 |
| examples/nested_generic_box.velo | ok | 6 | 7 | 345 | 13826 | 294 | 174096 |
| examples/nested_generics.velo | ok | 6 | 7 | 289 | 10942 | 309 | 177648 |
| examples/nqueens.velo | ok | 7 | 7 | 309 | 11785 | 237 | 173776 |
| examples/one_liners.velo | ok | 6 | 6 | 109 | 3410 | 220 | 160824 |
| examples/opencl_hello.velo | ok | 11 | 17 | 6024 | 296424 | 842 | 267104 |
| examples/operators.velo | ok | 7 | 7 | 143 | 4840 | 193 | 152112 |
| examples/os_sessions.velo | ok | 13 | 16 | 2571 | 105338 | 605 | 307600 |
| examples/parallel_for_capture.velo | ok | 7 | 7 | 466 | 17615 | 282 | 183648 |
| examples/parallel_for_min.velo | ok | 6 | 7 | 410 | 15049 | 265 | 183552 |
| examples/parallel_for_nd.velo | ok | 7 | 7 | 517 | 19509 | 287 | 187896 |
| examples/paths.velo | ok | 9 | 12 | 2275 | 93606 | 564 | 213688 |
| examples/pattern_matching.velo | ok | 7 | 7 | 389 | 12556 | 269 | 165216 |
| examples/poll_loop.velo | ok | 6 | 7 | 143 | 4468 | 193 | 156256 |
| examples/print.velo | ok | 7 | 7 | 408 | 17739 | 422 | 195920 |
| examples/priority.velo | ok | 7 | 8 | 2472 | 94275 | 543 | 236696 |
| examples/protocol_await_result.velo | ok | 7 | 7 | 738 | 28735 | 333 | 201064 |
| examples/protocol_in_async.velo | ok | 6 | 7 | 630 | 23688 | 277 | 192568 |
| examples/protocol_list.velo | ok | 7 | 8 | 335 | 12207 | 243 | 169272 |
| examples/protocol_select.velo | ok | 6 | 8 | 786 | 30421 | 341 | 201016 |
| examples/protocol_spawn_arg.velo | ok | 6 | 6 | 724 | 27898 | 320 | 196800 |
| examples/query_as_demo.velo | ok | 31 | 34 | 1048 | 45240 | 442 | 196488 |
| examples/random.velo | ok | 7 | 8 | 401 | 14689 | 238 | 169232 |
| examples/range.velo | ok | 6 | 6 | 173 | 6564 | 195 | 160352 |
| examples/raw_socket.velo | ok | 6 | 7 | 1702 | 67592 | 507 | 256008 |
| examples/read_input.velo | ok | 6 | 7 | 200 | 8127 | 309 | 201456 |
| examples/refine_narrow.velo | ok | 7 | 7 | 230 | 8641 | 266 | 169184 |
| examples/refine_of.velo | ok | 7 | 7 | 520 | 20577 | 272 | 173632 |
| examples/reflection.velo | ok | 7 | 7 | 87 | 2800 | 206 | 160808 |
| examples/regex.velo | ok | 9 | 10 | 516 | 18964 | 302 | 212480 |
| examples/secrets.velo | ok | 8 | 8 | 452 | 16049 | 213 | 160776 |
| examples/select.velo | ok | 7 | 7 | 460 | 16762 | 250 | 187392 |
| examples/select_multi_byref.velo | ok | 7 | 7 | 598 | 23177 | 346 | 205896 |
| examples/select_multi_byref_loop.velo | ok | 6 | 6 | 607 | 23711 | 345 | 206016 |
| examples/select_typed_cases.velo | ok | 7 | 6 | 674 | 25533 | 285 | 196872 |
| examples/served_counter.velo | ok | 7 | 7 | 808 | 30192 | 409 | 231456 |
| examples/sets.velo | ok | 6 | 7 | 71 | 2397 | 257 | 164976 |
| examples/shapes.velo | ok | 7 | 7 | 295 | 10594 | 232 | 165080 |
| examples/shared_counter.velo | ok | 6 | 7 | 475 | 18635 | 329 | 290240 |
| examples/sim_world.velo | ok | 15 | 18 | 3440 | 143584 | 626 | 304064 |
| examples/sizeof.velo | ok | 7 | 6 | 147 | 4526 | 204 | 160696 |
| examples/socket_accept_if.velo | ok | 7 | 8 | 1391 | 54396 | 460 | 247712 |
| examples/socket_owner_child.velo | ok | 7 | 8 | 1342 | 50665 | 388 | 234544 |
| examples/socket_struct_helper.velo | ok | 7 | 7 | 1105 | 45354 | 482 | 256544 |
| examples/socket_write_after_close.velo | ok | 7 | 7 | 1356 | 52727 | 391 | 238728 |
| examples/sort.velo | ok | 7 | 7 | 746 | 29190 | 316 | 181864 |
| examples/sql_parse_demo.velo | ok | 11 | 16 | 3717 | 191458 | 722 | 238608 |
| examples/sqlite3.velo | ok | 8 | 10 | 1212 | 49345 | 371 | 197072 |
| examples/str_comprehensions.velo | ok | 6 | 7 | 193 | 7979 | 302 | 173768 |
| examples/str_enum.velo | ok | 7 | 7 | 256 | 10227 | 323 | 174448 |
| examples/string_methods.velo | ok | 7 | 7 | 199 | 7255 | 267 | 169288 |
| examples/strings.velo | ok | 6 | 7 | 167 | 5972 | 272 | 173544 |
| examples/struct_invariant.velo | ok | 7 | 9 | 992 | 44219 | 301 | 182112 |
| examples/structs.velo | ok | 7 | 7 | 343 | 12187 | 292 | 174064 |
| examples/subprocess.velo | ok | 12 | 17 | 5333 | 224094 | 877 | 305480 |
| examples/sum_await_result.velo | ok | 6 | 7 | 727 | 27946 | 333 | 201072 |
| examples/sum_in_async.velo | ok | 7 | 6 | 607 | 22002 | 265 | 188184 |
| examples/sum_select.velo | ok | 6 | 7 | 753 | 29018 | 333 | 201016 |
| examples/sum_spawn_arg.velo | ok | 7 | 7 | 796 | 30565 | 335 | 200920 |
| examples/sys.velo | ok | 7 | 7 | 166 | 6060 | 265 | 174376 |
| examples/task_result.velo | ok | 7 | 7 | 493 | 18475 | 288 | 196944 |
| examples/tcp_echo.velo | ok | 6 | 8 | 1358 | 53123 | 465 | 247712 |
| examples/tensor_kernels.velo | ok | 7 | 8 | 901 | 43287 | 585 | 208848 |
| examples/tensor_views.velo | ok | 6 | 7 | 495 | 23650 | 408 | 195336 |
| examples/term_progress.velo | ok | 12 | 15 | 2118 | 93757 | 564 | 227592 |
| examples/text_report.velo | ok | 8 | 9 | 1956 | 85303 | 725 | 225776 |
| examples/text_scan.velo | ok | 6 | 7 | 197 | 7415 | 239 | 169160 |
| examples/tls_echo.velo | ok | 9 | 13 | 3962 | 161605 | 756 | 310816 |
| examples/tls_no_session.velo | ok | 7 | 7 | 684 | 26710 | 345 | 188024 |
| examples/traffic_light.velo | ok | 7 | 7 | 206 | 6613 | 185 | 156336 |
| examples/tui_top.velo | ok | 57 | 108 | 17611 | 873341 | 2126 | 480776 |
| examples/tuples.velo | ok | 6 | 6 | 249 | 8751 | 218 | 169184 |
| examples/types.velo | ok | 6 | 6 | 136 | 4733 | 222 | 160944 |
| examples/valuetask_in_async.velo | ok | 7 | 8 | 635 | 25883 | 260 | 188152 |
| examples/varargs.velo | ok | 7 | 7 | 286 | 11675 | 382 | 190800 |
| examples/write_file.velo | ok | 6 | 7 | 523 | 21215 | 356 | 260056 |
| examples/ws_echo.velo | ok | 58 | 108 | 31365 | 1417168 | 3844 | 708312 |

#### Front-end time per pass

Self time of each front-end phase (`VELO_CHECK_STATS=1`, the fastest of 3 `--why-not-rewind` runs per program), in us, over the programs that checked; a nested phase (a macro's sub-check, an f-string's sub-lex) is counted in its own row, never twice. Raw numbers: `frontend-20261202T052244Z.tsv`.

| Pass | Programs | Sum us | p50 us | p99 us |
|---|---|---|---|---|
| lex | 232 | 204866.7 | 75.6 | 13877.1 |
| parse | 232 | 135472.7 | 369.4 | 4301.6 |
| load | 232 | 25091.5 | 91.6 | 346.9 |
| meta_actions | 232 | 24.8 | 0.1 | 0.3 |
| decls | 232 | 8423.4 | 19.1 | 376.7 |
| synth | 232 | 46350.2 | 55.7 | 4999.8 |
| sigs | 232 | 68074.3 | 89.0 | 5482.6 |
| infer | 232 | 203468.9 | 4.9 | 16027.4 |
| bodies | 232 | 169437.6 | 68.9 | 10160.3 |
| mono | 232 | 6163.2 | 4.0 | 353.5 |
| defer_waits | 232 | 36059.4 | 17.4 | 3396.1 |
| gen_waits | 232 | 105.2 | 0.2 | 3.4 |
| dunder_waits | 232 | 153.3 | 0.2 | 8.3 |
| dunder_readonly | 232 | 3978.0 | 1.4 | 289.2 |
| tls_ctx | 232 | 9833.8 | 3.0 | 772.1 |
| place | 232 | 29135.5 | 12.7 | 2113.8 |
| meta_check | 232 | 464.1 | 0.5 | 20.8 |
| check | 232 | 67443.3 | 44.1 | 5426.8 |
| compile | 8 | 35051.3 | 1591.2 | 8742.8 |
| total | 232 | 1049587.8 | 866.3 | 65886.5 |

#### Front-end budget vs 0.1.3

**FLAG: front-end total (us) grew +41.7% vs the baseline (555797.3 -> 787589.8 over 216 programs; budget 25%).** A flag, not a failure.

#### Delta vs 0.1.3

Baseline: `compiler-20261115T153301Z.tsv`. Cells are baseline -> current. A report, not a gate.

| Key | check_ms | emit_ms | c_bytes | cc_ms | bin_bytes |
|---|---|---|---|---|---|
| examples/ack.velo | 5 -> 6 (+20.0%) | 5 -> 7 (+40.0%) | 2207 -> 2356 (+6.8%) | 93 -> 196 (+110.8%) | 235544 -> 156216 (-33.7%) |
| examples/align.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 21002 -> 21114 (+0.5%) | 168 -> 290 (+72.6%) | 249248 -> 196864 (-21.0%) |
| examples/args_echo.velo | 5 -> 7 (+40.0%) | 5 -> 7 (+40.0%) | 4944 -> 5158 (+4.3%) | 261 -> 279 (+6.9%) | 261200 -> 174360 (-33.2%) |
| examples/arithmetic.velo | 5 -> 6 (+20.0%) | 5 -> 7 (+40.0%) | 4169 -> 4169 (+0.0%) | 98 -> 195 (+99.0%) | 244376 -> 152112 (-37.8%) |
| examples/array.velo | 6 -> 7 (+16.7%) | 6 -> 7 (+16.7%) | 23288 -> 24113 (+3.5%) | 327 -> 350 (+7.0%) | 270448 -> 187184 (-30.8%) |
| examples/array_cross_container.velo | 6 -> 7 (+16.7%) | 8 -> 8 (+0.0%) | 82408 -> 83679 (+1.5%) | 515 -> 670 (+30.1%) | 292248 -> 240040 (-17.9%) |
| examples/array_cross_region.velo | 5 -> 7 (+40.0%) | 6 -> 7 (+16.7%) | 49627 -> 50400 (+1.6%) | 353 -> 497 (+40.8%) | 271248 -> 218768 (-19.3%) |
| examples/array_iteration.velo | 6 -> 6 (+0.0%) | 6 -> 7 (+16.7%) | 12957 -> 13194 (+1.8%) | 295 -> 327 (+10.8%) | 265976 -> 178672 (-32.8%) |
| examples/async_await_loop.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 13968 -> 13865 (-0.7%) | 145 -> 248 (+71.0%) | 244608 -> 183352 (-25.0%) |
| examples/async_await_reread.velo | 5 -> 7 (+40.0%) | 6 -> 7 (+16.7%) | 13452 -> 13349 (-0.8%) | 146 -> 239 (+63.7%) | 244608 -> 183248 (-25.1%) |
| examples/async_await_scalar.velo | 6 -> 6 (+0.0%) | 6 -> 7 (+16.7%) | 20725 -> 20801 (+0.4%) | 159 -> 265 (+66.7%) | 248760 -> 187528 (-24.6%) |
| examples/async_await_string.velo | 5 -> 6 (+20.0%) | 5 -> 7 (+40.0%) | 17186 -> 17298 (+0.7%) | 172 -> 270 (+57.0%) | 248976 -> 196848 (-20.9%) |
| examples/async_bare_container.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 18733 -> 18841 (+0.6%) | 249 -> 384 (+54.2%) | 253568 -> 205384 (-19.0%) |
| examples/async_bare_list.velo | 6 -> 6 (+0.0%) | 6 -> 7 (+16.7%) | 18362 -> 18470 (+0.6%) | 188 -> 298 (+58.5%) | 249104 -> 197152 (-20.9%) |
| examples/async_bare_struct_containers.velo | 5 -> 6 (+20.0%) | 6 -> 8 (+33.3%) | 33155 -> 33543 (+1.2%) | 307 -> 432 (+40.7%) | 266208 -> 214104 (-19.6%) |
| examples/async_file.velo | 5 -> 6 (+20.0%) | 5 -> 7 (+40.0%) | 17396 -> 18078 (+3.9%) | 309 -> 339 (+9.7%) | 273824 -> 260136 (-5.0%) |
| examples/async_grandchild_byref_arg.velo | 5 -> 7 (+40.0%) | 5 -> 7 (+40.0%) | 28118 -> 28105 (-0.0%) | 211 -> 321 (+52.1%) | 253288 -> 201024 (-20.6%) |
| examples/async_grandchildren.velo | 5 -> 7 (+40.0%) | 6 -> 7 (+16.7%) | 31381 -> 31130 (-0.8%) | 199 -> 308 (+54.8%) | 252984 -> 191704 (-24.2%) |
| examples/async_guard.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 12906 -> 13382 (+3.7%) | 137 -> 238 (+73.7%) | 244296 -> 169512 (-30.6%) |
| examples/async_match_collection.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 9313 -> 9316 (+0.0%) | 192 -> 292 (+52.1%) | 248584 -> 173680 (-30.1%) |
| examples/async_math.velo | 6 -> 7 (+16.7%) | 6 -> 7 (+16.7%) | 5268 -> 5353 (+1.6%) | 109 -> 200 (+83.5%) | 239888 -> 156344 (-34.8%) |
| examples/async_method.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 21630 -> 21951 (+1.5%) | 300 -> 329 (+9.7%) | 266072 -> 197136 (-25.9%) |
| examples/async_nested_domains.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 21711 -> 21306 (-1.9%) | 170 -> 270 (+58.8%) | 248720 -> 187536 (-24.6%) |
| examples/async_range.velo | 5 -> 7 (+40.0%) | 6 -> 8 (+33.3%) | 5723 -> 5796 (+1.3%) | 107 -> 200 (+86.9%) | 239888 -> 156344 (-34.8%) |
| examples/async_struct.velo | 6 -> 7 (+16.7%) | 6 -> 7 (+16.7%) | 8698 -> 8901 (+2.3%) | 117 -> 215 (+83.8%) | 240032 -> 165224 (-31.2%) |
| examples/async_struct_boundary.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 19068 -> 19180 (+0.6%) | 170 -> 262 (+54.1%) | 249016 -> 196888 (-20.9%) |
| examples/async_struct_container.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 20654 -> 20756 (+0.5%) | 271 -> 394 (+45.4%) | 257688 -> 205440 (-20.3%) |
| examples/async_struct_dict.velo | 5 -> 6 (+20.0%) | 6 -> 8 (+33.3%) | 23261 -> 23272 (+0.0%) | 273 -> 378 (+38.5%) | 257712 -> 205312 (-20.3%) |
| examples/async_struct_graph.velo | 6 -> 7 (+16.7%) | 6 -> 7 (+16.7%) | 23655 -> 23873 (+0.9%) | 213 -> 329 (+54.5%) | 253360 -> 200912 (-20.7%) |
| examples/async_struct_list.velo | 6 -> 7 (+16.7%) | 6 -> 8 (+33.3%) | 20203 -> 20313 (+0.5%) | 246 -> 369 (+50.0%) | 257440 -> 205224 (-20.3%) |
| examples/async_struct_str.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 19357 -> 19469 (+0.6%) | 180 -> 292 (+62.2%) | 249080 -> 197048 (-20.9%) |
| examples/async_struct_tree.velo | 6 -> 7 (+16.7%) | 6 -> 7 (+16.7%) | 22807 -> 22927 (+0.5%) | 247 -> 354 (+43.3%) | 253352 -> 205112 (-19.0%) |
| examples/async_tally.velo | 5 -> 6 (+20.0%) | 5 -> 7 (+40.0%) | 7206 -> 7470 (+3.7%) | 195 -> 302 (+54.9%) | 248552 -> 177872 (-28.4%) |
| examples/autograd_basic.velo | 61 -> 51 (-16.4%) | 62 -> 52 (-16.1%) | 16826 -> 17749 (+5.5%) | 307 -> 341 (+11.1%) | 266224 -> 182944 (-31.3%) |
| examples/axis_reductions.velo | 5 -> 7 (+40.0%) | 6 -> 8 (+33.3%) | 31969 -> 33036 (+3.3%) | 456 -> 462 (+1.3%) | 287272 -> 196136 (-31.7%) |
| examples/binary_trees.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 8040 -> 8189 (+1.9%) | 115 -> 218 (+89.6%) | 240096 -> 165136 (-31.2%) |
| examples/bits.velo | 6 -> 7 (+16.7%) | 6 -> 7 (+16.7%) | 14603 -> 15021 (+2.9%) | 293 -> 300 (+2.4%) | 270216 -> 179176 (-33.7%) |
| examples/booleans.velo | 5 -> 7 (+40.0%) | 6 -> 7 (+16.7%) | 3775 -> 3779 (+0.1%) | 99 -> 192 (+93.9%) | 235744 -> 152112 (-35.5%) |
| examples/bubblesort.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 10348 -> 10104 (-2.4%) | 137 -> 235 (+71.5%) | 244104 -> 165120 (-32.4%) |
| examples/bytes_basics.velo | 5 -> 7 (+40.0%) | 6 -> 7 (+16.7%) | 16478 -> 17064 (+3.6%) | 327 -> 323 (-1.2%) | 269944 -> 186920 (-30.8%) |
| examples/calc_flat.velo | 6 -> 7 (+16.7%) | 7 -> 8 (+14.3%) | 43256 -> 47937 (+10.8%) | 439 -> 515 (+17.3%) | 282640 -> 204288 (-27.7%) |
| examples/chan_bounded.velo | 6 -> 6 (+0.0%) | 5 -> 7 (+40.0%) | 20315 -> 20298 (-0.1%) | 159 -> 259 (+62.9%) | 248760 -> 196360 (-21.1%) |
| examples/chan_close.velo | 5 -> 6 (+20.0%) | 5 -> 7 (+40.0%) | 6130 -> 6191 (+1.0%) | 108 -> 203 (+88.0%) | 239888 -> 160920 (-32.9%) |
| examples/chan_domain_match.velo | 6 -> 7 (+16.7%) | 6 -> 8 (+33.3%) | 32895 -> 33158 (+0.8%) | 210 -> 305 (+45.2%) | 253640 -> 201424 (-20.6%) |
| examples/chan_forwarder.velo | 6 -> 7 (+16.7%) | 5 -> 7 (+40.0%) | 30711 -> 31466 (+2.5%) | 201 -> 319 (+58.7%) | 253520 -> 205840 (-18.8%) |
| examples/chan_owner_backpressure.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 17314 -> 17201 (-0.7%) | 156 -> 245 (+57.1%) | 248680 -> 192112 (-22.7%) |
| examples/chan_owner_feeds.velo | 6 -> 7 (+16.7%) | 6 -> 8 (+33.3%) | 16765 -> 16644 (-0.7%) | 141 -> 257 (+82.3%) | 248680 -> 191872 (-22.8%) |
| examples/chan_owner_recv.velo | 5 -> 7 (+40.0%) | 6 -> 6 (+0.0%) | 13806 -> 13625 (-1.3%) | 133 -> 237 (+78.2%) | 244256 -> 183032 (-25.1%) |
| examples/chan_producer_branches.velo | 6 -> 6 (+0.0%) | 6 -> 8 (+33.3%) | 22089 -> 22052 (-0.2%) | 167 -> 264 (+58.1%) | 248760 -> 196168 (-21.1%) |
| examples/chan_recv_byref.velo | 5 -> 7 (+40.0%) | 5 -> 8 (+60.0%) | 24340 -> 24763 (+1.7%) | 190 -> 303 (+59.5%) | 249352 -> 201720 (-19.1%) |
| examples/chan_sync_helper.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 16195 -> 16086 (-0.7%) | 152 -> 245 (+61.2%) | 248720 -> 191872 (-22.9%) |
| examples/chan_two_consumers.velo | 5 -> 7 (+40.0%) | 6 -> 7 (+16.7%) | 24523 -> 24490 (-0.1%) | 178 -> 273 (+53.4%) | 248856 -> 196208 (-21.2%) |
| examples/channels.velo | 5 -> 7 (+40.0%) | 5 -> 7 (+40.0%) | 22009 -> 21992 (-0.1%) | 163 -> 263 (+61.3%) | 248856 -> 196168 (-21.2%) |
| examples/char_result.velo | 5 -> 6 (+20.0%) | 5 -> 7 (+40.0%) | 1829 -> 1880 (+2.8%) | 103 -> 189 (+83.5%) | 235504 -> 151944 (-35.5%) |
| examples/chart_page.velo | new | new | new | new | new |
| examples/chart_svg.velo | new | new | new | new | new |
| examples/classifier_serve.velo | 86 -> 107 (+24.4%) | 170 -> 149 (-12.4%) | 1256330 -> 1417052 (+12.8%) | 3486 -> 3785 (+8.6%) | 743320 -> 750176 (+0.9%) |
| examples/classifier_train.velo | 80 -> 75 (-6.2%) | 102 -> 95 (-6.9%) | 546980 -> 587215 (+7.4%) | 1591 -> 1681 (+5.7%) | 432176 -> 417608 (-3.4%) |
| examples/closures.velo | 5 -> 7 (+40.0%) | 6 -> 8 (+33.3%) | 16176 -> 21769 (+34.6%) | 302 -> 359 (+18.9%) | 266048 -> 187240 (-29.6%) |
| examples/command_args.velo | 5 -> 6 (+20.0%) | 5 -> 8 (+60.0%) | 5897 -> 5948 (+0.9%) | 142 -> 271 (+90.8%) | 239920 -> 169256 (-29.5%) |
| examples/command_dispatch.velo | 5 -> 7 (+40.0%) | 6 -> 7 (+16.7%) | 7177 -> 7192 (+0.2%) | 123 -> 217 (+76.4%) | 244224 -> 165320 (-32.3%) |
| examples/compile_reflection.velo | 6 -> 6 (+0.0%) | 6 -> 7 (+16.7%) | 11961 -> 12450 (+4.1%) | 264 -> 286 (+8.3%) | 261432 -> 178456 (-31.7%) |
| examples/comprehension_iterables.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 8581 -> 8982 (+4.7%) | 198 -> 308 (+55.6%) | 248632 -> 173856 (-30.1%) |
| examples/comprehensions.velo | 6 -> 6 (+0.0%) | 6 -> 7 (+16.7%) | 8128 -> 8725 (+7.3%) | 180 -> 281 (+56.1%) | 244344 -> 169360 (-30.7%) |
| examples/concurrency.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 11057 -> 10892 (-1.5%) | 128 -> 225 (+75.8%) | 244208 -> 174392 (-28.6%) |
| examples/const_generics.velo | 6 -> 7 (+16.7%) | 6 -> 8 (+33.3%) | 6947 -> 7171 (+3.2%) | 269 -> 300 (+11.5%) | 261568 -> 174648 (-33.2%) |
| examples/const_tables.velo | 5 -> 7 (+40.0%) | 6 -> 7 (+16.7%) | 9934 -> 10143 (+2.1%) | 252 -> 338 (+34.1%) | 256824 -> 177760 (-30.8%) |
| examples/control_flow.velo | 6 -> 6 (+0.0%) | 6 -> 7 (+16.7%) | 2202 -> 2196 (-0.3%) | 90 -> 192 (+113.3%) | 235592 -> 151896 (-35.5%) |
| examples/coop_for.velo | 6 -> 7 (+16.7%) | 6 -> 7 (+16.7%) | 2657 -> 2657 (+0.0%) | 93 -> 195 (+109.7%) | 235504 -> 151896 (-35.5%) |
| examples/coop_for_list.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 4967 -> 5083 (+2.3%) | 106 -> 224 (+111.3%) | 235832 -> 161112 (-31.7%) |
| examples/coop_index_scan.velo | 6 -> 7 (+16.7%) | 6 -> 7 (+16.7%) | 6399 -> 6628 (+3.6%) | 126 -> 237 (+88.1%) | 240112 -> 165184 (-31.2%) |
| examples/coop_loop.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 2647 -> 2647 (+0.0%) | 88 -> 185 (+110.2%) | 235504 -> 151896 (-35.5%) |
| examples/coop_scan.velo | 5 -> 6 (+20.0%) | 5 -> 7 (+40.0%) | 4341 -> 4392 (+1.2%) | 110 -> 223 (+102.7%) | 235848 -> 161032 (-31.7%) |
| examples/coop_search.velo | 6 -> 6 (+0.0%) | 6 -> 7 (+16.7%) | 5346 -> 5314 (-0.6%) | 99 -> 197 (+99.0%) | 235696 -> 152064 (-35.5%) |
| examples/coop_set.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 6571 -> 6602 (+0.5%) | 159 -> 263 (+65.4%) | 244304 -> 165184 (-32.4%) |
| examples/copy_on_write.velo | 5 -> 7 (+40.0%) | 6 -> 7 (+16.7%) | 17225 -> 17242 (+0.1%) | 171 -> 278 (+62.6%) | 249040 -> 192640 (-22.6%) |
| examples/cuda_hello.velo | 9 -> 11 (+22.2%) | 12 -> 16 (+33.3%) | 206849 -> 248975 (+20.4%) | 654 -> 741 (+13.3%) | 318984 -> 245840 (-22.9%) |
| examples/dataflow.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 15600 -> 15525 (-0.5%) | 153 -> 249 (+62.7%) | 248680 -> 183352 (-26.3%) |
| examples/datasets_demo.velo | 9 -> 11 (+22.2%) | 14 -> 17 (+21.4%) | 141423 -> 155382 (+9.9%) | 807 -> 863 (+6.9%) | 330416 -> 307704 (-6.9%) |
| examples/datetime.velo | 7 -> 9 (+28.6%) | 9 -> 12 (+33.3%) | 104774 -> 130252 (+24.3%) | 447 -> 542 (+21.3%) | 291840 -> 195136 (-33.1%) |
| examples/default_args.velo | 6 -> 7 (+16.7%) | 6 -> 7 (+16.7%) | 7893 -> 8143 (+3.2%) | 300 -> 304 (+1.3%) | 265408 -> 174368 (-34.3%) |
| examples/deferred_gate.velo | 5 -> 7 (+40.0%) | 6 -> 7 (+16.7%) | 28901 -> 29333 (+1.5%) | 332 -> 367 (+10.5%) | 274888 -> 210352 (-23.5%) |
| examples/derive.velo | 6 -> 7 (+16.7%) | 6 -> 7 (+16.7%) | 20278 -> 21398 (+5.5%) | 327 -> 359 (+9.8%) | 270504 -> 187568 (-30.7%) |
| examples/derive_iter.velo | 23 -> 26 (+13.0%) | 25 -> 28 (+12.0%) | 90372 -> 94853 (+5.0%) | 457 -> 497 (+8.8%) | 286816 -> 199648 (-30.4%) |
| examples/derive_name.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 8378 -> 8564 (+2.2%) | 299 -> 312 (+4.3%) | 261120 -> 174216 (-33.3%) |
| examples/dict_compare.velo | 5 -> 7 (+40.0%) | 6 -> 7 (+16.7%) | 8708 -> 9451 (+8.5%) | 216 -> 323 (+49.5%) | 252888 -> 173744 (-31.3%) |
| examples/dict_int_match.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 4169 -> 4220 (+1.2%) | 159 -> 266 (+67.3%) | 239968 -> 164960 (-31.3%) |
| examples/dict_int_mutate.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 6693 -> 6708 (+0.2%) | 171 -> 268 (+56.7%) | 244248 -> 169128 (-30.8%) |
| examples/dicts.velo | 6 -> 6 (+0.0%) | 5 -> 7 (+40.0%) | 5176 -> 5211 (+0.7%) | 179 -> 302 (+68.7%) | 248480 -> 173464 (-30.2%) |
| examples/domain_deadline.velo | 6 -> 6 (+0.0%) | 5 -> 7 (+40.0%) | 25755 -> 26056 (+1.2%) | 326 -> 346 (+6.1%) | 274648 -> 205864 (-25.0%) |
| examples/domain_escape_error.velo | 5 -> 7 (+40.0%) | 6 -> 7 (+16.7%) | 43984 -> 44403 (+1.0%) | 384 -> 404 (+5.2%) | 278944 -> 210440 (-24.6%) |
| examples/domain_in_loop.velo | 6 -> 7 (+16.7%) | 6 -> 7 (+16.7%) | 13597 -> 13516 (-0.6%) | 146 -> 236 (+61.6%) | 244624 -> 183360 (-25.0%) |
| examples/domain_sleep.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 13836 -> 13747 (-0.6%) | 141 -> 241 (+70.9%) | 244624 -> 183352 (-25.0%) |
| examples/dotted.velo | 6 -> 7 (+16.7%) | 6 -> 7 (+16.7%) | 4286 -> 4257 (-0.7%) | 106 -> 206 (+94.3%) | 240000 -> 156256 (-34.9%) |
| examples/double_buffer.velo | 6 -> 7 (+16.7%) | 7 -> 7 (+0.0%) | 30071 -> 30350 (+0.9%) | 359 -> 386 (+7.5%) | 278792 -> 214848 (-22.9%) |
| examples/echo_server.velo | 6 -> 6 (+0.0%) | 6 -> 7 (+16.7%) | 52706 -> 53692 (+1.9%) | 426 -> 460 (+8.0%) | 307048 -> 243432 (-20.7%) |
| examples/elementwise_kernels.velo | 19 -> 20 (+5.3%) | 19 -> 21 (+10.5%) | 24669 -> 25087 (+1.7%) | 358 -> 381 (+6.4%) | 274712 -> 191352 (-30.3%) |
| examples/entry_fallible_str_faults.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 9990 -> 10551 (+5.6%) | 289 -> 324 (+12.1%) | 265400 -> 173616 (-34.6%) |
| examples/entry_none_result.velo | 5 -> 6 (+20.0%) | 5 -> 7 (+40.0%) | 3762 -> 3964 (+5.4%) | 241 -> 264 (+9.5%) | 260976 -> 169832 (-34.9%) |
| examples/enum_main.velo | 5 -> 7 (+40.0%) | 5 -> 7 (+40.0%) | 1934 -> 1930 (-0.2%) | 89 -> 187 (+110.1%) | 235544 -> 151896 (-35.5%) |
| examples/enums.velo | 6 -> 7 (+16.7%) | 6 -> 7 (+16.7%) | 2456 -> 2448 (-0.3%) | 91 -> 182 (+100.0%) | 235552 -> 151896 (-35.5%) |
| examples/errors.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 13356 -> 14461 (+8.3%) | 266 -> 299 (+12.4%) | 261240 -> 174152 (-33.3%) |
| examples/escape_join.velo | 6 -> 6 (+0.0%) | 6 -> 7 (+16.7%) | 48405 -> 48898 (+1.0%) | 389 -> 422 (+8.5%) | 279064 -> 214568 (-23.1%) |
| examples/expr_tree.velo | 5 -> 7 (+40.0%) | 6 -> 7 (+16.7%) | 14149 -> 14360 (+1.5%) | 131 -> 214 (+63.4%) | 239880 -> 161024 (-32.9%) |
| examples/extern_bool.velo | 6 -> 7 (+16.7%) | 6 -> 6 (+0.0%) | 5908 -> 12022 (+103.5%) | 268 -> 312 (+16.4%) | 261416 -> 179224 (-31.4%) |
| examples/extern_out.velo | 6 -> 7 (+16.7%) | 6 -> 7 (+16.7%) | 10886 -> 12345 (+13.4%) | 117 -> 227 (+94.0%) | 240064 -> 165568 (-31.0%) |
| examples/extern_view.velo | 5 -> 6 (+20.0%) | 5 -> 7 (+40.0%) | 20820 -> 21305 (+2.3%) | 271 -> 291 (+7.4%) | 261552 -> 178984 (-31.6%) |
| examples/fallible_generator.velo | 5 -> 7 (+40.0%) | 6 -> 8 (+33.3%) | 27784 -> 28506 (+2.6%) | 172 -> 283 (+64.5%) | 248616 -> 173736 (-30.1%) |
| examples/fallible_tuple.velo | 6 -> 7 (+16.7%) | 6 -> 8 (+33.3%) | 46628 -> 49054 (+5.2%) | 243 -> 367 (+51.0%) | 257496 -> 205144 (-20.3%) |
| examples/fanout.velo | 6 -> 7 (+16.7%) | 6 -> 7 (+16.7%) | 13838 -> 13753 (-0.6%) | 147 -> 237 (+61.2%) | 244624 -> 183360 (-25.0%) |
| examples/fanout_list.velo | 6 -> 7 (+16.7%) | 5 -> 8 (+60.0%) | 17310 -> 17323 (+0.1%) | 162 -> 273 (+68.5%) | 249048 -> 192392 (-22.7%) |
| examples/field_defaults.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 6484 -> 6515 (+0.5%) | 119 -> 225 (+89.1%) | 244160 -> 161024 (-34.0%) |
| examples/flags_enum.velo | 6 -> 6 (+0.0%) | 6 -> 7 (+16.7%) | 2811 -> 2809 (-0.1%) | 97 -> 188 (+93.8%) | 235552 -> 151896 (-35.5%) |
| examples/fs_seek.velo | new | new | new | new | new |
| examples/function_value_tables.velo | 6 -> 8 (+33.3%) | 6 -> 8 (+33.3%) | 39217 -> 39879 (+1.7%) | 386 -> 436 (+13.0%) | 275040 -> 196200 (-28.7%) |
| examples/functions.velo | 5 -> 7 (+40.0%) | 5 -> 6 (+20.0%) | 2279 -> 2567 (+12.6%) | 112 -> 186 (+66.1%) | 235616 -> 152072 (-35.5%) |
| examples/gather_sum.velo | 6 -> 6 (+0.0%) | 6 -> 7 (+16.7%) | 13673 -> 13592 (-0.6%) | 147 -> 239 (+62.6%) | 244624 -> 183360 (-25.0%) |
| examples/generator_tasks.velo | 5 -> 7 (+40.0%) | 6 -> 7 (+16.7%) | 13013 -> 13113 (+0.8%) | 140 -> 248 (+77.1%) | 244336 -> 169512 (-30.6%) |
| examples/generic_struct_cross.velo | 5 -> 7 (+40.0%) | 6 -> 7 (+16.7%) | 18191 -> 18210 (+0.1%) | 167 -> 270 (+61.7%) | 249008 -> 196736 (-21.0%) |
| examples/generic_struct_graph_cross.velo | 5 -> 7 (+40.0%) | 6 -> 7 (+16.7%) | 23238 -> 23253 (+0.1%) | 230 -> 325 (+41.3%) | 253384 -> 200792 (-20.8%) |
| examples/generics.velo | 6 -> 6 (+0.0%) | 6 -> 7 (+16.7%) | 7461 -> 7492 (+0.4%) | 130 -> 237 (+82.3%) | 244224 -> 161016 (-34.1%) |
| examples/grad_descent.velo | 66 -> 63 (-4.5%) | 65 -> 63 (-3.1%) | 34151 -> 35431 (+3.7%) | 467 -> 502 (+7.5%) | 287712 -> 196096 (-31.8%) |
| examples/grade_book.velo | new | new | new | new | new |
| examples/html_cached.velo | new | new | new | new | new |
| examples/html_page.velo | new | new | new | new | new |
| examples/http_counter.velo | 27 -> 34 (+25.9%) | 92 -> 77 (-16.3%) | 1039104 -> 1172248 (+12.8%) | 2828 -> 3134 (+10.8%) | 631072 -> 608448 (-3.6%) |
| examples/http_hello.velo | 27 -> 35 (+29.6%) | 73 -> 68 (-6.8%) | 805201 -> 933833 (+16.0%) | 2203 -> 2538 (+15.2%) | 554272 -> 526808 (-5.0%) |
| examples/http_parse.velo | 25 -> 34 (+36.0%) | 29 -> 36 (+24.1%) | 140523 -> 167063 (+18.9%) | 652 -> 689 (+5.7%) | 311728 -> 229312 (-26.4%) |
| examples/http_response.velo | 26 -> 33 (+26.9%) | 31 -> 38 (+22.6%) | 210849 -> 281246 (+33.4%) | 706 -> 742 (+5.1%) | 339120 -> 246912 (-27.2%) |
| examples/http_routes.velo | 28 -> 35 (+25.0%) | 94 -> 76 (-19.1%) | 1002709 -> 1134604 (+13.2%) | 2762 -> 3041 (+10.1%) | 618600 -> 591440 (-4.4%) |
| examples/http_stats.velo | 37 -> 34 (-8.1%) | 99 -> 79 (-20.2%) | 965418 -> 1096813 (+13.6%) | 2663 -> 2998 (+12.6%) | 779880 -> 683912 (-12.3%) |
| examples/inline_await.velo | 5 -> 7 (+40.0%) | 6 -> 7 (+16.7%) | 14021 -> 13940 (-0.6%) | 140 -> 244 (+74.3%) | 244624 -> 183360 (-25.0%) |
| examples/inventory.velo | new | new | new | new | new |
| examples/json_orders.velo | new | new | new | new | new |
| examples/lambda_in_async.velo | 5 -> 7 (+40.0%) | 6 -> 8 (+33.3%) | 27160 -> 27192 (+0.1%) | 203 -> 318 (+56.7%) | 253512 -> 196912 (-22.3%) |
| examples/linked_list.velo | 5 -> 7 (+40.0%) | 5 -> 7 (+40.0%) | 8026 -> 8410 (+4.8%) | 110 -> 223 (+102.7%) | 240000 -> 165168 (-31.2%) |
| examples/list_of_sums.velo | 6 -> 6 (+0.0%) | 6 -> 8 (+33.3%) | 31512 -> 31778 (+0.8%) | 255 -> 379 (+48.6%) | 257432 -> 205112 (-20.3%) |
| examples/list_str_compare.velo | 6 -> 7 (+16.7%) | 6 -> 7 (+16.7%) | 3607 -> 3658 (+1.4%) | 157 -> 237 (+51.0%) | 239920 -> 161064 (-32.9%) |
| examples/lists.velo | 5 -> 7 (+40.0%) | 6 -> 6 (+0.0%) | 5055 -> 5082 (+0.5%) | 118 -> 219 (+85.6%) | 240048 -> 160888 (-33.0%) |
| examples/logging_basics.velo | new | new | new | new | new |
| examples/macro_item.velo | 17 -> 20 (+17.6%) | 18 -> 20 (+11.1%) | 11444 -> 11622 (+1.6%) | 285 -> 305 (+7.0%) | 261456 -> 178336 (-31.8%) |
| examples/macro_procedural.velo | 17 -> 21 (+23.5%) | 18 -> 21 (+16.7%) | 4676 -> 4878 (+4.3%) | 254 -> 293 (+15.4%) | 261104 -> 169960 (-34.9%) |
| examples/macro_template.velo | 6 -> 7 (+16.7%) | 5 -> 7 (+40.0%) | 6018 -> 6244 (+3.8%) | 267 -> 304 (+13.9%) | 261208 -> 174208 (-33.3%) |
| examples/mandelbrot.velo | 5 -> 6 (+20.0%) | 6 -> 8 (+33.3%) | 8397 -> 8374 (-0.3%) | 107 -> 197 (+84.1%) | 235744 -> 160304 (-32.0%) |
| examples/match_captures.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 9757 -> 9808 (+0.5%) | 122 -> 215 (+76.2%) | 235832 -> 160888 (-31.8%) |
| examples/match_park.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 5680 -> 5644 (-0.6%) | 98 -> 202 (+106.1%) | 235696 -> 156256 (-33.7%) |
| examples/match_strings.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 6633 -> 6684 (+0.8%) | 151 -> 248 (+64.2%) | 239936 -> 165144 (-31.2%) |
| examples/math.velo | 6 -> 7 (+16.7%) | 6 -> 8 (+33.3%) | 4623 -> 4591 (-0.7%) | 108 -> 201 (+86.1%) | 240000 -> 156312 (-34.9%) |
| examples/matmul.velo | 7 -> 8 (+14.3%) | 7 -> 9 (+28.6%) | 43523 -> 45061 (+3.5%) | 439 -> 529 (+20.5%) | 287672 -> 204256 (-29.0%) |
| examples/metal_hello.velo | new | new | new | new | new |
| examples/mixed_native.velo | 6 -> 6 (+0.0%) | 6 -> 7 (+16.7%) | 8590 -> 8609 (+0.2%) | 127 -> 219 (+72.4%) | 240072 -> 169336 (-29.5%) |
| examples/model_roundtrip.velo | 13 -> 17 (+30.8%) | 17 -> 20 (+17.6%) | 136438 -> 141144 (+3.4%) | 791 -> 829 (+4.8%) | 322096 -> 303584 (-5.7%) |
| examples/multi_generic_struct_cross.velo | 5 -> 6 (+20.0%) | 5 -> 6 (+20.0%) | 20053 -> 20068 (+0.1%) | 174 -> 282 (+62.1%) | 249016 -> 196760 (-21.0%) |
| examples/mutable_lists.velo | 5 -> 6 (+20.0%) | 5 -> 6 (+20.0%) | 8229 -> 8308 (+1.0%) | 110 -> 235 (+113.6%) | 244104 -> 165120 (-32.4%) |
| examples/named_loop_async.velo | 6 -> 6 (+0.0%) | 6 -> 7 (+16.7%) | 37265 -> 37491 (+0.6%) | 364 -> 384 (+5.5%) | 279040 -> 210456 (-24.6%) |
| examples/named_loop_sync.velo | 6 -> 6 (+0.0%) | 6 -> 7 (+16.7%) | 47465 -> 48781 (+2.8%) | 338 -> 355 (+5.0%) | 274232 -> 251032 (-8.5%) |
| examples/nested_generic_box.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 13636 -> 13826 (+1.4%) | 269 -> 294 (+9.3%) | 261408 -> 174096 (-33.4%) |
| examples/nested_generics.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 10641 -> 10942 (+2.8%) | 194 -> 309 (+59.3%) | 248520 -> 177648 (-28.5%) |
| examples/nqueens.velo | 5 -> 7 (+40.0%) | 6 -> 7 (+16.7%) | 11153 -> 11785 (+5.7%) | 134 -> 237 (+76.9%) | 244184 -> 173776 (-28.8%) |
| examples/one_liners.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 3365 -> 3410 (+1.3%) | 101 -> 220 (+117.8%) | 235768 -> 160824 (-31.8%) |
| examples/opencl_hello.velo | new | new | new | new | new |
| examples/operators.velo | 5 -> 7 (+40.0%) | 5 -> 7 (+40.0%) | 4868 -> 4840 (-0.6%) | 102 -> 193 (+89.2%) | 235744 -> 152112 (-35.5%) |
| examples/os_sessions.velo | new | new | new | new | new |
| examples/parallel_for_capture.velo | 5 -> 7 (+40.0%) | 6 -> 7 (+16.7%) | 17484 -> 17615 (+0.7%) | 163 -> 282 (+73.0%) | 244904 -> 183648 (-25.0%) |
| examples/parallel_for_min.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 14975 -> 15049 (+0.5%) | 152 -> 265 (+74.3%) | 244848 -> 183552 (-25.0%) |
| examples/parallel_for_nd.velo | 6 -> 7 (+16.7%) | 6 -> 7 (+16.7%) | 19304 -> 19509 (+1.1%) | 186 -> 287 (+54.3%) | 249136 -> 187896 (-24.6%) |
| examples/paths.velo | 7 -> 9 (+28.6%) | 10 -> 12 (+20.0%) | 90574 -> 93606 (+3.3%) | 590 -> 564 (-4.4%) | 304472 -> 213688 (-29.8%) |
| examples/pattern_matching.velo | 6 -> 7 (+16.7%) | 6 -> 7 (+16.7%) | 12507 -> 12556 (+0.4%) | 145 -> 269 (+85.5%) | 240232 -> 165216 (-31.2%) |
| examples/poll_loop.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 4488 -> 4468 (-0.4%) | 99 -> 193 (+94.9%) | 235696 -> 156256 (-33.7%) |
| examples/print.velo | 5 -> 7 (+40.0%) | 5 -> 7 (+40.0%) | 17493 -> 17739 (+1.4%) | 402 -> 422 (+5.0%) | 278904 -> 195920 (-29.8%) |
| examples/priority.velo | 6 -> 7 (+16.7%) | 7 -> 8 (+14.3%) | 92950 -> 94275 (+1.4%) | 520 -> 543 (+4.4%) | 305312 -> 236696 (-22.5%) |
| examples/protocol_await_result.velo | 5 -> 7 (+40.0%) | 5 -> 7 (+40.0%) | 28699 -> 28735 (+0.1%) | 217 -> 333 (+53.5%) | 253344 -> 201064 (-20.6%) |
| examples/protocol_in_async.velo | 6 -> 6 (+0.0%) | 6 -> 7 (+16.7%) | 23619 -> 23688 (+0.3%) | 166 -> 277 (+66.9%) | 249176 -> 192568 (-22.7%) |
| examples/protocol_list.velo | 6 -> 7 (+16.7%) | 6 -> 8 (+33.3%) | 12022 -> 12207 (+1.5%) | 129 -> 243 (+88.4%) | 244248 -> 169272 (-30.7%) |
| examples/protocol_select.velo | 6 -> 6 (+0.0%) | 5 -> 8 (+60.0%) | 30164 -> 30421 (+0.9%) | 219 -> 341 (+55.7%) | 253344 -> 201016 (-20.7%) |
| examples/protocol_spawn_arg.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 27858 -> 27898 (+0.1%) | 212 -> 320 (+50.9%) | 253344 -> 196800 (-22.3%) |
| examples/query_as_demo.velo | 27 -> 31 (+14.8%) | 28 -> 34 (+21.4%) | 47538 -> 45240 (-4.8%) | 419 -> 442 (+5.5%) | 287480 -> 196488 (-31.7%) |
| examples/random.velo | 6 -> 7 (+16.7%) | 6 -> 8 (+33.3%) | 14233 -> 14689 (+3.2%) | 137 -> 238 (+73.7%) | 244384 -> 169232 (-30.8%) |
| examples/range.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 6610 -> 6564 (-0.7%) | 104 -> 195 (+87.5%) | 239888 -> 160352 (-33.2%) |
| examples/raw_socket.velo | 6 -> 6 (+0.0%) | 6 -> 7 (+16.7%) | 65940 -> 67592 (+2.5%) | 446 -> 507 (+13.7%) | 311248 -> 256008 (-17.7%) |
| examples/read_input.velo | 5 -> 6 (+20.0%) | 5 -> 7 (+40.0%) | 7932 -> 8127 (+2.5%) | 283 -> 309 (+9.2%) | 269640 -> 201456 (-25.3%) |
| examples/refine_narrow.velo | 6 -> 7 (+16.7%) | 5 -> 7 (+40.0%) | 8592 -> 8641 (+0.6%) | 145 -> 266 (+83.4%) | 239960 -> 169184 (-29.5%) |
| examples/refine_of.velo | 6 -> 7 (+16.7%) | 6 -> 7 (+16.7%) | 19418 -> 20577 (+6.0%) | 158 -> 272 (+72.2%) | 248536 -> 173632 (-30.1%) |
| examples/reflection.velo | 6 -> 7 (+16.7%) | 6 -> 7 (+16.7%) | 2749 -> 2800 (+1.9%) | 102 -> 206 (+102.0%) | 235784 -> 160808 (-31.8%) |
| examples/regex.velo | 6 -> 9 (+50.0%) | 7 -> 10 (+42.9%) | 14769 -> 18964 (+28.4%) | 188 -> 302 (+60.6%) | 291424 -> 212480 (-27.1%) |
| examples/secrets.velo | 5 -> 8 (+60.0%) | 7 -> 8 (+14.3%) | 15998 -> 16049 (+0.3%) | 123 -> 213 (+73.2%) | 240536 -> 160776 (-33.2%) |
| examples/select.velo | 6 -> 7 (+16.7%) | 6 -> 7 (+16.7%) | 16739 -> 16762 (+0.1%) | 153 -> 250 (+63.4%) | 248672 -> 187392 (-24.6%) |
| examples/select_multi_byref.velo | 5 -> 7 (+40.0%) | 6 -> 7 (+16.7%) | 23017 -> 23177 (+0.7%) | 327 -> 346 (+5.8%) | 270152 -> 205896 (-23.8%) |
| examples/select_multi_byref_loop.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 23535 -> 23711 (+0.7%) | 340 -> 345 (+1.5%) | 270320 -> 206016 (-23.8%) |
| examples/select_typed_cases.velo | 6 -> 7 (+16.7%) | 6 -> 6 (+0.0%) | 25175 -> 25533 (+1.4%) | 205 -> 285 (+39.0%) | 253264 -> 196872 (-22.3%) |
| examples/served_counter.velo | new | new | new | new | new |
| examples/sets.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 2346 -> 2397 (+2.2%) | 148 -> 257 (+73.6%) | 240024 -> 164976 (-31.3%) |
| examples/shapes.velo | 6 -> 7 (+16.7%) | 6 -> 7 (+16.7%) | 10526 -> 10594 (+0.6%) | 118 -> 232 (+96.6%) | 240120 -> 165080 (-31.3%) |
| examples/shared_counter.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 18344 -> 18635 (+1.6%) | 306 -> 329 (+7.5%) | 402824 -> 290240 (-27.9%) |
| examples/sim_world.velo | new | new | new | new | new |
| examples/sizeof.velo | 5 -> 7 (+40.0%) | 6 -> 6 (+0.0%) | 4475 -> 4526 (+1.1%) | 105 -> 204 (+94.3%) | 235648 -> 160696 (-31.8%) |
| examples/socket_accept_if.velo | 6 -> 7 (+16.7%) | 6 -> 8 (+33.3%) | 53321 -> 54396 (+2.0%) | 427 -> 460 (+7.7%) | 307048 -> 247712 (-19.3%) |
| examples/socket_owner_child.velo | 6 -> 7 (+16.7%) | 7 -> 8 (+14.3%) | 50202 -> 50665 (+0.9%) | 269 -> 388 (+44.2%) | 281848 -> 234544 (-16.8%) |
| examples/socket_struct_helper.velo | 5 -> 7 (+40.0%) | 5 -> 7 (+40.0%) | 43700 -> 45354 (+3.8%) | 440 -> 482 (+9.5%) | 311712 -> 256544 (-17.7%) |
| examples/socket_write_after_close.velo | 6 -> 7 (+16.7%) | 7 -> 7 (+0.0%) | 51563 -> 52727 (+2.3%) | 268 -> 391 (+45.9%) | 281800 -> 238728 (-15.3%) |
| examples/sort.velo | 6 -> 7 (+16.7%) | 7 -> 7 (+0.0%) | 29929 -> 29190 (-2.5%) | 211 -> 316 (+49.8%) | 252752 -> 181864 (-28.0%) |
| examples/sql_parse_demo.velo | 10 -> 11 (+10.0%) | 14 -> 16 (+14.3%) | 188321 -> 191458 (+1.7%) | 715 -> 722 (+1.0%) | 330568 -> 238608 (-27.8%) |
| examples/sqlite3.velo | 6 -> 8 (+33.3%) | 8 -> 10 (+25.0%) | 35823 -> 49345 (+37.7%) | 209 -> 371 (+77.5%) | 253608 -> 197072 (-22.3%) |
| examples/str_comprehensions.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 7560 -> 7979 (+5.5%) | 186 -> 302 (+62.4%) | 248720 -> 173768 (-30.1%) |
| examples/str_enum.velo | 5 -> 7 (+40.0%) | 6 -> 7 (+16.7%) | 10015 -> 10227 (+2.1%) | 305 -> 323 (+5.9%) | 265448 -> 174448 (-34.3%) |
| examples/string_methods.velo | 6 -> 7 (+16.7%) | 6 -> 7 (+16.7%) | 7248 -> 7255 (+0.1%) | 172 -> 267 (+55.2%) | 248296 -> 169288 (-31.8%) |
| examples/strings.velo | 5 -> 6 (+20.0%) | 5 -> 7 (+40.0%) | 5945 -> 5972 (+0.5%) | 155 -> 272 (+75.5%) | 244384 -> 173544 (-29.0%) |
| examples/struct_invariant.velo | 6 -> 7 (+16.7%) | 7 -> 9 (+28.6%) | 40575 -> 44219 (+9.0%) | 219 -> 301 (+37.4%) | 252936 -> 182112 (-28.0%) |
| examples/structs.velo | 6 -> 7 (+16.7%) | 6 -> 7 (+16.7%) | 11525 -> 12187 (+5.7%) | 265 -> 292 (+10.2%) | 261232 -> 174064 (-33.4%) |
| examples/subprocess.velo | new | new | new | new | new |
| examples/sum_await_result.velo | 6 -> 6 (+0.0%) | 6 -> 7 (+16.7%) | 27943 -> 27946 (+0.0%) | 221 -> 333 (+50.7%) | 253248 -> 201072 (-20.6%) |
| examples/sum_in_async.velo | 6 -> 7 (+16.7%) | 6 -> 6 (+0.0%) | 22007 -> 22002 (-0.0%) | 159 -> 265 (+66.7%) | 248960 -> 188184 (-24.4%) |
| examples/sum_select.velo | 6 -> 6 (+0.0%) | 6 -> 7 (+16.7%) | 28895 -> 29018 (+0.4%) | 222 -> 333 (+50.0%) | 253248 -> 201016 (-20.6%) |
| examples/sum_spawn_arg.velo | 6 -> 7 (+16.7%) | 6 -> 7 (+16.7%) | 30572 -> 30565 (-0.0%) | 223 -> 335 (+50.2%) | 253288 -> 200920 (-20.7%) |
| examples/sys.velo | 6 -> 7 (+16.7%) | 6 -> 7 (+16.7%) | 5616 -> 6060 (+7.9%) | 146 -> 265 (+81.5%) | 240168 -> 174376 (-27.4%) |
| examples/task_result.velo | 6 -> 7 (+16.7%) | 6 -> 7 (+16.7%) | 19019 -> 18475 (-2.9%) | 178 -> 288 (+61.8%) | 249048 -> 196944 (-20.9%) |
| examples/tcp_echo.velo | 6 -> 6 (+0.0%) | 7 -> 8 (+14.3%) | 52133 -> 53123 (+1.9%) | 429 -> 465 (+8.4%) | 307048 -> 247712 (-19.3%) |
| examples/tensor_kernels.velo | 6 -> 7 (+16.7%) | 7 -> 8 (+14.3%) | 41194 -> 43287 (+5.1%) | 527 -> 585 (+11.0%) | 296360 -> 208848 (-29.5%) |
| examples/tensor_views.velo | 6 -> 6 (+0.0%) | 6 -> 7 (+16.7%) | 23193 -> 23650 (+2.0%) | 371 -> 408 (+10.0%) | 274520 -> 195336 (-28.8%) |
| examples/term_progress.velo | 8 -> 12 (+50.0%) | 10 -> 15 (+50.0%) | 68151 -> 93757 (+37.6%) | 541 -> 564 (+4.3%) | 348072 -> 227592 (-34.6%) |
| examples/text_report.velo | new | new | new | new | new |
| examples/text_scan.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 7424 -> 7415 (-0.1%) | 130 -> 239 (+83.8%) | 244120 -> 169160 (-30.7%) |
| examples/tls_echo.velo | 7 -> 9 (+28.6%) | 10 -> 13 (+30.0%) | 154439 -> 161605 (+4.6%) | 722 -> 756 (+4.7%) | 366272 -> 310816 (-15.1%) |
| examples/tls_no_session.velo | 6 -> 7 (+16.7%) | 6 -> 7 (+16.7%) | 25372 -> 26710 (+5.3%) | 313 -> 345 (+10.2%) | 285720 -> 188024 (-34.2%) |
| examples/traffic_light.velo | 5 -> 7 (+40.0%) | 6 -> 7 (+16.7%) | 6653 -> 6613 (-0.6%) | 102 -> 185 (+81.4%) | 239880 -> 156336 (-34.8%) |
| examples/tui_top.velo | 29 -> 57 (+96.6%) | 110 -> 108 (-1.8%) | 772654 -> 873341 (+13.0%) | 1888 -> 2126 (+12.6%) | 566152 -> 480776 (-15.1%) |
| examples/tuples.velo | 5 -> 6 (+20.0%) | 5 -> 6 (+20.0%) | 8423 -> 8751 (+3.9%) | 120 -> 218 (+81.7%) | 240008 -> 169184 (-29.5%) |
| examples/types.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 4662 -> 4733 (+1.5%) | 112 -> 222 (+98.2%) | 248736 -> 160944 (-35.3%) |
| examples/valuetask_in_async.velo | 6 -> 7 (+16.7%) | 6 -> 8 (+33.3%) | 25623 -> 25883 (+1.0%) | 149 -> 260 (+74.5%) | 249256 -> 188152 (-24.5%) |
| examples/varargs.velo | 6 -> 7 (+16.7%) | 5 -> 7 (+40.0%) | 11000 -> 11675 (+6.1%) | 343 -> 382 (+11.4%) | 273816 -> 190800 (-30.3%) |
| examples/write_file.velo | 5 -> 6 (+20.0%) | 5 -> 7 (+40.0%) | 20077 -> 21215 (+5.7%) | 325 -> 356 (+9.5%) | 273848 -> 260056 (-5.0%) |
| examples/ws_echo.velo | 51 -> 58 (+13.7%) | 157 -> 108 (-31.2%) | 1230620 -> 1417168 (+15.2%) | 3325 -> 3844 (+15.6%) | 714440 -> 708312 (-0.9%) |

## static

Status: ok, 33s.

Full output: [`static-20261202T052514Z.md`](static-20261202T052514Z.md)

| Field | Value |
|---|---|
| Opaque census | ran (exit 0; 0 = holds, 1 = baseline regressed or a round-trip issue, 77 = no corpus) |
| Corpus root | rel014-tree |

How static and how native the language is, as numbers over time. Native declines by `--why-not-native` rule are the `declines` section (tools/decline_census.sh). A report, not a gate. Raw: `static-20261202T052514Z.tsv`.

#### Counters

| Metric | Value |
|---|---|
| vm.tag_read_sites | 11 |
| velo.passes | 1 |
| velo.pass_lines | 177 |
| velo.stdlib_lines | 31375 |
| velo.apps | 45 |
| velo.modules | 26 |
| gen.units | 2 |
| c.lang_lines | 279255 |

#### Rewind eligibility (`--why-not-rewind`, first escape reason per scope)

(programs_swept / programs_not_checking: programs run; a program that does not check, or a velo without the verb, counts as not checking.)

| Verdict | Scopes |
|---|---|
| await-outer-future | 1 |
| budget | 1 |
| callee-cycle | 2 |
| dict-set-store | 3 |
| eligible | 649 |
| extern-arg | 60 |
| func-value-call | 7 |
| lazy-pull | 9 |
| mints-handle | 41 |
| outer-binding | 29 |
| outer-mutation | 107 |
| outer-receiver | 9 |
| parallel-loop | 6 |
| retaining-builtin | 6 |
| return | 284 |
| spawn-shares | 25 |
| unknown-callee | 55 |
| yield-in-scope | 10 |
| programs_swept | 240 |
| programs_not_checking | 0 |

#### Opaque census (AST nodes outside the curated `ast` surface)

| Kind | Now | Checked-in baseline | Change |
|---|---|---|---|
| AWAIT | 203 | 203 | +0 |
| CANCEL | 70 | 70 | +0 |
| COMPREHENSION | 35 | 35 | +0 |
| LAMBDA | 11 | 11 | +0 |
| MATCH | 102 | 102 | +0 |
| SELECT | 17 | 17 | +0 |
| SPAWN | 317 | 317 | +0 |
| WITH | 3 | 3 | +0 |
| YIELD | 8 | 8 | +0 |

#### Delta vs 0.1.3

Baseline: `static-20261115T153445Z.tsv`. A report, not a gate.

| Key | value |
|---|---|
| vm.tag_read_sites | 8 -> 11 (+37.5%) |
| velo.passes | 1 -> 1 (+0.0%) |
| velo.pass_lines | 177 -> 177 (+0.0%) |
| velo.stdlib_lines | 23264 -> 31375 (+34.9%) |
| velo.apps | 4 -> 45 (+1025.0%) |
| velo.modules | 26 -> 26 (+0.0%) |
| gen.units | 1 -> 2 (+100.0%) |
| c.lang_lines | 231286 -> 279255 (+20.7%) |
| rewind.await-outer-future | 1 -> 1 (+0.0%) |
| rewind.budget | 1 -> 1 (+0.0%) |
| rewind.callee-cycle | new |
| rewind.dict-set-store | 1 -> 3 (+200.0%) |
| rewind.eligible | 494 -> 649 (+31.4%) |
| rewind.extern-arg | 14 -> 60 (+328.6%) |
| rewind.func-value-call | 7 -> 7 (+0.0%) |
| rewind.lazy-pull | 5 -> 9 (+80.0%) |
| rewind.mints-handle | 36 -> 41 (+13.9%) |
| rewind.outer-binding | 13 -> 29 (+123.1%) |
| rewind.outer-mutation | 12 -> 107 (+791.7%) |
| rewind.outer-receiver | 8 -> 9 (+12.5%) |
| rewind.parallel-loop | 6 -> 6 (+0.0%) |
| rewind.retaining-builtin | 2 -> 6 (+200.0%) |
| rewind.return | 105 -> 284 (+170.5%) |
| rewind.spawn-shares | 6 -> 25 (+316.7%) |
| rewind.unknown-callee | 55 -> 55 (+0.0%) |
| rewind.yield-in-scope | 10 -> 10 (+0.0%) |
| rewind.programs_swept | 219 -> 240 (+9.6%) |
| rewind.programs_not_checking | 0 -> 0 (0.0%) |
| opaque.AWAIT | 156 -> 203 (+30.1%) |
| opaque.CANCEL | 44 -> 70 (+59.1%) |
| opaque.COMPREHENSION | 11 -> 35 (+218.2%) |
| opaque.LAMBDA | 9 -> 11 (+22.2%) |
| opaque.MATCH | 26 -> 102 (+292.3%) |
| opaque.SELECT | 11 -> 17 (+54.5%) |
| opaque.SPAWN | 246 -> 317 (+28.9%) |
| opaque.WITH | new |
| opaque.YIELD | 8 -> 8 (+0.0%) |
| rewind.shared-arg | gone |

## binsize

Status: ok, 0s.

Full output: [`binsize-20261202T051220Z.md`](binsize-20261202T051220Z.md)

| Field | Value |
|---|---|
| binsize verdict | within the ceiling |

```
bin_size: examples/ack.velo (Release) 107183 <= 110000
```

## How to reproduce

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build build-rel -j8
tools/release_report.sh --build-dir build-rel --cpus 2,4
```
