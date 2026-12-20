<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.2 benchmark report

| Field | Value |
|---|---|
| Timestamp (UTC) | 2026-11-15T07:04:54Z |
| Timestamp (local) | 2026-11-15 09:04:54 +0200 |
| Velo version | 0.1.2 |
| CPU | AMD Ryzen 9 9950X 16-Core Processor (16 cores / 32 threads) |
| Cache | L1d 768 KiB (16 instances) / L2 16 MiB (16 instances) / L3 64 MiB (2 instances) |
| Memory | 30.0 GB |
| OS | Ubuntu 26.04.1 LTS (kernel 7.0.0-38-generic) |
| Compiler | cc (Ubuntu 15.2.0-16ubuntu1) 15.2.0 |
| libc | ldd (Ubuntu GLIBC 2.43-2ubuntu2.7) 2.43 (dynamic) |
| Git hash | 6b64d8a03 (DIRTY (uncommitted changes present)) |
| Git hash (full) | 6b64d8a03561ee64158fefb0f1f78d5f666d86b3 |
| Build type | Release |
| VELO_TENSOR_ACCEL | ON |
| VELO_HAVE_CBLAS | 1 |
| VELO_EXTERN (FFI) | ON |
| VELO_HAVE_SQLITE3 | 1 |
| CPU affinity | off |
| Load average (1/5/15m) | 0.55 1.79 3.06 |
| Bench CPUs | `taskset -c 2,4` (not: bench_multicore bench_ptrie_writers bench_ptrie_attempts bench_shared_coll) |


## bench_collections

```
hashmap  n=1000     insert    21.8   hit     5.8   miss     4.6   iterate     0.8   ns/op
hashmap  n=10000    insert    22.5   hit     5.6   miss     5.0   iterate     0.7   ns/op
hashmap  n=100000   insert    34.8   hit     8.0   miss     6.6   iterate     6.0   ns/op
hashmap  n=1000000  insert    73.6   hit    17.6   miss    17.0   iterate    12.1   ns/op
spsc     single-thread        push+pop     1.0 ns/pair
spsc     cross-thread (2 OS)  push+pop     2.9 ns/item
mailbox  ring (capacity 1024 ) push+pop     1.0 ns/pair
bench_collections: all results verified
```

## bench_lang_eval

