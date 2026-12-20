<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.2 benchmark report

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


## bench_collections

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

## bench_lang_eval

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

## bench_multicore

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

## bench_ptrie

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

## bench_regex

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

## bench_task_park

```
park/wake cycles : 200000
total            : 0.0172 s
per cycle        : 86.2 ns
```

## Delta vs 0.1.1

### bench_collections

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 3 | 5.7 | 5.9 | +3.5% |
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 2 | 19.8 | 21.5 | +8.6% |
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 2 | 35.2 | 37.1 | +5.4% |
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 2 | 77.1 | 75.4 | -2.2% |
| spsc single-thread push+pop # ns/pair | spsc single-thread push+pop # ns/pair | 1 | 0.9 | 1.0 | +11.1% |
| spsc cross-thread (# OS) push+pop # ns/item | spsc cross-thread (# OS) push+pop # ns/item | 2 | 8.5 | 41.4 | +387.1% |

7 line(s) paired (1 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

### bench_lang_eval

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

### bench_multicore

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

### bench_ptrie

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

### bench_regex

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

### bench_task_park

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| total : # s | total : # s | 1 | 0.0187 | 0.0172 | -8.0% |
| per cycle : # ns | per cycle : # ns | 1 | 93.5 | 86.2 | -7.8% |

3 line(s) paired (1 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

## How to reproduce

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build build-rel -j8
tools/bench_report.sh --build-dir build-rel --out docs/reports/0.1.2/bench
```

Every bench binary above was run under `tools/memcap.sh`'s cage (8 GiB / 600s by default -- VELO_BENCH_REPORT_MEM_KB / VELO_BENCH_REPORT_TIMEOUT_S override it), matching this repo's "cage anything that runs generated or known-broken code" rule (bench_lang_eval compiles AND runs ~23 embedded domain.velo programs, both interpreted and natively-compiled).
