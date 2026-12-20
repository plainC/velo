<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.1 benchmark report

| Field | Value |
|---|---|
| Timestamp (UTC) | 2026-11-15T08:32:36Z |
| Timestamp (local) | 2026-11-15 10:32:36 +0200 |
| Velo version | 0.1.1 |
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
| Load average (1/5/15m) | 0.48 0.89 2.46 |
| Bench CPUs | `taskset -c 2,4` (not: bench_multicore bench_ptrie_writers bench_ptrie_attempts bench_shared_coll) |


## bench_collections

```
hashmap  n=1000     insert    22.1   hit     5.9   miss     4.9   iterate     0.8   ns/op
hashmap  n=10000    insert    21.7   hit     5.7   miss     5.3   iterate     0.8   ns/op
hashmap  n=100000   insert    34.7   hit     8.1   miss     6.7   iterate     6.0   ns/op
hashmap  n=1000000  insert    74.1   hit    17.9   miss    17.5   iterate    12.1   ns/op
spsc     single-thread        push+pop     0.9 ns/pair
spsc     cross-thread (2 OS)  push+pop     2.4 ns/item
mailbox  ring (capacity 1024 ) push+pop     1.0 ns/pair
bench_collections: all results verified
```

## bench_lang_eval

```
domain.velo backend benchmark: bytecode VM vs native C
============================================================

1. straight-line arithmetic (2000 statements/run, no loop/call)  (300 runs)
  bytecode VM :    256.75 us/run         3895 runs/s       7789697 stmts/s
                (compile once: 875.6 us)
  native C    :    241.97 us/run         4133 runs/s       8265385 stmts/s
  C speedup   :   1.06x vs VM   (compile+link: 54 ms, -O2)

2. compute  (nested loop L=100 => 10000 iters/run, sq() call each)  (300 runs)
  bytecode VM :    588.75 us/run         1699 runs/s      16985240 iters/s
                (compile once: 29.4 us)
  native C    :    253.23 us/run         3949 runs/s      39490260 iters/s
  C speedup   :   2.32x vs VM   (compile+link: 61 ms, -O2)

3. run rate (trivial task: return 1) -- per-run setup floor  (5000 runs)
  bytecode VM :    246.74 us/run         4053 runs/s
                (compile once: 5.2 us)
  native C    :    245.79 us/run         4068 runs/s
  C speedup   :   1.00x vs VM   (compile+link: 52 ms, -O2)

4. spawn/join (8 children/run; cooperative, single core)  (2000 runs)
  bytecode VM :    250.26 us/run         3996 runs/s         31966 completions/s
                (compile once: 9.3 us)
  native C    :    250.03 us/run         3999 runs/s         31996 completions/s
  C speedup   :   1.00x vs VM   (compile+link: 86 ms, -O2)

5. ackermann ack(3,5) (recursion + if)  (50 runs)
  bytecode VM :   1573.77 us/run          635 runs/s
                (compile once: 12.4 us)
  native C    :    251.44 us/run         3977 runs/s
  C speedup   :   6.26x vs VM   (compile+link: 63 ms, -O2)

6. bubblesort (mutable list, n=120)  (40 runs)
  bytecode VM :    736.05 us/run         1359 runs/s
                (compile once: 34.4 us)
  native C    :    250.39 us/run         3994 runs/s
  C speedup   :   2.94x vs VM   (compile+link: 86 ms, -O2)

7. mandelbrot (float kernel, 48x32)  (40 runs)
  bytecode VM :   2599.33 us/run          385 runs/s
                (compile once: 36.6 us)
  native C    :    284.57 us/run         3514 runs/s
  C speedup   :   9.13x vs VM   (compile+link: 62 ms, -O2)

8. n-queens (recursion + list mutation, n=9)  (20 runs)
  bytecode VM :  16804.57 us/run           60 runs/s
                (compile once: 30.8 us)
  native C    :    789.24 us/run         1267 runs/s
  C speedup   :  21.29x vs VM   (compile+link: 81 ms, -O2)

9. binary trees (struct alloc, depth 13)  (20 runs)
  bytecode VM :   1232.56 us/run          811 runs/s
                (compile once: 12.7 us)
  native C    :    262.77 us/run         3806 runs/s
  C speedup   :   4.69x vs VM   (compile+link: 64 ms, -O2)

10. comprehensions (list/set/dict comp over range(300))  (40 runs)
  bytecode VM :    286.32 us/run         3493 runs/s
                (compile once: 20.9 us)
  native C    :    250.14 us/run         3998 runs/s
  C speedup   :   1.14x vs VM   (compile+link: 105 ms, -O2)

11. list ops (append/index read+write/len, n=3000)  (40 runs)
  bytecode VM :    595.96 us/run         1678 runs/s
                (compile once: 28.5 us)
  native C    :    250.03 us/run         4000 runs/s
  C speedup   :   2.38x vs VM   (compile+link: 77 ms, -O2)

12. dict ops (insert + lookup, n=400, hashed)  (40 runs)
  bytecode VM :    277.15 us/run         3608 runs/s
                (compile once: 21.0 us)
  native C    :    250.44 us/run         3993 runs/s
  C speedup   :   1.11x vs VM   (compile+link: 98 ms, -O2)

13. set ops (add + in, n=400, hashed)  (40 runs)
  bytecode VM :    291.52 us/run         3430 runs/s
                (compile once: 25.4 us)
  native C    :    250.41 us/run         3993 runs/s
  C speedup   :   1.16x vs VM   (compile+link: 91 ms, -O2)

14. pattern matching (sum dispatch + literal/or/guard, 2000x)  (40 runs)
  bytecode VM :    600.85 us/run         1664 runs/s
                (compile once: 29.4 us)
  native C    :    250.83 us/run         3987 runs/s
  C speedup   :   2.40x vs VM   (compile+link: 71 ms, -O2)

15. channels (producer/consumer, 500 send/recv)  (200 runs)
  bytecode VM :    285.95 us/run         3497 runs/s       1748582 send/recv/s
                (compile once: 24.2 us)
  native C    :    250.21 us/run         3997 runs/s       1998361 send/recv/s
  C speedup   :   1.14x vs VM   (compile+link: 99 ms, -O2)

16. strings (concat/str/len/startswith/upper, 500x)  (40 runs)
  bytecode VM :    382.88 us/run         2612 runs/s
                (compile once: 56.4 us)
  native C    :    253.27 us/run         3948 runs/s
  C speedup   :   1.51x vs VM   (compile+link: 78 ms, -O2)

17. HTTP server throughput (50 sequential GET / requests)  (8 runs)
  bytecode VM :   1856.18 us/run          539 runs/s         26937 req/s
                (compile once: 2444.8 us)
  native C    :   1032.11 us/run          969 runs/s         48444 req/s
  C speedup   :   1.80x vs VM   (compile+link: 1674 ms, -O2)

18. HTTPS/TLS round trip (30 fresh handshakes + echo)  (5 runs)
  bytecode VM :  17598.04 us/run           57 runs/s          1705 handshake+roundtrip/s
                (compile once: 86.2 us)
  native C    :  17583.24 us/run           57 runs/s          1706 handshake+roundtrip/s
  C speedup   :   1.00x vs VM   (compile+link: 299 ms, -O2)

19. text classifier: train (logistic regression, 60 epochs)  (3 runs)
  bytecode VM :  20671.89 us/run           48 runs/s          2902 epoch/s
                (compile once: 4012.5 us)
  native C    :  13317.58 us/run           75 runs/s          4505 epoch/s
  C speedup   :   1.55x vs VM   (compile+link: 747 ms, -O2)

20. text classifier: predict (single-message batches, 500x)  (3 runs)
  bytecode VM :  22452.06 us/run           45 runs/s         22270 prediction/s
                (compile once: 4281.0 us)
  native C    :  14123.40 us/run           71 runs/s         35402 prediction/s
  C speedup   :   1.59x vs VM   (compile+link: 741 ms, -O2)

21. JSON parse (fixed document, 400x)  (20 runs)
  bytecode VM :  14481.19 us/run           69 runs/s         27622 parse/s
                (compile once: 277.9 us)
  native C    :   1421.30 us/run          704 runs/s        281432 parse/s
  C speedup   :  10.19x vs VM   (compile+link: 552 ms, -O2)

22. tensor matmul 64x64 F32 (pure-C kernel)  (50 runs)
  bytecode VM :    952.92 us/run         1049 runs/s
                (compile once: 28.8 us)
  native C    :    687.71 us/run         1454 runs/s
  C speedup   :   1.39x vs VM   (compile+link: 113 ms, -O2)

23. tensor matmul 64x64 F32 (CBLAS-accelerated kernel)  (50 runs)
  bytecode VM :    801.24 us/run         1248 runs/s
                (compile once: 36.7 us)
  native C    :    252.69 us/run         3957 runs/s
  C speedup   :   3.17x vs VM   (compile+link: 149 ms, -O2)

24. keyed: Set[K] hand-written __hash__/__eq__ (n=10k)  (5 runs)
  bytecode VM :   4268.53 us/run          234 runs/s
                (compile once: 31.3 us)
  native C    :    414.31 us/run         2414 runs/s
  C speedup   :  10.30x vs VM   (compile+link: 113 ms, -O2)

25. keyed: Set[K] @derive[eq, hash] (n=10k)  (5 runs)
  bytecode VM :   4956.59 us/run          202 runs/s
                (compile once: 33.0 us)
  native C    :    576.51 us/run         1735 runs/s
  C speedup   :   8.60x vs VM   (compile+link: 112 ms, -O2)

26. keyed: Set[int] baseline (n=10k)  (5 runs)
  bytecode VM :   1203.15 us/run          831 runs/s
                (compile once: 27.5 us)
  native C    :    495.00 us/run         2020 runs/s
  C speedup   :   2.43x vs VM   (compile+link: 91 ms, -O2)

27. keyed: Dict[K, int] hand-written dunders (n=10k)  (5 runs)
  bytecode VM :   3688.05 us/run          271 runs/s
                (compile once: 29.0 us)
  native C    :    477.57 us/run         2094 runs/s
  C speedup   :   7.72x vs VM   (compile+link: 120 ms, -O2)

28. keyed: control -- K(i) built, Set[int] keyed by k.x (n=10k)  (5 runs)
  bytecode VM :   1778.28 us/run          562 runs/s
                (compile once: 33.3 us)
  native C    :    544.25 us/run         1837 runs/s
  C speedup   :   3.27x vs VM   (compile+link: 104 ms, -O2)

29. parallel for (CPU-bound, 2000 slots x 300-step LCG; single scheduler)  (5 runs)
  bytecode VM :  24670.07 us/run           41 runs/s         81070 slots/s
                (compile once: 29.5 us)
  native C    :   2073.35 us/run          482 runs/s        964624 slots/s
  C speedup   :  11.90x vs VM   (compile+link: 96 ms, -O2)

30. spawn fan-out/join in a Domain (500 CPU-bound children; single scheduler)  (5 runs)
  bytecode VM :   6273.88 us/run          159 runs/s         79695 children/s
                (compile once: 34.9 us)
  native C    :    716.97 us/run         1395 runs/s        697379 children/s
  C speedup   :   8.75x vs VM   (compile+link: 78 ms, -O2)

31. keyed: Dict[int, int] baseline (n=10k)  (5 runs)
  bytecode VM :   1033.11 us/run          968 runs/s
                (compile once: 23.4 us)
  native C    :    561.20 us/run         1782 runs/s
  C speedup   :   1.84x vs VM   (compile+link: 97 ms, -O2)

---- size scaling: collections, ns per op (flat = O(1), ~10x per decade = linear) ----

S1. List[int]: append, index read, index write, iterate, slice
  n=1000     VM       80.4 ns/op   native       55.5 ns/op   (1.45x)
  n=10000    VM       32.4 ns/op   native        6.3 ns/op   (5.10x)
  n=100000   VM       27.4 ns/op   native        1.6 ns/op   (17.48x)
  n=1000000  VM       26.8 ns/op   native        0.9 ns/op   (29.75x)

S2. Set[int]: add, lookup (`in`)
  n=1000     VM      170.9 ns/op   native      125.9 ns/op   (1.36x)
  n=10000    VM       61.0 ns/op   native       25.4 ns/op   (2.40x)
  n=100000   VM       56.1 ns/op   native       18.9 ns/op   (2.97x)

S3. Dict[int, int]: set, get, `in`
  n=1000     VM      111.6 ns/op   native       85.5 ns/op   (1.31x)
  n=10000    VM       38.8 ns/op   native       19.2 ns/op   (2.02x)
  n=100000   VM       35.8 ns/op   native       14.8 ns/op   (2.42x)

S4. Dict[str, int]: set, get, `in` (key built by str(i))
  n=1000     VM      157.0 ns/op   native      326.7 ns/op   (0.48x)
  n=10000    VM       81.6 ns/op   native     2015.7 ns/op   (0.04x)
  n=100000   VM       77.8 ns/op   native    20460.5 ns/op   (0.00x)

S5. str: concat in a loop, split, join
  n=1000     VM      140.6 ns/op   native      223.5 ns/op   (0.63x)
  n=10000    VM      387.1 ns/op   native     1804.6 ns/op   (0.21x)

---- floor-amortized (per-kernel compute, engine floor divided out) ----

A1. integer hash (100-step LCG x repeat)  (8 spins x 3000 kernels, floor amortized)
  bytecode VM :     3.884 us/kernel        257468 kernels/s
  native C    :     0.329 us/kernel       3039920 kernels/s
  C speedup   :  11.81x vs VM

A2. recursion (fibonacci x repeat)  (8 spins x 1000 kernels, floor amortized)
  bytecode VM :   104.850 us/kernel          9537 kernels/s
  native C    :     2.436 us/kernel        410489 kernels/s
  C speedup   :  43.04x vs VM

A3. float kernel (mandelbrot escape x repeat)  (8 spins x 3000 kernels, floor amortized)
  bytecode VM :     6.425 us/kernel        155641 kernels/s
  native C    :     0.204 us/kernel       4913981 kernels/s
  C speedup   :  31.57x vs VM

A4. list build+sum (50-element x repeat)  (8 spins x 2000 kernels, floor amortized)
  bytecode VM :     4.136 us/kernel        241800 kernels/s
  native C    :     0.184 us/kernel       5422347 kernels/s
  C speedup   :  22.42x vs VM

note: every run includes one single-core engine create/run/destroy (see benchmark 3).
      the VM amortises compilation across runs.
```