```
domain.velo backend benchmark: bytecode VM vs native C
============================================================

1. straight-line arithmetic (2000 statements/run, no loop/call)  (300 runs)
  bytecode VM :     15.74 us/run        63523 runs/s     127045324 stmts/s
                (compile once: 4500.2 us)
  native C    :      2.34 us/run       427533 runs/s     855066268 stmts/s
  C speedup   :   6.73x vs VM   (compile+link: 62 ms, -O2)

2. compute  (nested loop L=100 => 10000 iters/run, sq() call each)  (300 runs)
  bytecode VM :    405.96 us/run         2463 runs/s      24633157 iters/s
                (compile once: 91.3 us)
  native C    :     16.19 us/run        61763 runs/s     617627077 iters/s
  C speedup   :  25.07x vs VM   (compile+link: 64 ms, -O2)

3. run rate (trivial task: return 1) -- per-run setup floor  (5000 runs)
  bytecode VM :      2.49 us/run       402120 runs/s
                (compile once: 38.9 us)
  native C    :      2.23 us/run       447628 runs/s
  C speedup   :   1.11x vs VM   (compile+link: 43 ms, -O2)

4. spawn/join (8 children/run; cooperative, single core)  (2000 runs)
  bytecode VM :      8.06 us/run       124035 runs/s        992280 completions/s
                (compile once: 49.4 us)
  native C    :      5.28 us/run       189573 runs/s       1516588 completions/s
  C speedup   :   1.53x vs VM   (compile+link: 88 ms, -O2)

5. ackermann ack(3,5) (recursion + if)  (50 runs)
  bytecode VM :    962.27 us/run         1039 runs/s
                (compile once: 55.3 us)
  native C    :     12.91 us/run        77465 runs/s
  C speedup   :  74.54x vs VM   (compile+link: 62 ms, -O2)

6. bubblesort (mutable list, n=120)  (40 runs)
  bytecode VM :    556.54 us/run         1797 runs/s
                (compile once: 85.4 us)
  native C    :      5.97 us/run       167364 runs/s
  C speedup   :  93.15x vs VM   (compile+link: 83 ms, -O2)

7. mandelbrot (float kernel, 48x32)  (40 runs)
  bytecode VM :   1591.16 us/run          628 runs/s
                (compile once: 86.4 us)
  native C    :     40.75 us/run        24537 runs/s
  C speedup   :  39.04x vs VM   (compile+link: 56 ms, -O2)

8. n-queens (recursion + list mutation, n=9)  (20 runs)
  bytecode VM :  13447.40 us/run           74 runs/s
                (compile once: 81.0 us)
  native C    :    556.92 us/run         1796 runs/s
  C speedup   :  24.15x vs VM   (compile+link: 82 ms, -O2)

9. binary trees (struct alloc, depth 13)  (20 runs)
  bytecode VM :    871.62 us/run         1147 runs/s
                (compile once: 71.3 us)
  native C    :     20.91 us/run        47819 runs/s
  C speedup   :  41.68x vs VM   (compile+link: 70 ms, -O2)

10. comprehensions (list/set/dict comp over range(300))  (40 runs)
  bytecode VM :     37.70 us/run        26526 runs/s
                (compile once: 61.1 us)
  native C    :      7.09 us/run       141123 runs/s
  C speedup   :   5.32x vs VM   (compile+link: 104 ms, -O2)

11. list ops (append/index read+write/len, n=3000)  (40 runs)
  bytecode VM :    425.97 us/run         2348 runs/s
                (compile once: 73.4 us)
  native C    :      6.61 us/run       151332 runs/s
  C speedup   :  64.46x vs VM   (compile+link: 81 ms, -O2)

12. dict ops (insert + lookup, n=400, hashed)  (40 runs)
  bytecode VM :     40.06 us/run        24963 runs/s
                (compile once: 63.6 us)
  native C    :      7.28 us/run       137457 runs/s
  C speedup   :   5.51x vs VM   (compile+link: 91 ms, -O2)

13. set ops (add + in, n=400, hashed)  (40 runs)
  bytecode VM :     53.56 us/run        18672 runs/s
                (compile once: 65.3 us)
  native C    :      5.75 us/run       173822 runs/s
  C speedup   :   9.31x vs VM   (compile+link: 86 ms, -O2)

14. pattern matching (sum dispatch + literal/or/guard, 2000x)  (40 runs)
  bytecode VM :    376.77 us/run         2654 runs/s
                (compile once: 85.9 us)
  native C    :      8.22 us/run       121625 runs/s
  C speedup   :  45.82x vs VM   (compile+link: 73 ms, -O2)

15. channels (producer/consumer, 500 send/recv)  (200 runs)
  bytecode VM :     38.21 us/run        26170 runs/s      13084770 send/recv/s
                (compile once: 69.0 us)
  native C    :      8.39 us/run       119190 runs/s      59594756 send/recv/s
  C speedup   :   4.55x vs VM   (compile+link: 111 ms, -O2)

16. strings (concat/str/len/startswith/upper, 500x)  (40 runs)
  bytecode VM :     90.05 us/run        11105 runs/s
                (compile once: 66.2 us)
  native C    :     15.65 us/run        63886 runs/s
  C speedup   :   5.75x vs VM   (compile+link: 78 ms, -O2)

17. HTTP server throughput (50 sequential GET / requests)  (8 runs)
  bytecode VM :   1231.19 us/run          812 runs/s         40611 req/s
                (compile once: 2340.9 us)
  native C    :    799.50 us/run         1251 runs/s         62539 req/s
  C speedup   :   1.54x vs VM   (compile+link: 1811 ms, -O2)

18. HTTPS/TLS round trip (30 fresh handshakes + echo)  (5 runs)
  bytecode VM :  17423.56 us/run           57 runs/s          1722 handshake+roundtrip/s
                (compile once: 208.8 us)
  native C    :  17354.10 us/run           58 runs/s          1729 handshake+roundtrip/s
  C speedup   :   1.00x vs VM   (compile+link: 340 ms, -O2)

19. text classifier: train (logistic regression, 60 epochs)  (3 runs)
  bytecode VM :  21775.25 us/run           46 runs/s          2755 epoch/s
                (compile once: 1572.5 us)
  native C    :  12486.70 us/run           80 runs/s          4805 epoch/s
  C speedup   :   1.74x vs VM   (compile+link: 763 ms, -O2)

20. text classifier: predict (single-message batches, 500x)  (3 runs)
  bytecode VM :  22824.85 us/run           44 runs/s         21906 prediction/s
                (compile once: 2090.3 us)
  native C    :  13001.92 us/run           77 runs/s         38456 prediction/s
  C speedup   :   1.76x vs VM   (compile+link: 760 ms, -O2)

21. JSON parse (fixed document, 400x)  (20 runs)
  bytecode VM :  11253.55 us/run           89 runs/s         35544 parse/s
                (compile once: 565.9 us)
  native C    :   1216.61 us/run          822 runs/s        328783 parse/s
  C speedup   :   9.25x vs VM   (compile+link: 579 ms, -O2)

22. tensor matmul 64x64 F32 (pure-C kernel)  (50 runs)
  bytecode VM :    707.38 us/run         1414 runs/s
                (compile once: 75.3 us)
  native C    :    407.31 us/run         2455 runs/s
  C speedup   :   1.74x vs VM   (compile+link: 122 ms, -O2)

23. tensor matmul 64x64 F32 (CBLAS-accelerated kernel)  (50 runs)
  bytecode VM :    558.86 us/run         1789 runs/s
                (compile once: 99.8 us)
  native C    :     14.38 us/run        69551 runs/s
  C speedup   :  38.87x vs VM   (compile+link: 155 ms, -O2)

24. keyed: Set[K] hand-written __hash__/__eq__ (n=10k)  (5 runs)
  bytecode VM :   3820.46 us/run          262 runs/s
                (compile once: 76.6 us)
  native C    :    162.01 us/run         6173 runs/s
  C speedup   :  23.58x vs VM   (compile+link: 111 ms, -O2)

25. keyed: Set[K] @derive[eq, hash] (n=10k)  (5 runs)
  bytecode VM :   1721.93 us/run          581 runs/s
                (compile once: 79.3 us)
  native C    :    341.24 us/run         2931 runs/s
  C speedup   :   5.05x vs VM   (compile+link: 116 ms, -O2)

26. keyed: Set[int] baseline (n=10k)  (5 runs)
  bytecode VM :   1100.36 us/run          909 runs/s
                (compile once: 69.0 us)
  native C    :    256.06 us/run         3905 runs/s
  C speedup   :   4.30x vs VM   (compile+link: 103 ms, -O2)

27. keyed: Dict[K, int] hand-written dunders (n=10k)  (5 runs)
  bytecode VM :   3635.75 us/run          275 runs/s
                (compile once: 76.7 us)
  native C    :    226.27 us/run         4419 runs/s
  C speedup   :  16.07x vs VM   (compile+link: 125 ms, -O2)

28. keyed: control -- K(i) built, Set[int] keyed by k.x (n=10k)  (5 runs)
  bytecode VM :   1368.67 us/run          731 runs/s
                (compile once: 83.5 us)
  native C    :    294.57 us/run         3395 runs/s
  C speedup   :   4.65x vs VM   (compile+link: 107 ms, -O2)

29. parallel for (CPU-bound, 2000 slots x 300-step LCG; single scheduler)  (5 runs)
  bytecode VM :  18502.31 us/run           54 runs/s        108095 slots/s
                (compile once: 75.5 us)
  native C    :   1823.49 us/run          548 runs/s       1096799 slots/s
  C speedup   :  10.15x vs VM   (compile+link: 121 ms, -O2)

30. spawn fan-out/join in a Domain (500 CPU-bound children; single scheduler)  (5 runs)
  bytecode VM :   4574.97 us/run          219 runs/s        109290 children/s
                (compile once: 76.5 us)
  native C    :    471.38 us/run         2121 runs/s       1060709 children/s
  C speedup   :   9.71x vs VM   (compile+link: 93 ms, -O2)

31. keyed: Dict[int, int] baseline (n=10k)  (5 runs)
  bytecode VM :    901.56 us/run         1109 runs/s
                (compile once: 64.7 us)
  native C    :    324.30 us/run         3084 runs/s
  C speedup   :   2.78x vs VM   (compile+link: 103 ms, -O2)

32. hot int loop (2M iterations: (s + i*3) % 1000003)  (5 runs)
  bytecode VM :  54485.94 us/run           18 runs/s      36706715 iters/s
                (compile once: 57.0 us)
  native C    :   4212.05 us/run          237 runs/s     474827946 iters/s
  C speedup   :  12.94x vs VM   (compile+link: 56 ms, -O2)

33. hot float loop (2M iterations: recurrence + compare + accumulate)  (5 runs)
  bytecode VM :  66507.49 us/run           15 runs/s      30071800 iters/s
                (compile once: 86.6 us)
  native C    :   2110.84 us/run          474 runs/s     947491894 iters/s
  C speedup   :  31.51x vs VM   (compile+link: 63 ms, -O2)

---- size scaling: collections, ns per op (flat = O(1), ~10x per decade = linear) ----

S1. List[int]: append, index read, index write, iterate, slice
  n=1000     VM       35.3 ns/op   native        1.0 ns/op   (33.90x)
  n=10000    VM       34.1 ns/op   native        1.0 ns/op   (34.87x)
  n=100000   VM       34.2 ns/op   native        0.9 ns/op   (38.95x)
  n=1000000  VM       34.0 ns/op   native        0.9 ns/op   (39.70x)

S2. Set[int]: add, lookup (`in`)
  n=1000     VM       55.9 ns/op   native        5.2 ns/op   (10.78x)
  n=10000    VM       53.7 ns/op   native       13.2 ns/op   (4.07x)
  n=100000   VM       60.0 ns/op   native       16.3 ns/op   (3.68x)

S3. Dict[int, int]: set, get, `in`
  n=1000     VM       36.0 ns/op   native        5.2 ns/op   (6.97x)
  n=10000    VM       35.1 ns/op   native       11.1 ns/op   (3.17x)
  n=100000   VM       39.5 ns/op   native       14.2 ns/op   (2.78x)

S4. Dict[str, int]: set, get, `in` (key built by str(i))
  n=1000     VM       80.2 ns/op   native       19.3 ns/op   (4.16x)
  n=10000    VM       76.5 ns/op   native       24.6 ns/op   (3.11x)
  n=100000   VM       80.0 ns/op   native       29.4 ns/op   (2.72x)

S5. str: concat in a loop, split, join
  n=1000     VM       34.6 ns/op   native      147.5 ns/op   (0.23x)
  n=10000    VM      324.9 ns/op   native     1737.1 ns/op   (0.19x)

---- floor-amortized (per-kernel compute, engine floor divided out) ----

A1. integer hash (100-step LCG x repeat)  (8 spins x 3000 kernels, floor amortized)
  bytecode VM :     2.769 us/kernel        361133 kernels/s
  native C    :     0.247 us/kernel       4048151 kernels/s
  C speedup   :  11.21x vs VM

A2. recursion (fibonacci x repeat)  (8 spins x 1000 kernels, floor amortized)
  bytecode VM :   100.306 us/kernel          9969 kernels/s
  native C    :     2.124 us/kernel        470908 kernels/s
  C speedup   :  47.23x vs VM

A3. float kernel (mandelbrot escape x repeat)  (8 spins x 3000 kernels, floor amortized)
  bytecode VM :     4.174 us/kernel        239563 kernels/s
  native C    :     0.121 us/kernel       8295382 kernels/s
  C speedup   :  34.63x vs VM

A4. list build+sum (50-element x repeat)  (8 spins x 2000 kernels, floor amortized)
  bytecode VM :     4.577 us/kernel        218497 kernels/s
  native C    :     0.064 us/kernel      15697848 kernels/s
  C speedup   :  71.84x vs VM

note: every run includes one single-core engine create/run/destroy (see benchmark 3).
      the VM amortises compilation across runs.
```

