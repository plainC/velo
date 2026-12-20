<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.1 benchmark report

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


## bench_collections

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

## bench_lang_eval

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

## bench_multicore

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

## bench_ptrie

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

## bench_regex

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

## bench_task_park

```
park/wake cycles : 200000
total            : 0.0187 s
per cycle        : 93.5 ns
```

## Delta vs 0.1.0

### bench_collections

(no baseline raw output in 0.1.0)

### bench_lang_eval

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

### bench_multicore

(no baseline raw output in 0.1.0)

### bench_ptrie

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

### bench_regex

(no baseline raw output in 0.1.0)

### bench_task_park

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| total : # s | total : # s | 1 | 0.0181 | 0.0187 | +3.3% |
| per cycle : # ns | per cycle : # ns | 1 | 90.7 | 93.5 | +3.1% |

3 line(s) paired (1 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

## How to reproduce

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build build-rel -j8
tools/bench_report.sh --build-dir build-rel --out docs/reports/0.1.1/bench
```

Every bench binary above was run under `tools/memcap.sh`'s cage (8 GiB / 600s by default -- VELO_BENCH_REPORT_MEM_KB / VELO_BENCH_REPORT_TIMEOUT_S override it), matching this repo's "cage anything that runs generated or known-broken code" rule (bench_lang_eval compiles AND runs ~23 embedded domain.velo programs, both interpreted and natively-compiled).