## bench_multicore (unpinned: sweeps its own thread count)

```
bench_multicore: 32 logical CPUs, sweep up to 16 schedulers, scale 100%
---- paired: every scheduler shares the cluster sync pair ----
yield       n=1  32768 tasks x 20          0.7724 s     0.848 Mops/s  speedup  1.00x
yield       n=2  32768 tasks x 20          0.3944 s     1.662 Mops/s  speedup  1.96x
yield       n=4  32768 tasks x 20          0.2020 s     3.244 Mops/s  speedup  3.82x
yield       n=8  32768 tasks x 20          0.1067 s     6.142 Mops/s  speedup  7.24x
yield       n=16 32768 tasks x 20          0.0600 s    10.923 Mops/s  speedup 12.87x
spawn       n=1  1048575 nodes             0.4556 s     2.301 Mops/s  speedup  1.00x
spawn       n=2  1048575 nodes             0.3431 s     3.056 Mops/s  speedup  1.33x
spawn       n=4  1048575 nodes             0.1930 s     5.433 Mops/s  speedup  2.36x
spawn       n=8  1048575 nodes             0.1569 s     6.684 Mops/s  speedup  2.90x
spawn       n=16 1048575 nodes             0.1808 s     5.800 Mops/s  speedup  2.52x
pingpong    n=1  1 pair x 50000 rt         0.0163 s     6.123 Mops/s  speedup  1.00x  rt latency     327 ns (local mailbox, no bus)
pingpong    n=2  1 pair x 50000 rt         0.1012 s     0.988 Mops/s  speedup  0.16x  rt latency    2023 ns (via bus)
pingpong    n=4  2 pairs x 50000 rt        2.0011 s     0.100 Mops/s  speedup  0.02x  rt latency   40021 ns (via bus)
pingpong    n=8  4 pairs x 50000 rt        0.3385 s     1.182 Mops/s  speedup  0.19x  rt latency    6771 ns (via bus)
pingpong    n=16 8 pairs x 50000 rt        1.0672 s     0.750 Mops/s  speedup  0.12x  rt latency   21345 ns (via bus)
imbalance   n=1  200000 tasks, steal on    0.4901 s     0.408 Mops/s  speedup  1.00x
imbalance   n=2  200000 tasks, steal on    0.2169 s     0.922 Mops/s  speedup  2.26x  steal off 0.4188 s (on/off 1.93x)
imbalance   n=4  200000 tasks, steal on    0.1201 s     1.665 Mops/s  speedup  4.08x  steal off 0.4188 s (on/off 3.49x)
imbalance   n=8  200000 tasks, steal on    0.0744 s     2.688 Mops/s  speedup  6.59x  steal off 0.4206 s (on/off 5.65x)
imbalance   n=16 200000 tasks, steal on    0.1834 s     1.091 Mops/s  speedup  2.67x  steal off 0.4194 s (on/off 2.29x)
---- unpaired (/u): no sync pair, the velo driver's ordinary cores; an idle core parks passive in a termination group ----
yield/u     n=1  32768 tasks x 20          0.7295 s     0.898 Mops/s  speedup  1.00x  vs paired  1.06x  idled-out 0/1
yield/u     n=2  32768 tasks x 20          0.3667 s     1.787 Mops/s  speedup  1.99x  vs paired  1.08x  idled-out 0/2
yield/u     n=4  32768 tasks x 20          0.1841 s     3.560 Mops/s  speedup  3.96x  vs paired  1.10x  idled-out 0/4
yield/u     n=8  32768 tasks x 20          0.0949 s     6.906 Mops/s  speedup  7.69x  vs paired  1.12x  idled-out 0/8
yield/u     n=16 32768 tasks x 20          0.0490 s    13.371 Mops/s  speedup 14.88x  vs paired  1.22x  idled-out 0/16
spawn/u     n=1  1048575 nodes             0.3855 s     2.720 Mops/s  speedup  1.00x  vs paired  1.18x  idled-out 0/1
spawn/u     n=2  1048575 nodes             0.2356 s     4.451 Mops/s  speedup  1.64x  vs paired  1.46x  idled-out 0/2
spawn/u     n=4  1048575 nodes             0.1457 s     7.197 Mops/s  speedup  2.65x  vs paired  1.32x  idled-out 0/4
spawn/u     n=8  1048575 nodes             0.1121 s     9.353 Mops/s  speedup  3.44x  vs paired  1.40x  idled-out 0/8
spawn/u     n=16 1048575 nodes             0.0746 s    14.059 Mops/s  speedup  5.17x  vs paired  2.42x  idled-out 0/16
pingpong/u  n=1  1 pair x 50000 rt         0.0084 s    11.968 Mops/s  speedup  1.00x  vs paired  1.95x  rt latency     167 ns (local mailbox, no bus)
pingpong/u  n=2  1 pair x 50000 rt         0.1569 s     0.637 Mops/s  speedup  0.05x  vs paired  0.64x  rt latency    3139 ns (via bus)
pingpong/u  n=4  2 pairs x 50000 rt        0.5343 s     0.374 Mops/s  speedup  0.03x  vs paired  3.74x  rt latency   10687 ns (via bus)
pingpong/u  n=8  4 pairs x 50000 rt        0.1422 s     2.814 Mops/s  speedup  0.24x  vs paired  2.38x  rt latency    2843 ns (via bus)
pingpong/u  n=16 8 pairs x 50000 rt        0.9572 s     0.836 Mops/s  speedup  0.07x  vs paired  1.12x  rt latency   19143 ns (via bus)
imbalance/u n=1  200000 tasks, steal on    0.5234 s     0.382 Mops/s  speedup  1.00x  vs paired  0.94x
imbalance/u n=2  200000 tasks, steal on    0.2119 s     0.944 Mops/s  speedup  2.47x  vs paired  1.02x  steal off 0.4183 s (on/off 1.97x) idled-out 0/2
imbalance/u n=4  200000 tasks, steal on    0.1142 s     1.752 Mops/s  speedup  4.58x  vs paired  1.05x  steal off 0.4197 s (on/off 3.68x) idled-out 0/4
imbalance/u n=8  200000 tasks, steal on    0.0713 s     2.806 Mops/s  speedup  7.34x  vs paired  1.04x  steal off 0.4193 s (on/off 5.88x) idled-out 0/8
imbalance/u n=16 200000 tasks, steal on    0.2001 s     1.000 Mops/s  speedup  2.62x  vs paired  0.92x  steal off 0.4201 s (on/off 2.10x) idled-out 0/16
bench_multicore: all results verified
```