## bench_multicore (unpinned: sweeps its own thread count)

```
bench_multicore: 32 logical CPUs, sweep up to 16 schedulers, scale 100%
---- paired: every scheduler shares the cluster sync pair ----
yield       n=1  32768 tasks x 20          0.7750 s     0.846 Mops/s  speedup  1.00x
yield       n=2  32768 tasks x 20          0.3899 s     1.681 Mops/s  speedup  1.99x
yield       n=4  32768 tasks x 20          0.2052 s     3.194 Mops/s  speedup  3.78x
yield       n=8  32768 tasks x 20          0.1083 s     6.049 Mops/s  speedup  7.15x
yield       n=16 32768 tasks x 20          0.0626 s    10.477 Mops/s  speedup 12.39x
spawn       n=1  1048575 nodes             0.4556 s     2.301 Mops/s  speedup  1.00x
spawn       n=2  1048575 nodes             0.2833 s     3.702 Mops/s  speedup  1.61x
spawn       n=4  1048575 nodes             0.1901 s     5.517 Mops/s  speedup  2.40x
spawn       n=8  1048575 nodes             0.1473 s     7.116 Mops/s  speedup  3.09x
spawn       n=16 1048575 nodes             0.1758 s     5.964 Mops/s  speedup  2.59x
pingpong    n=1  1 pair x 50000 rt         0.0167 s     6.005 Mops/s  speedup  1.00x  rt latency     333 ns (local mailbox, no bus)
pingpong    n=2  1 pair x 50000 rt         0.3764 s     0.266 Mops/s  speedup  0.04x  rt latency    7527 ns (via bus)
pingpong    n=4  2 pairs x 50000 rt        0.9022 s     0.222 Mops/s  speedup  0.04x  rt latency   18044 ns (via bus)
pingpong    n=8  4 pairs x 50000 rt        1.6268 s     0.246 Mops/s  speedup  0.04x  rt latency   32535 ns (via bus)
pingpong    n=16 8 pairs x 50000 rt        0.7183 s     1.114 Mops/s  speedup  0.19x  rt latency   14367 ns (via bus)
imbalance   n=1  200000 tasks, steal on    0.4249 s     0.471 Mops/s  speedup  1.00x
imbalance   n=2  200000 tasks, steal on    0.2172 s     0.921 Mops/s  speedup  1.96x  steal off 0.4178 s (on/off 1.92x)
imbalance   n=4  200000 tasks, steal on    0.1188 s     1.684 Mops/s  speedup  3.58x  steal off 0.4174 s (on/off 3.51x)
imbalance   n=8  200000 tasks, steal on    0.0738 s     2.711 Mops/s  speedup  5.76x  steal off 0.4198 s (on/off 5.69x)
imbalance   n=16 200000 tasks, steal on    0.1975 s     1.013 Mops/s  speedup  2.15x  steal off 0.4188 s (on/off 2.12x)
---- unpaired (/u): no sync pair, the velo driver's ordinary cores; an idle core parks passive in a termination group ----
yield/u     n=1  32768 tasks x 20          0.7289 s     0.899 Mops/s  speedup  1.00x  vs paired  1.06x  idled-out 0/1
yield/u     n=2  32768 tasks x 20          0.3667 s     1.787 Mops/s  speedup  1.99x  vs paired  1.06x  idled-out 0/2
yield/u     n=4  32768 tasks x 20          0.1856 s     3.530 Mops/s  speedup  3.93x  vs paired  1.11x  idled-out 0/4
yield/u     n=8  32768 tasks x 20          0.0957 s     6.846 Mops/s  speedup  7.61x  vs paired  1.13x  idled-out 0/8
yield/u     n=16 32768 tasks x 20          0.0498 s    13.158 Mops/s  speedup 14.63x  vs paired  1.26x  idled-out 0/16
spawn/u     n=1  1048575 nodes             0.3842 s     2.729 Mops/s  speedup  1.00x  vs paired  1.19x  idled-out 0/1
spawn/u     n=2  1048575 nodes             0.2476 s     4.234 Mops/s  speedup  1.55x  vs paired  1.14x  idled-out 0/2
spawn/u     n=4  1048575 nodes             0.1332 s     7.870 Mops/s  speedup  2.88x  vs paired  1.43x  idled-out 0/4
spawn/u     n=8  1048575 nodes             0.1142 s     9.184 Mops/s  speedup  3.37x  vs paired  1.29x  idled-out 0/8
spawn/u     n=16 1048575 nodes             0.0760 s    13.792 Mops/s  speedup  5.05x  vs paired  2.31x  idled-out 0/16
pingpong/u  n=1  1 pair x 50000 rt         0.0084 s    11.900 Mops/s  speedup  1.00x  vs paired  1.98x  rt latency     168 ns (local mailbox, no bus)
pingpong/u  n=2  1 pair x 50000 rt         0.1340 s     0.746 Mops/s  speedup  0.06x  vs paired  2.81x  rt latency    2680 ns (via bus)
pingpong/u  n=4  2 pairs x 50000 rt        0.3891 s     0.514 Mops/s  speedup  0.04x  vs paired  2.32x  rt latency    7783 ns (via bus)
pingpong/u  n=8  4 pairs x 50000 rt        0.2264 s     1.766 Mops/s  speedup  0.15x  vs paired  7.18x  rt latency    4529 ns (via bus)
pingpong/u  n=16 8 pairs x 50000 rt        0.6117 s     1.308 Mops/s  speedup  0.11x  vs paired  1.17x  rt latency   12234 ns (via bus)
imbalance/u n=1  200000 tasks, steal on    0.4434 s     0.451 Mops/s  speedup  1.00x  vs paired  0.96x
imbalance/u n=2  200000 tasks, steal on    0.2140 s     0.935 Mops/s  speedup  2.07x  vs paired  1.01x  steal off 0.4174 s (on/off 1.95x) idled-out 0/2
imbalance/u n=4  200000 tasks, steal on    0.1169 s     1.711 Mops/s  speedup  3.79x  vs paired  1.02x  steal off 0.4197 s (on/off 3.59x) idled-out 0/4
imbalance/u n=8  200000 tasks, steal on    0.0749 s     2.672 Mops/s  speedup  5.92x  vs paired  0.99x  steal off 0.4176 s (on/off 5.58x) idled-out 0/8
imbalance/u n=16 200000 tasks, steal on    0.1929 s     1.037 Mops/s  speedup  2.30x  vs paired  1.02x  steal off 0.4180 s (on/off 2.17x) idled-out 0/16
bench_multicore: all results verified
```

