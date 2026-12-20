<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.2 release report

| Field | Value |
|---|---|
| Timestamp (UTC) | 2026-10-30T18:15:06Z |
| Timestamp (local) | 2026-10-30 20:15:06 +0200 |
| Velo version | 0.1.2 |
| CPU | AMD Ryzen 9 9950X 16-Core Processor (16 cores / 32 threads) |
| Cache | L1d 768 KiB (16 instances) / L2 16 MiB (16 instances) / L3 64 MiB (2 instances) |
| Memory | 30.0 GB |
| OS | Ubuntu 26.04.1 LTS (kernel 7.0.0-38-generic) |
| Compiler | cc (Ubuntu 15.2.0-16ubuntu1) 15.2.0 |
| libc | ldd (Ubuntu GLIBC 2.43-2ubuntu2.4) 2.43 (dynamic) |
| Git hash | d02a8c2b (clean) |
| Git hash (full) | d02a8c2b0824bb31e2220e9fedf1099eab563ccd |
| Build type | Release |
| VELO_TENSOR_ACCEL | ON |
| VELO_HAVE_CBLAS | 1 |
| VELO_EXTERN (FFI) | ON |
| VELO_HAVE_SQLITE3 | 1 |
| Load average (1/5/15m) | 0.88 5.13 4.41 |
| Previous release | 0.1.1 |
| Idle-box threshold (1m load) | 2.0 |

## Summary

| Section | Status | Delta vs previous | Seconds | Output |
|---|---|---|---|---|
| bench | ok | raw-output line pairing vs 0.1.1 | 33 | bench/report.md |
| memory | ok | per-program KB vs 0.1.1 | 376 | memory-20261030T181539Z.md |
| latency | ok | tsv vs 0.1.1 | 47 | latency-20261030T182155Z.md |
| declines | ok | vs docs/reports/declines-baseline.json | 6 | declines-20261030T181506Z.md |
| compiler | ok | tsv vs 0.1.1 | 87 | compiler-20261030T182248Z.md |
| static | ok | tsv vs 0.1.1 | 19 | static-20261030T182416Z.md |