## bench_ptrie

```
ptrie benchmark (WIDTH=5)  N=500000 keys  M=1000000 churn ops
------------------------------------------------------------
insert  :   153.8 ns/op        6.50 M/s   (with GC)   ~56 live bytes/key
find hit :    58.2 ns/find     17.19 M/s
find miss:    30.0 ns/find     33.35 M/s
replace :   215.8 ns/op        4.63 M/s   (with GC; reclaim is 61.9 ns/op of that)
reclaim : 15848.7 ns/call    over 3907 calls, steady pending ~1472 nodes
insert  :   278.8 ns/op        3.59 M/s   (compute only, no GC)
------------------------------------------------------------
allocation traffic (malloc+free of 48-byte node blocks):
  2 pairs/op :    11.5 ns/op
  4 pairs/op :     9.2 ns/op
  6 pairs/op :    13.7 ns/op
  8 pairs/op :    18.1 ns/op
  (a build/replace path-copies ~5 nodes for N=500000; compare to replace ns/op above)
------------------------------------------------------------
interpretation (is Phase 4 warranted?):
  - reclamation is 29% of write cost (freeing scattered nodes);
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
literal-run, group 0 only                    9.96    1000000
alternation*, group 0 only                   8.66    1000000
class+digits, group 0 only                  10.93     999999
non-quantified groups                       26.44    1000000
quantified group (ab)+                      12.20    1000000
quantified group (\d+)(,\d+)*               16.47    1000000
nested quantified ((a|b)c)*                 16.23    1000000
scanner (3 rules)                           11.96    1000000
```

## bench_task_park

```
park/wake cycles : 200000
total            : 0.0174 s
per cycle        : 86.9 ns
```

## How to reproduce

```sh
cmake -B /var/tmp/velo-scratch/rel013-wt/v011/build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build /var/tmp/velo-scratch/rel013-wt/v011/build-rel -j8
tools/bench_report.sh --build-dir /var/tmp/velo-scratch/rel013-wt/v011/build-rel --out docs/reports/0.1.1/pinned --cpus 2,4
```

Every bench binary above was run under `tools/memcap.sh`'s cage (8 GiB / 600s by default -- VELO_BENCH_REPORT_MEM_KB / VELO_BENCH_REPORT_TIMEOUT_S override it), matching this repo's "cage anything that runs generated or known-broken code" rule (bench_lang_eval compiles AND runs ~23 embedded domain.velo programs, both interpreted and natively-compiled).
