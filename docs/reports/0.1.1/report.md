<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.1 release report

| Field | Value |
|---|---|
| Timestamp (UTC) | 2026-10-13T21:25:16Z |
| Timestamp (local) | 2026-10-14 00:25:16 +0300 |
| Velo version | 0.1.1 |
| CPU | AMD Ryzen 9 9950X 16-Core Processor (16 cores / 32 threads) |
| Cache | L1d 768 KiB (16 instances) / L2 16 MiB (16 instances) / L3 64 MiB (2 instances) |
| Memory | 30.0 GB |
| OS | Ubuntu 26.04.1 LTS (kernel 7.0.0-38-generic) |
| Compiler | cc (Ubuntu 15.2.0-16ubuntu1) 15.2.0 |
| libc | ldd (Ubuntu GLIBC 2.43-2ubuntu2.4) 2.43 (dynamic) |
| Git hash | a923149d (clean) |
| Git hash (full) | a923149dc22856b9b5bf321519fb9004263ce351 |
| Build type | Release |
| VELO_TENSOR_ACCEL | ON |
| VELO_HAVE_CBLAS | 1 |
| VELO_EXTERN (FFI) | ON |
| VELO_HAVE_SQLITE3 | 1 |
| Load average (1/5/15m) | 0.72 3.03 3.29 |
| Previous release | 0.1.0 |
| Idle-box threshold (1m load) | 2.0 |

## Summary

| Section | Status | Delta vs previous | Seconds | Output |
|---|---|---|---|---|
| bench | ok | raw-output line pairing vs 0.1.0 | 46 | bench/report.md |
| memory | ok | per-program KB vs 0.1.0 | 334 | memory-20261013T212602Z.md |
| latency | ok | tsv vs 0.1.0 | 68 | latency-20261013T213136Z.md |
| declines | ok | vs docs/reports/declines-baseline.json | 26 | declines-20261013T212516Z.md |
| compiler | ok | tsv vs 0.1.0 | 88 | compiler-20261013T213310Z.md |
| static | ok | tsv vs 0.1.0 | 55 | static-20261013T213438Z.md |