## bench_ptrie

```
ptrie benchmark (WIDTH=5)  N=500000 keys  M=1000000 churn ops
------------------------------------------------------------
insert  :   154.4 ns/op        6.48 M/s   (with GC)   ~56 live bytes/key
find hit :    56.5 ns/find     17.71 M/s
find miss:    29.7 ns/find     33.66 M/s
replace :   215.3 ns/op        4.64 M/s   (with GC; reclaim is 60.5 ns/op of that)
reclaim : 15480.4 ns/call    over 3907 calls, steady pending ~1472 nodes
insert  :   278.4 ns/op        3.59 M/s   (compute only, no GC)
------------------------------------------------------------
allocation traffic (malloc+free of 48-byte node blocks):
  2 pairs/op :    11.9 ns/op
  4 pairs/op :     9.1 ns/op
  6 pairs/op :    13.5 ns/op
  8 pairs/op :    17.9 ns/op
  (a build/replace path-copies ~5 nodes for N=500000; compare to replace ns/op above)
------------------------------------------------------------
interpretation (is Phase 4 warranted?):
  - reclamation is 28% of write cost (freeing scattered nodes);
    an arena with bulk reset is where Phase 4 would help writes.
  - live overhead ~56 bytes/key -> memory is NOT a concern,
    so compaction for footprint is not justified.
  - reads allocate nothing; their cost is cache misses per level,
    addressed by a wider WIDTH (fewer levels), not the allocator.
```