A report, not a gate: nothing here is a threshold. Not yet covered (gitea #390): throughput, server, correctness health, footprint, test-suite health.

## bench

Status: ok, 33s.

Full output: [`bench/report.md`](bench/report.md)


#### bench_collections

```
hashmap  n=1000     insert    22.7   hit     5.9   miss     4.9   iterate     0.8   ns/op
hashmap  n=10000    insert    21.5   hit     5.9   miss     5.3   iterate     0.7   ns/op
hashmap  n=100000   insert    37.1   hit     8.4   miss     6.8   iterate     6.5   ns/op
hashmap  n=1000000  insert    75.4   hit    18.4   miss    18.2   iterate    14.8   ns/op
spsc     single-thread        push+pop     1.0 ns/pair
spsc     cross-thread (2 OS)  push+pop    41.4 ns/item
mailbox  ring (capacity 1024 ) push+pop     1.0 ns/pair
bench_collections: all results verified
```

#### bench_lang_eval

```
domain.velo backend benchmark: bytecode VM vs native C
============================================================

1. straight-line arithmetic (2000 statements/run, no loop/call)  (300 runs)
  bytecode VM :     14.72 us/run        67920 runs/s     135840619 stmts/s
                (compile once: 931.9 us)
  native C    :      2.39 us/run       417711 runs/s     835421888 stmts/s
  C speedup   :   6.15x vs VM   (compile+link: 71 ms, -O2)

2. compute  (nested loop L=100 => 10000 iters/run, sq() call each)  (300 runs)
  bytecode VM :    399.51 us/run         2503 runs/s      25030663 iters/s
                (compile once: 96.5 us)
  native C    :     18.16 us/run        55081 runs/s     550812448 iters/s
  C speedup   :  22.01x vs VM   (compile+link: 69 ms, -O2)

3. run rate (trivial task: return 1) -- per-run setup floor  (5000 runs)
  bytecode VM :      2.67 us/run       373926 runs/s
                (compile once: 69.0 us)
  native C    :      2.31 us/run       432900 runs/s
  C speedup   :   1.16x vs VM   (compile+link: 56 ms, -O2)

4. spawn/join (8 children/run; cooperative, single core)  (2000 runs)
  bytecode VM :      6.66 us/run       150044 runs/s       1200355 completions/s
                (compile once: 84.3 us)
  native C    :      5.45 us/run       183587 runs/s       1468698 completions/s
  C speedup   :   1.22x vs VM   (compile+link: 93 ms, -O2)

5. ackermann ack(3,5) (recursion + if)  (50 runs)
  bytecode VM :    961.19 us/run         1040 runs/s
                (compile once: 81.0 us)
  native C    :     23.25 us/run        43011 runs/s
  C speedup   :  41.34x vs VM   (compile+link: 56 ms, -O2)

6. bubblesort (mutable list, n=120)  (40 runs)
  bytecode VM :    561.26 us/run         1782 runs/s
                (compile once: 90.2 us)
  native C    :      6.25 us/run       159872 runs/s
  C speedup   :  89.73x vs VM   (compile+link: 99 ms, -O2)

7. mandelbrot (float kernel, 48x32)  (40 runs)
  bytecode VM :   1665.35 us/run          600 runs/s
                (compile once: 112.9 us)
  native C    :     53.35 us/run        18745 runs/s
  C speedup   :  31.22x vs VM   (compile+link: 62 ms, -O2)

8. n-queens (recursion + list mutation, n=9)  (20 runs)
  bytecode VM :  13263.12 us/run           75 runs/s
                (compile once: 109.2 us)
  native C    :    600.50 us/run         1665 runs/s
  C speedup   :  22.09x vs VM   (compile+link: 94 ms, -O2)

9. binary trees (struct alloc, depth 13)  (20 runs)
  bytecode VM :    903.05 us/run         1107 runs/s
                (compile once: 147.8 us)
  native C    :     42.85 us/run        23337 runs/s
  C speedup   :  21.07x vs VM   (compile+link: 77 ms, -O2)

10. comprehensions (list/set/dict comp over range(300))  (40 runs)
  bytecode VM :     45.32 us/run        22064 runs/s
                (compile once: 87.4 us)
  native C    :     12.84 us/run        77900 runs/s
  C speedup   :   3.53x vs VM   (compile+link: 107 ms, -O2)

11. list ops (append/index read+write/len, n=3000)  (40 runs)
  bytecode VM :    422.71 us/run         2366 runs/s
                (compile once: 127.4 us)
  native C    :      6.78 us/run       147471 runs/s
  C speedup   :  62.34x vs VM   (compile+link: 86 ms, -O2)

12. dict ops (insert + lookup, n=400, hashed)  (40 runs)
  bytecode VM :     40.63 us/run        24613 runs/s
                (compile once: 68.8 us)
  native C    :      9.57 us/run       104526 runs/s
  C speedup   :   4.25x vs VM   (compile+link: 98 ms, -O2)

13. set ops (add + in, n=400, hashed)  (40 runs)
  bytecode VM :     58.71 us/run        17033 runs/s
                (compile once: 88.0 us)
  native C    :     11.53 us/run        86768 runs/s
  C speedup   :   5.09x vs VM   (compile+link: 89 ms, -O2)

14. pattern matching (sum dispatch + literal/or/guard, 2000x)  (40 runs)
  bytecode VM :    393.92 us/run         2539 runs/s
                (compile once: 115.5 us)
  native C    :      8.25 us/run       121153 runs/s
  C speedup   :  47.72x vs VM   (compile+link: 79 ms, -O2)

15. channels (producer/consumer, 500 send/recv)  (200 runs)
  bytecode VM :     40.34 us/run        24790 runs/s      12395122 send/recv/s
                (compile once: 70.5 us)
  native C    :      8.38 us/run       119261 runs/s      59630292 send/recv/s
  C speedup   :   4.81x vs VM   (compile+link: 122 ms, -O2)

16. strings (concat/str/len/startswith/upper, 500x)  (40 runs)
  bytecode VM :     99.11 us/run        10090 runs/s
                (compile once: 84.4 us)
  native C    :     21.04 us/run        47524 runs/s
  C speedup   :   4.71x vs VM   (compile+link: 74 ms, -O2)

17. HTTP server throughput (50 sequential GET / requests)  (8 runs)
  bytecode VM :   1295.28 us/run          772 runs/s         38602 req/s
                (compile once: 1854.4 us)
  native C    :    946.62 us/run         1056 runs/s         52819 req/s
  C speedup   :   1.37x vs VM   (compile+link: 1821 ms, -O2)

18. HTTPS/TLS round trip (30 fresh handshakes + echo)  (5 runs)
  bytecode VM :  18570.86 us/run           54 runs/s          1615 handshake+roundtrip/s
                (compile once: 230.9 us)
  native C    :  18538.26 us/run           54 runs/s          1618 handshake+roundtrip/s
  C speedup   :   1.00x vs VM   (compile+link: 348 ms, -O2)

19. text classifier: train (logistic regression, 60 epochs)  (3 runs)
  bytecode VM :  21232.99 us/run           47 runs/s          2826 epoch/s
                (compile once: 1578.2 us)
  native C    :  13409.61 us/run           75 runs/s          4474 epoch/s
  C speedup   :   1.58x vs VM   (compile+link: 775 ms, -O2)

20. text classifier: predict (single-message batches, 500x)  (3 runs)
  bytecode VM :  22894.16 us/run           44 runs/s         21840 prediction/s
                (compile once: 1531.1 us)
  native C    :  13651.93 us/run           73 runs/s         36625 prediction/s
  C speedup   :   1.68x vs VM   (compile+link: 777 ms, -O2)

21. JSON parse (fixed document, 400x)  (20 runs)
  bytecode VM :  11400.97 us/run           88 runs/s         35085 parse/s
                (compile once: 607.0 us)
  native C    :   1309.27 us/run          764 runs/s        305514 parse/s
  C speedup   :   8.71x vs VM   (compile+link: 589 ms, -O2)

22. tensor matmul 64x64 F32 (pure-C kernel)  (50 runs)
  bytecode VM :    764.16 us/run         1309 runs/s
                (compile once: 138.6 us)
  native C    :    443.42 us/run         2255 runs/s
  C speedup   :   1.72x vs VM   (compile+link: 129 ms, -O2)

23. tensor matmul 64x64 F32 (CBLAS-accelerated kernel)  (50 runs)
  bytecode VM :    602.09 us/run         1661 runs/s
                (compile once: 110.4 us)
  native C    :     15.42 us/run        64851 runs/s
  C speedup   :  39.05x vs VM   (compile+link: 158 ms, -O2)

24. keyed: Set[K] hand-written __hash__/__eq__ (n=10k)  (5 runs)
  bytecode VM :   3570.98 us/run          280 runs/s
                (compile once: 85.8 us)
  native C    :    169.24 us/run         5909 runs/s
  C speedup   :  21.10x vs VM   (compile+link: 126 ms, -O2)

25. keyed: Set[K] @derive[eq, hash] (n=10k)  (5 runs)
  bytecode VM :   1897.65 us/run          527 runs/s
                (compile once: 104.2 us)
  native C    :    440.19 us/run         2272 runs/s
  C speedup   :   4.31x vs VM   (compile+link: 123 ms, -O2)

26. keyed: Set[int] baseline (n=10k)  (5 runs)
  bytecode VM :   1073.33 us/run          932 runs/s
                (compile once: 119.8 us)
  native C    :    277.54 us/run         3603 runs/s
  C speedup   :   3.87x vs VM   (compile+link: 92 ms, -O2)

27. keyed: Dict[K, int] hand-written dunders (n=10k)  (5 runs)
  bytecode VM :   3847.70 us/run          260 runs/s
                (compile once: 87.6 us)
  native C    :    257.32 us/run         3886 runs/s
  C speedup   :  14.95x vs VM   (compile+link: 125 ms, -O2)

28. keyed: control -- K(i) built, Set[int] keyed by k.x (n=10k)  (5 runs)
  bytecode VM :   1430.06 us/run          699 runs/s
                (compile once: 106.8 us)
  native C    :    298.38 us/run         3351 runs/s
  C speedup   :   4.79x vs VM   (compile+link: 112 ms, -O2)

29. parallel for (CPU-bound, 2000 slots x 300-step LCG; single scheduler)  (5 runs)
  bytecode VM :  18789.84 us/run           53 runs/s        106440 slots/s
                (compile once: 95.3 us)
  native C    :   1922.19 us/run          520 runs/s       1040478 slots/s
  C speedup   :   9.78x vs VM   (compile+link: 136 ms, -O2)

30. spawn fan-out/join in a Domain (500 CPU-bound children; single scheduler)  (5 runs)
  bytecode VM :   5107.99 us/run          196 runs/s         97886 children/s
                (compile once: 153.0 us)
  native C    :    555.51 us/run         1800 runs/s        900066 children/s
  C speedup   :   9.20x vs VM   (compile+link: 101 ms, -O2)

31. keyed: Dict[int, int] baseline (n=10k)  (5 runs)
  bytecode VM :    891.99 us/run         1121 runs/s
                (compile once: 92.1 us)
  native C    :    367.17 us/run         2724 runs/s
  C speedup   :   2.43x vs VM   (compile+link: 97 ms, -O2)

32. hot int loop (2M iterations: (s + i*3) % 1000003)  (5 runs)
  bytecode VM :  54015.75 us/run           19 runs/s      37026239 iters/s
                (compile once: 67.9 us)
  native C    :   4608.56 us/run          217 runs/s     433975509 iters/s
  C speedup   :  11.72x vs VM   (compile+link: 59 ms, -O2)

33. hot float loop (2M iterations: recurrence + compare + accumulate)  (5 runs)
  bytecode VM :  66591.18 us/run           15 runs/s      30034006 iters/s
                (compile once: 163.4 us)
  native C    :   2145.52 us/run          466 runs/s     932175385 iters/s
  C speedup   :  31.04x vs VM   (compile+link: 64 ms, -O2)

---- size scaling: collections, ns per op (flat = O(1), ~10x per decade = linear) ----

S1. List[int]: append, index read, index write, iterate, slice
  n=1000     VM       34.9 ns/op   native        2.0 ns/op   (17.34x)
  n=10000    VM       34.4 ns/op   native        1.8 ns/op   (18.82x)
  n=100000   VM       33.4 ns/op   native        1.1 ns/op   (30.97x)
  n=1000000  VM       34.7 ns/op   native        1.1 ns/op   (31.54x)

S2. Set[int]: add, lookup (`in`)
  n=1000     VM       59.3 ns/op   native       10.6 ns/op   (5.58x)
  n=10000    VM       62.9 ns/op   native       12.9 ns/op   (4.87x)
  n=100000   VM       66.9 ns/op   native       20.6 ns/op   (3.25x)

S3. Dict[int, int]: set, get, `in`
  n=1000     VM       36.6 ns/op   native       10.3 ns/op   (3.54x)
  n=10000    VM       38.2 ns/op   native       14.9 ns/op   (2.56x)
  n=100000   VM       42.4 ns/op   native       15.8 ns/op   (2.68x)

S4. Dict[str, int]: set, get, `in` (key built by str(i))
  n=1000     VM       82.4 ns/op   native       21.4 ns/op   (3.85x)
  n=10000    VM       75.5 ns/op   native       23.8 ns/op   (3.17x)
  n=100000   VM       75.0 ns/op   native       33.9 ns/op   (2.22x)

S5. str: concat in a loop, split, join
  n=1000     VM       36.5 ns/op   native      159.5 ns/op   (0.23x)
  n=10000    VM      706.1 ns/op   native     1754.6 ns/op   (0.40x)

---- floor-amortized (per-kernel compute, engine floor divided out) ----

A1. integer hash (100-step LCG x repeat)  (8 spins x 3000 kernels, floor amortized)
  bytecode VM :     2.770 us/kernel        361067 kernels/s
  native C    :     0.278 us/kernel       3598007 kernels/s
  C speedup   :   9.96x vs VM

A2. recursion (fibonacci x repeat)  (8 spins x 1000 kernels, floor amortized)
  bytecode VM :    98.969 us/kernel         10104 kernels/s
  native C    :     2.178 us/kernel        459188 kernels/s
  C speedup   :  45.45x vs VM

A3. float kernel (mandelbrot escape x repeat)  (8 spins x 3000 kernels, floor amortized)
  bytecode VM :     4.463 us/kernel        224046 kernels/s
  native C    :     0.120 us/kernel       8311884 kernels/s
  C speedup   :  37.10x vs VM

A4. list build+sum (50-element x repeat)  (8 spins x 2000 kernels, floor amortized)
  bytecode VM :     4.655 us/kernel        214801 kernels/s
  native C    :     0.068 us/kernel      14714538 kernels/s
  C speedup   :  68.50x vs VM

note: every run includes one single-core engine create/run/destroy (see benchmark 3).
      the VM amortises compilation across runs.
```

#### bench_multicore

```
bench_multicore: 32 logical CPUs, sweep up to 16 schedulers, scale 100%
---- paired: every scheduler shares the cluster sync pair ----
yield       n=1  32768 tasks x 20          0.7702 s     0.851 Mops/s  speedup  1.00x
yield       n=2  32768 tasks x 20          0.3896 s     1.682 Mops/s  speedup  1.98x
yield       n=4  32768 tasks x 20          0.1950 s     3.361 Mops/s  speedup  3.95x
yield       n=8  32768 tasks x 20          0.1066 s     6.151 Mops/s  speedup  7.23x
yield       n=16 32768 tasks x 20          0.0616 s    10.644 Mops/s  speedup 12.51x
spawn       n=1  1048575 nodes             0.4569 s     2.295 Mops/s  speedup  1.00x
spawn       n=2  1048575 nodes             0.3315 s     3.164 Mops/s  speedup  1.38x
spawn       n=4  1048575 nodes             0.1897 s     5.526 Mops/s  speedup  2.41x
spawn       n=8  1048575 nodes             0.1350 s     7.770 Mops/s  speedup  3.39x
spawn       n=16 1048575 nodes             0.1758 s     5.965 Mops/s  speedup  2.60x
pingpong    n=1  1 pair x 50000 rt         0.0162 s     6.157 Mops/s  speedup  1.00x  rt latency     325 ns (local mailbox, no bus)
pingpong    n=2  1 pair x 50000 rt         1.4996 s     0.067 Mops/s  speedup  0.01x  rt latency   29992 ns (via bus)
pingpong    n=4  2 pairs x 50000 rt        0.3352 s     0.597 Mops/s  speedup  0.10x  rt latency    6704 ns (via bus)
pingpong    n=8  4 pairs x 50000 rt        0.8047 s     0.497 Mops/s  speedup  0.08x  rt latency   16094 ns (via bus)
pingpong    n=16 8 pairs x 50000 rt        1.3030 s     0.614 Mops/s  speedup  0.10x  rt latency   26060 ns (via bus)
imbalance   n=1  200000 tasks, steal on    0.5055 s     0.396 Mops/s  speedup  1.00x
imbalance   n=2  200000 tasks, steal on    0.2178 s     0.918 Mops/s  speedup  2.32x  steal off 0.4197 s (on/off 1.93x)
imbalance   n=4  200000 tasks, steal on    0.1135 s     1.762 Mops/s  speedup  4.45x  steal off 0.4189 s (on/off 3.69x)
imbalance   n=8  200000 tasks, steal on    0.0735 s     2.721 Mops/s  speedup  6.88x  steal off 0.4190 s (on/off 5.70x)
imbalance   n=16 200000 tasks, steal on    0.1980 s     1.010 Mops/s  speedup  2.55x  steal off 0.4196 s (on/off 2.12x)
---- unpaired (/u): no sync pair, the velo driver's ordinary cores; an idle core parks passive in a termination group ----
yield/u     n=1  32768 tasks x 20          0.7311 s     0.896 Mops/s  speedup  1.00x  vs paired  1.05x  idled-out 0/1
yield/u     n=2  32768 tasks x 20          0.3679 s     1.781 Mops/s  speedup  1.99x  vs paired  1.06x  idled-out 0/2
yield/u     n=4  32768 tasks x 20          0.1937 s     3.384 Mops/s  speedup  3.78x  vs paired  1.01x  idled-out 0/4
yield/u     n=8  32768 tasks x 20          0.0974 s     6.729 Mops/s  speedup  7.51x  vs paired  1.09x  idled-out 0/8
yield/u     n=16 32768 tasks x 20          0.0489 s    13.396 Mops/s  speedup 14.95x  vs paired  1.26x  idled-out 0/16
spawn/u     n=1  1048575 nodes             0.3867 s     2.711 Mops/s  speedup  1.00x  vs paired  1.18x  idled-out 0/1
spawn/u     n=2  1048575 nodes             0.2469 s     4.246 Mops/s  speedup  1.57x  vs paired  1.34x  idled-out 0/2
spawn/u     n=4  1048575 nodes             0.1467 s     7.149 Mops/s  speedup  2.64x  vs paired  1.29x  idled-out 0/4
spawn/u     n=8  1048575 nodes             0.1179 s     8.897 Mops/s  speedup  3.28x  vs paired  1.15x  idled-out 0/8
spawn/u     n=16 1048575 nodes             0.0770 s    13.620 Mops/s  speedup  5.02x  vs paired  2.28x  idled-out 0/16
pingpong/u  n=1  1 pair x 50000 rt         0.0084 s    11.919 Mops/s  speedup  1.00x  vs paired  1.94x  rt latency     168 ns (local mailbox, no bus)
pingpong/u  n=2  1 pair x 50000 rt         0.2106 s     0.475 Mops/s  speedup  0.04x  vs paired  7.12x  rt latency    4213 ns (via bus)
pingpong/u  n=4  2 pairs x 50000 rt        0.3079 s     0.650 Mops/s  speedup  0.05x  vs paired  1.09x  rt latency    6158 ns (via bus)
pingpong/u  n=8  4 pairs x 50000 rt        0.1368 s     2.925 Mops/s  speedup  0.25x  vs paired  5.88x  rt latency    2735 ns (via bus)
pingpong/u  n=16 8 pairs x 50000 rt        0.4680 s     1.709 Mops/s  speedup  0.14x  vs paired  2.78x  rt latency    9360 ns (via bus)
imbalance/u n=1  200000 tasks, steal on    0.4172 s     0.479 Mops/s  speedup  1.00x  vs paired  1.21x
imbalance/u n=2  200000 tasks, steal on    0.2150 s     0.930 Mops/s  speedup  1.94x  vs paired  1.01x  steal off 0.4202 s (on/off 1.95x) idled-out 0/2
imbalance/u n=4  200000 tasks, steal on    0.1113 s     1.798 Mops/s  speedup  3.75x  vs paired  1.02x  steal off 0.4170 s (on/off 3.75x) idled-out 0/4
imbalance/u n=8  200000 tasks, steal on    0.0749 s     2.672 Mops/s  speedup  5.57x  vs paired  0.98x  steal off 0.4184 s (on/off 5.59x) idled-out 0/8
imbalance/u n=16 200000 tasks, steal on    0.1983 s     1.008 Mops/s  speedup  2.10x  vs paired  1.00x  steal off 0.4207 s (on/off 2.12x) idled-out 0/16
bench_multicore: all results verified
```

#### bench_ptrie

```
ptrie benchmark (WIDTH=5)  N=500000 keys  M=1000000 churn ops
------------------------------------------------------------
insert  :   155.6 ns/op        6.43 M/s   (with GC)   ~55 live bytes/key
find hit :    57.6 ns/find     17.36 M/s
find miss:    29.7 ns/find     33.62 M/s
replace :   218.1 ns/op        4.59 M/s   (with GC; reclaim is 61.0 ns/op of that)
reclaim : 15624.7 ns/call    over 3907 calls, steady pending ~1472 nodes
insert  :   276.4 ns/op        3.62 M/s   (compute only, no GC)
------------------------------------------------------------
allocation traffic (malloc+free of 48-byte node blocks):
  2 pairs/op :     8.2 ns/op
  4 pairs/op :     9.0 ns/op
  6 pairs/op :    13.5 ns/op
  8 pairs/op :    17.9 ns/op
  (a build/replace path-copies ~5 nodes for N=500000; compare to replace ns/op above)
------------------------------------------------------------
interpretation (is Phase 4 warranted?):
  - reclamation is 28% of write cost (freeing scattered nodes);
    an arena with bulk reset is where Phase 4 would help writes.
  - live overhead ~55 bytes/key -> memory is NOT a concern,
    so compaction for footprint is not justified.
  - reads allocate nothing; their cost is cache misses per level,
    addressed by a wider WIDTH (fewer levels), not the allocator.
```

#### bench_regex

```
bench_regex: 1000000-byte subjects, best of 5
row                                       ns/byte    matched
literal-run, group 0 only                   10.03    1000000
alternation*, group 0 only                   8.77    1000000
class+digits, group 0 only                  10.80     999999
non-quantified groups                       26.35    1000000
quantified group (ab)+                      11.91    1000000
quantified group (\d+)(,\d+)*               16.70    1000000
nested quantified ((a|b)c)*                 16.19    1000000
scanner (3 rules)                           11.91    1000000
```

#### bench_task_park

```
park/wake cycles : 200000
total            : 0.0172 s
per cycle        : 86.2 ns
```

#### Delta vs 0.1.1

##### bench_collections

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 3 | 5.7 | 5.9 | +3.5% |
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 2 | 19.8 | 21.5 | +8.6% |
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 2 | 35.2 | 37.1 | +5.4% |
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 2 | 77.1 | 75.4 | -2.2% |
| spsc single-thread push+pop # ns/pair | spsc single-thread push+pop # ns/pair | 1 | 0.9 | 1.0 | +11.1% |
| spsc cross-thread (# OS) push+pop # ns/item | spsc cross-thread (# OS) push+pop # ns/item | 2 | 8.5 | 41.4 | +387.1% |

7 line(s) paired (1 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

##### bench_lang_eval

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| #. straight-line arithmetic (# statements/run, no loop/call) | bytecode VM : # us/run # runs/s # stmts/s | 1 | 256.07 | 14.72 | -94.3% |
| #. straight-line arithmetic (# statements/run, no loop/call) | (compile once: # us) | 1 | 75.1 | 931.9 | +1140.9% |
| #. straight-line arithmetic (# statements/run, no loop/call) | native C : # us/run # runs/s # stmts/s | 1 | 243.64 | 2.39 | -99.0% |
| #. straight-line arithmetic (# statements/run, no loop/call) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 1.05 | 6.15 | +485.7% |
| #. compute (nested loop L=# => # iters/run, sq() call each)  | bytecode VM : # us/run # runs/s # iters/s | 1 | 595.30 | 399.51 | -32.9% |
| #. compute (nested loop L=# => # iters/run, sq() call each)  | (compile once: # us) | 1 | 36.0 | 96.5 | +168.1% |
| #. compute (nested loop L=# => # iters/run, sq() call each)  | native C : # us/run # runs/s # iters/s | 1 | 255.22 | 18.16 | -92.9% |
| #. compute (nested loop L=# => # iters/run, sq() call each)  | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 2.33 | 22.01 | +844.6% |
| #. run rate (trivial task: return #) -- per-run setup floor  | bytecode VM : # us/run # runs/s | 1 | 247.51 | 2.67 | -98.9% |
| #. run rate (trivial task: return #) -- per-run setup floor  | (compile once: # us) | 1 | 5.4 | 69.0 | +1177.8% |
| #. run rate (trivial task: return #) -- per-run setup floor  | native C : # us/run # runs/s | 1 | 246.65 | 2.31 | -99.1% |
| #. run rate (trivial task: return #) -- per-run setup floor  | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 1.00 | 1.16 | +16.0% |
| #. spawn/join (# children/run; cooperative, single core) (#  | bytecode VM : # us/run # runs/s # completions/s | 1 | 250.12 | 6.66 | -97.3% |
| #. spawn/join (# children/run; cooperative, single core) (#  | (compile once: # us) | 1 | 15.8 | 84.3 | +433.5% |
| #. spawn/join (# children/run; cooperative, single core) (#  | native C : # us/run # runs/s # completions/s | 1 | 250.26 | 5.45 | -97.8% |
| #. spawn/join (# children/run; cooperative, single core) (#  | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 1.00 | 1.22 | +22.0% |
| #. ackermann ack(#,#) (recursion + if) (# runs) | bytecode VM : # us/run # runs/s | 1 | 1587.15 | 961.19 | -39.4% |
| #. ackermann ack(#,#) (recursion + if) (# runs) | (compile once: # us) | 1 | 13.9 | 81.0 | +482.7% |
| #. ackermann ack(#,#) (recursion + if) (# runs) | native C : # us/run # runs/s | 1 | 252.82 | 23.25 | -90.8% |
| #. ackermann ack(#,#) (recursion + if) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 6.28 | 41.34 | +558.3% |
| #. bubblesort (mutable list, n=#) (# runs) | bytecode VM : # us/run # runs/s | 1 | 722.24 | 561.26 | -22.3% |
| #. bubblesort (mutable list, n=#) (# runs) | (compile once: # us) | 1 | 33.4 | 90.2 | +170.1% |
| #. bubblesort (mutable list, n=#) (# runs) | native C : # us/run # runs/s | 1 | 250.48 | 6.25 | -97.5% |
| #. bubblesort (mutable list, n=#) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 2.88 | 89.73 | +3015.6% |
| #. mandelbrot (float kernel, #x#) (# runs) | bytecode VM : # us/run # runs/s | 1 | 2629.08 | 1665.35 | -36.7% |
| #. mandelbrot (float kernel, #x#) (# runs) | (compile once: # us) | 1 | 61.1 | 112.9 | +84.8% |
| #. mandelbrot (float kernel, #x#) (# runs) | native C : # us/run # runs/s | 1 | 291.33 | 53.35 | -81.7% |
| #. mandelbrot (float kernel, #x#) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 9.02 | 31.22 | +246.1% |
| #. n-queens (recursion + list mutation, n=#) (# runs) | bytecode VM : # us/run # runs/s | 1 | 17375.40 | 13263.12 | -23.7% |
| #. n-queens (recursion + list mutation, n=#) (# runs) | (compile once: # us) | 1 | 47.9 | 109.2 | +128.0% |
| #. n-queens (recursion + list mutation, n=#) (# runs) | native C : # us/run # runs/s | 1 | 796.91 | 600.50 | -24.6% |
| #. n-queens (recursion + list mutation, n=#) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 21.80 | 22.09 | +1.3% |
| #. binary trees (struct alloc, depth #) (# runs) | bytecode VM : # us/run # runs/s | 1 | 1223.29 | 903.05 | -26.2% |
| #. binary trees (struct alloc, depth #) (# runs) | (compile once: # us) | 1 | 11.1 | 147.8 | +1231.5% |
| #. binary trees (struct alloc, depth #) (# runs) | native C : # us/run # runs/s | 1 | 267.47 | 42.85 | -84.0% |
| #. binary trees (struct alloc, depth #) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 4.57 | 21.07 | +361.1% |
| #. comprehensions (list/set/dict comp over range(#)) (# runs | bytecode VM : # us/run # runs/s | 1 | 286.28 | 45.32 | -84.2% |
| #. comprehensions (list/set/dict comp over range(#)) (# runs | (compile once: # us) | 1 | 29.0 | 87.4 | +201.4% |
| #. comprehensions (list/set/dict comp over range(#)) (# runs | native C : # us/run # runs/s | 1 | 251.51 | 12.84 | -94.9% |
| #. comprehensions (list/set/dict comp over range(#)) (# runs | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 1.14 | 3.53 | +209.6% |
| #. list ops (append/index read+write/len, n=#) (# runs) | bytecode VM : # us/run # runs/s | 1 | 630.41 | 422.71 | -32.9% |
| #. list ops (append/index read+write/len, n=#) (# runs) | (compile once: # us) | 1 | 43.4 | 127.4 | +193.5% |
| #. list ops (append/index read+write/len, n=#) (# runs) | native C : # us/run # runs/s | 1 | 251.64 | 6.78 | -97.3% |
| #. list ops (append/index read+write/len, n=#) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 2.51 | 62.34 | +2383.7% |
| #. dict ops (insert + lookup, n=#, hashed) (# runs) | bytecode VM : # us/run # runs/s | 1 | 282.60 | 40.63 | -85.6% |
| #. dict ops (insert + lookup, n=#, hashed) (# runs) | (compile once: # us) | 1 | 13.4 | 68.8 | +413.4% |
| #. dict ops (insert + lookup, n=#, hashed) (# runs) | native C : # us/run # runs/s | 1 | 253.61 | 9.57 | -96.2% |
| #. dict ops (insert + lookup, n=#, hashed) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 1.11 | 4.25 | +282.9% |
| #. set ops (add + in, n=#, hashed) (# runs) | bytecode VM : # us/run # runs/s | 1 | 293.05 | 58.71 | -80.0% |
| #. set ops (add + in, n=#, hashed) (# runs) | (compile once: # us) | 1 | 36.5 | 88.0 | +141.1% |
| #. set ops (add + in, n=#, hashed) (# runs) | native C : # us/run # runs/s | 1 | 252.80 | 11.53 | -95.4% |
| #. set ops (add + in, n=#, hashed) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 1.16 | 5.09 | +338.8% |
| #. pattern matching (sum dispatch + literal/or/guard, #x) (# | bytecode VM : # us/run # runs/s | 1 | 599.45 | 393.92 | -34.3% |
| #. pattern matching (sum dispatch + literal/or/guard, #x) (# | (compile once: # us) | 1 | 28.7 | 115.5 | +302.4% |
| #. pattern matching (sum dispatch + literal/or/guard, #x) (# | native C : # us/run # runs/s | 1 | 250.81 | 8.25 | -96.7% |
| #. pattern matching (sum dispatch + literal/or/guard, #x) (# | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 2.39 | 47.72 | +1896.7% |
| #. channels (producer/consumer, # send/recv) (# runs) | bytecode VM : # us/run # runs/s # send/recv/s | 1 | 285.99 | 40.34 | -85.9% |
| #. channels (producer/consumer, # send/recv) (# runs) | (compile once: # us) | 1 | 24.3 | 70.5 | +190.1% |
| #. channels (producer/consumer, # send/recv) (# runs) | native C : # us/run # runs/s # send/recv/s | 1 | 250.34 | 8.38 | -96.7% |
| #. channels (producer/consumer, # send/recv) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 1.14 | 4.81 | +321.9% |
| #. strings (concat/str/len/startswith/upper, #x) (# runs) | bytecode VM : # us/run # runs/s | 1 | 359.85 | 99.11 | -72.5% |
| #. strings (concat/str/len/startswith/upper, #x) (# runs) | (compile once: # us) | 1 | 42.0 | 84.4 | +101.0% |
| #. strings (concat/str/len/startswith/upper, #x) (# runs) | native C : # us/run # runs/s | 1 | 257.92 | 21.04 | -91.8% |
| #. strings (concat/str/len/startswith/upper, #x) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 1.40 | 4.71 | +236.4% |
| #. HTTP server throughput (# sequential GET / requests) (# r | bytecode VM : # us/run # runs/s # req/s | 1 | 1910.54 | 1295.28 | -32.2% |
| #. HTTP server throughput (# sequential GET / requests) (# r | (compile once: # us) | 1 | 2263.4 | 1854.4 | -18.1% |
| #. HTTP server throughput (# sequential GET / requests) (# r | native C : # us/run # runs/s # req/s | 1 | 1051.03 | 946.62 | -9.9% |
| #. HTTP server throughput (# sequential GET / requests) (# r | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 1.82 | 1.37 | -24.7% |
| #. HTTPS/TLS round trip (# fresh handshakes + echo) (# runs) | bytecode VM : # us/run # runs/s # handshake+roundtrip/s | 1 | 17588.38 | 18570.86 | +5.6% |
| #. HTTPS/TLS round trip (# fresh handshakes + echo) (# runs) | (compile once: # us) | 1 | 87.6 | 230.9 | +163.6% |
| #. HTTPS/TLS round trip (# fresh handshakes + echo) (# runs) | native C : # us/run # runs/s # handshake+roundtrip/s | 1 | 17531.00 | 18538.26 | +5.7% |
| #. HTTPS/TLS round trip (# fresh handshakes + echo) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 2 | 300 | 348 | +16.0% |
| #. text classifier: train (logistic regression, # epochs) (# | bytecode VM : # us/run # runs/s # epoch/s | 1 | 20554.49 | 21232.99 | +3.3% |
| #. text classifier: train (logistic regression, # epochs) (# | (compile once: # us) | 1 | 4081.3 | 1578.2 | -61.3% |
| #. text classifier: train (logistic regression, # epochs) (# | native C : # us/run # runs/s # epoch/s | 1 | 13966.69 | 13409.61 | -4.0% |
| #. text classifier: train (logistic regression, # epochs) (# | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 1.47 | 1.58 | +7.5% |
| #. text classifier: predict (single-message batches, #x) (#  | bytecode VM : # us/run # runs/s # prediction/s | 1 | 22463.41 | 22894.16 | +1.9% |
| #. text classifier: predict (single-message batches, #x) (#  | (compile once: # us) | 1 | 4203.4 | 1531.1 | -63.6% |
| #. text classifier: predict (single-message batches, #x) (#  | native C : # us/run # runs/s # prediction/s | 1 | 14648.41 | 13651.93 | -6.8% |
| #. text classifier: predict (single-message batches, #x) (#  | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 1.53 | 1.68 | +9.8% |
| #. JSON parse (fixed document, #x) (# runs) | bytecode VM : # us/run # runs/s # parse/s | 1 | 14384.03 | 11400.97 | -20.7% |
| #. JSON parse (fixed document, #x) (# runs) | (compile once: # us) | 1 | 274.3 | 607.0 | +121.3% |
| #. JSON parse (fixed document, #x) (# runs) | native C : # us/run # runs/s # parse/s | 1 | 1433.80 | 1309.27 | -8.7% |
| #. JSON parse (fixed document, #x) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 10.03 | 8.71 | -13.2% |
| #. tensor matmul #x# F# (pure-C kernel) (# runs) | bytecode VM : # us/run # runs/s | 1 | 946.85 | 764.16 | -19.3% |
| #. tensor matmul #x# F# (pure-C kernel) (# runs) | (compile once: # us) | 1 | 45.1 | 138.6 | +207.3% |
| #. tensor matmul #x# F# (pure-C kernel) (# runs) | native C : # us/run # runs/s | 1 | 709.63 | 443.42 | -37.5% |
| #. tensor matmul #x# F# (pure-C kernel) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 1.33 | 1.72 | +29.3% |
| #. tensor matmul #x# F# (CBLAS-accelerated kernel) (# runs) | bytecode VM : # us/run # runs/s | 1 | 806.78 | 602.09 | -25.4% |
| #. tensor matmul #x# F# (CBLAS-accelerated kernel) (# runs) | (compile once: # us) | 1 | 47.6 | 110.4 | +131.9% |
| #. tensor matmul #x# F# (CBLAS-accelerated kernel) (# runs) | native C : # us/run # runs/s | 1 | 252.22 | 15.42 | -93.9% |
| #. tensor matmul #x# F# (CBLAS-accelerated kernel) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 3.20 | 39.05 | +1120.3% |
| #. keyed: Set[K] hand-written __hash__/__eq__ (n=#k) (# runs | bytecode VM : # us/run # runs/s | 1 | 4563.28 | 3570.98 | -21.7% |
| #. keyed: Set[K] hand-written __hash__/__eq__ (n=#k) (# runs | (compile once: # us) | 1 | 32.8 | 85.8 | +161.6% |
| #. keyed: Set[K] hand-written __hash__/__eq__ (n=#k) (# runs | native C : # us/run # runs/s | 1 | 449.62 | 169.24 | -62.4% |
| #. keyed: Set[K] hand-written __hash__/__eq__ (n=#k) (# runs | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 10.15 | 21.10 | +107.9% |
| #. keyed: Set[K] @derive[eq, hash] (n=#k) (# runs) | bytecode VM : # us/run # runs/s | 1 | 5100.01 | 1897.65 | -62.8% |
| #. keyed: Set[K] @derive[eq, hash] (n=#k) (# runs) | (compile once: # us) | 1 | 48.5 | 104.2 | +114.8% |
| #. keyed: Set[K] @derive[eq, hash] (n=#k) (# runs) | native C : # us/run # runs/s | 1 | 733.06 | 440.19 | -40.0% |
| #. keyed: Set[K] @derive[eq, hash] (n=#k) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 6.96 | 4.31 | -38.1% |
| #. keyed: Set[int] baseline (n=#k) (# runs) | bytecode VM : # us/run # runs/s | 1 | 1217.89 | 1073.33 | -11.9% |
| #. keyed: Set[int] baseline (n=#k) (# runs) | (compile once: # us) | 1 | 26.4 | 119.8 | +353.8% |
| #. keyed: Set[int] baseline (n=#k) (# runs) | native C : # us/run # runs/s | 1 | 667.04 | 277.54 | -58.4% |
| #. keyed: Set[int] baseline (n=#k) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 1.83 | 3.87 | +111.5% |
| #. keyed: Dict[K, int] hand-written dunders (n=#k) (# runs) | bytecode VM : # us/run # runs/s | 1 | 3799.89 | 3847.70 | +1.3% |
| #. keyed: Dict[K, int] hand-written dunders (n=#k) (# runs) | (compile once: # us) | 1 | 27.2 | 87.6 | +222.1% |
| #. keyed: Dict[K, int] hand-written dunders (n=#k) (# runs) | native C : # us/run # runs/s | 1 | 500.86 | 257.32 | -48.6% |
| #. keyed: Dict[K, int] hand-written dunders (n=#k) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 7.59 | 14.95 | +97.0% |
| #. keyed: control -- K(i) built, Set[int] keyed by k.x (n=#k | bytecode VM : # us/run # runs/s | 1 | 1918.96 | 1430.06 | -25.5% |
| #. keyed: control -- K(i) built, Set[int] keyed by k.x (n=#k | (compile once: # us) | 1 | 50.4 | 106.8 | +111.9% |
| #. keyed: control -- K(i) built, Set[int] keyed by k.x (n=#k | native C : # us/run # runs/s | 1 | 557.95 | 298.38 | -46.5% |
| #. keyed: control -- K(i) built, Set[int] keyed by k.x (n=#k | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 3.44 | 4.79 | +39.2% |
| #. parallel for (CPU-bound, # slots x #-step LCG; single sch | bytecode VM : # us/run # runs/s # slots/s | 1 | 24892.55 | 18789.84 | -24.5% |
| #. parallel for (CPU-bound, # slots x #-step LCG; single sch | (compile once: # us) | 1 | 38.8 | 95.3 | +145.6% |
| #. parallel for (CPU-bound, # slots x #-step LCG; single sch | native C : # us/run # runs/s # slots/s | 1 | 2226.81 | 1922.19 | -13.7% |
| #. parallel for (CPU-bound, # slots x #-step LCG; single sch | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 11.18 | 9.78 | -12.5% |
| #. spawn fan-out/join in a Domain (# CPU-bound children; sin | bytecode VM : # us/run # runs/s # children/s | 1 | 6596.40 | 5107.99 | -22.6% |
| #. spawn fan-out/join in a Domain (# CPU-bound children; sin | (compile once: # us) | 1 | 26.7 | 153.0 | +473.0% |
| #. spawn fan-out/join in a Domain (# CPU-bound children; sin | native C : # us/run # runs/s # children/s | 1 | 787.27 | 555.51 | -29.4% |
| #. spawn fan-out/join in a Domain (# CPU-bound children; sin | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 8.38 | 9.20 | +9.8% |
| #. keyed: Dict[int, int] baseline (n=#k) (# runs) | bytecode VM : # us/run # runs/s | 1 | 1091.84 | 891.99 | -18.3% |
| #. keyed: Dict[int, int] baseline (n=#k) (# runs) | (compile once: # us) | 1 | 32.6 | 92.1 | +182.5% |
| #. keyed: Dict[int, int] baseline (n=#k) (# runs) | native C : # us/run # runs/s | 1 | 561.95 | 367.17 | -34.7% |
| #. keyed: Dict[int, int] baseline (n=#k) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 1.94 | 2.43 | +25.3% |
| S#. List[int]: append, index read, index write, iterate, sli | n=# VM # ns/op native # ns/op (#x) | 2 | 80.6 | 34.9 | -56.7% |
| S#. List[int]: append, index read, index write, iterate, sli | n=# VM # ns/op native # ns/op (#x) | 2 | 31.2 | 34.4 | +10.3% |
| S#. List[int]: append, index read, index write, iterate, sli | n=# VM # ns/op native # ns/op (#x) | 2 | 29.0 | 33.4 | +15.2% |
| S#. List[int]: append, index read, index write, iterate, sli | n=# VM # ns/op native # ns/op (#x) | 2 | 27.4 | 34.7 | +26.6% |
| S#. Set[int]: add, lookup (`in`) | n=# VM # ns/op native # ns/op (#x) | 2 | 173.1 | 59.3 | -65.7% |
| S#. Set[int]: add, lookup (`in`) | n=# VM # ns/op native # ns/op (#x) | 2 | 64.8 | 62.9 | -2.9% |
| S#. Set[int]: add, lookup (`in`) | n=# VM # ns/op native # ns/op (#x) | 2 | 57.4 | 66.9 | +16.6% |
| S#. Dict[int, int]: set, get, `in` | n=# VM # ns/op native # ns/op (#x) | 2 | 115.3 | 36.6 | -68.3% |
| S#. Dict[int, int]: set, get, `in` | n=# VM # ns/op native # ns/op (#x) | 2 | 40.8 | 38.2 | -6.4% |
| S#. Dict[int, int]: set, get, `in` | n=# VM # ns/op native # ns/op (#x) | 2 | 37.8 | 42.4 | +12.2% |
| S#. Dict[str, int]: set, get, `in` (key built by str(i)) | n=# VM # ns/op native # ns/op (#x) | 2 | 155.9 | 82.4 | -47.1% |
| S#. Dict[str, int]: set, get, `in` (key built by str(i)) | n=# VM # ns/op native # ns/op (#x) | 2 | 82.3 | 75.5 | -8.3% |
| S#. Dict[str, int]: set, get, `in` (key built by str(i)) | n=# VM # ns/op native # ns/op (#x) | 2 | 79.4 | 75.0 | -5.5% |
| S#. str: concat in a loop, split, join | n=# VM # ns/op native # ns/op (#x) | 2 | 140.6 | 36.5 | -74.0% |
| S#. str: concat in a loop, split, join | n=# VM # ns/op native # ns/op (#x) | 2 | 399.6 | 706.1 | +76.7% |
| A#. integer hash (#-step LCG x repeat) (# spins x # kernels, | bytecode VM : # us/kernel # kernels/s | 1 | 3.862 | 2.770 | -28.3% |
| A#. integer hash (#-step LCG x repeat) (# spins x # kernels, | native C : # us/kernel # kernels/s | 1 | 0.367 | 0.278 | -24.3% |
| A#. integer hash (#-step LCG x repeat) (# spins x # kernels, | C speedup : #x vs VM | 1 | 10.52 | 9.96 | -5.3% |
| A#. recursion (fibonacci x repeat) (# spins x # kernels, flo | bytecode VM : # us/kernel # kernels/s | 1 | 105.673 | 98.969 | -6.3% |
| A#. recursion (fibonacci x repeat) (# spins x # kernels, flo | native C : # us/kernel # kernels/s | 1 | 2.485 | 2.178 | -12.4% |
| A#. recursion (fibonacci x repeat) (# spins x # kernels, flo | C speedup : #x vs VM | 1 | 42.52 | 45.45 | +6.9% |
| A#. float kernel (mandelbrot escape x repeat) (# spins x # k | bytecode VM : # us/kernel # kernels/s | 1 | 6.403 | 4.463 | -30.3% |
| A#. float kernel (mandelbrot escape x repeat) (# spins x # k | native C : # us/kernel # kernels/s | 1 | 0.228 | 0.120 | -47.4% |
| A#. float kernel (mandelbrot escape x repeat) (# spins x # k | C speedup : #x vs VM | 1 | 28.13 | 37.10 | +31.9% |
| A#. list build+sum (#-element x repeat) (# spins x # kernels | bytecode VM : # us/kernel # kernels/s | 1 | 4.211 | 4.655 | +10.5% |
| A#. list build+sum (#-element x repeat) (# spins x # kernels | native C : # us/kernel # kernels/s | 1 | 0.206 | 0.068 | -67.0% |
| A#. list build+sum (#-element x repeat) (# spins x # kernels | C speedup : #x vs VM | 1 | 20.41 | 68.50 | +235.6% |

193 line(s) paired (42 unchanged and omitted; a row shows the FIRST number that differs on its line), 10 current line(s) with no baseline partner.

##### bench_multicore

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| yield n=# # tasks x # # s # Mops/s speedup #x | yield n=# # tasks x # # s # Mops/s speedup #x | 4 | 0.7722 | 0.7702 | -0.3% |
| yield n=# # tasks x # # s # Mops/s speedup #x | yield n=# # tasks x # # s # Mops/s speedup #x | 4 | 0.3904 | 0.3896 | -0.2% |
| yield n=# # tasks x # # s # Mops/s speedup #x | yield n=# # tasks x # # s # Mops/s speedup #x | 4 | 0.2096 | 0.1950 | -7.0% |
| yield n=# # tasks x # # s # Mops/s speedup #x | yield n=# # tasks x # # s # Mops/s speedup #x | 4 | 0.1054 | 0.1066 | +1.1% |
| yield n=# # tasks x # # s # Mops/s speedup #x | yield n=# # tasks x # # s # Mops/s speedup #x | 4 | 0.0580 | 0.0616 | +6.2% |
| spawn n=# # nodes # s # Mops/s speedup #x | spawn n=# # nodes # s # Mops/s speedup #x | 3 | 0.4557 | 0.4569 | +0.3% |
| spawn n=# # nodes # s # Mops/s speedup #x | spawn n=# # nodes # s # Mops/s speedup #x | 3 | 0.2931 | 0.3315 | +13.1% |
| spawn n=# # nodes # s # Mops/s speedup #x | spawn n=# # nodes # s # Mops/s speedup #x | 3 | 0.1861 | 0.1897 | +1.9% |
| spawn n=# # nodes # s # Mops/s speedup #x | spawn n=# # nodes # s # Mops/s speedup #x | 3 | 0.1374 | 0.1350 | -1.7% |
| spawn n=# # nodes # s # Mops/s speedup #x | spawn n=# # nodes # s # Mops/s speedup #x | 3 | 0.1833 | 0.1758 | -4.1% |
| pingpong n=# # pair x # rt # s # Mops/s speedup #x rt latenc | pingpong n=# # pair x # rt # s # Mops/s speedup #x rt latency # ns (local mailbox, no bus) | 4 | 0.0164 | 0.0162 | -1.2% |
| pingpong n=# # pair x # rt # s # Mops/s speedup #x rt latenc | pingpong n=# # pair x # rt # s # Mops/s speedup #x rt latency # ns (via bus) | 4 | 1.5272 | 1.4996 | -1.8% |
| pingpong n=# # pairs x # rt # s # Mops/s speedup #x rt laten | pingpong n=# # pairs x # rt # s # Mops/s speedup #x rt latency # ns (via bus) | 4 | 0.4076 | 0.3352 | -17.8% |
| pingpong n=# # pairs x # rt # s # Mops/s speedup #x rt laten | pingpong n=# # pairs x # rt # s # Mops/s speedup #x rt latency # ns (via bus) | 4 | 1.0109 | 0.8047 | -20.4% |
| pingpong n=# # pairs x # rt # s # Mops/s speedup #x rt laten | pingpong n=# # pairs x # rt # s # Mops/s speedup #x rt latency # ns (via bus) | 4 | 1.5784 | 1.3030 | -17.4% |
| imbalance n=# # tasks, steal on # s # Mops/s speedup #x | imbalance n=# # tasks, steal on # s # Mops/s speedup #x | 3 | 0.5174 | 0.5055 | -2.3% |
| imbalance n=# # tasks, steal on # s # Mops/s speedup #x stea | imbalance n=# # tasks, steal on # s # Mops/s speedup #x steal off # s (on/off #x) | 3 | 0.2232 | 0.2178 | -2.4% |
| imbalance n=# # tasks, steal on # s # Mops/s speedup #x stea | imbalance n=# # tasks, steal on # s # Mops/s speedup #x steal off # s (on/off #x) | 3 | 0.1201 | 0.1135 | -5.5% |
| imbalance n=# # tasks, steal on # s # Mops/s speedup #x stea | imbalance n=# # tasks, steal on # s # Mops/s speedup #x steal off # s (on/off #x) | 3 | 0.0747 | 0.0735 | -1.6% |
| imbalance n=# # tasks, steal on # s # Mops/s speedup #x stea | imbalance n=# # tasks, steal on # s # Mops/s speedup #x steal off # s (on/off #x) | 3 | 0.1780 | 0.1980 | +11.2% |
| yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x | yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x idled-out #/# | 4 | 0.7300 | 0.7311 | +0.2% |
| yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x | yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x idled-out #/# | 4 | 0.3660 | 0.3679 | +0.5% |
| yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x | yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x idled-out #/# | 4 | 0.1853 | 0.1937 | +4.5% |
| yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x | yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x idled-out #/# | 4 | 0.0956 | 0.0974 | +1.9% |
| yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x | yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x idled-out #/# | 4 | 0.0486 | 0.0489 | +0.6% |
| spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idl | spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idled-out #/# | 3 | 0.3853 | 0.3867 | +0.4% |
| spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idl | spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idled-out #/# | 3 | 0.2707 | 0.2469 | -8.8% |
| spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idl | spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idled-out #/# | 3 | 0.1788 | 0.1467 | -18.0% |
| spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idl | spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idled-out #/# | 3 | 0.1326 | 0.1179 | -11.1% |
| spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idl | spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idled-out #/# | 3 | 0.0748 | 0.0770 | +2.9% |
| pingpong/u n=# # pair x # rt # s # Mops/s speedup #x vs pair | pingpong/u n=# # pair x # rt # s # Mops/s speedup #x vs paired #x rt latency # ns (local mailbox, no bus) | 4 | 0.0083 | 0.0084 | +1.2% |
| pingpong/u n=# # pair x # rt # s # Mops/s speedup #x vs pair | pingpong/u n=# # pair x # rt # s # Mops/s speedup #x vs paired #x rt latency # ns (via bus) | 4 | 1.7375 | 0.2106 | -87.9% |
| pingpong/u n=# # pairs x # rt # s # Mops/s speedup #x vs pai | pingpong/u n=# # pairs x # rt # s # Mops/s speedup #x vs paired #x rt latency # ns (via bus) | 4 | 0.1999 | 0.3079 | +54.0% |
| pingpong/u n=# # pairs x # rt # s # Mops/s speedup #x vs pai | pingpong/u n=# # pairs x # rt # s # Mops/s speedup #x vs paired #x rt latency # ns (via bus) | 4 | 0.6202 | 0.1368 | -77.9% |
| pingpong/u n=# # pairs x # rt # s # Mops/s speedup #x vs pai | pingpong/u n=# # pairs x # rt # s # Mops/s speedup #x vs paired #x rt latency # ns (via bus) | 4 | 1.0298 | 0.4680 | -54.6% |
| imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs | imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs paired #x | 3 | 0.5300 | 0.4172 | -21.3% |
| imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs | imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs paired #x steal off # s (on/off #x) idled-out #/# | 3 | 0.2146 | 0.2150 | +0.2% |
| imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs | imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs paired #x steal off # s (on/off #x) idled-out #/# | 3 | 0.1192 | 0.1113 | -6.6% |
| imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs | imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs paired #x steal off # s (on/off #x) idled-out #/# | 3 | 0.0728 | 0.0749 | +2.9% |
| imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs | imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs paired #x steal off # s (on/off #x) idled-out #/# | 3 | 0.1831 | 0.1983 | +8.3% |

41 line(s) paired (1 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

##### bench_ptrie

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| insert : # ns/op # M/s (with GC) ~# live bytes/key | insert : # ns/op # M/s (with GC) ~# live bytes/key | 1 | 155.4 | 155.6 | +0.1% |
| find hit : # ns/find # M/s | find hit : # ns/find # M/s | 1 | 60.9 | 57.6 | -5.4% |
| find miss: # ns/find # M/s | find miss: # ns/find # M/s | 1 | 30.2 | 29.7 | -1.7% |
| replace : # ns/op # M/s (with GC; reclaim is # ns/op of that | replace : # ns/op # M/s (with GC; reclaim is # ns/op of that) | 1 | 220.1 | 218.1 | -0.9% |
| reclaim : # ns/call over # calls, steady pending ~# nodes | reclaim : # ns/call over # calls, steady pending ~# nodes | 1 | 16568.0 | 15624.7 | -5.7% |
| insert : # ns/op # M/s (compute only, no GC) | insert : # ns/op # M/s (compute only, no GC) | 1 | 281.4 | 276.4 | -1.8% |
| allocation traffic (malloc+free of #-byte node blocks): | # pairs/op : # ns/op | 2 | 11.5 | 8.2 | -28.7% |
| interpretation (is Phase # warranted?): | - reclamation is #% of write cost (freeing scattered nodes); | 1 | 29 | 28 | -3.4% |

17 line(s) paired (9 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

##### bench_regex

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| literal-run, group # only # # | literal-run, group # only # # | 2 | 10.28 | 10.03 | -2.4% |
| alternation*, group # only # # | alternation*, group # only # # | 2 | 8.54 | 8.77 | +2.7% |
| class+digits, group # only # # | class+digits, group # only # # | 2 | 10.78 | 10.80 | +0.2% |
| non-quantified groups # # | non-quantified groups # # | 1 | 26.37 | 26.35 | -0.1% |
| quantified group (ab)+ # # | quantified group (ab)+ # # | 1 | 11.63 | 11.91 | +2.4% |
| quantified group (\d+)(,\d+)* # # | quantified group (\d+)(,\d+)* # # | 1 | 16.59 | 16.70 | +0.7% |
| nested quantified ((a\|b)c)* # # | nested quantified ((a\|b)c)* # # | 1 | 16.61 | 16.19 | -2.5% |
| scanner (# rules) # # | scanner (# rules) # # | 2 | 11.95 | 11.91 | -0.3% |

9 line(s) paired (1 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

##### bench_task_park

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| total : # s | total : # s | 1 | 0.0187 | 0.0172 | -8.0% |
| per cycle : # ns | per cycle : # ns | 1 | 93.5 | 86.2 | -7.8% |

3 line(s) paired (1 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

#### How to reproduce

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build build-rel -j8
tools/bench_report.sh --build-dir build-rel --out docs/reports/0.1.2/bench
```

Every bench binary above was run under `tools/memcap.sh`'s cage (8 GiB / 600s by default -- VELO_BENCH_REPORT_MEM_KB / VELO_BENCH_REPORT_TIMEOUT_S override it), matching this repo's "cage anything that runs generated or known-broken code" rule (bench_lang_eval compiles AND runs ~23 embedded domain.velo programs, both interpreted and natively-compiled).

## memory

Status: ok, 376s.

Full output: [`memory-20261030T181539Z.md`](memory-20261030T181539Z.md)

| Field | Value |
|---|---|
| Per-run cage | 4194304 KB RSS cap (cgroup MemoryMax), 60s clock |
| Live at exit | LSan, ASan build build-asan |
| Delta baseline | 0.1.1 |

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
| ack | 10332 | 1896 | 2024/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | -20 / -60 | VM exit 61; native exit 61 |
| align | 10336 | 1936 | 40/131072 | 128/132096 | struct 336B, future 1 | 0 / 0 | 0.00 | 0.00 | -112 / -24 | VM exit 78; native exit 78 |
| args_echo | - | - | - | - | - | - | - | - | - | skipped: main takes arguments |
| arithmetic | 10280 | 1936 | 40/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | -80 / -16 |  |
| array | 10260 | 1972 | 440/66560 | 1344/65536 | array 7, range 1 | 0 / 0 | 0.00 | 0.00 | -84 / +0 | VM exit 18; native exit 18 |
| array_cross_container | 10464 | 1948 | 368/196864 | 704/133120 | list 1, array 4, struct 56B, string 1, dict 1, future 8 | 0 / 0 | 0.00 | 0.00 | -8 / -8 | VM exit 205; native exit 205 |
| array_cross_region | 10340 | 1936 | 104/131072 | 592/131584 | array 4, struct 32B, future 4 | 0 / 0 | 0.00 | 0.00 | -100 / -40 | VM exit 194; native exit 194 |
| array_iteration | 10268 | 1976 | 176/66560 | 576/65536 | array 3 | 0 / 0 | 0.00 | 0.00 | -144 / +8 | VM exit 20; native exit 20 |
| async_await_loop | 10364 | 1936 | 104/131072 | 0/0 | future 1 | 0 / 0 | 0.00 | 0.00 | -32 / -20 | VM exit 146; native exit 146 |
| async_await_reread | 10352 | 1936 | 40/131072 | 0/0 | future 1 | 0 / 0 | 0.00 | 0.00 | +88 / -20 | VM exit 63; native exit 63 |
| async_await_scalar | 10444 | 1936 | 48/131072 | 0/0 | future 2 | 0 / 0 | 0.00 | 0.00 | +348 / -24 | VM exit 47; native exit 47 |
| async_await_string | 10368 | 1976 | 32/131072 | 48/131584 | string 1, future 1 | 0 / 0 | 0.00 | 0.00 | -12 / +16 | VM exit 12; native exit 12 |
| async_bare_container | 10480 | 1980 | 160/132096 | 288/132096 | string 2, dict 1, set 1, future 1 | 0 / 0 | 0.00 | 0.00 | +136 / +16 | VM exit 33; native exit 33 |
| async_bare_list | 10256 | 1936 | 40/131072 | 144/66560 | list 2, string 2, future 1 | 0 / 0 | 0.00 | 0.00 | -84 / -20 | VM exit 7; native exit 7 |
| async_bare_struct_containers | 10316 | 1920 | 160/131584 | 536/132096 | list 1, struct 120B, string 2, dict 1, future 2 | 0 / 0 | 0.00 | 0.00 | -72 / -36 | VM exit 24; native exit 24 |
| async_file | 10460 | 1984 | 264/66560 | 288/65536 | list 1, string 3 | 0 / 0 | 0.00 | 0.00 | -12 / +16 | VM exit 3; native exit 3 |
| async_grandchild_byref_arg | 10460 | 1980 | 32/196608 | 128/66048 | list 1, future 1 | 0 / 0 | 0.01 | 0.00 | +116 / +24 | VM exit 7; native exit 7 |
| async_grandchildren | 10328 | 1980 | 24/262144 | 0/0 | future 1 | 0 / 0 | 0.00 | 0.00 | -40 / +24 | VM exit 4; native exit 4 |
| async_guard | 10284 | 1936 | 192/65536 | 88/65536 | list 1, struct 24B | 0 / 0 | 0.00 | 0.00 | +24 / -20 | VM exit 22; native exit 22 |
| async_match_collection | 10140 | 1936 | 160/65792 | 368/65536 | list 1, dict 1 | 0 / 0 | 0.00 | 0.00 | -240 / -20 | VM exit 27; native exit 27 |
| async_math | 10328 | 2468 | 88/65536 | 0/0 | range 1 | 0 / 0 | 0.01 | 0.00 | -8 / -44 | VM exit 30; native exit 30 |
| async_method | 10304 | 1976 | 88/66560 | 8/66048 | struct 24B | 0 / 0 | 0.00 | 0.00 | -100 / +20 |  |
| async_nested_domains | 10296 | 1936 | 64/262144 | 0/0 | future 3 | 0 / 0 | 0.00 | 0.00 | -132 / -24 | VM exit 112; native exit 112 |
| async_range | 10416 | 1968 | 96/65536 | 0/0 | range 2 | 0 / 0 | 0.00 | 0.00 | +100 / +20 | VM exit 39; native exit 39 |
| async_struct | 10308 | 1968 | 88/65536 | 16/65536 | struct 32B, range 1 | 0 / 0 | 0.00 | 0.00 | +24 / +12 | VM exit 50; native exit 50 |
| async_struct_boundary | 10352 | 1976 | 32/131072 | 16/132096 | struct 64B, future 1 | 0 / 0 | 0.00 | 0.00 | -24 / +16 | VM exit 100; native exit 100 |
| async_struct_container | 10472 | 1936 | 160/132096 | 704/66560 | struct 32B, string 2, dict 1, set 1, future 1 | 0 / 0 | 0.00 | 0.00 | +144 / -28 | VM exit 33; native exit 33 |
| async_struct_dict | 10444 | 1980 | 160/131584 | 541/132096 | struct 80B, string 2, dict 1, future 1 | 0 / 0 | 0.00 | 0.00 | +36 / +28 | VM exit 10; native exit 10 |
| async_struct_graph | 10456 | 1980 | 104/131072 | 272/66048 | struct 96B, future 1 | 0 / 0 | 0.00 | 0.00 | +208 / +16 | VM exit 12; native exit 12 |
| async_struct_list | 10328 | 1936 | 32/131072 | 464/66048 | list 2, struct 32B, string 2, future 1 | 0 / 0 | 0.00 | 0.00 | -44 / -24 | VM exit 8; native exit 8 |
| async_struct_str | 10388 | 1976 | 32/131072 | 48/132096 | struct 64B, string 1, future 1 | 0 / 0 | 0.00 | 0.00 | -24 / +16 | VM exit 9; native exit 9 |
| async_struct_tree | 10328 | 1936 | 96/131072 | 832/66560 | list 4, struct 128B, future 1 | 0 / 0 | 0.00 | 0.00 | -32 / -28 | VM exit 16; native exit 16 |
| async_tally | 10400 | 1936 | 160/65792 | 448/65536 | dict 1, range 1 | 0 / 0 | 0.01 | 0.00 | +44 / -20 | VM exit 6; native exit 6 |
| autograd_basic | 41708 | 1936 | 2928/67811 | 944/65536 | list 213, array 3, struct 8920B, string 94, range 1 | 0 / 0 | 0.05 | 0.00 | +21016 / -36 |  |
| axis_reductions | 10592 | 1936 | 352/67584 | 4224/65536 | array 7, string 47 | 0 / 0 | 0.00 | 0.00 | +288 / -44 | VM exit 39; native exit 39 |
| binary_trees | 10388 | 1936 | 176/65536 | 8176/65536 | struct 16352B | 0 / 0 | 0.00 | 0.00 | +0 / -20 | VM exit 255; native exit 255 |
| bits | 10464 | 1936 | 3344/69632 | 304/65536 | - | 0 / 0 | 0.00 | 0.00 | -36 / -16 | VM exit 8; native exit 8 |
| booleans | 10440 | 1936 | 32/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | +380 / -20 | VM exit 1; native exit 1 |
| bubblesort | 10448 | 1936 | 192/65536 | 1040/65536 | list 1 | 0 / 0 | 0.00 | 0.00 | +52 / -20 | VM exit 93; native exit 93 |
| bytes_basics | 10272 | 1936 | 440/66560 | 336/65536 | list 1, struct 64B, string 6 | 0 / 0 | 0.00 | 0.00 | -220 / -24 | VM exit 42; native exit 42 |
| chan_bounded | 10464 | 1872 | 104/196608 | 0/0 | future 2 | 0 / 0 | 0.00 | 0.00 | +124 / -88 | VM exit 42; native exit 42 |
| chan_close | 10472 | 1936 | 96/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | +124 / -20 | VM exit 3; native exit 3 |
| chan_domain_match | 10360 | 1936 | 64/131072 | 16/65536 | future 2 | 0 / 0 | 0.00 | 0.00 | +4 / -20 | VM exit 42; native exit 42 |
| chan_forwarder | 10108 | 1872 | 120/196608 | 32/67072 | string 1, future 2 | 0 / 0 | 0.00 | 0.00 | -268 / -88 | VM exit 9; native exit 9 |
| chan_owner_backpressure | 10284 | 1936 | 104/131072 | 0/0 | future 1 | 0 / 0 | 0.00 | 0.00 | -216 / -16 | VM exit 10; native exit 10 |
| chan_owner_feeds | 10268 | 1936 | 104/131072 | 0/0 | future 1 | 0 / 0 | 0.00 | 0.00 | -148 / -24 | VM exit 42; native exit 42 |
| chan_owner_recv | 10456 | 1936 | 40/196608 | 0/0 | future 2 | 0 / 0 | 0.00 | 0.00 | +40 / -20 | VM exit 42; native exit 42 |
| chan_producer_branches | 10328 | 1872 | 104/196608 | 0/0 | future 2 | 0 / 0 | 0.00 | 0.00 | -28 / -84 | VM exit 22; native exit 22 |
| chan_recv_byref | 10396 | 1936 | 32/196608 | 32/66048 | string 1, future 2 | 0 / 0 | 0.00 | 0.00 | +160 / -20 | VM exit 11; native exit 11 |
| chan_sync_helper | 10452 | 1936 | 104/131072 | 0/0 | future 1 | 0 / 0 | 0.00 | 0.00 | +28 / -16 | VM exit 42; native exit 42 |
| chan_two_consumers | 10480 | 1936 | 104/327680 | 0/0 | future 4 | 0 / 0 | 0.00 | 0.00 | +116 / -24 | VM exit 100; native exit 100 |
| channels | 10464 | 1932 | 104/327680 | 0/0 | future 4 | 0 / 0 | 0.00 | 0.00 | +120 / -28 | VM exit 6; native exit 6 |
| char_result | 10344 | 1932 | 16/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | -84 / -24 | VM exit 228; native exit 228 |
| classifier_serve | - | - | - | - | - | - | - | - | - | skipped: main takes arguments |
| classifier_train | - | - | - | - | - | - | - | - | - | skipped: main takes arguments |
| closures | 10292 | 1936 | 704/66560 | 128/65536 | struct 64B | 0 / 0 | 0.00 | 0.00 | -48 / -20 | VM exit 42; native exit 42 |
| command_args | 10380 | 1936 | 104/65536 | 464/65536 | list 4 | 0 / 0 | 0.00 | 0.00 | +108 / -20 | VM exit 7; native exit 7 |
| command_dispatch | 10364 | 1936 | 32/65536 | 48/65536 | - | 0 / 0 | 0.00 | 0.00 | +104 / -16 | VM exit 200; native exit 200 |
| compile_reflection | 10348 | 1936 | 176/67584 | 24/65536 | struct 56B | 0 / 0 | 0.00 | 0.00 | -68 / -20 | VM exit 42; native exit 42 |
| comprehension_iterables | 10284 | 1908 | 176/66304 | 994/65536 | list 2, string 6, dict 1, set 2 | 0 / 0 | 0.00 | 0.00 | -76 / -48 | VM exit 31; native exit 31 |
| comprehensions | 10328 | 1908 | 352/66304 | 736/65536 | list 1, dict 1, set 1, range 3 | 0 / 0 | 0.00 | 0.00 | -80 / +12 | VM exit 145; native exit 145 |
| concurrency | 10472 | 1972 | 16/196608 | 0/0 | future 2 | 0 / 0 | 0.00 | 0.00 | +212 / +16 | VM exit 42; native exit 42 |
| const_generics | 10424 | 1936 | 264/66560 | 96/65536 | list 1 | 0 / 0 | 0.00 | 0.00 | +108 / -20 | VM exit 8; native exit 8 |
| const_tables | 10440 | 1936 | 256/66560 | 1576/65536 | list 2, string 1, dict 3, set 1 | 0 / 0 | 0.00 | 0.00 | +44 / -24 | VM exit 30; native exit 30 |
| control_flow | 10288 | 1896 | 104/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | +232 / -56 | VM exit 120; native exit 120 |
| coop_for | 10236 | 1936 | 88/65536 | 0/0 | range 1 | 0 / 0 | 0.00 | 0.00 | +0 / -20 | VM exit 68; native exit 68 |
| coop_for_list | 10312 | 1936 | 112/65536 | 32784/65536 | list 1, range 1 | 0 / 0 | 0.00 | 0.00 | -44 / -20 | VM exit 152; native exit 152 |
| coop_index_scan | 10312 | 1936 | 96/65536 | 80/65536 | list 1, range 1 | 0 / 0 | 0.00 | 0.00 | -40 / -20 | VM exit 100; native exit 100 |
| coop_loop | 10416 | 1936 | 88/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | -12 / -16 | VM exit 68; native exit 68 |
| coop_scan | 10476 | 1936 | 96/65536 | 34/65536 | string 1 | 0 / 0 | 0.00 | 0.00 | +100 / -20 | VM exit 13; native exit 13 |
| coop_search | 10480 | 1936 | 88/65536 | 0/0 | range 1 | 0 / 0 | 0.00 | 0.00 | +100 / -20 | VM exit 42; native exit 42 |
| coop_set | 10480 | 1936 | 128/65792 | 176/65536 | set 1 | 0 / 0 | 0.00 | 0.00 | +472 / -20 | VM exit 100; native exit 100 |
| copy_on_write | 10320 | 1932 | 32/131072 | 72/131584 | list 1, future 1 | 0 / 0 | 0.00 | 0.00 | +124 / -28 | VM exit 7; native exit 7 |
| cuda_hello | 171860 | 147496 | 552/67584 | 12587696/12845245 | list 16, array 6, struct 232B, string 16, range 2 | 0 / 0 | 0.31 | 0.15 | n/a / n/a |  |
| dataflow | 10408 | 1936 | 40/196608 | 0/0 | future 2 | 0 / 0 | 0.00 | 0.00 | -40 / -20 | VM exit 60; native exit 60 |
| datasets_demo | 12012 | 1972 | 1232/68608 | 192/65536 | list 2, struct 32B | 0 / 0 | 0.00 | 0.00 | +236 / -52 | VM exit 3; native exit 3 |
| datetime | 11268 | 1948 | 240/65536 | 352/65536 | struct 320B, string 1 | 0 / 0 | 0.00 | 0.00 | +212 / -48 | VM exit 210; native exit 210 |
| default_args | 10464 | 1936 | 440/66560 | 800/65536 | string 5, range 3 | 0 / 0 | 0.00 | 0.00 | -60 / -20 | VM exit 54; native exit 54 |
| deferred_gate | 10316 | 1976 | 264/199680 | 16/131072 | future 2 | 0 / 0 | 0.01 | 0.01 | -96 / +20 |  |
| derive | 10444 | 1936 | 352/66560 | 312/65536 | struct 304B | 0 / 0 | 0.00 | 0.00 | +36 / -24 | VM exit 42; native exit 42 |
| derive_iter | 11164 | 1936 | 440/68096 | 3200/65536 | list 15, struct 784B, set 5 | 0 / 0 | 0.00 | 0.00 | +768 / +20 | VM exit 42; native exit 42 |
| derive_name | 10428 | 1904 | 88/66560 | 240/65536 | string 3 | 0 / 0 | 0.00 | 0.00 | +64 / -52 | VM exit 10; native exit 10 |
| dict_compare | 10276 | 1936 | 792/67840 | 1472/65536 | string 4, dict 5 | 0 / 0 | 0.00 | 0.00 | -60 / -24 | VM exit 42; native exit 42 |
| dict_int_match | 10424 | 1936 | 160/65792 | 224/65536 | dict 1 | 0 / 0 | 0.00 | 0.00 | -36 / -20 | VM exit 42; native exit 42 |
| dict_int_mutate | 10464 | 1936 | 160/65792 | 224/65536 | dict 1 | 0 / 0 | 0.00 | 0.00 | +180 / +44 | VM exit 21; native exit 21 |
| dicts | 10396 | 1936 | 160/65792 | 336/65536 | dict 1 | 0 / 0 | 0.00 | 0.00 | +48 / -20 | VM exit 19; native exit 19 |
| domain_deadline | 10320 | 1936 | 88/197632 | 0/0 | future 2 | 0 / 0 | 0.05 | 0.05 | -12 / -20 | VM exit 7; native exit 7 |
| domain_escape_error | 10280 | 1936 | 352/199680 | 112/131072 | struct 32B, string 1, future 1 | 0 / 0 | 0.20 | 0.20 | +112 / -36 | VM exit 3; native exit 3 |
| domain_in_loop | 10380 | 1936 | 96/131072 | 0/0 | range 1, future 1 | 0 / 0 | 0.00 | 0.00 | +120 / -20 | VM exit 42; native exit 42 |
| domain_sleep | 10484 | 1936 | 32/131072 | 0/0 | future 1 | 0 / 0 | 0.00 | 0.00 | +56 / -20 | VM exit 9; native exit 9 |
| dotted | 10620 | 2244 | 32/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | -20 / -8 | VM exit 11; native exit 11 |
| double_buffer | 10288 | 1936 | 112/198656 | 128/131072 | string 2, future 2 | 0 / 0 | 0.00 | 0.00 | -48 / -24 | VM exit 60; native exit 60 |
| echo_server | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| elementwise_kernels | 18820 | 2548 | 5064/66560 | 3520/65536 | list 60, array 9, struct 1952B, string 24, range 2 | 0 / 0 | 0.02 | 0.00 | +4808 / -248 |  |
| entry_fallible_str_faults | 10312 | 1936 | 24/131072 | 112/65536 | list 1, struct 24B | 0 / 0 | 0.00 | 0.00 | -80 / -20 | VM exit 1; native exit 1 |
| entry_none_result | 10460 | 1936 | 88/66560 | 16/65536 | - | 0 / 0 | 0.00 | 0.00 | +20 / -20 |  |
| enum_main | 10288 | 1936 | 32/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | +68 / -12 | VM exit 2; native exit 2 |
| enums | 10260 | 1936 | 32/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | +12 / -12 | VM exit 2; native exit 2 |
| errors | 10320 | 1936 | 264/66560 | 80/65536 | struct 48B | 0 / 0 | 0.00 | 0.00 | -128 / -24 | VM exit 106; native exit 106 |
| escape_join | 10304 | 1936 | 88/263168 | 72/131072 | struct 24B, future 2 | 0 / 0 | 0.01 | 0.00 | -104 / -20 | VM exit 7; native exit 7 |
| expr_tree | 10328 | 1936 | 376/65616 | 352/65536 | list 2, struct 160B | 0 / 0 | 0.00 | 0.00 | -348 / -24 | VM exit 9; native exit 9 |
| extern_bool | 10436 | 1936 | 440/66560 | 64/65536 | - | 0 / 0 | 0.00 | 0.00 | +92 / -20 | VM exit 1; native exit 1 |
| extern_out | 10476 | 2300 | 56/65536 | 16/65536 | list 2 | 0 / 0 | 0.00 | 0.00 | +76 / -220 | VM exit 192; native exit 192 |
| extern_view | 10492 | 1936 | 352/66560 | 96/65536 | string 3 | 0 / 0 | 0.00 | 0.00 | -8 / -20 | VM exit 127; native exit 127 |
| fallible_generator | 10648 | 1908 | 208/65536 | 192/65536 | list 1, struct 24B, range 3 | 0 / 0 | 0.00 | 0.00 | +648 / -52 | VM exit 23; native exit 23 |
| fallible_tuple | 10448 | 1860 | 256/131072 | 128/132096 | list 2, struct 80B, string 3, future 2 | 0 / 0 | 0.00 | 0.00 | +44 / -112 | VM exit 117; native exit 117 |
| fanout | 10372 | 1936 | 104/131072 | 0/0 | range 1, future 1 | 0 / 0 | 0.00 | 0.00 | +140 / -20 | VM exit 29; native exit 29 |
| fanout_list | 10308 | 1872 | 112/131072 | 72/65536 | list 1, future 1 | 0 / 0 | 0.00 | 0.00 | +180 / -84 | VM exit 120; native exit 120 |
| field_defaults | 10460 | 1936 | 48/65536 | 136/65536 | struct 120B | 0 / 0 | 0.00 | 0.00 | +64 / -20 | VM exit 160; native exit 160 |
| flags_enum | 10444 | 1936 | 40/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | -60 / -8 | VM exit 37; native exit 37 |
| function_value_tables | 10332 | 1936 | 528/67840 | 1904/65536 | list 3, struct 224B, string 18, dict 1, range 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a |  |
| functions | 10308 | 1932 | 176/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | -100 / -20 | VM exit 66; native exit 66 |
| gather_sum | 10368 | 1936 | 96/131072 | 0/0 | range 1, future 1 | 0 / 0 | 0.00 | 0.00 | +128 / -16 | VM exit 29; native exit 29 |
| generator_tasks | 10288 | 1936 | 96/65536 | 144/65536 | list 1, range 2 | 0 / 0 | 0.00 | 0.00 | +28 / -20 | VM exit 34; native exit 34 |
| generic_struct_cross | 10484 | 1936 | 24/131072 | 8/132096 | struct 48B, future 1 | 0 / 0 | 0.00 | 0.00 | +12 / -24 | VM exit 30; native exit 30 |
| generic_struct_graph_cross | 10204 | 1980 | 40/131072 | 272/66048 | struct 128B, future 1 | 0 / 0 | 0.00 | 0.00 | -52 / +16 | VM exit 60; native exit 60 |
| generics | 10332 | 1936 | 48/65536 | 128/65536 | list 1, struct 80B | 0 / 0 | 0.00 | 0.00 | -104 / -16 | VM exit 65; native exit 65 |
| grad_descent | 45420 | 7020 | 3176/67872 | 191016/196608 | list 310, array 1009, struct 11176B, string 132, range 303 | 0 / 0 | 0.05 | 0.00 | +24020 / +180 |  |
| http_counter | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| http_hello | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| http_parse | 18052 | 1952 | 688/69632 | 3552/65536 | list 7, struct 416B, string 47 | 0 / 0 | 0.02 | 0.00 | +1516 / -4 | VM exit 15; native exit 15 |
| http_response | 17860 | 1936 | 416/69632 | 5904/65536 | list 10, struct 880B, string 36 | 0 / 0 | 0.02 | 0.00 | +1528 / -96 | VM exit 161; native exit 161 |
| http_routes | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| inline_await | 10324 | 1936 | 96/131072 | 0/0 | range 1, future 1 | 0 / 0 | 0.00 | 0.00 | -8 / -20 | VM exit 30; native exit 30 |
| lambda_in_async | 10480 | 1936 | 120/131072 | 32/65536 | struct 32B, future 1 | 0 / 0 | 0.00 | 0.00 | +60 / -24 | VM exit 120; native exit 120 |
| linked_list | 10456 | 1936 | 80/65536 | 48/65536 | struct 96B | 0 / 0 | 0.00 | 0.00 | +80 / -20 | VM exit 60; native exit 60 |
| list_of_sums | 10372 | 1988 | 136/131184 | 400/66048 | list 1, struct 88B, future 1 | 0 / 0 | 0.00 | 0.00 | +112 / +20 | VM exit 59; native exit 59 |
| list_str_compare | 10308 | 1936 | 352/66560 | 592/65536 | list 3, string 4 | 0 / 0 | 0.00 | 0.00 | -96 / -20 | VM exit 42; native exit 42 |
| lists | 10452 | 1936 | 112/65536 | 96/65536 | list 1 | 0 / 0 | 0.00 | 0.00 | +360 / -20 | VM exit 118; native exit 118 |
| macro_item | 14528 | 1904 | 88/66560 | 48/65536 | list 23, struct 856B, string 5 | 0 / 0 | 0.01 | 0.00 | +2388 / -52 | VM exit 34; native exit 34 |
| macro_procedural | 14612 | 1936 | 88/66560 | 240/65536 | list 2, struct 96B, string 3 | 0 / 0 | 0.01 | 0.00 | +2628 / -20 | VM exit 20; native exit 20 |
| macro_template | 10340 | 1936 | 264/66560 | 496/65536 | string 7 | 0 / 0 | 0.00 | 0.00 | -68 / -16 |  |
| mandelbrot | 10328 | 1936 | 272/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | +56 / -20 | VM exit 174; native exit 174 |
| match_captures | 10372 | 1936 | 184/65536 | 160/65536 | list 1, struct 32B | 0 / 0 | 0.00 | 0.00 | -60 / -20 | VM exit 30; native exit 30 |
| match_park | 10308 | 1904 | 32/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | -108 / -52 | VM exit 42; native exit 42 |
| match_strings | 10232 | 1936 | 40/65536 | 320/65536 | - | 0 / 0 | 0.00 | 0.00 | -84 / -20 | VM exit 14; native exit 14 |
| math | 10696 | 2508 | 48/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | -192 / -8 | VM exit 11; native exit 11 |
| matmul | 10940 | 1920 | 320/69632 | 1824/65536 | array 7, string 15 | 0 / 0 | 0.00 | 0.00 | +340 / -60 | VM exit 164; native exit 164 |
| mixed_native | 10316 | 1936 | 112/65536 | 16/65536 | struct 32B, range 1 | 0 / 0 | 0.00 | 0.00 | +76 / -20 | VM exit 10; native exit 10 |
| model_roundtrip | 14044 | 1980 | 912/68096 | 6448/65536 | list 6, array 12, struct 192B, string 48, dict 2 | 0 / 0 | 0.01 | 0.00 | +1060 / -240 |  |
| multi_generic_struct_cross | 10164 | 1932 | 32/131072 | 40/132096 | struct 72B, future 1 | 0 / 0 | 0.00 | 0.00 | -200 / -28 | VM exit 32; native exit 32 |
| mutable_lists | 10460 | 1936 | 104/65536 | 128/65536 | list 1 | 0 / 0 | 0.00 | 0.00 | +96 / -20 | VM exit 171; native exit 171 |
| named_loop_async | 10472 | 1936 | 1584/134144 | 32/131072 | range 2, future 2 | 0 / 0 | 0.00 | 0.00 | +116 / -28 |  |
| named_loop_sync | 10208 | 1936 | 1936/68608 | 176/65536 | range 3 | 0 / 0 | 0.00 | 0.00 | -224 / -32 |  |
| nested_generics | 10380 | 1936 | 312/65792 | 656/65536 | list 5, struct 64B, dict 1 | 0 / 0 | 0.00 | 0.00 | -36 / -20 | VM exit 42; native exit 42 |
| nqueens | 10480 | 1936 | 528/65536 | 144/65536 | list 1 | 0 / 0 | 0.00 | 0.00 | +128 / -20 | VM exit 92; native exit 92 |
| one_liners | 10328 | 1936 | 128/65536 | 80/65536 | list 1 | 0 / 0 | 0.00 | 0.00 | -84 / +48 | VM exit 87; native exit 87 |
| operators | 10344 | 1936 | 56/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | -12 / -16 | VM exit 6; native exit 6 |
| parallel_for_capture | 10304 | 1936 | 120/720896 | 512/65536 | array 2, range 3, future 10 | 0 / 0 | 0.00 | 0.00 | -136 / -20 | VM exit 165; native exit 165 |
| parallel_for_min | 10324 | 1936 | 104/720896 | 272/65536 | array 1, range 2, future 10 | 0 / 0 | 0.00 | 0.00 | -84 / +40 | VM exit 29; native exit 29 |
| parallel_for_nd | 10276 | 1936 | 176/262144 | 224/131072 | array 1, range 1, future 3 | 0 / 0 | 0.00 | 0.00 | +36 / -24 | VM exit 66; native exit 66 |
| paths | 10956 | 1936 | 1672/134144 | 35592/65536 | list 1, struct 552B, string 861 | 0 / 0 | 0.00 | 0.00 | -292 / -48 | VM exit 3; native exit 3 |
| pattern_matching | 10384 | 1936 | 160/65792 | 352/65536 | list 1, struct 56B, dict 1 | 0 / 0 | 0.00 | 0.00 | -128 / -24 | VM exit 30; native exit 30 |
| poll_loop | 10432 | 1936 | 88/65536 | 0/0 | range 1 | 0 / 0 | 0.01 | 0.01 | +36 / -16 | VM exit 45; native exit 45 |
| print | 10452 | 1936 | 2288/134656 | 1680/65536 | list 5, struct 96B, string 3, dict 1, set 1 | 0 / 0 | 0.00 | 0.00 | +60 / -36 |  |
| priority | 10288 | 1992 | 176/533504 | 32/131072 | future 9 | 0 / 0 | 0.01 | 0.00 | -92 / +20 | VM exit 13; native exit 13 |
| protocol_await_result | 10444 | 1936 | 48/131072 | 240/66048 | struct 32B, future 1 | 0 / 0 | 0.00 | 0.00 | +284 / -20 | VM exit 20; native exit 20 |
| protocol_in_async | 10356 | 1936 | 96/131072 | 32/65536 | struct 56B, future 1 | 0 / 0 | 0.00 | 0.00 | +124 / -32 | VM exit 42; native exit 42 |
| protocol_list | 10400 | 1936 | 80/65568 | 128/65536 | list 1, struct 56B | 0 / 0 | 0.00 | 0.00 | +36 / -24 | VM exit 34; native exit 34 |
| protocol_select | 10464 | 1988 | 64/131072 | 240/66048 | struct 32B, future 1 | 0 / 0 | 0.00 | 0.00 | +112 / +24 | VM exit 12; native exit 12 |
| protocol_spawn_arg | 10296 | 1988 | 48/131072 | 240/66048 | struct 24B, future 1 | 0 / 0 | 0.00 | 0.00 | -12 / +20 | VM exit 36; native exit 36 |
| query_as_demo | 22668 | 6568 | 1288/66560 | 192/65536 | list 200, struct 6568B, string 308 | 0 / 0 | 0.02 | 0.00 | +3784 / n/a |  |
| random | 10388 | 1936 | 136/65536 | 8/65536 | struct 24B | 0 / 0 | 0.00 | 0.00 | -372 / -20 | VM exit 40; native exit 40 |
| range | 10388 | 1936 | 104/65536 | 0/0 | range 3 | 0 / 0 | 0.00 | 0.00 | -8 / -20 | VM exit 141; native exit 141 |
| raw_socket | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| read_input | 10292 | 1936 | 176/66560 | 128/65536 | list 1, string 3 | 0 / 0 | 0.00 | 0.00 | -96 / -20 | VM exit 3; native exit 3 |
| refine_narrow | 10464 | 1936 | 192/65536 | 352/65536 | list 3, struct 64B | 0 / 0 | 0.00 | 0.00 | +52 / -20 | VM exit 163; native exit 163 |
| refine_of | 10312 | 1936 | 224/65536 | 416/65536 | list 2, struct 224B | 0 / 0 | 0.00 | 0.00 | -52 / -20 | VM exit 172; native exit 172 |
| reflection | 10352 | 1936 | 32/65536 | 32/65536 | - | 0 / 0 | 0.00 | 0.00 | +300 / -16 | VM exit 31; native exit 31 |
| regex | 10480 | 2012 | 80/65536 | 368/65536 | list 1, string 4 | 0 / 0 | 0.00 | 0.00 | +124 / +56 | VM exit 21; native exit 21 |
| secrets | 10544 | 1936 | 264/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | -372 / -20 | VM exit 42; native exit 42 |
| select | 10328 | 1936 | 48/196608 | 0/0 | future 2 | 0 / 0 | 0.05 | 0.05 | +44 / -20 | VM exit 200; native exit 200 |
| select_multi_byref | 10248 | 1976 | 88/197632 | 48/132096 | string 1, future 2 | 0 / 0 | 0.20 | 0.20 | -116 / +16 |  |
| select_multi_byref_loop | 10368 | 1976 | 176/263168 | 64/132608 | string 2, range 1, future 4 | 0 / 0 | 0.07 | 0.06 | +8 / +20 |  |
| select_typed_cases | 10300 | 1976 | 48/196608 | 80/66048 | string 2, future 2 | 0 / 0 | 0.03 | 0.03 | -88 / +16 | VM exit 27; native exit 27 |
| sets | 10452 | 1936 | 128/65792 | 176/65536 | set 1 | 0 / 0 | 0.00 | 0.00 | +100 / -20 | VM exit 14; native exit 14 |
| shapes | 10328 | 1936 | 64/65536 | 32/65536 | struct 56B | 0 / 0 | 0.00 | 0.00 | +68 / -20 | VM exit 37; native exit 37 |
| sizeof | 10436 | 1904 | 24/65536 | 16/65536 | struct 32B | 0 / 0 | 0.00 | 0.00 | +56 / -52 | VM exit 45; native exit 45 |
| socket_accept_if | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| socket_owner_child | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| socket_write_after_close | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| sort | 10884 | 1936 | 304/65536 | 2976/65536 | list 36 | 0 / 0 | 0.00 | 0.00 | +484 / -24 | VM exit 42; native exit 42 |
| sql_parse_demo | 12116 | 1968 | 632/67584 | 85336/131072 | list 13, struct 6960B, string 1251 | 0 / 0 | 0.00 | 0.00 | +316 / +20 |  |
| sqlite3 | 11648 | 3924 | 160/65536 | 240/65536 | list 7, string 1 | 0 / 0 | 0.00 | 0.00 | -444 / +88 | VM exit 244; native exit 244 |
| str_comprehensions | 10316 | 1936 | 352/66560 | 1552/65536 | string 23, dict 2, set 1, range 3 | 0 / 0 | 0.00 | 0.00 | -48 / -24 | VM exit 41; native exit 41 |
| str_enum | 10480 | 1932 | 264/66560 | 216/65536 | list 1, string 1 | 0 / 0 | 0.00 | 0.00 | +172 / -24 | VM exit 3; native exit 3 |
| string_methods | 10456 | 1844 | 72/65536 | 336/65536 | string 6 | 0 / 0 | 0.00 | 0.00 | +128 / -112 | VM exit 95; native exit 95 |
| strings | 10236 | 1936 | 48/65536 | 144/65536 | string 2 | 0 / 0 | 0.00 | 0.00 | -44 / -20 | VM exit 12; native exit 12 |
| struct_invariant | 10672 | 1936 | 400/65536 | 944/65536 | list 10, struct 480B | 0 / 0 | 0.00 | 0.00 | +552 / -20 | VM exit 255; native exit 255 |
| structs | 10308 | 1844 | 88/66560 | 24/65536 | struct 56B | 0 / 0 | 0.00 | 0.00 | +140 / -112 | VM exit 23; native exit 23 |
| sum_await_result | 10364 | 1988 | 104/131072 | 240/66048 | struct 24B, future 1 | 0 / 0 | 0.00 | 0.00 | +4 / +20 | VM exit 25; native exit 25 |
| sum_in_async | 10624 | 1980 | 120/131072 | 8/65536 | struct 24B, future 1 | 0 / 0 | 0.00 | 0.00 | +280 / +20 | VM exit 26; native exit 26 |
| sum_select | 10340 | 1988 | 104/131072 | 240/66048 | struct 32B, future 1 | 0 / 0 | 0.00 | 0.00 | -108 / +32 | VM exit 12; native exit 12 |
| sum_spawn_arg | 10140 | 1988 | 88/196608 | 240/66560 | struct 56B, future 2 | 0 / 0 | 0.00 | 0.00 | +56 / +24 | VM exit 37; native exit 37 |
| sys | 10452 | 1936 | 64/65536 | 96/65536 | list 1, string 1 | 0 / 0 | 0.00 | 0.00 | +116 / -16 |  |
| task_result | 10436 | 1872 | 104/131072 | 144/66048 | list 1, future 1 | 0 / 0 | 0.00 | 0.00 | +308 / -84 | VM exit 60; native exit 60 |
| tcp_echo | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| tensor_kernels | 10788 | 6880 | 616/67584 | 5936/65536 | array 17, string 23 | 0 / 0 | 0.00 | 0.00 | +284 / +16 | VM exit 152; native exit 152 |
| tensor_views | 10464 | 1936 | 352/67584 | 2256/65536 | array 5, string 14 | 0 / 0 | 0.00 | 0.00 | +196 / -28 | VM exit 99; native exit 99 |
| text_scan | 10324 | 1936 | 120/65536 | 34/65536 | string 1 | 0 / 0 | 0.00 | 0.00 | +72 / -20 | VM exit 236; native exit 236 |
| tls_echo | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| traffic_light | 10304 | 1936 | 32/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | -44 / -16 | VM exit 30; native exit 30 |
| tuples | 10320 | 1936 | 128/65536 | 88/65536 | list 2, struct 24B | 0 / 0 | 0.00 | 0.00 | -116 / -20 | VM exit 76; native exit 76 |
| types | 10308 | 1936 | 112/65536 | 72/65536 | list 1 | 0 / 0 | 0.00 | 0.00 | -128 / -212 |  |
| valuetask_in_async | 10476 | 1976 | 96/131072 | 0/0 | future 1 | 0 / 0 | 0.00 | 0.00 | -132 / +20 | VM exit 71; native exit 71 |
| varargs | 10320 | 1936 | 168/67072 | 928/65536 | list 4, dict 4 | 0 / 0 | 0.00 | 0.00 | -36 / -20 | VM exit 96; native exit 96 |
| write_file | 10200 | 1924 | 264/67584 | 272/65536 | list 1, string 3 | 0 / 0 | 0.00 | 0.00 | -152 / -48 | VM exit 3; native exit 3 |
| ws_echo | - | - | - | - | - | - | - | - | - | skipped: opens sockets |

#### Set: apps

| program | VM peak KB | native peak KB | arena VM | arena native | pools (VM) | live at exit | VM s | native s | delta KB (VM / native) | notes |
|---|---:|---:|---|---|---|---|---:|---:|---|---|
| httpbench | - | - | - | - | - | - | - | - | - | skipped: main takes arguments |
| velodump | 13544 | 1936 | 616/66560 | 67388/131072 | list 2, struct 3312B, string 757 | 0 / 0 | 0.01 | 0.00 | +1516 / -32 |  |
| velofmt | 13832 | 2008 | 680/69632 | 58402/65536 | list 4, struct 3312B, string 703 | 0 / 0 | 0.01 | 0.00 | +1160 / +52 |  |
| veloscan | 13256 | - | 0/0 | - | - | 0 / n/a | 0.01 | - | +1472 / n/a | native declined; VM exit 1 |

#### Set: workloads

| program | VM peak KB | native peak KB | arena VM | arena native | pools (VM) | live at exit | VM s | native s | delta KB (VM / native) | notes |
|---|---:|---:|---|---|---|---|---:|---:|---|---|
| dict_cell_loop | 10288 | 1936 | 2528/69692 | 3232/65536 | struct 992B, dict 1 | 0 / 0 | 0.40 | 0.20 | +300 / -24 |  |
| fan_out | 80484 | 5748 | 88/655426560 | 0/0 | future 10000 | 0 / 0 | 0.09 | 0.00 | n/a / n/a |  |
| frame_depth | 114988 | 9840 | 57600080/57607168 | - | - | 0 / n/a | 0.66 | 0.16 | n/a / n/a | native crashed |
| gen_body_loop | 10400 | 1936 | 88/66560 | 176/65536 | string 3 | 0 / 0 | 0.11 | 0.09 | -36 / -20 |  |
| gen_instance_break | 10280 | 1932 | 168/66560 | 4400/65536 | list 1, string 4 | 0 / 0 | 0.04 | 0.03 | -68 / -24 |  |
| gen_instance_only | 10344 | 1936 | 168/66560 | 4336/65536 | list 1, string 4 | 0 / 0 | 0.04 | 0.02 | -52 / -20 |  |
| gen_instance_return | 10388 | 1872 | 184/66560 | 176/65536 | string 3 | 0 / 0 | 0.03 | 0.02 | +52 / -84 |  |
| gen_instances | 10236 | 1936 | 160/66560 | 224/65536 | string 4 | 0 / 0 | 0.04 | 0.02 | -168 / -20 |  |
| keyed_loop | 10312 | 1936 | 3936/73938 | 6992/65536 | dict 1, set 1 | 0 / 0 | 0.94 | 0.60 | +0 / -20 |  |
| list_cell_append_1m | 33644 | 33396 | 16000000/16843776 | 32777248/32899192 | list 1, struct 24B | 0 / 0 | 0.10 | 0.01 | n/a / n/a |  |
| list_cell_replace_loop | 10320 | 17336 | 16000/82944 | 16032416/16056320 | list 1, struct 24B | 0 / 0 | 0.05 | 0.01 | n/a / n/a |  |
| list_slots_1m | 72204 | 130160 | 184/66560 | 134218000/134742976 | list 9 | 0 / 0 | 0.60 | 0.05 | n/a / n/a |  |
| nested_index_callee | 10868 | 1936 | 88/66560 | 3312/65536 | list 41, struct 1312B, string 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a |  |
| nested_str_calls | 10408 | 1936 | 88/66560 | 1312/65536 | string 80 | 0 / 0 | 0.00 | 0.00 | n/a / n/a |  |
| recv_loop | 13812 | 5780 | 120/132096 | 176/65536 | string 3, range 1, future 1 | 0 / 0 | 0.04 | 0.03 | -564 / +24 |  |
| select_loop | 13688 | 3716 | 104/132096 | 0/0 | future 1 | 0 / 0 | 0.50 | 0.28 | +1004 / +32 |  |
| spawn_await_loop | 13508 | 3492 | 104/132096 | 0/0 | future 1 | 0 / 0 | 1.00 | 0.56 | +696 / +36 |  |
| spawn_await_str_loop | 13640 | 3768 | 104/132096 | 128/66560 | string 2, future 1 | 0 / 0 | 1.43 | 0.81 | +944 / -240 |  |
| str_loop | 10344 | 1936 | 112/66560 | 240/65536 | string 4 | 0 / 0 | 0.24 | 0.25 | +56 / +172 |  |
| struct_cells_1m | 81356 | 64636 | 152/66560 | 64771232/65339512 | list 1, struct 64000000B | 0 / 0 | 0.16 | 0.03 | n/a / n/a |  |
| struct_chan_inflight_1m | 407828 | 633288 | 112/132096 | 32/512065536 | struct 48B, range 1, future 1 | 0 / 0 | 0.25 | 0.21 | n/a / n/a |  |
| struct_slots_1m | 49328 | 33396 | 104/66560 | 32777232/32899192 | list 1, struct 32000000B | 0 / 0 | 0.10 | 0.01 | n/a / n/a |  |
| tuple_pairs | 37988 | 11888 | 104/66560 | 10594320/10682458 | list 200001 | 0 / 0 | 0.03 | 0.00 | n/a / n/a |  |

Machine form: `memory-20261030T181539Z.tsv`; per-program stats-run stderr under `raw/memory-20261030T181539Z/`.

## latency

Status: ok, 47s.

Full output: [`latency-20261030T182155Z.md`](latency-20261030T182155Z.md)

| Field | Value |
|---|---|
| Slice budget | 50 ms (VELO_CONFIG_SLICE_BUDGET_NS) |

Percentiles are log2-bucket upper bounds clamped to the exact max
(overstate by under 2x). Slice = one `run_fn` call; wait = enqueue to
dispatch. A report, not a gate. Probe jitter and the delta column are
pass 2. Raw numbers: `latency-20261030T182155Z.tsv`.

| Program | Backend | Status | Slice p50 | p99 | max | Over budget | Wait p50 | p99 | max |
|---|---|---|---|---|---|---|---|---|---|
| examples/ack.velo | vm | ok | 4.1 us | 69.9 us | 69.9 us | 0 | - | - | - |
| examples/ack.velo | native | ok | 5.9 us | 5.9 us | 5.9 us | 0 | - | - | - |
| examples/align.velo | vm | ok | 4.1 us | 16.6 us | 16.6 us | 0 | 1.0 us | 1.2 us | 1.2 us |
| examples/align.velo | native | ok | 2.0 us | 4.3 us | 4.3 us | 0 | 940 ns | 940 ns | 940 ns |
| examples/arithmetic.velo | vm | ok | 4.1 us | 9.5 us | 9.5 us | 0 | - | - | - |
| examples/arithmetic.velo | native | ok | 290 ns | 290 ns | 290 ns | 0 | - | - | - |
| examples/array.velo | vm | ok | 4.1 us | 36.0 us | 36.0 us | 0 | - | - | - |
| examples/array.velo | native | ok | 17.1 us | 17.1 us | 17.1 us | 0 | - | - | - |
| examples/array_cross_container.velo | vm | ok | 2.0 us | 24.7 us | 24.7 us | 0 | 128 ns | 1.3 us | 1.3 us |
| examples/array_cross_container.velo | native | ok | 1.0 us | 8.2 us | 8.2 us | 0 | 256 ns | 3.8 us | 3.8 us |
| examples/array_cross_region.velo | vm | ok | 2.0 us | 27.7 us | 27.7 us | 0 | 128 ns | 1.1 us | 1.1 us |
| examples/array_cross_region.velo | native | ok | 1.0 us | 6.1 us | 6.1 us | 0 | 128 ns | 640 ns | 640 ns |
| examples/array_iteration.velo | vm | ok | 2.0 us | 25.1 us | 25.1 us | 0 | - | - | - |
| examples/array_iteration.velo | native | ok | 15.0 us | 15.0 us | 15.0 us | 0 | - | - | - |
| examples/async_await_loop.velo | vm | ok | 256 ns | 8.2 us | 17.0 us | 0 | 128 ns | 1.0 us | 1.1 us |
| examples/async_await_loop.velo | native | ok | 256 ns | 1.0 us | 2.5 us | 0 | 128 ns | 930 ns | 930 ns |
| examples/async_await_reread.velo | vm | ok | 4.1 us | 12.1 us | 12.1 us | 0 | 1.0 us | 1.2 us | 1.2 us |
| examples/async_await_reread.velo | native | ok | 1.0 us | 2.6 us | 2.6 us | 0 | 860 ns | 860 ns | 860 ns |
| examples/async_await_scalar.velo | vm | ok | 2.0 us | 16.1 us | 16.1 us | 0 | 256 ns | 2.7 us | 2.7 us |
| examples/async_await_scalar.velo | native | ok | 512 ns | 3.5 us | 3.5 us | 0 | 256 ns | 840 ns | 840 ns |
| examples/async_await_string.velo | vm | ok | 4.1 us | 13.0 us | 13.0 us | 0 | 1.0 us | 1.1 us | 1.1 us |
| examples/async_await_string.velo | native | ok | 2.0 us | 4.1 us | 4.1 us | 0 | 1.0 us | 1.1 us | 1.1 us |
| examples/async_bare_container.velo | vm | ok | 4.1 us | 21.8 us | 21.8 us | 0 | 1.0 us | 1.4 us | 1.4 us |
| examples/async_bare_container.velo | native | ok | 4.1 us | 7.2 us | 7.2 us | 0 | 1.0 us | 1.7 us | 1.7 us |
| examples/async_bare_list.velo | vm | ok | 4.1 us | 16.8 us | 16.8 us | 0 | 990 ns | 990 ns | 990 ns |
| examples/async_bare_list.velo | native | ok | 1.0 us | 3.6 us | 3.6 us | 0 | 1.0 us | 1.4 us | 1.4 us |
| examples/async_bare_struct_containers.velo | vm | ok | 4.1 us | 16.4 us | 16.4 us | 0 | 256 ns | 2.6 us | 2.6 us |
| examples/async_bare_struct_containers.velo | native | ok | 2.0 us | 6.2 us | 6.2 us | 0 | 256 ns | 900 ns | 900 ns |
| examples/async_file.velo | vm | ok | 16.4 us | 37.9 us | 37.9 us | 0 | - | - | - |
| examples/async_file.velo | native | ok | 4.1 us | 41.3 us | 41.3 us | 0 | - | - | - |
| examples/async_grandchild_byref_arg.velo | vm | ok | 4.1 us | 21.9 us | 21.9 us | 0 | 1.0 us | 3.0 us | 3.0 us |
| examples/async_grandchild_byref_arg.velo | native | ok | 1.0 us | 5.1 us | 5.1 us | 0 | 256 ns | 1.1 us | 1.1 us |
| examples/async_grandchildren.velo | vm | ok | 4.1 us | 12.4 us | 12.4 us | 0 | 256 ns | 1.1 us | 1.1 us |
| examples/async_grandchildren.velo | native | ok | 1.0 us | 4.2 us | 4.2 us | 0 | 256 ns | 1.1 us | 1.1 us |
| examples/async_guard.velo | vm | ok | 2.0 us | 7.9 us | 7.9 us | 0 | - | - | - |
| examples/async_guard.velo | native | ok | 512 ns | 1.1 us | 1.1 us | 0 | - | - | - |
| examples/async_match_collection.velo | vm | ok | 4.1 us | 8.9 us | 8.9 us | 0 | - | - | - |
| examples/async_match_collection.velo | native | ok | 1.0 us | 1.2 us | 1.2 us | 0 | - | - | - |
| examples/async_math.velo | vm | ok | 2.0 us | 8.1 us | 8.1 us | 0 | - | - | - |
| examples/async_math.velo | native | ok | 512 ns | 2.9 us | 2.9 us | 0 | - | - | - |
| examples/async_method.velo | vm | ok | 8.2 us | 9.4 us | 9.4 us | 0 | - | - | - |
| examples/async_method.velo | native | ok | 512 ns | 6.4 us | 6.4 us | 0 | 820 ns | 820 ns | 820 ns |
| examples/async_nested_domains.velo | vm | ok | 2.0 us | 18.4 us | 18.4 us | 0 | 8.2 us | 8.2 us | 8.2 us |
| examples/async_nested_domains.velo | native | ok | 128 ns | 4.3 us | 4.3 us | 0 | 2.0 us | 2.5 us | 2.5 us |
| examples/async_range.velo | vm | ok | 4.1 us | 7.1 us | 7.1 us | 0 | - | - | - |
| examples/async_range.velo | native | ok | 128 ns | 780 ns | 780 ns | 0 | - | - | - |
| examples/async_struct.velo | vm | ok | 2.0 us | 8.7 us | 8.7 us | 0 | - | - | - |
| examples/async_struct.velo | native | ok | 64 ns | 890 ns | 890 ns | 0 | - | - | - |
| examples/async_struct_boundary.velo | vm | ok | 4.1 us | 17.7 us | 17.7 us | 0 | 1.0 us | 1.1 us | 1.1 us |
| examples/async_struct_boundary.velo | native | ok | 2.0 us | 3.2 us | 3.2 us | 0 | 730 ns | 730 ns | 730 ns |
| examples/async_struct_container.velo | vm | ok | 8.2 us | 16.4 us | 16.4 us | 0 | 1.0 us | 1.1 us | 1.1 us |
| examples/async_struct_container.velo | native | ok | 4.1 us | 7.3 us | 7.3 us | 0 | 1.0 us | 1.1 us | 1.1 us |
| examples/async_struct_dict.velo | vm | ok | 2.0 us | 25.7 us | 25.7 us | 0 | 2.0 us | 2.7 us | 2.7 us |
| examples/async_struct_dict.velo | native | ok | 1.0 us | 5.7 us | 5.7 us | 0 | 512 ns | 1.1 us | 1.1 us |
| examples/async_struct_graph.velo | vm | ok | 4.1 us | 18.6 us | 18.6 us | 0 | 1.0 us | 1.0 us | 1.0 us |
| examples/async_struct_graph.velo | native | ok | 512 ns | 5.5 us | 5.5 us | 0 | 512 ns | 720 ns | 720 ns |
| examples/async_struct_list.velo | vm | ok | 8.2 us | 13.1 us | 13.1 us | 0 | 1.0 us | 1.4 us | 1.4 us |
| examples/async_struct_list.velo | native | ok | 2.0 us | 2.7 us | 2.7 us | 0 | 900 ns | 900 ns | 900 ns |
| examples/async_struct_str.velo | vm | ok | 4.1 us | 19.7 us | 19.7 us | 0 | 1.1 us | 1.1 us | 1.1 us |
| examples/async_struct_str.velo | native | ok | 2.0 us | 7.3 us | 7.3 us | 0 | 1.0 us | 1.4 us | 1.4 us |
| examples/async_struct_tree.velo | vm | ok | 4.1 us | 20.4 us | 20.4 us | 0 | 1.0 us | 1.0 us | 1.0 us |
| examples/async_struct_tree.velo | native | ok | 1.0 us | 7.4 us | 7.4 us | 0 | 512 ns | 1.1 us | 1.1 us |
| examples/async_tally.velo | vm | ok | 512 ns | 9.6 us | 9.6 us | 0 | - | - | - |
| examples/async_tally.velo | native | ok | 256 ns | 1.4 us | 1.4 us | 0 | - | - | - |
| examples/autograd_basic.velo | vm | ok | 4.1 us | 23.5 us | 23.5 us | 0 | - | - | - |
| examples/autograd_basic.velo | native | ok | 12.9 us | 12.9 us | 12.9 us | 0 | - | - | - |
| examples/axis_reductions.velo | vm | ok | 4.1 us | 48.0 us | 48.0 us | 0 | - | - | - |
| examples/axis_reductions.velo | native | ok | 26.5 us | 26.5 us | 26.5 us | 0 | - | - | - |
| examples/binary_trees.velo | vm | ok | 2.0 us | 65.0 us | 65.0 us | 0 | - | - | - |
| examples/binary_trees.velo | native | ok | 10.2 us | 10.2 us | 10.2 us | 0 | - | - | - |
| examples/bits.velo | vm | ok | 8.2 us | 25.4 us | 25.4 us | 0 | - | - | - |
| examples/bits.velo | native | ok | 8.3 us | 8.3 us | 8.3 us | 0 | - | - | - |
| examples/booleans.velo | vm | ok | 4.1 us | 9.4 us | 9.4 us | 0 | - | - | - |
| examples/booleans.velo | native | ok | 250 ns | 250 ns | 250 ns | 0 | - | - | - |
| examples/bubblesort.velo | vm | ok | 2.0 us | 83.4 us | 83.4 us | 0 | - | - | - |
| examples/bubblesort.velo | native | ok | 17.7 us | 17.7 us | 17.7 us | 0 | - | - | - |
| examples/bytes_basics.velo | vm | ok | 2.0 us | 20.1 us | 20.1 us | 0 | - | - | - |
| examples/bytes_basics.velo | native | ok | 7.0 us | 7.0 us | 7.0 us | 0 | - | - | - |
| examples/chan_bounded.velo | vm | ok | 2.0 us | 16.5 us | 16.5 us | 0 | 4.0 us | 4.0 us | 4.0 us |
| examples/chan_bounded.velo | native | ok | 512 ns | 3.0 us | 3.0 us | 0 | 1.0 us | 1.1 us | 1.1 us |
| examples/chan_close.velo | vm | ok | 2.0 us | 14.9 us | 14.9 us | 0 | - | - | - |
| examples/chan_close.velo | native | ok | 920 ns | 920 ns | 920 ns | 0 | - | - | - |
| examples/chan_domain_match.velo | vm | ok | 4.1 us | 13.7 us | 13.7 us | 0 | 1.0 us | 1.5 us | 1.5 us |
| examples/chan_domain_match.velo | native | ok | 1.0 us | 4.7 us | 4.7 us | 0 | 950 ns | 950 ns | 950 ns |
| examples/chan_forwarder.velo | vm | ok | 4.1 us | 15.4 us | 15.4 us | 0 | 4.1 us | 10.6 us | 10.6 us |
| examples/chan_forwarder.velo | native | ok | 1.0 us | 3.7 us | 3.7 us | 0 | 2.0 us | 3.3 us | 3.3 us |
| examples/chan_owner_backpressure.velo | vm | ok | 2.0 us | 20.1 us | 20.1 us | 0 | 1.0 us | 4.8 us | 4.8 us |
| examples/chan_owner_backpressure.velo | native | ok | 256 ns | 3.4 us | 3.4 us | 0 | 256 ns | 1.1 us | 1.1 us |
| examples/chan_owner_feeds.velo | vm | ok | 2.0 us | 17.6 us | 17.6 us | 0 | 2.0 us | 3.3 us | 3.3 us |
| examples/chan_owner_feeds.velo | native | ok | 1.0 us | 3.0 us | 3.0 us | 0 | 810 ns | 810 ns | 810 ns |
| examples/chan_owner_recv.velo | vm | ok | 4.1 us | 17.8 us | 17.8 us | 0 | 8.2 us | 8.4 us | 8.4 us |
| examples/chan_owner_recv.velo | native | ok | 512 ns | 3.5 us | 3.5 us | 0 | 2.0 us | 2.1 us | 2.1 us |
| examples/chan_producer_branches.velo | vm | ok | 4.1 us | 18.9 us | 18.9 us | 0 | 4.1 us | 5.6 us | 5.6 us |
| examples/chan_producer_branches.velo | native | ok | 1.0 us | 5.6 us | 5.6 us | 0 | 1.6 us | 1.6 us | 1.6 us |
| examples/chan_recv_byref.velo | vm | ok | 4.1 us | 12.6 us | 12.6 us | 0 | 4.1 us | 4.4 us | 4.4 us |
| examples/chan_recv_byref.velo | native | ok | 2.0 us | 3.9 us | 3.9 us | 0 | 2.0 us | 2.4 us | 2.4 us |
| examples/chan_sync_helper.velo | vm | ok | 4.1 us | 15.4 us | 15.4 us | 0 | 1.0 us | 3.3 us | 3.3 us |
| examples/chan_sync_helper.velo | native | ok | 2.0 us | 3.8 us | 3.8 us | 0 | 1.0 us | 1.0 us | 1.0 us |
| examples/chan_two_consumers.velo | vm | ok | 2.0 us | 21.6 us | 21.6 us | 0 | 8.2 us | 10.1 us | 10.1 us |
| examples/chan_two_consumers.velo | native | ok | 256 ns | 3.9 us | 3.9 us | 0 | 2.0 us | 2.7 us | 2.7 us |
| examples/channels.velo | vm | ok | 2.0 us | 17.3 us | 17.3 us | 0 | 8.2 us | 10.1 us | 10.1 us |
| examples/channels.velo | native | ok | 1.0 us | 4.8 us | 4.8 us | 0 | 2.0 us | 3.3 us | 3.3 us |
| examples/char_result.velo | vm | ok | 4.1 us | 7.2 us | 7.2 us | 0 | - | - | - |
| examples/char_result.velo | native | ok | 200 ns | 200 ns | 200 ns | 0 | - | - | - |
| examples/closures.velo | vm | ok | 2.0 us | 15.5 us | 15.5 us | 0 | - | - | - |
| examples/closures.velo | native | ok | 6.1 us | 6.1 us | 6.1 us | 0 | - | - | - |
| examples/command_args.velo | vm | ok | 2.0 us | 15.9 us | 15.9 us | 0 | - | - | - |
| examples/command_args.velo | native | ok | 1.6 us | 1.6 us | 1.6 us | 0 | - | - | - |
| examples/command_dispatch.velo | vm | ok | 5.9 us | 5.9 us | 5.9 us | 0 | - | - | - |
| examples/command_dispatch.velo | native | ok | 256 ns | 1.1 us | 1.1 us | 0 | - | - | - |
| examples/compile_reflection.velo | vm | ok | 4.1 us | 23.2 us | 23.2 us | 0 | - | - | - |
| examples/compile_reflection.velo | native | ok | 5.7 us | 5.7 us | 5.7 us | 0 | - | - | - |
| examples/comprehension_iterables.velo | vm | ok | 2.0 us | 19.3 us | 19.3 us | 0 | - | - | - |
| examples/comprehension_iterables.velo | native | ok | 3.5 us | 3.5 us | 3.5 us | 0 | - | - | - |
| examples/comprehensions.velo | vm | ok | 4.1 us | 20.2 us | 20.2 us | 0 | - | - | - |
| examples/comprehensions.velo | native | ok | 3.5 us | 3.5 us | 3.5 us | 0 | - | - | - |
| examples/concurrency.velo | vm | ok | 1.0 us | 15.8 us | 15.8 us | 0 | 2.0 us | 5.1 us | 5.1 us |
| examples/concurrency.velo | native | ok | 128 ns | 2.5 us | 2.5 us | 0 | 1.0 us | 1.2 us | 1.2 us |
| examples/const_generics.velo | vm | ok | 4.1 us | 19.4 us | 19.4 us | 0 | - | - | - |
| examples/const_generics.velo | native | ok | 5.8 us | 5.8 us | 5.8 us | 0 | - | - | - |
| examples/const_tables.velo | vm | ok | 4.1 us | 22.5 us | 22.5 us | 0 | - | - | - |
| examples/const_tables.velo | native | ok | 5.3 us | 5.3 us | 5.3 us | 0 | - | - | - |
| examples/control_flow.velo | vm | ok | 4.1 us | 12.0 us | 12.0 us | 0 | - | - | - |
| examples/control_flow.velo | native | ok | 190 ns | 190 ns | 190 ns | 0 | - | - | - |
| examples/coop_for.velo | vm | ok | 28.9 us | 28.9 us | 28.9 us | 0 | - | - | - |
| examples/coop_for.velo | native | ok | 1.3 us | 1.3 us | 1.3 us | 0 | - | - | - |
| examples/coop_for_list.velo | vm | ok | 32.8 us | 95.9 us | 95.9 us | 0 | - | - | - |
| examples/coop_for_list.velo | native | ok | 2.0 us | 12.1 us | 12.1 us | 0 | - | - | - |
| examples/coop_index_scan.velo | vm | ok | 4.1 us | 15.5 us | 15.5 us | 0 | - | - | - |
| examples/coop_index_scan.velo | native | ok | 1.1 us | 1.1 us | 1.1 us | 0 | - | - | - |
| examples/coop_loop.velo | vm | ok | 31.3 us | 31.3 us | 31.3 us | 0 | - | - | - |
| examples/coop_loop.velo | native | ok | 1.6 us | 1.6 us | 1.6 us | 0 | - | - | - |
| examples/coop_scan.velo | vm | ok | 4.1 us | 10.8 us | 10.8 us | 0 | - | - | - |
| examples/coop_scan.velo | native | ok | 1.4 us | 1.4 us | 1.4 us | 0 | - | - | - |
| examples/coop_search.velo | vm | ok | 2.0 us | 12.4 us | 12.4 us | 0 | - | - | - |
| examples/coop_search.velo | native | ok | 380 ns | 380 ns | 380 ns | 0 | - | - | - |
| examples/coop_set.velo | vm | ok | 2.0 us | 12.2 us | 12.2 us | 0 | - | - | - |
| examples/coop_set.velo | native | ok | 2.3 us | 2.3 us | 2.3 us | 0 | - | - | - |
| examples/copy_on_write.velo | vm | ok | 4.1 us | 17.9 us | 17.9 us | 0 | 970 ns | 970 ns | 970 ns |
| examples/copy_on_write.velo | native | ok | 7.2 us | 7.2 us | 7.2 us | 0 | 940 ns | 940 ns | 940 ns |
| examples/cuda_hello.velo | vm | ok | 4.1 us | 299.1 ms | 299.1 ms | 1 | - | - | - |
| examples/cuda_hello.velo | native | ok | 152.0 ms | 152.0 ms | 152.0 ms | 1 | - | - | - |
| examples/dataflow.velo | vm | ok | 2.0 us | 14.1 us | 14.1 us | 0 | 2.0 us | 7.1 us | 7.1 us |
| examples/dataflow.velo | native | ok | 256 ns | 2.8 us | 2.8 us | 0 | 1.0 us | 1.3 us | 1.3 us |
| examples/datasets_demo.velo | vm | ok | 4.1 us | 23.4 us | 23.4 us | 0 | - | - | - |
| examples/datasets_demo.velo | native | ok | 9.6 us | 9.6 us | 9.6 us | 0 | - | - | - |
| examples/datetime.velo | vm | ok | 2.0 us | 40.6 us | 40.6 us | 0 | - | - | - |
| examples/datetime.velo | native | ok | 14.0 us | 14.0 us | 14.0 us | 0 | - | - | - |
| examples/default_args.velo | vm | ok | 2.0 us | 18.3 us | 18.3 us | 0 | - | - | - |
| examples/default_args.velo | native | ok | 4.6 us | 4.6 us | 4.6 us | 0 | - | - | - |
| examples/deferred_gate.velo | vm | ok | 2.0 us | 19.1 us | 19.1 us | 0 | 2.0 us | 10.1 ms | 10.1 ms |
| examples/deferred_gate.velo | native | ok | 1.0 us | 9.4 us | 9.4 us | 0 | 1.0 us | 10.1 ms | 10.1 ms |
| examples/derive.velo | vm | ok | 2.0 us | 21.3 us | 21.3 us | 0 | - | - | - |
| examples/derive.velo | native | ok | 7.1 us | 7.1 us | 7.1 us | 0 | - | - | - |
| examples/derive_iter.velo | vm | ok | 4.1 us | 50.5 us | 50.5 us | 0 | - | - | - |
| examples/derive_iter.velo | native | ok | 13.3 us | 13.3 us | 13.3 us | 0 | - | - | - |
| examples/derive_name.velo | vm | ok | 2.0 us | 17.6 us | 17.6 us | 0 | - | - | - |
| examples/derive_name.velo | native | ok | 3.9 us | 3.9 us | 3.9 us | 0 | - | - | - |
| examples/dict_compare.velo | vm | ok | 4.1 us | 18.1 us | 18.1 us | 0 | - | - | - |
| examples/dict_compare.velo | native | ok | 3.2 us | 3.2 us | 3.2 us | 0 | - | - | - |
| examples/dict_int_match.velo | vm | ok | 2.0 us | 16.4 us | 16.4 us | 0 | - | - | - |
| examples/dict_int_match.velo | native | ok | 1.5 us | 1.5 us | 1.5 us | 0 | - | - | - |
| examples/dict_int_mutate.velo | vm | ok | 2.0 us | 15.8 us | 15.8 us | 0 | - | - | - |
| examples/dict_int_mutate.velo | native | ok | 2.8 us | 2.8 us | 2.8 us | 0 | - | - | - |
| examples/dicts.velo | vm | ok | 4.1 us | 14.8 us | 14.8 us | 0 | - | - | - |
| examples/dicts.velo | native | ok | 1.9 us | 1.9 us | 1.9 us | 0 | - | - | - |
| examples/domain_deadline.velo | vm | ok | 2.0 us | 14.6 us | 14.6 us | 0 | 512 ns | 2.8 us | 2.8 us |
| examples/domain_deadline.velo | native | ok | 1.0 us | 4.7 us | 4.7 us | 0 | 512 ns | 1.6 us | 1.6 us |
| examples/domain_escape_error.velo | vm | ok | 8.2 us | 15.8 us | 15.8 us | 0 | 2.0 us | 3.0 us | 3.0 us |
| examples/domain_escape_error.velo | native | ok | 2.0 us | 16.6 us | 16.6 us | 0 | 1.0 us | 3.0 us | 3.0 us |
| examples/domain_in_loop.velo | vm | ok | 1.0 us | 22.5 us | 22.5 us | 0 | 256 ns | 3.0 us | 3.0 us |
| examples/domain_in_loop.velo | native | ok | 512 ns | 2.8 us | 2.8 us | 0 | 128 ns | 1.0 us | 1.0 us |
| examples/domain_sleep.velo | vm | ok | 4.1 us | 19.3 us | 19.3 us | 0 | 256 ns | 1.1 us | 1.1 us |
| examples/domain_sleep.velo | native | ok | 1.0 us | 3.0 us | 3.0 us | 0 | 256 ns | 770 ns | 770 ns |
| examples/dotted.velo | vm | ok | 4.1 us | 22.7 us | 22.7 us | 0 | - | - | - |
| examples/dotted.velo | native | ok | 1.3 us | 1.3 us | 1.3 us | 0 | - | - | - |
| examples/double_buffer.velo | vm | ok | 2.0 us | 19.2 us | 19.2 us | 0 | 2.0 us | 7.8 us | 7.8 us |
| examples/double_buffer.velo | native | ok | 512 ns | 6.0 us | 6.0 us | 0 | 1.0 us | 5.7 us | 5.7 us |
| examples/elementwise_kernels.velo | vm | ok | 4.1 us | 49.8 us | 49.8 us | 0 | - | - | - |
| examples/elementwise_kernels.velo | native | ok | 28.5 us | 28.5 us | 28.5 us | 0 | - | - | - |
| examples/entry_fallible_str_faults.velo | vm | ok | 4.1 us | 23.6 us | 23.6 us | 0 | - | - | - |
| examples/entry_fallible_str_faults.velo | native | ok | 4.1 us | 4.1 us | 4.1 us | 0 | - | - | - |
| examples/entry_none_result.velo | vm | ok | 4.1 us | 12.5 us | 12.5 us | 0 | - | - | - |
| examples/entry_none_result.velo | native | ok | 4.1 us | 4.1 us | 4.1 us | 0 | - | - | - |
| examples/enum_main.velo | vm | ok | 2.0 us | 13.5 us | 13.5 us | 0 | - | - | - |
| examples/enum_main.velo | native | ok | 100 ns | 100 ns | 100 ns | 0 | - | - | - |
| examples/enums.velo | vm | ok | 2.0 us | 10.3 us | 10.3 us | 0 | - | - | - |
| examples/enums.velo | native | ok | 120 ns | 120 ns | 120 ns | 0 | - | - | - |
| examples/errors.velo | vm | ok | 4.1 us | 18.7 us | 18.7 us | 0 | - | - | - |
| examples/errors.velo | native | ok | 5.0 us | 5.0 us | 5.0 us | 0 | - | - | - |
| examples/escape_join.velo | vm | ok | 4.1 us | 14.4 us | 14.4 us | 0 | 2.0 us | 7.5 us | 7.5 us |
| examples/escape_join.velo | native | ok | 1.0 us | 5.4 us | 5.4 us | 0 | 512 ns | 1.3 us | 1.3 us |
| examples/expr_tree.velo | vm | ok | 4.1 us | 14.7 us | 14.7 us | 0 | - | - | - |
| examples/expr_tree.velo | native | ok | 1.8 us | 1.8 us | 1.8 us | 0 | - | - | - |
| examples/extern_bool.velo | vm | ok | 4.1 us | 26.8 us | 26.8 us | 0 | - | - | - |
| examples/extern_bool.velo | native | ok | 7.0 us | 7.0 us | 7.0 us | 0 | - | - | - |
| examples/extern_out.velo | vm | ok | 2.0 us | 25.7 us | 25.7 us | 0 | - | - | - |
| examples/extern_out.velo | native | ok | 3.3 us | 3.3 us | 3.3 us | 0 | - | - | - |
| examples/extern_view.velo | vm | ok | 4.1 us | 23.4 us | 23.4 us | 0 | - | - | - |
| examples/extern_view.velo | native | ok | 6.2 us | 6.2 us | 6.2 us | 0 | - | - | - |
| examples/fallible_generator.velo | vm | ok | 4.1 us | 31.6 us | 31.6 us | 0 | - | - | - |
| examples/fallible_generator.velo | native | ok | 2.2 us | 2.2 us | 2.2 us | 0 | - | - | - |
| examples/fallible_tuple.velo | vm | ok | 4.1 us | 22.9 us | 22.9 us | 0 | 128 ns | 840 ns | 840 ns |
| examples/fallible_tuple.velo | native | ok | 1.0 us | 3.6 us | 3.6 us | 0 | 256 ns | 1.0 us | 1.0 us |
| examples/fanout.velo | vm | ok | 256 ns | 16.6 us | 16.6 us | 0 | 128 ns | 990 ns | 990 ns |
| examples/fanout.velo | native | ok | 256 ns | 3.4 us | 3.4 us | 0 | 64 ns | 830 ns | 830 ns |
| examples/fanout_list.velo | vm | ok | 1.0 us | 17.9 us | 17.9 us | 0 | 128 ns | 1.0 us | 1.0 us |
| examples/fanout_list.velo | native | ok | 512 ns | 4.2 us | 4.2 us | 0 | 128 ns | 820 ns | 820 ns |
| examples/field_defaults.velo | vm | ok | 2.0 us | 13.4 us | 13.4 us | 0 | - | - | - |
| examples/field_defaults.velo | native | ok | 950 ns | 950 ns | 950 ns | 0 | - | - | - |
| examples/flags_enum.velo | vm | ok | 2.0 us | 12.9 us | 12.9 us | 0 | - | - | - |
| examples/flags_enum.velo | native | ok | 250 ns | 250 ns | 250 ns | 0 | - | - | - |
| examples/function_value_tables.velo | vm | ok | 2.0 us | 30.9 us | 30.9 us | 0 | - | - | - |
| examples/function_value_tables.velo | native | ok | 11.4 us | 11.4 us | 11.4 us | 0 | - | - | - |
| examples/functions.velo | vm | ok | 4.1 us | 14.1 us | 14.1 us | 0 | - | - | - |
| examples/functions.velo | native | ok | 640 ns | 640 ns | 640 ns | 0 | - | - | - |
| examples/gather_sum.velo | vm | ok | 256 ns | 14.7 us | 14.7 us | 0 | 128 ns | 1.2 us | 1.2 us |
| examples/gather_sum.velo | native | ok | 256 ns | 4.3 us | 4.3 us | 0 | 64 ns | 790 ns | 790 ns |
| examples/generator_tasks.velo | vm | ok | 2.0 us | 20.8 us | 20.8 us | 0 | - | - | - |
| examples/generator_tasks.velo | native | ok | 1.8 us | 1.8 us | 1.8 us | 0 | - | - | - |
| examples/generic_struct_cross.velo | vm | ok | 4.1 us | 15.9 us | 15.9 us | 0 | 1.0 us | 1.2 us | 1.2 us |
| examples/generic_struct_cross.velo | native | ok | 2.0 us | 4.8 us | 4.8 us | 0 | 860 ns | 860 ns | 860 ns |
| examples/generic_struct_graph_cross.velo | vm | ok | 4.1 us | 19.6 us | 19.6 us | 0 | 1.0 us | 1.2 us | 1.2 us |
| examples/generic_struct_graph_cross.velo | native | ok | 512 ns | 5.7 us | 5.7 us | 0 | 760 ns | 760 ns | 760 ns |
| examples/generics.velo | vm | ok | 2.0 us | 15.5 us | 15.5 us | 0 | - | - | - |
| examples/generics.velo | native | ok | 1.7 us | 1.7 us | 1.7 us | 0 | - | - | - |
| examples/grad_descent.velo | vm | ok | 4.1 us | 228.7 us | 228.7 us | 0 | - | - | - |
| examples/grad_descent.velo | native | ok | 150.6 us | 150.6 us | 150.6 us | 0 | - | - | - |
| examples/inline_await.velo | vm | ok | 512 ns | 18.0 us | 18.0 us | 0 | 128 ns | 940 ns | 940 ns |
| examples/inline_await.velo | native | ok | 256 ns | 2.6 us | 2.6 us | 0 | 128 ns | 660 ns | 660 ns |
| examples/lambda_in_async.velo | vm | ok | 4.1 us | 13.5 us | 13.5 us | 0 | 2.0 us | 2.5 us | 2.5 us |
| examples/lambda_in_async.velo | native | ok | 512 ns | 4.2 us | 4.2 us | 0 | 1.0 us | 3.1 us | 3.1 us |
| examples/linked_list.velo | vm | ok | 2.0 us | 11.8 us | 11.8 us | 0 | - | - | - |
| examples/linked_list.velo | native | ok | 1.5 us | 1.5 us | 1.5 us | 0 | - | - | - |
| examples/list_of_sums.velo | vm | ok | 4.1 us | 24.6 us | 24.6 us | 0 | 1.0 us | 1.0 us | 1.0 us |
| examples/list_of_sums.velo | native | ok | 512 ns | 4.9 us | 4.9 us | 0 | 750 ns | 750 ns | 750 ns |
| examples/list_str_compare.velo | vm | ok | 2.0 us | 18.6 us | 18.6 us | 0 | - | - | - |
| examples/list_str_compare.velo | native | ok | 1.6 us | 1.6 us | 1.6 us | 0 | - | - | - |
| examples/lists.velo | vm | ok | 4.1 us | 13.6 us | 13.6 us | 0 | - | - | - |
| examples/lists.velo | native | ok | 1.6 us | 1.6 us | 1.6 us | 0 | - | - | - |
| examples/macro_item.velo | vm | ok | 4.1 us | 11.9 us | 11.9 us | 0 | - | - | - |
| examples/macro_item.velo | native | ok | 4.8 us | 4.8 us | 4.8 us | 0 | - | - | - |
| examples/macro_procedural.velo | vm | ok | 8.2 us | 12.5 us | 12.5 us | 0 | - | - | - |
| examples/macro_procedural.velo | native | ok | 6.5 us | 6.5 us | 6.5 us | 0 | - | - | - |
| examples/macro_template.velo | vm | ok | 4.1 us | 15.9 us | 15.9 us | 0 | - | - | - |
| examples/macro_template.velo | native | ok | 6.8 us | 6.8 us | 6.8 us | 0 | - | - | - |
| examples/mandelbrot.velo | vm | ok | 2.0 us | 632.4 us | 632.4 us | 0 | - | - | - |
| examples/mandelbrot.velo | native | ok | 58.6 us | 58.6 us | 58.6 us | 0 | - | - | - |
| examples/match_captures.velo | vm | ok | 4.1 us | 23.0 us | 23.0 us | 0 | - | - | - |
| examples/match_captures.velo | native | ok | 1.3 us | 1.3 us | 1.3 us | 0 | - | - | - |
| examples/match_park.velo | vm | ok | 5.4 us | 5.4 us | 5.4 us | 0 | - | - | - |
| examples/match_park.velo | native | ok | 128 ns | 590 ns | 590 ns | 0 | - | - | - |
| examples/match_strings.velo | vm | ok | 4.1 us | 15.1 us | 15.1 us | 0 | - | - | - |
| examples/match_strings.velo | native | ok | 1.2 us | 1.2 us | 1.2 us | 0 | - | - | - |
| examples/math.velo | vm | ok | 4.1 us | 24.1 us | 24.1 us | 0 | - | - | - |
| examples/math.velo | native | ok | 4.6 us | 4.6 us | 4.6 us | 0 | - | - | - |
| examples/matmul.velo | vm | ok | 4.1 us | 65.1 us | 65.1 us | 0 | - | - | - |
| examples/matmul.velo | native | ok | 40.2 us | 40.2 us | 40.2 us | 0 | - | - | - |
| examples/mixed_native.velo | vm | ok | 4.1 us | 10.5 us | 10.5 us | 0 | - | - | - |
| examples/mixed_native.velo | native | ok | 256 ns | 1.4 us | 1.4 us | 0 | - | - | - |
| examples/model_roundtrip.velo | vm | ok | 4.1 us | 98.0 us | 98.0 us | 0 | - | - | - |
| examples/model_roundtrip.velo | native | ok | 81.3 us | 81.3 us | 81.3 us | 0 | - | - | - |
| examples/multi_generic_struct_cross.velo | vm | ok | 4.1 us | 18.2 us | 18.2 us | 0 | 1.0 us | 1.1 us | 1.1 us |
| examples/multi_generic_struct_cross.velo | native | ok | 1.0 us | 3.2 us | 3.2 us | 0 | 680 ns | 680 ns | 680 ns |
| examples/mutable_lists.velo | vm | ok | 2.0 us | 14.6 us | 14.6 us | 0 | - | - | - |
| examples/mutable_lists.velo | native | ok | 1.5 us | 1.5 us | 1.5 us | 0 | - | - | - |
| examples/named_loop_async.velo | vm | ok | 2.0 us | 13.3 us | 13.3 us | 0 | 128 ns | 980 ns | 980 ns |
| examples/named_loop_async.velo | native | ok | 512 ns | 7.1 us | 7.1 us | 0 | 128 ns | 1.1 us | 1.1 us |
| examples/named_loop_sync.velo | vm | ok | 4.1 us | 76.9 us | 76.9 us | 0 | - | - | - |
| examples/named_loop_sync.velo | native | ok | 335.5 us | 335.5 us | 335.5 us | 0 | - | - | - |
| examples/nested_generics.velo | vm | ok | 2.0 us | 18.2 us | 18.2 us | 0 | - | - | - |
| examples/nested_generics.velo | native | ok | 2.0 us | 2.0 us | 2.0 us | 0 | - | - | - |
| examples/nqueens.velo | vm | ok | 2.0 us | 2.5 ms | 2.5 ms | 0 | - | - | - |
| examples/nqueens.velo | native | ok | 488.0 us | 488.0 us | 488.0 us | 0 | - | - | - |
| examples/one_liners.velo | vm | ok | 4.1 us | 14.7 us | 14.7 us | 0 | - | - | - |
| examples/one_liners.velo | native | ok | 1.4 us | 1.4 us | 1.4 us | 0 | - | - | - |
| examples/operators.velo | vm | ok | 2.0 us | 10.3 us | 10.3 us | 0 | - | - | - |
| examples/operators.velo | native | ok | 630 ns | 630 ns | 630 ns | 0 | - | - | - |
| examples/parallel_for_capture.velo | vm | ok | 128 ns | 30.4 us | 30.4 us | 0 | 14.6 us | 14.6 us | 14.6 us |
| examples/parallel_for_capture.velo | native | ok | 64 ns | 5.7 us | 5.7 us | 0 | 3.0 us | 3.0 us | 3.0 us |
| examples/parallel_for_min.velo | vm | ok | 128 ns | 27.1 us | 27.1 us | 0 | 15.3 us | 15.3 us | 15.3 us |
| examples/parallel_for_min.velo | native | ok | 32 ns | 5.2 us | 5.2 us | 0 | 3.1 us | 3.1 us | 3.1 us |
| examples/parallel_for_nd.velo | vm | ok | 4.1 us | 21.6 us | 21.6 us | 0 | 4.1 us | 12.3 us | 12.3 us |
| examples/parallel_for_nd.velo | native | ok | 2.0 us | 4.6 us | 4.6 us | 0 | 2.0 us | 6.7 us | 6.7 us |
| examples/paths.velo | vm | ok | 8.2 us | 141.5 us | 141.5 us | 0 | - | - | - |
| examples/paths.velo | native | ok | 43.2 us | 43.2 us | 43.2 us | 0 | - | - | - |
| examples/pattern_matching.velo | vm | ok | 4.1 us | 21.2 us | 21.2 us | 0 | - | - | - |
| examples/pattern_matching.velo | native | ok | 2.0 us | 2.0 us | 2.0 us | 0 | - | - | - |
| examples/poll_loop.velo | vm | ok | 128 ns | 7.9 us | 7.9 us | 0 | - | - | - |
| examples/poll_loop.velo | native | ok | 64 ns | 600 ns | 600 ns | 0 | - | - | - |
| examples/print.velo | vm | ok | 4.1 us | 39.2 us | 39.2 us | 0 | - | - | - |
| examples/print.velo | native | ok | 15.7 us | 15.7 us | 15.7 us | 0 | - | - | - |
| examples/priority.velo | vm | ok | 1.0 us | 19.5 us | 19.5 us | 0 | 2.0 us | 24.5 us | 24.5 us |
| examples/priority.velo | native | ok | 512 ns | 4.0 us | 4.0 us | 0 | 1.0 us | 12.8 us | 12.8 us |
| examples/protocol_await_result.velo | vm | ok | 4.1 us | 14.1 us | 14.1 us | 0 | 1.0 us | 1.2 us | 1.2 us |
| examples/protocol_await_result.velo | native | ok | 2.0 us | 2.6 us | 2.6 us | 0 | 830 ns | 830 ns | 830 ns |
| examples/protocol_in_async.velo | vm | ok | 8.2 us | 16.0 us | 16.0 us | 0 | 1.0 us | 1.0 us | 1.0 us |
| examples/protocol_in_async.velo | native | ok | 256 ns | 2.4 us | 2.4 us | 0 | 790 ns | 790 ns | 790 ns |
| examples/protocol_list.velo | vm | ok | 4.1 us | 17.0 us | 17.0 us | 0 | - | - | - |
| examples/protocol_list.velo | native | ok | 1.9 us | 1.9 us | 1.9 us | 0 | - | - | - |
| examples/protocol_select.velo | vm | ok | 4.1 us | 13.4 us | 13.4 us | 0 | 1.0 us | 1.9 us | 1.9 us |
| examples/protocol_select.velo | native | ok | 2.0 us | 3.4 us | 3.4 us | 0 | 850 ns | 850 ns | 850 ns |
| examples/protocol_spawn_arg.velo | vm | ok | 4.1 us | 25.3 us | 25.3 us | 0 | 1.0 us | 1.4 us | 1.4 us |
| examples/protocol_spawn_arg.velo | native | ok | 512 ns | 4.1 us | 4.1 us | 0 | 740 ns | 740 ns | 740 ns |
| examples/query_as_demo.velo | vm | ok | 4.1 us | 795.4 us | 795.4 us | 0 | - | - | - |
| examples/query_as_demo.velo | native | ok | 234.3 us | 234.3 us | 234.3 us | 0 | - | - | - |
| examples/random.velo | vm | ok | 2.0 us | 17.9 us | 17.9 us | 0 | - | - | - |
| examples/random.velo | native | ok | 2.6 us | 2.6 us | 2.6 us | 0 | - | - | - |
| examples/range.velo | vm | ok | 2.0 us | 15.0 us | 15.0 us | 0 | - | - | - |
| examples/range.velo | native | ok | 790 ns | 790 ns | 790 ns | 0 | - | - | - |
| examples/refine_narrow.velo | vm | ok | 8.2 us | 23.3 us | 23.3 us | 0 | - | - | - |
| examples/refine_narrow.velo | native | ok | 1.5 us | 1.5 us | 1.5 us | 0 | - | - | - |
| examples/refine_of.velo | vm | ok | 4.1 us | 19.0 us | 19.0 us | 0 | - | - | - |
| examples/refine_of.velo | native | ok | 2.4 us | 2.4 us | 2.4 us | 0 | - | - | - |
| examples/reflection.velo | vm | ok | 2.0 us | 11.4 us | 11.4 us | 0 | - | - | - |
| examples/reflection.velo | native | ok | 770 ns | 770 ns | 770 ns | 0 | - | - | - |
| examples/regex.velo | vm | ok | 4.1 us | 42.9 us | 42.9 us | 0 | - | - | - |
| examples/regex.velo | native | ok | 18.1 us | 18.1 us | 18.1 us | 0 | - | - | - |
| examples/secrets.velo | vm | ok | 4.1 us | 102.5 us | 102.5 us | 0 | - | - | - |
| examples/secrets.velo | native | ok | 23.3 us | 23.3 us | 23.3 us | 0 | - | - | - |
| examples/select.velo | vm | ok | 2.0 us | 17.1 us | 17.1 us | 0 | 256 ns | 3.5 us | 3.5 us |
| examples/select.velo | native | ok | 512 ns | 3.4 us | 3.4 us | 0 | 512 ns | 3.4 us | 3.4 us |
| examples/select_multi_byref.velo | vm | ok | 4.1 us | 16.8 us | 16.8 us | 0 | 512 ns | 2.2 us | 2.2 us |
| examples/select_multi_byref.velo | native | ok | 8.2 us | 25.6 us | 25.6 us | 0 | 1.6 us | 1.6 us | 1.6 us |
| examples/select_multi_byref_loop.velo | vm | ok | 1.0 us | 22.3 us | 22.3 us | 0 | 256 ns | 2.4 us | 2.4 us |
| examples/select_multi_byref_loop.velo | native | ok | 2.0 us | 5.2 us | 5.2 us | 0 | 512 ns | 1.6 us | 1.6 us |
| examples/select_typed_cases.velo | vm | ok | 1.0 us | 17.1 us | 17.1 us | 0 | 512 ns | 2.9 us | 2.9 us |
| examples/select_typed_cases.velo | native | ok | 1.0 us | 4.2 us | 4.2 us | 0 | 512 ns | 1.6 us | 1.6 us |
| examples/sets.velo | vm | ok | 4.1 us | 14.2 us | 14.2 us | 0 | - | - | - |
| examples/sets.velo | native | ok | 1.6 us | 1.6 us | 1.6 us | 0 | - | - | - |
| examples/shapes.velo | vm | ok | 2.0 us | 15.7 us | 15.7 us | 0 | - | - | - |
| examples/shapes.velo | native | ok | 1.1 us | 1.1 us | 1.1 us | 0 | - | - | - |
| examples/sizeof.velo | vm | ok | 2.0 us | 9.9 us | 9.9 us | 0 | - | - | - |
| examples/sizeof.velo | native | ok | 790 ns | 790 ns | 790 ns | 0 | - | - | - |
| examples/sort.velo | vm | ok | 2.0 us | 34.3 us | 34.3 us | 0 | - | - | - |
| examples/sort.velo | native | ok | 4.9 us | 4.9 us | 4.9 us | 0 | - | - | - |
| examples/sql_parse_demo.velo | vm | ok | 8.2 us | 264.8 us | 264.8 us | 0 | - | - | - |
| examples/sql_parse_demo.velo | native | ok | 85.1 us | 85.1 us | 85.1 us | 0 | - | - | - |
| examples/sqlite3.velo | vm | ok | 4.1 us | 302.6 us | 302.6 us | 0 | - | - | - |
| examples/sqlite3.velo | native | ok | 194.9 us | 194.9 us | 194.9 us | 0 | - | - | - |
| examples/str_comprehensions.velo | vm | ok | 2.0 us | 21.4 us | 21.4 us | 0 | - | - | - |
| examples/str_comprehensions.velo | native | ok | 7.3 us | 7.3 us | 7.3 us | 0 | - | - | - |
| examples/str_enum.velo | vm | ok | 4.1 us | 19.6 us | 19.6 us | 0 | - | - | - |
| examples/str_enum.velo | native | ok | 4.2 us | 4.2 us | 4.2 us | 0 | - | - | - |
| examples/string_methods.velo | vm | ok | 2.0 us | 17.9 us | 17.9 us | 0 | - | - | - |
| examples/string_methods.velo | native | ok | 2.8 us | 2.8 us | 2.8 us | 0 | - | - | - |
| examples/strings.velo | vm | ok | 2.0 us | 12.4 us | 12.4 us | 0 | - | - | - |
| examples/strings.velo | native | ok | 3.7 us | 3.7 us | 3.7 us | 0 | - | - | - |
| examples/struct_invariant.velo | vm | ok | 4.1 us | 23.3 us | 23.3 us | 0 | - | - | - |
| examples/struct_invariant.velo | native | ok | 2.6 us | 2.6 us | 2.6 us | 0 | - | - | - |
| examples/structs.velo | vm | ok | 2.0 us | 16.0 us | 16.0 us | 0 | - | - | - |
| examples/structs.velo | native | ok | 5.7 us | 5.7 us | 5.7 us | 0 | - | - | - |
| examples/sum_await_result.velo | vm | ok | 4.1 us | 17.3 us | 17.3 us | 0 | 1.0 us | 1.0 us | 1.0 us |
| examples/sum_await_result.velo | native | ok | 2.0 us | 2.7 us | 2.7 us | 0 | 920 ns | 920 ns | 920 ns |
| examples/sum_in_async.velo | vm | ok | 4.1 us | 13.6 us | 13.6 us | 0 | 1.0 us | 1.2 us | 1.2 us |
| examples/sum_in_async.velo | native | ok | 512 ns | 4.1 us | 4.1 us | 0 | 1.0 us | 1.6 us | 1.6 us |
| examples/sum_select.velo | vm | ok | 8.2 us | 13.3 us | 13.3 us | 0 | 1.0 us | 1.8 us | 1.8 us |
| examples/sum_select.velo | native | ok | 2.0 us | 3.4 us | 3.4 us | 0 | 1.0 us | 1.1 us | 1.1 us |
| examples/sum_spawn_arg.velo | vm | ok | 2.0 us | 20.4 us | 20.4 us | 0 | 2.0 us | 7.5 us | 7.5 us |
| examples/sum_spawn_arg.velo | native | ok | 512 ns | 6.3 us | 6.3 us | 0 | 2.0 us | 2.0 us | 2.0 us |
| examples/sys.velo | vm | ok | 2.0 us | 20.4 us | 20.4 us | 0 | - | - | - |
| examples/sys.velo | native | ok | 1.0 us | 1.0 us | 1.0 us | 0 | - | - | - |
| examples/task_result.velo | vm | ok | 8.2 us | 16.3 us | 16.3 us | 0 | 2.0 us | 2.9 us | 2.9 us |
| examples/task_result.velo | native | ok | 2.0 us | 3.5 us | 3.5 us | 0 | 890 ns | 890 ns | 890 ns |
| examples/tensor_kernels.velo | vm | ok | 4.1 us | 76.0 us | 76.0 us | 0 | - | - | - |
| examples/tensor_kernels.velo | native | ok | 44.7 us | 44.7 us | 44.7 us | 0 | - | - | - |
| examples/tensor_views.velo | vm | ok | 4.1 us | 26.5 us | 26.5 us | 0 | - | - | - |
| examples/tensor_views.velo | native | ok | 9.6 us | 9.6 us | 9.6 us | 0 | - | - | - |
| examples/text_scan.velo | vm | ok | 2.0 us | 15.4 us | 15.4 us | 0 | - | - | - |
| examples/text_scan.velo | native | ok | 1.9 us | 1.9 us | 1.9 us | 0 | - | - | - |
| examples/traffic_light.velo | vm | ok | 5.9 us | 5.9 us | 5.9 us | 0 | - | - | - |
| examples/traffic_light.velo | native | ok | 64 ns | 350 ns | 350 ns | 0 | - | - | - |
| examples/tuples.velo | vm | ok | 2.0 us | 16.8 us | 16.8 us | 0 | - | - | - |
| examples/tuples.velo | native | ok | 1.7 us | 1.7 us | 1.7 us | 0 | - | - | - |
| examples/types.velo | vm | ok | 4.1 us | 15.0 us | 15.0 us | 0 | - | - | - |
| examples/types.velo | native | ok | 1.1 us | 1.1 us | 1.1 us | 0 | - | - | - |
| examples/valuetask_in_async.velo | vm | ok | 4.1 us | 16.1 us | 16.1 us | 0 | 1.1 us | 1.1 us | 1.1 us |
| examples/valuetask_in_async.velo | native | ok | 256 ns | 2.5 us | 2.5 us | 0 | 1.0 us | 1.0 us | 1.0 us |
| examples/varargs.velo | vm | ok | 4.1 us | 20.9 us | 20.9 us | 0 | - | - | - |
| examples/varargs.velo | native | ok | 6.7 us | 6.7 us | 6.7 us | 0 | - | - | - |
| examples/write_file.velo | vm | ok | 2.0 us | 50.3 us | 50.3 us | 0 | - | - | - |
| examples/write_file.velo | native | ok | 52.2 us | 52.2 us | 52.2 us | 0 | - | - | - |
| tests/rss/dict_cell_loop.velo | vm | ok | 2.0 us | 400.7 ms | 400.7 ms | 1 | - | - | - |
| tests/rss/dict_cell_loop.velo | native | ok | 194.8 ms | 194.8 ms | 194.8 ms | 1 | - | - | - |
| tests/rss/fan_out.velo | vm | ok | 128 ns | 512 ns | 87.5 ms | 1 | 4.2 ms | 87.6 ms | 87.6 ms |
| tests/rss/fan_out.velo | native | ok | 32 ns | 64 ns | 1.2 ms | 0 | 1.0 ms | 1.2 ms | 1.2 ms |
| tests/rss/frame_depth.velo | vm | ok | 2.0 us | 620.9 ms | 620.9 ms | 1 | - | - | - |
| tests/rss/frame_depth.velo | native | crashed11 | - | - | - | 0 | - | - | - |
| tests/rss/gen_body_loop.velo | vm | ok | 2.0 us | 105.6 ms | 105.6 ms | 1 | - | - | - |
| tests/rss/gen_body_loop.velo | native | ok | 93.7 ms | 93.7 ms | 93.7 ms | 1 | - | - | - |
| tests/rss/gen_instance_break.velo | vm | ok | 2.0 us | 43.9 ms | 43.9 ms | 0 | - | - | - |
| tests/rss/gen_instance_break.velo | native | ok | 35.4 ms | 35.4 ms | 35.4 ms | 0 | - | - | - |
| tests/rss/gen_instance_only.velo | vm | ok | 2.0 us | 35.2 ms | 35.2 ms | 0 | - | - | - |
| tests/rss/gen_instance_only.velo | native | ok | 25.9 ms | 25.9 ms | 25.9 ms | 0 | - | - | - |
| tests/rss/gen_instance_return.velo | vm | ok | 4.1 us | 31.3 ms | 31.3 ms | 0 | - | - | - |
| tests/rss/gen_instance_return.velo | native | ok | 19.9 ms | 19.9 ms | 19.9 ms | 0 | - | - | - |
| tests/rss/gen_instances.velo | vm | ok | 4.1 us | 36.4 ms | 36.4 ms | 0 | - | - | - |
| tests/rss/gen_instances.velo | native | ok | 24.6 ms | 24.6 ms | 24.6 ms | 0 | - | - | - |
| tests/rss/keyed_loop.velo | vm | ok | 4.1 us | 939.0 ms | 939.0 ms | 1 | - | - | - |
| tests/rss/keyed_loop.velo | native | ok | 602.4 ms | 602.4 ms | 602.4 ms | 1 | - | - | - |
| tests/rss/list_cell_append_1m.velo | vm | ok | 2.0 us | 103.1 ms | 103.1 ms | 1 | - | - | - |
| tests/rss/list_cell_append_1m.velo | native | ok | 17.2 ms | 17.2 ms | 17.2 ms | 0 | - | - | - |
| tests/rss/list_cell_replace_loop.velo | vm | ok | 4.1 us | 46.8 ms | 46.8 ms | 0 | - | - | - |
| tests/rss/list_cell_replace_loop.velo | native | ok | 13.3 ms | 13.3 ms | 13.3 ms | 0 | - | - | - |
| tests/rss/list_slots_1m.velo | vm | ok | 2.0 us | 602.3 ms | 602.3 ms | 1 | - | - | - |
| tests/rss/list_slots_1m.velo | native | ok | 51.2 ms | 51.2 ms | 51.2 ms | 1 | - | - | - |
| tests/rss/nested_index_callee.velo | vm | ok | 2.0 us | 25.3 us | 25.3 us | 0 | - | - | - |
| tests/rss/nested_index_callee.velo | native | ok | 8.0 us | 8.0 us | 8.0 us | 0 | - | - | - |
| tests/rss/nested_str_calls.velo | vm | ok | 2.0 us | 22.4 us | 22.4 us | 0 | - | - | - |
| tests/rss/nested_str_calls.velo | native | ok | 7.4 us | 7.4 us | 7.4 us | 0 | - | - | - |
| tests/rss/recv_loop.velo | vm | ok | 32.8 us | 35.2 ms | 35.2 ms | 0 | 8.2 us | 8.6 ms | 8.6 ms |
| tests/rss/recv_loop.velo | native | ok | 4.2 ms | 28.7 ms | 28.7 ms | 0 | 2.0 us | 3.6 ms | 3.6 ms |
| tests/rss/select_loop.velo | vm | ok | 256 ns | 1.0 us | 150.0 us | 0 | 128 ns | 128 ns | 35.9 us |
| tests/rss/select_loop.velo | native | ok | 128 ns | 256 ns | 25.1 us | 0 | 64 ns | 128 ns | 35.0 us |
| tests/rss/spawn_await_loop.velo | vm | ok | 256 ns | 1.0 us | 108.4 us | 0 | 128 ns | 128 ns | 73.5 us |
| tests/rss/spawn_await_loop.velo | native | ok | 128 ns | 256 ns | 14.3 us | 0 | 64 ns | 128 ns | 15.8 us |
| tests/rss/spawn_await_str_loop.velo | vm | ok | 512 ns | 1.0 us | 147.3 us | 0 | 128 ns | 128 ns | 70.4 us |
| tests/rss/spawn_await_str_loop.velo | native | ok | 256 ns | 512 ns | 34.8 us | 0 | 64 ns | 128 ns | 34.1 us |
| tests/rss/str_loop.velo | vm | ok | 8.2 us | 235.1 ms | 235.1 ms | 1 | - | - | - |
| tests/rss/str_loop.velo | native | ok | 252.8 ms | 252.8 ms | 252.8 ms | 1 | - | - | - |
| tests/rss/struct_cells_1m.velo | vm | ok | 2.0 us | 165.4 ms | 165.4 ms | 1 | - | - | - |
| tests/rss/struct_cells_1m.velo | native | ok | 31.8 ms | 31.8 ms | 31.8 ms | 0 | - | - | - |
| tests/rss/struct_chan_inflight_1m.velo | vm | ok | 16.4 us | 153.6 ms | 153.6 ms | 2 | 4.1 us | 153.7 ms | 153.7 ms |
| tests/rss/struct_chan_inflight_1m.velo | native | ok | 127.0 ms | 127.0 ms | 127.0 ms | 2 | 1.0 us | 127.0 ms | 127.0 ms |
| tests/rss/struct_slots_1m.velo | vm | ok | 2.0 us | 103.8 ms | 103.8 ms | 1 | - | - | - |
| tests/rss/struct_slots_1m.velo | native | ok | 14.4 ms | 14.4 ms | 14.4 ms | 0 | - | - | - |
| tests/rss/tuple_pairs.velo | vm | ok | 2.0 us | 31.2 ms | 31.2 ms | 0 | - | - | - |
| tests/rss/tuple_pairs.velo | native | ok | 4.3 ms | 4.3 ms | 4.3 ms | 0 | - | - | - |

#### Skipped

- `examples/args_echo.velo`: args
- `examples/classifier_serve.velo`: network
- `examples/classifier_train.velo`: args
- `examples/echo_server.velo`: network
- `examples/http_counter.velo`: network
- `examples/http_hello.velo`: network
- `examples/http_parse.velo`: network
- `examples/http_response.velo`: network
- `examples/http_routes.velo`: network
- `examples/raw_socket.velo`: network
- `examples/read_input.velo`: stdin
- `examples/socket_accept_if.velo`: network
- `examples/socket_owner_child.velo`: network
- `examples/socket_write_after_close.velo`: network
- `examples/tcp_echo.velo`: network
- `examples/tls_echo.velo`: network
- `examples/ws_echo.velo`: network

#### Delta vs 0.1.1

Baseline: `latency-20261013T213136Z.tsv`. Cells are baseline -> current in ns (overruns: a count). A report, not a gate.

| Key | slice_p99_ns | slice_max_ns | overruns | wait_p99_ns |
|---|---|---|---|---|
| examples/ack.velo / vm | 69490 -> 69890 (+0.6%) | 69490 -> 69890 (+0.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/ack.velo / native | 3190 -> 5900 (+85.0%) | 3190 -> 5900 (+85.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/align.velo / vm | 7960 -> 16630 (+108.9%) | 7960 -> 16630 (+108.9%) | 0 -> 0 (0.0%) | 740 -> 1180 (+59.5%) |
| examples/align.velo / native | 4380 -> 4341 (-0.9%) | 4380 -> 4341 (-0.9%) | 0 -> 0 (0.0%) | 960 -> 940 (-2.1%) |
| examples/arithmetic.velo / vm | 7130 -> 9490 (+33.1%) | 7130 -> 9490 (+33.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/arithmetic.velo / native | 690 -> 290 (-58.0%) | 690 -> 290 (-58.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/array.velo / vm | 26890 -> 36030 (+34.0%) | 26890 -> 36030 (+34.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/array.velo / native | 18750 -> 17130 (-8.6%) | 18750 -> 17130 (-8.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/array_cross_container.velo / vm | 14320 -> 24681 (+72.4%) | 14320 -> 24681 (+72.4%) | 0 -> 0 (0.0%) | 2210 -> 1300 (-41.2%) |
| examples/array_cross_container.velo / native | 7450 -> 8170 (+9.7%) | 7450 -> 8170 (+9.7%) | 0 -> 0 (0.0%) | 3760 -> 3800 (+1.1%) |
| examples/array_cross_region.velo / vm | 11270 -> 27670 (+145.5%) | 11270 -> 27670 (+145.5%) | 0 -> 0 (0.0%) | 1900 -> 1140 (-40.0%) |
| examples/array_cross_region.velo / native | 4340 -> 6070 (+39.9%) | 4340 -> 6070 (+39.9%) | 0 -> 0 (0.0%) | 790 -> 640 (-19.0%) |
| examples/array_iteration.velo / vm | 18090 -> 25150 (+39.0%) | 18090 -> 25150 (+39.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/array_iteration.velo / native | 14680 -> 15020 (+2.3%) | 14680 -> 15020 (+2.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_await_loop.velo / vm | 7250 -> 8192 (+13.0%) | 7250 -> 17030 (+134.9%) | 0 -> 0 (0.0%) | 930 -> 1024 (+10.1%) |
| examples/async_await_loop.velo / native | 1024 -> 1024 (+0.0%) | 2620 -> 2500 (-4.6%) | 0 -> 0 (0.0%) | 690 -> 930 (+34.8%) |
| examples/async_await_reread.velo / vm | 7550 -> 12050 (+59.6%) | 7550 -> 12050 (+59.6%) | 0 -> 0 (0.0%) | 1140 -> 1160 (+1.8%) |
| examples/async_await_reread.velo / native | 3770 -> 2590 (-31.3%) | 3770 -> 2590 (-31.3%) | 0 -> 0 (0.0%) | 970 -> 860 (-11.3%) |
| examples/async_await_scalar.velo / vm | 6120 -> 16130 (+163.6%) | 6120 -> 16130 (+163.6%) | 0 -> 0 (0.0%) | 860 -> 2680 (+211.6%) |
| examples/async_await_scalar.velo / native | 4030 -> 3490 (-13.4%) | 4030 -> 3490 (-13.4%) | 0 -> 0 (0.0%) | 2050 -> 840 (-59.0%) |
| examples/async_await_string.velo / vm | 9190 -> 13000 (+41.5%) | 9190 -> 13000 (+41.5%) | 0 -> 0 (0.0%) | 1100 -> 1060 (-3.6%) |
| examples/async_await_string.velo / native | 4000 -> 4090 (+2.2%) | 4000 -> 4090 (+2.2%) | 0 -> 0 (0.0%) | 1260 -> 1060 (-15.9%) |
| examples/async_bare_container.velo / vm | 9470 -> 21770 (+129.9%) | 9470 -> 21770 (+129.9%) | 0 -> 0 (0.0%) | 780 -> 1360 (+74.4%) |
| examples/async_bare_container.velo / native | 6340 -> 7230 (+14.0%) | 6340 -> 7230 (+14.0%) | 0 -> 0 (0.0%) | 1080 -> 1720 (+59.3%) |
| examples/async_bare_list.velo / vm | 8090 -> 16830 (+108.0%) | 8090 -> 16830 (+108.0%) | 0 -> 0 (0.0%) | 890 -> 990 (+11.2%) |
| examples/async_bare_list.velo / native | 5350 -> 3580 (-33.1%) | 5350 -> 3580 (-33.1%) | 0 -> 0 (0.0%) | 1170 -> 1350 (+15.4%) |
| examples/async_bare_struct_containers.velo / vm | 11130 -> 16410 (+47.4%) | 11130 -> 16410 (+47.4%) | 0 -> 0 (0.0%) | 840 -> 2590 (+208.3%) |
| examples/async_bare_struct_containers.velo / native | 6880 -> 6190 (-10.0%) | 6880 -> 6190 (-10.0%) | 0 -> 0 (0.0%) | 1000 -> 900 (-10.0%) |
| examples/async_file.velo / vm | 42071 -> 37860 (-10.0%) | 42071 -> 37860 (-10.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_file.velo / native | 55531 -> 41260 (-25.7%) | 55531 -> 41260 (-25.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_grandchild_byref_arg.velo / vm | 12530 -> 21910 (+74.9%) | 12530 -> 21910 (+74.9%) | 0 -> 0 (0.0%) | 3940 -> 2990 (-24.1%) |
| examples/async_grandchild_byref_arg.velo / native | 7350 -> 5060 (-31.2%) | 7350 -> 5060 (-31.2%) | 0 -> 0 (0.0%) | 1470 -> 1100 (-25.2%) |
| examples/async_grandchildren.velo / vm | 7180 -> 12401 (+72.7%) | 7180 -> 12401 (+72.7%) | 0 -> 0 (0.0%) | 940 -> 1070 (+13.8%) |
| examples/async_grandchildren.velo / native | 3630 -> 4190 (+15.4%) | 3630 -> 4190 (+15.4%) | 0 -> 0 (0.0%) | 1510 -> 1110 (-26.5%) |
| examples/async_guard.velo / vm | 4830 -> 7860 (+62.7%) | 4830 -> 7860 (+62.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_guard.velo / native | 1230 -> 1070 (-13.0%) | 1230 -> 1070 (-13.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_match_collection.velo / vm | 8030 -> 8880 (+10.6%) | 8030 -> 8880 (+10.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_match_collection.velo / native | 1400 -> 1160 (-17.1%) | 1400 -> 1160 (-17.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_math.velo / vm | 5280 -> 8110 (+53.6%) | 5280 -> 8110 (+53.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_math.velo / native | 3320 -> 2870 (-13.6%) | 3320 -> 2870 (-13.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_method.velo / vm | 10520 -> 9390 (-10.7%) | 10520 -> 9390 (-10.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_method.velo / native | 15650 -> 6380 (-59.2%) | 15650 -> 6380 (-59.2%) | 0 -> 0 (0.0%) | 3280 -> 820 (-75.0%) |
| examples/async_nested_domains.velo / vm | 6950 -> 18400 (+164.7%) | 6950 -> 18400 (+164.7%) | 0 -> 0 (0.0%) | 6150 -> 8220 (+33.7%) |
| examples/async_nested_domains.velo / native | 4280 -> 4260 (-0.5%) | 4280 -> 4260 (-0.5%) | 0 -> 0 (0.0%) | 1690 -> 2530 (+49.7%) |
| examples/async_range.velo / vm | 3440 -> 7130 (+107.3%) | 3440 -> 7130 (+107.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_range.velo / native | 600 -> 780 (+30.0%) | 600 -> 780 (+30.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_struct.velo / vm | 6310 -> 8690 (+37.7%) | 6310 -> 8690 (+37.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_struct.velo / native | 1290 -> 890 (-31.0%) | 1290 -> 890 (-31.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_struct_boundary.velo / vm | 7810 -> 17740 (+127.1%) | 7810 -> 17740 (+127.1%) | 0 -> 0 (0.0%) | 980 -> 1050 (+7.1%) |
| examples/async_struct_boundary.velo / native | 4090 -> 3200 (-21.8%) | 4090 -> 3200 (-21.8%) | 0 -> 0 (0.0%) | 1010 -> 730 (-27.7%) |
| examples/async_struct_container.velo / vm | 9470 -> 16360 (+72.8%) | 9470 -> 16360 (+72.8%) | 0 -> 0 (0.0%) | 840 -> 1110 (+32.1%) |
| examples/async_struct_container.velo / native | 8880 -> 7290 (-17.9%) | 8880 -> 7290 (-17.9%) | 0 -> 0 (0.0%) | 1330 -> 1100 (-17.3%) |
| examples/async_struct_dict.velo / vm | 12000 -> 25690 (+114.1%) | 12000 -> 25690 (+114.1%) | 0 -> 0 (0.0%) | 990 -> 2710 (+173.7%) |
| examples/async_struct_dict.velo / native | 13430 -> 5700 (-57.6%) | 13430 -> 5700 (-57.6%) | 0 -> 0 (0.0%) | 1850 -> 1060 (-42.7%) |
| examples/async_struct_graph.velo / vm | 8890 -> 18600 (+109.2%) | 8890 -> 18600 (+109.2%) | 0 -> 0 (0.0%) | 940 -> 1030 (+9.6%) |
| examples/async_struct_graph.velo / native | 6470 -> 5460 (-15.6%) | 6470 -> 5460 (-15.6%) | 0 -> 0 (0.0%) | 1890 -> 720 (-61.9%) |
| examples/async_struct_list.velo / vm | 9890 -> 13070 (+32.2%) | 9890 -> 13070 (+32.2%) | 0 -> 0 (0.0%) | 800 -> 1350 (+68.8%) |
| examples/async_struct_list.velo / native | 4490 -> 2730 (-39.2%) | 4490 -> 2730 (-39.2%) | 0 -> 0 (0.0%) | 1310 -> 900 (-31.3%) |
| examples/async_struct_str.velo / vm | 10140 -> 19720 (+94.5%) | 10140 -> 19720 (+94.5%) | 0 -> 0 (0.0%) | 1050 -> 1100 (+4.8%) |
| examples/async_struct_str.velo / native | 4870 -> 7330 (+50.5%) | 4870 -> 7330 (+50.5%) | 0 -> 0 (0.0%) | 1120 -> 1400 (+25.0%) |
| examples/async_struct_tree.velo / vm | 10150 -> 20440 (+101.4%) | 10150 -> 20440 (+101.4%) | 0 -> 0 (0.0%) | 1030 -> 1020 (-1.0%) |
| examples/async_struct_tree.velo / native | 7150 -> 7360 (+2.9%) | 7150 -> 7360 (+2.9%) | 0 -> 0 (0.0%) | 1930 -> 1090 (-43.5%) |
| examples/async_tally.velo / vm | 5860 -> 9590 (+63.7%) | 5860 -> 9590 (+63.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_tally.velo / native | 1560 -> 1370 (-12.2%) | 1560 -> 1370 (-12.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/autograd_basic.velo / vm | 15810 -> 23460 (+48.4%) | 15810 -> 23460 (+48.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/autograd_basic.velo / native | 14030 -> 12950 (-7.7%) | 14030 -> 12950 (-7.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/axis_reductions.velo / vm | 46600 -> 48030 (+3.1%) | 46600 -> 48030 (+3.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/axis_reductions.velo / native | 23820 -> 26540 (+11.4%) | 23820 -> 26540 (+11.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/binary_trees.velo / vm | 80890 -> 65040 (-19.6%) | 80890 -> 65040 (-19.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/binary_trees.velo / native | 8040 -> 10250 (+27.5%) | 8040 -> 10250 (+27.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/bits.velo / vm | 19170 -> 25440 (+32.7%) | 19170 -> 25440 (+32.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/bits.velo / native | 11240 -> 8340 (-25.8%) | 11240 -> 8340 (-25.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/booleans.velo / vm | 6490 -> 9430 (+45.3%) | 6490 -> 9430 (+45.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/booleans.velo / native | 250 -> 250 (+0.0%) | 250 -> 250 (+0.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/bubblesort.velo / vm | 83260 -> 83410 (+0.2%) | 83260 -> 83410 (+0.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/bubblesort.velo / native | 18000 -> 17660 (-1.9%) | 18000 -> 17660 (-1.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/bytes_basics.velo / vm | 17450 -> 20050 (+14.9%) | 17450 -> 20050 (+14.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/bytes_basics.velo / native | 9820 -> 6950 (-29.2%) | 9820 -> 6950 (-29.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/chan_bounded.velo / vm | 7760 -> 16510 (+112.8%) | 7760 -> 16510 (+112.8%) | 0 -> 0 (0.0%) | 3710 -> 4010 (+8.1%) |
| examples/chan_bounded.velo / native | 3400 -> 3000 (-11.8%) | 3400 -> 3000 (-11.8%) | 0 -> 0 (0.0%) | 1220 -> 1090 (-10.7%) |
| examples/chan_close.velo / vm | 9110 -> 14890 (+63.4%) | 9110 -> 14890 (+63.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/chan_close.velo / native | 1760 -> 920 (-47.7%) | 1760 -> 920 (-47.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/chan_domain_match.velo / vm | 10690 -> 13671 (+27.9%) | 10690 -> 13671 (+27.9%) | 0 -> 0 (0.0%) | 1840 -> 1470 (-20.1%) |
| examples/chan_domain_match.velo / native | 5200 -> 4650 (-10.6%) | 5200 -> 4650 (-10.6%) | 0 -> 0 (0.0%) | 1060 -> 950 (-10.4%) |
| examples/chan_forwarder.velo / vm | 10550 -> 15420 (+46.2%) | 10550 -> 15420 (+46.2%) | 0 -> 0 (0.0%) | 11570 -> 10580 (-8.6%) |
| examples/chan_forwarder.velo / native | 4760 -> 3740 (-21.4%) | 4760 -> 3740 (-21.4%) | 0 -> 0 (0.0%) | 4480 -> 3270 (-27.0%) |
| examples/chan_owner_backpressure.velo / vm | 15010 -> 20070 (+33.7%) | 15010 -> 20070 (+33.7%) | 0 -> 0 (0.0%) | 7020 -> 4850 (-30.9%) |
| examples/chan_owner_backpressure.velo / native | 4730 -> 3430 (-27.5%) | 4730 -> 3430 (-27.5%) | 0 -> 0 (0.0%) | 1450 -> 1090 (-24.8%) |
| examples/chan_owner_feeds.velo / vm | 11510 -> 17570 (+52.6%) | 11510 -> 17570 (+52.6%) | 0 -> 0 (0.0%) | 3880 -> 3270 (-15.7%) |
| examples/chan_owner_feeds.velo / native | 4060 -> 2980 (-26.6%) | 4060 -> 2980 (-26.6%) | 0 -> 0 (0.0%) | 1430 -> 810 (-43.4%) |
| examples/chan_owner_recv.velo / vm | 8470 -> 17760 (+109.7%) | 8470 -> 17760 (+109.7%) | 0 -> 0 (0.0%) | 8230 -> 8370 (+1.7%) |
| examples/chan_owner_recv.velo / native | 4290 -> 3520 (-17.9%) | 4290 -> 3520 (-17.9%) | 0 -> 0 (0.0%) | 2590 -> 2110 (-18.5%) |
| examples/chan_producer_branches.velo / vm | 9890 -> 18900 (+91.1%) | 9890 -> 18900 (+91.1%) | 0 -> 0 (0.0%) | 4800 -> 5610 (+16.9%) |
| examples/chan_producer_branches.velo / native | 3750 -> 5630 (+50.1%) | 3750 -> 5630 (+50.1%) | 0 -> 0 (0.0%) | 1490 -> 1620 (+8.7%) |
| examples/chan_recv_byref.velo / vm | 7550 -> 12560 (+66.4%) | 7550 -> 12560 (+66.4%) | 0 -> 0 (0.0%) | 5120 -> 4390 (-14.3%) |
| examples/chan_recv_byref.velo / native | 4610 -> 3860 (-16.3%) | 4610 -> 3860 (-16.3%) | 0 -> 0 (0.0%) | 1890 -> 2390 (+26.5%) |
| examples/chan_sync_helper.velo / vm | 7840 -> 15370 (+96.0%) | 7840 -> 15370 (+96.0%) | 0 -> 0 (0.0%) | 2480 -> 3330 (+34.3%) |
| examples/chan_sync_helper.velo / native | 4650 -> 3820 (-17.8%) | 4650 -> 3820 (-17.8%) | 0 -> 0 (0.0%) | 1540 -> 1000 (-35.1%) |
| examples/chan_two_consumers.velo / vm | 10270 -> 21550 (+109.8%) | 10270 -> 21550 (+109.8%) | 0 -> 0 (0.0%) | 9810 -> 10050 (+2.4%) |
| examples/chan_two_consumers.velo / native | 5450 -> 3930 (-27.9%) | 5450 -> 3930 (-27.9%) | 0 -> 0 (0.0%) | 4220 -> 2670 (-36.7%) |
| examples/channels.velo / vm | 8910 -> 17260 (+93.7%) | 8910 -> 17260 (+93.7%) | 0 -> 0 (0.0%) | 10100 -> 10090 (-0.1%) |
| examples/channels.velo / native | 4240 -> 4820 (+13.7%) | 4240 -> 4820 (+13.7%) | 0 -> 0 (0.0%) | 2890 -> 3290 (+13.8%) |
| examples/char_result.velo / vm | 5400 -> 7250 (+34.3%) | 5400 -> 7250 (+34.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/char_result.velo / native | 130 -> 200 (+53.8%) | 130 -> 200 (+53.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/closures.velo / vm | 13790 -> 15540 (+12.7%) | 13790 -> 15540 (+12.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/closures.velo / native | 8320 -> 6060 (-27.2%) | 8320 -> 6060 (-27.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/command_args.velo / vm | 9440 -> 15910 (+68.5%) | 9440 -> 15910 (+68.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/command_args.velo / native | 1820 -> 1650 (-9.3%) | 1820 -> 1650 (-9.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/command_dispatch.velo / vm | 3580 -> 5900 (+64.8%) | 3580 -> 5900 (+64.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/command_dispatch.velo / native | 1300 -> 1090 (-16.2%) | 1300 -> 1090 (-16.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/compile_reflection.velo / vm | 17660 -> 23200 (+31.4%) | 17660 -> 23200 (+31.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/compile_reflection.velo / native | 7580 -> 5650 (-25.5%) | 7580 -> 5650 (-25.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/comprehension_iterables.velo / vm | 14490 -> 19270 (+33.0%) | 14490 -> 19270 (+33.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/comprehension_iterables.velo / native | 3950 -> 3510 (-11.1%) | 3950 -> 3510 (-11.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/comprehensions.velo / vm | 15460 -> 20160 (+30.4%) | 15460 -> 20160 (+30.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/comprehensions.velo / native | 6090 -> 3450 (-43.3%) | 6090 -> 3450 (-43.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/concurrency.velo / vm | 6710 -> 15850 (+136.2%) | 6710 -> 15850 (+136.2%) | 0 -> 0 (0.0%) | 5670 -> 5080 (-10.4%) |
| examples/concurrency.velo / native | 3500 -> 2540 (-27.4%) | 3500 -> 2540 (-27.4%) | 0 -> 0 (0.0%) | 1590 -> 1160 (-27.0%) |
| examples/const_generics.velo / vm | 12690 -> 19410 (+53.0%) | 12690 -> 19410 (+53.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/const_generics.velo / native | 8210 -> 5760 (-29.8%) | 8210 -> 5760 (-29.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/const_tables.velo / vm | 18160 -> 22520 (+24.0%) | 18160 -> 22520 (+24.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/const_tables.velo / native | 3630 -> 5310 (+46.3%) | 3630 -> 5310 (+46.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/control_flow.velo / vm | 6630 -> 11970 (+80.5%) | 6630 -> 11970 (+80.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/control_flow.velo / native | 190 -> 190 (+0.0%) | 190 -> 190 (+0.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_for.velo / vm | 38570 -> 28880 (-25.1%) | 38570 -> 28880 (-25.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_for.velo / native | 670 -> 1270 (+89.6%) | 670 -> 1270 (+89.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_for_list.velo / vm | 105880 -> 95940 (-9.4%) | 105880 -> 95940 (-9.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_for_list.velo / native | 11900 -> 12060 (+1.3%) | 11900 -> 12060 (+1.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_index_scan.velo / vm | 8490 -> 15500 (+82.6%) | 8490 -> 15500 (+82.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_index_scan.velo / native | 1440 -> 1090 (-24.3%) | 1440 -> 1090 (-24.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_loop.velo / vm | 38660 -> 31290 (-19.1%) | 38660 -> 31290 (-19.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_loop.velo / native | 670 -> 1570 (+134.3%) | 670 -> 1570 (+134.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_scan.velo / vm | 7390 -> 10780 (+45.9%) | 7390 -> 10780 (+45.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_scan.velo / native | 1320 -> 1350 (+2.3%) | 1320 -> 1350 (+2.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_search.velo / vm | 7410 -> 12420 (+67.6%) | 7410 -> 12420 (+67.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_search.velo / native | 770 -> 380 (-50.6%) | 770 -> 380 (-50.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_set.velo / vm | 9560 -> 12200 (+27.6%) | 9560 -> 12200 (+27.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_set.velo / native | 2000 -> 2310 (+15.5%) | 2000 -> 2310 (+15.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/copy_on_write.velo / vm | 7900 -> 17950 (+127.2%) | 7900 -> 17950 (+127.2%) | 0 -> 0 (0.0%) | 750 -> 970 (+29.3%) |
| examples/copy_on_write.velo / native | 5070 -> 7240 (+42.8%) | 5070 -> 7240 (+42.8%) | 0 -> 0 (0.0%) | 950 -> 940 (-1.1%) |
| examples/cuda_hello.velo / vm | new | new | new | new |
| examples/cuda_hello.velo / native | new | new | new | new |
| examples/dataflow.velo / vm | 6860 -> 14070 (+105.1%) | 6860 -> 14070 (+105.1%) | 0 -> 0 (0.0%) | 6090 -> 7120 (+16.9%) |
| examples/dataflow.velo / native | 3650 -> 2830 (-22.5%) | 3650 -> 2830 (-22.5%) | 0 -> 0 (0.0%) | 1470 -> 1300 (-11.6%) |
| examples/datasets_demo.velo / vm | 19090 -> 23450 (+22.8%) | 19090 -> 23450 (+22.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/datasets_demo.velo / native | 8780 -> 9620 (+9.6%) | 8780 -> 9620 (+9.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/datetime.velo / vm | 33921 -> 40560 (+19.6%) | 33921 -> 40560 (+19.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/datetime.velo / native | 14770 -> 13960 (-5.5%) | 14770 -> 13960 (-5.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/default_args.velo / vm | 14150 -> 18300 (+29.3%) | 14150 -> 18300 (+29.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/default_args.velo / native | 4980 -> 4640 (-6.8%) | 4980 -> 4640 (-6.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/deferred_gate.velo / vm | 14310 -> 19080 (+33.3%) | 14310 -> 19080 (+33.3%) | 0 -> 0 (0.0%) | 10316182 -> 10065255 (-2.4%) |
| examples/deferred_gate.velo / native | 12390 -> 9420 (-24.0%) | 12390 -> 9420 (-24.0%) | 0 -> 0 (0.0%) | 10348823 -> 10066405 (-2.7%) |
| examples/derive.velo / vm | 17940 -> 21300 (+18.7%) | 17940 -> 21300 (+18.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/derive.velo / native | 7710 -> 7060 (-8.4%) | 7710 -> 7060 (-8.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/derive_iter.velo / vm | 35911 -> 50491 (+40.6%) | 35911 -> 50491 (+40.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/derive_iter.velo / native | 12710 -> 13280 (+4.5%) | 12710 -> 13280 (+4.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/derive_name.velo / vm | 10990 -> 17630 (+60.4%) | 10990 -> 17630 (+60.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/derive_name.velo / native | 4860 -> 3900 (-19.8%) | 4860 -> 3900 (-19.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/dict_compare.velo / vm | 12660 -> 18090 (+42.9%) | 12660 -> 18090 (+42.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/dict_compare.velo / native | 4500 -> 3230 (-28.2%) | 4500 -> 3230 (-28.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/dict_int_match.velo / vm | 6160 -> 16450 (+167.0%) | 6160 -> 16450 (+167.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/dict_int_match.velo / native | 2280 -> 1530 (-32.9%) | 2280 -> 1530 (-32.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/dict_int_mutate.velo / vm | 11620 -> 15810 (+36.1%) | 11620 -> 15810 (+36.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/dict_int_mutate.velo / native | 2670 -> 2800 (+4.9%) | 2670 -> 2800 (+4.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/dicts.velo / vm | 11630 -> 14780 (+27.1%) | 11630 -> 14780 (+27.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/dicts.velo / native | 1980 -> 1880 (-5.1%) | 1980 -> 1880 (-5.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/domain_deadline.velo / vm | 7070 -> 14580 (+106.2%) | 7070 -> 14580 (+106.2%) | 0 -> 0 (0.0%) | 1840 -> 2800 (+52.2%) |
| examples/domain_deadline.velo / native | 4120 -> 4730 (+14.8%) | 4120 -> 4730 (+14.8%) | 0 -> 0 (0.0%) | 1410 -> 1570 (+11.3%) |
| examples/domain_escape_error.velo / vm | 34950 -> 15770 (-54.9%) | 34950 -> 15770 (-54.9%) | 0 -> 0 (0.0%) | 8750 -> 3020 (-65.5%) |
| examples/domain_escape_error.velo / native | 31700 -> 16590 (-47.7%) | 31700 -> 16590 (-47.7%) | 0 -> 0 (0.0%) | 3270 -> 3050 (-6.7%) |
| examples/domain_in_loop.velo / vm | 7890 -> 22540 (+185.7%) | 7890 -> 22540 (+185.7%) | 0 -> 0 (0.0%) | 900 -> 2990 (+232.2%) |
| examples/domain_in_loop.velo / native | 3710 -> 2830 (-23.7%) | 3710 -> 2830 (-23.7%) | 0 -> 0 (0.0%) | 850 -> 1000 (+17.6%) |
| examples/domain_sleep.velo / vm | 5050 -> 19270 (+281.6%) | 5050 -> 19270 (+281.6%) | 0 -> 0 (0.0%) | 970 -> 1110 (+14.4%) |
| examples/domain_sleep.velo / native | 5320 -> 3050 (-42.7%) | 5320 -> 3050 (-42.7%) | 0 -> 0 (0.0%) | 2260 -> 770 (-65.9%) |
| examples/dotted.velo / vm | 17490 -> 22730 (+30.0%) | 17490 -> 22730 (+30.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/dotted.velo / native | 1270 -> 1270 (+0.0%) | 1270 -> 1270 (+0.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/double_buffer.velo / vm | 10360 -> 19170 (+85.0%) | 10360 -> 19170 (+85.0%) | 0 -> 0 (0.0%) | 9120 -> 7840 (-14.0%) |
| examples/double_buffer.velo / native | 7960 -> 5980 (-24.9%) | 7960 -> 5980 (-24.9%) | 0 -> 0 (0.0%) | 7360 -> 5710 (-22.4%) |
| examples/elementwise_kernels.velo / vm | 44830 -> 49780 (+11.0%) | 44830 -> 49780 (+11.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/elementwise_kernels.velo / native | 29860 -> 28540 (-4.4%) | 29860 -> 28540 (-4.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/entry_fallible_str_faults.velo / vm | 11260 -> 23580 (+109.4%) | 11260 -> 23580 (+109.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/entry_fallible_str_faults.velo / native | 4440 -> 4070 (-8.3%) | 4440 -> 4070 (-8.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/entry_none_result.velo / vm | 10800 -> 12530 (+16.0%) | 10800 -> 12530 (+16.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/entry_none_result.velo / native | 4240 -> 4100 (-3.3%) | 4240 -> 4100 (-3.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/enum_main.velo / vm | 7200 -> 13460 (+86.9%) | 7200 -> 13460 (+86.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/enum_main.velo / native | 140 -> 100 (-28.6%) | 140 -> 100 (-28.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/enums.velo / vm | 6660 -> 10350 (+55.4%) | 6660 -> 10350 (+55.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/enums.velo / native | 150 -> 120 (-20.0%) | 150 -> 120 (-20.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/errors.velo / vm | 12610 -> 18660 (+48.0%) | 12610 -> 18660 (+48.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/errors.velo / native | 5420 -> 4960 (-8.5%) | 5420 -> 4960 (-8.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/escape_join.velo / vm | 7040 -> 14440 (+105.1%) | 7040 -> 14440 (+105.1%) | 0 -> 0 (0.0%) | 6691 -> 7550 (+12.8%) |
| examples/escape_join.velo / native | 8080 -> 5410 (-33.0%) | 8080 -> 5410 (-33.0%) | 0 -> 0 (0.0%) | 1880 -> 1290 (-31.4%) |
| examples/expr_tree.velo / vm | 8870 -> 14720 (+66.0%) | 8870 -> 14720 (+66.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/expr_tree.velo / native | 1640 -> 1800 (+9.8%) | 1640 -> 1800 (+9.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/extern_bool.velo / vm | 22540 -> 26750 (+18.7%) | 22540 -> 26750 (+18.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/extern_bool.velo / native | 9970 -> 6960 (-30.2%) | 9970 -> 6960 (-30.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/extern_out.velo / vm | 20700 -> 25720 (+24.3%) | 20700 -> 25720 (+24.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/extern_out.velo / native | 3650 -> 3320 (-9.0%) | 3650 -> 3320 (-9.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/extern_view.velo / vm | 19020 -> 23420 (+23.1%) | 19020 -> 23420 (+23.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/extern_view.velo / native | 8400 -> 6150 (-26.8%) | 8400 -> 6150 (-26.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/fallible_generator.velo / vm | 13550 -> 31610 (+133.3%) | 13550 -> 31610 (+133.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/fallible_generator.velo / native | 2630 -> 2170 (-17.5%) | 2630 -> 2170 (-17.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/fallible_tuple.velo / vm | 13040 -> 22920 (+75.8%) | 13040 -> 22920 (+75.8%) | 0 -> 0 (0.0%) | 1400 -> 840 (-40.0%) |
| examples/fallible_tuple.velo / native | 4380 -> 3560 (-18.7%) | 4380 -> 3560 (-18.7%) | 0 -> 0 (0.0%) | 1200 -> 1010 (-15.8%) |
| examples/fanout.velo / vm | 7580 -> 16580 (+118.7%) | 7580 -> 16580 (+118.7%) | 0 -> 0 (0.0%) | 820 -> 990 (+20.7%) |
| examples/fanout.velo / native | 4170 -> 3380 (-18.9%) | 4170 -> 3380 (-18.9%) | 0 -> 0 (0.0%) | 890 -> 830 (-6.7%) |
| examples/fanout_list.velo / vm | 7320 -> 17910 (+144.7%) | 7320 -> 17910 (+144.7%) | 0 -> 0 (0.0%) | 1240 -> 1010 (-18.5%) |
| examples/fanout_list.velo / native | 4500 -> 4200 (-6.7%) | 4500 -> 4200 (-6.7%) | 0 -> 0 (0.0%) | 890 -> 820 (-7.9%) |
| examples/field_defaults.velo / vm | 7860 -> 13390 (+70.4%) | 7860 -> 13390 (+70.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/field_defaults.velo / native | 1680 -> 950 (-43.5%) | 1680 -> 950 (-43.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/flags_enum.velo / vm | 9010 -> 12880 (+43.0%) | 9010 -> 12880 (+43.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/flags_enum.velo / native | 180 -> 250 (+38.9%) | 180 -> 250 (+38.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/function_value_tables.velo / vm | new | new | new | new |
| examples/function_value_tables.velo / native | new | new | new | new |
| examples/functions.velo / vm | 11480 -> 14110 (+22.9%) | 11480 -> 14110 (+22.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/functions.velo / native | 660 -> 640 (-3.0%) | 660 -> 640 (-3.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/gather_sum.velo / vm | 7290 -> 14720 (+101.9%) | 7290 -> 14720 (+101.9%) | 0 -> 0 (0.0%) | 810 -> 1180 (+45.7%) |
| examples/gather_sum.velo / native | 4430 -> 4330 (-2.3%) | 4430 -> 4330 (-2.3%) | 0 -> 0 (0.0%) | 920 -> 790 (-14.1%) |
| examples/generator_tasks.velo / vm | 12920 -> 20770 (+60.8%) | 12920 -> 20770 (+60.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/generator_tasks.velo / native | 2370 -> 1810 (-23.6%) | 2370 -> 1810 (-23.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/generic_struct_cross.velo / vm | 13300 -> 15920 (+19.7%) | 13300 -> 15920 (+19.7%) | 0 -> 0 (0.0%) | 1290 -> 1180 (-8.5%) |
| examples/generic_struct_cross.velo / native | 5230 -> 4820 (-7.8%) | 5230 -> 4820 (-7.8%) | 0 -> 0 (0.0%) | 910 -> 860 (-5.5%) |
| examples/generic_struct_graph_cross.velo / vm | 12830 -> 19560 (+52.5%) | 12830 -> 19560 (+52.5%) | 0 -> 0 (0.0%) | 1010 -> 1240 (+22.8%) |
| examples/generic_struct_graph_cross.velo / native | 6060 -> 5710 (-5.8%) | 6060 -> 5710 (-5.8%) | 0 -> 0 (0.0%) | 3500 -> 760 (-78.3%) |
| examples/generics.velo / vm | 7401 -> 15520 (+109.7%) | 7401 -> 15520 (+109.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/generics.velo / native | 1660 -> 1720 (+3.6%) | 1660 -> 1720 (+3.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/grad_descent.velo / vm | 207791 -> 228651 (+10.0%) | 207791 -> 228651 (+10.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/grad_descent.velo / native | 147280 -> 150611 (+2.3%) | 147280 -> 150611 (+2.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/inline_await.velo / vm | 8920 -> 18000 (+101.8%) | 8920 -> 18000 (+101.8%) | 0 -> 0 (0.0%) | 830 -> 940 (+13.3%) |
| examples/inline_await.velo / native | 4370 -> 2630 (-39.8%) | 4370 -> 2630 (-39.8%) | 0 -> 0 (0.0%) | 1090 -> 660 (-39.4%) |
| examples/lambda_in_async.velo / vm | 6460 -> 13480 (+108.7%) | 6460 -> 13480 (+108.7%) | 0 -> 0 (0.0%) | 1040 -> 2480 (+138.5%) |
| examples/lambda_in_async.velo / native | 2950 -> 4210 (+42.7%) | 2950 -> 4210 (+42.7%) | 0 -> 0 (0.0%) | 1620 -> 3080 (+90.1%) |
| examples/linked_list.velo / vm | 7670 -> 11800 (+53.8%) | 7670 -> 11800 (+53.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/linked_list.velo / native | 1500 -> 1510 (+0.7%) | 1500 -> 1510 (+0.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/list_of_sums.velo / vm | 11190 -> 24550 (+119.4%) | 11190 -> 24550 (+119.4%) | 0 -> 0 (0.0%) | 880 -> 1030 (+17.0%) |
| examples/list_of_sums.velo / native | 8600 -> 4920 (-42.8%) | 8600 -> 4920 (-42.8%) | 0 -> 0 (0.0%) | 1100 -> 750 (-31.8%) |
| examples/list_str_compare.velo / vm | 11970 -> 18630 (+55.6%) | 11970 -> 18630 (+55.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/list_str_compare.velo / native | 2270 -> 1600 (-29.5%) | 2270 -> 1600 (-29.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/lists.velo / vm | 8090 -> 13610 (+68.2%) | 8090 -> 13610 (+68.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/lists.velo / native | 1420 -> 1600 (+12.7%) | 1420 -> 1600 (+12.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/macro_item.velo / vm | 7310 -> 11880 (+62.5%) | 7310 -> 11880 (+62.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/macro_item.velo / native | 4710 -> 4850 (+3.0%) | 4710 -> 4850 (+3.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/macro_procedural.velo / vm | 8630 -> 12500 (+44.8%) | 8630 -> 12500 (+44.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/macro_procedural.velo / native | 6320 -> 6490 (+2.7%) | 6320 -> 6490 (+2.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/macro_template.velo / vm | 12190 -> 15930 (+30.7%) | 12190 -> 15930 (+30.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/macro_template.velo / native | 7430 -> 6750 (-9.2%) | 7430 -> 6750 (-9.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/mandelbrot.velo / vm | 1163554 -> 632402 (-45.6%) | 1163554 -> 632402 (-45.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/mandelbrot.velo / native | 68800 -> 58580 (-14.9%) | 68800 -> 58580 (-14.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/match_captures.velo / vm | 7380 -> 22990 (+211.5%) | 7380 -> 22990 (+211.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/match_captures.velo / native | 1340 -> 1320 (-1.5%) | 1340 -> 1320 (-1.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/match_park.velo / vm | 4660 -> 5420 (+16.3%) | 4660 -> 5420 (+16.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/match_park.velo / native | 350 -> 590 (+68.6%) | 350 -> 590 (+68.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/match_strings.velo / vm | 9420 -> 15060 (+59.9%) | 9420 -> 15060 (+59.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/match_strings.velo / native | 1580 -> 1180 (-25.3%) | 1580 -> 1180 (-25.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/math.velo / vm | 23531 -> 24150 (+2.6%) | 23531 -> 24150 (+2.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/math.velo / native | 4980 -> 4640 (-6.8%) | 4980 -> 4640 (-6.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/matmul.velo / vm | 85380 -> 65110 (-23.7%) | 85380 -> 65110 (-23.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/matmul.velo / native | 48690 -> 40241 (-17.4%) | 48690 -> 40241 (-17.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/mixed_native.velo / vm | 6100 -> 10470 (+71.6%) | 6100 -> 10470 (+71.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/mixed_native.velo / native | 1170 -> 1380 (+17.9%) | 1170 -> 1380 (+17.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/model_roundtrip.velo / vm | 96070 -> 97980 (+2.0%) | 96070 -> 97980 (+2.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/model_roundtrip.velo / native | 85200 -> 81270 (-4.6%) | 85200 -> 81270 (-4.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/multi_generic_struct_cross.velo / vm | 8610 -> 18170 (+111.0%) | 8610 -> 18170 (+111.0%) | 0 -> 0 (0.0%) | 880 -> 1130 (+28.4%) |
| examples/multi_generic_struct_cross.velo / native | 4010 -> 3160 (-21.2%) | 4010 -> 3160 (-21.2%) | 0 -> 0 (0.0%) | 900 -> 680 (-24.4%) |
| examples/mutable_lists.velo / vm | 11140 -> 14580 (+30.9%) | 11140 -> 14580 (+30.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/mutable_lists.velo / native | 1430 -> 1500 (+4.9%) | 1430 -> 1500 (+4.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/named_loop_async.velo / vm | 8810 -> 13310 (+51.1%) | 8810 -> 13310 (+51.1%) | 0 -> 0 (0.0%) | 960 -> 980 (+2.1%) |
| examples/named_loop_async.velo / native | 14780 -> 7090 (-52.0%) | 14780 -> 7090 (-52.0%) | 0 -> 0 (0.0%) | 1690 -> 1120 (-33.7%) |
| examples/named_loop_sync.velo / vm | 80941 -> 76940 (-4.9%) | 80941 -> 76940 (-4.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/named_loop_sync.velo / native | 265510 -> 335471 (+26.3%) | 265510 -> 335471 (+26.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/nested_generics.velo / vm | 13480 -> 18210 (+35.1%) | 13480 -> 18210 (+35.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/nested_generics.velo / native | 2610 -> 2020 (-22.6%) | 2610 -> 2020 (-22.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/nqueens.velo / vm | 4117263 -> 2524387 (-38.7%) | 4117263 -> 2524387 (-38.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/nqueens.velo / native | 342251 -> 488011 (+42.6%) | 342251 -> 488011 (+42.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/one_liners.velo / vm | 8220 -> 14670 (+78.5%) | 8220 -> 14670 (+78.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/one_liners.velo / native | 1280 -> 1450 (+13.3%) | 1280 -> 1450 (+13.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/operators.velo / vm | 6550 -> 10280 (+56.9%) | 6550 -> 10280 (+56.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/operators.velo / native | 830 -> 630 (-24.1%) | 830 -> 630 (-24.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/parallel_for_capture.velo / vm | 19550 -> 30360 (+55.3%) | 19550 -> 30360 (+55.3%) | 0 -> 0 (0.0%) | 11910 -> 14630 (+22.8%) |
| examples/parallel_for_capture.velo / native | 6750 -> 5670 (-16.0%) | 6750 -> 5670 (-16.0%) | 0 -> 0 (0.0%) | 3660 -> 3000 (-18.0%) |
| examples/parallel_for_min.velo / vm | 18120 -> 27120 (+49.7%) | 18120 -> 27120 (+49.7%) | 0 -> 0 (0.0%) | 14010 -> 15320 (+9.4%) |
| examples/parallel_for_min.velo / native | 7460 -> 5250 (-29.6%) | 7460 -> 5250 (-29.6%) | 0 -> 0 (0.0%) | 4200 -> 3080 (-26.7%) |
| examples/parallel_for_nd.velo / vm | 12670 -> 21630 (+70.7%) | 12670 -> 21630 (+70.7%) | 0 -> 0 (0.0%) | 10400 -> 12290 (+18.2%) |
| examples/parallel_for_nd.velo / native | 5980 -> 4640 (-22.4%) | 5980 -> 4640 (-22.4%) | 0 -> 0 (0.0%) | 8640 -> 6650 (-23.0%) |
| examples/paths.velo / vm | 184120 -> 141540 (-23.1%) | 184120 -> 141540 (-23.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/paths.velo / native | 50780 -> 43240 (-14.8%) | 50780 -> 43240 (-14.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/pattern_matching.velo / vm | 9570 -> 21210 (+121.6%) | 9570 -> 21210 (+121.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/pattern_matching.velo / native | 1990 -> 1980 (-0.5%) | 1990 -> 1980 (-0.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/poll_loop.velo / vm | 3210 -> 7900 (+146.1%) | 3210 -> 7900 (+146.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/poll_loop.velo / native | 370 -> 600 (+62.2%) | 370 -> 600 (+62.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/print.velo / vm | 27950 -> 39210 (+40.3%) | 27950 -> 39210 (+40.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/print.velo / native | 19470 -> 15730 (-19.2%) | 19470 -> 15730 (-19.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/priority.velo / vm | 12820 -> 19480 (+52.0%) | 12820 -> 19480 (+52.0%) | 0 -> 0 (0.0%) | 24430 -> 24520 (+0.4%) |
| examples/priority.velo / native | 5000 -> 4030 (-19.4%) | 5000 -> 4030 (-19.4%) | 0 -> 0 (0.0%) | 15690 -> 12850 (-18.1%) |
| examples/protocol_await_result.velo / vm | 7140 -> 14050 (+96.8%) | 7140 -> 14050 (+96.8%) | 0 -> 0 (0.0%) | 920 -> 1170 (+27.2%) |
| examples/protocol_await_result.velo / native | 3310 -> 2650 (-19.9%) | 3310 -> 2650 (-19.9%) | 0 -> 0 (0.0%) | 1020 -> 830 (-18.6%) |
| examples/protocol_in_async.velo / vm | 8480 -> 15990 (+88.6%) | 8480 -> 15990 (+88.6%) | 0 -> 0 (0.0%) | 920 -> 1030 (+12.0%) |
| examples/protocol_in_async.velo / native | 4970 -> 2430 (-51.1%) | 4970 -> 2430 (-51.1%) | 0 -> 0 (0.0%) | 1850 -> 790 (-57.3%) |
| examples/protocol_list.velo / vm | 6280 -> 16980 (+170.4%) | 6280 -> 16980 (+170.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/protocol_list.velo / native | 1940 -> 1870 (-3.6%) | 1940 -> 1870 (-3.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/protocol_select.velo / vm | 6550 -> 13430 (+105.0%) | 6550 -> 13430 (+105.0%) | 0 -> 0 (0.0%) | 1890 -> 1910 (+1.1%) |
| examples/protocol_select.velo / native | 4631 -> 3380 (-27.0%) | 4631 -> 3380 (-27.0%) | 0 -> 0 (0.0%) | 1210 -> 850 (-29.8%) |
| examples/protocol_spawn_arg.velo / vm | 7200 -> 25330 (+251.8%) | 7200 -> 25330 (+251.8%) | 0 -> 0 (0.0%) | 900 -> 1390 (+54.4%) |
| examples/protocol_spawn_arg.velo / native | 4300 -> 4070 (-5.3%) | 4300 -> 4070 (-5.3%) | 0 -> 0 (0.0%) | 1490 -> 740 (-50.3%) |
| examples/query_as_demo.velo / vm | 868133 -> 795442 (-8.4%) | 868133 -> 795442 (-8.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/query_as_demo.velo / native | - -> 234281 | - -> 234281 | - -> 0 | - -> - |
| examples/random.velo / vm | 9560 -> 17940 (+87.7%) | 9560 -> 17940 (+87.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/random.velo / native | 1480 -> 2570 (+73.6%) | 1480 -> 2570 (+73.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/range.velo / vm | 9710 -> 15041 (+54.9%) | 9710 -> 15041 (+54.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/range.velo / native | 800 -> 790 (-1.2%) | 800 -> 790 (-1.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/refine_narrow.velo / vm | 10091 -> 23311 (+131.0%) | 10091 -> 23311 (+131.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/refine_narrow.velo / native | 1950 -> 1520 (-22.1%) | 1950 -> 1520 (-22.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/refine_of.velo / vm | 13990 -> 19020 (+36.0%) | 13990 -> 19020 (+36.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/refine_of.velo / native | 2240 -> 2350 (+4.9%) | 2240 -> 2350 (+4.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/reflection.velo / vm | 6690 -> 11410 (+70.6%) | 6690 -> 11410 (+70.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/reflection.velo / native | 1000 -> 770 (-23.0%) | 1000 -> 770 (-23.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/regex.velo / vm | 31290 -> 42930 (+37.2%) | 31290 -> 42930 (+37.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/regex.velo / native | 21100 -> 18150 (-14.0%) | 21100 -> 18150 (-14.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/secrets.velo / vm | 122011 -> 102520 (-16.0%) | 122011 -> 102520 (-16.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/secrets.velo / native | 23900 -> 23270 (-2.6%) | 23900 -> 23270 (-2.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/select.velo / vm | 8640 -> 17060 (+97.5%) | 8640 -> 17060 (+97.5%) | 0 -> 0 (0.0%) | 3070 -> 3480 (+13.4%) |
| examples/select.velo / native | 10200 -> 3380 (-66.9%) | 10200 -> 3380 (-66.9%) | 0 -> 0 (0.0%) | 1370 -> 3420 (+149.6%) |
| examples/select_multi_byref.velo / vm | 25400 -> 16790 (-33.9%) | 25400 -> 16790 (-33.9%) | 0 -> 0 (0.0%) | 3320 -> 2190 (-34.0%) |
| examples/select_multi_byref.velo / native | 20500 -> 25650 (+25.1%) | 20500 -> 25650 (+25.1%) | 0 -> 0 (0.0%) | 1490 -> 1610 (+8.1%) |
| examples/select_multi_byref_loop.velo / vm | 10890 -> 22321 (+105.0%) | 10890 -> 22321 (+105.0%) | 0 -> 0 (0.0%) | 1770 -> 2360 (+33.3%) |
| examples/select_multi_byref_loop.velo / native | 6890 -> 5170 (-25.0%) | 6890 -> 5170 (-25.0%) | 0 -> 0 (0.0%) | 1510 -> 1560 (+3.3%) |
| examples/select_typed_cases.velo / vm | 9610 -> 17090 (+77.8%) | 9610 -> 17090 (+77.8%) | 0 -> 0 (0.0%) | 2060 -> 2890 (+40.3%) |
| examples/select_typed_cases.velo / native | 6290 -> 4250 (-32.4%) | 6290 -> 4250 (-32.4%) | 0 -> 0 (0.0%) | 1440 -> 1560 (+8.3%) |
| examples/sets.velo / vm | 9070 -> 14180 (+56.3%) | 9070 -> 14180 (+56.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/sets.velo / native | 2400 -> 1580 (-34.2%) | 2400 -> 1580 (-34.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/shapes.velo / vm | 4820 -> 15720 (+226.1%) | 4820 -> 15720 (+226.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/shapes.velo / native | 1740 -> 1090 (-37.4%) | 1740 -> 1090 (-37.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/sizeof.velo / vm | 3710 -> 9910 (+167.1%) | 3710 -> 9910 (+167.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/sizeof.velo / native | 1030 -> 790 (-23.3%) | 1030 -> 790 (-23.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/sort.velo / vm | 21791 -> 34260 (+57.2%) | 21791 -> 34260 (+57.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/sort.velo / native | 4960 -> 4890 (-1.4%) | 4960 -> 4890 (-1.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/sql_parse_demo.velo / vm | 351631 -> 264751 (-24.7%) | 351631 -> 264751 (-24.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/sql_parse_demo.velo / native | 77590 -> 85060 (+9.6%) | 77590 -> 85060 (+9.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/sqlite3.velo / vm | 269751 -> 302630 (+12.2%) | 269751 -> 302630 (+12.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/sqlite3.velo / native | 190231 -> 194881 (+2.4%) | 190231 -> 194881 (+2.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/str_comprehensions.velo / vm | 17650 -> 21430 (+21.4%) | 17650 -> 21430 (+21.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/str_comprehensions.velo / native | 6810 -> 7320 (+7.5%) | 6810 -> 7320 (+7.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/str_enum.velo / vm | 13060 -> 19580 (+49.9%) | 13060 -> 19580 (+49.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/str_enum.velo / native | 5060 -> 4230 (-16.4%) | 5060 -> 4230 (-16.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/string_methods.velo / vm | 11080 -> 17910 (+61.6%) | 11080 -> 17910 (+61.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/string_methods.velo / native | 2820 -> 2811 (-0.3%) | 2820 -> 2811 (-0.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/strings.velo / vm | 8870 -> 12430 (+40.1%) | 8870 -> 12430 (+40.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/strings.velo / native | 3670 -> 3690 (+0.5%) | 3670 -> 3690 (+0.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/struct_invariant.velo / vm | 14860 -> 23281 (+56.7%) | 14860 -> 23281 (+56.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/struct_invariant.velo / native | 3480 -> 2640 (-24.1%) | 3480 -> 2640 (-24.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/structs.velo / vm | 11430 -> 15980 (+39.8%) | 11430 -> 15980 (+39.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/structs.velo / native | 7620 -> 5740 (-24.7%) | 7620 -> 5740 (-24.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/sum_await_result.velo / vm | 6560 -> 17310 (+163.9%) | 6560 -> 17310 (+163.9%) | 0 -> 0 (0.0%) | 850 -> 1010 (+18.8%) |
| examples/sum_await_result.velo / native | 4300 -> 2680 (-37.7%) | 4300 -> 2680 (-37.7%) | 0 -> 0 (0.0%) | 1330 -> 920 (-30.8%) |
| examples/sum_in_async.velo / vm | 7190 -> 13640 (+89.7%) | 7190 -> 13640 (+89.7%) | 0 -> 0 (0.0%) | 1130 -> 1220 (+8.0%) |
| examples/sum_in_async.velo / native | 3860 -> 4140 (+7.3%) | 3860 -> 4140 (+7.3%) | 0 -> 0 (0.0%) | 3130 -> 1620 (-48.2%) |
| examples/sum_select.velo / vm | 6780 -> 13340 (+96.8%) | 6780 -> 13340 (+96.8%) | 0 -> 0 (0.0%) | 1560 -> 1790 (+14.7%) |
| examples/sum_select.velo / native | 5030 -> 3410 (-32.2%) | 5030 -> 3410 (-32.2%) | 0 -> 0 (0.0%) | 1310 -> 1140 (-13.0%) |
| examples/sum_spawn_arg.velo / vm | 8280 -> 20380 (+146.1%) | 8280 -> 20380 (+146.1%) | 0 -> 0 (0.0%) | 4620 -> 7550 (+63.4%) |
| examples/sum_spawn_arg.velo / native | 7540 -> 6330 (-16.0%) | 7540 -> 6330 (-16.0%) | 0 -> 0 (0.0%) | 6190 -> 2040 (-67.0%) |
| examples/sys.velo / vm | 15490 -> 20450 (+32.0%) | 15490 -> 20450 (+32.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/sys.velo / native | 1480 -> 1030 (-30.4%) | 1480 -> 1030 (-30.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/task_result.velo / vm | 8580 -> 16290 (+89.9%) | 8580 -> 16290 (+89.9%) | 0 -> 0 (0.0%) | 1300 -> 2850 (+119.2%) |
| examples/task_result.velo / native | 4020 -> 3450 (-14.2%) | 4020 -> 3450 (-14.2%) | 0 -> 0 (0.0%) | 1050 -> 890 (-15.2%) |
| examples/tensor_kernels.velo / vm | 88861 -> 75950 (-14.5%) | 88861 -> 75950 (-14.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/tensor_kernels.velo / native | 49960 -> 44700 (-10.5%) | 49960 -> 44700 (-10.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/tensor_views.velo / vm | 26470 -> 26500 (+0.1%) | 26470 -> 26500 (+0.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/tensor_views.velo / native | 11650 -> 9630 (-17.3%) | 11650 -> 9630 (-17.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/text_scan.velo / vm | 13160 -> 15360 (+16.7%) | 13160 -> 15360 (+16.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/text_scan.velo / native | 2130 -> 1910 (-10.3%) | 2130 -> 1910 (-10.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/traffic_light.velo / vm | 4830 -> 5940 (+23.0%) | 4830 -> 5940 (+23.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/traffic_light.velo / native | 430 -> 350 (-18.6%) | 430 -> 350 (-18.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/tuples.velo / vm | 9130 -> 16750 (+83.5%) | 9130 -> 16750 (+83.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/tuples.velo / native | 1380 -> 1740 (+26.1%) | 1380 -> 1740 (+26.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/types.velo / vm | 8310 -> 15000 (+80.5%) | 8310 -> 15000 (+80.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/types.velo / native | 1441 -> 1060 (-26.4%) | 1441 -> 1060 (-26.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/valuetask_in_async.velo / vm | 8400 -> 16120 (+91.9%) | 8400 -> 16120 (+91.9%) | 0 -> 0 (0.0%) | 1250 -> 1100 (-12.0%) |
| examples/valuetask_in_async.velo / native | 3950 -> 2540 (-35.7%) | 3950 -> 2540 (-35.7%) | 0 -> 0 (0.0%) | 1870 -> 1030 (-44.9%) |
| examples/varargs.velo / vm | 16130 -> 20950 (+29.9%) | 16130 -> 20950 (+29.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/varargs.velo / native | 7180 -> 6720 (-6.4%) | 7180 -> 6720 (-6.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/write_file.velo / vm | 54481 -> 50280 (-7.7%) | 54481 -> 50280 (-7.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/write_file.velo / native | 62290 -> 52230 (-16.2%) | 62290 -> 52230 (-16.2%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/dict_cell_loop.velo / vm | 388381281 -> 400681767 (+3.2%) | 388381281 -> 400681767 (+3.2%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/dict_cell_loop.velo / native | 191017526 -> 194829845 (+2.0%) | 191017526 -> 194829845 (+2.0%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/fan_out.velo / vm | new | new | new | new |
| tests/rss/fan_out.velo / native | new | new | new | new |
| tests/rss/frame_depth.velo / vm | new | new | new | new |
| tests/rss/frame_depth.velo / native | new | new | new | new |
| tests/rss/gen_body_loop.velo / vm | 158227603 -> 105570443 (-33.3%) | 158227603 -> 105570443 (-33.3%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/gen_body_loop.velo / native | 94388585 -> 93654734 (-0.8%) | 94388585 -> 93654734 (-0.8%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/gen_instance_break.velo / vm | 77866523 -> 43916579 (-43.6%) | 77866523 -> 43916579 (-43.6%) | 1 -> 0 (-100.0%) | - -> - |
| tests/rss/gen_instance_break.velo / native | 35719331 -> 35426088 (-0.8%) | 35719331 -> 35426088 (-0.8%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/gen_instance_only.velo / vm | 60759039 -> 35243218 (-42.0%) | 60759039 -> 35243218 (-42.0%) | 1 -> 0 (-100.0%) | - -> - |
| tests/rss/gen_instance_only.velo / native | 27488466 -> 25889924 (-5.8%) | 27488466 -> 25889924 (-5.8%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/gen_instance_return.velo / vm | 54395919 -> 31336878 (-42.4%) | 54395919 -> 31336878 (-42.4%) | 1 -> 0 (-100.0%) | - -> - |
| tests/rss/gen_instance_return.velo / native | 19555171 -> 19923470 (+1.9%) | 19555171 -> 19923470 (+1.9%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/gen_instances.velo / vm | 61017510 -> 36433411 (-40.3%) | 61017510 -> 36433411 (-40.3%) | 1 -> 0 (-100.0%) | - -> - |
| tests/rss/gen_instances.velo / native | 25093888 -> 24604022 (-2.0%) | 25093888 -> 24604022 (-2.0%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/keyed_loop.velo / vm | 687409743 -> 938995287 (+36.6%) | 687409743 -> 938995287 (+36.6%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/keyed_loop.velo / native | 565911514 -> 602449939 (+6.5%) | 565911514 -> 602449939 (+6.5%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/list_cell_append_1m.velo / vm | new | new | new | new |
| tests/rss/list_cell_append_1m.velo / native | new | new | new | new |
| tests/rss/list_cell_replace_loop.velo / vm | new | new | new | new |
| tests/rss/list_cell_replace_loop.velo / native | new | new | new | new |
| tests/rss/list_slots_1m.velo / vm | new | new | new | new |
| tests/rss/list_slots_1m.velo / native | new | new | new | new |
| tests/rss/nested_index_callee.velo / vm | new | new | new | new |
| tests/rss/nested_index_callee.velo / native | new | new | new | new |
| tests/rss/nested_str_calls.velo / vm | new | new | new | new |
| tests/rss/nested_str_calls.velo / native | new | new | new | new |
| tests/rss/recv_loop.velo / vm | 51499251 -> 35177968 (-31.7%) | 51499251 -> 35177968 (-31.7%) | 1 -> 0 (-100.0%) | 11388805 -> 8615081 (-24.4%) |
| tests/rss/recv_loop.velo / native | 29001771 -> 28719762 (-1.0%) | 29001771 -> 28719762 (-1.0%) | 0 -> 0 (0.0%) | 3409080 -> 3619489 (+6.2%) |
| tests/rss/select_loop.velo / vm | 1024 -> 1024 (+0.0%) | 25010 -> 149990 (+499.7%) | 0 -> 0 (0.0%) | 128 -> 128 (+0.0%) |
| tests/rss/select_loop.velo / native | 256 -> 256 (+0.0%) | 13690 -> 25120 (+83.5%) | 0 -> 0 (0.0%) | 128 -> 128 (+0.0%) |
| tests/rss/spawn_await_loop.velo / vm | 1024 -> 1024 (+0.0%) | 31440 -> 108360 (+244.7%) | 0 -> 0 (0.0%) | 128 -> 128 (+0.0%) |
| tests/rss/spawn_await_loop.velo / native | 256 -> 256 (+0.0%) | 22510 -> 14260 (-36.7%) | 0 -> 0 (0.0%) | 128 -> 128 (+0.0%) |
| tests/rss/spawn_await_str_loop.velo / vm | 1024 -> 1024 (+0.0%) | 27550 -> 147290 (+434.6%) | 0 -> 0 (0.0%) | 128 -> 128 (+0.0%) |
| tests/rss/spawn_await_str_loop.velo / native | 512 -> 512 (+0.0%) | 123221 -> 34750 (-71.8%) | 0 -> 0 (0.0%) | 128 -> 128 (+0.0%) |
| tests/rss/str_loop.velo / vm | 430117011 -> 235066655 (-45.3%) | 430117011 -> 235066655 (-45.3%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/str_loop.velo / native | 248365695 -> 252771769 (+1.8%) | 248365695 -> 252771769 (+1.8%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/struct_cells_1m.velo / vm | new | new | new | new |
| tests/rss/struct_cells_1m.velo / native | new | new | new | new |
| tests/rss/struct_chan_inflight_1m.velo / vm | new | new | new | new |
| tests/rss/struct_chan_inflight_1m.velo / native | new | new | new | new |
| tests/rss/struct_slots_1m.velo / vm | new | new | new | new |
| tests/rss/struct_slots_1m.velo / native | new | new | new | new |
| tests/rss/tuple_pairs.velo / vm | new | new | new | new |
| tests/rss/tuple_pairs.velo / native | new | new | new | new |

## declines

Status: ok, 6s.

Full output: [`declines-20261030T181506Z.md`](declines-20261030T181506Z.md)

### domain.velo C-backend decline census (gitea #326)

Programs considered: **262**
  - native (fully lowers): **227**
  - declined (at least one gate refused): **0**
  - other outcome (skipped/error/killed): **35**

#### By category

| category | native | declined | other | total |
|---|---|---|---|---|
| apps_velo | 3 | 0 | 0 | 3 |
| examples | 208 | 0 | 0 | 208 |
| lang_cases | 0 | 0 | 1 | 1 |
| modules | 16 | 0 | 0 | 16 |
| stdlib | 0 | 0 | 34 | 34 |

#### Outcomes

| outcome | count |
|---|---|
| native | 227 |
| skip_no_entrypoint | 34 |
| skip_not_swept_this_run | 1 |

#### Decline rules, by DECLINE-RECORD count (a program's cascade counts once per gate, not once per program)

| rule | count | message | example programs |
|---|---|---|---|



## compiler

Status: ok, 87s.

Full output: [`compiler-20261030T182248Z.md`](compiler-20261030T182248Z.md)

| Field | Value |
|---|---|
| Timed emit repeats | 3 (median) |
| C compile | cc, tools/codegen_parity.cflags + -O2, compile+link |

check_ms is the front end plus the recording check (`--why-not-rewind`, no backend); emit_ms adds the C backend; cc_ms is one caged compile+link of the emitted C plus the codegen driver (it includes the cage's ~100 ms scope startup). A report, not a gate. Raw numbers: `compiler-20261030T182248Z.tsv`.

Totals over 208 compiled program(s): check 1475 ms, emit 1876 ms, C 223589 lines / 9666241 bytes, cc 58480 ms, binaries 40953928 bytes. 0 declined, 0 other non-ok.

| Program | Status | Check ms | Emit ms | C lines | C bytes | cc ms | Binary bytes |
|---|---|---|---|---|---|---|---|
| examples/ack.velo | ok | 5 | 5 | 62 | 1900 | 101 | 169144 |
| examples/align.velo | ok | 5 | 6 | 509 | 18831 | 171 | 178576 |
| examples/args_echo.velo | ok | 5 | 6 | 124 | 4861 | 257 | 191048 |
| examples/arithmetic.velo | ok | 5 | 5 | 120 | 4079 | 96 | 177936 |
| examples/array.velo | ok | 5 | 6 | 563 | 22814 | 323 | 204344 |
| examples/array_cross_container.velo | ok | 6 | 7 | 1960 | 75970 | 478 | 213048 |
| examples/array_cross_region.velo | ok | 6 | 6 | 1174 | 44467 | 339 | 200184 |
| examples/array_iteration.velo | ok | 5 | 6 | 331 | 12795 | 297 | 195776 |
| examples/async_await_loop.velo | ok | 5 | 5 | 383 | 13667 | 146 | 178168 |
| examples/async_await_reread.velo | ok | 6 | 6 | 371 | 13151 | 141 | 178168 |
| examples/async_await_scalar.velo | ok | 5 | 6 | 560 | 20320 | 166 | 178208 |
| examples/async_await_string.velo | ok | 5 | 5 | 415 | 15259 | 159 | 178264 |
| examples/async_bare_container.velo | ok | 5 | 6 | 444 | 16775 | 230 | 182856 |
| examples/async_bare_list.velo | ok | 5 | 5 | 440 | 16439 | 179 | 178392 |
| examples/async_bare_struct_containers.velo | ok | 5 | 6 | 775 | 29832 | 276 | 191312 |
| examples/async_file.velo | ok | 5 | 5 | 423 | 16609 | 301 | 214272 |
| examples/async_grandchild_byref_arg.velo | ok | 5 | 6 | 663 | 24973 | 210 | 182512 |
| examples/async_grandchildren.velo | ok | 5 | 5 | 809 | 30688 | 199 | 182376 |
| examples/async_guard.velo | ok | 5 | 6 | 342 | 11324 | 126 | 173688 |
| examples/async_match_collection.velo | ok | 6 | 5 | 253 | 8475 | 159 | 177992 |
| examples/async_math.velo | ok | 5 | 6 | 164 | 5172 | 99 | 169304 |
| examples/async_method.velo | ok | 5 | 5 | 529 | 19671 | 295 | 195688 |
| examples/async_nested_domains.velo | ok | 5 | 6 | 578 | 21350 | 157 | 178128 |
| examples/async_range.velo | ok | 5 | 5 | 175 | 5621 | 101 | 165208 |
| examples/async_struct.velo | ok | 6 | 6 | 239 | 7925 | 107 | 173520 |
| examples/async_struct_boundary.velo | ok | 5 | 5 | 454 | 16903 | 154 | 178296 |
| examples/async_struct_container.velo | ok | 5 | 6 | 481 | 18649 | 262 | 186976 |
| examples/async_struct_dict.velo | ok | 5 | 6 | 527 | 20309 | 242 | 187048 |
| examples/async_struct_graph.velo | ok | 5 | 6 | 595 | 21505 | 201 | 182632 |
| examples/async_struct_list.velo | ok | 5 | 6 | 461 | 18245 | 238 | 186776 |
| examples/async_struct_str.velo | ok | 5 | 6 | 459 | 17202 | 173 | 178360 |
| examples/async_struct_tree.velo | ok | 5 | 6 | 551 | 20547 | 212 | 186768 |
| examples/async_tally.velo | ok | 6 | 6 | 180 | 5956 | 154 | 177976 |
| examples/autograd_basic.velo | ok | 50 | 49 | 423 | 16446 | 308 | 196024 |
| examples/axis_reductions.velo | ok | 5 | 6 | 730 | 30707 | 444 | 212880 |
| examples/binary_trees.velo | ok | 5 | 6 | 212 | 7871 | 105 | 173704 |
| examples/bits.velo | ok | 6 | 6 | 302 | 14077 | 299 | 200064 |
| examples/booleans.velo | ok | 5 | 5 | 108 | 3691 | 98 | 165208 |
| examples/bubblesort.velo | ok | 6 | 6 | 236 | 9714 | 132 | 173608 |
| examples/bytes_basics.velo | ok | 5 | 6 | 396 | 14768 | 297 | 199688 |
| examples/chan_bounded.velo | ok | 5 | 6 | 553 | 19904 | 155 | 178216 |
| examples/chan_close.velo | ok | 5 | 6 | 183 | 6004 | 101 | 173440 |
| examples/chan_domain_match.velo | ok | 5 | 6 | 796 | 28840 | 181 | 182704 |
| examples/chan_forwarder.velo | ok | 5 | 6 | 743 | 27416 | 188 | 182696 |
| examples/chan_owner_backpressure.velo | ok | 5 | 6 | 472 | 16977 | 153 | 178136 |
| examples/chan_owner_feeds.velo | ok | 6 | 6 | 458 | 16416 | 144 | 178136 |
| examples/chan_owner_recv.velo | ok | 5 | 6 | 389 | 13626 | 139 | 173712 |
| examples/chan_producer_branches.velo | ok | 5 | 6 | 593 | 21648 | 157 | 178216 |
| examples/chan_recv_byref.velo | ok | 5 | 5 | 574 | 21105 | 173 | 178576 |
| examples/chan_sync_helper.velo | ok | 5 | 5 | 443 | 15864 | 145 | 178176 |
| examples/chan_two_consumers.velo | ok | 6 | 6 | 658 | 24064 | 167 | 178256 |
| examples/channels.velo | ok | 5 | 5 | 586 | 21574 | 163 | 178256 |
| examples/char_result.velo | ok | 6 | 5 | 60 | 1769 | 102 | 165008 |
| examples/classifier_serve.velo | ok | 50 | 119 | 24725 | 1153171 | 3175 | 642224 |
| examples/classifier_train.velo | ok | 66 | 88 | 10265 | 525724 | 1495 | 363832 |
| examples/closures.velo | ok | 5 | 6 | 351 | 15493 | 295 | 195888 |
| examples/command_args.velo | ok | 5 | 6 | 118 | 4787 | 132 | 169464 |
| examples/command_dispatch.velo | ok | 5 | 5 | 197 | 6392 | 120 | 173632 |
| examples/compile_reflection.velo | ok | 5 | 6 | 325 | 11355 | 259 | 191232 |
| examples/comprehension_iterables.velo | ok | 5 | 5 | 113 | 4642 | 172 | 177944 |
| examples/comprehensions.velo | ok | 5 | 5 | 201 | 7979 | 162 | 177936 |
| examples/concurrency.velo | ok | 5 | 5 | 301 | 10901 | 128 | 173664 |
| examples/const_generics.velo | ok | 5 | 6 | 167 | 6305 | 255 | 191248 |
| examples/const_tables.velo | ok | 5 | 6 | 225 | 9494 | 223 | 182224 |
| examples/control_flow.velo | ok | 5 | 5 | 80 | 2142 | 91 | 165096 |
| examples/coop_for.velo | ok | 6 | 6 | 86 | 2591 | 93 | 165008 |
| examples/coop_for_list.velo | ok | 5 | 6 | 126 | 4285 | 108 | 169368 |
| examples/coop_index_scan.velo | ok | 6 | 5 | 171 | 5638 | 118 | 173608 |
| examples/coop_loop.velo | ok | 5 | 6 | 86 | 2581 | 86 | 165008 |
| examples/coop_scan.velo | ok | 5 | 5 | 117 | 3659 | 112 | 169384 |
| examples/coop_search.velo | ok | 5 | 6 | 160 | 5232 | 100 | 165160 |
| examples/coop_set.velo | ok | 5 | 6 | 113 | 3591 | 124 | 169464 |
| examples/copy_on_write.velo | ok | 5 | 6 | 410 | 14982 | 160 | 178328 |
| examples/cuda_hello.velo | ok | 8 | 13 | 4618 | 202627 | 659 | 248800 |
| examples/dataflow.velo | ok | 5 | 5 | 421 | 15299 | 153 | 178136 |
| examples/datasets_demo.velo | ok | 8 | 11 | 2945 | 130289 | 715 | 262072 |
| examples/datetime.velo | ok | 7 | 9 | 1922 | 83291 | 312 | 226808 |
| examples/default_args.velo | ok | 5 | 6 | 164 | 7241 | 281 | 195208 |
| examples/deferred_gate.velo | ok | 6 | 6 | 686 | 25747 | 327 | 200264 |
| examples/derive.velo | ok | 6 | 6 | 491 | 20124 | 320 | 200280 |
| examples/derive_iter.velo | ok | 7 | 8 | 1944 | 89630 | 520 | 220512 |
| examples/derive_name.velo | ok | 5 | 5 | 140 | 5598 | 271 | 195008 |
| examples/dict_compare.velo | ok | 6 | 6 | 221 | 8511 | 207 | 182400 |
| examples/dict_int_match.velo | ok | 5 | 6 | 97 | 3254 | 128 | 169512 |
| examples/dict_int_mutate.velo | ok | 6 | 5 | 170 | 6544 | 152 | 173752 |
| examples/dicts.velo | ok | 5 | 5 | 140 | 5057 | 164 | 177976 |
| examples/domain_deadline.velo | ok | 6 | 6 | 609 | 22904 | 323 | 200072 |
| examples/domain_escape_error.velo | ok | 6 | 5 | 1028 | 40843 | 381 | 212512 |
| examples/domain_in_loop.velo | ok | 6 | 5 | 369 | 13314 | 143 | 178176 |
| examples/domain_sleep.velo | ok | 5 | 6 | 381 | 13541 | 141 | 178176 |
| examples/dotted.velo | ok | 6 | 6 | 123 | 4214 | 101 | 169464 |
| examples/double_buffer.velo | ok | 6 | 6 | 730 | 27132 | 340 | 204192 |
| examples/echo_server.velo | ok | 5 | 6 | 1238 | 47674 | 405 | 232760 |
| examples/elementwise_kernels.velo | ok | 18 | 20 | 557 | 24489 | 355 | 204512 |
| examples/entry_fallible_str_faults.velo | ok | 5 | 5 | 258 | 9391 | 270 | 194888 |
| examples/entry_none_result.velo | ok | 5 | 6 | 97 | 3679 | 245 | 190816 |
| examples/enum_main.velo | ok | 5 | 6 | 64 | 1874 | 91 | 165048 |
| examples/enums.velo | ok | 5 | 5 | 75 | 2396 | 85 | 165048 |
| examples/errors.velo | ok | 6 | 6 | 355 | 13107 | 260 | 195176 |
| examples/escape_join.velo | ok | 5 | 6 | 1144 | 44240 | 379 | 208400 |
| examples/expr_tree.velo | ok | 5 | 6 | 348 | 13989 | 136 | 169424 |
| examples/extern_bool.velo | ok | 5 | 5 | 145 | 5709 | 252 | 191168 |
| examples/extern_out.velo | ok | 6 | 6 | 328 | 10519 | 105 | 173632 |
| examples/extern_view.velo | ok | 6 | 6 | 379 | 20688 | 259 | 191352 |
| examples/fallible_generator.velo | ok | 5 | 6 | 706 | 26724 | 167 | 178112 |
| examples/fallible_tuple.velo | ok | 5 | 6 | 1107 | 44161 | 241 | 186776 |
| examples/fanout.velo | ok | 5 | 6 | 379 | 13549 | 147 | 178176 |
| examples/fanout_list.velo | ok | 5 | 6 | 426 | 15373 | 163 | 178336 |
| examples/field_defaults.velo | ok | 5 | 5 | 185 | 6388 | 119 | 173664 |
| examples/flags_enum.velo | ok | 6 | 6 | 87 | 2751 | 94 | 165048 |
| examples/function_value_tables.velo | ok | 6 | 7 | 815 | 37670 | 386 | 204832 |
| examples/functions.velo | ok | 6 | 6 | 79 | 2219 | 109 | 169216 |
| examples/gather_sum.velo | ok | 6 | 6 | 370 | 13390 | 140 | 178176 |
| examples/generator_tasks.velo | ok | 5 | 6 | 348 | 12599 | 144 | 173784 |
| examples/generic_struct_cross.velo | ok | 5 | 6 | 435 | 16046 | 160 | 178296 |
| examples/generic_struct_graph_cross.velo | ok | 5 | 6 | 518 | 20985 | 206 | 182696 |
| examples/generics.velo | ok | 5 | 6 | 218 | 7359 | 128 | 173720 |
| examples/grad_descent.velo | ok | 55 | 55 | 775 | 33869 | 460 | 213416 |
| examples/http_counter.velo | ok | 24 | 71 | 18915 | 872277 | 2402 | 521248 |
| examples/http_hello.velo | ok | 23 | 59 | 14495 | 666921 | 1873 | 445080 |
| examples/http_parse.velo | ok | 22 | 25 | 2810 | 136577 | 636 | 245512 |
| examples/http_response.velo | ok | 23 | 25 | 3829 | 170546 | 650 | 274136 |
| examples/http_routes.velo | ok | 23 | 68 | 18424 | 851195 | 2350 | 508856 |
| examples/inline_await.velo | ok | 5 | 6 | 378 | 13738 | 145 | 178176 |
| examples/lambda_in_async.velo | ok | 5 | 5 | 623 | 24699 | 189 | 182800 |
| examples/linked_list.velo | ok | 5 | 6 | 223 | 7862 | 103 | 173616 |
| examples/list_of_sums.velo | ok | 6 | 6 | 751 | 28948 | 232 | 186712 |
| examples/list_str_compare.velo | ok | 5 | 5 | 82 | 3547 | 146 | 177704 |
| examples/lists.velo | ok | 6 | 6 | 143 | 4959 | 113 | 173640 |
| examples/macro_item.velo | ok | 13 | 13 | 307 | 10753 | 263 | 191208 |
| examples/macro_procedural.velo | ok | 13 | 13 | 114 | 4593 | 262 | 190944 |
| examples/macro_template.velo | ok | 5 | 6 | 141 | 5935 | 267 | 195144 |
| examples/mandelbrot.velo | ok | 5 | 6 | 207 | 8217 | 102 | 169304 |
| examples/match_captures.velo | ok | 5 | 6 | 283 | 9619 | 111 | 169472 |
| examples/match_park.velo | ok | 5 | 6 | 176 | 5560 | 101 | 169256 |
| examples/match_strings.velo | ok | 5 | 5 | 109 | 3875 | 117 | 173520 |
| examples/math.velo | ok | 5 | 6 | 133 | 4545 | 101 | 173560 |
| examples/matmul.velo | ok | 6 | 7 | 1008 | 42605 | 430 | 213336 |
| examples/mixed_native.velo | ok | 5 | 6 | 240 | 7607 | 114 | 173568 |
| examples/model_roundtrip.velo | ok | 11 | 14 | 2748 | 129290 | 771 | 270376 |
| examples/multi_generic_struct_cross.velo | ok | 5 | 6 | 484 | 17896 | 169 | 178304 |
| examples/mutable_lists.velo | ok | 5 | 5 | 219 | 8103 | 116 | 173608 |
| examples/named_loop_async.velo | ok | 5 | 6 | 877 | 34091 | 355 | 204440 |
| examples/named_loop_sync.velo | ok | 6 | 6 | 827 | 47152 | 332 | 214784 |
| examples/nested_generics.velo | ok | 5 | 6 | 279 | 10438 | 183 | 178024 |
| examples/nqueens.velo | ok | 6 | 7 | 284 | 10499 | 112 | 173688 |
| examples/one_liners.velo | ok | 5 | 5 | 107 | 3305 | 99 | 169408 |
| examples/operators.velo | ok | 5 | 6 | 142 | 4766 | 94 | 165208 |
| examples/parallel_for_capture.velo | ok | 5 | 6 | 427 | 15899 | 160 | 178320 |
| examples/parallel_for_min.velo | ok | 5 | 5 | 372 | 13414 | 157 | 178272 |
| examples/parallel_for_nd.velo | ok | 6 | 6 | 472 | 17491 | 174 | 178464 |
| examples/paths.velo | ok | 7 | 9 | 1908 | 77644 | 465 | 225496 |
| examples/pattern_matching.velo | ok | 6 | 6 | 340 | 10694 | 137 | 173872 |
| examples/poll_loop.velo | ok | 6 | 6 | 142 | 4392 | 99 | 165160 |
| examples/print.velo | ok | 5 | 6 | 392 | 16810 | 365 | 204560 |
| examples/priority.velo | ok | 6 | 7 | 2182 | 81534 | 490 | 225784 |
| examples/protocol_await_result.velo | ok | 5 | 6 | 687 | 26444 | 201 | 182632 |
| examples/protocol_in_async.velo | ok | 5 | 6 | 581 | 21398 | 163 | 178400 |
| examples/protocol_list.velo | ok | 5 | 5 | 320 | 11444 | 126 | 173760 |
| examples/protocol_select.velo | ok | 5 | 6 | 729 | 27891 | 205 | 182632 |
| examples/protocol_spawn_arg.velo | ok | 5 | 6 | 680 | 25833 | 190 | 182632 |
| examples/query_as_demo.velo | ok | 22 | 25 | 1040 | 43432 | 371 | 208960 |
| examples/random.velo | ok | 6 | 6 | 374 | 13504 | 120 | 173888 |
| examples/range.velo | ok | 5 | 6 | 172 | 6484 | 99 | 169360 |
| examples/raw_socket.velo | ok | 5 | 7 | 1533 | 60597 | 423 | 236952 |
| examples/read_input.velo | ok | 5 | 6 | 198 | 7890 | 274 | 210144 |
| examples/refine_narrow.velo | ok | 6 | 5 | 228 | 8526 | 134 | 169504 |
| examples/refine_of.velo | ok | 5 | 6 | 486 | 19026 | 154 | 178040 |
| examples/reflection.velo | ok | 5 | 6 | 85 | 2689 | 99 | 165328 |
| examples/regex.velo | ok | 6 | 6 | 341 | 12667 | 155 | 220520 |
| examples/secrets.velo | ok | 6 | 6 | 448 | 15854 | 120 | 174144 |
| examples/select.velo | ok | 5 | 6 | 454 | 16420 | 148 | 178128 |
| examples/select_multi_byref.velo | ok | 5 | 6 | 552 | 21038 | 327 | 199784 |
| examples/select_multi_byref_loop.velo | ok | 5 | 5 | 561 | 21542 | 320 | 199952 |
| examples/select_typed_cases.velo | ok | 6 | 6 | 601 | 22282 | 186 | 182488 |
| examples/sets.velo | ok | 5 | 5 | 69 | 2286 | 126 | 173600 |
| examples/shapes.velo | ok | 5 | 6 | 288 | 10166 | 114 | 173728 |
| examples/sizeof.velo | ok | 5 | 6 | 145 | 4403 | 102 | 165192 |
| examples/socket_accept_if.velo | ok | 5 | 6 | 1246 | 48342 | 401 | 232760 |
| examples/socket_owner_child.velo | ok | 5 | 6 | 1196 | 44626 | 255 | 207168 |
| examples/socket_write_after_close.velo | ok | 5 | 6 | 1198 | 46165 | 246 | 207192 |
| examples/sort.velo | ok | 6 | 6 | 682 | 25391 | 232 | 181920 |
| examples/sql_parse_demo.velo | ok | 9 | 12 | 3516 | 180293 | 668 | 256136 |
| examples/sqlite3.velo | ok | 6 | 7 | 904 | 33198 | 164 | 178896 |
| examples/str_comprehensions.velo | ok | 5 | 6 | 178 | 7441 | 166 | 178232 |
| examples/str_enum.velo | ok | 5 | 6 | 183 | 7198 | 270 | 195240 |
| examples/string_methods.velo | ok | 5 | 5 | 197 | 7122 | 162 | 177792 |
| examples/strings.velo | ok | 5 | 6 | 153 | 5309 | 139 | 173856 |
| examples/struct_invariant.velo | ok | 6 | 7 | 907 | 39990 | 216 | 182488 |
| examples/structs.velo | ok | 5 | 5 | 328 | 11423 | 260 | 191032 |
| examples/sum_await_result.velo | ok | 5 | 6 | 683 | 25890 | 201 | 182536 |
| examples/sum_in_async.velo | ok | 5 | 6 | 563 | 19972 | 156 | 178248 |
| examples/sum_select.velo | ok | 5 | 6 | 706 | 26836 | 197 | 182536 |
| examples/sum_spawn_arg.velo | ok | 5 | 6 | 751 | 28459 | 206 | 182624 |
| examples/sys.velo | ok | 5 | 6 | 123 | 4347 | 121 | 173664 |
| examples/task_result.velo | ok | 5 | 6 | 449 | 16521 | 166 | 178336 |
| examples/tcp_echo.velo | ok | 5 | 6 | 1216 | 47172 | 407 | 232760 |
| examples/tensor_kernels.velo | ok | 5 | 7 | 844 | 40570 | 522 | 222064 |
| examples/tensor_views.velo | ok | 6 | 6 | 478 | 22785 | 370 | 204320 |
| examples/text_scan.velo | ok | 5 | 6 | 195 | 7274 | 124 | 173624 |
| examples/tls_echo.velo | ok | 7 | 10 | 3594 | 142881 | 713 | 303840 |
| examples/traffic_light.velo | ok | 5 | 5 | 205 | 6527 | 102 | 169352 |
| examples/tuples.velo | ok | 5 | 6 | 240 | 8229 | 115 | 173608 |
| examples/types.velo | ok | 5 | 5 | 134 | 4572 | 116 | 178240 |
| examples/valuetask_in_async.velo | ok | 6 | 5 | 584 | 23183 | 148 | 178496 |
| examples/varargs.velo | ok | 6 | 5 | 258 | 10330 | 317 | 199520 |
| examples/write_file.velo | ok | 5 | 6 | 495 | 19919 | 325 | 214400 |
| examples/ws_echo.velo | ok | 30 | 84 | 23217 | 1052757 | 2901 | 591568 |

#### Front-end time per pass

Self time of each front-end phase (`VELO_CHECK_STATS=1`, the fastest of 3 `--why-not-rewind` runs per program), in us, over the programs that checked; a nested phase (a macro's sub-check, an f-string's sub-lex) is counted in its own row, never twice. Raw numbers: `frontend-20261030T182248Z.tsv`.

| Pass | Programs | Sum us | p50 us | p99 us |
|---|---|---|---|---|
| lex | 208 | 109456.9 | 69.1 | 7915.5 |
| parse | 208 | 20730.2 | 12.6 | 1528.0 |
| load | 208 | 7526.8 | 28.6 | 184.3 |
| meta_actions | 208 | 21.3 | 0.1 | 0.2 |
| decls | 208 | 2691.4 | 3.3 | 168.0 |
| synth | 208 | 13933.6 | 4.6 | 2628.3 |
| sigs | 208 | 3975.8 | 4.0 | 217.5 |
| infer | 208 | 94451.2 | 3.5 | 13583.6 |
| bodies | 208 | 83603.7 | 34.3 | 8884.5 |
| mono | 208 | 1052.8 | 0.6 | 126.9 |
| defer_waits | 208 | 2396.0 | 1.4 | 190.6 |
| gen_waits | 208 | 52.9 | 0.1 | 2.1 |
| dunder_waits | 208 | 87.5 | 0.1 | 4.0 |
| dunder_readonly | 208 | 141.9 | 0.1 | 10.5 |
| tls_ctx | 208 | 4468.0 | 2.5 | 399.2 |
| place | 208 | 13438.5 | 9.3 | 1121.4 |
| meta_check | 208 | 206.2 | 0.3 | 11.0 |
| check | 208 | 16149.9 | 3.4 | 3811.1 |
| compile | 7 | 8440.0 | 684.0 | 2609.2 |
| total | 208 | 382831.0 | 184.9 | 40248.8 |

#### Front-end budget vs 0.1.1

check_ms total: -1.6% vs the baseline (1457.0 -> 1434.0 over 204 programs), within the 25% budget.

#### Delta vs 0.1.1

Baseline: `compiler-20261013T213310Z.tsv`. Cells are baseline -> current. A report, not a gate.

| Key | check_ms | emit_ms | c_bytes | cc_ms | bin_bytes |
|---|---|---|---|---|---|
| examples/ack.velo | 7 -> 5 (-28.6%) | 7 -> 5 (-28.6%) | 1878 -> 1900 (+1.2%) | 110 -> 101 (-8.2%) | 144584 -> 169144 (+17.0%) |
| examples/align.velo | 7 -> 5 (-28.6%) | 7 -> 6 (-14.3%) | 17832 -> 18831 (+5.6%) | 211 -> 171 (-19.0%) | 153872 -> 178576 (+16.1%) |
| examples/args_echo.velo | 7 -> 5 (-28.6%) | 7 -> 6 (-14.3%) | 3100 -> 4861 (+56.8%) | 109 -> 257 (+135.8%) | 145328 -> 191048 (+31.5%) |
| examples/arithmetic.velo | 6 -> 5 (-16.7%) | 7 -> 5 (-28.6%) | 4219 -> 4079 (-3.3%) | 112 -> 96 (-14.3%) | 144744 -> 177936 (+22.9%) |
| examples/array.velo | 6 -> 5 (-16.7%) | 7 -> 6 (-14.3%) | 21596 -> 22814 (+5.6%) | 209 -> 323 (+54.5%) | 163072 -> 204344 (+25.3%) |
| examples/array_cross_container.velo | 6 -> 6 (+0.0%) | 7 -> 7 (+0.0%) | 67870 -> 75970 (+11.9%) | 409 -> 478 (+16.9%) | 175688 -> 213048 (+21.3%) |
| examples/array_cross_region.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 40953 -> 44467 (+8.6%) | 310 -> 339 (+9.4%) | 167120 -> 200184 (+19.8%) |
| examples/array_iteration.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 11267 -> 12795 (+13.6%) | 210 -> 297 (+41.4%) | 158704 -> 195776 (+23.4%) |
| examples/async_await_loop.velo | 6 -> 5 (-16.7%) | 8 -> 5 (-37.5%) | 13078 -> 13667 (+4.5%) | 109 -> 146 (+33.9%) | 145272 -> 178168 (+22.6%) |
| examples/async_await_reread.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 12575 -> 13151 (+4.6%) | 109 -> 141 (+29.4%) | 145272 -> 178168 (+22.6%) |
| examples/async_await_scalar.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 18531 -> 20320 (+9.7%) | 109 -> 166 (+52.3%) | 149424 -> 178208 (+19.3%) |
| examples/async_await_string.velo | 5 -> 5 (+0.0%) | 6 -> 5 (-16.7%) | 14203 -> 15259 (+7.4%) | 211 -> 159 (-24.6%) | 149488 -> 178264 (+19.2%) |
| examples/async_bare_container.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 15639 -> 16775 (+7.3%) | 209 -> 230 (+10.0%) | 157984 -> 182856 (+15.7%) |
| examples/async_bare_list.velo | 6 -> 5 (-16.7%) | 6 -> 5 (-16.7%) | 15279 -> 16439 (+7.6%) | 211 -> 179 (-15.2%) | 153712 -> 178392 (+16.1%) |
| examples/async_bare_struct_containers.velo | 6 -> 5 (-16.7%) | 7 -> 6 (-14.3%) | 28009 -> 29832 (+6.5%) | 310 -> 276 (-11.0%) | 166376 -> 191312 (+15.0%) |
| examples/async_file.velo | 5 -> 5 (+0.0%) | 6 -> 5 (-16.7%) | 13821 -> 16609 (+20.2%) | 210 -> 301 (+43.3%) | 163952 -> 214272 (+30.7%) |
| examples/async_grandchild_byref_arg.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 22924 -> 24973 (+8.9%) | 212 -> 210 (-0.9%) | 153744 -> 182512 (+18.7%) |
| examples/async_grandchildren.velo | 5 -> 5 (+0.0%) | 6 -> 5 (-16.7%) | 27895 -> 30688 (+10.0%) | 208 -> 199 (-4.3%) | 153600 -> 182376 (+18.7%) |
| examples/async_guard.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 7254 -> 11324 (+56.1%) | 109 -> 126 (+15.6%) | 144896 -> 173688 (+19.9%) |
| examples/async_match_collection.velo | 6 -> 6 (+0.0%) | 6 -> 5 (-16.7%) | 4961 -> 8475 (+70.8%) | 211 -> 159 (-24.6%) | 144864 -> 177992 (+22.9%) |
| examples/async_math.velo | 5 -> 5 (+0.0%) | 7 -> 6 (-14.3%) | 4959 -> 5172 (+4.3%) | 108 -> 99 (-8.3%) | 144696 -> 169304 (+17.0%) |
| examples/async_method.velo | 6 -> 5 (-16.7%) | 6 -> 5 (-16.7%) | 16464 -> 19671 (+19.5%) | 210 -> 295 (+40.5%) | 154112 -> 195688 (+27.0%) |
| examples/async_nested_domains.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 19331 -> 21350 (+10.4%) | 211 -> 157 (-25.6%) | 149336 -> 178128 (+19.3%) |
| examples/async_range.velo | 6 -> 5 (-16.7%) | 6 -> 5 (-16.7%) | 5394 -> 5621 (+4.2%) | 109 -> 101 (-7.3%) | 144744 -> 165208 (+14.1%) |
| examples/async_struct.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 7596 -> 7925 (+4.3%) | 108 -> 107 (-0.9%) | 144920 -> 173520 (+19.7%) |
| examples/async_struct_boundary.velo | 5 -> 5 (+0.0%) | 6 -> 5 (-16.7%) | 15770 -> 16903 (+7.2%) | 210 -> 154 (-26.7%) | 153664 -> 178296 (+16.0%) |
| examples/async_struct_container.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 16457 -> 18649 (+13.3%) | 209 -> 262 (+25.4%) | 158032 -> 186976 (+18.3%) |
| examples/async_struct_dict.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 19432 -> 20309 (+4.5%) | 311 -> 242 (-22.2%) | 162112 -> 187048 (+15.4%) |
| examples/async_struct_graph.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 20944 -> 21505 (+2.7%) | 209 -> 201 (-3.8%) | 157968 -> 182632 (+15.6%) |
| examples/async_struct_list.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 15991 -> 18245 (+14.1%) | 210 -> 238 (+13.3%) | 157768 -> 186776 (+18.4%) |
| examples/async_struct_str.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 16082 -> 17202 (+7.0%) | 213 -> 173 (-18.8%) | 153728 -> 178360 (+16.0%) |
| examples/async_struct_tree.velo | 6 -> 5 (-16.7%) | 5 -> 6 (+20.0%) | 19493 -> 20547 (+5.4%) | 208 -> 212 (+1.9%) | 158008 -> 186768 (+18.2%) |
| examples/async_tally.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 5653 -> 5956 (+5.4%) | 210 -> 154 (-26.7%) | 149104 -> 177976 (+19.4%) |
| examples/autograd_basic.velo | 21 -> 50 (+138.1%) | 21 -> 49 (+133.3%) | 15129 -> 16446 (+8.7%) | 209 -> 308 (+47.4%) | 163064 -> 196024 (+20.2%) |
| examples/axis_reductions.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 31771 -> 30707 (-3.3%) | 310 -> 444 (+43.2%) | 171496 -> 212880 (+24.1%) |
| examples/binary_trees.velo | 6 -> 5 (-16.7%) | 5 -> 6 (+20.0%) | 7880 -> 7871 (-0.1%) | 108 -> 105 (-2.8%) | 145000 -> 173704 (+19.8%) |
| examples/bits.velo | 6 -> 6 (+0.0%) | 8 -> 6 (-25.0%) | 14673 -> 14077 (-4.1%) | 211 -> 299 (+41.7%) | 157840 -> 200064 (+26.8%) |
| examples/booleans.velo | 6 -> 5 (-16.7%) | 5 -> 5 (+0.0%) | 3857 -> 3691 (-4.3%) | 109 -> 98 (-10.1%) | 144744 -> 165208 (+14.1%) |
| examples/bubblesort.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 10334 -> 9714 (-6.0%) | 109 -> 132 (+21.1%) | 144952 -> 173608 (+19.8%) |
| examples/bytes_basics.velo | 6 -> 5 (-16.7%) | 7 -> 6 (-14.3%) | 12429 -> 14768 (+18.8%) | 210 -> 297 (+41.4%) | 149712 -> 199688 (+33.4%) |
| examples/chan_bounded.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 18752 -> 19904 (+6.1%) | 210 -> 155 (-26.2%) | 149432 -> 178216 (+19.3%) |
| examples/chan_close.velo | 5 -> 5 (+0.0%) | 5 -> 6 (+20.0%) | 6125 -> 6004 (-2.0%) | 109 -> 101 (-7.3%) | 144800 -> 173440 (+19.8%) |
| examples/chan_domain_match.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 26997 -> 28840 (+6.8%) | 210 -> 181 (-13.8%) | 157984 -> 182704 (+15.6%) |
| examples/chan_forwarder.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 26589 -> 27416 (+3.1%) | 210 -> 188 (-10.5%) | 158016 -> 182696 (+15.6%) |
| examples/chan_owner_backpressure.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 16473 -> 16977 (+3.1%) | 110 -> 153 (+39.1%) | 149344 -> 178136 (+19.3%) |
| examples/chan_owner_feeds.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 15835 -> 16416 (+3.7%) | 108 -> 144 (+33.3%) | 149344 -> 178136 (+19.3%) |
| examples/chan_owner_recv.velo | 5 -> 5 (+0.0%) | 5 -> 6 (+20.0%) | 12813 -> 13626 (+6.3%) | 108 -> 139 (+28.7%) | 144920 -> 173712 (+19.9%) |
| examples/chan_producer_branches.velo | 6 -> 5 (-16.7%) | 7 -> 6 (-14.3%) | 20578 -> 21648 (+5.2%) | 209 -> 157 (-24.9%) | 149432 -> 178216 (+19.3%) |
| examples/chan_recv_byref.velo | 5 -> 5 (+0.0%) | 6 -> 5 (-16.7%) | 19774 -> 21105 (+6.7%) | 211 -> 173 (-18.0%) | 149792 -> 178576 (+19.2%) |
| examples/chan_sync_helper.velo | 5 -> 5 (+0.0%) | 6 -> 5 (-16.7%) | 15185 -> 15864 (+4.5%) | 109 -> 145 (+33.0%) | 149384 -> 178176 (+19.3%) |
| examples/chan_two_consumers.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 22410 -> 24064 (+7.4%) | 209 -> 167 (-20.1%) | 149472 -> 178256 (+19.3%) |
| examples/channels.velo | 6 -> 5 (-16.7%) | 6 -> 5 (-16.7%) | 19912 -> 21574 (+8.3%) | 211 -> 163 (-22.7%) | 149472 -> 178256 (+19.3%) |
| examples/char_result.velo | 5 -> 6 (+20.0%) | 6 -> 5 (-16.7%) | 1388 -> 1769 (+27.4%) | 109 -> 102 (-6.4%) | 144544 -> 165008 (+14.2%) |
| examples/classifier_serve.velo | 118 -> 50 (-57.6%) | 172 -> 119 (-30.8%) | 1134114 -> 1153171 (+1.7%) | 2911 -> 3175 (+9.1%) | 595776 -> 642224 (+7.8%) |
| examples/classifier_train.velo | 52 -> 66 (+26.9%) | 63 -> 88 (+39.7%) | 510394 -> 525724 (+3.0%) | 1411 -> 1495 (+6.0%) | 322176 -> 363832 (+12.9%) |
| examples/closures.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 6686 -> 15493 (+131.7%) | 108 -> 295 (+173.1%) | 145528 -> 195888 (+34.6%) |
| examples/command_args.velo | 5 -> 5 (+0.0%) | 5 -> 6 (+20.0%) | 4701 -> 4787 (+1.8%) | 110 -> 132 (+20.0%) | 148960 -> 169464 (+13.8%) |
| examples/command_dispatch.velo | 6 -> 5 (-16.7%) | 6 -> 5 (-16.7%) | 3580 -> 6392 (+78.5%) | 108 -> 120 (+11.1%) | 144784 -> 173632 (+19.9%) |
| examples/compile_reflection.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 9138 -> 11355 (+24.3%) | 108 -> 259 (+139.8%) | 145480 -> 191232 (+31.4%) |
| examples/comprehension_iterables.velo | 6 -> 5 (-16.7%) | 6 -> 5 (-16.7%) | 4353 -> 4642 (+6.6%) | 213 -> 172 (-19.2%) | 149240 -> 177944 (+19.2%) |
| examples/comprehensions.velo | 6 -> 5 (-16.7%) | 6 -> 5 (-16.7%) | 7629 -> 7979 (+4.6%) | 210 -> 162 (-22.9%) | 149304 -> 177936 (+19.2%) |
| examples/concurrency.velo | 5 -> 5 (+0.0%) | 6 -> 5 (-16.7%) | 9708 -> 10901 (+12.3%) | 110 -> 128 (+16.4%) | 144872 -> 173664 (+19.9%) |
| examples/const_generics.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 4430 -> 6305 (+42.3%) | 109 -> 255 (+133.9%) | 145528 -> 191248 (+31.4%) |
| examples/const_tables.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 9838 -> 9494 (-3.5%) | 209 -> 223 (+6.7%) | 153296 -> 182224 (+18.9%) |
| examples/control_flow.velo | 6 -> 5 (-16.7%) | 6 -> 5 (-16.7%) | 2128 -> 2142 (+0.7%) | 109 -> 91 (-16.5%) | 144632 -> 165096 (+14.1%) |
| examples/coop_for.velo | 5 -> 6 (+20.0%) | 5 -> 6 (+20.0%) | 2555 -> 2591 (+1.4%) | 109 -> 93 (-14.7%) | 144544 -> 165008 (+14.2%) |
| examples/coop_for_list.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 4131 -> 4285 (+3.7%) | 108 -> 108 (+0.0%) | 144808 -> 169368 (+17.0%) |
| examples/coop_index_scan.velo | 6 -> 6 (+0.0%) | 5 -> 5 (+0.0%) | 5610 -> 5638 (+0.5%) | 109 -> 118 (+8.3%) | 144952 -> 173608 (+19.8%) |
| examples/coop_loop.velo | 5 -> 5 (+0.0%) | 5 -> 6 (+20.0%) | 2571 -> 2581 (+0.4%) | 109 -> 86 (-21.1%) | 144544 -> 165008 (+14.2%) |
| examples/coop_scan.velo | 5 -> 5 (+0.0%) | 6 -> 5 (-16.7%) | 3667 -> 3659 (-0.2%) | 109 -> 112 (+2.8%) | 144824 -> 169384 (+17.0%) |
| examples/coop_search.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 5257 -> 5232 (-0.5%) | 110 -> 100 (-9.1%) | 144696 -> 165160 (+14.1%) |
| examples/coop_set.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 3599 -> 3591 (-0.2%) | 108 -> 124 (+14.8%) | 144928 -> 169464 (+16.9%) |
| examples/copy_on_write.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 13963 -> 14982 (+7.3%) | 211 -> 160 (-24.2%) | 149536 -> 178328 (+19.3%) |
| examples/cuda_hello.velo | new | new | new | new | new |
| examples/dataflow.velo | 5 -> 5 (+0.0%) | 6 -> 5 (-16.7%) | 13768 -> 15299 (+11.1%) | 109 -> 153 (+40.4%) | 149344 -> 178136 (+19.3%) |
| examples/datasets_demo.velo | 7 -> 8 (+14.3%) | 10 -> 11 (+10.0%) | 117882 -> 130289 (+10.5%) | 610 -> 715 (+17.2%) | 224480 -> 262072 (+16.7%) |
| examples/datetime.velo | 7 -> 7 (+0.0%) | 9 -> 9 (+0.0%) | 80762 -> 83291 (+3.1%) | 309 -> 312 (+1.0%) | 198256 -> 226808 (+14.4%) |
| examples/default_args.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 5698 -> 7241 (+27.1%) | 210 -> 281 (+33.8%) | 149416 -> 195208 (+30.6%) |
| examples/deferred_gate.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 22190 -> 25747 (+16.0%) | 210 -> 327 (+55.7%) | 154288 -> 200264 (+29.8%) |
| examples/derive.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 16055 -> 20124 (+25.3%) | 210 -> 320 (+52.4%) | 158224 -> 200280 (+26.6%) |
| examples/derive_iter.velo | 6 -> 7 (+16.7%) | 8 -> 8 (+0.0%) | 89144 -> 89630 (+0.5%) | 409 -> 520 (+27.1%) | 174680 -> 220512 (+26.2%) |
| examples/derive_name.velo | 6 -> 5 (-16.7%) | 6 -> 5 (-16.7%) | 3951 -> 5598 (+41.7%) | 109 -> 271 (+148.6%) | 145336 -> 195008 (+34.2%) |
| examples/dict_compare.velo | 6 -> 6 (+0.0%) | 8 -> 6 (-25.0%) | 8851 -> 8511 (-3.8%) | 209 -> 207 (-1.0%) | 153576 -> 182400 (+18.8%) |
| examples/dict_int_match.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 3220 -> 3254 (+1.1%) | 211 -> 128 (-39.3%) | 144960 -> 169512 (+16.9%) |
| examples/dict_int_mutate.velo | 5 -> 6 (+20.0%) | 6 -> 5 (-16.7%) | 6506 -> 6544 (+0.6%) | 212 -> 152 (-28.3%) | 149208 -> 173752 (+16.4%) |
| examples/dicts.velo | 5 -> 5 (+0.0%) | 6 -> 5 (-16.7%) | 4845 -> 5057 (+4.4%) | 210 -> 164 (-21.9%) | 149064 -> 177976 (+19.4%) |
| examples/domain_deadline.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 19399 -> 22904 (+18.1%) | 210 -> 323 (+53.8%) | 150200 -> 200072 (+33.2%) |
| examples/domain_escape_error.velo | 6 -> 6 (+0.0%) | 6 -> 5 (-16.7%) | 32466 -> 40843 (+25.8%) | 210 -> 381 (+81.4%) | 158432 -> 212512 (+34.1%) |
| examples/domain_in_loop.velo | 5 -> 6 (+20.0%) | 6 -> 5 (-16.7%) | 12377 -> 13314 (+7.6%) | 109 -> 143 (+31.2%) | 145288 -> 178176 (+22.6%) |
| examples/domain_sleep.velo | 6 -> 5 (-16.7%) | 5 -> 6 (+20.0%) | 12645 -> 13541 (+7.1%) | 109 -> 141 (+29.4%) | 145288 -> 178176 (+22.6%) |
| examples/dotted.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 2178 -> 4214 (+93.5%) | 109 -> 101 (-7.3%) | 144640 -> 169464 (+17.2%) |
| examples/double_buffer.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 24321 -> 27132 (+11.6%) | 211 -> 340 (+61.1%) | 158368 -> 204192 (+28.9%) |
| examples/echo_server.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 41232 -> 47674 (+15.6%) | 209 -> 405 (+93.8%) | 187064 -> 232760 (+24.4%) |
| examples/elementwise_kernels.velo | 10 -> 18 (+80.0%) | 11 -> 20 (+81.8%) | 22480 -> 24489 (+8.9%) | 210 -> 355 (+69.0%) | 167512 -> 204512 (+22.1%) |
| examples/entry_fallible_str_faults.velo | 6 -> 5 (-16.7%) | 5 -> 5 (+0.0%) | 7323 -> 9391 (+28.2%) | - -> 270 | - -> 194888 |
| examples/entry_none_result.velo | 6 -> 5 (-16.7%) | 5 -> 6 (+20.0%) | 2045 -> 3679 (+79.9%) | 109 -> 245 (+124.8%) | 145184 -> 190816 (+31.4%) |
| examples/enum_main.velo | 6 -> 5 (-16.7%) | 5 -> 6 (+20.0%) | 1904 -> 1874 (-1.6%) | 109 -> 91 (-16.5%) | 144592 -> 165048 (+14.1%) |
| examples/enums.velo | 6 -> 5 (-16.7%) | 5 -> 5 (+0.0%) | 2426 -> 2396 (-1.2%) | 110 -> 85 (-22.7%) | 144592 -> 165048 (+14.1%) |
| examples/errors.velo | 5 -> 6 (+20.0%) | 7 -> 6 (-14.3%) | 11403 -> 13107 (+14.9%) | 108 -> 260 (+140.7%) | 145368 -> 195176 (+34.3%) |
| examples/escape_join.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 36724 -> 44240 (+20.5%) | 210 -> 379 (+80.5%) | 158592 -> 208400 (+31.4%) |
| examples/expr_tree.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 11121 -> 13989 (+25.8%) | 108 -> 136 (+25.9%) | 148960 -> 169424 (+13.7%) |
| examples/extern_bool.velo | 6 -> 5 (-16.7%) | 6 -> 5 (-16.7%) | 3634 -> 5709 (+57.1%) | 108 -> 252 (+133.3%) | 145384 -> 191168 (+31.5%) |
| examples/extern_out.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 10011 -> 10519 (+5.1%) | 108 -> 105 (-2.8%) | 144928 -> 173632 (+19.8%) |
| examples/extern_view.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 10379 -> 20688 (+99.3%) | 108 -> 259 (+139.8%) | 145576 -> 191352 (+31.4%) |
| examples/fallible_generator.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 27811 -> 26724 (-3.9%) | 210 -> 167 (-20.5%) | 149400 -> 178112 (+19.2%) |
| examples/fallible_tuple.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 38781 -> 44161 (+13.9%) | 208 -> 241 (+15.9%) | 162152 -> 186776 (+15.2%) |
| examples/fanout.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 12719 -> 13549 (+6.5%) | 108 -> 147 (+36.1%) | 145288 -> 178176 (+22.6%) |
| examples/fanout_list.velo | 6 -> 5 (-16.7%) | 5 -> 6 (+20.0%) | 14587 -> 15373 (+5.4%) | 211 -> 163 (-22.7%) | 149608 -> 178336 (+19.2%) |
| examples/field_defaults.velo | 6 -> 5 (-16.7%) | 6 -> 5 (-16.7%) | 6320 -> 6388 (+1.1%) | 108 -> 119 (+10.2%) | 145016 -> 173664 (+19.8%) |
| examples/flags_enum.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 2716 -> 2751 (+1.3%) | 109 -> 94 (-13.8%) | 144592 -> 165048 (+14.1%) |
| examples/function_value_tables.velo | new | new | new | new | new |
| examples/functions.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 2184 -> 2219 (+1.6%) | 108 -> 109 (+0.9%) | 144664 -> 169216 (+17.0%) |
| examples/gather_sum.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 12462 -> 13390 (+7.4%) | 109 -> 140 (+28.4%) | 145288 -> 178176 (+22.6%) |
| examples/generator_tasks.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 12550 -> 12599 (+0.4%) | 210 -> 144 (-31.4%) | 149232 -> 173784 (+16.5%) |
| examples/generic_struct_cross.velo | 6 -> 5 (-16.7%) | 7 -> 6 (-14.3%) | 14843 -> 16046 (+8.1%) | 210 -> 160 (-23.8%) | 153616 -> 178296 (+16.1%) |
| examples/generic_struct_graph_cross.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 19972 -> 20985 (+5.1%) | 209 -> 206 (-1.4%) | 158032 -> 182696 (+15.6%) |
| examples/generics.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 7291 -> 7359 (+0.9%) | 108 -> 128 (+18.5%) | 145072 -> 173720 (+19.7%) |
| examples/grad_descent.velo | 21 -> 55 (+161.9%) | 23 -> 55 (+139.1%) | 33737 -> 33869 (+0.4%) | 411 -> 460 (+11.9%) | 176344 -> 213416 (+21.0%) |
| examples/http_counter.velo | 20 -> 24 (+20.0%) | 55 -> 71 (+29.1%) | 860946 -> 872277 (+1.3%) | 2312 -> 2402 (+3.9%) | 483312 -> 521248 (+7.8%) |
| examples/http_hello.velo | 19 -> 23 (+21.1%) | 46 -> 59 (+28.3%) | 665454 -> 666921 (+0.2%) | 1709 -> 1873 (+9.6%) | 411512 -> 445080 (+8.2%) |
| examples/http_parse.velo | 19 -> 22 (+15.8%) | 22 -> 25 (+13.6%) | 135360 -> 136577 (+0.9%) | 509 -> 636 (+25.0%) | 195360 -> 245512 (+25.7%) |
| examples/http_response.velo | 19 -> 23 (+21.1%) | 22 -> 25 (+13.6%) | 162157 -> 170546 (+5.2%) | 609 -> 650 (+6.7%) | 249120 -> 274136 (+10.0%) |
| examples/http_routes.velo | 19 -> 23 (+21.1%) | 55 -> 68 (+23.6%) | 838583 -> 851195 (+1.5%) | 2210 -> 2350 (+6.3%) | 470824 -> 508856 (+8.1%) |
| examples/inline_await.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 12878 -> 13738 (+6.7%) | 109 -> 145 (+33.0%) | 145288 -> 178176 (+22.6%) |
| examples/lambda_in_async.velo | 6 -> 5 (-16.7%) | 6 -> 5 (-16.7%) | 16319 -> 24699 (+51.4%) | 109 -> 189 (+73.4%) | 149608 -> 182800 (+22.2%) |
| examples/linked_list.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 7910 -> 7862 (-0.6%) | 108 -> 103 (-4.6%) | 144904 -> 173616 (+19.8%) |
| examples/list_of_sums.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 24965 -> 28948 (+16.0%) | 209 -> 232 (+11.0%) | 157960 -> 186712 (+18.2%) |
| examples/list_str_compare.velo | 5 -> 5 (+0.0%) | 6 -> 5 (-16.7%) | 3537 -> 3547 (+0.3%) | 211 -> 146 (-30.8%) | 149008 -> 177704 (+19.3%) |
| examples/lists.velo | 5 -> 6 (+20.0%) | 7 -> 6 (-14.3%) | 5102 -> 4959 (-2.8%) | 108 -> 113 (+4.6%) | 144992 -> 173640 (+19.8%) |
| examples/macro_item.velo | 9 -> 13 (+44.4%) | 9 -> 13 (+44.4%) | 8151 -> 10753 (+31.9%) | 109 -> 263 (+141.3%) | 145584 -> 191208 (+31.3%) |
| examples/macro_procedural.velo | 8 -> 13 (+62.5%) | 9 -> 13 (+44.4%) | 2933 -> 4593 (+56.6%) | 109 -> 262 (+140.4%) | 145328 -> 190944 (+31.4%) |
| examples/macro_template.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 4324 -> 5935 (+37.3%) | 110 -> 267 (+142.7%) | 145328 -> 195144 (+34.3%) |
| examples/mandelbrot.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 10190 -> 8217 (-19.4%) | 109 -> 102 (-6.4%) | 144744 -> 169304 (+17.0%) |
| examples/match_captures.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 9643 -> 9619 (-0.2%) | 109 -> 111 (+1.8%) | 144872 -> 169472 (+17.0%) |
| examples/match_park.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 2873 -> 5560 (+93.5%) | 109 -> 101 (-7.3%) | 144544 -> 169256 (+17.1%) |
| examples/match_strings.velo | 6 -> 5 (-16.7%) | 7 -> 5 (-28.6%) | 3802 -> 3875 (+1.9%) | 109 -> 117 (+7.3%) | 144824 -> 173520 (+19.8%) |
| examples/math.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 4344 -> 4545 (+4.6%) | 109 -> 101 (-7.3%) | 144840 -> 173560 (+19.8%) |
| examples/matmul.velo | 6 -> 6 (+0.0%) | 7 -> 7 (+0.0%) | 45693 -> 42605 (-6.8%) | 311 -> 430 (+38.3%) | 172136 -> 213336 (+23.9%) |
| examples/mixed_native.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 7478 -> 7607 (+1.7%) | 108 -> 114 (+5.6%) | 144912 -> 173568 (+19.8%) |
| examples/model_roundtrip.velo | 9 -> 11 (+22.2%) | 12 -> 14 (+16.7%) | 125025 -> 129290 (+3.4%) | 609 -> 771 (+26.6%) | 228840 -> 270376 (+18.2%) |
| examples/multi_generic_struct_cross.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 16680 -> 17896 (+7.3%) | 211 -> 169 (-19.9%) | 153672 -> 178304 (+16.0%) |
| examples/mutable_lists.velo | 6 -> 5 (-16.7%) | 6 -> 5 (-16.7%) | 7953 -> 8103 (+1.9%) | 108 -> 116 (+7.4%) | 144952 -> 173608 (+19.8%) |
| examples/named_loop_async.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 30515 -> 34091 (+11.7%) | 210 -> 355 (+69.0%) | 158344 -> 204440 (+29.1%) |
| examples/named_loop_sync.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 23784 -> 47152 (+98.3%) | 210 -> 332 (+58.1%) | 164416 -> 214784 (+30.6%) |
| examples/nested_generics.velo | 6 -> 5 (-16.7%) | 7 -> 6 (-14.3%) | 10868 -> 10438 (-4.0%) | 211 -> 183 (-13.3%) | 149192 -> 178024 (+19.3%) |
| examples/nqueens.velo | 6 -> 6 (+0.0%) | 6 -> 7 (+16.7%) | 11035 -> 10499 (-4.9%) | 108 -> 112 (+3.7%) | 145032 -> 173688 (+19.8%) |
| examples/one_liners.velo | 6 -> 5 (-16.7%) | 5 -> 5 (+0.0%) | 3148 -> 3305 (+5.0%) | 109 -> 99 (-9.2%) | 144848 -> 169408 (+17.0%) |
| examples/operators.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 4770 -> 4766 (-0.1%) | 108 -> 94 (-13.0%) | 144744 -> 165208 (+14.1%) |
| examples/parallel_for_capture.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 15229 -> 15899 (+4.4%) | 210 -> 160 (-23.8%) | 153680 -> 178320 (+16.0%) |
| examples/parallel_for_min.velo | 5 -> 5 (+0.0%) | 6 -> 5 (-16.7%) | 12653 -> 13414 (+6.0%) | 210 -> 157 (-25.2%) | 153624 -> 178272 (+16.0%) |
| examples/parallel_for_nd.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 17524 -> 17491 (-0.2%) | 211 -> 174 (-17.5%) | 153768 -> 178464 (+16.1%) |
| examples/paths.velo | 7 -> 7 (+0.0%) | 8 -> 9 (+12.5%) | 79445 -> 77644 (-2.3%) | 410 -> 465 (+13.4%) | 179544 -> 225496 (+25.6%) |
| examples/pattern_matching.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 10628 -> 10694 (+0.6%) | 109 -> 137 (+25.7%) | 145040 -> 173872 (+19.9%) |
| examples/poll_loop.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 2366 -> 4392 (+85.6%) | 109 -> 99 (-9.2%) | 144544 -> 165160 (+14.3%) |
| examples/print.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 18045 -> 16810 (-6.8%) | 311 -> 365 (+17.4%) | 170824 -> 204560 (+19.7%) |
| examples/priority.velo | 6 -> 6 (+0.0%) | 7 -> 7 (+0.0%) | 74264 -> 81534 (+9.8%) | 309 -> 490 (+58.6%) | 171440 -> 225784 (+31.7%) |
| examples/protocol_await_result.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 22108 -> 26444 (+19.6%) | 210 -> 201 (-4.3%) | 158016 -> 182632 (+15.6%) |
| examples/protocol_in_async.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 20351 -> 21398 (+5.1%) | 210 -> 163 (-22.4%) | 153832 -> 178400 (+16.0%) |
| examples/protocol_list.velo | 5 -> 5 (+0.0%) | 5 -> 5 (+0.0%) | 11402 -> 11444 (+0.4%) | 109 -> 126 (+15.6%) | 145096 -> 173760 (+19.8%) |
| examples/protocol_select.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 23649 -> 27891 (+17.9%) | 209 -> 205 (-1.9%) | 158016 -> 182632 (+15.6%) |
| examples/protocol_spawn_arg.velo | 6 -> 5 (-16.7%) | 5 -> 6 (+20.0%) | 21438 -> 25833 (+20.5%) | 210 -> 190 (-9.5%) | 158016 -> 182632 (+15.6%) |
| examples/query_as_demo.velo | 18 -> 22 (+22.2%) | 18 -> 25 (+38.9%) | 40999 -> 43432 (+5.9%) | - -> 371 | - -> 208960 |
| examples/random.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 13300 -> 13504 (+1.5%) | 109 -> 120 (+10.1%) | 145232 -> 173888 (+19.7%) |
| examples/range.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 7174 -> 6484 (-9.6%) | 108 -> 99 (-8.3%) | 144744 -> 169360 (+17.0%) |
| examples/raw_socket.velo | 6 -> 5 (-16.7%) | 7 -> 7 (+0.0%) | 54426 -> 60597 (+11.3%) | 311 -> 423 (+36.0%) | 187112 -> 236952 (+26.6%) |
| examples/read_input.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 5552 -> 7890 (+42.1%) | 109 -> 274 (+151.4%) | 160312 -> 210144 (+31.1%) |
| examples/refine_narrow.velo | 6 -> 6 (+0.0%) | 6 -> 5 (-16.7%) | 8292 -> 8526 (+2.8%) | 109 -> 134 (+22.9%) | 149000 -> 169504 (+13.8%) |
| examples/refine_of.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 19197 -> 19026 (-0.9%) | 210 -> 154 (-26.7%) | 149288 -> 178040 (+19.3%) |
| examples/reflection.velo | 5 -> 5 (+0.0%) | 5 -> 6 (+20.0%) | 2680 -> 2689 (+0.3%) | 109 -> 99 (-9.2%) | 144864 -> 165328 (+14.1%) |
| examples/regex.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 13132 -> 12667 (-3.5%) | 210 -> 155 (-26.2%) | 191776 -> 220520 (+15.0%) |
| examples/secrets.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 16527 -> 15854 (-4.1%) | 109 -> 120 (+10.1%) | 145488 -> 174144 (+19.7%) |
| examples/select.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 15222 -> 16420 (+7.9%) | 108 -> 148 (+37.0%) | 149336 -> 178128 (+19.3%) |
| examples/select_multi_byref.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 17523 -> 21038 (+20.1%) | 211 -> 327 (+55.0%) | 150000 -> 199784 (+33.2%) |
| examples/select_multi_byref_loop.velo | 5 -> 5 (+0.0%) | 5 -> 5 (+0.0%) | 18127 -> 21542 (+18.8%) | 210 -> 320 (+52.4%) | 150000 -> 199952 (+33.3%) |
| examples/select_typed_cases.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 20373 -> 22282 (+9.4%) | 211 -> 186 (-11.8%) | 149624 -> 182488 (+22.0%) |
| examples/sets.velo | 5 -> 5 (+0.0%) | 5 -> 5 (+0.0%) | 2303 -> 2286 (-0.7%) | 109 -> 126 (+15.6%) | 144992 -> 173600 (+19.7%) |
| examples/shapes.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 10038 -> 10166 (+1.3%) | 109 -> 114 (+4.6%) | 145064 -> 173728 (+19.8%) |
| examples/sizeof.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 4407 -> 4403 (-0.1%) | 108 -> 102 (-5.6%) | 144672 -> 165192 (+14.2%) |
| examples/socket_accept_if.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 41998 -> 48342 (+15.1%) | 208 -> 401 (+92.8%) | 187064 -> 232760 (+24.4%) |
| examples/socket_owner_child.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 41699 -> 44626 (+7.0%) | 208 -> 255 (+22.6%) | 182384 -> 207168 (+13.6%) |
| examples/socket_write_after_close.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 41619 -> 46165 (+10.9%) | 208 -> 246 (+18.3%) | 182480 -> 207192 (+13.5%) |
| examples/sort.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 27898 -> 25391 (-9.0%) | 311 -> 232 (-25.4%) | 157368 -> 181920 (+15.6%) |
| examples/sql_parse_demo.velo | 8 -> 9 (+12.5%) | 11 -> 12 (+9.1%) | 173972 -> 180293 (+3.6%) | 711 -> 668 (-6.0%) | 226480 -> 256136 (+13.1%) |
| examples/sqlite3.velo | 7 -> 6 (-14.3%) | 7 -> 7 (+0.0%) | 32264 -> 33198 (+2.9%) | 211 -> 164 (-22.3%) | 150200 -> 178896 (+19.1%) |
| examples/str_comprehensions.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 6903 -> 7441 (+7.8%) | 212 -> 166 (-21.7%) | 149496 -> 178232 (+19.2%) |
| examples/str_enum.velo | 5 -> 5 (+0.0%) | 7 -> 6 (-14.3%) | 5528 -> 7198 (+30.2%) | 109 -> 270 (+147.7%) | 145416 -> 195240 (+34.3%) |
| examples/string_methods.velo | 5 -> 5 (+0.0%) | 6 -> 5 (-16.7%) | 7016 -> 7122 (+1.5%) | 210 -> 162 (-22.9%) | 149144 -> 177792 (+19.2%) |
| examples/strings.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 5240 -> 5309 (+1.3%) | 212 -> 139 (-34.4%) | 145112 -> 173856 (+19.8%) |
| examples/struct_invariant.velo | 6 -> 6 (+0.0%) | 6 -> 7 (+16.7%) | 39512 -> 39990 (+1.2%) | 209 -> 216 (+3.3%) | 157816 -> 182488 (+15.6%) |
| examples/structs.velo | 6 -> 5 (-16.7%) | 6 -> 5 (-16.7%) | 8914 -> 11423 (+28.1%) | 109 -> 260 (+138.5%) | 145464 -> 191032 (+31.3%) |
| examples/sum_await_result.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 22300 -> 25890 (+16.1%) | 210 -> 201 (-4.3%) | 153776 -> 182536 (+18.7%) |
| examples/sum_in_async.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 19204 -> 19972 (+4.0%) | 210 -> 156 (-25.7%) | 149472 -> 178248 (+19.3%) |
| examples/sum_select.velo | 6 -> 5 (-16.7%) | 7 -> 6 (-14.3%) | 23274 -> 26836 (+15.3%) | 208 -> 197 (-5.3%) | 153776 -> 182536 (+18.7%) |
| examples/sum_spawn_arg.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 24068 -> 28459 (+18.2%) | 210 -> 206 (-1.9%) | 153864 -> 182624 (+18.7%) |
| examples/sys.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 4342 -> 4347 (+0.1%) | 108 -> 121 (+12.0%) | 145008 -> 173664 (+19.8%) |
| examples/task_result.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 15903 -> 16521 (+3.9%) | 211 -> 166 (-21.3%) | 149544 -> 178336 (+19.3%) |
| examples/tcp_echo.velo | 5 -> 5 (+0.0%) | 7 -> 6 (-14.3%) | 40730 -> 47172 (+15.8%) | 209 -> 407 (+94.7%) | 187064 -> 232760 (+24.4%) |
| examples/tensor_kernels.velo | 6 -> 5 (-16.7%) | 7 -> 7 (+0.0%) | 40985 -> 40570 (-1.0%) | 410 -> 522 (+27.3%) | 184800 -> 222064 (+20.2%) |
| examples/tensor_views.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 21965 -> 22785 (+3.7%) | 210 -> 370 (+76.2%) | 162592 -> 204320 (+25.7%) |
| examples/text_scan.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 8070 -> 7274 (-9.9%) | 109 -> 124 (+13.8%) | 144968 -> 173624 (+19.8%) |
| examples/tls_echo.velo | 7 -> 7 (+0.0%) | 9 -> 10 (+11.1%) | 138072 -> 142881 (+3.5%) | 509 -> 713 (+40.1%) | 244640 -> 303840 (+24.2%) |
| examples/traffic_light.velo | 5 -> 5 (+0.0%) | 5 -> 5 (+0.0%) | 3354 -> 6527 (+94.6%) | 109 -> 102 (-6.4%) | 144544 -> 169352 (+17.2%) |
| examples/tuples.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 8063 -> 8229 (+2.1%) | 109 -> 115 (+5.5%) | 144952 -> 173608 (+19.8%) |
| examples/types.velo | 5 -> 5 (+0.0%) | 6 -> 5 (-16.7%) | 4767 -> 4572 (-4.1%) | 109 -> 116 (+6.4%) | 145048 -> 178240 (+22.9%) |
| examples/valuetask_in_async.velo | 5 -> 6 (+20.0%) | 6 -> 5 (-16.7%) | 16202 -> 23183 (+43.1%) | 210 -> 148 (-29.5%) | 149552 -> 178496 (+19.4%) |
| examples/varargs.velo | 5 -> 6 (+20.0%) | 6 -> 5 (-16.7%) | 8353 -> 10330 (+23.7%) | 210 -> 317 (+51.0%) | 149640 -> 199520 (+33.3%) |
| examples/write_file.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 15424 -> 19919 (+29.1%) | 211 -> 325 (+54.0%) | 164496 -> 214400 (+30.3%) |
| examples/ws_echo.velo | 35 -> 30 (-14.3%) | 81 -> 84 (+3.7%) | 1047063 -> 1052757 (+0.5%) | 2710 -> 2901 (+7.0%) | 557808 -> 591568 (+6.1%) |

## static

Status: ok, 19s.

Full output: [`static-20261030T182416Z.md`](static-20261030T182416Z.md)

| Field | Value |
|---|---|
| Opaque census | ran (exit 0; 0 = holds, 1 = baseline regressed or a round-trip issue, 77 = no corpus) |
| Corpus root | studios |

How static and how native the language is, as numbers over time. Native declines by `--why-not-native` rule are the `declines` section (tools/decline_census.sh). A report, not a gate. Raw: `static-20261030T182416Z.tsv`.

#### Counters

| Metric | Value |
|---|---|
| vm.tag_read_sites | 11 |
| velo.passes | 1 |
| velo.pass_lines | 175 |
| velo.stdlib_lines | 20202 |
| velo.apps | 4 |
| velo.modules | 16 |
| gen.units | 16 |
| c.lang_lines | 203357 |

#### Rewind eligibility (`--why-not-rewind`, first escape reason per scope)

(programs_swept / programs_not_checking: programs run; a program that does not check, or a velo without the verb, counts as not checking.)

| Verdict | Scopes |
|---|---|
| await-outer-future | 1 |
| dict-set-store | 2 |
| dispatch | 1 |
| eligible | 180 |
| func-value-call | 1 |
| lazy-pull | 5 |
| mints-handle | 6 |
| outer-binding | 11 |
| outer-mutation | 7 |
| outer-receiver | 11 |
| parallel-loop | 3 |
| propagate | 2 |
| shared-arg | 16 |
| spawn-shares | 1 |
| unknown-callee | 33 |
| yield-in-scope | 10 |
| programs_swept | 211 |
| programs_not_checking | 0 |

#### Opaque census (AST nodes outside the curated `ast` surface)

| Kind | Now | Checked-in baseline | Change |
|---|---|---|---|
| AWAIT | 114 | 114 | +0 |
| CANCEL | 23 | 23 | +0 |
| COMPREHENSION | 11 | 11 | +0 |
| LAMBDA | 9 | 9 | +0 |
| MATCH | 12 | 12 | +0 |
| SELECT | 9 | 9 | +0 |
| SPAWN | 180 | 180 | +0 |
| YIELD | 8 | 8 | +0 |

#### Delta vs 0.1.1

Baseline: `static-20261013T213438Z.tsv`. A report, not a gate.

| Key | value |
|---|---|
| vm.tag_read_sites | 75 -> 11 (-85.3%) |
| velo.passes | 1 -> 1 (+0.0%) |
| velo.pass_lines | 159 -> 175 (+10.1%) |
| velo.stdlib_lines | 19601 -> 20202 (+3.1%) |
| velo.apps | 4 -> 4 (+0.0%) |
| velo.modules | 16 -> 16 (+0.0%) |
| gen.units | 16 -> 16 (+0.0%) |
| c.lang_lines | 158143 -> 203357 (+28.6%) |
| rewind.await-outer-future | 1 -> 1 (+0.0%) |
| rewind.dict-set-store | 2 -> 2 (+0.0%) |
| rewind.dispatch | 1 -> 1 (+0.0%) |
| rewind.eligible | 178 -> 180 (+1.1%) |
| rewind.func-value-call | new |
| rewind.lazy-pull | 5 -> 5 (+0.0%) |
| rewind.mints-handle | 5 -> 6 (+20.0%) |
| rewind.outer-binding | 11 -> 11 (+0.0%) |
| rewind.outer-mutation | 7 -> 7 (+0.0%) |
| rewind.outer-receiver | 11 -> 11 (+0.0%) |
| rewind.parallel-loop | 3 -> 3 (+0.0%) |
| rewind.propagate | 2 -> 2 (+0.0%) |
| rewind.shared-arg | 16 -> 16 (+0.0%) |
| rewind.spawn-shares | 1 -> 1 (+0.0%) |
| rewind.unknown-callee | 32 -> 33 (+3.1%) |
| rewind.yield-in-scope | 10 -> 10 (+0.0%) |
| rewind.programs_swept | 209 -> 211 (+1.0%) |
| rewind.programs_not_checking | 0 -> 0 (0.0%) |
| opaque.AWAIT | new |
| opaque.CANCEL | new |
| opaque.COMPREHENSION | 11 -> 11 (+0.0%) |
| opaque.LAMBDA | 4 -> 9 (+125.0%) |
| opaque.MATCH | 666 -> 12 (-98.2%) |
| opaque.SELECT | new |
| opaque.SPAWN | new |
| opaque.YIELD | 8 -> 8 (+0.0%) |
| opaque.WITH | gone |

## How to reproduce

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build build-rel -j8
tools/release_report.sh --build-dir build-rel
```