A report, not a gate: nothing here is a threshold. Not yet covered (gitea #390): throughput, server, correctness health, footprint, test-suite health.

## bench

Status: ok, 46s.

Full output: [`bench/report.md`](bench/report.md)


#### bench_collections

```
hashmap  n=1000     insert    22.7   hit     5.7   miss     4.1   iterate     0.6   ns/op
hashmap  n=10000    insert    19.8   hit     5.7   miss     5.2   iterate     0.7   ns/op
hashmap  n=100000   insert    35.2   hit     8.2   miss     6.8   iterate     6.1   ns/op
hashmap  n=1000000  insert    77.1   hit    17.9   miss    18.2   iterate    12.3   ns/op
spsc     single-thread        push+pop     0.9 ns/pair
spsc     cross-thread (2 OS)  push+pop     8.5 ns/item
mailbox  ring (capacity 1024 ) push+pop     1.0 ns/pair
bench_collections: all results verified
```

#### bench_lang_eval

```
domain.velo backend benchmark: bytecode VM vs native C
============================================================

1. straight-line arithmetic (2000 statements/run, no loop/call)  (300 runs)
  bytecode VM :    256.07 us/run         3905 runs/s       7810413 stmts/s
                (compile once: 75.1 us)
  native C    :    243.64 us/run         4104 runs/s       8208967 stmts/s
  C speedup   :   1.05x vs VM   (compile+link: 63 ms, -O2)

2. compute  (nested loop L=100 => 10000 iters/run, sq() call each)  (300 runs)
  bytecode VM :    595.30 us/run         1680 runs/s      16798134 iters/s
                (compile once: 36.0 us)
  native C    :    255.22 us/run         3918 runs/s      39181729 iters/s
  C speedup   :   2.33x vs VM   (compile+link: 82 ms, -O2)

3. run rate (trivial task: return 1) -- per-run setup floor  (5000 runs)
  bytecode VM :    247.51 us/run         4040 runs/s
                (compile once: 5.4 us)
  native C    :    246.65 us/run         4054 runs/s
  C speedup   :   1.00x vs VM   (compile+link: 52 ms, -O2)

4. spawn/join (8 children/run; cooperative, single core)  (2000 runs)
  bytecode VM :    250.12 us/run         3998 runs/s         31984 completions/s
                (compile once: 15.8 us)
  native C    :    250.26 us/run         3996 runs/s         31967 completions/s
  C speedup   :   1.00x vs VM   (compile+link: 87 ms, -O2)

5. ackermann ack(3,5) (recursion + if)  (50 runs)
  bytecode VM :   1587.15 us/run          630 runs/s
                (compile once: 13.9 us)
  native C    :    252.82 us/run         3955 runs/s
  C speedup   :   6.28x vs VM   (compile+link: 60 ms, -O2)

6. bubblesort (mutable list, n=120)  (40 runs)
  bytecode VM :    722.24 us/run         1385 runs/s
                (compile once: 33.4 us)
  native C    :    250.48 us/run         3992 runs/s
  C speedup   :   2.88x vs VM   (compile+link: 81 ms, -O2)

7. mandelbrot (float kernel, 48x32)  (40 runs)
  bytecode VM :   2629.08 us/run          380 runs/s
                (compile once: 61.1 us)
  native C    :    291.33 us/run         3433 runs/s
  C speedup   :   9.02x vs VM   (compile+link: 54 ms, -O2)

8. n-queens (recursion + list mutation, n=9)  (20 runs)
  bytecode VM :  17375.40 us/run           58 runs/s
                (compile once: 47.9 us)
  native C    :    796.91 us/run         1255 runs/s
  C speedup   :  21.80x vs VM   (compile+link: 79 ms, -O2)

9. binary trees (struct alloc, depth 13)  (20 runs)
  bytecode VM :   1223.29 us/run          817 runs/s
                (compile once: 11.1 us)
  native C    :    267.47 us/run         3739 runs/s
  C speedup   :   4.57x vs VM   (compile+link: 69 ms, -O2)

10. comprehensions (list/set/dict comp over range(300))  (40 runs)
  bytecode VM :    286.28 us/run         3493 runs/s
                (compile once: 29.0 us)
  native C    :    251.51 us/run         3976 runs/s
  C speedup   :   1.14x vs VM   (compile+link: 111 ms, -O2)

11. list ops (append/index read+write/len, n=3000)  (40 runs)
  bytecode VM :    630.41 us/run         1586 runs/s
                (compile once: 43.4 us)
  native C    :    251.64 us/run         3974 runs/s
  C speedup   :   2.51x vs VM   (compile+link: 74 ms, -O2)

12. dict ops (insert + lookup, n=400, hashed)  (40 runs)
  bytecode VM :    282.60 us/run         3539 runs/s
                (compile once: 13.4 us)
  native C    :    253.61 us/run         3943 runs/s
  C speedup   :   1.11x vs VM   (compile+link: 102 ms, -O2)

13. set ops (add + in, n=400, hashed)  (40 runs)
  bytecode VM :    293.05 us/run         3412 runs/s
                (compile once: 36.5 us)
  native C    :    252.80 us/run         3956 runs/s
  C speedup   :   1.16x vs VM   (compile+link: 94 ms, -O2)

14. pattern matching (sum dispatch + literal/or/guard, 2000x)  (40 runs)
  bytecode VM :    599.45 us/run         1668 runs/s
                (compile once: 28.7 us)
  native C    :    250.81 us/run         3987 runs/s
  C speedup   :   2.39x vs VM   (compile+link: 74 ms, -O2)

15. channels (producer/consumer, 500 send/recv)  (200 runs)
  bytecode VM :    285.99 us/run         3497 runs/s       1748333 send/recv/s
                (compile once: 24.3 us)
  native C    :    250.34 us/run         3995 runs/s       1997284 send/recv/s
  C speedup   :   1.14x vs VM   (compile+link: 95 ms, -O2)

16. strings (concat/str/len/startswith/upper, 500x)  (40 runs)
  bytecode VM :    359.85 us/run         2779 runs/s
                (compile once: 42.0 us)
  native C    :    257.92 us/run         3877 runs/s
  C speedup   :   1.40x vs VM   (compile+link: 72 ms, -O2)

17. HTTP server throughput (50 sequential GET / requests)  (8 runs)
  bytecode VM :   1910.54 us/run          523 runs/s         26171 req/s
                (compile once: 2263.4 us)
  native C    :   1051.03 us/run          951 runs/s         47572 req/s
  C speedup   :   1.82x vs VM   (compile+link: 1681 ms, -O2)

18. HTTPS/TLS round trip (30 fresh handshakes + echo)  (5 runs)
  bytecode VM :  17588.38 us/run           57 runs/s          1706 handshake+roundtrip/s
                (compile once: 87.6 us)
  native C    :  17531.00 us/run           57 runs/s          1711 handshake+roundtrip/s
  C speedup   :   1.00x vs VM   (compile+link: 300 ms, -O2)

19. text classifier: train (logistic regression, 60 epochs)  (3 runs)
  bytecode VM :  20554.49 us/run           49 runs/s          2919 epoch/s
                (compile once: 4081.3 us)
  native C    :  13966.69 us/run           72 runs/s          4296 epoch/s
  C speedup   :   1.47x vs VM   (compile+link: 744 ms, -O2)

20. text classifier: predict (single-message batches, 500x)  (3 runs)
  bytecode VM :  22463.41 us/run           45 runs/s         22258 prediction/s
                (compile once: 4203.4 us)
  native C    :  14648.41 us/run           68 runs/s         34133 prediction/s
  C speedup   :   1.53x vs VM   (compile+link: 742 ms, -O2)

21. JSON parse (fixed document, 400x)  (20 runs)
  bytecode VM :  14384.03 us/run           70 runs/s         27809 parse/s
                (compile once: 274.3 us)
  native C    :   1433.80 us/run          697 runs/s        278979 parse/s
  C speedup   :  10.03x vs VM   (compile+link: 558 ms, -O2)

22. tensor matmul 64x64 F32 (pure-C kernel)  (50 runs)
  bytecode VM :    946.85 us/run         1056 runs/s
                (compile once: 45.1 us)
  native C    :    709.63 us/run         1409 runs/s
  C speedup   :   1.33x vs VM   (compile+link: 121 ms, -O2)

23. tensor matmul 64x64 F32 (CBLAS-accelerated kernel)  (50 runs)
  bytecode VM :    806.78 us/run         1239 runs/s
                (compile once: 47.6 us)
  native C    :    252.22 us/run         3965 runs/s
  C speedup   :   3.20x vs VM   (compile+link: 148 ms, -O2)

24. keyed: Set[K] hand-written __hash__/__eq__ (n=10k)  (5 runs)
  bytecode VM :   4563.28 us/run          219 runs/s
                (compile once: 32.8 us)
  native C    :    449.62 us/run         2224 runs/s
  C speedup   :  10.15x vs VM   (compile+link: 114 ms, -O2)

25. keyed: Set[K] @derive[eq, hash] (n=10k)  (5 runs)
  bytecode VM :   5100.01 us/run          196 runs/s
                (compile once: 48.5 us)
  native C    :    733.06 us/run         1364 runs/s
  C speedup   :   6.96x vs VM   (compile+link: 125 ms, -O2)

26. keyed: Set[int] baseline (n=10k)  (5 runs)
  bytecode VM :   1217.89 us/run          821 runs/s
                (compile once: 26.4 us)
  native C    :    667.04 us/run         1499 runs/s
  C speedup   :   1.83x vs VM   (compile+link: 94 ms, -O2)

27. keyed: Dict[K, int] hand-written dunders (n=10k)  (5 runs)
  bytecode VM :   3799.89 us/run          263 runs/s
                (compile once: 27.2 us)
  native C    :    500.86 us/run         1997 runs/s
  C speedup   :   7.59x vs VM   (compile+link: 125 ms, -O2)

28. keyed: control -- K(i) built, Set[int] keyed by k.x (n=10k)  (5 runs)
  bytecode VM :   1918.96 us/run          521 runs/s
                (compile once: 50.4 us)
  native C    :    557.95 us/run         1792 runs/s
  C speedup   :   3.44x vs VM   (compile+link: 105 ms, -O2)

29. parallel for (CPU-bound, 2000 slots x 300-step LCG; single scheduler)  (5 runs)
  bytecode VM :  24892.55 us/run           40 runs/s         80345 slots/s
                (compile once: 38.8 us)
  native C    :   2226.81 us/run          449 runs/s        898147 slots/s
  C speedup   :  11.18x vs VM   (compile+link: 103 ms, -O2)

30. spawn fan-out/join in a Domain (500 CPU-bound children; single scheduler)  (5 runs)
  bytecode VM :   6596.40 us/run          152 runs/s         75799 children/s
                (compile once: 26.7 us)
  native C    :    787.27 us/run         1270 runs/s        635103 children/s
  C speedup   :   8.38x vs VM   (compile+link: 77 ms, -O2)

31. keyed: Dict[int, int] baseline (n=10k)  (5 runs)
  bytecode VM :   1091.84 us/run          916 runs/s
                (compile once: 32.6 us)
  native C    :    561.95 us/run         1780 runs/s
  C speedup   :   1.94x vs VM   (compile+link: 102 ms, -O2)

---- size scaling: collections, ns per op (flat = O(1), ~10x per decade = linear) ----

S1. List[int]: append, index read, index write, iterate, slice
  n=1000     VM       80.6 ns/op   native       54.7 ns/op   (1.47x)
  n=10000    VM       31.2 ns/op   native        7.0 ns/op   (4.47x)
  n=100000   VM       29.0 ns/op   native        2.2 ns/op   (13.11x)
  n=1000000  VM       27.4 ns/op   native        1.0 ns/op   (26.47x)

S2. Set[int]: add, lookup (`in`)
  n=1000     VM      173.1 ns/op   native      125.8 ns/op   (1.38x)
  n=10000    VM       64.8 ns/op   native       27.9 ns/op   (2.32x)
  n=100000   VM       57.4 ns/op   native       23.1 ns/op   (2.49x)

S3. Dict[int, int]: set, get, `in`
  n=1000     VM      115.3 ns/op   native       85.2 ns/op   (1.35x)
  n=10000    VM       40.8 ns/op   native       19.6 ns/op   (2.08x)
  n=100000   VM       37.8 ns/op   native       15.1 ns/op   (2.50x)

S4. Dict[str, int]: set, get, `in` (key built by str(i))
  n=1000     VM      155.9 ns/op   native      335.8 ns/op   (0.46x)
  n=10000    VM       82.3 ns/op   native     2032.8 ns/op   (0.04x)
  n=100000   VM       79.4 ns/op   native    20713.2 ns/op   (0.00x)

S5. str: concat in a loop, split, join
  n=1000     VM      140.6 ns/op   native      243.8 ns/op   (0.58x)
  n=10000    VM      399.6 ns/op   native     1811.1 ns/op   (0.22x)

---- floor-amortized (per-kernel compute, engine floor divided out) ----

A1. integer hash (100-step LCG x repeat)  (8 spins x 3000 kernels, floor amortized)
  bytecode VM :     3.862 us/kernel        258948 kernels/s
  native C    :     0.367 us/kernel       2724444 kernels/s
  C speedup   :  10.52x vs VM

A2. recursion (fibonacci x repeat)  (8 spins x 1000 kernels, floor amortized)
  bytecode VM :   105.673 us/kernel          9463 kernels/s
  native C    :     2.485 us/kernel        402338 kernels/s
  C speedup   :  42.52x vs VM

A3. float kernel (mandelbrot escape x repeat)  (8 spins x 3000 kernels, floor amortized)
  bytecode VM :     6.403 us/kernel        156171 kernels/s
  native C    :     0.228 us/kernel       4393030 kernels/s
  C speedup   :  28.13x vs VM

A4. list build+sum (50-element x repeat)  (8 spins x 2000 kernels, floor amortized)
  bytecode VM :     4.211 us/kernel        237499 kernels/s
  native C    :     0.206 us/kernel       4848121 kernels/s
  C speedup   :  20.41x vs VM

note: every run includes one single-core engine create/run/destroy (see benchmark 3).
      the VM amortises compilation across runs.
```

#### bench_multicore

```
bench_multicore: 32 logical CPUs, sweep up to 16 schedulers, scale 100%
---- paired: every scheduler shares the cluster sync pair ----
yield       n=1  32768 tasks x 20          0.7722 s     0.849 Mops/s  speedup  1.00x
yield       n=2  32768 tasks x 20          0.3904 s     1.679 Mops/s  speedup  1.98x
yield       n=4  32768 tasks x 20          0.2096 s     3.127 Mops/s  speedup  3.68x
yield       n=8  32768 tasks x 20          0.1054 s     6.220 Mops/s  speedup  7.33x
yield       n=16 32768 tasks x 20          0.0580 s    11.299 Mops/s  speedup 13.31x
spawn       n=1  1048575 nodes             0.4557 s     2.301 Mops/s  speedup  1.00x
spawn       n=2  1048575 nodes             0.2931 s     3.578 Mops/s  speedup  1.55x
spawn       n=4  1048575 nodes             0.1861 s     5.634 Mops/s  speedup  2.45x
spawn       n=8  1048575 nodes             0.1374 s     7.632 Mops/s  speedup  3.32x
spawn       n=16 1048575 nodes             0.1833 s     5.722 Mops/s  speedup  2.49x
pingpong    n=1  1 pair x 50000 rt         0.0164 s     6.109 Mops/s  speedup  1.00x  rt latency     327 ns (local mailbox, no bus)
pingpong    n=2  1 pair x 50000 rt         1.5272 s     0.065 Mops/s  speedup  0.01x  rt latency   30543 ns (via bus)
pingpong    n=4  2 pairs x 50000 rt        0.4076 s     0.491 Mops/s  speedup  0.08x  rt latency    8151 ns (via bus)
pingpong    n=8  4 pairs x 50000 rt        1.0109 s     0.396 Mops/s  speedup  0.06x  rt latency   20218 ns (via bus)
pingpong    n=16 8 pairs x 50000 rt        1.5784 s     0.507 Mops/s  speedup  0.08x  rt latency   31567 ns (via bus)
imbalance   n=1  200000 tasks, steal on    0.5174 s     0.387 Mops/s  speedup  1.00x
imbalance   n=2  200000 tasks, steal on    0.2232 s     0.896 Mops/s  speedup  2.32x  steal off 0.4202 s (on/off 1.88x)
imbalance   n=4  200000 tasks, steal on    0.1201 s     1.666 Mops/s  speedup  4.31x  steal off 0.4208 s (on/off 3.50x)
imbalance   n=8  200000 tasks, steal on    0.0747 s     2.679 Mops/s  speedup  6.93x  steal off 0.4192 s (on/off 5.62x)
imbalance   n=16 200000 tasks, steal on    0.1780 s     1.124 Mops/s  speedup  2.91x  steal off 0.4198 s (on/off 2.36x)
---- unpaired (/u): no sync pair, the velo driver's ordinary cores; an idle core parks passive in a termination group ----
yield/u     n=1  32768 tasks x 20          0.7300 s     0.898 Mops/s  speedup  1.00x  vs paired  1.06x  idled-out 0/1
yield/u     n=2  32768 tasks x 20          0.3660 s     1.791 Mops/s  speedup  1.99x  vs paired  1.07x  idled-out 0/2
yield/u     n=4  32768 tasks x 20          0.1853 s     3.537 Mops/s  speedup  3.94x  vs paired  1.13x  idled-out 0/4
yield/u     n=8  32768 tasks x 20          0.0956 s     6.853 Mops/s  speedup  7.63x  vs paired  1.10x  idled-out 0/8
yield/u     n=16 32768 tasks x 20          0.0486 s    13.476 Mops/s  speedup 15.01x  vs paired  1.19x  idled-out 0/16
spawn/u     n=1  1048575 nodes             0.3853 s     2.722 Mops/s  speedup  1.00x  vs paired  1.18x  idled-out 0/1
spawn/u     n=2  1048575 nodes             0.2707 s     3.873 Mops/s  speedup  1.42x  vs paired  1.08x  idled-out 0/2
spawn/u     n=4  1048575 nodes             0.1788 s     5.863 Mops/s  speedup  2.15x  vs paired  1.04x  idled-out 0/4
spawn/u     n=8  1048575 nodes             0.1326 s     7.910 Mops/s  speedup  2.91x  vs paired  1.04x  idled-out 0/8
spawn/u     n=16 1048575 nodes             0.0748 s    14.023 Mops/s  speedup  5.15x  vs paired  2.45x  idled-out 0/16
pingpong/u  n=1  1 pair x 50000 rt         0.0083 s    11.980 Mops/s  speedup  1.00x  vs paired  1.96x  rt latency     167 ns (local mailbox, no bus)
pingpong/u  n=2  1 pair x 50000 rt         1.7375 s     0.058 Mops/s  speedup  0.00x  vs paired  0.88x  rt latency   34751 ns (via bus)
pingpong/u  n=4  2 pairs x 50000 rt        0.1999 s     1.000 Mops/s  speedup  0.08x  vs paired  2.04x  rt latency    3998 ns (via bus)
pingpong/u  n=8  4 pairs x 50000 rt        0.6202 s     0.645 Mops/s  speedup  0.05x  vs paired  1.63x  rt latency   12405 ns (via bus)
pingpong/u  n=16 8 pairs x 50000 rt        1.0298 s     0.777 Mops/s  speedup  0.06x  vs paired  1.53x  rt latency   20596 ns (via bus)
imbalance/u n=1  200000 tasks, steal on    0.5300 s     0.377 Mops/s  speedup  1.00x  vs paired  0.98x
imbalance/u n=2  200000 tasks, steal on    0.2146 s     0.932 Mops/s  speedup  2.47x  vs paired  1.04x  steal off 0.4208 s (on/off 1.96x) idled-out 0/2
imbalance/u n=4  200000 tasks, steal on    0.1192 s     1.678 Mops/s  speedup  4.45x  vs paired  1.01x  steal off 0.4199 s (on/off 3.52x) idled-out 0/4
imbalance/u n=8  200000 tasks, steal on    0.0728 s     2.749 Mops/s  speedup  7.28x  vs paired  1.03x  steal off 0.4221 s (on/off 5.80x) idled-out 0/8
imbalance/u n=16 200000 tasks, steal on    0.1831 s     1.092 Mops/s  speedup  2.89x  vs paired  0.97x  steal off 0.4192 s (on/off 2.29x) idled-out 0/16
bench_multicore: all results verified
```

#### bench_ptrie

```
ptrie benchmark (WIDTH=5)  N=500000 keys  M=1000000 churn ops
------------------------------------------------------------
insert  :   155.4 ns/op        6.43 M/s   (with GC)   ~55 live bytes/key
find hit :    60.9 ns/find     16.42 M/s
find miss:    30.2 ns/find     33.14 M/s
replace :   220.1 ns/op        4.54 M/s   (with GC; reclaim is 64.7 ns/op of that)
reclaim : 16568.0 ns/call    over 3907 calls, steady pending ~1472 nodes
insert  :   281.4 ns/op        3.55 M/s   (compute only, no GC)
------------------------------------------------------------
allocation traffic (malloc+free of 48-byte node blocks):
  2 pairs/op :    11.5 ns/op
  4 pairs/op :     9.0 ns/op
  6 pairs/op :    13.5 ns/op
  8 pairs/op :    17.9 ns/op
  (a build/replace path-copies ~5 nodes for N=500000; compare to replace ns/op above)
------------------------------------------------------------
interpretation (is Phase 4 warranted?):
  - reclamation is 29% of write cost (freeing scattered nodes);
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
literal-run, group 0 only                   10.28    1000000
alternation*, group 0 only                   8.54    1000000
class+digits, group 0 only                  10.78     999999
non-quantified groups                       26.37    1000000
quantified group (ab)+                      11.63    1000000
quantified group (\d+)(,\d+)*               16.59    1000000
nested quantified ((a|b)c)*                 16.61    1000000
scanner (3 rules)                           11.95    1000000
```

#### bench_task_park

```
park/wake cycles : 200000
total            : 0.0187 s
per cycle        : 93.5 ns
```

#### Delta vs 0.1.0

##### bench_collections

(no baseline raw output in 0.1.0)

##### bench_lang_eval

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| #. straight-line arithmetic (# statements/run, no loop/call) | bytecode VM : # us/run # runs/s # stmts/s | 1 | 267.13 | 256.07 | -4.1% |
| #. straight-line arithmetic (# statements/run, no loop/call) | (compile once: # us) | 1 | 86.0 | 75.1 | -12.7% |
| #. straight-line arithmetic (# statements/run, no loop/call) | native C : # us/run # runs/s # stmts/s | 1 | 246.71 | 243.64 | -1.2% |
| #. straight-line arithmetic (# statements/run, no loop/call) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 1.08 | 1.05 | -2.8% |
| #. compute (nested loop L=# => # iters/run, sq() call each)  | bytecode VM : # us/run # runs/s # iters/s | 1 | 586.73 | 595.30 | +1.5% |
| #. compute (nested loop L=# => # iters/run, sq() call each)  | (compile once: # us) | 1 | 27.6 | 36.0 | +30.4% |
| #. compute (nested loop L=# => # iters/run, sq() call each)  | native C : # us/run # runs/s # iters/s | 1 | 250.42 | 255.22 | +1.9% |
| #. compute (nested loop L=# => # iters/run, sq() call each)  | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 2.34 | 2.33 | -0.4% |
| #. run rate (trivial task: return #) -- per-run setup floor  | bytecode VM : # us/run # runs/s | 1 | 248.67 | 247.51 | -0.5% |
| #. run rate (trivial task: return #) -- per-run setup floor  | (compile once: # us) | 1 | 6.5 | 5.4 | -16.9% |
| #. run rate (trivial task: return #) -- per-run setup floor  | native C : # us/run # runs/s | 1 | 247.21 | 246.65 | -0.2% |
| #. run rate (trivial task: return #) -- per-run setup floor  | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 1.01 | 1.00 | -1.0% |
| #. spawn/join (# children/run; cooperative, single core) (#  | bytecode VM : # us/run # runs/s # completions/s | 1 | 250.09 | 250.12 | +0.0% |
| #. spawn/join (# children/run; cooperative, single core) (#  | (compile once: # us) | 1 | 11.2 | 15.8 | +41.1% |
| #. spawn/join (# children/run; cooperative, single core) (#  | native C : # us/run # runs/s # completions/s | 1 | 250.05 | 250.26 | +0.1% |
| #. spawn/join (# children/run; cooperative, single core) (#  | C speedup : #x vs VM (compile+link: # ms, -O#) | 2 | 79 | 87 | +10.1% |
| #. ackermann ack(#,#) (recursion + if) (# runs) | bytecode VM : # us/run # runs/s | 1 | 1544.37 | 1587.15 | +2.8% |
| #. ackermann ack(#,#) (recursion + if) (# runs) | (compile once: # us) | 1 | 16.2 | 13.9 | -14.2% |
| #. ackermann ack(#,#) (recursion + if) (# runs) | native C : # us/run # runs/s | 1 | 249.92 | 252.82 | +1.2% |
| #. ackermann ack(#,#) (recursion + if) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 6.18 | 6.28 | +1.6% |
| #. bubblesort (mutable list, n=#) (# runs) | bytecode VM : # us/run # runs/s | 1 | 710.67 | 722.24 | +1.6% |
| #. bubblesort (mutable list, n=#) (# runs) | (compile once: # us) | 1 | 18.7 | 33.4 | +78.6% |
| #. bubblesort (mutable list, n=#) (# runs) | native C : # us/run # runs/s | 1 | 250.96 | 250.48 | -0.2% |
| #. bubblesort (mutable list, n=#) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 2.83 | 2.88 | +1.8% |
| #. mandelbrot (float kernel, #x#) (# runs) | bytecode VM : # us/run # runs/s | 1 | 2511.45 | 2629.08 | +4.7% |
| #. mandelbrot (float kernel, #x#) (# runs) | (compile once: # us) | 1 | 19.1 | 61.1 | +219.9% |
| #. mandelbrot (float kernel, #x#) (# runs) | native C : # us/run # runs/s | 1 | 284.36 | 291.33 | +2.5% |
| #. mandelbrot (float kernel, #x#) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 8.83 | 9.02 | +2.2% |
| #. n-queens (recursion + list mutation, n=#) (# runs) | bytecode VM : # us/run # runs/s | 1 | 15593.71 | 17375.40 | +11.4% |
| #. n-queens (recursion + list mutation, n=#) (# runs) | (compile once: # us) | 1 | 25.5 | 47.9 | +87.8% |
| #. n-queens (recursion + list mutation, n=#) (# runs) | native C : # us/run # runs/s | 1 | 882.72 | 796.91 | -9.7% |
| #. n-queens (recursion + list mutation, n=#) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 17.67 | 21.80 | +23.4% |
| #. binary trees (struct alloc, depth #) (# runs) | bytecode VM : # us/run # runs/s | 1 | 1274.13 | 1223.29 | -4.0% |
| #. binary trees (struct alloc, depth #) (# runs) | (compile once: # us) | 1 | 17.3 | 11.1 | -35.8% |
| #. binary trees (struct alloc, depth #) (# runs) | native C : # us/run # runs/s | 1 | 267.01 | 267.47 | +0.2% |
| #. binary trees (struct alloc, depth #) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 4.77 | 4.57 | -4.2% |
| #. comprehensions (list/set/dict comp over range(#)) (# runs | bytecode VM : # us/run # runs/s | 1 | 281.79 | 286.28 | +1.6% |
| #. comprehensions (list/set/dict comp over range(#)) (# runs | (compile once: # us) | 1 | 13.3 | 29.0 | +118.0% |
| #. comprehensions (list/set/dict comp over range(#)) (# runs | native C : # us/run # runs/s | 1 | 253.91 | 251.51 | -0.9% |
| #. comprehensions (list/set/dict comp over range(#)) (# runs | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 1.11 | 1.14 | +2.7% |
| #. list ops (append/index read+write/len, n=#) (# runs) | bytecode VM : # us/run # runs/s | 1 | 585.18 | 630.41 | +7.7% |
| #. list ops (append/index read+write/len, n=#) (# runs) | (compile once: # us) | 1 | 15.1 | 43.4 | +187.4% |
| #. list ops (append/index read+write/len, n=#) (# runs) | native C : # us/run # runs/s | 1 | 251.72 | 251.64 | -0.0% |
| #. list ops (append/index read+write/len, n=#) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 2.32 | 2.51 | +8.2% |
| #. dict ops (insert + lookup, n=#, hashed) (# runs) | bytecode VM : # us/run # runs/s | 1 | 279.23 | 282.60 | +1.2% |
| #. dict ops (insert + lookup, n=#, hashed) (# runs) | (compile once: # us) | 1 | 12.0 | 13.4 | +11.7% |
| #. dict ops (insert + lookup, n=#, hashed) (# runs) | native C : # us/run # runs/s | 1 | 287.69 | 253.61 | -11.8% |
| #. dict ops (insert + lookup, n=#, hashed) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 0.97 | 1.11 | +14.4% |
| #. set ops (add + in, n=#, hashed) (# runs) | bytecode VM : # us/run # runs/s | 1 | 301.89 | 293.05 | -2.9% |
| #. set ops (add + in, n=#, hashed) (# runs) | (compile once: # us) | 1 | 15.5 | 36.5 | +135.5% |
| #. set ops (add + in, n=#, hashed) (# runs) | native C : # us/run # runs/s | 1 | 304.19 | 252.80 | -16.9% |
| #. set ops (add + in, n=#, hashed) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 0.99 | 1.16 | +17.2% |
| #. pattern matching (sum dispatch + literal/or/guard, #x) (# | bytecode VM : # us/run # runs/s | 1 | 657.67 | 599.45 | -8.9% |
| #. pattern matching (sum dispatch + literal/or/guard, #x) (# | (compile once: # us) | 1 | 14.4 | 28.7 | +99.3% |
| #. pattern matching (sum dispatch + literal/or/guard, #x) (# | native C : # us/run # runs/s | 1 | 250.55 | 250.81 | +0.1% |
| #. pattern matching (sum dispatch + literal/or/guard, #x) (# | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 2.62 | 2.39 | -8.8% |
| #. strings (concat/str/len/startswith/upper, #x) (# runs) | bytecode VM : # us/run # runs/s | 1 | 421.15 | 359.85 | -14.6% |
| #. strings (concat/str/len/startswith/upper, #x) (# runs) | (compile once: # us) | 1 | 6.0 | 42.0 | +600.0% |
| #. strings (concat/str/len/startswith/upper, #x) (# runs) | native C : # us/run # runs/s | 1 | 256.14 | 257.92 | +0.7% |
| #. strings (concat/str/len/startswith/upper, #x) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 1.64 | 1.40 | -14.6% |
| #. HTTP server throughput (# sequential GET / requests) (# r | bytecode VM : # us/run # runs/s # req/s | 1 | 22273.34 | 1910.54 | -91.4% |
| #. HTTP server throughput (# sequential GET / requests) (# r | (compile once: # us) | 1 | 137.4 | 2263.4 | +1547.3% |
| #. HTTP server throughput (# sequential GET / requests) (# r | native C : # us/run # runs/s # req/s | 1 | 21534.32 | 1051.03 | -95.1% |
| #. HTTP server throughput (# sequential GET / requests) (# r | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 1.03 | 1.82 | +76.7% |
| #. HTTPS/TLS round trip (# fresh handshakes + echo) (# runs) | bytecode VM : # us/run # runs/s # handshake+roundtrip/s | 1 | 18560.39 | 17588.38 | -5.2% |
| #. HTTPS/TLS round trip (# fresh handshakes + echo) (# runs) | (compile once: # us) | 1 | 106.1 | 87.6 | -17.4% |
| #. HTTPS/TLS round trip (# fresh handshakes + echo) (# runs) | native C : # us/run # runs/s # handshake+roundtrip/s | 1 | 18152.99 | 17531.00 | -3.4% |
| #. HTTPS/TLS round trip (# fresh handshakes + echo) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 1.02 | 1.00 | -2.0% |
| #. text classifier: train (logistic regression, # epochs) (# | bytecode VM : # us/run # runs/s # epoch/s | 1 | 22894.66 | 20554.49 | -10.2% |
| #. text classifier: train (logistic regression, # epochs) (# | (compile once: # us) | 1 | 1166.7 | 4081.3 | +249.8% |
| #. text classifier: train (logistic regression, # epochs) (# | native C : # us/run # runs/s # epoch/s | 1 | 14901.81 | 13966.69 | -6.3% |
| #. text classifier: train (logistic regression, # epochs) (# | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 1.54 | 1.47 | -4.5% |
| #. text classifier: predict (single-message batches, #x) (#  | bytecode VM : # us/run # runs/s # prediction/s | 1 | 25194.95 | 22463.41 | -10.8% |
| #. text classifier: predict (single-message batches, #x) (#  | (compile once: # us) | 1 | 1182.0 | 4203.4 | +255.6% |
| #. text classifier: predict (single-message batches, #x) (#  | native C : # us/run # runs/s # prediction/s | 1 | 15151.67 | 14648.41 | -3.3% |
| #. text classifier: predict (single-message batches, #x) (#  | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 1.66 | 1.53 | -7.8% |
| #. JSON parse (fixed document, #x) (# runs) | bytecode VM : # us/run # runs/s # parse/s | 1 | 14943.71 | 14384.03 | -3.7% |
| #. JSON parse (fixed document, #x) (# runs) | (compile once: # us) | 1 | 143.7 | 274.3 | +90.9% |
| #. JSON parse (fixed document, #x) (# runs) | native C : # us/run # runs/s # parse/s | 1 | 1406.48 | 1433.80 | +1.9% |
| #. JSON parse (fixed document, #x) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 10.62 | 10.03 | -5.6% |
| #. tensor matmul #x# F# (pure-C kernel) (# runs) | bytecode VM : # us/run # runs/s | 1 | 908.36 | 946.85 | +4.2% |
| #. tensor matmul #x# F# (pure-C kernel) (# runs) | (compile once: # us) | 1 | 18.5 | 45.1 | +143.8% |
| #. tensor matmul #x# F# (pure-C kernel) (# runs) | native C : # us/run # runs/s | 1 | 698.75 | 709.63 | +1.6% |
| #. tensor matmul #x# F# (pure-C kernel) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 1.30 | 1.33 | +2.3% |
| #. tensor matmul #x# F# (CBLAS-accelerated kernel) (# runs) | bytecode VM : # us/run # runs/s | 1 | 769.36 | 806.78 | +4.9% |
| #. tensor matmul #x# F# (CBLAS-accelerated kernel) (# runs) | (compile once: # us) | 1 | 27.7 | 47.6 | +71.8% |
| #. tensor matmul #x# F# (CBLAS-accelerated kernel) (# runs) | native C : # us/run # runs/s | 1 | 253.60 | 252.22 | -0.5% |
| #. tensor matmul #x# F# (CBLAS-accelerated kernel) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 3.03 | 3.20 | +5.6% |
| A#. integer hash (#-step LCG x repeat) (# spins x # kernels, | bytecode VM : # us/kernel # kernels/s | 1 | 3.322 | 3.862 | +16.3% |
| A#. integer hash (#-step LCG x repeat) (# spins x # kernels, | native C : # us/kernel # kernels/s | 1 | 0.334 | 0.367 | +9.9% |
| A#. integer hash (#-step LCG x repeat) (# spins x # kernels, | C speedup : #x vs VM | 1 | 9.94 | 10.52 | +5.8% |
| A#. recursion (fibonacci x repeat) (# spins x # kernels, flo | bytecode VM : # us/kernel # kernels/s | 1 | 99.563 | 105.673 | +6.1% |
| A#. recursion (fibonacci x repeat) (# spins x # kernels, flo | native C : # us/kernel # kernels/s | 1 | 1.452 | 2.485 | +71.1% |
| A#. recursion (fibonacci x repeat) (# spins x # kernels, flo | C speedup : #x vs VM | 1 | 68.59 | 42.52 | -38.0% |
| A#. float kernel (mandelbrot escape x repeat) (# spins x # k | bytecode VM : # us/kernel # kernels/s | 1 | 5.975 | 6.403 | +7.2% |
| A#. float kernel (mandelbrot escape x repeat) (# spins x # k | native C : # us/kernel # kernels/s | 1 | 0.221 | 0.228 | +3.2% |
| A#. float kernel (mandelbrot escape x repeat) (# spins x # k | C speedup : #x vs VM | 1 | 27.03 | 28.13 | +4.1% |
| A#. list build+sum (#-element x repeat) (# spins x # kernels | bytecode VM : # us/kernel # kernels/s | 1 | 4.106 | 4.211 | +2.6% |
| A#. list build+sum (#-element x repeat) (# spins x # kernels | native C : # us/kernel # kernels/s | 1 | 0.298 | 0.206 | -30.9% |
| A#. list build+sum (#-element x repeat) (# spins x # kernels | C speedup : #x vs VM | 1 | 13.79 | 20.41 | +48.0% |

127 line(s) paired (27 unchanged and omitted; a row shows the FIRST number that differs on its line), 66 current line(s) with no baseline partner.

##### bench_multicore

(no baseline raw output in 0.1.0)

##### bench_ptrie

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| insert : # ns/op # M/s (with GC) ~# live bytes/key | insert : # ns/op # M/s (with GC) ~# live bytes/key | 1 | 153.8 | 155.4 | +1.0% |
| find hit : # ns/find # M/s | find hit : # ns/find # M/s | 1 | 60.5 | 60.9 | +0.7% |
| find miss: # ns/find # M/s | find miss: # ns/find # M/s | 1 | 29.4 | 30.2 | +2.7% |
| replace : # ns/op # M/s (with GC; reclaim is # ns/op of that | replace : # ns/op # M/s (with GC; reclaim is # ns/op of that) | 1 | 235.7 | 220.1 | -6.6% |
| reclaim : # ns/call over # calls, steady pending ~# nodes | reclaim : # ns/call over # calls, steady pending ~# nodes | 1 | 16450.4 | 16568.0 | +0.7% |
| insert : # ns/op # M/s (compute only, no GC) | insert : # ns/op # M/s (compute only, no GC) | 1 | 282.9 | 281.4 | -0.5% |
| allocation traffic (malloc+free of #-byte node blocks): | # pairs/op : # ns/op | 2 | 11.0 | 11.5 | +4.5% |
| allocation traffic (malloc+free of #-byte node blocks): | # pairs/op : # ns/op | 2 | 9.2 | 9.0 | -2.2% |
| allocation traffic (malloc+free of #-byte node blocks): | # pairs/op : # ns/op | 2 | 13.8 | 13.5 | -2.2% |
| allocation traffic (malloc+free of #-byte node blocks): | # pairs/op : # ns/op | 2 | 18.0 | 17.9 | -0.6% |
| interpretation (is Phase # warranted?): | - reclamation is #% of write cost (freeing scattered nodes); | 1 | 27 | 29 | +7.4% |

17 line(s) paired (6 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

##### bench_regex

(no baseline raw output in 0.1.0)

##### bench_task_park

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| total : # s | total : # s | 1 | 0.0181 | 0.0187 | +3.3% |
| per cycle : # ns | per cycle : # ns | 1 | 90.7 | 93.5 | +3.1% |

3 line(s) paired (1 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

#### How to reproduce

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build build-rel -j8
tools/bench_report.sh --build-dir build-rel --out docs/reports/0.1.1/bench
```

Every bench binary above was run under `tools/memcap.sh`'s cage (8 GiB / 600s by default -- VELO_BENCH_REPORT_MEM_KB / VELO_BENCH_REPORT_TIMEOUT_S override it), matching this repo's "cage anything that runs generated or known-broken code" rule (bench_lang_eval compiles AND runs ~23 embedded domain.velo programs, both interpreted and natively-compiled).

## memory

Status: ok, 334s.

Full output: [`memory-20261013T212602Z.md`](memory-20261013T212602Z.md)

| Field | Value |
|---|---|
| Per-run cage | 4194304 KB RSS cap (cgroup MemoryMax), 60s clock |
| Live at exit | LSan, ASan build build-asan |
| Delta baseline | none (no earlier memory report) |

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
| ack | 10352 | 1956 | 2032/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 61; native exit 61 |
| align | 10448 | 1960 | 64/131072 | 112/132096 | struct 3, future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 78; native exit 78 |
| args_echo | - | - | - | - | - | - | - | - | - | skipped: main takes arguments |
| arithmetic | 10360 | 1952 | 64/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | n/a / n/a |  |
| array | 10344 | 1972 | 416/65536 | 1360/65536 | array 7, range 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 18; native exit 18 |
| array_cross_container | 10472 | 1956 | 592/196864 | 608/133120 | list 1, array 4, struct 2, string 2, dict 1, future 8 | 0 / 0 | 0.01 | 0.00 | n/a / n/a | VM exit 205; native exit 205 |
| array_cross_region | 10440 | 1976 | 192/131072 | 576/131584 | array 4, struct 1, future 4 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 194; native exit 194 |
| array_iteration | 10412 | 1968 | 192/65536 | 592/65536 | array 3 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 20; native exit 20 |
| async_await_loop | 10396 | 1956 | 128/131072 | 0/0 | future 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM crashed; native crashed |
| async_await_reread | 10264 | 1956 | 64/131072 | 0/0 | future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 63; native exit 63 |
| async_await_scalar | 10096 | 1960 | 80/131072 | 0/0 | future 2 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 47; native exit 47 |
| async_await_string | 10380 | 1960 | 48/131072 | 48/131584 | string 2, future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 12; native exit 12 |
| async_bare_container | 10344 | 1964 | 160/132096 | 208/132096 | string 4, dict 1, set 1, future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 33; native exit 33 |
| async_bare_list | 10340 | 1956 | 64/131072 | 144/66560 | list 2, string 4, future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 7; native exit 7 |
| async_bare_struct_containers | 10388 | 1956 | 192/131584 | 416/131584 | list 1, struct 5, string 2, dict 1, future 2 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 24; native exit 24 |
| async_file | 10472 | 1968 | 256/65536 | 288/65536 | list 1, string 9 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 3; native exit 3 |
| async_grandchild_byref_arg | 10344 | 1956 | 48/196608 | 128/66048 | list 1, future 1 | 0 / 0 | 0.01 | 0.00 | n/a / n/a | VM exit 7; native exit 7 |
| async_grandchildren | 10368 | 1956 | 32/262144 | 0/0 | future 1 | 0 / 0 | 0.01 | 0.00 | n/a / n/a | VM exit 4; native exit 4 |
| async_guard | 10260 | 1956 | 224/65536 | 88/65536 | list 1, struct 1 | 0 / 0 | 0.01 | 0.00 | n/a / n/a | VM exit 22; native exit 22 |
| async_match_collection | 10380 | 1956 | 272/65792 | 240/65536 | list 1, string 4, dict 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 27; native exit 27 |
| async_math | 10336 | 2512 | 96/65536 | 0/0 | range 1 | 0 / 0 | 0.01 | 0.00 | n/a / n/a | VM exit 30; native exit 30 |
| async_method | 10404 | 1956 | 48/65536 | 8/66048 | struct 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a |  |
| async_nested_domains | 10428 | 1960 | 112/262144 | 0/0 | future 3 | 0 / 0 | 0.01 | 0.00 | n/a / n/a | VM exit 112; native exit 112 |
| async_range | 10316 | 1948 | 112/65536 | 0/0 | range 2 | 0 / 0 | 0.01 | 0.00 | n/a / n/a | VM exit 39; native exit 39 |
| async_struct | 10284 | 1956 | 96/65536 | 16/65536 | struct 1, range 1 | 0 / 0 | 0.01 | 0.00 | n/a / n/a | VM exit 50; native exit 50 |
| async_struct_boundary | 10376 | 1960 | 48/131072 | 16/132096 | struct 2, future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 100; native exit 100 |
| async_struct_container | 10328 | 1964 | 160/132096 | 352/66048 | struct 1, string 4, dict 1, set 1, future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 33; native exit 33 |
| async_struct_dict | 10408 | 1952 | 160/131584 | 432/131584 | struct 3, string 4, dict 1, future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 10; native exit 10 |
| async_struct_graph | 10248 | 1964 | 128/131072 | 272/66048 | struct 3, future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 12; native exit 12 |
| async_struct_list | 10372 | 1960 | 48/131072 | 240/66048 | list 2, struct 1, string 2, future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 8; native exit 8 |
| async_struct_str | 10412 | 1960 | 48/131072 | 48/132096 | struct 2, string 2, future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 9; native exit 9 |
| async_struct_tree | 10360 | 1964 | 112/131072 | 512/66048 | list 4, struct 4, future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 16; native exit 16 |
| async_tally | 10356 | 1956 | 160/65792 | 320/65536 | string 14, dict 1, range 1 | 0 / 0 | 0.01 | 0.00 | n/a / n/a | VM exit 6; native exit 6 |
| autograd_basic | 20692 | 1972 | 4464/65536 | 960/65536 | list 213, array 3, struct 164, string 338, range 1 | 0 / 0 | 0.02 | 0.00 | n/a / n/a |  |
| axis_reductions | 10304 | 1980 | 480/65536 | 4240/65536 | array 7, string 104 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 39; native exit 39 |
| binary_trees | 10388 | 1956 | 176/65536 | 8176/65536 | struct 511 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 255; native exit 255 |
| bits | 10500 | 1952 | 32/65536 | 304/65536 | string 19 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 8; native exit 8 |
| booleans | 10060 | 1956 | 48/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 1; native exit 1 |
| bubblesort | 10396 | 1956 | 240/65536 | 1040/65536 | list 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 93; native exit 93 |
| bytes_basics | 10492 | 1960 | 160/65536 | 416/65536 | list 1, struct 2, string 11 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| chan_bounded | 10340 | 1960 | 128/196608 | 0/0 | future 2 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| chan_close | 10348 | 1956 | 112/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 3; native exit 3 |
| chan_domain_match | 10356 | 1956 | 112/131072 | 16/65536 | string 1, future 2 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| chan_forwarder | 10376 | 1960 | 160/196608 | 32/67072 | string 1, future 2 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 9; native exit 9 |
| chan_owner_backpressure | 10500 | 1952 | 128/131072 | 0/0 | future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 10; native exit 10 |
| chan_owner_feeds | 10416 | 1960 | 128/131072 | 0/0 | future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| chan_owner_recv | 10416 | 1956 | 64/196608 | 0/0 | future 2 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| chan_producer_branches | 10356 | 1956 | 128/196608 | 0/0 | future 2 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 22; native exit 22 |
| chan_recv_byref | 10236 | 1956 | 48/196608 | 32/66048 | string 1, future 2 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 11; native exit 11 |
| chan_sync_helper | 10424 | 1952 | 128/131072 | 0/0 | future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| chan_two_consumers | 10364 | 1960 | 128/327680 | 0/0 | future 4 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 100; native exit 100 |
| channels | 10344 | 1960 | 128/327680 | 0/0 | future 4 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 6; native exit 6 |
| char_result | 10428 | 1956 | 16/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 228; native exit 228 |
| classifier_serve | - | - | - | - | - | - | - | - | - | skipped: main takes arguments |
| classifier_train | - | - | - | - | - | - | - | - | - | skipped: main takes arguments |
| closures | 10340 | 1956 | 96/65536 | 96/65536 | string 4, closure 5 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| command_args | 10272 | 1956 | 176/65536 | 464/65536 | list 4, string 12 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 7; native exit 7 |
| command_dispatch | 10260 | 1952 | 48/65536 | 48/65536 | string 3 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 200; native exit 200 |
| compile_reflection | 10416 | 1956 | 64/65536 | 24/65536 | struct 2 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| comprehension_iterables | 10360 | 1956 | 272/66304 | 770/65536 | list 2, string 11, dict 1, set 2 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 31; native exit 31 |
| comprehensions | 10408 | 1896 | 352/66304 | 736/65536 | list 1, dict 1, set 1, range 3 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM crashed; native crashed |
| concurrency | 10260 | 1956 | 16/196608 | 0/0 | future 2 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| const_generics | 10316 | 1956 | 64/65536 | 96/65536 | list 1, string 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 8; native exit 8 |
| const_tables | 10396 | 1960 | 256/66560 | 1032/65536 | list 2, string 26, dict 3, set 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 30; native exit 30 |
| control_flow | 10056 | 1952 | 112/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 120; native exit 120 |
| coop_for | 10236 | 1956 | 96/65536 | 0/0 | range 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 68; native exit 68 |
| coop_for_list | 10356 | 1956 | 144/65536 | 32784/65536 | list 1, range 1 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM crashed; native crashed |
| coop_index_scan | 10352 | 1956 | 112/65536 | 80/65536 | list 1, range 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 100; native exit 100 |
| coop_loop | 10428 | 1952 | 96/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 68; native exit 68 |
| coop_scan | 10376 | 1956 | 112/65536 | 34/65536 | string 2 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 13; native exit 13 |
| coop_search | 10380 | 1956 | 96/65536 | 0/0 | range 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| coop_set | 10008 | 1956 | 128/65792 | 176/65536 | set 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 100; native exit 100 |
| copy_on_write | 10196 | 1960 | 48/131072 | 72/131584 | list 1, future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 7; native exit 7 |
| dataflow | 10448 | 1956 | 64/196608 | 0/0 | future 2 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 60; native exit 60 |
| datasets_demo | 11776 | 2024 | 624/65536 | 192/65536 | list 2, struct 1, string 3 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 3; native exit 3 |
| datetime | 11056 | 1996 | 416/65536 | 352/65536 | struct 3, string 6 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 210; native exit 210 |
| default_args | 10524 | 1956 | 160/65536 | 800/65536 | string 35, range 3 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 54; native exit 54 |
| deferred_gate | 10412 | 1956 | 48/196608 | 16/131072 | string 1, future 2 | 0 / 0 | 0.01 | 0.01 | n/a / n/a |  |
| derive | 10408 | 1960 | 80/131072 | 520/65536 | struct 10, string 9 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| derive_iter | 10396 | 1916 | 608/67072 | 3200/65536 | list 15, struct 20, set 5 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| derive_name | 10364 | 1956 | 32/65536 | 240/65536 | string 13 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 10; native exit 10 |
| dict_compare | 10336 | 1960 | 160/66816 | 1088/65536 | string 18, dict 5 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| dict_int_match | 10460 | 1956 | 160/65792 | 224/65536 | dict 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| dict_int_mutate | 10284 | 1892 | 160/65792 | 224/65536 | dict 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 21; native exit 21 |
| dicts | 10348 | 1956 | 160/65792 | 208/65536 | string 7, dict 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 19; native exit 19 |
| domain_deadline | 10332 | 1956 | 48/196608 | 0/0 | future 2 | 0 / 0 | 0.05 | 0.05 | n/a / n/a | VM exit 7; native exit 7 |
| domain_escape_error | 10168 | 1972 | 128/196608 | 112/131072 | struct 1, string 2, future 1 | 0 / 0 | 0.20 | 0.20 | n/a / n/a | VM exit 3; native exit 3 |
| domain_in_loop | 10260 | 1956 | 112/131072 | 0/0 | range 1, future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| domain_sleep | 10428 | 1956 | 48/131072 | 0/0 | future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 9; native exit 9 |
| dotted | 10640 | 2252 | 32/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 11; native exit 11 |
| double_buffer | 10336 | 1960 | 144/196608 | 128/131072 | string 5, future 2 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 60; native exit 60 |
| echo_server | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| elementwise_kernels | 14012 | 2796 | 6496/65536 | 3536/65536 | list 60, array 9, struct 32, string 34, range 2 | 0 / 0 | 0.01 | 0.00 | n/a / n/a |  |
| entry_fallible_str_faults | 10392 | 1956 | 32/131072 | 112/65536 | list 1, struct 1, string 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 1; native exit 1 |
| entry_none_result | 10440 | 1956 | 16/65536 | 16/65536 | string 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a |  |
| enum_main | 10220 | 1948 | 32/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 2; native exit 2 |
| enums | 10248 | 1948 | 32/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 2; native exit 2 |
| errors | 10448 | 1960 | 272/65536 | 80/65536 | struct 2, string 3 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 106; native exit 106 |
| escape_join | 10408 | 1956 | 112/262144 | 72/131072 | struct 1, string 1, future 2 | 0 / 0 | 0.01 | 0.00 | n/a / n/a | VM exit 7; native exit 7 |
| expr_tree | 10676 | 1960 | 496/65536 | 352/65536 | list 2, struct 6, string 2 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 9; native exit 9 |
| extern_bool | 10344 | 1956 | 32/65536 | 64/65536 | string 4 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 1; native exit 1 |
| extern_out | 10400 | 2520 | 96/65536 | 16/65536 | list 2, string 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 192; native exit 192 |
| extern_view | 10500 | 1956 | 16/65536 | 96/65536 | string 3 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 127; native exit 127 |
| fallible_generator | 10000 | 1960 | 304/196608 | 192/65536 | list 1, struct 1, range 3 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 23; native exit 23 |
| fallible_tuple | 10404 | 1972 | 336/131072 | 128/132096 | list 2, struct 3, string 8, future 2 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 117; native exit 117 |
| fanout | 10232 | 1956 | 128/131072 | 0/0 | range 1, future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 29; native exit 29 |
| fanout_list | 10128 | 1956 | 144/131072 | 72/65536 | list 1, future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 120; native exit 120 |
| field_defaults | 10396 | 1956 | 64/65536 | 136/65536 | struct 3, string 3 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 160; native exit 160 |
| flags_enum | 10504 | 1944 | 48/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 37; native exit 37 |
| functions | 10408 | 1952 | 176/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 66; native exit 66 |
| gather_sum | 10240 | 1952 | 112/131072 | 0/0 | range 1, future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 29; native exit 29 |
| generator_tasks | 10260 | 1956 | 112/196608 | 144/65536 | list 1, range 2 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 34; native exit 34 |
| generic_struct_cross | 10472 | 1960 | 32/131072 | 8/132096 | struct 2, future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 30; native exit 30 |
| generic_struct_graph_cross | 10256 | 1964 | 64/131072 | 272/66048 | struct 4, string 1, future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 60; native exit 60 |
| generics | 10436 | 1952 | 48/65536 | 128/65536 | list 1, struct 3, string 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 65; native exit 65 |
| grad_descent | 21400 | 6840 | 4464/65536 | 191024/196608 | list 310, array 1009, struct 215, string 431, range 303 | 0 / 0 | 0.02 | 0.00 | n/a / n/a |  |
| http_counter | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| http_hello | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| http_parse | 16536 | 1956 | 1072/65536 | 3552/65536 | list 7, struct 9, string 97 | 0 / 0 | 0.02 | 0.00 | n/a / n/a | VM exit 15; native exit 15 |
| http_response | 16332 | 2032 | 640/65536 | 5904/65536 | list 10, struct 14, string 126 | 0 / 0 | 0.02 | 0.00 | n/a / n/a | VM exit 161; native exit 161 |
| http_routes | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| inline_await | 10332 | 1956 | 112/131072 | 0/0 | range 1, future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 30; native exit 30 |
| lambda_in_async | 10420 | 1960 | 160/131072 | 8/65536 | closure 2, future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 120; native exit 120 |
| linked_list | 10376 | 1956 | 80/65536 | 48/65536 | struct 3 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 60; native exit 60 |
| list_of_sums | 10260 | 1968 | 176/131072 | 400/66048 | list 1, struct 3, future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 59; native exit 59 |
| list_str_compare | 10404 | 1956 | 64/65536 | 592/65536 | list 3, string 18 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| lists | 10092 | 1956 | 128/65536 | 96/65536 | list 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 118; native exit 118 |
| macro_item | 12140 | 1956 | 96/65536 | 48/65536 | list 23, struct 12, string 10 | 0 / 0 | 0.01 | 0.00 | n/a / n/a | VM exit 34; native exit 34 |
| macro_procedural | 11984 | 1956 | 96/65536 | 240/65536 | list 2, struct 2, string 9 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 20; native exit 20 |
| macro_template | 10408 | 1952 | 80/65536 | 496/65536 | string 19 | 0 / 0 | 0.00 | 0.00 | n/a / n/a |  |
| mandelbrot | 10272 | 1956 | 336/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 174; native exit 174 |
| match_captures | 10432 | 1956 | 288/65536 | 160/65536 | list 1, struct 1, string 5 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 30; native exit 30 |
| match_park | 10416 | 1956 | 48/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| match_strings | 10316 | 1956 | 48/65536 | 320/65536 | string 20 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 14; native exit 14 |
| math | 10888 | 2516 | 48/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 11; native exit 11 |
| matmul | 10600 | 1980 | 416/65536 | 1840/65536 | array 7, string 37 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 164; native exit 164 |
| mixed_native | 10240 | 1956 | 128/65536 | 16/65536 | struct 1, range 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 10; native exit 10 |
| model_roundtrip | 12984 | 2220 | 1312/66048 | 6144/65536 | list 6, array 12, struct 4, string 115, dict 2 | 0 / 0 | 0.01 | 0.00 | n/a / n/a |  |
| multi_generic_struct_cross | 10364 | 1960 | 48/131072 | 40/132096 | struct 3, string 1, future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 32; native exit 32 |
| mutable_lists | 10364 | 1956 | 128/65536 | 128/65536 | list 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 171; native exit 171 |
| named_loop_async | 10356 | 1964 | 192/131072 | 32/131072 | string 2, range 2, future 2 | 0 / 0 | 0.00 | 0.00 | n/a / n/a |  |
| named_loop_sync | 10432 | 1968 | 288/65536 | 176/65536 | string 7, range 3 | 0 / 0 | 0.00 | 0.00 | n/a / n/a |  |
| nested_generics | 10416 | 1956 | 384/65792 | 528/65536 | list 5, struct 2, string 2, dict 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| nqueens | 10352 | 1956 | 816/65536 | 144/65536 | list 1 | 0 / 0 | 0.01 | 0.00 | n/a / n/a | VM exit 92; native exit 92 |
| one_liners | 10412 | 1888 | 144/65536 | 80/65536 | list 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 87; native exit 87 |
| operators | 10356 | 1952 | 96/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 6; native exit 6 |
| parallel_for_capture | 10440 | 1956 | 160/720896 | 496/65536 | array 2, range 3, future 10 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 165; native exit 165 |
| parallel_for_min | 10408 | 1896 | 128/720896 | 256/65536 | array 1, range 2, future 10 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 29; native exit 29 |
| parallel_for_nd | 10240 | 1960 | 208/262144 | 224/131072 | array 1, range 1, future 3 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 66; native exit 66 |
| paths | 11248 | 1984 | 480/131072 | 50152/65536 | list 1, struct 22, string 1338 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 3; native exit 3 |
| pattern_matching | 10512 | 1960 | 160/65792 | 224/65536 | list 1, struct 2, string 2, dict 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 30; native exit 30 |
| poll_loop | 10396 | 1952 | 96/65536 | 0/0 | range 1 | 0 / 0 | 0.01 | 0.01 | n/a / n/a | VM exit 45; native exit 45 |
| print | 10392 | 1972 | 160/131584 | 1552/65536 | list 5, struct 3, string 11, dict 1, set 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a |  |
| priority | 10380 | 1972 | 240/524288 | 32/131072 | string 2, future 9 | 0 / 0 | 0.01 | 0.00 | n/a / n/a | VM exit 13; native exit 13 |
| protocol_await_result | 10160 | 1956 | 48/131072 | 240/66048 | struct 1, future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 20; native exit 20 |
| protocol_in_async | 10232 | 1968 | 96/131072 | 32/65536 | struct 2, future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| protocol_list | 10364 | 1960 | 80/65536 | 128/65536 | list 1, struct 2 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 34; native exit 34 |
| protocol_select | 10352 | 1964 | 64/131072 | 240/66048 | struct 1, future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 12; native exit 12 |
| protocol_spawn_arg | 10308 | 1968 | 48/131072 | 240/66048 | struct 1, future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 36; native exit 36 |
| query_as_demo | 18884 | - | 1664/65536 | - | list 200, struct 127, string 763 | 0 / n/a | 0.02 | - | n/a / n/a | native cc-failed |
| random | 10760 | 1956 | 192/65536 | 8/65536 | struct 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 40; native exit 40 |
| range | 10396 | 1956 | 128/65536 | 0/0 | range 3 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM crashed; native crashed |
| raw_socket | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| read_input | 10388 | 1956 | 96/65536 | 128/65536 | list 1, string 3 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 3; native exit 3 |
| refine_narrow | 10412 | 1956 | 288/65536 | 352/65536 | list 3, struct 2, string 6 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 163; native exit 163 |
| refine_of | 10364 | 1956 | 336/65536 | 416/65536 | list 2, struct 7, string 9 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 172; native exit 172 |
| reflection | 10052 | 1952 | 48/65536 | 32/65536 | string 2 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 31; native exit 31 |
| regex | 10356 | 1956 | 128/65536 | 368/65536 | list 1, string 14 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 21; native exit 21 |
| secrets | 10916 | 1956 | 336/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| select | 10284 | 1956 | 80/196608 | 0/0 | future 2 | 0 / 0 | 0.05 | 0.05 | n/a / n/a | VM exit 200; native exit 200 |
| select_multi_byref | 10364 | 1960 | 80/196608 | 48/132096 | string 4, future 2 | 0 / 0 | 0.20 | 0.20 | n/a / n/a |  |
| select_multi_byref_loop | 10360 | 1956 | 80/262144 | 64/132608 | string 6, range 1, future 4 | 0 / 0 | 0.07 | 0.06 | n/a / n/a |  |
| select_typed_cases | 10388 | 1960 | 80/196608 | 80/66048 | string 3, future 2 | 0 / 0 | 0.03 | 0.03 | n/a / n/a | VM exit 27; native exit 27 |
| sets | 10352 | 1956 | 128/65792 | 176/65536 | set 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 14; native exit 14 |
| shapes | 10260 | 1956 | 48/65536 | 32/65536 | struct 2 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 37; native exit 37 |
| sizeof | 10380 | 1956 | 32/65536 | 16/65536 | struct 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 45; native exit 45 |
| socket_accept_if | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| socket_owner_child | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| socket_write_after_close | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| sort | 10400 | 1960 | 512/65536 | 2976/65536 | list 36 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 42; native exit 42 |
| sql_parse_demo | 11800 | 1948 | 848/65536 | 85336/131072 | list 13, struct 128, string 3390 | 0 / 0 | 0.00 | 0.00 | n/a / n/a |  |
| sqlite3 | 12092 | 3836 | 240/65536 | 240/65536 | list 7, string 9 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 244; native exit 244 |
| str_comprehensions | 10364 | 1960 | 352/66560 | 1328/65536 | string 23, dict 2, set 1, range 3 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 41; native exit 41 |
| str_enum | 10308 | 1956 | 144/65536 | 216/65536 | list 1, string 7 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 3; native exit 3 |
| string_methods | 10328 | 1956 | 128/65536 | 336/65536 | string 15 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 95; native exit 95 |
| strings | 10280 | 1956 | 48/65536 | 144/65536 | string 8 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 12; native exit 12 |
| struct_invariant | 10120 | 1956 | 656/65536 | 944/65536 | list 10, struct 15, string 3 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 255; native exit 255 |
| structs | 10168 | 1956 | 96/65536 | 24/65536 | struct 2 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 23; native exit 23 |
| sum_await_result | 10360 | 1968 | 160/131072 | 240/66048 | struct 1, future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 25; native exit 25 |
| sum_in_async | 10344 | 1960 | 160/131072 | 8/65536 | struct 1, future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 26; native exit 26 |
| sum_select | 10448 | 1956 | 160/131072 | 240/66048 | struct 1, future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 12; native exit 12 |
| sum_spawn_arg | 10084 | 1964 | 128/196608 | 240/66560 | struct 2, future 2 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 37; native exit 37 |
| sys | 10336 | 1952 | 80/65536 | 96/65536 | list 1, string 2 | 0 / 0 | 0.00 | 0.00 | n/a / n/a |  |
| task_result | 10128 | 1956 | 128/131072 | 144/66048 | list 1, future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 60; native exit 60 |
| tcp_echo | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| tensor_kernels | 10504 | 6864 | 576/65536 | 5952/65536 | array 17, string 76 | n/a / n/a | 0.00 | 0.00 | n/a / n/a | VM crashed; native crashed |
| tensor_views | 10268 | 1964 | 352/65536 | 2272/65536 | array 5, string 44 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 99; native exit 99 |
| text_scan | 10252 | 1956 | 160/65536 | 34/65536 | string 2 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 236; native exit 236 |
| tls_echo | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| traffic_light | 10348 | 1952 | 48/65536 | 0/0 | - | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 30; native exit 30 |
| tuples | 10436 | 1956 | 176/65536 | 88/65536 | list 2, struct 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 76; native exit 76 |
| types | 10436 | 2148 | 128/65536 | 72/65536 | list 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a |  |
| valuetask_in_async | 10608 | 1956 | 112/131072 | 0/0 | closure 2, future 1 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 71; native exit 71 |
| varargs | 10356 | 1956 | 224/66048 | 608/65536 | list 4, string 7, dict 4 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 96; native exit 96 |
| write_file | 10352 | 1972 | 256/65536 | 272/65536 | list 1, string 10 | 0 / 0 | 0.00 | 0.00 | n/a / n/a | VM exit 3; native exit 3 |
| ws_echo | - | - | - | - | - | - | - | - | - | skipped: opens sockets |

#### Set: apps

| program | VM peak KB | native peak KB | arena VM | arena native | pools (VM) | live at exit | VM s | native s | delta KB (VM / native) | notes |
|---|---:|---:|---|---|---|---|---:|---:|---|---|
| httpbench | - | - | - | - | - | - | - | - | - | skipped: main takes arguments |
| velodump | 12028 | 1968 | 864/65536 | 64672/65536 | list 2, struct 65, string 2846 | 0 / 0 | 0.01 | 0.00 | n/a / n/a |  |
| velofmt | 12672 | 1956 | 992/131072 | 55522/65536 | list 4, struct 65, string 2449 | 0 / 0 | 0.00 | 0.00 | n/a / n/a |  |
| veloscan | 11784 | - | 0/0 | - | - | 0 / n/a | 0.00 | - | n/a / n/a | native declined; VM exit 1 |

#### Set: workloads

| program | VM peak KB | native peak KB | arena VM | arena native | pools (VM) | live at exit | VM s | native s | delta KB (VM / native) | notes |
|---|---:|---:|---|---|---|---|---:|---:|---|---|
| dict_cell_loop | 9988 | 1960 | 2528/68668 | 3232/65536 | struct 40, dict 1 | 0 / 0 | 0.37 | 0.19 | n/a / n/a |  |
| gen_body_loop | 10436 | 1956 | 128/131072 | 176/65536 | string 7 | 0 / 0 | 0.16 | 0.09 | n/a / n/a |  |
| gen_instance_break | 10348 | 1956 | 192/131072 | 4400/65536 | list 1, string 11 | 0 / 0 | 0.08 | 0.04 | n/a / n/a |  |
| gen_instance_only | 10396 | 1956 | 192/131072 | 4336/65536 | list 1, string 9 | 0 / 0 | 0.06 | 0.02 | n/a / n/a |  |
| gen_instance_return | 10336 | 1956 | 192/131072 | 176/65536 | string 7 | 0 / 0 | 0.05 | 0.02 | n/a / n/a |  |
| gen_instances | 10404 | 1956 | 176/131072 | 224/65536 | string 9 | 0 / 0 | 0.06 | 0.02 | n/a / n/a |  |
| keyed_loop | 10312 | 1956 | 3936/72914 | 6992/65536 | dict 1, set 1 | 0 / 0 | 0.69 | 0.56 | n/a / n/a |  |
| recv_loop | 14376 | 5756 | 160/131072 | 176/65536 | string 7, range 1, future 1 | 0 / 0 | 0.06 | 0.03 | n/a / n/a |  |
| select_loop | 12684 | 3684 | 128/131072 | 0/0 | future 1 | 0 / 0 | 0.45 | 0.28 | n/a / n/a |  |
| spawn_await_loop | 12812 | 3456 | 128/131072 | 0/0 | future 1 | 0 / 0 | 0.89 | 0.55 | n/a / n/a |  |
| spawn_await_str_loop | 12696 | 4008 | 128/131072 | 128/66560 | string 5, future 1 | 0 / 0 | 1.31 | 0.80 | n/a / n/a |  |
| str_loop | 10288 | 1764 | 144/65536 | 240/65536 | string 9 | 0 / 0 | 0.44 | 0.25 | n/a / n/a |  |

Machine form: `memory-20261013T212602Z.tsv`; per-program stats-run stderr under `raw/memory-20261013T212602Z/`.

## latency

Status: ok, 68s.

Full output: [`latency-20261013T213136Z.md`](latency-20261013T213136Z.md)

| Field | Value |
|---|---|
| Slice budget | 50 ms (VELO_CONFIG_SLICE_BUDGET_NS) |

Percentiles are log2-bucket upper bounds clamped to the exact max
(overstate by under 2x). Slice = one `run_fn` call; wait = enqueue to
dispatch. A report, not a gate. Probe jitter and the delta column are
pass 2. Raw numbers: `latency-20261013T213136Z.tsv`.

| Program | Backend | Status | Slice p50 | p99 | max | Over budget | Wait p50 | p99 | max |
|---|---|---|---|---|---|---|---|---|---|
| examples/ack.velo | vm | ok | 2.0 us | 69.5 us | 69.5 us | 0 | - | - | - |
| examples/ack.velo | native | ok | 3.2 us | 3.2 us | 3.2 us | 0 | - | - | - |
| examples/align.velo | vm | ok | 2.0 us | 8.0 us | 8.0 us | 0 | 740 ns | 740 ns | 740 ns |
| examples/align.velo | native | ok | 2.0 us | 4.4 us | 4.4 us | 0 | 960 ns | 960 ns | 960 ns |
| examples/arithmetic.velo | vm | ok | 4.1 us | 7.1 us | 7.1 us | 0 | - | - | - |
| examples/arithmetic.velo | native | ok | 690 ns | 690 ns | 690 ns | 0 | - | - | - |
| examples/array.velo | vm | ok | 4.1 us | 26.9 us | 26.9 us | 0 | - | - | - |
| examples/array.velo | native | ok | 18.8 us | 18.8 us | 18.8 us | 0 | - | - | - |
| examples/array_cross_container.velo | vm | killed205 | 512 ns | 14.3 us | 14.3 us | 0 | 128 ns | 2.2 us | 2.2 us |
| examples/array_cross_container.velo | native | killed205 | 1.0 us | 7.5 us | 7.5 us | 0 | 256 ns | 3.8 us | 3.8 us |
| examples/array_cross_region.velo | vm | killed194 | 1.0 us | 11.3 us | 11.3 us | 0 | 128 ns | 1.9 us | 1.9 us |
| examples/array_cross_region.velo | native | killed194 | 1.0 us | 4.3 us | 4.3 us | 0 | 128 ns | 790 ns | 790 ns |
| examples/array_iteration.velo | vm | ok | 2.0 us | 18.1 us | 18.1 us | 0 | - | - | - |
| examples/array_iteration.velo | native | ok | 14.7 us | 14.7 us | 14.7 us | 0 | - | - | - |
| examples/async_await_loop.velo | vm | killed146 | 512 ns | 7.2 us | 7.2 us | 0 | 128 ns | 930 ns | 930 ns |
| examples/async_await_loop.velo | native | killed146 | 128 ns | 1.0 us | 2.6 us | 0 | 128 ns | 690 ns | 690 ns |
| examples/async_await_reread.velo | vm | ok | 4.1 us | 7.5 us | 7.5 us | 0 | 1.0 us | 1.1 us | 1.1 us |
| examples/async_await_reread.velo | native | ok | 2.0 us | 3.8 us | 3.8 us | 0 | 970 ns | 970 ns | 970 ns |
| examples/async_await_scalar.velo | vm | ok | 1.0 us | 6.1 us | 6.1 us | 0 | 256 ns | 860 ns | 860 ns |
| examples/async_await_scalar.velo | native | ok | 512 ns | 4.0 us | 4.0 us | 0 | 256 ns | 2.0 us | 2.0 us |
| examples/async_await_string.velo | vm | ok | 4.1 us | 9.2 us | 9.2 us | 0 | 1.0 us | 1.1 us | 1.1 us |
| examples/async_await_string.velo | native | ok | 2.0 us | 4.0 us | 4.0 us | 0 | 1.0 us | 1.3 us | 1.3 us |
| examples/async_bare_container.velo | vm | ok | 4.1 us | 9.5 us | 9.5 us | 0 | 780 ns | 780 ns | 780 ns |
| examples/async_bare_container.velo | native | ok | 2.0 us | 6.3 us | 6.3 us | 0 | 1.0 us | 1.1 us | 1.1 us |
| examples/async_bare_list.velo | vm | ok | 4.1 us | 8.1 us | 8.1 us | 0 | 890 ns | 890 ns | 890 ns |
| examples/async_bare_list.velo | native | ok | 1.0 us | 5.3 us | 5.3 us | 0 | 1.2 us | 1.2 us | 1.2 us |
| examples/async_bare_struct_containers.velo | vm | ok | 4.1 us | 11.1 us | 11.1 us | 0 | 256 ns | 840 ns | 840 ns |
| examples/async_bare_struct_containers.velo | native | ok | 2.0 us | 6.9 us | 6.9 us | 0 | 256 ns | 1.0 us | 1.0 us |
| examples/async_file.velo | vm | ok | 16.4 us | 42.1 us | 42.1 us | 0 | - | - | - |
| examples/async_file.velo | native | ok | 8.2 us | 55.5 us | 55.5 us | 0 | - | - | - |
| examples/async_grandchild_byref_arg.velo | vm | ok | 2.0 us | 12.5 us | 12.5 us | 0 | 512 ns | 3.9 us | 3.9 us |
| examples/async_grandchild_byref_arg.velo | native | ok | 1.0 us | 7.3 us | 7.3 us | 0 | 512 ns | 1.5 us | 1.5 us |
| examples/async_grandchildren.velo | vm | ok | 2.0 us | 7.2 us | 7.2 us | 0 | 256 ns | 940 ns | 940 ns |
| examples/async_grandchildren.velo | native | ok | 1.0 us | 3.6 us | 3.6 us | 0 | 256 ns | 1.5 us | 1.5 us |
| examples/async_guard.velo | vm | ok | 2.0 us | 4.8 us | 4.8 us | 0 | - | - | - |
| examples/async_guard.velo | native | ok | 256 ns | 1.2 us | 1.2 us | 0 | - | - | - |
| examples/async_match_collection.velo | vm | ok | 4.1 us | 8.0 us | 8.0 us | 0 | - | - | - |
| examples/async_match_collection.velo | native | ok | 1.4 us | 1.4 us | 1.4 us | 0 | - | - | - |
| examples/async_math.velo | vm | ok | 4.1 us | 5.3 us | 5.3 us | 0 | - | - | - |
| examples/async_math.velo | native | ok | 512 ns | 3.3 us | 3.3 us | 0 | - | - | - |
| examples/async_method.velo | vm | ok | 4.1 us | 10.5 us | 10.5 us | 0 | - | - | - |
| examples/async_method.velo | native | ok | 1.0 us | 15.7 us | 15.7 us | 0 | 1.0 us | 3.3 us | 3.3 us |
| examples/async_nested_domains.velo | vm | ok | 1.0 us | 7.0 us | 7.0 us | 0 | 2.0 us | 6.2 us | 6.2 us |
| examples/async_nested_domains.velo | native | ok | 64 ns | 4.3 us | 4.3 us | 0 | 1.7 us | 1.7 us | 1.7 us |
| examples/async_range.velo | vm | ok | 3.4 us | 3.4 us | 3.4 us | 0 | - | - | - |
| examples/async_range.velo | native | ok | 128 ns | 600 ns | 600 ns | 0 | - | - | - |
| examples/async_struct.velo | vm | ok | 4.1 us | 6.3 us | 6.3 us | 0 | - | - | - |
| examples/async_struct.velo | native | ok | 64 ns | 1.3 us | 1.3 us | 0 | - | - | - |
| examples/async_struct_boundary.velo | vm | ok | 4.1 us | 7.8 us | 7.8 us | 0 | 980 ns | 980 ns | 980 ns |
| examples/async_struct_boundary.velo | native | ok | 2.0 us | 4.1 us | 4.1 us | 0 | 1.0 us | 1.0 us | 1.0 us |
| examples/async_struct_container.velo | vm | ok | 4.1 us | 9.5 us | 9.5 us | 0 | 840 ns | 840 ns | 840 ns |
| examples/async_struct_container.velo | native | ok | 4.1 us | 8.9 us | 8.9 us | 0 | 1.0 us | 1.3 us | 1.3 us |
| examples/async_struct_dict.velo | vm | ok | 2.0 us | 12.0 us | 12.0 us | 0 | 990 ns | 990 ns | 990 ns |
| examples/async_struct_dict.velo | native | ok | 2.0 us | 13.4 us | 13.4 us | 0 | 1.9 us | 1.9 us | 1.9 us |
| examples/async_struct_graph.velo | vm | ok | 4.1 us | 8.9 us | 8.9 us | 0 | 940 ns | 940 ns | 940 ns |
| examples/async_struct_graph.velo | native | ok | 1.0 us | 6.5 us | 6.5 us | 0 | 1.0 us | 1.9 us | 1.9 us |
| examples/async_struct_list.velo | vm | ok | 4.1 us | 9.9 us | 9.9 us | 0 | 800 ns | 800 ns | 800 ns |
| examples/async_struct_list.velo | native | ok | 2.0 us | 4.5 us | 4.5 us | 0 | 1.0 us | 1.3 us | 1.3 us |
| examples/async_struct_str.velo | vm | ok | 4.1 us | 10.1 us | 10.1 us | 0 | 1.0 us | 1.1 us | 1.1 us |
| examples/async_struct_str.velo | native | ok | 2.0 us | 4.9 us | 4.9 us | 0 | 1.0 us | 1.1 us | 1.1 us |
| examples/async_struct_tree.velo | vm | ok | 2.0 us | 10.2 us | 10.2 us | 0 | 1.0 us | 1.0 us | 1.0 us |
| examples/async_struct_tree.velo | native | ok | 1.0 us | 7.2 us | 7.2 us | 0 | 1.0 us | 1.9 us | 1.9 us |
| examples/async_tally.velo | vm | ok | 1.0 us | 5.9 us | 5.9 us | 0 | - | - | - |
| examples/async_tally.velo | native | ok | 128 ns | 1.6 us | 1.6 us | 0 | - | - | - |
| examples/autograd_basic.velo | vm | ok | 4.1 us | 15.8 us | 15.8 us | 0 | - | - | - |
| examples/autograd_basic.velo | native | ok | 14.0 us | 14.0 us | 14.0 us | 0 | - | - | - |
| examples/axis_reductions.velo | vm | ok | 4.1 us | 46.6 us | 46.6 us | 0 | - | - | - |
| examples/axis_reductions.velo | native | ok | 23.8 us | 23.8 us | 23.8 us | 0 | - | - | - |
| examples/binary_trees.velo | vm | killed255 | 4.1 us | 80.9 us | 80.9 us | 0 | - | - | - |
| examples/binary_trees.velo | native | killed255 | 8.0 us | 8.0 us | 8.0 us | 0 | - | - | - |
| examples/bits.velo | vm | ok | 4.1 us | 19.2 us | 19.2 us | 0 | - | - | - |
| examples/bits.velo | native | ok | 11.2 us | 11.2 us | 11.2 us | 0 | - | - | - |
| examples/booleans.velo | vm | ok | 4.1 us | 6.5 us | 6.5 us | 0 | - | - | - |
| examples/booleans.velo | native | ok | 250 ns | 250 ns | 250 ns | 0 | - | - | - |
| examples/bubblesort.velo | vm | ok | 4.1 us | 83.3 us | 83.3 us | 0 | - | - | - |
| examples/bubblesort.velo | native | ok | 18.0 us | 18.0 us | 18.0 us | 0 | - | - | - |
| examples/bytes_basics.velo | vm | ok | 4.1 us | 17.4 us | 17.4 us | 0 | - | - | - |
| examples/bytes_basics.velo | native | ok | 9.8 us | 9.8 us | 9.8 us | 0 | - | - | - |
| examples/chan_bounded.velo | vm | ok | 2.0 us | 7.8 us | 7.8 us | 0 | 2.0 us | 3.7 us | 3.7 us |
| examples/chan_bounded.velo | native | ok | 512 ns | 3.4 us | 3.4 us | 0 | 1.2 us | 1.2 us | 1.2 us |
| examples/chan_close.velo | vm | ok | 4.1 us | 9.1 us | 9.1 us | 0 | - | - | - |
| examples/chan_close.velo | native | ok | 1.8 us | 1.8 us | 1.8 us | 0 | - | - | - |
| examples/chan_domain_match.velo | vm | ok | 2.0 us | 10.7 us | 10.7 us | 0 | 1.0 us | 1.8 us | 1.8 us |
| examples/chan_domain_match.velo | native | ok | 1.0 us | 5.2 us | 5.2 us | 0 | 1.0 us | 1.1 us | 1.1 us |
| examples/chan_forwarder.velo | vm | ok | 4.1 us | 10.6 us | 10.6 us | 0 | 4.1 us | 11.6 us | 11.6 us |
| examples/chan_forwarder.velo | native | ok | 1.0 us | 4.8 us | 4.8 us | 0 | 2.0 us | 4.5 us | 4.5 us |
| examples/chan_owner_backpressure.velo | vm | ok | 1.0 us | 15.0 us | 15.0 us | 0 | 512 ns | 7.0 us | 7.0 us |
| examples/chan_owner_backpressure.velo | native | ok | 512 ns | 4.7 us | 4.7 us | 0 | 256 ns | 1.4 us | 1.4 us |
| examples/chan_owner_feeds.velo | vm | ok | 2.0 us | 11.5 us | 11.5 us | 0 | 1.0 us | 3.9 us | 3.9 us |
| examples/chan_owner_feeds.velo | native | ok | 2.0 us | 4.1 us | 4.1 us | 0 | 1.0 us | 1.4 us | 1.4 us |
| examples/chan_owner_recv.velo | vm | ok | 4.1 us | 8.5 us | 8.5 us | 0 | 8.2 us | 8.2 us | 8.2 us |
| examples/chan_owner_recv.velo | native | ok | 1.0 us | 4.3 us | 4.3 us | 0 | 2.0 us | 2.6 us | 2.6 us |
| examples/chan_producer_branches.velo | vm | ok | 2.0 us | 9.9 us | 9.9 us | 0 | 2.0 us | 4.8 us | 4.8 us |
| examples/chan_producer_branches.velo | native | ok | 1.0 us | 3.8 us | 3.8 us | 0 | 1.5 us | 1.5 us | 1.5 us |
| examples/chan_recv_byref.velo | vm | ok | 2.0 us | 7.5 us | 7.5 us | 0 | 4.1 us | 5.1 us | 5.1 us |
| examples/chan_recv_byref.velo | native | ok | 2.0 us | 4.6 us | 4.6 us | 0 | 1.9 us | 1.9 us | 1.9 us |
| examples/chan_sync_helper.velo | vm | ok | 2.0 us | 7.8 us | 7.8 us | 0 | 1.0 us | 2.5 us | 2.5 us |
| examples/chan_sync_helper.velo | native | ok | 2.0 us | 4.7 us | 4.7 us | 0 | 1.0 us | 1.5 us | 1.5 us |
| examples/chan_two_consumers.velo | vm | ok | 2.0 us | 10.3 us | 10.3 us | 0 | 8.2 us | 9.8 us | 9.8 us |
| examples/chan_two_consumers.velo | native | ok | 512 ns | 5.5 us | 5.5 us | 0 | 4.1 us | 4.2 us | 4.2 us |
| examples/channels.velo | vm | ok | 2.0 us | 8.9 us | 8.9 us | 0 | 8.2 us | 10.1 us | 10.1 us |
| examples/channels.velo | native | ok | 512 ns | 4.2 us | 4.2 us | 0 | 2.0 us | 2.9 us | 2.9 us |
| examples/char_result.velo | vm | killed228 | 4.1 us | 5.4 us | 5.4 us | 0 | - | - | - |
| examples/char_result.velo | native | killed228 | 130 ns | 130 ns | 130 ns | 0 | - | - | - |
| examples/closures.velo | vm | ok | 2.0 us | 13.8 us | 13.8 us | 0 | - | - | - |
| examples/closures.velo | native | ok | 8.3 us | 8.3 us | 8.3 us | 0 | - | - | - |
| examples/command_args.velo | vm | ok | 4.1 us | 9.4 us | 9.4 us | 0 | - | - | - |
| examples/command_args.velo | native | ok | 1.8 us | 1.8 us | 1.8 us | 0 | - | - | - |
| examples/command_dispatch.velo | vm | killed200 | 3.6 us | 3.6 us | 3.6 us | 0 | - | - | - |
| examples/command_dispatch.velo | native | killed200 | 512 ns | 1.3 us | 1.3 us | 0 | - | - | - |
| examples/compile_reflection.velo | vm | ok | 4.1 us | 17.7 us | 17.7 us | 0 | - | - | - |
| examples/compile_reflection.velo | native | ok | 7.6 us | 7.6 us | 7.6 us | 0 | - | - | - |
| examples/comprehension_iterables.velo | vm | ok | 2.0 us | 14.5 us | 14.5 us | 0 | - | - | - |
| examples/comprehension_iterables.velo | native | ok | 4.0 us | 4.0 us | 4.0 us | 0 | - | - | - |
| examples/comprehensions.velo | vm | killed145 | 4.1 us | 15.5 us | 15.5 us | 0 | - | - | - |
| examples/comprehensions.velo | native | killed145 | 6.1 us | 6.1 us | 6.1 us | 0 | - | - | - |
| examples/concurrency.velo | vm | ok | 2.0 us | 6.7 us | 6.7 us | 0 | 2.0 us | 5.7 us | 5.7 us |
| examples/concurrency.velo | native | ok | 128 ns | 3.5 us | 3.5 us | 0 | 1.6 us | 1.6 us | 1.6 us |
| examples/const_generics.velo | vm | ok | 2.0 us | 12.7 us | 12.7 us | 0 | - | - | - |
| examples/const_generics.velo | native | ok | 8.2 us | 8.2 us | 8.2 us | 0 | - | - | - |
| examples/const_tables.velo | vm | ok | 4.1 us | 18.2 us | 18.2 us | 0 | - | - | - |
| examples/const_tables.velo | native | ok | 3.6 us | 3.6 us | 3.6 us | 0 | - | - | - |
| examples/control_flow.velo | vm | ok | 4.1 us | 6.6 us | 6.6 us | 0 | - | - | - |
| examples/control_flow.velo | native | ok | 190 ns | 190 ns | 190 ns | 0 | - | - | - |
| examples/coop_for.velo | vm | ok | 32.8 us | 38.6 us | 38.6 us | 0 | - | - | - |
| examples/coop_for.velo | native | ok | 670 ns | 670 ns | 670 ns | 0 | - | - | - |
| examples/coop_for_list.velo | vm | killed152 | 32.8 us | 105.9 us | 105.9 us | 0 | - | - | - |
| examples/coop_for_list.velo | native | killed152 | 2.0 us | 11.9 us | 11.9 us | 0 | - | - | - |
| examples/coop_index_scan.velo | vm | ok | 4.1 us | 8.5 us | 8.5 us | 0 | - | - | - |
| examples/coop_index_scan.velo | native | ok | 1.4 us | 1.4 us | 1.4 us | 0 | - | - | - |
| examples/coop_loop.velo | vm | ok | 38.7 us | 38.7 us | 38.7 us | 0 | - | - | - |
| examples/coop_loop.velo | native | ok | 670 ns | 670 ns | 670 ns | 0 | - | - | - |
| examples/coop_scan.velo | vm | ok | 4.1 us | 7.4 us | 7.4 us | 0 | - | - | - |
| examples/coop_scan.velo | native | ok | 1.3 us | 1.3 us | 1.3 us | 0 | - | - | - |
| examples/coop_search.velo | vm | ok | 4.1 us | 7.4 us | 7.4 us | 0 | - | - | - |
| examples/coop_search.velo | native | ok | 770 ns | 770 ns | 770 ns | 0 | - | - | - |
| examples/coop_set.velo | vm | ok | 4.1 us | 9.6 us | 9.6 us | 0 | - | - | - |
| examples/coop_set.velo | native | ok | 2.0 us | 2.0 us | 2.0 us | 0 | - | - | - |
| examples/copy_on_write.velo | vm | ok | 4.1 us | 7.9 us | 7.9 us | 0 | 750 ns | 750 ns | 750 ns |
| examples/copy_on_write.velo | native | ok | 5.1 us | 5.1 us | 5.1 us | 0 | 950 ns | 950 ns | 950 ns |
| examples/dataflow.velo | vm | ok | 2.0 us | 6.9 us | 6.9 us | 0 | 2.0 us | 6.1 us | 6.1 us |
| examples/dataflow.velo | native | ok | 256 ns | 3.6 us | 3.6 us | 0 | 1.5 us | 1.5 us | 1.5 us |
| examples/datasets_demo.velo | vm | ok | 4.1 us | 19.1 us | 19.1 us | 0 | - | - | - |
| examples/datasets_demo.velo | native | ok | 8.8 us | 8.8 us | 8.8 us | 0 | - | - | - |
| examples/datetime.velo | vm | killed210 | 2.0 us | 33.9 us | 33.9 us | 0 | - | - | - |
| examples/datetime.velo | native | killed210 | 14.8 us | 14.8 us | 14.8 us | 0 | - | - | - |
| examples/default_args.velo | vm | ok | 2.0 us | 14.2 us | 14.2 us | 0 | - | - | - |
| examples/default_args.velo | native | ok | 5.0 us | 5.0 us | 5.0 us | 0 | - | - | - |
| examples/deferred_gate.velo | vm | ok | 2.0 us | 14.3 us | 14.3 us | 0 | 1.0 us | 10.3 ms | 10.3 ms |
| examples/deferred_gate.velo | native | ok | 1.0 us | 12.4 us | 12.4 us | 0 | 1.0 us | 10.3 ms | 10.3 ms |
| examples/derive.velo | vm | ok | 2.0 us | 17.9 us | 17.9 us | 0 | - | - | - |
| examples/derive.velo | native | ok | 7.7 us | 7.7 us | 7.7 us | 0 | - | - | - |
| examples/derive_iter.velo | vm | ok | 4.1 us | 35.9 us | 35.9 us | 0 | - | - | - |
| examples/derive_iter.velo | native | ok | 12.7 us | 12.7 us | 12.7 us | 0 | - | - | - |
| examples/derive_name.velo | vm | ok | 4.1 us | 11.0 us | 11.0 us | 0 | - | - | - |
| examples/derive_name.velo | native | ok | 4.9 us | 4.9 us | 4.9 us | 0 | - | - | - |
| examples/dict_compare.velo | vm | ok | 4.1 us | 12.7 us | 12.7 us | 0 | - | - | - |
| examples/dict_compare.velo | native | ok | 4.5 us | 4.5 us | 4.5 us | 0 | - | - | - |
| examples/dict_int_match.velo | vm | ok | 4.1 us | 6.2 us | 6.2 us | 0 | - | - | - |
| examples/dict_int_match.velo | native | ok | 2.3 us | 2.3 us | 2.3 us | 0 | - | - | - |
| examples/dict_int_mutate.velo | vm | ok | 4.1 us | 11.6 us | 11.6 us | 0 | - | - | - |
| examples/dict_int_mutate.velo | native | ok | 2.7 us | 2.7 us | 2.7 us | 0 | - | - | - |
| examples/dicts.velo | vm | ok | 4.1 us | 11.6 us | 11.6 us | 0 | - | - | - |
| examples/dicts.velo | native | ok | 2.0 us | 2.0 us | 2.0 us | 0 | - | - | - |
| examples/domain_deadline.velo | vm | ok | 2.0 us | 7.1 us | 7.1 us | 0 | 1.0 us | 1.8 us | 1.8 us |
| examples/domain_deadline.velo | native | ok | 1.0 us | 4.1 us | 4.1 us | 0 | 512 ns | 1.4 us | 1.4 us |
| examples/domain_escape_error.velo | vm | ok | 4.1 us | 35.0 us | 35.0 us | 0 | 2.0 us | 8.8 us | 8.8 us |
| examples/domain_escape_error.velo | native | ok | 4.1 us | 31.7 us | 31.7 us | 0 | 2.0 us | 3.3 us | 3.3 us |
| examples/domain_in_loop.velo | vm | ok | 512 ns | 7.9 us | 7.9 us | 0 | 128 ns | 900 ns | 900 ns |
| examples/domain_in_loop.velo | native | ok | 512 ns | 3.7 us | 3.7 us | 0 | 128 ns | 850 ns | 850 ns |
| examples/domain_sleep.velo | vm | ok | 4.1 us | 5.0 us | 5.0 us | 0 | 970 ns | 970 ns | 970 ns |
| examples/domain_sleep.velo | native | ok | 2.0 us | 5.3 us | 5.3 us | 0 | 512 ns | 2.3 us | 2.3 us |
| examples/dotted.velo | vm | ok | 4.1 us | 17.5 us | 17.5 us | 0 | - | - | - |
| examples/dotted.velo | native | ok | 1.3 us | 1.3 us | 1.3 us | 0 | - | - | - |
| examples/double_buffer.velo | vm | ok | 2.0 us | 10.4 us | 10.4 us | 0 | 2.0 us | 9.1 us | 9.1 us |
| examples/double_buffer.velo | native | ok | 1.0 us | 8.0 us | 8.0 us | 0 | 2.0 us | 7.4 us | 7.4 us |
| examples/elementwise_kernels.velo | vm | ok | 4.1 us | 44.8 us | 44.8 us | 0 | - | - | - |
| examples/elementwise_kernels.velo | native | ok | 29.9 us | 29.9 us | 29.9 us | 0 | - | - | - |
| examples/entry_fallible_str_faults.velo | vm | ok | 4.1 us | 11.3 us | 11.3 us | 0 | - | - | - |
| examples/entry_fallible_str_faults.velo | native | ok | 4.4 us | 4.4 us | 4.4 us | 0 | - | - | - |
| examples/entry_none_result.velo | vm | ok | 4.1 us | 10.8 us | 10.8 us | 0 | - | - | - |
| examples/entry_none_result.velo | native | ok | 4.2 us | 4.2 us | 4.2 us | 0 | - | - | - |
| examples/enum_main.velo | vm | ok | 4.1 us | 7.2 us | 7.2 us | 0 | - | - | - |
| examples/enum_main.velo | native | ok | 140 ns | 140 ns | 140 ns | 0 | - | - | - |
| examples/enums.velo | vm | ok | 4.1 us | 6.7 us | 6.7 us | 0 | - | - | - |
| examples/enums.velo | native | ok | 150 ns | 150 ns | 150 ns | 0 | - | - | - |
| examples/errors.velo | vm | ok | 4.1 us | 12.6 us | 12.6 us | 0 | - | - | - |
| examples/errors.velo | native | ok | 5.4 us | 5.4 us | 5.4 us | 0 | - | - | - |
| examples/escape_join.velo | vm | ok | 4.1 us | 7.0 us | 7.0 us | 0 | 1.0 us | 6.7 us | 6.7 us |
| examples/escape_join.velo | native | ok | 2.0 us | 8.1 us | 8.1 us | 0 | 512 ns | 1.9 us | 1.9 us |
| examples/expr_tree.velo | vm | ok | 4.1 us | 8.9 us | 8.9 us | 0 | - | - | - |
| examples/expr_tree.velo | native | ok | 1.6 us | 1.6 us | 1.6 us | 0 | - | - | - |
| examples/extern_bool.velo | vm | ok | 2.0 us | 22.5 us | 22.5 us | 0 | - | - | - |
| examples/extern_bool.velo | native | ok | 10.0 us | 10.0 us | 10.0 us | 0 | - | - | - |
| examples/extern_out.velo | vm | killed192 | 2.0 us | 20.7 us | 20.7 us | 0 | - | - | - |
| examples/extern_out.velo | native | killed192 | 3.6 us | 3.6 us | 3.6 us | 0 | - | - | - |
| examples/extern_view.velo | vm | killed127 | 2.0 us | 19.0 us | 19.0 us | 0 | - | - | - |
| examples/extern_view.velo | native | killed127 | 8.4 us | 8.4 us | 8.4 us | 0 | - | - | - |
| examples/fallible_generator.velo | vm | ok | 4.1 us | 13.6 us | 13.6 us | 0 | - | - | - |
| examples/fallible_generator.velo | native | ok | 2.6 us | 2.6 us | 2.6 us | 0 | - | - | - |
| examples/fallible_tuple.velo | vm | ok | 4.1 us | 13.0 us | 13.0 us | 0 | 256 ns | 1.4 us | 1.4 us |
| examples/fallible_tuple.velo | native | ok | 2.0 us | 4.4 us | 4.4 us | 0 | 256 ns | 1.2 us | 1.2 us |
| examples/fanout.velo | vm | ok | 512 ns | 7.6 us | 7.6 us | 0 | 128 ns | 820 ns | 820 ns |
| examples/fanout.velo | native | ok | 256 ns | 4.2 us | 4.2 us | 0 | 128 ns | 890 ns | 890 ns |
| examples/fanout_list.velo | vm | ok | 1.0 us | 7.3 us | 7.3 us | 0 | 128 ns | 1.2 us | 1.2 us |
| examples/fanout_list.velo | native | ok | 512 ns | 4.5 us | 4.5 us | 0 | 128 ns | 890 ns | 890 ns |
| examples/field_defaults.velo | vm | killed160 | 4.1 us | 7.9 us | 7.9 us | 0 | - | - | - |
| examples/field_defaults.velo | native | killed160 | 1.7 us | 1.7 us | 1.7 us | 0 | - | - | - |
| examples/flags_enum.velo | vm | ok | 4.1 us | 9.0 us | 9.0 us | 0 | - | - | - |
| examples/flags_enum.velo | native | ok | 180 ns | 180 ns | 180 ns | 0 | - | - | - |
| examples/functions.velo | vm | ok | 4.1 us | 11.5 us | 11.5 us | 0 | - | - | - |
| examples/functions.velo | native | ok | 660 ns | 660 ns | 660 ns | 0 | - | - | - |
| examples/gather_sum.velo | vm | ok | 512 ns | 7.3 us | 7.3 us | 0 | 128 ns | 810 ns | 810 ns |
| examples/gather_sum.velo | native | ok | 256 ns | 4.4 us | 4.4 us | 0 | 128 ns | 920 ns | 920 ns |
| examples/generator_tasks.velo | vm | ok | 2.0 us | 12.9 us | 12.9 us | 0 | - | - | - |
| examples/generator_tasks.velo | native | ok | 2.4 us | 2.4 us | 2.4 us | 0 | - | - | - |
| examples/generic_struct_cross.velo | vm | ok | 8.2 us | 13.3 us | 13.3 us | 0 | 1.0 us | 1.3 us | 1.3 us |
| examples/generic_struct_cross.velo | native | ok | 2.0 us | 5.2 us | 5.2 us | 0 | 910 ns | 910 ns | 910 ns |
| examples/generic_struct_graph_cross.velo | vm | ok | 4.1 us | 12.8 us | 12.8 us | 0 | 1.0 us | 1.0 us | 1.0 us |
| examples/generic_struct_graph_cross.velo | native | ok | 1.0 us | 6.1 us | 6.1 us | 0 | 1.0 us | 3.5 us | 3.5 us |
| examples/generics.velo | vm | ok | 4.1 us | 7.4 us | 7.4 us | 0 | - | - | - |
| examples/generics.velo | native | ok | 1.7 us | 1.7 us | 1.7 us | 0 | - | - | - |
| examples/grad_descent.velo | vm | ok | 4.1 us | 207.8 us | 207.8 us | 0 | - | - | - |
| examples/grad_descent.velo | native | ok | 147.3 us | 147.3 us | 147.3 us | 0 | - | - | - |
| examples/inline_await.velo | vm | ok | 256 ns | 8.9 us | 8.9 us | 0 | 128 ns | 830 ns | 830 ns |
| examples/inline_await.velo | native | ok | 256 ns | 4.4 us | 4.4 us | 0 | 128 ns | 1.1 us | 1.1 us |
| examples/lambda_in_async.velo | vm | ok | 4.1 us | 6.5 us | 6.5 us | 0 | 1.0 us | 1.0 us | 1.0 us |
| examples/lambda_in_async.velo | native | ok | 512 ns | 3.0 us | 3.0 us | 0 | 1.0 us | 1.6 us | 1.6 us |
| examples/linked_list.velo | vm | ok | 4.1 us | 7.7 us | 7.7 us | 0 | - | - | - |
| examples/linked_list.velo | native | ok | 1.5 us | 1.5 us | 1.5 us | 0 | - | - | - |
| examples/list_of_sums.velo | vm | ok | 4.1 us | 11.2 us | 11.2 us | 0 | 880 ns | 880 ns | 880 ns |
| examples/list_of_sums.velo | native | ok | 1.0 us | 8.6 us | 8.6 us | 0 | 1.0 us | 1.1 us | 1.1 us |
| examples/list_str_compare.velo | vm | ok | 2.0 us | 12.0 us | 12.0 us | 0 | - | - | - |
| examples/list_str_compare.velo | native | ok | 2.3 us | 2.3 us | 2.3 us | 0 | - | - | - |
| examples/lists.velo | vm | ok | 4.1 us | 8.1 us | 8.1 us | 0 | - | - | - |
| examples/lists.velo | native | ok | 1.4 us | 1.4 us | 1.4 us | 0 | - | - | - |
| examples/macro_item.velo | vm | ok | 4.1 us | 7.3 us | 7.3 us | 0 | - | - | - |
| examples/macro_item.velo | native | ok | 4.7 us | 4.7 us | 4.7 us | 0 | - | - | - |
| examples/macro_procedural.velo | vm | ok | 4.1 us | 8.6 us | 8.6 us | 0 | - | - | - |
| examples/macro_procedural.velo | native | ok | 6.3 us | 6.3 us | 6.3 us | 0 | - | - | - |
| examples/macro_template.velo | vm | ok | 4.1 us | 12.2 us | 12.2 us | 0 | - | - | - |
| examples/macro_template.velo | native | ok | 7.4 us | 7.4 us | 7.4 us | 0 | - | - | - |
| examples/mandelbrot.velo | vm | killed174 | 8.2 us | 1.2 ms | 1.2 ms | 0 | - | - | - |
| examples/mandelbrot.velo | native | killed174 | 68.8 us | 68.8 us | 68.8 us | 0 | - | - | - |
| examples/match_captures.velo | vm | ok | 4.1 us | 7.4 us | 7.4 us | 0 | - | - | - |
| examples/match_captures.velo | native | ok | 1.3 us | 1.3 us | 1.3 us | 0 | - | - | - |
| examples/match_park.velo | vm | ok | 4.1 us | 4.7 us | 4.7 us | 0 | - | - | - |
| examples/match_park.velo | native | ok | 64 ns | 350 ns | 350 ns | 0 | - | - | - |
| examples/match_strings.velo | vm | ok | 4.1 us | 9.4 us | 9.4 us | 0 | - | - | - |
| examples/match_strings.velo | native | ok | 1.6 us | 1.6 us | 1.6 us | 0 | - | - | - |
| examples/math.velo | vm | ok | 4.1 us | 23.5 us | 23.5 us | 0 | - | - | - |
| examples/math.velo | native | ok | 5.0 us | 5.0 us | 5.0 us | 0 | - | - | - |
| examples/matmul.velo | vm | killed164 | 4.1 us | 85.4 us | 85.4 us | 0 | - | - | - |
| examples/matmul.velo | native | killed164 | 48.7 us | 48.7 us | 48.7 us | 0 | - | - | - |
| examples/mixed_native.velo | vm | ok | 2.0 us | 6.1 us | 6.1 us | 0 | - | - | - |
| examples/mixed_native.velo | native | ok | 256 ns | 1.2 us | 1.2 us | 0 | - | - | - |
| examples/model_roundtrip.velo | vm | ok | 4.1 us | 96.1 us | 96.1 us | 0 | - | - | - |
| examples/model_roundtrip.velo | native | ok | 85.2 us | 85.2 us | 85.2 us | 0 | - | - | - |
| examples/multi_generic_struct_cross.velo | vm | ok | 4.1 us | 8.6 us | 8.6 us | 0 | 880 ns | 880 ns | 880 ns |
| examples/multi_generic_struct_cross.velo | native | ok | 2.0 us | 4.0 us | 4.0 us | 0 | 900 ns | 900 ns | 900 ns |
| examples/mutable_lists.velo | vm | killed171 | 4.1 us | 11.1 us | 11.1 us | 0 | - | - | - |
| examples/mutable_lists.velo | native | killed171 | 1.4 us | 1.4 us | 1.4 us | 0 | - | - | - |
| examples/named_loop_async.velo | vm | ok | 1.0 us | 8.8 us | 8.8 us | 0 | 128 ns | 960 ns | 960 ns |
| examples/named_loop_async.velo | native | ok | 1.0 us | 14.8 us | 14.8 us | 0 | 256 ns | 1.7 us | 1.7 us |
| examples/named_loop_sync.velo | vm | ok | 4.1 us | 80.9 us | 80.9 us | 0 | - | - | - |
| examples/named_loop_sync.velo | native | ok | 265.5 us | 265.5 us | 265.5 us | 0 | - | - | - |
| examples/nested_generics.velo | vm | ok | 4.1 us | 13.5 us | 13.5 us | 0 | - | - | - |
| examples/nested_generics.velo | native | ok | 2.6 us | 2.6 us | 2.6 us | 0 | - | - | - |
| examples/nqueens.velo | vm | ok | 4.1 us | 4.1 ms | 4.1 ms | 0 | - | - | - |
| examples/nqueens.velo | native | ok | 342.3 us | 342.3 us | 342.3 us | 0 | - | - | - |
| examples/one_liners.velo | vm | ok | 4.1 us | 8.2 us | 8.2 us | 0 | - | - | - |
| examples/one_liners.velo | native | ok | 1.3 us | 1.3 us | 1.3 us | 0 | - | - | - |
| examples/operators.velo | vm | ok | 4.1 us | 6.5 us | 6.5 us | 0 | - | - | - |
| examples/operators.velo | native | ok | 830 ns | 830 ns | 830 ns | 0 | - | - | - |
| examples/parallel_for_capture.velo | vm | killed165 | 256 ns | 19.6 us | 19.6 us | 0 | 11.9 us | 11.9 us | 11.9 us |
| examples/parallel_for_capture.velo | native | killed165 | 64 ns | 6.8 us | 6.8 us | 0 | 3.7 us | 3.7 us | 3.7 us |
| examples/parallel_for_min.velo | vm | ok | 256 ns | 18.1 us | 18.1 us | 0 | 14.0 us | 14.0 us | 14.0 us |
| examples/parallel_for_min.velo | native | ok | 32 ns | 7.5 us | 7.5 us | 0 | 4.1 us | 4.2 us | 4.2 us |
| examples/parallel_for_nd.velo | vm | ok | 4.1 us | 12.7 us | 12.7 us | 0 | 8.2 us | 10.4 us | 10.4 us |
| examples/parallel_for_nd.velo | native | ok | 2.0 us | 6.0 us | 6.0 us | 0 | 2.0 us | 8.6 us | 8.6 us |
| examples/paths.velo | vm | ok | 4.1 us | 184.1 us | 184.1 us | 0 | - | - | - |
| examples/paths.velo | native | ok | 50.8 us | 50.8 us | 50.8 us | 0 | - | - | - |
| examples/pattern_matching.velo | vm | ok | 4.1 us | 9.6 us | 9.6 us | 0 | - | - | - |
| examples/pattern_matching.velo | native | ok | 2.0 us | 2.0 us | 2.0 us | 0 | - | - | - |
| examples/poll_loop.velo | vm | ok | 256 ns | 3.2 us | 3.2 us | 0 | - | - | - |
| examples/poll_loop.velo | native | ok | 64 ns | 370 ns | 370 ns | 0 | - | - | - |
| examples/print.velo | vm | ok | 4.1 us | 27.9 us | 27.9 us | 0 | - | - | - |
| examples/print.velo | native | ok | 19.5 us | 19.5 us | 19.5 us | 0 | - | - | - |
| examples/priority.velo | vm | ok | 512 ns | 12.8 us | 12.8 us | 0 | 1.0 us | 24.4 us | 24.4 us |
| examples/priority.velo | native | ok | 1.0 us | 5.0 us | 5.0 us | 0 | 1.0 us | 15.7 us | 15.7 us |
| examples/protocol_await_result.velo | vm | ok | 4.1 us | 7.1 us | 7.1 us | 0 | 920 ns | 920 ns | 920 ns |
| examples/protocol_await_result.velo | native | ok | 2.0 us | 3.3 us | 3.3 us | 0 | 1.0 us | 1.0 us | 1.0 us |
| examples/protocol_in_async.velo | vm | ok | 4.1 us | 8.5 us | 8.5 us | 0 | 920 ns | 920 ns | 920 ns |
| examples/protocol_in_async.velo | native | ok | 512 ns | 5.0 us | 5.0 us | 0 | 1.0 us | 1.9 us | 1.9 us |
| examples/protocol_list.velo | vm | ok | 2.0 us | 6.3 us | 6.3 us | 0 | - | - | - |
| examples/protocol_list.velo | native | ok | 1.9 us | 1.9 us | 1.9 us | 0 | - | - | - |
| examples/protocol_select.velo | vm | ok | 4.1 us | 6.5 us | 6.5 us | 0 | 1.0 us | 1.9 us | 1.9 us |
| examples/protocol_select.velo | native | ok | 2.0 us | 4.6 us | 4.6 us | 0 | 1.2 us | 1.2 us | 1.2 us |
| examples/protocol_spawn_arg.velo | vm | ok | 2.0 us | 7.2 us | 7.2 us | 0 | 900 ns | 900 ns | 900 ns |
| examples/protocol_spawn_arg.velo | native | ok | 512 ns | 4.3 us | 4.3 us | 0 | 1.0 us | 1.5 us | 1.5 us |
| examples/query_as_demo.velo | vm | ok | 4.1 us | 868.1 us | 868.1 us | 0 | - | - | - |
| examples/query_as_demo.velo | native | cc-failed | - | - | - | - | - | - | - |
| examples/random.velo | vm | ok | 2.0 us | 9.6 us | 9.6 us | 0 | - | - | - |
| examples/random.velo | native | ok | 1.5 us | 1.5 us | 1.5 us | 0 | - | - | - |
| examples/range.velo | vm | killed141 | 4.1 us | 9.7 us | 9.7 us | 0 | - | - | - |
| examples/range.velo | native | killed141 | 800 ns | 800 ns | 800 ns | 0 | - | - | - |
| examples/refine_narrow.velo | vm | killed163 | 4.1 us | 10.1 us | 10.1 us | 0 | - | - | - |
| examples/refine_narrow.velo | native | killed163 | 1.9 us | 1.9 us | 1.9 us | 0 | - | - | - |
| examples/refine_of.velo | vm | killed172 | 4.1 us | 14.0 us | 14.0 us | 0 | - | - | - |
| examples/refine_of.velo | native | killed172 | 2.2 us | 2.2 us | 2.2 us | 0 | - | - | - |
| examples/reflection.velo | vm | ok | 4.1 us | 6.7 us | 6.7 us | 0 | - | - | - |
| examples/reflection.velo | native | ok | 1.0 us | 1.0 us | 1.0 us | 0 | - | - | - |
| examples/regex.velo | vm | ok | 4.1 us | 31.3 us | 31.3 us | 0 | - | - | - |
| examples/regex.velo | native | ok | 21.1 us | 21.1 us | 21.1 us | 0 | - | - | - |
| examples/secrets.velo | vm | ok | 4.1 us | 122.0 us | 122.0 us | 0 | - | - | - |
| examples/secrets.velo | native | ok | 23.9 us | 23.9 us | 23.9 us | 0 | - | - | - |
| examples/select.velo | vm | killed200 | 2.0 us | 8.6 us | 8.6 us | 0 | 1.0 us | 3.1 us | 3.1 us |
| examples/select.velo | native | killed200 | 1.0 us | 10.2 us | 10.2 us | 0 | 1.0 us | 1.4 us | 1.4 us |
| examples/select_multi_byref.velo | vm | ok | 4.1 us | 25.4 us | 25.4 us | 0 | 2.0 us | 3.3 us | 3.3 us |
| examples/select_multi_byref.velo | native | ok | 4.1 us | 20.5 us | 20.5 us | 0 | 1.5 us | 1.5 us | 1.5 us |
| examples/select_multi_byref_loop.velo | vm | ok | 1.0 us | 10.9 us | 10.9 us | 0 | 512 ns | 1.8 us | 1.8 us |
| examples/select_multi_byref_loop.velo | native | ok | 2.0 us | 6.9 us | 6.9 us | 0 | 512 ns | 1.5 us | 1.5 us |
| examples/select_typed_cases.velo | vm | ok | 2.0 us | 9.6 us | 9.6 us | 0 | 512 ns | 2.1 us | 2.1 us |
| examples/select_typed_cases.velo | native | ok | 1.0 us | 6.3 us | 6.3 us | 0 | 1.4 us | 1.4 us | 1.4 us |
| examples/sets.velo | vm | ok | 4.1 us | 9.1 us | 9.1 us | 0 | - | - | - |
| examples/sets.velo | native | ok | 2.4 us | 2.4 us | 2.4 us | 0 | - | - | - |
| examples/shapes.velo | vm | ok | 4.1 us | 4.8 us | 4.8 us | 0 | - | - | - |
| examples/shapes.velo | native | ok | 1.7 us | 1.7 us | 1.7 us | 0 | - | - | - |
| examples/sizeof.velo | vm | ok | 2.0 us | 3.7 us | 3.7 us | 0 | - | - | - |
| examples/sizeof.velo | native | ok | 1.0 us | 1.0 us | 1.0 us | 0 | - | - | - |
| examples/sort.velo | vm | ok | 4.1 us | 21.8 us | 21.8 us | 0 | - | - | - |
| examples/sort.velo | native | ok | 5.0 us | 5.0 us | 5.0 us | 0 | - | - | - |
| examples/sql_parse_demo.velo | vm | ok | 4.1 us | 351.6 us | 351.6 us | 0 | - | - | - |
| examples/sql_parse_demo.velo | native | ok | 77.6 us | 77.6 us | 77.6 us | 0 | - | - | - |
| examples/sqlite3.velo | vm | killed244 | 4.1 us | 269.8 us | 269.8 us | 0 | - | - | - |
| examples/sqlite3.velo | native | killed244 | 190.2 us | 190.2 us | 190.2 us | 0 | - | - | - |
| examples/str_comprehensions.velo | vm | ok | 2.0 us | 17.6 us | 17.6 us | 0 | - | - | - |
| examples/str_comprehensions.velo | native | ok | 6.8 us | 6.8 us | 6.8 us | 0 | - | - | - |
| examples/str_enum.velo | vm | ok | 4.1 us | 13.1 us | 13.1 us | 0 | - | - | - |
| examples/str_enum.velo | native | ok | 5.1 us | 5.1 us | 5.1 us | 0 | - | - | - |
| examples/string_methods.velo | vm | ok | 4.1 us | 11.1 us | 11.1 us | 0 | - | - | - |
| examples/string_methods.velo | native | ok | 2.8 us | 2.8 us | 2.8 us | 0 | - | - | - |
| examples/strings.velo | vm | ok | 4.1 us | 8.9 us | 8.9 us | 0 | - | - | - |
| examples/strings.velo | native | ok | 3.7 us | 3.7 us | 3.7 us | 0 | - | - | - |
| examples/struct_invariant.velo | vm | killed255 | 4.1 us | 14.9 us | 14.9 us | 0 | - | - | - |
| examples/struct_invariant.velo | native | killed255 | 3.5 us | 3.5 us | 3.5 us | 0 | - | - | - |
| examples/structs.velo | vm | ok | 2.0 us | 11.4 us | 11.4 us | 0 | - | - | - |
| examples/structs.velo | native | ok | 7.6 us | 7.6 us | 7.6 us | 0 | - | - | - |
| examples/sum_await_result.velo | vm | ok | 4.1 us | 6.6 us | 6.6 us | 0 | 850 ns | 850 ns | 850 ns |
| examples/sum_await_result.velo | native | ok | 2.0 us | 4.3 us | 4.3 us | 0 | 1.3 us | 1.3 us | 1.3 us |
| examples/sum_in_async.velo | vm | ok | 4.1 us | 7.2 us | 7.2 us | 0 | 1.0 us | 1.1 us | 1.1 us |
| examples/sum_in_async.velo | native | ok | 512 ns | 3.9 us | 3.9 us | 0 | 1.0 us | 3.1 us | 3.1 us |
| examples/sum_select.velo | vm | ok | 4.1 us | 6.8 us | 6.8 us | 0 | 1.0 us | 1.6 us | 1.6 us |
| examples/sum_select.velo | native | ok | 2.0 us | 5.0 us | 5.0 us | 0 | 1.3 us | 1.3 us | 1.3 us |
| examples/sum_spawn_arg.velo | vm | ok | 2.0 us | 8.3 us | 8.3 us | 0 | 2.0 us | 4.6 us | 4.6 us |
| examples/sum_spawn_arg.velo | native | ok | 512 ns | 7.5 us | 7.5 us | 0 | 2.0 us | 6.2 us | 6.2 us |
| examples/sys.velo | vm | ok | 4.1 us | 15.5 us | 15.5 us | 0 | - | - | - |
| examples/sys.velo | native | ok | 1.5 us | 1.5 us | 1.5 us | 0 | - | - | - |
| examples/task_result.velo | vm | ok | 4.1 us | 8.6 us | 8.6 us | 0 | 1.0 us | 1.3 us | 1.3 us |
| examples/task_result.velo | native | ok | 2.0 us | 4.0 us | 4.0 us | 0 | 1.0 us | 1.1 us | 1.1 us |
| examples/tensor_kernels.velo | vm | killed152 | 8.2 us | 88.9 us | 88.9 us | 0 | - | - | - |
| examples/tensor_kernels.velo | native | killed152 | 50.0 us | 50.0 us | 50.0 us | 0 | - | - | - |
| examples/tensor_views.velo | vm | ok | 4.1 us | 26.5 us | 26.5 us | 0 | - | - | - |
| examples/tensor_views.velo | native | ok | 11.7 us | 11.7 us | 11.7 us | 0 | - | - | - |
| examples/text_scan.velo | vm | killed236 | 4.1 us | 13.2 us | 13.2 us | 0 | - | - | - |
| examples/text_scan.velo | native | killed236 | 2.1 us | 2.1 us | 2.1 us | 0 | - | - | - |
| examples/traffic_light.velo | vm | ok | 4.1 us | 4.8 us | 4.8 us | 0 | - | - | - |
| examples/traffic_light.velo | native | ok | 64 ns | 430 ns | 430 ns | 0 | - | - | - |
| examples/tuples.velo | vm | ok | 2.0 us | 9.1 us | 9.1 us | 0 | - | - | - |
| examples/tuples.velo | native | ok | 1.4 us | 1.4 us | 1.4 us | 0 | - | - | - |
| examples/types.velo | vm | ok | 4.1 us | 8.3 us | 8.3 us | 0 | - | - | - |
| examples/types.velo | native | ok | 1.4 us | 1.4 us | 1.4 us | 0 | - | - | - |
| examples/valuetask_in_async.velo | vm | ok | 4.1 us | 8.4 us | 8.4 us | 0 | 1.0 us | 1.2 us | 1.2 us |
| examples/valuetask_in_async.velo | native | ok | 512 ns | 4.0 us | 4.0 us | 0 | 1.9 us | 1.9 us | 1.9 us |
| examples/varargs.velo | vm | ok | 4.1 us | 16.1 us | 16.1 us | 0 | - | - | - |
| examples/varargs.velo | native | ok | 7.2 us | 7.2 us | 7.2 us | 0 | - | - | - |
| examples/write_file.velo | vm | ok | 4.1 us | 54.5 us | 54.5 us | 0 | - | - | - |
| examples/write_file.velo | native | ok | 62.3 us | 62.3 us | 62.3 us | 0 | - | - | - |
| tests/rss/dict_cell_loop.velo | vm | ok | 2.0 us | 388.4 ms | 388.4 ms | 1 | - | - | - |
| tests/rss/dict_cell_loop.velo | native | ok | 191.0 ms | 191.0 ms | 191.0 ms | 1 | - | - | - |
| tests/rss/gen_body_loop.velo | vm | ok | 2.0 us | 158.2 ms | 158.2 ms | 1 | - | - | - |
| tests/rss/gen_body_loop.velo | native | ok | 94.4 ms | 94.4 ms | 94.4 ms | 1 | - | - | - |
| tests/rss/gen_instance_break.velo | vm | ok | 4.1 us | 77.9 ms | 77.9 ms | 1 | - | - | - |
| tests/rss/gen_instance_break.velo | native | ok | 35.7 ms | 35.7 ms | 35.7 ms | 0 | - | - | - |
| tests/rss/gen_instance_only.velo | vm | ok | 4.1 us | 60.8 ms | 60.8 ms | 1 | - | - | - |
| tests/rss/gen_instance_only.velo | native | ok | 27.5 ms | 27.5 ms | 27.5 ms | 0 | - | - | - |
| tests/rss/gen_instance_return.velo | vm | ok | 4.1 us | 54.4 ms | 54.4 ms | 1 | - | - | - |
| tests/rss/gen_instance_return.velo | native | ok | 19.6 ms | 19.6 ms | 19.6 ms | 0 | - | - | - |
| tests/rss/gen_instances.velo | vm | ok | 2.0 us | 61.0 ms | 61.0 ms | 1 | - | - | - |
| tests/rss/gen_instances.velo | native | ok | 25.1 ms | 25.1 ms | 25.1 ms | 0 | - | - | - |
| tests/rss/keyed_loop.velo | vm | ok | 2.0 us | 687.4 ms | 687.4 ms | 1 | - | - | - |
| tests/rss/keyed_loop.velo | native | ok | 565.9 ms | 565.9 ms | 565.9 ms | 1 | - | - | - |
| tests/rss/recv_loop.velo | vm | ok | 16.4 us | 51.5 ms | 51.5 ms | 1 | 4.1 us | 11.4 ms | 11.4 ms |
| tests/rss/recv_loop.velo | native | ok | 4.2 ms | 29.0 ms | 29.0 ms | 0 | 1.0 us | 3.4 ms | 3.4 ms |
| tests/rss/select_loop.velo | vm | ok | 256 ns | 1.0 us | 25.0 us | 0 | 128 ns | 128 ns | 56.7 us |
| tests/rss/select_loop.velo | native | ok | 128 ns | 256 ns | 13.7 us | 0 | 64 ns | 128 ns | 30.2 us |
| tests/rss/spawn_await_loop.velo | vm | ok | 256 ns | 1.0 us | 31.4 us | 0 | 128 ns | 128 ns | 51.9 us |
| tests/rss/spawn_await_loop.velo | native | ok | 128 ns | 256 ns | 22.5 us | 0 | 64 ns | 128 ns | 34.5 us |
| tests/rss/spawn_await_str_loop.velo | vm | ok | 512 ns | 1.0 us | 27.6 us | 0 | 128 ns | 128 ns | 49.1 us |
| tests/rss/spawn_await_str_loop.velo | native | ok | 256 ns | 512 ns | 123.2 us | 0 | 64 ns | 128 ns | 26.2 us |
| tests/rss/str_loop.velo | vm | ok | 2.0 us | 430.1 ms | 430.1 ms | 1 | - | - | - |
| tests/rss/str_loop.velo | native | ok | 248.4 ms | 248.4 ms | 248.4 ms | 1 | - | - | - |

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

#### Delta vs 0.1.0

(no latency-*.tsv in 0.1.0)

## declines

Status: ok, 26s.

Full output: [`declines-20261013T212516Z.md`](declines-20261013T212516Z.md)

### domain.velo C-backend decline census (gitea #326)

Programs considered: **259**
  - native (fully lowers): **225**
  - declined (at least one gate refused): **0**
  - other outcome (skipped/error/killed): **34**

#### By category

| category | native | declined | other | total |
|---|---|---|---|---|
| apps_velo | 3 | 0 | 0 | 3 |
| examples | 206 | 0 | 0 | 206 |
| lang_cases | 0 | 0 | 1 | 1 |
| modules | 16 | 0 | 0 | 16 |
| stdlib | 0 | 0 | 33 | 33 |

#### Outcomes

| outcome | count |
|---|---|
| native | 225 |
| skip_no_entrypoint | 33 |
| skip_not_swept_this_run | 1 |

#### Decline rules, by DECLINE-RECORD count (a program's cascade counts once per gate, not once per program)

| rule | count | message | example programs |
|---|---|---|---|



## compiler

Status: ok, 88s.

Full output: [`compiler-20261013T213310Z.md`](compiler-20261013T213310Z.md)

| Field | Value |
|---|---|
| Timed emit repeats | 3 (median) |
| C compile | cc, tools/codegen_parity.cflags + -O2, compile+link |

check_ms is the front end plus the recording check (`--why-not-rewind`, no backend); emit_ms adds the C backend; cc_ms is one caged compile+link of the emitted C plus the codegen driver (it includes the cage's ~100 ms scope startup). A report, not a gate. Raw numbers: `compiler-20261013T213310Z.tsv`.

Totals over 204 compiled program(s): check 1457 ms, emit 1771 ms, C 211910 lines / 8967493 bytes, cc 50140 ms, binaries 33518096 bytes. 0 declined, 2 other non-ok.

| Program | Status | Check ms | Emit ms | C lines | C bytes | cc ms | Binary bytes |
|---|---|---|---|---|---|---|---|
| examples/ack.velo | ok | 7 | 7 | 62 | 1878 | 110 | 144584 |
| examples/align.velo | ok | 7 | 7 | 496 | 17832 | 211 | 153872 |
| examples/args_echo.velo | ok | 7 | 7 | 89 | 3100 | 109 | 145328 |
| examples/arithmetic.velo | ok | 6 | 7 | 127 | 4219 | 112 | 144744 |
| examples/array.velo | ok | 6 | 7 | 551 | 21596 | 209 | 163072 |
| examples/array_cross_container.velo | ok | 6 | 7 | 1821 | 67870 | 409 | 175688 |
| examples/array_cross_region.velo | ok | 6 | 6 | 1122 | 40953 | 310 | 167120 |
| examples/array_iteration.velo | ok | 5 | 6 | 306 | 11267 | 210 | 158704 |
| examples/async_await_loop.velo | ok | 6 | 8 | 383 | 13078 | 109 | 145272 |
| examples/async_await_reread.velo | ok | 6 | 6 | 371 | 12575 | 109 | 145272 |
| examples/async_await_scalar.velo | ok | 6 | 6 | 526 | 18531 | 109 | 149424 |
| examples/async_await_string.velo | ok | 5 | 6 | 396 | 14203 | 211 | 149488 |
| examples/async_bare_container.velo | ok | 6 | 6 | 424 | 15639 | 209 | 157984 |
| examples/async_bare_list.velo | ok | 6 | 6 | 420 | 15279 | 211 | 153712 |
| examples/async_bare_struct_containers.velo | ok | 6 | 7 | 741 | 28009 | 310 | 166376 |
| examples/async_file.velo | ok | 5 | 6 | 367 | 13821 | 210 | 163952 |
| examples/async_grandchild_byref_arg.velo | ok | 5 | 6 | 631 | 22924 | 212 | 153744 |
| examples/async_grandchildren.velo | ok | 5 | 6 | 768 | 27895 | 208 | 153600 |
| examples/async_guard.velo | ok | 6 | 6 | 235 | 7254 | 109 | 144896 |
| examples/async_match_collection.velo | ok | 6 | 6 | 154 | 4961 | 211 | 144864 |
| examples/async_math.velo | ok | 5 | 7 | 159 | 4959 | 108 | 144696 |
| examples/async_method.velo | ok | 6 | 6 | 458 | 16464 | 210 | 154112 |
| examples/async_nested_domains.velo | ok | 6 | 6 | 549 | 19331 | 211 | 149336 |
| examples/async_range.velo | ok | 6 | 6 | 170 | 5394 | 109 | 144744 |
| examples/async_struct.velo | ok | 5 | 6 | 230 | 7596 | 108 | 144920 |
| examples/async_struct_boundary.velo | ok | 5 | 6 | 434 | 15770 | 210 | 153664 |
| examples/async_struct_container.velo | ok | 5 | 6 | 449 | 16457 | 209 | 158032 |
| examples/async_struct_dict.velo | ok | 6 | 6 | 509 | 19432 | 311 | 162112 |
| examples/async_struct_graph.velo | ok | 6 | 6 | 592 | 20944 | 209 | 157968 |
| examples/async_struct_list.velo | ok | 6 | 6 | 429 | 15991 | 210 | 157768 |
| examples/async_struct_str.velo | ok | 5 | 6 | 439 | 16082 | 213 | 153728 |
| examples/async_struct_tree.velo | ok | 6 | 5 | 532 | 19493 | 208 | 158008 |
| examples/async_tally.velo | ok | 5 | 6 | 171 | 5653 | 210 | 149104 |
| examples/autograd_basic.velo | ok | 21 | 21 | 411 | 15129 | 209 | 163064 |
| examples/axis_reductions.velo | ok | 6 | 6 | 793 | 31771 | 310 | 171496 |
| examples/binary_trees.velo | ok | 6 | 5 | 212 | 7880 | 108 | 145000 |
| examples/bits.velo | ok | 6 | 8 | 322 | 14673 | 211 | 157840 |
| examples/booleans.velo | ok | 6 | 5 | 115 | 3857 | 109 | 144744 |
| examples/bubblesort.velo | ok | 6 | 6 | 263 | 10334 | 109 | 144952 |
| examples/bytes_basics.velo | ok | 6 | 7 | 349 | 12429 | 210 | 149712 |
| examples/chan_bounded.velo | ok | 6 | 6 | 543 | 18752 | 210 | 149432 |
| examples/chan_close.velo | ok | 5 | 5 | 192 | 6125 | 109 | 144800 |
| examples/chan_domain_match.velo | ok | 6 | 6 | 770 | 26997 | 210 | 157984 |
| examples/chan_forwarder.velo | ok | 5 | 6 | 748 | 26589 | 210 | 158016 |
| examples/chan_owner_backpressure.velo | ok | 6 | 6 | 479 | 16473 | 110 | 149344 |
| examples/chan_owner_feeds.velo | ok | 6 | 6 | 461 | 15835 | 108 | 149344 |
| examples/chan_owner_recv.velo | ok | 5 | 5 | 378 | 12813 | 108 | 144920 |
| examples/chan_producer_branches.velo | ok | 6 | 7 | 589 | 20578 | 209 | 149432 |
| examples/chan_recv_byref.velo | ok | 5 | 6 | 553 | 19774 | 211 | 149792 |
| examples/chan_sync_helper.velo | ok | 5 | 6 | 442 | 15185 | 109 | 149384 |
| examples/chan_two_consumers.velo | ok | 6 | 6 | 637 | 22410 | 209 | 149472 |
| examples/channels.velo | ok | 6 | 6 | 560 | 19912 | 211 | 149472 |
| examples/char_result.velo | ok | 5 | 6 | 46 | 1388 | 109 | 144544 |
| examples/classifier_serve.velo | ok | 118 | 172 | 24727 | 1134114 | 2911 | 595776 |
| examples/classifier_train.velo | ok | 52 | 63 | 10123 | 510394 | 1411 | 322176 |
| examples/closures.velo | ok | 6 | 6 | 188 | 6686 | 108 | 145528 |
| examples/command_args.velo | ok | 5 | 5 | 116 | 4701 | 110 | 148960 |
| examples/command_dispatch.velo | ok | 6 | 6 | 113 | 3580 | 108 | 144784 |
| examples/compile_reflection.velo | ok | 5 | 6 | 284 | 9138 | 108 | 145480 |
| examples/comprehension_iterables.velo | ok | 6 | 6 | 113 | 4353 | 213 | 149240 |
| examples/comprehensions.velo | ok | 6 | 6 | 206 | 7629 | 210 | 149304 |
| examples/concurrency.velo | ok | 5 | 6 | 275 | 9708 | 110 | 144872 |
| examples/const_generics.velo | ok | 6 | 6 | 130 | 4430 | 109 | 145528 |
| examples/const_tables.velo | ok | 6 | 6 | 244 | 9838 | 209 | 153296 |
| examples/control_flow.velo | ok | 6 | 6 | 80 | 2128 | 109 | 144632 |
| examples/coop_for.velo | ok | 5 | 5 | 86 | 2555 | 109 | 144544 |
| examples/coop_for_list.velo | ok | 6 | 6 | 126 | 4131 | 108 | 144808 |
| examples/coop_index_scan.velo | ok | 6 | 5 | 173 | 5610 | 109 | 144952 |
| examples/coop_loop.velo | ok | 5 | 5 | 86 | 2571 | 109 | 144544 |
| examples/coop_scan.velo | ok | 5 | 6 | 117 | 3667 | 109 | 144824 |
| examples/coop_search.velo | ok | 6 | 6 | 166 | 5257 | 110 | 144696 |
| examples/coop_set.velo | ok | 6 | 6 | 113 | 3599 | 108 | 144928 |
| examples/copy_on_write.velo | ok | 6 | 6 | 393 | 13963 | 211 | 149536 |
| examples/dataflow.velo | ok | 5 | 6 | 389 | 13768 | 109 | 149344 |
| examples/datasets_demo.velo | ok | 7 | 10 | 2799 | 117882 | 610 | 224480 |
| examples/datetime.velo | ok | 7 | 9 | 1917 | 80762 | 309 | 198256 |
| examples/default_args.velo | ok | 5 | 6 | 135 | 5698 | 210 | 149416 |
| examples/deferred_gate.velo | ok | 6 | 6 | 619 | 22190 | 210 | 154288 |
| examples/derive.velo | ok | 6 | 6 | 396 | 16055 | 210 | 158224 |
| examples/derive_iter.velo | ok | 6 | 8 | 1974 | 89144 | 409 | 174680 |
| examples/derive_name.velo | ok | 6 | 6 | 107 | 3951 | 109 | 145336 |
| examples/dict_compare.velo | ok | 6 | 8 | 236 | 8851 | 209 | 153576 |
| examples/dict_int_match.velo | ok | 5 | 6 | 95 | 3220 | 211 | 144960 |
| examples/dict_int_mutate.velo | ok | 5 | 6 | 175 | 6506 | 212 | 149208 |
| examples/dicts.velo | ok | 5 | 6 | 137 | 4845 | 210 | 149064 |
| examples/domain_deadline.velo | ok | 5 | 6 | 539 | 19399 | 210 | 150200 |
| examples/domain_escape_error.velo | ok | 6 | 6 | 854 | 32466 | 210 | 158432 |
| examples/domain_in_loop.velo | ok | 5 | 6 | 357 | 12377 | 109 | 145288 |
| examples/domain_sleep.velo | ok | 6 | 5 | 370 | 12645 | 109 | 145288 |
| examples/dotted.velo | ok | 6 | 7 | 65 | 2178 | 109 | 144640 |
| examples/double_buffer.velo | ok | 5 | 6 | 693 | 24321 | 211 | 158368 |
| examples/echo_server.velo | ok | 6 | 6 | 1117 | 41232 | 209 | 187064 |
| examples/elementwise_kernels.velo | ok | 10 | 11 | 513 | 22480 | 210 | 167512 |
| examples/entry_fallible_str_faults.velo | cc-failed | 6 | 5 | 200 | 7323 | - | - |
| examples/entry_none_result.velo | ok | 6 | 5 | 64 | 2045 | 109 | 145184 |
| examples/enum_main.velo | ok | 6 | 5 | 64 | 1904 | 109 | 144592 |
| examples/enums.velo | ok | 6 | 5 | 75 | 2426 | 110 | 144592 |
| examples/errors.velo | ok | 5 | 7 | 321 | 11403 | 108 | 145368 |
| examples/escape_join.velo | ok | 5 | 6 | 1006 | 36724 | 210 | 158592 |
| examples/expr_tree.velo | ok | 5 | 6 | 287 | 11121 | 108 | 148960 |
| examples/extern_bool.velo | ok | 6 | 6 | 105 | 3634 | 108 | 145384 |
| examples/extern_out.velo | ok | 5 | 6 | 315 | 10011 | 108 | 144928 |
| examples/extern_view.velo | ok | 6 | 6 | 293 | 10379 | 108 | 145576 |
| examples/fallible_generator.velo | ok | 5 | 6 | 745 | 27811 | 210 | 149400 |
| examples/fallible_tuple.velo | ok | 6 | 6 | 1007 | 38781 | 208 | 162152 |
| examples/fanout.velo | ok | 5 | 6 | 371 | 12719 | 108 | 145288 |
| examples/fanout_list.velo | ok | 6 | 5 | 418 | 14587 | 211 | 149608 |
| examples/field_defaults.velo | ok | 6 | 6 | 184 | 6320 | 108 | 145016 |
| examples/flags_enum.velo | ok | 5 | 6 | 87 | 2716 | 109 | 144592 |
| examples/functions.velo | ok | 6 | 6 | 79 | 2184 | 108 | 144664 |
| examples/gather_sum.velo | ok | 6 | 6 | 358 | 12462 | 109 | 145288 |
| examples/generator_tasks.velo | ok | 6 | 6 | 350 | 12550 | 210 | 149232 |
| examples/generic_struct_cross.velo | ok | 6 | 7 | 411 | 14843 | 210 | 153616 |
| examples/generic_struct_graph_cross.velo | ok | 6 | 6 | 496 | 19972 | 209 | 158032 |
| examples/generics.velo | ok | 5 | 6 | 217 | 7291 | 108 | 145072 |
| examples/grad_descent.velo | ok | 21 | 23 | 797 | 33737 | 411 | 176344 |
| examples/http_counter.velo | ok | 20 | 55 | 18967 | 860946 | 2312 | 483312 |
| examples/http_hello.velo | ok | 19 | 46 | 14729 | 665454 | 1709 | 411512 |
| examples/http_parse.velo | ok | 19 | 22 | 2833 | 135360 | 509 | 195360 |
| examples/http_response.velo | ok | 19 | 22 | 3727 | 162157 | 609 | 249120 |
| examples/http_routes.velo | ok | 19 | 55 | 18450 | 838583 | 2210 | 470824 |
| examples/inline_await.velo | ok | 5 | 6 | 370 | 12878 | 109 | 145288 |
| examples/lambda_in_async.velo | ok | 6 | 6 | 471 | 16319 | 109 | 149608 |
| examples/linked_list.velo | ok | 5 | 6 | 223 | 7910 | 108 | 144904 |
| examples/list_of_sums.velo | ok | 5 | 6 | 673 | 24965 | 209 | 157960 |
| examples/list_str_compare.velo | ok | 5 | 6 | 82 | 3537 | 211 | 149008 |
| examples/lists.velo | ok | 5 | 7 | 150 | 5102 | 108 | 144992 |
| examples/macro_item.velo | ok | 9 | 9 | 250 | 8151 | 109 | 145584 |
| examples/macro_procedural.velo | ok | 8 | 9 | 81 | 2933 | 109 | 145328 |
| examples/macro_template.velo | ok | 5 | 6 | 110 | 4324 | 110 | 145328 |
| examples/mandelbrot.velo | ok | 6 | 6 | 258 | 10190 | 109 | 144744 |
| examples/match_captures.velo | ok | 5 | 6 | 281 | 9643 | 109 | 144872 |
| examples/match_park.velo | ok | 6 | 6 | 95 | 2873 | 109 | 144544 |
| examples/match_strings.velo | ok | 6 | 7 | 107 | 3802 | 109 | 144824 |
| examples/math.velo | ok | 6 | 6 | 130 | 4344 | 109 | 144840 |
| examples/matmul.velo | ok | 6 | 7 | 1130 | 45693 | 311 | 172136 |
| examples/mixed_native.velo | ok | 5 | 6 | 239 | 7478 | 108 | 144912 |
| examples/model_roundtrip.velo | ok | 9 | 12 | 2721 | 125025 | 609 | 228840 |
| examples/multi_generic_struct_cross.velo | ok | 5 | 6 | 460 | 16680 | 211 | 153672 |
| examples/mutable_lists.velo | ok | 6 | 6 | 223 | 7953 | 108 | 144952 |
| examples/named_loop_async.velo | ok | 6 | 6 | 800 | 30515 | 210 | 158344 |
| examples/named_loop_sync.velo | ok | 6 | 6 | 482 | 23784 | 210 | 164416 |
| examples/nested_generics.velo | ok | 6 | 7 | 298 | 10868 | 211 | 149192 |
| examples/nqueens.velo | ok | 6 | 6 | 311 | 11035 | 108 | 145032 |
| examples/one_liners.velo | ok | 6 | 5 | 105 | 3148 | 109 | 144848 |
| examples/operators.velo | ok | 5 | 6 | 145 | 4770 | 108 | 144744 |
| examples/parallel_for_capture.velo | ok | 5 | 6 | 422 | 15229 | 210 | 153680 |
| examples/parallel_for_min.velo | ok | 5 | 6 | 363 | 12653 | 210 | 153624 |
| examples/parallel_for_nd.velo | ok | 6 | 7 | 491 | 17524 | 211 | 153768 |
| examples/paths.velo | ok | 7 | 8 | 1969 | 79445 | 410 | 179544 |
| examples/pattern_matching.velo | ok | 6 | 6 | 337 | 10628 | 109 | 145040 |
| examples/poll_loop.velo | ok | 6 | 6 | 83 | 2366 | 109 | 144544 |
| examples/print.velo | ok | 5 | 6 | 386 | 18045 | 311 | 170824 |
| examples/priority.velo | ok | 6 | 7 | 2054 | 74264 | 309 | 171440 |
| examples/protocol_await_result.velo | ok | 5 | 6 | 596 | 22108 | 210 | 158016 |
| examples/protocol_in_async.velo | ok | 5 | 6 | 561 | 20351 | 210 | 153832 |
| examples/protocol_list.velo | ok | 5 | 5 | 318 | 11402 | 109 | 145096 |
| examples/protocol_select.velo | ok | 5 | 6 | 642 | 23649 | 209 | 158016 |
| examples/protocol_spawn_arg.velo | ok | 6 | 5 | 588 | 21438 | 210 | 158016 |
| examples/query_as_demo.velo | cc-failed | 18 | 18 | 985 | 40999 | - | - |
| examples/random.velo | ok | 6 | 6 | 377 | 13300 | 109 | 145232 |
| examples/range.velo | ok | 6 | 6 | 195 | 7174 | 108 | 144744 |
| examples/raw_socket.velo | ok | 6 | 7 | 1422 | 54426 | 311 | 187112 |
| examples/read_input.velo | ok | 5 | 6 | 153 | 5552 | 109 | 160312 |
| examples/refine_narrow.velo | ok | 6 | 6 | 224 | 8292 | 109 | 149000 |
| examples/refine_of.velo | ok | 6 | 6 | 493 | 19197 | 210 | 149288 |
| examples/reflection.velo | ok | 5 | 5 | 85 | 2680 | 109 | 144864 |
| examples/regex.velo | ok | 6 | 6 | 364 | 13132 | 210 | 191776 |
| examples/secrets.velo | ok | 6 | 7 | 475 | 16527 | 109 | 145488 |
| examples/select.velo | ok | 6 | 6 | 434 | 15222 | 108 | 149336 |
| examples/select_multi_byref.velo | ok | 5 | 6 | 478 | 17523 | 211 | 150000 |
| examples/select_multi_byref_loop.velo | ok | 5 | 5 | 490 | 18127 | 210 | 150000 |
| examples/select_typed_cases.velo | ok | 6 | 6 | 563 | 20373 | 211 | 149624 |
| examples/sets.velo | ok | 5 | 5 | 69 | 2303 | 109 | 144992 |
| examples/shapes.velo | ok | 6 | 6 | 282 | 10038 | 109 | 145064 |
| examples/sizeof.velo | ok | 5 | 6 | 145 | 4407 | 108 | 144672 |
| examples/socket_accept_if.velo | ok | 6 | 6 | 1129 | 41998 | 208 | 187064 |
| examples/socket_owner_child.velo | ok | 5 | 6 | 1146 | 41699 | 208 | 182384 |
| examples/socket_write_after_close.velo | ok | 6 | 6 | 1109 | 41619 | 208 | 182480 |
| examples/sort.velo | ok | 5 | 6 | 769 | 27898 | 311 | 157368 |
| examples/sql_parse_demo.velo | ok | 8 | 11 | 3446 | 173972 | 711 | 226480 |
| examples/sqlite3.velo | ok | 7 | 7 | 891 | 32264 | 211 | 150200 |
| examples/str_comprehensions.velo | ok | 6 | 6 | 175 | 6903 | 212 | 149496 |
| examples/str_enum.velo | ok | 5 | 7 | 150 | 5528 | 109 | 145416 |
| examples/string_methods.velo | ok | 5 | 6 | 196 | 7016 | 210 | 149144 |
| examples/strings.velo | ok | 6 | 6 | 152 | 5240 | 212 | 145112 |
| examples/struct_invariant.velo | ok | 6 | 6 | 906 | 39512 | 209 | 157816 |
| examples/structs.velo | ok | 6 | 6 | 275 | 8914 | 109 | 145464 |
| examples/sum_await_result.velo | ok | 5 | 6 | 611 | 22300 | 210 | 153776 |
| examples/sum_in_async.velo | ok | 6 | 6 | 549 | 19204 | 210 | 149472 |
| examples/sum_select.velo | ok | 6 | 7 | 634 | 23274 | 208 | 153776 |
| examples/sum_spawn_arg.velo | ok | 6 | 6 | 663 | 24068 | 210 | 153864 |
| examples/sys.velo | ok | 6 | 6 | 123 | 4342 | 108 | 145008 |
| examples/task_result.velo | ok | 6 | 6 | 445 | 15903 | 211 | 149544 |
| examples/tcp_echo.velo | ok | 5 | 7 | 1095 | 40730 | 209 | 187064 |
| examples/tensor_kernels.velo | ok | 6 | 7 | 882 | 40985 | 410 | 184800 |
| examples/tensor_views.velo | ok | 6 | 6 | 481 | 21965 | 210 | 162592 |
| examples/text_scan.velo | ok | 6 | 6 | 226 | 8070 | 109 | 144968 |
| examples/tls_echo.velo | ok | 7 | 9 | 3533 | 138072 | 509 | 244640 |
| examples/traffic_light.velo | ok | 5 | 5 | 108 | 3354 | 109 | 144544 |
| examples/tuples.velo | ok | 6 | 6 | 240 | 8063 | 109 | 144952 |
| examples/types.velo | ok | 5 | 6 | 141 | 4767 | 109 | 145048 |
| examples/valuetask_in_async.velo | ok | 5 | 6 | 458 | 16202 | 210 | 149552 |
| examples/varargs.velo | ok | 5 | 6 | 221 | 8353 | 210 | 149640 |
| examples/write_file.velo | ok | 6 | 6 | 396 | 15424 | 211 | 164496 |
| examples/ws_echo.velo | ok | 35 | 81 | 23430 | 1047063 | 2710 | 557808 |

#### Delta vs 0.1.0

Baseline: `compiler-20261013T211228Z.tsv`. Cells are baseline -> current. A report, not a gate.

| Key | check_ms | emit_ms | c_bytes | cc_ms | bin_bytes |
|---|---|---|---|---|---|
| examples/ack.velo | 6 -> 7 (+16.7%) | 105 -> 7 (-93.3%) | 1767 -> 1878 (+6.3%) | 109 -> 110 (+0.9%) | 102112 -> 144584 (+41.6%) |
| examples/align.velo | 6 -> 7 (+16.7%) | 5 -> 7 (+40.0%) | 16427 -> 17832 (+8.6%) | 108 -> 211 (+95.4%) | 107088 -> 153872 (+43.7%) |
| examples/args_echo.velo | 6 -> 7 (+16.7%) | 6 -> 7 (+16.7%) | 2971 -> 3100 (+4.3%) | 108 -> 109 (+0.9%) | 102440 -> 145328 (+41.9%) |
| examples/arithmetic.velo | 6 -> 6 (+0.0%) | 5 -> 7 (+40.0%) | 3779 -> 4219 (+11.6%) | 108 -> 112 (+3.7%) | 102176 -> 144744 (+41.7%) |
| examples/array.velo | 6 -> 6 (+0.0%) | 6 -> 7 (+16.7%) | 20221 -> 21596 (+6.8%) | 209 -> 209 (+0.0%) | 120184 -> 163072 (+35.7%) |
| examples/array_cross_container.velo | 11 -> 6 (-45.5%) | 7 -> 7 (+0.0%) | 62524 -> 67870 (+8.6%) | 310 -> 409 (+31.9%) | 128760 -> 175688 (+36.4%) |
| examples/array_cross_region.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 37414 -> 40953 (+9.5%) | 209 -> 310 (+48.3%) | 120136 -> 167120 (+39.1%) |
| examples/array_iteration.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 10761 -> 11267 (+4.7%) | 211 -> 210 (-0.5%) | 115872 -> 158704 (+37.0%) |
| examples/async_await_loop.velo | 6 -> 6 (+0.0%) | 6 -> 8 (+33.3%) | 11798 -> 13078 (+10.8%) | 108 -> 109 (+0.9%) | 106696 -> 145272 (+36.2%) |
| examples/async_await_reread.velo | 6 -> 6 (+0.0%) | 5 -> 6 (+20.0%) | 11595 -> 12575 (+8.5%) | 109 -> 109 (+0.0%) | 106696 -> 145272 (+36.2%) |
| examples/async_await_scalar.velo | 8 -> 6 (-25.0%) | 6 -> 6 (+0.0%) | 16809 -> 18531 (+10.2%) | 108 -> 109 (+0.9%) | 110848 -> 149424 (+34.8%) |
| examples/async_await_string.velo | 7 -> 5 (-28.6%) | 5 -> 6 (+20.0%) | 13186 -> 14203 (+7.7%) | 210 -> 211 (+0.5%) | 106848 -> 149488 (+39.9%) |
| examples/async_bare_container.velo | 7 -> 6 (-14.3%) | 6 -> 6 (+0.0%) | 14332 -> 15639 (+9.1%) | 209 -> 209 (+0.0%) | 111064 -> 157984 (+42.2%) |
| examples/async_bare_list.velo | 7 -> 6 (-14.3%) | 6 -> 6 (+0.0%) | 14177 -> 15279 (+7.8%) | 210 -> 211 (+0.5%) | 106936 -> 153712 (+43.7%) |
| examples/async_bare_struct_containers.velo | 9 -> 6 (-33.3%) | 6 -> 7 (+16.7%) | 25780 -> 28009 (+8.6%) | 209 -> 310 (+48.3%) | 115368 -> 166376 (+44.2%) |
| examples/async_file.velo | 7 -> 5 (-28.6%) | 5 -> 6 (+20.0%) | 13260 -> 13821 (+4.2%) | 208 -> 210 (+1.0%) | 121416 -> 163952 (+35.0%) |
| examples/async_grandchild_byref_arg.velo | 11 -> 5 (-54.5%) | 5 -> 6 (+20.0%) | 21075 -> 22924 (+8.8%) | 211 -> 212 (+0.5%) | 111056 -> 153744 (+38.4%) |
| examples/async_grandchildren.velo | 11 -> 5 (-54.5%) | 5 -> 6 (+20.0%) | 25428 -> 27895 (+9.7%) | 211 -> 208 (-1.4%) | 110928 -> 153600 (+38.5%) |
| examples/async_guard.velo | 11 -> 6 (-45.5%) | 6 -> 6 (+0.0%) | 6962 -> 7254 (+4.2%) | 109 -> 109 (+0.0%) | 102344 -> 144896 (+41.6%) |
| examples/async_match_collection.velo | 9 -> 6 (-33.3%) | 6 -> 6 (+0.0%) | 4851 -> 4961 (+2.3%) | 109 -> 211 (+93.6%) | 106408 -> 144864 (+36.1%) |
| examples/async_math.velo | 12 -> 5 (-58.3%) | 6 -> 7 (+16.7%) | 4551 -> 4959 (+9.0%) | 109 -> 108 (-0.9%) | 102176 -> 144696 (+41.6%) |
| examples/async_method.velo | 7 -> 6 (-14.3%) | 6 -> 6 (+0.0%) | 13391 -> 16464 (+22.9%) | 109 -> 210 (+92.7%) | 107008 -> 154112 (+44.0%) |
| examples/async_nested_domains.velo | 11 -> 6 (-45.5%) | 6 -> 6 (+0.0%) | 17790 -> 19331 (+8.7%) | 109 -> 211 (+93.6%) | 106664 -> 149336 (+40.0%) |
| examples/async_range.velo | 10 -> 6 (-40.0%) | 6 -> 6 (+0.0%) | 4886 -> 5394 (+10.4%) | 108 -> 109 (+0.9%) | 102176 -> 144744 (+41.7%) |
| examples/async_struct.velo | 12 -> 5 (-58.3%) | 6 -> 6 (+0.0%) | 6390 -> 7596 (+18.9%) | 109 -> 108 (-0.9%) | 102280 -> 144920 (+41.7%) |
| examples/async_struct_boundary.velo | 7 -> 5 (-28.6%) | 5 -> 6 (+20.0%) | 14564 -> 15770 (+8.3%) | 109 -> 210 (+92.7%) | 106880 -> 153664 (+43.8%) |
| examples/async_struct_container.velo | 7 -> 5 (-28.6%) | 6 -> 6 (+0.0%) | 15044 -> 16457 (+9.4%) | 210 -> 209 (-0.5%) | 111072 -> 158032 (+42.3%) |
| examples/async_struct_dict.velo | 7 -> 6 (-14.3%) | 6 -> 6 (+0.0%) | 18000 -> 19432 (+8.0%) | 208 -> 311 (+49.5%) | 111080 -> 162112 (+45.9%) |
| examples/async_struct_graph.velo | 7 -> 6 (-14.3%) | 5 -> 6 (+20.0%) | 18772 -> 20944 (+11.6%) | 211 -> 209 (-0.9%) | 106888 -> 157968 (+47.8%) |
| examples/async_struct_list.velo | 8 -> 6 (-25.0%) | 6 -> 6 (+0.0%) | 14425 -> 15991 (+10.9%) | 210 -> 210 (+0.0%) | 106936 -> 157768 (+47.5%) |
| examples/async_struct_str.velo | 7 -> 5 (-28.6%) | 6 -> 6 (+0.0%) | 14766 -> 16082 (+8.9%) | 210 -> 213 (+1.4%) | 106896 -> 153728 (+43.8%) |
| examples/async_struct_tree.velo | 7 -> 6 (-14.3%) | 5 -> 5 (+0.0%) | 18258 -> 19493 (+6.8%) | 211 -> 208 (-1.4%) | 106928 -> 158008 (+47.8%) |
| examples/async_tally.velo | 14 -> 5 (-64.3%) | 6 -> 6 (+0.0%) | 5296 -> 5653 (+6.7%) | 109 -> 210 (+92.7%) | 106512 -> 149104 (+40.0%) |
| examples/autograd_basic.velo | 16 -> 21 (+31.2%) | 16 -> 21 (+31.2%) | 14234 -> 15129 (+6.3%) | 210 -> 209 (-0.5%) | 116080 -> 163064 (+40.5%) |
| examples/axis_reductions.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 29131 -> 31771 (+9.1%) | 311 -> 310 (-0.3%) | 124504 -> 171496 (+37.7%) |
| examples/binary_trees.velo | 5 -> 6 (+20.0%) | 13 -> 5 (-61.5%) | 6973 -> 7880 (+13.0%) | 109 -> 108 (-0.9%) | 102408 -> 145000 (+41.6%) |
| examples/bits.velo | 6 -> 6 (+0.0%) | 6 -> 8 (+33.3%) | 13682 -> 14673 (+7.2%) | 210 -> 211 (+0.5%) | 119088 -> 157840 (+32.5%) |
| examples/booleans.velo | 6 -> 6 (+0.0%) | 6 -> 5 (-16.7%) | 3372 -> 3857 (+14.4%) | 109 -> 109 (+0.0%) | 102176 -> 144744 (+41.7%) |
| examples/bubblesort.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 9757 -> 10334 (+5.9%) | 109 -> 109 (+0.0%) | 102320 -> 144952 (+41.7%) |
| examples/bytes_basics.velo | new | new | new | new | new |
| examples/chan_bounded.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 17259 -> 18752 (+8.7%) | 109 -> 210 (+92.7%) | 111448 -> 149432 (+34.1%) |
| examples/chan_close.velo | 6 -> 5 (-16.7%) | 7 -> 5 (-28.6%) | 5778 -> 6125 (+6.0%) | 109 -> 109 (+0.0%) | 106872 -> 144800 (+35.5%) |
| examples/chan_domain_match.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 24668 -> 26997 (+9.4%) | 109 -> 210 (+92.7%) | 111840 -> 157984 (+41.3%) |
| examples/chan_forwarder.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 23918 -> 26589 (+11.2%) | 210 -> 210 (+0.0%) | 115912 -> 158016 (+36.3%) |
| examples/chan_owner_backpressure.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 15293 -> 16473 (+7.7%) | 108 -> 110 (+1.9%) | 111360 -> 149344 (+34.1%) |
| examples/chan_owner_feeds.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 14765 -> 15835 (+7.2%) | 109 -> 108 (-0.9%) | 111360 -> 149344 (+34.1%) |
| examples/chan_owner_recv.velo | 6 -> 5 (-16.7%) | 6 -> 5 (-16.7%) | 12023 -> 12813 (+6.6%) | 108 -> 108 (+0.0%) | 106984 -> 144920 (+35.5%) |
| examples/chan_producer_branches.velo | 6 -> 6 (+0.0%) | 5 -> 7 (+40.0%) | 19007 -> 20578 (+8.3%) | 108 -> 209 (+93.5%) | 111448 -> 149432 (+34.1%) |
| examples/chan_recv_byref.velo | 5 -> 5 (+0.0%) | 5 -> 6 (+20.0%) | 18167 -> 19774 (+8.8%) | 108 -> 211 (+95.4%) | 111752 -> 149792 (+34.0%) |
| examples/chan_sync_helper.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 14207 -> 15185 (+6.9%) | 109 -> 109 (+0.0%) | 111400 -> 149384 (+34.1%) |
| examples/chan_two_consumers.velo | 6 -> 6 (+0.0%) | 5 -> 6 (+20.0%) | 20573 -> 22410 (+8.9%) | 109 -> 209 (+91.7%) | 111488 -> 149472 (+34.1%) |
| examples/channels.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 18243 -> 19912 (+9.1%) | 109 -> 211 (+93.6%) | 111488 -> 149472 (+34.1%) |
| examples/char_result.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 1377 -> 1388 (+0.8%) | 109 -> 109 (+0.0%) | 102072 -> 144544 (+41.6%) |
| examples/classifier_serve.velo | 35 -> 118 (+237.1%) | 101 -> 172 (+70.3%) | 444550 -> 1134114 (+155.1%) | 1412 -> 2911 (+106.2%) | 315744 -> 595776 (+88.7%) |
| examples/classifier_train.velo | 45 -> 52 (+15.6%) | 89 -> 63 (-29.2%) | 450190 -> 510394 (+13.4%) | 1312 -> 1411 (+7.5%) | 267424 -> 322176 (+20.5%) |
| examples/closures.velo | 6 -> 6 (+0.0%) | 5 -> 6 (+20.0%) | 6457 -> 6686 (+3.5%) | 109 -> 108 (-0.9%) | 102640 -> 145528 (+41.8%) |
| examples/command_args.velo | 6 -> 5 (-16.7%) | 6 -> 5 (-16.7%) | 4119 -> 4701 (+14.1%) | 108 -> 110 (+1.9%) | 106408 -> 148960 (+40.0%) |
| examples/command_dispatch.velo | 7 -> 6 (-14.3%) | 6 -> 6 (+0.0%) | 3514 -> 3580 (+1.9%) | 109 -> 108 (-0.9%) | 102232 -> 144784 (+41.6%) |
| examples/compile_reflection.velo | 6 -> 5 (-16.7%) | 7 -> 6 (-14.3%) | 8414 -> 9138 (+8.6%) | 109 -> 108 (-0.9%) | 102560 -> 145480 (+41.8%) |
| examples/comprehension_iterables.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 3935 -> 4353 (+10.6%) | 211 -> 213 (+0.9%) | 106408 -> 149240 (+40.3%) |
| examples/comprehensions.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 7152 -> 7629 (+6.7%) | 109 -> 210 (+92.7%) | 106464 -> 149304 (+40.2%) |
| examples/concurrency.velo | 7 -> 5 (-28.6%) | 6 -> 6 (+0.0%) | 8840 -> 9708 (+9.8%) | 108 -> 110 (+1.9%) | 102256 -> 144872 (+41.7%) |
| examples/const_generics.velo | 6 -> 6 (+0.0%) | 5 -> 6 (+20.0%) | 4119 -> 4430 (+7.6%) | 108 -> 109 (+0.9%) | 102680 -> 145528 (+41.7%) |
| examples/const_tables.velo | 6 -> 6 (+0.0%) | 5 -> 6 (+20.0%) | 8759 -> 9838 (+12.3%) | 214 -> 209 (-2.3%) | 110712 -> 153296 (+38.5%) |
| examples/control_flow.velo | 6 -> 6 (+0.0%) | 5 -> 6 (+20.0%) | 1864 -> 2128 (+14.2%) | 109 -> 109 (+0.0%) | 102160 -> 144632 (+41.6%) |
| examples/coop_for.velo | 6 -> 5 (-16.7%) | 6 -> 5 (-16.7%) | 2511 -> 2555 (+1.8%) | 108 -> 109 (+0.9%) | 102072 -> 144544 (+41.6%) |
| examples/coop_for_list.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 3927 -> 4131 (+5.2%) | 110 -> 108 (-1.8%) | 102256 -> 144808 (+41.6%) |
| examples/coop_index_scan.velo | 6 -> 6 (+0.0%) | 6 -> 5 (-16.7%) | 5138 -> 5610 (+9.2%) | 108 -> 109 (+0.9%) | 102320 -> 144952 (+41.7%) |
| examples/coop_loop.velo | 6 -> 5 (-16.7%) | 6 -> 5 (-16.7%) | 2516 -> 2571 (+2.2%) | 111 -> 109 (-1.8%) | 102072 -> 144544 (+41.6%) |
| examples/coop_scan.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 3474 -> 3667 (+5.6%) | 108 -> 109 (+0.9%) | 102272 -> 144824 (+41.6%) |
| examples/coop_search.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 4926 -> 5257 (+6.7%) | 108 -> 110 (+1.9%) | 102176 -> 144696 (+41.6%) |
| examples/coop_set.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 3362 -> 3599 (+7.0%) | 108 -> 108 (+0.0%) | 102216 -> 144928 (+41.8%) |
| examples/copy_on_write.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 12699 -> 13963 (+10.0%) | 108 -> 211 (+95.4%) | 106896 -> 149536 (+39.9%) |
| examples/dataflow.velo | 7 -> 5 (-28.6%) | 5 -> 6 (+20.0%) | 12447 -> 13768 (+10.6%) | 108 -> 109 (+0.9%) | 106672 -> 149344 (+40.0%) |
| examples/datasets_demo.velo | 14 -> 7 (-50.0%) | 37 -> 10 (-73.0%) | 110503 -> 117882 (+6.7%) | 510 -> 610 (+19.6%) | 173496 -> 224480 (+29.4%) |
| examples/datetime.velo | 7 -> 7 (+0.0%) | 9 -> 9 (+0.0%) | 56697 -> 80762 (+42.4%) | 310 -> 309 (-0.3%) | 133264 -> 198256 (+48.8%) |
| examples/default_args.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 5351 -> 5698 (+6.5%) | 211 -> 210 (-0.5%) | 106576 -> 149416 (+40.2%) |
| examples/deferred_gate.velo | 16 -> 6 (-62.5%) | 6 -> 6 (+0.0%) | 20161 -> 22190 (+10.1%) | 211 -> 210 (-0.5%) | 111264 -> 154288 (+38.7%) |
| examples/derive.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 12994 -> 16055 (+23.6%) | 210 -> 210 (+0.0%) | 111120 -> 158224 (+42.4%) |
| examples/derive_iter.velo | 6 -> 6 (+0.0%) | 8 -> 8 (+0.0%) | 78121 -> 89144 (+14.1%) | 309 -> 409 (+32.4%) | 127520 -> 174680 (+37.0%) |
| examples/derive_name.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 3476 -> 3951 (+13.7%) | 109 -> 109 (+0.0%) | 106584 -> 145336 (+36.4%) |
| examples/dict_compare.velo | 6 -> 6 (+0.0%) | 6 -> 8 (+33.3%) | 8446 -> 8851 (+4.8%) | 209 -> 209 (+0.0%) | 110864 -> 153576 (+38.5%) |
| examples/dict_int_match.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 3121 -> 3220 (+3.2%) | 109 -> 211 (+93.6%) | 102304 -> 144960 (+41.7%) |
| examples/dict_int_mutate.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 5974 -> 6506 (+8.9%) | 108 -> 212 (+96.3%) | 102408 -> 149208 (+45.7%) |
| examples/dicts.velo | 5 -> 5 (+0.0%) | 5 -> 6 (+20.0%) | 4259 -> 4845 (+13.8%) | 210 -> 210 (+0.0%) | 106472 -> 149064 (+40.0%) |
| examples/domain_deadline.velo | 57 -> 5 (-91.2%) | 5 -> 6 (+20.0%) | 17790 -> 19399 (+9.0%) | 108 -> 210 (+94.4%) | 111360 -> 150200 (+34.9%) |
| examples/domain_escape_error.velo | 209 -> 6 (-97.1%) | 6 -> 6 (+0.0%) | 27888 -> 32466 (+16.4%) | 210 -> 210 (+0.0%) | 115296 -> 158432 (+37.4%) |
| examples/domain_in_loop.velo | 7 -> 5 (-28.6%) | 7 -> 6 (-14.3%) | 11038 -> 12377 (+12.1%) | 110 -> 109 (-0.9%) | 102616 -> 145288 (+41.6%) |
| examples/domain_sleep.velo | 8 -> 6 (-25.0%) | 7 -> 5 (-28.6%) | 11569 -> 12645 (+9.3%) | 108 -> 109 (+0.9%) | 106712 -> 145288 (+36.1%) |
| examples/dotted.velo | 6 -> 6 (+0.0%) | 6 -> 7 (+16.7%) | 1812 -> 2178 (+20.2%) | 110 -> 109 (-0.9%) | 102160 -> 144640 (+41.6%) |
| examples/double_buffer.velo | 7 -> 5 (-28.6%) | 7 -> 6 (-14.3%) | 21985 -> 24321 (+10.6%) | 213 -> 211 (-0.9%) | 116024 -> 158368 (+36.5%) |
| examples/echo_server.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 38195 -> 41232 (+8.0%) | 208 -> 209 (+0.5%) | 135576 -> 187064 (+38.0%) |
| examples/elementwise_kernels.velo | 8 -> 10 (+25.0%) | 8 -> 11 (+37.5%) | 19971 -> 22480 (+12.6%) | 211 -> 210 (-0.5%) | 120536 -> 167512 (+39.0%) |
| examples/entry_fallible_str_faults.velo | - -> 6 | 6 -> 5 (-16.7%) | 6864 -> 7323 (+6.7%) | - -> - | - -> - |
| examples/entry_none_result.velo | new | new | new | new | new |
| examples/enum_main.velo | 6 -> 6 (+0.0%) | 6 -> 5 (-16.7%) | 1871 -> 1904 (+1.8%) | 108 -> 109 (+0.9%) | 102112 -> 144592 (+41.6%) |
| examples/enums.velo | 6 -> 6 (+0.0%) | 6 -> 5 (-16.7%) | 2404 -> 2426 (+0.9%) | 110 -> 110 (+0.0%) | 102112 -> 144592 (+41.6%) |
| examples/errors.velo | 6 -> 5 (-16.7%) | 7 -> 7 (+0.0%) | 11315 -> 11403 (+0.8%) | 109 -> 108 (-0.9%) | 102480 -> 145368 (+41.9%) |
| examples/escape_join.velo | 14 -> 5 (-64.3%) | 7 -> 6 (-14.3%) | 34115 -> 36724 (+7.6%) | 211 -> 210 (-0.5%) | 115448 -> 158592 (+37.4%) |
| examples/expr_tree.velo | 6 -> 5 (-16.7%) | 7 -> 6 (-14.3%) | 10511 -> 11121 (+5.8%) | 108 -> 108 (+0.0%) | 106408 -> 148960 (+40.0%) |
| examples/extern_bool.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 3343 -> 3634 (+8.7%) | 108 -> 108 (+0.0%) | 102544 -> 145384 (+41.8%) |
| examples/extern_out.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 7810 -> 10011 (+28.2%) | 109 -> 108 (-0.9%) | 102384 -> 144928 (+41.6%) |
| examples/extern_view.velo | 6 -> 6 (+0.0%) | 5 -> 6 (+20.0%) | 9509 -> 10379 (+9.1%) | 109 -> 108 (-0.9%) | 102592 -> 145576 (+41.9%) |
| examples/fallible_generator.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 26371 -> 27811 (+5.5%) | 211 -> 210 (-0.5%) | 106768 -> 149400 (+39.9%) |
| examples/fallible_tuple.velo | new | new | new | new | new |
| examples/fanout.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 11459 -> 12719 (+11.0%) | 109 -> 108 (-0.9%) | 106712 -> 145288 (+36.1%) |
| examples/fanout_list.velo | 6 -> 6 (+0.0%) | 6 -> 5 (-16.7%) | 13157 -> 14587 (+10.9%) | 108 -> 211 (+95.4%) | 106872 -> 149608 (+40.0%) |
| examples/field_defaults.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 5496 -> 6320 (+15.0%) | 109 -> 108 (-0.9%) | 102376 -> 145016 (+41.7%) |
| examples/flags_enum.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 2460 -> 2716 (+10.4%) | 109 -> 109 (+0.0%) | 102112 -> 144592 (+41.6%) |
| examples/functions.velo | 6 -> 6 (+0.0%) | 9 -> 6 (-33.3%) | 1976 -> 2184 (+10.5%) | 109 -> 108 (-0.9%) | 102184 -> 144664 (+41.6%) |
| examples/gather_sum.velo | 6 -> 6 (+0.0%) | 5 -> 6 (+20.0%) | 11201 -> 12462 (+11.3%) | 109 -> 109 (+0.0%) | 102616 -> 145288 (+41.6%) |
| examples/generator_tasks.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 11507 -> 12550 (+9.1%) | 109 -> 210 (+92.7%) | 106600 -> 149232 (+40.0%) |
| examples/generic_struct_cross.velo | 7 -> 6 (-14.3%) | 6 -> 7 (+16.7%) | 13739 -> 14843 (+8.0%) | 108 -> 210 (+94.4%) | 106872 -> 153616 (+43.7%) |
| examples/generic_struct_graph_cross.velo | 7 -> 6 (-14.3%) | 6 -> 6 (+0.0%) | 18279 -> 19972 (+9.3%) | 210 -> 209 (-0.5%) | 107000 -> 158032 (+47.7%) |
| examples/generics.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 6195 -> 7291 (+17.7%) | 109 -> 108 (-0.9%) | 102480 -> 145072 (+41.6%) |
| examples/grad_descent.velo | 17 -> 21 (+23.5%) | 17 -> 23 (+35.3%) | 32022 -> 33737 (+5.4%) | 410 -> 411 (+0.2%) | 133456 -> 176344 (+32.1%) |
| examples/http_counter.velo | new | new | new | new | new |
| examples/http_hello.velo | 29 -> 19 (-34.5%) | 11 -> 46 (+318.2%) | 135243 -> 665454 (+392.0%) | 609 -> 1709 (+180.6%) | 181568 -> 411512 (+126.6%) |
| examples/http_parse.velo | 8 -> 19 (+137.5%) | 9 -> 22 (+144.4%) | 45654 -> 135360 (+196.5%) | 308 -> 509 (+65.3%) | 123496 -> 195360 (+58.2%) |
| examples/http_response.velo | 8 -> 19 (+137.5%) | 9 -> 22 (+144.4%) | 46013 -> 162157 (+252.4%) | 411 -> 609 (+48.2%) | 132232 -> 249120 (+88.4%) |
| examples/http_routes.velo | new | new | new | new | new |
| examples/inline_await.velo | 6 -> 5 (-16.7%) | 5 -> 6 (+20.0%) | 11607 -> 12878 (+11.0%) | 110 -> 109 (-0.9%) | 106712 -> 145288 (+36.1%) |
| examples/lambda_in_async.velo | 7 -> 6 (-14.3%) | 6 -> 6 (+0.0%) | 15037 -> 16319 (+8.5%) | 109 -> 109 (+0.0%) | 106968 -> 149608 (+39.9%) |
| examples/linked_list.velo | 6 -> 5 (-16.7%) | 5 -> 6 (+20.0%) | 7098 -> 7910 (+11.4%) | 110 -> 108 (-1.8%) | 102360 -> 144904 (+41.6%) |
| examples/list_of_sums.velo | 7 -> 5 (-28.6%) | 6 -> 6 (+0.0%) | 22958 -> 24965 (+8.7%) | 212 -> 209 (-1.4%) | 111016 -> 157960 (+42.3%) |
| examples/list_str_compare.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 3493 -> 3537 (+1.3%) | 211 -> 211 (+0.0%) | 106408 -> 149008 (+40.0%) |
| examples/lists.velo | 5 -> 5 (+0.0%) | 5 -> 7 (+40.0%) | 4448 -> 5102 (+14.7%) | 108 -> 108 (+0.0%) | 102360 -> 144992 (+41.6%) |
| examples/macro_item.velo | 6 -> 9 (+50.0%) | 6 -> 9 (+50.0%) | 7279 -> 8151 (+12.0%) | 109 -> 109 (+0.0%) | 102696 -> 145584 (+41.8%) |
| examples/macro_procedural.velo | 6 -> 8 (+33.3%) | 6 -> 9 (+50.0%) | 2544 -> 2933 (+15.3%) | 108 -> 109 (+0.9%) | 102536 -> 145328 (+41.7%) |
| examples/macro_template.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 3643 -> 4324 (+18.7%) | 109 -> 110 (+0.9%) | 106632 -> 145328 (+36.3%) |
| examples/mandelbrot.velo | 6 -> 6 (+0.0%) | 5 -> 6 (+20.0%) | 9414 -> 10190 (+8.2%) | 108 -> 109 (+0.9%) | 102176 -> 144744 (+41.7%) |
| examples/match_captures.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 8731 -> 9643 (+10.4%) | 108 -> 109 (+0.9%) | 102320 -> 144872 (+41.6%) |
| examples/match_park.velo | 7 -> 6 (-14.3%) | 6 -> 6 (+0.0%) | 2774 -> 2873 (+3.6%) | 109 -> 109 (+0.0%) | 102072 -> 144544 (+41.6%) |
| examples/match_strings.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 3352 -> 3802 (+13.4%) | 108 -> 109 (+0.9%) | 106368 -> 144824 (+36.2%) |
| examples/math.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 3625 -> 4344 (+19.8%) | 109 -> 109 (+0.0%) | 102272 -> 144840 (+41.6%) |
| examples/matmul.velo | 7 -> 6 (-14.3%) | 7 -> 7 (+0.0%) | 40070 -> 45693 (+14.0%) | 311 -> 311 (+0.0%) | 125152 -> 172136 (+37.5%) |
| examples/mixed_native.velo | 9 -> 5 (-44.4%) | 6 -> 6 (+0.0%) | 6818 -> 7478 (+9.7%) | 109 -> 108 (-0.9%) | 102328 -> 144912 (+41.6%) |
| examples/model_roundtrip.velo | 10 -> 9 (-10.0%) | 14 -> 12 (-14.3%) | 114907 -> 125025 (+8.8%) | 611 -> 609 (-0.3%) | 177904 -> 228840 (+28.6%) |
| examples/multi_generic_struct_cross.velo | 7 -> 5 (-28.6%) | 5 -> 6 (+20.0%) | 15409 -> 16680 (+8.2%) | 110 -> 211 (+91.8%) | 106896 -> 153672 (+43.8%) |
| examples/mutable_lists.velo | 6 -> 6 (+0.0%) | 5 -> 6 (+20.0%) | 7150 -> 7953 (+11.2%) | 108 -> 108 (+0.0%) | 102368 -> 144952 (+41.6%) |
| examples/named_loop_async.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 23499 -> 30515 (+29.9%) | 211 -> 210 (-0.5%) | 111264 -> 158344 (+42.3%) |
| examples/named_loop_sync.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 22539 -> 23784 (+5.5%) | 211 -> 210 (-0.5%) | 121584 -> 164416 (+35.2%) |
| examples/nested_generics.velo | 6 -> 6 (+0.0%) | 5 -> 7 (+40.0%) | 10043 -> 10868 (+8.2%) | 211 -> 211 (+0.0%) | 106600 -> 149192 (+40.0%) |
| examples/nqueens.velo | 8 -> 6 (-25.0%) | 6 -> 6 (+0.0%) | 10552 -> 11035 (+4.6%) | 108 -> 108 (+0.0%) | 102400 -> 145032 (+41.6%) |
| examples/one_liners.velo | 6 -> 6 (+0.0%) | 5 -> 5 (+0.0%) | 2821 -> 3148 (+11.6%) | 109 -> 109 (+0.0%) | 102256 -> 144848 (+41.7%) |
| examples/operators.velo | 5 -> 5 (+0.0%) | 5 -> 6 (+20.0%) | 4321 -> 4770 (+10.4%) | 109 -> 108 (-0.9%) | 102176 -> 144744 (+41.7%) |
| examples/parallel_for_capture.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 14485 -> 15229 (+5.1%) | 210 -> 210 (+0.0%) | 106944 -> 153680 (+43.7%) |
| examples/parallel_for_min.velo | 6 -> 5 (-16.7%) | 7 -> 6 (-14.3%) | 11949 -> 12653 (+5.9%) | 211 -> 210 (-0.5%) | 106896 -> 153624 (+43.7%) |
| examples/parallel_for_nd.velo | 7 -> 6 (-14.3%) | 7 -> 7 (+0.0%) | 16697 -> 17524 (+5.0%) | 210 -> 211 (+0.5%) | 106976 -> 153768 (+43.7%) |
| examples/paths.velo | 6 -> 7 (+16.7%) | 18 -> 8 (-55.6%) | 68730 -> 79445 (+15.6%) | 310 -> 410 (+32.3%) | 136720 -> 179544 (+31.3%) |
| examples/pattern_matching.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 10397 -> 10628 (+2.2%) | 109 -> 109 (+0.0%) | 102488 -> 145040 (+41.5%) |
| examples/poll_loop.velo | 19 -> 6 (-68.4%) | 6 -> 6 (+0.0%) | 2311 -> 2366 (+2.4%) | 109 -> 109 (+0.0%) | 102072 -> 144544 (+41.6%) |
| examples/print.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 16437 -> 18045 (+9.8%) | 209 -> 311 (+48.8%) | 123736 -> 170824 (+38.1%) |
| examples/priority.velo | 12 -> 6 (-50.0%) | 7 -> 7 (+0.0%) | 67348 -> 74264 (+10.3%) | 210 -> 309 (+47.1%) | 124360 -> 171440 (+37.9%) |
| examples/protocol_await_result.velo | 7 -> 5 (-28.6%) | 6 -> 6 (+0.0%) | 20468 -> 22108 (+8.0%) | 210 -> 210 (+0.0%) | 106976 -> 158016 (+47.7%) |
| examples/protocol_in_async.velo | 7 -> 5 (-28.6%) | 6 -> 6 (+0.0%) | 18478 -> 20351 (+10.1%) | 109 -> 210 (+92.7%) | 106944 -> 153832 (+43.8%) |
| examples/protocol_list.velo | 6 -> 5 (-16.7%) | 6 -> 5 (-16.7%) | 10274 -> 11402 (+11.0%) | 109 -> 109 (+0.0%) | 102472 -> 145096 (+41.6%) |
| examples/protocol_select.velo | 7 -> 5 (-28.6%) | 6 -> 6 (+0.0%) | 22032 -> 23649 (+7.3%) | 211 -> 209 (-0.9%) | 106976 -> 158016 (+47.7%) |
| examples/protocol_spawn_arg.velo | 7 -> 6 (-14.3%) | 5 -> 5 (+0.0%) | 19972 -> 21438 (+7.3%) | 211 -> 210 (-0.5%) | 106976 -> 158016 (+47.7%) |
| examples/query_as_demo.velo | 14 -> 18 (+28.6%) | 14 -> 18 (+28.6%) | 38367 -> 40999 (+6.9%) | - -> - | - -> - |
| examples/random.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 11091 -> 13300 (+19.9%) | 109 -> 109 (+0.0%) | 102584 -> 145232 (+41.6%) |
| examples/range.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 6587 -> 7174 (+8.9%) | 109 -> 108 (-0.9%) | 102176 -> 144744 (+41.7%) |
| examples/raw_socket.velo | 6 -> 6 (+0.0%) | 6 -> 7 (+16.7%) | 51352 -> 54426 (+6.0%) | 209 -> 311 (+48.8%) | 143824 -> 187112 (+30.1%) |
| examples/read_input.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 5130 -> 5552 (+8.2%) | 108 -> 109 (+0.9%) | 117440 -> 160312 (+36.5%) |
| examples/refine_narrow.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 6820 -> 8292 (+21.6%) | 109 -> 109 (+0.0%) | 106448 -> 149000 (+40.0%) |
| examples/refine_of.velo | 5 -> 6 (+20.0%) | 5 -> 6 (+20.0%) | 17417 -> 19197 (+10.2%) | 211 -> 210 (-0.5%) | 106696 -> 149288 (+39.9%) |
| examples/reflection.velo | 6 -> 5 (-16.7%) | 6 -> 5 (-16.7%) | 2421 -> 2680 (+10.7%) | 109 -> 109 (+0.0%) | 102272 -> 144864 (+41.6%) |
| examples/regex.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 11731 -> 13132 (+11.9%) | 214 -> 210 (-1.9%) | 136744 -> 191776 (+40.2%) |
| examples/secrets.velo | 6 -> 6 (+0.0%) | 6 -> 7 (+16.7%) | 14168 -> 16527 (+16.7%) | 109 -> 109 (+0.0%) | 102808 -> 145488 (+41.5%) |
| examples/select.velo | 57 -> 6 (-89.5%) | 6 -> 6 (+0.0%) | 13952 -> 15222 (+9.1%) | 110 -> 108 (-1.8%) | 106664 -> 149336 (+40.0%) |
| examples/select_multi_byref.velo | 210 -> 5 (-97.6%) | 7 -> 6 (-14.3%) | 16135 -> 17523 (+8.6%) | 212 -> 211 (-0.5%) | 107016 -> 150000 (+40.2%) |
| examples/select_multi_byref_loop.velo | 74 -> 5 (-93.2%) | 7 -> 5 (-28.6%) | 16608 -> 18127 (+9.1%) | 213 -> 210 (-1.4%) | 107016 -> 150000 (+40.2%) |
| examples/select_typed_cases.velo | 38 -> 6 (-84.2%) | 7 -> 6 (-14.3%) | 18452 -> 20373 (+10.4%) | 211 -> 211 (+0.0%) | 111080 -> 149624 (+34.7%) |
| examples/sets.velo | 7 -> 5 (-28.6%) | 6 -> 5 (-16.7%) | 2070 -> 2303 (+11.3%) | 110 -> 109 (-0.9%) | 102256 -> 144992 (+41.8%) |
| examples/shapes.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 8978 -> 10038 (+11.8%) | 109 -> 109 (+0.0%) | 102432 -> 145064 (+41.6%) |
| examples/sizeof.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 4330 -> 4407 (+1.8%) | 109 -> 108 (-0.9%) | 102176 -> 144672 (+41.6%) |
| examples/socket_accept_if.velo | 7 -> 6 (-14.3%) | 8 -> 6 (-25.0%) | 39466 -> 41998 (+6.4%) | 209 -> 208 (-0.5%) | 135576 -> 187064 (+38.0%) |
| examples/socket_owner_child.velo | 12 -> 5 (-58.3%) | 6 -> 6 (+0.0%) | 38782 -> 41699 (+7.5%) | 210 -> 208 (-1.0%) | 135416 -> 182384 (+34.7%) |
| examples/socket_write_after_close.velo | 160 -> 6 (-96.2%) | 6 -> 6 (+0.0%) | 40096 -> 41619 (+3.8%) | 209 -> 208 (-0.5%) | 135376 -> 182480 (+34.8%) |
| examples/sort.velo | 6 -> 5 (-16.7%) | 58 -> 6 (-89.7%) | 25721 -> 27898 (+8.5%) | 209 -> 311 (+48.8%) | 110680 -> 157368 (+42.2%) |
| examples/sql_parse_demo.velo | 7 -> 8 (+14.3%) | 27 -> 11 (-59.3%) | 157051 -> 173972 (+10.8%) | 609 -> 711 (+16.7%) | 171232 -> 226480 (+32.3%) |
| examples/sqlite3.velo | 7 -> 7 (+0.0%) | 7 -> 7 (+0.0%) | 29015 -> 32264 (+11.2%) | 210 -> 211 (+0.5%) | 111632 -> 150200 (+34.5%) |
| examples/str_comprehensions.velo | 6 -> 6 (+0.0%) | 5 -> 6 (+20.0%) | 5797 -> 6903 (+19.1%) | 211 -> 212 (+0.5%) | 106696 -> 149496 (+40.1%) |
| examples/str_enum.velo | 6 -> 5 (-16.7%) | 6 -> 7 (+16.7%) | 5220 -> 5528 (+5.9%) | 109 -> 109 (+0.0%) | 102568 -> 145416 (+41.8%) |
| examples/string_methods.velo | 6 -> 5 (-16.7%) | 5 -> 6 (+20.0%) | 6163 -> 7016 (+13.8%) | 211 -> 210 (-0.5%) | 106552 -> 149144 (+40.0%) |
| examples/strings.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 4485 -> 5240 (+16.8%) | 109 -> 212 (+94.5%) | 106560 -> 145112 (+36.2%) |
| examples/struct_invariant.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 34554 -> 39512 (+14.3%) | 210 -> 209 (-0.5%) | 110984 -> 157816 (+42.2%) |
| examples/structs.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 7773 -> 8914 (+14.7%) | 109 -> 109 (+0.0%) | 102488 -> 145464 (+41.9%) |
| examples/sum_await_result.velo | 7 -> 5 (-28.6%) | 5 -> 6 (+20.0%) | 21168 -> 22300 (+5.3%) | 211 -> 210 (-0.5%) | 106880 -> 153776 (+43.9%) |
| examples/sum_in_async.velo | 7 -> 6 (-14.3%) | 6 -> 6 (+0.0%) | 17843 -> 19204 (+7.6%) | 109 -> 210 (+92.7%) | 106832 -> 149472 (+39.9%) |
| examples/sum_select.velo | 7 -> 6 (-14.3%) | 5 -> 7 (+40.0%) | 22117 -> 23274 (+5.2%) | 213 -> 208 (-2.3%) | 106880 -> 153776 (+43.9%) |
| examples/sum_spawn_arg.velo | 7 -> 6 (-14.3%) | 6 -> 6 (+0.0%) | 22688 -> 24068 (+6.1%) | 211 -> 210 (-0.5%) | 106920 -> 153864 (+43.9%) |
| examples/sys.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 4164 -> 4342 (+4.3%) | 109 -> 108 (-0.9%) | 102416 -> 145008 (+41.6%) |
| examples/task_result.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 14958 -> 15903 (+6.3%) | 211 -> 211 (+0.0%) | 106896 -> 149544 (+39.9%) |
| examples/tcp_echo.velo | 6 -> 5 (-16.7%) | 8 -> 7 (-12.5%) | 38248 -> 40730 (+6.5%) | 209 -> 209 (+0.0%) | 139672 -> 187064 (+33.9%) |
| examples/tensor_kernels.velo | 6 -> 6 (+0.0%) | 7 -> 7 (+0.0%) | 35537 -> 40985 (+15.3%) | 411 -> 410 (-0.2%) | 137872 -> 184800 (+34.0%) |
| examples/tensor_views.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 18013 -> 21965 (+21.9%) | 209 -> 210 (+0.5%) | 115616 -> 162592 (+40.6%) |
| examples/text_scan.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 7111 -> 8070 (+13.5%) | 109 -> 109 (+0.0%) | 102336 -> 144968 (+41.7%) |
| examples/tls_echo.velo | 7 -> 7 (+0.0%) | 7 -> 9 (+28.6%) | 123292 -> 138072 (+12.0%) | 510 -> 509 (-0.2%) | 187968 -> 244640 (+30.1%) |
| examples/traffic_light.velo | 7 -> 5 (-28.6%) | 6 -> 5 (-16.7%) | 3277 -> 3354 (+2.3%) | 108 -> 109 (+0.9%) | 102072 -> 144544 (+41.6%) |
| examples/tuples.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 6860 -> 8063 (+17.5%) | 109 -> 109 (+0.0%) | 102368 -> 144952 (+41.6%) |
| examples/types.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 4288 -> 4767 (+11.2%) | 108 -> 109 (+0.9%) | 102368 -> 145048 (+41.7%) |
| examples/valuetask_in_async.velo | 7 -> 5 (-28.6%) | 6 -> 6 (+0.0%) | 14568 -> 16202 (+11.2%) | 109 -> 210 (+92.7%) | 106832 -> 149552 (+40.0%) |
| examples/varargs.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 7782 -> 8353 (+7.3%) | 211 -> 210 (-0.5%) | 106760 -> 149640 (+40.2%) |
| examples/write_file.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 14864 -> 15424 (+3.8%) | 210 -> 211 (+0.5%) | 121664 -> 164496 (+35.2%) |
| examples/ws_echo.velo | new | new | new | new | new |

## static

Status: ok, 55s.

Full output: [`static-20261013T213438Z.md`](static-20261013T213438Z.md)

| Field | Value |
|---|---|
| Opaque census | ran (exit 0; 0 = holds, 1 = baseline regressed or a round-trip issue, 77 = no corpus) |
| Corpus root | studios |

How static and how native the language is, as numbers over time. Native declines by `--why-not-native` rule are the `declines` section (tools/decline_census.sh). A report, not a gate. Raw: `static-20261013T213438Z.tsv`.

#### Counters

| Metric | Value |
|---|---|
| vm.tag_read_sites | 75 |
| velo.passes | 1 |
| velo.pass_lines | 159 |
| velo.stdlib_lines | 19601 |
| velo.apps | 4 |
| velo.modules | 16 |
| gen.units | 16 |
| c.lang_lines | 158143 |

#### Rewind eligibility (`--why-not-rewind`, first escape reason per scope)

(programs_swept / programs_not_checking: programs run; a program that does not check, or a velo without the verb, counts as not checking.)

| Verdict | Scopes |
|---|---|
| await-outer-future | 1 |
| dict-set-store | 2 |
| dispatch | 1 |
| eligible | 178 |
| lazy-pull | 5 |
| mints-handle | 5 |
| outer-binding | 11 |
| outer-mutation | 7 |
| outer-receiver | 11 |
| parallel-loop | 3 |
| propagate | 2 |
| shared-arg | 16 |
| spawn-shares | 1 |
| unknown-callee | 32 |
| yield-in-scope | 10 |
| programs_swept | 209 |
| programs_not_checking | 0 |

#### Opaque census (AST nodes outside the curated `ast` surface)

| Kind | Now | Checked-in baseline | Change |
|---|---|---|---|
| COMPREHENSION | 11 | 11 | +0 |
| LAMBDA | 4 | 4 | +0 |
| MATCH | 666 | 666 | +0 |
| WITH | 119 | 119 | +0 |
| YIELD | 8 | 8 | +0 |

#### Delta vs 0.1.0

Baseline: `static-20261013T211342Z.tsv`. A report, not a gate.

| Key | value |
|---|---|
| vm.tag_read_sites | 85 -> 75 (-11.8%) |
| velo.passes | 0 -> 1 (n/a) |
| velo.pass_lines | 0 -> 159 (n/a) |
| velo.stdlib_lines | 12006 -> 19601 (+63.3%) |
| velo.apps | 3 -> 4 (+33.3%) |
| velo.modules | 12 -> 16 (+33.3%) |
| gen.units | 11 -> 16 (+45.5%) |
| c.lang_lines | 124940 -> 158143 (+26.6%) |
| rewind.await-outer-future | new |
| rewind.dict-set-store | new |
| rewind.dispatch | new |
| rewind.eligible | new |
| rewind.lazy-pull | new |
| rewind.mints-handle | new |
| rewind.outer-binding | new |
| rewind.outer-mutation | new |
| rewind.outer-receiver | new |
| rewind.parallel-loop | new |
| rewind.propagate | new |
| rewind.shared-arg | new |
| rewind.spawn-shares | new |
| rewind.unknown-callee | new |
| rewind.yield-in-scope | new |
| rewind.programs_swept | 202 -> 209 (+3.5%) |
| rewind.programs_not_checking | 1 -> 0 (-100.0%) |
| opaque.COMPREHENSION | new |
| opaque.LAMBDA | new |
| opaque.MATCH | new |
| opaque.WITH | new |
| opaque.YIELD | new |

## How to reproduce

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build build-rel -j8
tools/release_report.sh --build-dir build-rel
```