## bench_regex

```
bench_regex: 1000000-byte subjects, best of 5
row                                       ns/byte    matched
literal-run, group 0 only                    9.97    1000000
alternation*, group 0 only                   8.66    1000000
class+digits, group 0 only                  10.86     999999
non-quantified groups                       26.40    1000000
quantified group (ab)+                      11.69    1000000
quantified group (\d+)(,\d+)*               16.47    1000000
nested quantified ((a|b)c)*                 16.15    1000000
scanner (3 rules)                           11.95    1000000
```

## bench_task_park

```
park/wake cycles : 200000
total            : 0.0173 s
per cycle        : 86.7 ns
```

## How to reproduce

```sh
cmake -B /var/tmp/velo-scratch/rel013-wt/v012/build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build /var/tmp/velo-scratch/rel013-wt/v012/build-rel -j8
tools/bench_report.sh --build-dir /var/tmp/velo-scratch/rel013-wt/v012/build-rel --out docs/reports/0.1.2/pinned --cpus 2,4
```

Every bench binary above was run under `tools/memcap.sh`'s cage (8 GiB / 600s by default -- VELO_BENCH_REPORT_MEM_KB / VELO_BENCH_REPORT_TIMEOUT_S override it), matching this repo's "cage anything that runs generated or known-broken code" rule (bench_lang_eval compiles AND runs ~23 embedded domain.velo programs, both interpreted and natively-compiled).
