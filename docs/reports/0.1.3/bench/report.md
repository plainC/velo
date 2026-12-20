<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.3 benchmark report

| Field | Value |
|---|---|
| Timestamp (UTC) | 2026-11-15T15:26:50Z |
| Timestamp (local) | 2026-11-15 17:26:50 +0200 |
| Velo version | 0.1.3 |
| CPU | AMD Ryzen 9 9950X 16-Core Processor (16 cores / 32 threads) |
| Cache | L1d 768 KiB (16 instances) / L2 16 MiB (16 instances) / L3 64 MiB (2 instances) |
| Memory | 30.0 GB |
| OS | Ubuntu 26.04.1 LTS (kernel 7.0.0-38-generic) |
| Compiler | cc (Ubuntu 15.2.0-16ubuntu1) 15.2.0 |
| libc | ldd (Ubuntu GLIBC 2.43-2ubuntu2.7) 2.43 (dynamic) |
| Git hash | f4fb4eea9 (clean) |
| Git hash (full) | f4fb4eea915608fcaf706abc6599290653ebca3e |
| Build type | Release |
| VELO_TENSOR_ACCEL | ON |
| VELO_HAVE_CBLAS | 1 |
| VELO_EXTERN (FFI) | ON |
| VELO_HAVE_SQLITE3 | 1 |
| CPU affinity | off |
| Load average (1/5/15m) | 0.57 4.25 5.35 |
| Bench CPUs | `taskset -c 2,4` (not: bench_multicore bench_ptrie_writers bench_ptrie_attempts bench_shared_coll) |


## bench_bulk

```
into M=10000 N=1000 single          156.3 ns/key
into M=10000 N=1000 auto            141.9 ns/key
into M=10000 N=1000 attempt         122.6 ns/key
into M=10000 N=1000 merge_walk      170.2 ns/key
into M=10000 N=1000 rebuild         395.7 ns/key
into M=10000 N=20000 single          163.0 ns/key
into M=10000 N=20000 auto            134.8 ns/key
into M=10000 N=20000 attempt         117.3 ns/key
into M=10000 N=20000 merge_walk      125.6 ns/key
into M=10000 N=20000 rebuild         134.5 ns/key
sets M=20000 overlap=50% union      single           1.97 ms
sets M=20000 overlap=50% union      auto             0.87 ms
sets M=20000 overlap=50% union      attempt          1.51 ms
sets M=20000 overlap=50% union      merge_walk       0.78 ms
sets M=20000 overlap=50% union      rebuild          0.77 ms
sets M=20000 overlap=50% intersect  single           1.55 ms
sets M=20000 overlap=50% intersect  auto             0.46 ms
sets M=20000 overlap=50% intersect  attempt          1.21 ms
sets M=20000 overlap=50% intersect  rebuild          0.45 ms
sets M=20000 overlap=50% difference single           1.43 ms
sets M=20000 overlap=50% difference auto             0.46 ms
sets M=20000 overlap=50% difference attempt          1.65 ms
sets M=20000 overlap=50% difference rebuild          0.46 ms
into M=10000 N=500 single          131.7 ns/key
into M=10000 N=500 auto            118.4 ns/key
```

## bench_collections

```
hashmap  n=1000     insert    17.3   hit     4.6   miss     3.7   iterate     0.6   ns/op
hashmap  n=10000    insert    19.7   hit     5.6   miss     5.2   iterate     0.7   ns/op
hashmap  n=100000   insert    34.3   hit     8.2   miss     6.7   iterate     6.1   ns/op
hashmap  n=1000000  insert    75.3   hit    18.0   miss    17.6   iterate    12.0   ns/op
spsc     single-thread        push+pop     0.9 ns/pair
spsc     cross-thread (2 OS)  push+pop     2.4 ns/item
mailbox  ring (capacity 1024 ) push+pop     1.0 ns/pair
region    1 chunk(s) of 512 B   create+fill+destroy    15.7 ns/region
region    8 chunk(s) of 512 B   create+fill+destroy   107.3 ns/region
bench_collections: all results verified
```

## bench_lang_eval

```
domain.velo backend benchmark: bytecode VM vs native C
============================================================

1. straight-line arithmetic (2000 statements/run, no loop/call)  (300 runs)
  bytecode VM :     14.69 us/run        68062 runs/s     136124676 stmts/s
                (first check 1042.6 us; best of 7: check 719.6 us, bytecode compile 423.5 us)
  native C    :      2.13 us/run       470146 runs/s     940291490 stmts/s
  C speedup   :   6.91x vs VM   (compile+link: 75 ms, -O2)

2. compute  (nested loop L=100 => 10000 iters/run, sq() call each)  (300 runs)
  bytecode VM :    419.84 us/run         2382 runs/s      23818828 iters/s
                (first check 157.7 us; best of 7: check 93.4 us, bytecode compile 52.5 us)
  native C    :     10.02 us/run        99780 runs/s     997804829 iters/s
  C speedup   :  41.89x vs VM   (compile+link: 68 ms, -O2)

3. run rate (trivial task: return 1) -- per-run setup floor  (5000 runs)
  bytecode VM :      2.35 us/run       425270 runs/s
                (first check 53.0 us; best of 7: check 21.9 us, bytecode compile 20.1 us)
  native C    :      2.02 us/run       494071 runs/s
  C speedup   :   1.16x vs VM   (compile+link: 51 ms, -O2)

4. spawn/join (8 children/run; cooperative, single core)  (2000 runs)
  bytecode VM :     12.48 us/run        80106 runs/s        640847 completions/s
                (first check 82.3 us; best of 7: check 35.5 us, bytecode compile 24.7 us)
  native C    :      5.14 us/run       194401 runs/s       1555210 completions/s
  C speedup   :   2.43x vs VM   (compile+link: 99 ms, -O2)

5. ackermann ack(3,5) (recursion + if)  (50 runs)
  bytecode VM :    928.02 us/run         1078 runs/s
                (first check 119.3 us; best of 7: check 43.1 us, bytecode compile 26.2 us)
  native C    :     13.32 us/run        75069 runs/s
  C speedup   :  69.67x vs VM   (compile+link: 54 ms, -O2)

6. bubblesort (mutable list, n=120)  (40 runs)
  bytecode VM :    512.39 us/run         1952 runs/s
                (first check 101.1 us; best of 7: check 38.1 us, bytecode compile 39.4 us)
  native C    :      6.07 us/run       164663 runs/s
  C speedup   :  84.37x vs VM   (compile+link: 100 ms, -O2)

7. mandelbrot (float kernel, 48x32)  (40 runs)
  bytecode VM :   1477.56 us/run          677 runs/s
                (first check 95.0 us; best of 7: check 37.9 us, bytecode compile 32.8 us)
  native C    :     40.69 us/run        24578 runs/s
  C speedup   :  36.32x vs VM   (compile+link: 55 ms, -O2)

8. n-queens (recursion + list mutation, n=9)  (20 runs)
  bytecode VM :  12387.13 us/run           81 runs/s
                (first check 127.3 us; best of 7: check 45.1 us, bytecode compile 41.8 us)
  native C    :    578.97 us/run         1727 runs/s
  C speedup   :  21.40x vs VM   (compile+link: 84 ms, -O2)

9. binary trees (struct alloc, depth 13)  (20 runs)
  bytecode VM :    925.85 us/run         1080 runs/s
                (first check 108.7 us; best of 7: check 37.3 us, bytecode compile 28.6 us)
  native C    :     22.36 us/run        44719 runs/s
  C speedup   :  41.40x vs VM   (compile+link: 74 ms, -O2)

10. comprehensions (list/set/dict comp over range(300))  (40 runs)
  bytecode VM :     38.74 us/run        25814 runs/s
                (first check 93.0 us; best of 7: check 35.7 us, bytecode compile 29.2 us)
  native C    :      6.73 us/run       148610 runs/s
  C speedup   :   5.76x vs VM   (compile+link: 115 ms, -O2)

11. list ops (append/index read+write/len, n=3000)  (40 runs)
  bytecode VM :    414.93 us/run         2410 runs/s
                (first check 95.1 us; best of 7: check 33.0 us, bytecode compile 33.6 us)
  native C    :      6.92 us/run       144467 runs/s
  C speedup   :  59.94x vs VM   (compile+link: 82 ms, -O2)

12. dict ops (insert + lookup, n=400, hashed)  (40 runs)
  bytecode VM :     46.12 us/run        21684 runs/s
                (first check 83.7 us; best of 7: check 30.9 us, bytecode compile 29.1 us)
  native C    :      7.75 us/run       129049 runs/s
  C speedup   :   5.95x vs VM   (compile+link: 105 ms, -O2)

13. set ops (add + in, n=400, hashed)  (40 runs)
  bytecode VM :     55.79 us/run        17923 runs/s
                (first check 91.2 us; best of 7: check 31.5 us, bytecode compile 30.0 us)
  native C    :      6.27 us/run       159439 runs/s
  C speedup   :   8.90x vs VM   (compile+link: 102 ms, -O2)

14. pattern matching (sum dispatch + literal/or/guard, 2000x)  (40 runs)
  bytecode VM :    429.48 us/run         2328 runs/s
                (first check 112.6 us; best of 7: check 42.0 us, bytecode compile 36.6 us)
  native C    :      8.48 us/run       117980 runs/s
  C speedup   :  50.67x vs VM   (compile+link: 73 ms, -O2)

15. channels (producer/consumer, 500 send/recv)  (200 runs)
  bytecode VM :     38.95 us/run        25674 runs/s      12836847 send/recv/s
                (first check 103.2 us; best of 7: check 36.5 us, bytecode compile 33.4 us)
  native C    :      8.30 us/run       120409 runs/s      60204696 send/recv/s
  C speedup   :   4.69x vs VM   (compile+link: 118 ms, -O2)

16. strings (concat/str/len/startswith/upper, 500x)  (40 runs)
  bytecode VM :     92.09 us/run        10859 runs/s
                (first check 87.8 us; best of 7: check 32.2 us, bytecode compile 30.7 us)
  native C    :     16.42 us/run        60887 runs/s
  C speedup   :   5.61x vs VM   (compile+link: 83 ms, -O2)

17. HTTP server throughput (50 sequential GET / requests)  (8 runs)
  bytecode VM :   1277.64 us/run          783 runs/s         39135 req/s
                (first check 6655.6 us; best of 7: check 5221.2 us, bytecode compile 6774.3 us)
  native C    :    805.97 us/run         1241 runs/s         62037 req/s
  C speedup   :   1.59x vs VM   (compile+link: 2154 ms, -O2)

18. HTTPS/TLS round trip (30 fresh handshakes + echo)  (5 runs)
  bytecode VM :  17514.73 us/run           57 runs/s          1713 handshake+roundtrip/s
                (first check 343.8 us; best of 7: check 168.6 us, bytecode compile 181.2 us)
  native C    :  17319.78 us/run           58 runs/s          1732 handshake+roundtrip/s
  C speedup   :   1.01x vs VM   (compile+link: 360 ms, -O2)

19. text classifier: train (logistic regression, 60 epochs)  (3 runs)
  bytecode VM :  22787.98 us/run           44 runs/s          2633 epoch/s
                (first check 42602.9 us; best of 7: check 4433.5 us, bytecode compile 8296.2 us)
  native C    :  12845.95 us/run           78 runs/s          4671 epoch/s
  C speedup   :   1.77x vs VM   (compile+link: 810 ms, -O2)

20. text classifier: predict (single-message batches, 500x)  (3 runs)
  bytecode VM :  23816.76 us/run           42 runs/s         20994 prediction/s
                (first check 38551.8 us; best of 7: check 4553.4 us, bytecode compile 8437.6 us)
  native C    :  13775.17 us/run           73 runs/s         36297 prediction/s
  C speedup   :   1.73x vs VM   (compile+link: 807 ms, -O2)

21. JSON parse (fixed document, 400x)  (20 runs)
  bytecode VM :  13994.91 us/run           71 runs/s         28582 parse/s
                (first check 1763.6 us; best of 7: check 1590.7 us, bytecode compile 1270.9 us)
  native C    :   1165.21 us/run          858 runs/s        343287 parse/s
  C speedup   :  12.01x vs VM   (compile+link: 649 ms, -O2)

22. tensor matmul 64x64 F32 (pure-C kernel)  (50 runs)
  bytecode VM :    656.76 us/run         1523 runs/s
                (first check 119.5 us; best of 7: check 42.5 us, bytecode compile 34.2 us)
  native C    :    406.70 us/run         2459 runs/s
  C speedup   :   1.61x vs VM   (compile+link: 125 ms, -O2)

23. tensor matmul 64x64 F32 (CBLAS-accelerated kernel)  (50 runs)
  bytecode VM :    508.73 us/run         1966 runs/s
                (first check 118.1 us; best of 7: check 41.1 us, bytecode compile 33.0 us)
  native C    :     14.69 us/run        68078 runs/s
  C speedup   :  34.63x vs VM   (compile+link: 161 ms, -O2)

24. keyed: Set[K] hand-written __hash__/__eq__ (n=10k)  (5 runs)
  bytecode VM :   4634.04 us/run          216 runs/s
                (first check 119.0 us; best of 7: check 39.9 us, bytecode compile 37.9 us)
  native C    :    137.74 us/run         7260 runs/s
  C speedup   :  33.64x vs VM   (compile+link: 124 ms, -O2)

25. keyed: Set[K] @derive[eq, hash] (n=10k)  (5 runs)
  bytecode VM :   1802.88 us/run          555 runs/s
                (first check 129.2 us; best of 7: check 40.4 us, bytecode compile 39.4 us)
  native C    :    316.85 us/run         3156 runs/s
  C speedup   :   5.69x vs VM   (compile+link: 128 ms, -O2)

26. keyed: Set[int] baseline (n=10k)  (5 runs)
  bytecode VM :   1130.67 us/run          884 runs/s
                (first check 97.8 us; best of 7: check 32.8 us, bytecode compile 31.8 us)
  native C    :    247.46 us/run         4041 runs/s
  C speedup   :   4.57x vs VM   (compile+link: 112 ms, -O2)

27. keyed: Dict[K, int] hand-written dunders (n=10k)  (5 runs)
  bytecode VM :   4545.75 us/run          220 runs/s
                (first check 111.1 us; best of 7: check 38.7 us, bytecode compile 37.5 us)
  native C    :    223.65 us/run         4471 runs/s
  C speedup   :  20.33x vs VM   (compile+link: 141 ms, -O2)

28. keyed: control -- K(i) built, Set[int] keyed by k.x (n=10k)  (5 runs)
  bytecode VM :   1492.33 us/run          670 runs/s
                (first check 126.8 us; best of 7: check 46.1 us, bytecode compile 37.8 us)
  native C    :    276.01 us/run         3623 runs/s
  C speedup   :   5.41x vs VM   (compile+link: 129 ms, -O2)

29. parallel for (CPU-bound, 2000 slots x 300-step LCG; single scheduler)  (5 runs)
  bytecode VM :  15532.75 us/run           64 runs/s        128760 slots/s
                (first check 125.6 us; best of 7: check 36.9 us, bytecode compile 33.3 us)
  native C    :   1848.52 us/run          541 runs/s       1081949 slots/s
  C speedup   :   8.40x vs VM   (compile+link: 128 ms, -O2)

30. spawn fan-out/join in a Domain (500 CPU-bound children; single scheduler)  (5 runs)
  bytecode VM :   3796.47 us/run          263 runs/s        131701 children/s
                (first check 109.2 us; best of 7: check 39.5 us, bytecode compile 35.2 us)
  native C    :    472.81 us/run         2115 runs/s       1057496 children/s
  C speedup   :   8.03x vs VM   (compile+link: 94 ms, -O2)

31. keyed: Dict[int, int] baseline (n=10k)  (5 runs)
  bytecode VM :   1037.61 us/run          964 runs/s
                (first check 90.3 us; best of 7: check 33.5 us, bytecode compile 32.1 us)
  native C    :    300.66 us/run         3326 runs/s
  C speedup   :   3.45x vs VM   (compile+link: 115 ms, -O2)

32. hot int loop (2M iterations: (s + i*3) % 1000003)  (5 runs)
  bytecode VM :  41473.39 us/run           24 runs/s      48223689 iters/s
                (first check 73.6 us; best of 7: check 30.0 us, bytecode compile 24.4 us)
  native C    :   4214.27 us/run          237 runs/s     474578379 iters/s
  C speedup   :   9.84x vs VM   (compile+link: 57 ms, -O2)

33. hot float loop (2M iterations: recurrence + compare + accumulate)  (5 runs)
  bytecode VM :  53209.66 us/run           19 runs/s      37587163 iters/s
                (first check 101.0 us; best of 7: check 31.7 us, bytecode compile 28.2 us)
  native C    :   2114.45 us/run          473 runs/s     945870212 iters/s
  C speedup   :  25.16x vs VM   (compile+link: 60 ms, -O2)

---- size scaling: collections, ns per op (flat = O(1), ~10x per decade = linear) ----

S1. List[int]: append, index read, index write, iterate, slice
  n=1000     VM       32.2 ns/op   native        1.1 ns/op   (29.92x)
  n=10000    VM       30.7 ns/op   native        0.7 ns/op   (45.59x)
  n=100000   VM       30.8 ns/op   native        0.7 ns/op   (42.58x)
  n=1000000  VM       31.0 ns/op   native        0.7 ns/op   (45.69x)

S2. Set[int]: add, lookup (`in`)
  n=1000     VM       59.1 ns/op   native        5.8 ns/op   (10.23x)
  n=10000    VM       56.2 ns/op   native       12.3 ns/op   (4.57x)
  n=100000   VM       62.5 ns/op   native       16.6 ns/op   (3.76x)

S3. Dict[int, int]: set, get, `in`
  n=1000     VM       40.8 ns/op   native        7.2 ns/op   (5.68x)
  n=10000    VM       38.8 ns/op   native       10.3 ns/op   (3.77x)
  n=100000   VM       42.9 ns/op   native       14.3 ns/op   (3.00x)

S4. Dict[str, int]: set, get, `in` (key built by str(i))
  n=1000     VM       84.6 ns/op   native       24.6 ns/op   (3.44x)
  n=10000    VM       82.6 ns/op   native       24.8 ns/op   (3.33x)
  n=100000   VM       86.9 ns/op   native       32.9 ns/op   (2.64x)

S5. str: concat in a loop, split, join
  n=1000     VM       31.9 ns/op   native        4.9 ns/op   (6.50x)
  n=10000    VM       27.5 ns/op   native        5.1 ns/op   (5.39x)
  n=100000   VM       27.3 ns/op   native        5.8 ns/op   (4.72x)

---- floor-amortized (per-kernel compute, engine floor divided out) ----

A1. integer hash (100-step LCG x repeat)  (8 spins x 3000 kernels, floor amortized)
  bytecode VM :     2.169 us/kernel        461002 kernels/s
  native C    :     0.248 us/kernel       4026294 kernels/s
  C speedup   :   8.73x vs VM

A2. recursion (fibonacci x repeat)  (8 spins x 1000 kernels, floor amortized)
  bytecode VM :   102.919 us/kernel          9716 kernels/s
  native C    :     2.091 us/kernel        478154 kernels/s
  C speedup   :  49.21x vs VM

A3. float kernel (mandelbrot escape x repeat)  (8 spins x 3000 kernels, floor amortized)
  bytecode VM :     3.789 us/kernel        263932 kernels/s
  native C    :     0.120 us/kernel       8299880 kernels/s
  C speedup   :  31.45x vs VM

A4. list build+sum (50-element x repeat)  (8 spins x 2000 kernels, floor amortized)
  bytecode VM :     4.723 us/kernel        211721 kernels/s
  native C    :     0.081 us/kernel      12332433 kernels/s
  C speedup   :  58.25x vs VM

note: every run includes one single-core engine create/run/destroy (see benchmark 3).
      the VM amortises compilation across runs.
      first check is one sample of a fresh AST; the rest are the best of 7, later checks re-reading it. Parsing is untimed.
```

## bench_multicore (unpinned: sweeps its own thread count)

```
bench_multicore: 32 logical CPUs, sweep up to 16 schedulers, scale 100%, cpu affinity off
---- paired: every scheduler shares the cluster sync pair ----
yield       n=1  32768 tasks x 20          0.7755 s     0.845 Mops/s  speedup  1.00x
yield       n=2  32768 tasks x 20          0.3967 s     1.652 Mops/s  speedup  1.95x
yield       n=4  32768 tasks x 20          0.2106 s     3.111 Mops/s  speedup  3.68x
yield       n=8  32768 tasks x 20          0.1055 s     6.211 Mops/s  speedup  7.35x
yield       n=16 32768 tasks x 20          0.0620 s    10.563 Mops/s  speedup 12.50x
spawn       n=1  1048575 nodes             0.4588 s     2.285 Mops/s  speedup  1.00x
spawn       n=2  1048575 nodes             0.3085 s     3.399 Mops/s  speedup  1.49x
spawn       n=4  1048575 nodes             0.1642 s     6.386 Mops/s  speedup  2.79x
spawn       n=8  1048575 nodes             0.1108 s     9.463 Mops/s  speedup  4.14x
spawn       n=16 1048575 nodes             0.1619 s     6.476 Mops/s  speedup  2.83x
pingpong    n=1  1 pair x 50000 rt         0.0160 s     6.238 Mops/s  speedup  1.00x  rt latency     321 ns (local mailbox, no bus)
pingpong    n=2  1 pair x 50000 rt         0.7060 s     0.142 Mops/s  speedup  0.02x  rt latency   14120 ns (via bus)
pingpong    n=4  2 pairs x 50000 rt        0.7480 s     0.267 Mops/s  speedup  0.04x  rt latency   14960 ns (via bus)
pingpong    n=8  4 pairs x 50000 rt        0.2798 s     1.430 Mops/s  speedup  0.23x  rt latency    5596 ns (via bus)
pingpong    n=16 8 pairs x 50000 rt        0.5712 s     1.401 Mops/s  speedup  0.22x  rt latency   11424 ns (via bus)
imbalance   n=1  200000 tasks, steal on    0.4216 s     0.474 Mops/s  speedup  1.00x
imbalance   n=2  200000 tasks, steal on    0.2158 s     0.927 Mops/s  speedup  1.95x  steal off 0.4196 s (on/off 1.94x)
imbalance   n=4  200000 tasks, steal on    0.1165 s     1.717 Mops/s  speedup  3.62x  steal off 0.4212 s (on/off 3.62x)
imbalance   n=8  200000 tasks, steal on    0.0709 s     2.821 Mops/s  speedup  5.95x  steal off 0.4190 s (on/off 5.91x)
imbalance   n=16 200000 tasks, steal on    0.0714 s     2.800 Mops/s  speedup  5.90x  steal off 0.4195 s (on/off 5.87x)
---- unpaired (/u): no sync pair, the velo driver's ordinary cores; an idle core parks passive in a termination group ----
yield/u     n=1  32768 tasks x 20          0.7286 s     0.899 Mops/s  speedup  1.00x  vs paired  1.06x  idled-out 0/1
yield/u     n=2  32768 tasks x 20          0.3660 s     1.790 Mops/s  speedup  1.99x  vs paired  1.08x  idled-out 0/2
yield/u     n=4  32768 tasks x 20          0.1851 s     3.541 Mops/s  speedup  3.94x  vs paired  1.14x  idled-out 0/4
yield/u     n=8  32768 tasks x 20          0.0956 s     6.853 Mops/s  speedup  7.62x  vs paired  1.10x  idled-out 0/8
yield/u     n=16 32768 tasks x 20          0.0501 s    13.081 Mops/s  speedup 14.54x  vs paired  1.24x  idled-out 0/16
spawn/u     n=1  1048575 nodes             0.3870 s     2.709 Mops/s  speedup  1.00x  vs paired  1.19x  idled-out 0/1
spawn/u     n=2  1048575 nodes             0.2629 s     3.989 Mops/s  speedup  1.47x  vs paired  1.17x  idled-out 0/2
spawn/u     n=4  1048575 nodes             0.1404 s     7.468 Mops/s  speedup  2.76x  vs paired  1.17x  idled-out 0/4
spawn/u     n=8  1048575 nodes             0.0902 s    11.627 Mops/s  speedup  4.29x  vs paired  1.23x  idled-out 0/8
spawn/u     n=16 1048575 nodes             0.0736 s    14.241 Mops/s  speedup  5.26x  vs paired  2.20x  idled-out 0/16
pingpong/u  n=1  1 pair x 50000 rt         0.0083 s    12.043 Mops/s  speedup  1.00x  vs paired  1.93x  rt latency     166 ns (local mailbox, no bus)
pingpong/u  n=2  1 pair x 50000 rt         0.0900 s     1.111 Mops/s  speedup  0.09x  vs paired  7.85x  rt latency    1799 ns (via bus)
pingpong/u  n=4  2 pairs x 50000 rt        0.0810 s     2.469 Mops/s  speedup  0.21x  vs paired  9.24x  rt latency    1620 ns (via bus)
pingpong/u  n=8  4 pairs x 50000 rt        0.0893 s     4.477 Mops/s  speedup  0.37x  vs paired  3.13x  rt latency    1787 ns (via bus)
pingpong/u  n=16 8 pairs x 50000 rt        0.1878 s     4.259 Mops/s  speedup  0.35x  vs paired  3.04x  rt latency    3756 ns (via bus)
imbalance/u n=1  200000 tasks, steal on    0.4221 s     0.474 Mops/s  speedup  1.00x  vs paired  1.00x
imbalance/u n=2  200000 tasks, steal on    0.2132 s     0.938 Mops/s  speedup  1.98x  vs paired  1.01x  steal off 0.4215 s (on/off 1.98x) idled-out 0/2
imbalance/u n=4  200000 tasks, steal on    0.1088 s     1.839 Mops/s  speedup  3.88x  vs paired  1.07x  steal off 0.4195 s (on/off 3.86x) idled-out 0/4
imbalance/u n=8  200000 tasks, steal on    0.0664 s     3.012 Mops/s  speedup  6.36x  vs paired  1.07x  steal off 0.4175 s (on/off 6.29x) idled-out 0/8
imbalance/u n=16 200000 tasks, steal on    0.0633 s     3.160 Mops/s  speedup  6.67x  vs paired  1.13x  steal off 0.4184 s (on/off 6.61x) idled-out 0/16
bench_multicore: all results verified
```

## bench_ptrie

```
ptrie benchmark (WIDTH=6)  N=500000 keys  M=1000000 churn ops  (bare thread)
------------------------------------------------------------
insert  :   163.7 ns/op        6.11 M/s   (with GC)   ~30 live bytes/key
find hit :    32.8 ns/find     30.49 M/s
find miss:    20.4 ns/find     48.97 M/s
walk    :     4.5 ns/entry   222.52 M/s
replace :   174.7 ns/op        5.72 M/s   (with GC; reclaim is 34.2 ns/op of that)
reclaim :  8761.2 ns/call    over 3907 calls, steady pending ~1072 nodes
insert  :   340.3 ns/op        2.94 M/s   (compute only, no GC)
------------------------------------------------------------
allocation traffic (malloc+free of 48-byte node blocks):
  2 pairs/op :     4.7 ns/op
  4 pairs/op :     9.1 ns/op
  6 pairs/op :    13.5 ns/op
  8 pairs/op :    17.9 ns/op
  (a build/replace path-copies ~4 nodes for N=500000; compare to replace ns/op above)
------------------------------------------------------------
interpretation (is Phase 4 warranted?):
  - reclamation is 20% of write cost (freeing scattered nodes);
    an arena with bulk reset is where Phase 4 would help writes.
  - live overhead ~30 bytes/key -> memory is NOT a concern,
    so compaction for footprint is not justified.
  - reads allocate nothing; their cost is cache misses per level,
    addressed by a wider WIDTH (fewer levels), not the allocator.
```

## bench_ptrie_append_off -- not run (takes its sizes as arguments; its own gate runs it)

## bench_ptrie_append_on -- not run (takes its sizes as arguments; its own gate runs it)

## bench_ptrie_attempts (unpinned: sweeps its own thread count)

```
bench_ptrie_attempts: scale 100%, up to 8 writers
bench_ptrie_attempts: load1 1.00 at start
one attempt = `body` reads + one increment of a shared counter; a re-run takes the commit gate
  body   W   commits    holds hold-mean-ns  hold-max-ns   reruns/c   limbo-pk  commits/s
     1   1     20000        0            0            0      0.000         32    9290503
     1   2     40000    35575          334         3410      0.889        129    2133235
     1   4     80000    75357          203         3560      0.942        159    3623544
     1   8    160000   151041          446        15200      0.944         89    1640759
    64   1      4000        0            0            0      0.000         32     896697
    64   2      8000     7923         1350         9320      0.990         64     566574
    64   4     16000    15986         1382        13740      0.999         63     660103
    64   8     32000    31950         1491         6070      0.998         64     593078
 10000   1       100        0            0            0      0.000         32       9221
 10000   2       200      199       101742       121960      0.995         64       8141
 10000   4       400      398       102301       283031      0.995         63       9718
 10000   8       800      799       102704       226991      0.999         63       9693
bench_ptrie_attempts: load1 1.00 at end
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
      width 3B:93.2% 4B:6.8%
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
   (e) variable-width child offsets: 21 nodes, saves 5.3% (no width tag counted)
      width 3B:71.4% 4B:28.6%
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
      width 2B:0.1% 3B:28.5% 4B:71.4%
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
      width 3B:56.7% 4B:43.3%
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
      width 1B:0.0% 2B:2.5% 3B:21.2% 4B:76.3%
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
      width 1B:0.0% 2B:0.1% 3B:28.3% 4B:71.6%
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
      width 2B:0.0% 3B:23.7% 4B:76.3%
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
      width 1B:0.0% 2B:0.1% 3B:19.0% 4B:80.9%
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
      width 1B:0.1% 2B:0.3% 3B:6.3% 4B:93.2%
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
      width 3B:5.3% 4B:94.7%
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
      width 1B:0.0% 2B:0.1% 3B:23.2% 4B:76.7%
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
      width 1B:0.0% 2B:0.1% 3B:24.5% 4B:75.4%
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
writers S=4 N=20000 M=20000 own build     11.912 Mops/s      6.7 ms
writers S=4 N=20000 M=20000 own replace   12.570 Mops/s      6.4 ms
writers S=4 N=20000 M=20000 own destroy  837.515 Mops/s      0.1 ms
writers peak RSS 16256 KB, after 15712 KB
```

## bench_regex

```
bench_regex: 1000000-byte subjects, best of 5
row                                       ns/byte    matched
literal-run, group 0 only                    9.75    1000000
alternation*, group 0 only                   8.48    1000000
class+digits, group 0 only                  10.69     999999
non-quantified groups                       26.96    1000000
quantified group (ab)+                      12.57    1000000
quantified group (\d+)(,\d+)*               16.83    1000000
nested quantified ((a|b)c)*                 16.71    1000000
scanner (3 rules)                           12.09    1000000
```

## bench_shared_coll (unpinned: sweeps its own thread count)

```
# Shared collections through the language (bench/shared_coll)

| Field | Value |
|---|---|
| Timestamp (UTC) | 2026-11-15T15:29:46Z |
| Timestamp (local) | 2026-11-15 17:29:46 +0200 |
| Velo version | 0.1.3 |
| CPU | AMD Ryzen 9 9950X 16-Core Processor (16 cores / 32 threads) |
| Cache | L1d 768 KiB (16 instances) / L2 16 MiB (16 instances) / L3 64 MiB (2 instances) |
| Memory | 30.0 GB |
| OS | Ubuntu 26.04.1 LTS (kernel 7.0.0-38-generic) |
| Compiler | cc (Ubuntu 15.2.0-16ubuntu1) 15.2.0 |
| libc | ldd (Ubuntu GLIBC 2.43-2ubuntu2.7) 2.43 (dynamic) |
| Git hash | f4fb4eea9 (DIRTY (uncommitted changes present)) |
| Git hash (full) | f4fb4eea915608fcaf706abc6599290653ebca3e |
| Build type | Release |
| VELO_TENSOR_ACCEL | ON |
| VELO_HAVE_CBLAS | 1 |
| VELO_EXTERN (FFI) | ON |
| VELO_HAVE_SQLITE3 | 1 |
| CPU affinity | off |
| Load average (1/5/15m) | 8.04 5.51 5.59 |


Profile `report`, build `build-rel`. 1-minute load at run start: min 1.06, max 9.15; at the end 8.04. A row measured above load 1 is not an idle-box number.

## Speed (Mops/s, best of the trials ± spread)

W = S client tasks, one per scheduler. `ratio` is the shared Dict over the best control (owner or batching owner) at the same S; `active` counts the schedulers whose slice time reached a tenth of the busiest one's in the shared Dict run (VELO_SCHEDSTATS). The floor rows are one task: a local `Dict` and a `shared Dict`.

### native, rand keys

| mix | S | shared Dict | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|
| 99 | Dict floor | 56.79 | | | | |
| 99 | shared Dict floor | 43.38 | | | | |
| 99 | 1 | 43.88 | 2.81 | 27.39 | 1.6x | 1/1 |
| 99 | 8 | 145.33 | 1.18 | 25.44 | 5.7x | 8/8 |
| 99 | 32 | 152.08 | 1.49 | 17.01 | 8.9x | 32/32 |
| 90 | Dict floor | 53.35 | | | | |
| 90 | shared Dict floor | 30.78 | | | | |
| 90 | 1 | 32.23 | 2.92 | 26.19 | 1.2x | 1/1 |
| 90 | 8 | 35.63 | 1.14 | 17.68 | 2.0x | 8/8 |
| 90 | 32 | 34.09 | 0.93 | 10.21 | 3.3x | 32/32 |
| 50 | Dict floor | 41.12 | | | | |
| 50 | shared Dict floor | 14.96 | | | | |
| 50 | 1 | 14.97 | 2.73 | 22.85 | 0.7x | 1/1 |
| 50 | 8 | 8.02 | 1.52 | 7.87 | 1.0x | 8/8 |
| 50 | 32 | 9.10 | 0.97 | 4.00 | 2.3x | 32/32 |

### native, dense keys

| mix | S | shared Dict | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|
| 99 | Dict floor | 93.72 | | | | |
| 99 | shared Dict floor | 68.62 | | | | |
| 99 | 1 | 69.65 | 2.90 | 30.78 | 2.3x | 1/1 |
| 99 | 8 | 191.76 | 1.56 | 25.59 | 7.5x | 8/8 |
| 99 | 32 | 167.44 | 1.00 | 19.02 | 8.8x | 32/32 |
| 90 | Dict floor | 84.74 | | | | |
| 90 | shared Dict floor | 48.25 | | | | |
| 90 | 1 | 48.91 | 2.81 | 29.51 | 1.7x | 1/1 |
| 90 | 8 | 36.44 | 1.29 | 18.74 | 1.9x | 8/8 |
| 90 | 32 | 23.28 | 1.02 | 10.73 | 2.2x | 32/32 |
| 50 | Dict floor | 50.92 | | | | |
| 50 | shared Dict floor | 20.29 | | | | |
| 50 | 1 | 20.82 | 2.71 | 24.41 | 0.9x | 1/1 |
| 50 | 8 | 7.86 | 1.45 | 8.01 | 1.0x | 8/8 |
| 50 | 32 | 5.32 | 1.09 | 3.80 | 1.4x | 32/32 |

### native, enum keys

| mix | S | shared Dict | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|
| 99 | Dict floor | 95.06 | | | | |
| 99 | shared Dict floor | 71.06 | | | | |
| 99 | 1 | 70.88 | 2.85 | 31.47 | 2.3x | 1/1 |
| 99 | 8 | 224.34 | 1.08 | 29.59 | 7.6x | 8/8 |
| 99 | 32 | 185.75 | 1.83 | 22.01 | 8.4x | 32/32 |
| 90 | Dict floor | 94.86 | | | | |
| 90 | shared Dict floor | 53.77 | | | | |
| 90 | 1 | 55.16 | 2.81 | 31.82 | 1.7x | 1/1 |
| 90 | 8 | 31.11 | 1.63 | 27.03 | 1.2x | 8/8 |
| 90 | 32 | 33.06 | 1.11 | 28.70 | 1.2x | 32/32 |
| 50 | Dict floor | 94.89 | | | | |
| 50 | shared Dict floor | 27.52 | | | | |
| 50 | 1 | 27.60 | 2.98 | 32.29 | 0.9x | 1/1 |
| 50 | 8 | 7.20 | 1.34 | 29.89 | 0.2x | 8/8 |
| 50 | 32 | 7.44 | 1.62 | 17.32 | 0.4x | 32/32 |

### native, str keys

| mix | S | shared Dict | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|
| 99 | Dict floor | 32.47 | | | | |
| 99 | shared Dict floor | 21.84 | | | | |
| 99 | 1 | 22.08 | 2.81 | 20.00 | 1.1x | 1/1 |
| 99 | 8 | 89.94 | 1.90 | 16.93 | 5.3x | 8/8 |
| 99 | 32 | 143.33 | 1.55 | 16.64 | 8.6x | 32/32 |
| 90 | Dict floor | 30.80 | | | | |
| 90 | shared Dict floor | 17.45 | | | | |
| 90 | 1 | 17.86 | 2.80 | 19.30 | 0.9x | 1/1 |
| 90 | 8 | 34.08 | 1.30 | 13.38 | 2.5x | 8/8 |
| 90 | 32 | 26.10 | 1.33 | 8.65 | 3.0x | 32/32 |
| 50 | Dict floor | 25.55 | | | | |
| 50 | shared Dict floor | 10.04 | | | | |
| 50 | 1 | 10.05 | 2.73 | 17.00 | 0.6x | 1/1 |
| 50 | 8 | 7.85 | 1.53 | 7.09 | 1.1x | 8/8 |
| 50 | 32 | 6.21 | 1.09 | 3.37 | 1.8x | 32/32 |

### vm, rand keys

| mix | S | shared Dict | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|
| 99 | Dict floor | 3.22 | | | | |
| 99 | shared Dict floor | 3.00 | | | | |
| 99 | 1 | 3.06 | 1.38 | 1.99 | 1.5x | 1/1 |
| 99 | 8 | 21.47 | 1.37 | 4.42 | 4.9x | 8/8 |
| 99 | 32 | 29.58 | 1.13 | 5.18 | 5.7x | 32/32 |
| 90 | Dict floor | 3.13 | | | | |
| 90 | shared Dict floor | 2.93 | | | | |
| 90 | 1 | 2.92 | 1.37 | 1.96 | 1.5x | 1/1 |
| 90 | 8 | 15.46 | 1.55 | 4.27 | 3.6x | 8/8 |
| 90 | 32 | 23.41 | 1.04 | 4.15 | 5.6x | 32/32 |
| 50 | Dict floor | 2.97 | | | | |
| 50 | shared Dict floor | 2.58 | | | | |
| 50 | 1 | 2.58 | 1.28 | 1.88 | 1.4x | 1/1 |
| 50 | 8 | 7.21 | 1.32 | 3.20 | 2.2x | 8/8 |
| 50 | 32 | 8.48 | 0.79 | 2.45 | 3.5x | 32/32 |

### vm, dense keys

| mix | S | shared Dict | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|
| 99 | Dict floor | 3.65 | | | | |
| 99 | shared Dict floor | 3.46 | | | | |
| 99 | 1 | 3.49 | 1.39 | 2.13 | 1.6x | 1/1 |
| 99 | 8 | 25.01 | 1.15 | 5.10 | 4.9x | 8/8 |
| 99 | 32 | 34.37 | 0.97 | 4.94 | 7.0x | 32/32 |
| 90 | Dict floor | 3.55 | | | | |
| 90 | shared Dict floor | 3.36 | | | | |
| 90 | 1 | 3.35 | 1.43 | 2.10 | 1.6x | 1/1 |
| 90 | 8 | 17.91 | 1.01 | 4.72 | 3.8x | 8/8 |
| 90 | 32 | 17.07 | 0.77 | 4.60 | 3.7x | 32/32 |
| 50 | Dict floor | 3.23 | | | | |
| 50 | shared Dict floor | 2.95 | | | | |
| 50 | 1 | 2.94 | 1.39 | 1.99 | 1.5x | 1/1 |
| 50 | 8 | 9.53 | 1.42 | 3.19 | 3.0x | 8/8 |
| 50 | 32 | 5.29 | 0.83 | 2.69 | 2.0x | 32/32 |

### vm, enum keys

| mix | S | shared Dict | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|
| 99 | Dict floor | 3.38 | | | | |
| 99 | shared Dict floor | 3.30 | | | | |
| 99 | 1 | 3.33 | 1.42 | 2.03 | 1.6x | 1/1 |
| 99 | 8 | 23.60 | 1.03 | 4.97 | 4.7x | 8/8 |
| 99 | 32 | 37.82 | 1.01 | 5.41 | 7.0x | 32/32 |
| 90 | Dict floor | 3.48 | | | | |
| 90 | shared Dict floor | 3.22 | | | | |
| 90 | 1 | 3.25 | 1.41 | 2.02 | 1.6x | 1/1 |
| 90 | 8 | 20.70 | 1.11 | 5.03 | 4.1x | 8/8 |
| 90 | 32 | 14.06 | 0.85 | 5.85 | 2.4x | 32/32 |
| 50 | Dict floor | 3.30 | | | | |
| 50 | shared Dict floor | 3.02 | | | | |
| 50 | 1 | 2.99 | 1.30 | 2.02 | 1.5x | 1/1 |
| 50 | 8 | 8.71 | 1.11 | 4.33 | 2.0x | 8/8 |
| 50 | 32 | 7.11 | 0.81 | 4.89 | 1.5x | 32/32 |

### vm, str keys

| mix | S | shared Dict | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|
| 99 | Dict floor | 3.21 | | | | |
| 99 | shared Dict floor | 2.97 | | | | |
| 99 | 1 | 2.98 | 1.32 | 2.00 | 1.5x | 1/1 |
| 99 | 8 | 20.00 | 0.96 | 4.52 | 4.4x | 8/8 |
| 99 | 32 | 34.60 | 0.81 | 4.71 | 7.4x | 32/32 |
| 90 | Dict floor | 3.15 | | | | |
| 90 | shared Dict floor | 2.78 | | | | |
| 90 | 1 | 2.83 | 1.37 | 1.97 | 1.4x | 1/1 |
| 90 | 8 | 16.88 | 1.51 | 3.87 | 4.4x | 8/8 |
| 90 | 32 | 16.74 | 0.86 | 4.00 | 4.2x | 32/32 |
| 50 | Dict floor | 2.95 | | | | |
| 50 | shared Dict floor | 2.44 | | | | |
| 50 | 1 | 2.44 | 1.29 | 1.86 | 1.3x | 1/1 |
| 50 | 8 | 9.71 | 0.76 | 3.17 | 3.1x | 8/8 |
| 50 | 32 | 5.75 | 0.74 | 2.31 | 2.5x | 32/32 |

## Latency (ns, p50 / p99, the lowest over the trials)

Every op of the timed phase is bracketed by a `monotonic_ns()` pair, so each value includes one pair's cost (p50 of a bare pair: native 22 ns, vm 50 ns). The histogram's buckets are 4 ns wide below 16 us. `batch` is one batching-owner round trip of 64 ops. del/ins exist only for the int and str key sets (an enum task owns no key to delete).

### native, mix 99

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 22 / 42 | 22 / 42 | 22 / 42 | 22 / 50 | 22 / 42 | 90 / 122 | 30 / 50 | - |
| rand | floor_shared | 1 | 30 / 42 | 30 / 42 | 30 / 42 | 102 / 150 | 110 / 162 | 102 / 150 | 110 / 150 | - |
| rand | shared | 1 | 30 / 42 | 30 / 30 | 30 / 42 | 102 / 162 | 110 / 162 | 110 / 162 | 110 / 162 | - |
| rand | shared | 8 | 30 / 162 | 30 / 150 | 30 / 142 | 150 / 690 | 162 / 610 | 242 / 710 | 242 / 682 | - |
| rand | shared | 32 | 50 / 510 | 50 / 502 | 50 / 442 | 722 / 2490 | 702 / 2370 | 830 / 2402 | 790 / 2150 | - |
| rand | owner | 1 | 342 / 522 | 350 / 530 | 350 / 542 | 362 / 642 | 350 / 522 | 430 / 882 | 362 / 570 | - |
| rand | owner | 8 | 3082 / 12030 | 3090 / 11930 | 3090 / 12190 | 3102 / 12542 | 3110 / 11602 | 4022 / 11902 | 3082 / 10982 | - |
| rand | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 40960 / 57344 | 24576 / 40960 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 1322 / 1710 |
| rand | batch | 8 | - | - | - | - | - | - | - | 9910 / 13362 |
| rand | batch | 32 | - | - | - | - | - | - | - | 73728 / 122880 |
| dense | floor | 1 | 22 / 42 | 22 / 42 | 22 / 42 | 22 / 50 | 22 / 42 | 102 / 130 | 30 / 50 | - |
| dense | floor_shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 90 / 142 | 90 / 142 | 90 / 142 | 90 / 130 | - |
| dense | shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 90 / 142 | 90 / 142 | 90 / 150 | 90 / 142 | - |
| dense | shared | 8 | 30 / 322 | 30 / 310 | 22 / 250 | 270 / 1030 | 282 / 1010 | 370 / 1282 | 390 / 1162 | - |
| dense | shared | 32 | 42 / 582 | 42 / 570 | 30 / 402 | 702 / 3082 | 722 / 3382 | 902 / 4350 | 882 / 3122 | - |
| dense | owner | 1 | 342 / 370 | 342 / 370 | 342 / 370 | 350 / 370 | 350 / 382 | 430 / 450 | 362 / 382 | - |
| dense | owner | 8 | 3082 / 7330 | 3082 / 7430 | 3082 / 7462 | 3090 / 7610 | 3090 / 7190 | 3890 / 9662 | 3102 / 6782 | - |
| dense | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 24576 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 1122 / 1562 |
| dense | batch | 8 | - | - | - | - | - | - | - | 7962 / 14662 |
| dense | batch | 32 | - | - | - | - | - | - | - | 73728 / 139264 |
| enum | floor | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 22 / 30 | 22 / 30 | - | - | - |
| enum | floor_shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 62 / 110 | 62 / 110 | - | - | - |
| enum | shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 62 / 102 | 62 / 110 | - | - | - |
| enum | shared | 8 | 30 / 242 | 30 / 242 | 30 / 230 | 210 / 862 | 222 / 890 | - | - | - |
| enum | shared | 32 | 42 / 590 | 30 / 582 | 30 / 430 | 470 / 3110 | 510 / 3082 | - | - | - |
| enum | owner | 1 | 350 / 382 | 350 / 382 | 362 / 390 | 362 / 382 | 362 / 370 | - | - | - |
| enum | owner | 8 | 3442 / 24576 | 3450 / 24576 | 3450 / 24576 | 3362 / 24576 | 3490 / 16130 | - | - | - |
| enum | owner | 32 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 16362 / 24576 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 1070 / 1510 |
| enum | batch | 8 | - | - | - | - | - | - | - | 7322 / 10322 |
| enum | batch | 32 | - | - | - | - | - | - | - | 57344 / 90112 |
| str | floor | 1 | 42 / 70 | 42 / 70 | 42 / 70 | 42 / 70 | 42 / 70 | 130 / 170 | 50 / 70 | - |
| str | floor_shared | 1 | 62 / 70 | 50 / 70 | 50 / 70 | 142 / 190 | 142 / 182 | 162 / 202 | 150 / 202 | - |
| str | shared | 1 | 50 / 70 | 50 / 70 | 50 / 70 | 142 / 190 | 130 / 190 | 150 / 210 | 150 / 222 | - |
| str | shared | 8 | 70 / 162 | 70 / 150 | 70 / 162 | 302 / 990 | 282 / 850 | 370 / 910 | 362 / 910 | - |
| str | shared | 32 | 90 / 502 | 90 / 502 | 90 / 510 | 750 / 2330 | 670 / 2282 | 910 / 2610 | 870 / 2410 | - |
| str | owner | 1 | 362 / 390 | 362 / 390 | 362 / 390 | 362 / 390 | 362 / 390 | 450 / 482 | 370 / 402 | - |
| str | owner | 8 | 4010 / 24576 | 4010 / 24576 | 4010 / 24576 | 3750 / 14150 | 4090 / 24576 | 5150 / 24576 | 4010 / 24576 | - |
| str | owner | 32 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 73728 | 24576 / 24576 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 2370 / 2822 |
| str | batch | 8 | - | - | - | - | - | - | - | 24576 / 24576 |
| str | batch | 32 | - | - | - | - | - | - | - | 90112 / 139264 |

### native, mix 90

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 22 / 42 | 22 / 42 | 22 / 42 | 22 / 42 | 22 / 50 | 90 / 102 | 30 / 30 | - |
| rand | floor_shared | 1 | 30 / 62 | 30 / 62 | 30 / 50 | 102 / 210 | 102 / 222 | 102 / 210 | 102 / 210 | - |
| rand | shared | 1 | 30 / 42 | 30 / 42 | 30 / 42 | 102 / 150 | 102 / 122 | 102 / 150 | 102 / 122 | - |
| rand | shared | 8 | 122 / 250 | 110 / 250 | 90 / 242 | 542 / 2042 | 590 / 2102 | 642 / 2382 | 602 / 1762 | - |
| rand | shared | 32 | 182 / 690 | 182 / 702 | 130 / 582 | 2502 / 40960 | 2550 / 40960 | 2350 / 122880 | 2142 / 139264 | - |
| rand | owner | 1 | 342 / 370 | 342 / 382 | 342 / 362 | 350 / 382 | 350 / 370 | 410 / 442 | 350 / 370 | - |
| rand | owner | 8 | 3210 / 12510 | 3210 / 12710 | 3210 / 12562 | 3170 / 12142 | 3190 / 11870 | 4030 / 13090 | 2982 / 12082 | - |
| rand | owner | 32 | 24576 / 40960 | 24576 / 40960 | 40960 / 40960 | 40960 / 57344 | 40960 / 40960 | 40960 / 57344 | 40960 / 57344 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 1410 / 1830 |
| rand | batch | 8 | - | - | - | - | - | - | - | 24576 / 24576 |
| rand | batch | 32 | - | - | - | - | - | - | - | 155648 / 303104 |
| dense | floor | 1 | 22 / 42 | 22 / 42 | 22 / 42 | 22 / 42 | 22 / 42 | 102 / 122 | 30 / 30 | - |
| dense | floor_shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 90 / 130 | 82 / 110 | 90 / 130 | 90 / 110 | - |
| dense | shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 82 / 130 | 82 / 102 | 90 / 142 | 82 / 102 | - |
| dense | shared | 8 | 90 / 242 | 82 / 230 | 62 / 150 | 542 / 3302 | 602 / 3142 | 650 / 2890 | 610 / 2062 | - |
| dense | shared | 32 | 50 / 602 | 42 / 602 | 42 / 390 | 11070 / 106496 | 9962 / 90112 | 10762 / 106496 | 8870 / 90112 | - |
| dense | owner | 1 | 342 / 382 | 342 / 382 | 350 / 362 | 350 / 382 | 350 / 382 | 422 / 462 | 362 / 382 | - |
| dense | owner | 8 | 4182 / 24576 | 4222 / 24576 | 4202 / 24576 | 4202 / 24576 | 4182 / 24576 | 5322 / 24576 | 3802 / 24576 | - |
| dense | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 57344 | 24576 / 57344 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 1222 / 1670 |
| dense | batch | 8 | - | - | - | - | - | - | - | 24576 / 24576 |
| dense | batch | 32 | - | - | - | - | - | - | - | 155648 / 270336 |
| enum | floor | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 22 / 30 | 22 / 30 | - | - | - |
| enum | floor_shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 62 / 102 | 62 / 82 | - | - | - |
| enum | shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 62 / 102 | 62 / 82 | - | - | - |
| enum | shared | 8 | 62 / 182 | 62 / 182 | 50 / 130 | 222 / 4510 | 250 / 5190 | - | - | - |
| enum | shared | 32 | 50 / 590 | 50 / 590 | 42 / 410 | 4450 / 57344 | 4662 / 57344 | - | - | - |
| enum | owner | 1 | 342 / 362 | 330 / 362 | 342 / 362 | 342 / 362 | 342 / 362 | - | - | - |
| enum | owner | 8 | 3002 / 10802 | 3010 / 10902 | 3010 / 10770 | 3022 / 10690 | 3002 / 10602 | - | - | - |
| enum | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 1062 / 1470 |
| enum | batch | 8 | - | - | - | - | - | - | - | 7362 / 9882 |
| enum | batch | 32 | - | - | - | - | - | - | - | 40960 / 57344 |
| str | floor | 1 | 42 / 70 | 42 / 70 | 42 / 70 | 42 / 70 | 42 / 70 | 122 / 142 | 42 / 50 | - |
| str | floor_shared | 1 | 62 / 70 | 62 / 70 | 50 / 70 | 142 / 210 | 130 / 170 | 150 / 210 | 150 / 190 | - |
| str | shared | 1 | 62 / 70 | 62 / 70 | 50 / 70 | 142 / 222 | 142 / 170 | 150 / 202 | 150 / 182 | - |
| str | shared | 8 | 122 / 230 | 122 / 230 | 130 / 250 | 482 / 2090 | 470 / 2062 | 550 / 2330 | 530 / 1870 | - |
| str | shared | 32 | 282 / 762 | 282 / 762 | 290 / 782 | 6330 / 57344 | 6250 / 57344 | 6322 / 57344 | 6990 / 57344 | - |
| str | owner | 1 | 362 / 402 | 362 / 390 | 362 / 390 | 362 / 402 | 362 / 390 | 442 / 482 | 362 / 390 | - |
| str | owner | 8 | 3170 / 7262 | 3170 / 7290 | 3170 / 7322 | 3170 / 7102 | 3162 / 7330 | 3942 / 8090 | 3062 / 5742 | - |
| str | owner | 32 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 2450 / 2922 |
| str | batch | 8 | - | - | - | - | - | - | - | 24576 / 40960 |
| str | batch | 32 | - | - | - | - | - | - | - | 188416 / 270336 |

### native, mix 50

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 22 / 42 | 22 / 42 | 22 / 42 | 22 / 42 | 22 / 42 | 90 / 122 | 30 / 30 | - |
| rand | floor_shared | 1 | 30 / 42 | 30 / 42 | 30 / 42 | 102 / 130 | 102 / 130 | 102 / 130 | 102 / 130 | - |
| rand | shared | 1 | 30 / 42 | 30 / 42 | 30 / 50 | 102 / 150 | 102 / 150 | 102 / 150 | 102 / 142 | - |
| rand | shared | 8 | 162 / 290 | 150 / 282 | 110 / 270 | 882 / 24576 | 962 / 24576 | 1050 / 24576 | 750 / 3070 | - |
| rand | shared | 32 | 270 / 730 | 270 / 730 | 202 / 630 | 4722 / 57344 | 4890 / 57344 | 4002 / 40960 | 4102 / 40960 | - |
| rand | owner | 1 | 342 / 402 | 350 / 402 | 350 / 382 | 350 / 402 | 350 / 402 | 410 / 482 | 350 / 382 | - |
| rand | owner | 8 | 3890 / 11542 | 3890 / 11542 | 3882 / 11710 | 3850 / 11470 | 3862 / 11590 | 4742 / 12550 | 3742 / 10190 | - |
| rand | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 1790 / 2322 |
| rand | batch | 8 | - | - | - | - | - | - | - | 57344 / 73728 |
| rand | batch | 32 | - | - | - | - | - | - | - | 450560 / 696320 |
| dense | floor | 1 | 22 / 42 | 22 / 42 | 22 / 42 | 22 / 42 | 22 / 42 | 102 / 122 | 30 / 30 | - |
| dense | floor_shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 82 / 110 | 82 / 102 | 82 / 110 | 82 / 102 | - |
| dense | shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 82 / 110 | 82 / 102 | 90 / 110 | 82 / 102 | - |
| dense | shared | 8 | 122 / 270 | 122 / 270 | 102 / 170 | 1102 / 10562 | 1250 / 10050 | 1290 / 10050 | 842 / 3690 | - |
| dense | shared | 32 | 42 / 490 | 42 / 482 | 30 / 330 | 6742 / 106496 | 4682 / 106496 | 6122 / 106496 | 2850 / 90112 | - |
| dense | owner | 1 | 342 / 382 | 350 / 390 | 350 / 370 | 350 / 390 | 350 / 382 | 422 / 462 | 362 / 382 | - |
| dense | owner | 8 | 3870 / 8650 | 3862 / 8590 | 3882 / 8662 | 3902 / 8462 | 3890 / 8702 | 4950 / 9950 | 3730 / 7990 | - |
| dense | owner | 32 | 24576 / 57344 | 24576 / 57344 | 24576 / 57344 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 1670 / 2382 |
| dense | batch | 8 | - | - | - | - | - | - | - | 57344 / 90112 |
| dense | batch | 32 | - | - | - | - | - | - | - | 450560 / 696320 |
| enum | floor | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 22 / 30 | 22 / 30 | - | - | - |
| enum | floor_shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 62 / 82 | 62 / 82 | - | - | - |
| enum | shared | 1 | 22 / 30 | 22 / 30 | 22 / 30 | 62 / 82 | 62 / 82 | - | - | - |
| enum | shared | 8 | 110 / 530 | 110 / 530 | 102 / 350 | 1310 / 12222 | 1382 / 12450 | - | - | - |
| enum | shared | 32 | 62 / 530 | 62 / 530 | 42 / 362 | 4782 / 24576 | 5062 / 24576 | - | - | - |
| enum | owner | 1 | 342 / 362 | 342 / 362 | 350 / 362 | 342 / 362 | 342 / 362 | - | - | - |
| enum | owner | 8 | 3242 / 14662 | 3230 / 15390 | 3250 / 15222 | 3250 / 14750 | 3242 / 14770 | - | - | - |
| enum | owner | 32 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 1062 / 1490 |
| enum | batch | 8 | - | - | - | - | - | - | - | 7590 / 9942 |
| enum | batch | 32 | - | - | - | - | - | - | - | 57344 / 73728 |
| str | floor | 1 | 42 / 70 | 42 / 70 | 42 / 70 | 42 / 70 | 42 / 70 | 122 / 150 | 42 / 50 | - |
| str | floor_shared | 1 | 62 / 82 | 62 / 70 | 62 / 82 | 142 / 222 | 130 / 190 | 150 / 202 | 142 / 202 | - |
| str | shared | 1 | 62 / 70 | 62 / 70 | 62 / 82 | 142 / 210 | 130 / 182 | 150 / 202 | 142 / 202 | - |
| str | shared | 8 | 190 / 602 | 190 / 602 | 202 / 650 | 1130 / 11882 | 1110 / 11362 | 1242 / 12242 | 970 / 8242 | - |
| str | shared | 32 | 282 / 750 | 282 / 750 | 302 / 790 | 6030 / 57344 | 6030 / 57344 | 6062 / 57344 | 6310 / 57344 | - |
| str | owner | 1 | 362 / 390 | 362 / 390 | 362 / 382 | 362 / 390 | 362 / 390 | 442 / 470 | 362 / 382 | - |
| str | owner | 8 | 3642 / 8690 | 3630 / 8682 | 3650 / 8842 | 3702 / 8462 | 3682 / 8690 | 4350 / 9490 | 3650 / 7302 | - |
| str | owner | 32 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | 40960 / 57344 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 2890 / 3562 |
| str | batch | 8 | - | - | - | - | - | - | - | 73728 / 90112 |
| str | batch | 32 | - | - | - | - | - | - | - | 565248 / 745472 |

### vm, mix 99

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 110 / 142 | 110 / 142 | 110 / 130 | 150 / 182 | 162 / 210 | 222 / 250 | 162 / 182 | - |
| rand | floor_shared | 1 | 122 / 142 | 110 / 130 | 130 / 150 | 242 / 322 | 262 / 322 | 250 / 310 | 250 / 310 | - |
| rand | shared | 1 | 122 / 142 | 122 / 130 | 130 / 142 | 242 / 302 | 250 / 302 | 250 / 302 | 250 / 302 | - |
| rand | shared | 8 | 130 / 190 | 122 / 182 | 130 / 190 | 362 / 1122 | 370 / 750 | 362 / 1090 | 390 / 790 | - |
| rand | shared | 32 | 282 / 542 | 290 / 562 | 290 / 530 | 902 / 2522 | 882 / 1650 | 910 / 1442 | 922 / 1670 | - |
| rand | owner | 1 | 510 / 550 | 510 / 562 | 510 / 562 | 570 / 622 | 582 / 650 | 682 / 742 | 570 / 630 | - |
| rand | owner | 8 | 2482 / 14830 | 2522 / 14882 | 2510 / 14890 | 2610 / 11142 | 2550 / 24576 | 3862 / 24576 | 2522 / 9970 | - |
| rand | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 24576 | 24576 / 40960 | 24576 / 57344 | 24576 / 40960 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 10170 / 11122 |
| rand | batch | 8 | - | - | - | - | - | - | - | 57344 / 73728 |
| rand | batch | 32 | - | - | - | - | - | - | - | 319488 / 352256 |
| dense | floor | 1 | 110 / 142 | 110 / 130 | 110 / 130 | 150 / 162 | 162 / 210 | 230 / 262 | 150 / 170 | - |
| dense | floor_shared | 1 | 122 / 130 | 110 / 122 | 122 / 130 | 222 / 302 | 222 / 282 | 222 / 282 | 222 / 270 | - |
| dense | shared | 1 | 122 / 142 | 110 / 122 | 122 / 130 | 210 / 282 | 230 / 290 | 222 / 282 | 222 / 270 | - |
| dense | shared | 8 | 122 / 302 | 122 / 290 | 122 / 290 | 430 / 1102 | 442 / 830 | 482 / 1050 | 510 / 1002 | - |
| dense | shared | 32 | 250 / 502 | 262 / 490 | 262 / 462 | 782 / 1790 | 742 / 1370 | 810 / 1710 | 822 / 1830 | - |
| dense | owner | 1 | 510 / 570 | 522 / 582 | 522 / 582 | 582 / 770 | 602 / 1390 | 682 / 1182 | 582 / 710 | - |
| dense | owner | 8 | 3610 / 24576 | 3642 / 24576 | 3590 / 24576 | 3682 / 24576 | 4070 / 10922 | 5002 / 24576 | 3322 / 40960 | - |
| dense | owner | 32 | 24576 / 57344 | 24576 / 57344 | 24576 / 57344 | 24576 / 40960 | 24576 / 57344 | 40960 / 90112 | 24576 / 57344 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 10190 / 11110 |
| dense | batch | 8 | - | - | - | - | - | - | - | 40960 / 57344 |
| dense | batch | 32 | - | - | - | - | - | - | - | 319488 / 450560 |
| enum | floor | 1 | 110 / 130 | 110 / 142 | 122 / 142 | 142 / 182 | 162 / 222 | - | - | - |
| enum | floor_shared | 1 | 122 / 130 | 122 / 130 | 130 / 130 | 190 / 250 | 190 / 250 | - | - | - |
| enum | shared | 1 | 130 / 142 | 122 / 142 | 130 / 142 | 202 / 270 | 202 / 250 | - | - | - |
| enum | shared | 8 | 130 / 250 | 122 / 262 | 130 / 262 | 330 / 662 | 330 / 650 | - | - | - |
| enum | shared | 32 | 242 / 450 | 250 / 450 | 250 / 442 | 530 / 1502 | 550 / 1062 | - | - | - |
| enum | owner | 1 | 510 / 550 | 510 / 550 | 522 / 562 | 570 / 622 | 582 / 650 | - | - | - |
| enum | owner | 8 | 8002 / 10042 | 7990 / 10010 | 7990 / 10102 | 8002 / 9782 | 8050 / 10110 | - | - | - |
| enum | owner | 32 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | 24576 / 24576 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 10390 / 10970 |
| enum | batch | 8 | - | - | - | - | - | - | - | 40960 / 57344 |
| enum | batch | 32 | - | - | - | - | - | - | - | 335872 / 401408 |
| str | floor | 1 | 150 / 190 | 150 / 182 | 150 / 182 | 170 / 222 | 202 / 250 | 270 / 322 | 182 / 210 | - |
| str | floor_shared | 1 | 162 / 182 | 150 / 170 | 150 / 182 | 270 / 330 | 282 / 342 | 302 / 370 | 282 / 350 | - |
| str | shared | 1 | 162 / 182 | 150 / 170 | 150 / 182 | 282 / 342 | 282 / 330 | 302 / 370 | 282 / 330 | - |
| str | shared | 8 | 162 / 222 | 170 / 222 | 170 / 230 | 450 / 1270 | 430 / 1142 | 470 / 990 | 462 / 902 | - |
| str | shared | 32 | 350 / 662 | 362 / 662 | 370 / 682 | 1070 / 3330 | 1010 / 2190 | 1162 / 2202 | 1142 / 2062 | - |
| str | owner | 1 | 542 / 630 | 542 / 630 | 542 / 650 | 602 / 762 | 622 / 810 | 710 / 1130 | 602 / 670 | - |
| str | owner | 8 | 3530 / 15602 | 3530 / 15170 | 3522 / 15102 | 3602 / 24576 | 3630 / 24576 | 4770 / 13850 | 3610 / 11482 | - |
| str | owner | 32 | 24576 / 57344 | 24576 / 57344 | 24576 / 57344 | 24576 / 40960 | 24576 / 40960 | 40960 / 90112 | 24576 / 40960 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 11622 / 12930 |
| str | batch | 8 | - | - | - | - | - | - | - | 57344 / 73728 |
| str | batch | 32 | - | - | - | - | - | - | - | 368640 / 401408 |

### vm, mix 90

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 110 / 150 | 122 / 142 | 122 / 142 | 150 / 170 | 162 / 202 | 210 / 242 | 150 / 170 | - |
| rand | floor_shared | 1 | 122 / 142 | 122 / 142 | 130 / 142 | 222 / 290 | 230 / 262 | 230 / 290 | 230 / 262 | - |
| rand | shared | 1 | 122 / 142 | 122 / 130 | 130 / 142 | 222 / 290 | 230 / 262 | 230 / 290 | 230 / 262 | - |
| rand | shared | 8 | 170 / 230 | 162 / 222 | 162 / 230 | 330 / 742 | 322 / 662 | 330 / 730 | 310 / 702 | - |
| rand | shared | 32 | 290 / 662 | 290 / 670 | 302 / 642 | 890 / 2590 | 890 / 2702 | 902 / 2430 | 850 / 2430 | - |
| rand | owner | 1 | 510 / 562 | 510 / 562 | 510 / 562 | 542 / 602 | 562 / 630 | 650 / 710 | 550 / 630 | - |
| rand | owner | 8 | 2682 / 15122 | 2770 / 14690 | 2782 / 15122 | 2982 / 15642 | 2862 / 24576 | 4402 / 16290 | 3322 / 13910 | - |
| rand | owner | 32 | 24576 / 57344 | 24576 / 57344 | 24576 / 57344 | 24576 / 57344 | 24576 / 57344 | 24576 / 73728 | 24576 / 57344 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 10670 / 11710 |
| rand | batch | 8 | - | - | - | - | - | - | - | 57344 / 57344 |
| rand | batch | 32 | - | - | - | - | - | - | - | 434176 / 548864 |
| dense | floor | 1 | 110 / 142 | 110 / 130 | 110 / 130 | 150 / 170 | 162 / 202 | 222 / 250 | 150 / 170 | - |
| dense | floor_shared | 1 | 122 / 130 | 110 / 130 | 122 / 130 | 190 / 262 | 202 / 230 | 210 / 270 | 202 / 230 | - |
| dense | shared | 1 | 122 / 130 | 110 / 130 | 122 / 130 | 202 / 262 | 202 / 230 | 210 / 270 | 190 / 222 | - |
| dense | shared | 8 | 142 / 442 | 130 / 430 | 130 / 390 | 510 / 1370 | 530 / 1342 | 570 / 1502 | 582 / 1750 | - |
| dense | shared | 32 | 350 / 702 | 350 / 710 | 322 / 630 | 1342 / 6170 | 1342 / 6642 | 1442 / 6810 | 1350 / 4742 | - |
| dense | owner | 1 | 510 / 562 | 510 / 562 | 510 / 562 | 550 / 610 | 570 / 642 | 650 / 710 | 562 / 630 | - |
| dense | owner | 8 | 3802 / 24576 | 3830 / 24576 | 3842 / 24576 | 3802 / 24576 | 3910 / 24576 | 5022 / 24576 | 3490 / 24576 | - |
| dense | owner | 32 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 40960 | 24576 / 57344 | 24576 / 40960 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 10682 / 11882 |
| dense | batch | 8 | - | - | - | - | - | - | - | 57344 / 57344 |
| dense | batch | 32 | - | - | - | - | - | - | - | 434176 / 516096 |
| enum | floor | 1 | 110 / 130 | 110 / 130 | 122 / 130 | 130 / 150 | 150 / 182 | - | - | - |
| enum | floor_shared | 1 | 130 / 142 | 130 / 142 | 130 / 150 | 182 / 242 | 190 / 210 | - | - | - |
| enum | shared | 1 | 122 / 130 | 122 / 130 | 130 / 142 | 182 / 230 | 170 / 202 | - | - | - |
| enum | shared | 8 | 150 / 210 | 142 / 190 | 150 / 190 | 282 / 610 | 282 / 602 | - | - | - |
| enum | shared | 32 | 262 / 562 | 270 / 562 | 262 / 482 | 562 / 2830 | 570 / 2630 | - | - | - |
| enum | owner | 1 | 522 / 562 | 522 / 570 | 522 / 570 | 550 / 610 | 570 / 630 | - | - | - |
| enum | owner | 8 | 3690 / 5862 | 3682 / 5830 | 3690 / 5910 | 3770 / 5950 | 3762 / 5850 | - | - | - |
| enum | owner | 32 | 40960 / 40960 | 40960 / 40960 | 40960 / 40960 | 40960 / 40960 | 40960 / 40960 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 10662 / 11922 |
| enum | batch | 8 | - | - | - | - | - | - | - | 40960 / 57344 |
| enum | batch | 32 | - | - | - | - | - | - | - | 352256 / 761856 |
| str | floor | 1 | 142 / 170 | 130 / 162 | 130 / 162 | 162 / 202 | 190 / 230 | 250 / 282 | 162 / 190 | - |
| str | floor_shared | 1 | 162 / 290 | 150 / 250 | 150 / 262 | 262 / 522 | 262 / 502 | 282 / 582 | 262 / 502 | - |
| str | shared | 1 | 162 / 182 | 150 / 170 | 150 / 182 | 262 / 342 | 262 / 302 | 282 / 362 | 262 / 302 | - |
| str | shared | 8 | 202 / 270 | 190 / 270 | 202 / 282 | 390 / 822 | 382 / 702 | 410 / 790 | 382 / 742 | - |
| str | shared | 32 | 410 / 850 | 410 / 842 | 430 / 850 | 1170 / 3770 | 1142 / 3510 | 1282 / 3642 | 1170 / 3282 | - |
| str | owner | 1 | 542 / 590 | 542 / 602 | 542 / 590 | 582 / 642 | 602 / 670 | 662 / 730 | 570 / 642 | - |
| str | owner | 8 | 3782 / 13730 | 3762 / 13662 | 3782 / 13530 | 3710 / 13550 | 3730 / 12682 | 4482 / 14950 | 3650 / 13082 | - |
| str | owner | 32 | 24576 / 57344 | 24576 / 40960 | 24576 / 40960 | 24576 / 57344 | 24576 / 57344 | 24576 / 57344 | 24576 / 57344 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 12170 / 13382 |
| str | batch | 8 | - | - | - | - | - | - | - | 73728 / 139264 |
| str | batch | 32 | - | - | - | - | - | - | - | 483328 / 1236992 |

### vm, mix 50

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 110 / 142 | 110 / 130 | 110 / 130 | 142 / 170 | 150 / 190 | 202 / 222 | 150 / 162 | - |
| rand | floor_shared | 1 | 122 / 150 | 122 / 142 | 130 / 150 | 222 / 270 | 230 / 262 | 230 / 270 | 230 / 262 | - |
| rand | shared | 1 | 122 / 150 | 122 / 142 | 130 / 150 | 222 / 270 | 230 / 262 | 222 / 270 | 230 / 262 | - |
| rand | shared | 8 | 210 / 262 | 202 / 262 | 202 / 262 | 462 / 942 | 450 / 910 | 470 / 970 | 442 / 890 | - |
| rand | shared | 32 | 402 / 822 | 402 / 822 | 390 / 790 | 2390 / 24576 | 2462 / 24576 | 2122 / 24576 | 2022 / 24576 | - |
| rand | owner | 1 | 522 / 1050 | 510 / 1042 | 510 / 1030 | 542 / 1110 | 562 / 1142 | 610 / 1290 | 550 / 1110 | - |
| rand | owner | 8 | 4890 / 8882 | 4882 / 8750 | 4862 / 8442 | 4970 / 8722 | 4990 / 9030 | 6302 / 11050 | 4882 / 8970 | - |
| rand | owner | 32 | 24576 / 57344 | 24576 / 57344 | 24576 / 57344 | 40960 / 57344 | 40960 / 57344 | 40960 / 73728 | 40960 / 73728 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 11842 / 13362 |
| rand | batch | 8 | - | - | - | - | - | - | - | 106496 / 122880 |
| rand | batch | 32 | - | - | - | - | - | - | - | 794624 / 958464 |
| dense | floor | 1 | 110 / 150 | 122 / 142 | 122 / 142 | 150 / 170 | 150 / 190 | 210 / 242 | 150 / 170 | - |
| dense | floor_shared | 1 | 122 / 130 | 110 / 130 | 122 / 130 | 182 / 222 | 190 / 222 | 202 / 230 | 202 / 222 | - |
| dense | shared | 1 | 122 / 130 | 110 / 130 | 122 / 130 | 202 / 230 | 202 / 230 | 202 / 230 | 202 / 222 | - |
| dense | shared | 8 | 242 / 322 | 250 / 330 | 242 / 310 | 442 / 962 | 442 / 942 | 462 / 942 | 442 / 922 | - |
| dense | shared | 32 | 190 / 330 | 190 / 342 | 182 / 322 | 482 / 1930 | 470 / 1802 | 490 / 1810 | 470 / 1762 | - |
| dense | owner | 1 | 510 / 562 | 502 / 550 | 502 / 550 | 542 / 590 | 550 / 622 | 622 / 670 | 550 / 602 | - |
| dense | owner | 8 | 3530 / 7270 | 3570 / 7262 | 3542 / 7230 | 3730 / 7010 | 3722 / 7150 | 4570 / 7990 | 3922 / 6642 | - |
| dense | owner | 32 | 24576 / 57344 | 24576 / 40960 | 24576 / 57344 | 24576 / 57344 | 24576 / 57344 | 40960 / 57344 | 24576 / 57344 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 12042 / 13590 |
| dense | batch | 8 | - | - | - | - | - | - | - | 90112 / 122880 |
| dense | batch | 32 | - | - | - | - | - | - | - | 761856 / 1138688 |
| enum | floor | 1 | 110 / 130 | 110 / 142 | 122 / 142 | 142 / 162 | 142 / 170 | - | - | - |
| enum | floor_shared | 1 | 122 / 130 | 122 / 130 | 122 / 142 | 182 / 202 | 170 / 190 | - | - | - |
| enum | shared | 1 | 122 / 130 | 122 / 130 | 130 / 142 | 170 / 190 | 182 / 202 | - | - | - |
| enum | shared | 8 | 170 / 242 | 170 / 242 | 170 / 210 | 242 / 970 | 242 / 1050 | - | - | - |
| enum | shared | 32 | 342 / 802 | 342 / 790 | 310 / 590 | 2030 / 24576 | 2110 / 24576 | - | - | - |
| enum | owner | 1 | 522 / 582 | 510 / 570 | 522 / 582 | 542 / 630 | 562 / 630 | - | - | - |
| enum | owner | 8 | 3562 / 11462 | 3562 / 11370 | 3542 / 11390 | 3590 / 11590 | 3642 / 11562 | - | - | - |
| enum | owner | 32 | 40960 / 40960 | 40960 / 40960 | 40960 / 40960 | 40960 / 40960 | 40960 / 40960 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 11222 / 12210 |
| enum | batch | 8 | - | - | - | - | - | - | - | 57344 / 57344 |
| enum | batch | 32 | - | - | - | - | - | - | - | 352256 / 729088 |
| str | floor | 1 | 142 / 170 | 130 / 162 | 130 / 162 | 162 / 190 | 202 / 230 | 242 / 270 | 162 / 182 | - |
| str | floor_shared | 1 | 162 / 190 | 162 / 190 | 162 / 190 | 270 / 342 | 262 / 302 | 270 / 330 | 250 / 310 | - |
| str | shared | 1 | 162 / 190 | 162 / 182 | 162 / 190 | 270 / 342 | 262 / 302 | 270 / 322 | 262 / 302 | - |
| str | shared | 8 | 242 / 410 | 242 / 410 | 242 / 430 | 510 / 1422 | 482 / 1450 | 522 / 1462 | 470 / 1330 | - |
| str | shared | 32 | 570 / 1030 | 570 / 1010 | 602 / 1062 | 6282 / 57344 | 6130 / 57344 | 6222 / 57344 | 5910 / 40960 | - |
| str | owner | 1 | 542 / 602 | 530 / 590 | 530 / 582 | 570 / 622 | 590 / 650 | 650 / 710 | 562 / 622 | - |
| str | owner | 8 | 8690 / 11190 | 8682 / 11250 | 8662 / 11290 | 9130 / 12082 | 9190 / 11542 | 9850 / 12662 | 9262 / 11710 | - |
| str | owner | 32 | 24576 / 57344 | 24576 / 57344 | 24576 / 57344 | 40960 / 73728 | 40960 / 73728 | 40960 / 73728 | 40960 / 73728 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 13590 / 15102 |
| str | batch | 8 | - | - | - | - | - | - | - | 90112 / 122880 |
| str | batch | 32 | - | - | - | - | - | - | - | 843776 / 1073152 |

## Memory (one task builds n keys, then deletes them; RSS)

RSS in MiB from /proc/self/statm: `built` after the build, `drained` right after deleting every key, `settled` after a further 50 ms park; `peak` is VmHWM. bytes/key is (built - base) / n. The lowest over the trials.

| backend | keys | n | collection | bytes/key | vs control | base | built | drained | settled | peak |
|---|---|---|---|---|---|---|---|---|---|---|
| native | seq | 1000000 | Dict | 82 |  | 2.8 | 81.8 | 81.8 | 81.9 | 81.9 |
| native | seq | 1000000 | shared Dict | 11 | 0.13x | 2.8 | 13.9 | 14.2 | 14.2 | 14.2 |
| native | seq | 1000000 | Set | 66 |  | 2.9 | 66.3 | 66.3 | 66.4 | 66.4 |
| native | seq | 1000000 | shared Set | 3 | 0.05x | 2.9 | 6.4 | 6.5 | 6.6 | 6.6 |
| native | seq | 20000 | Dict | 91 |  | 2.8 | 4.6 | 4.6 | 4.6 | 4.6 |
| native | seq | 20000 | shared Dict | 89 | 0.98x | 3.0 | 4.7 | 4.8 | 4.8 | 4.8 |
| native | seq | 20000 | Set | 70 |  | 2.9 | 4.2 | 4.2 | 4.3 | 4.3 |
| native | seq | 20000 | shared Set | 70 | 1.00x | 2.9 | 4.3 | 4.3 | 4.4 | 4.4 |
| native | rand | 1000000 | Dict | 82 |  | 2.9 | 81.9 | 81.9 | 82.0 | 82.0 |
| native | rand | 1000000 | shared Dict | 30 | 0.37x | 2.9 | 32.0 | 32.3 | 32.4 | 32.4 |
| native | rand | 1000000 | Set | 66 |  | 2.8 | 66.2 | 66.2 | 66.3 | 66.3 |
| native | rand | 1000000 | shared Set | 20 | 0.30x | 2.9 | 22.2 | 22.3 | 22.3 | 22.3 |
| native | rand | 20000 | Dict | 91 |  | 2.9 | 4.6 | 4.6 | 4.7 | 4.7 |
| native | rand | 20000 | shared Dict | 124 | 1.36x | 2.9 | 5.2 | 5.3 | 5.4 | 5.4 |
| native | rand | 20000 | Set | 70 |  | 2.9 | 4.2 | 4.2 | 4.3 | 4.3 |
| native | rand | 20000 | shared Set | 100 | 1.43x | 2.8 | 4.7 | 4.8 | 4.8 | 4.8 |
| vm | seq | 1000000 | Dict | 82 |  | 14.6 | 93.5 | 93.5 | 93.6 | 93.6 |
| vm | seq | 1000000 | shared Dict | 11 | 0.13x | 14.7 | 25.7 | 26.0 | 26.0 | 26.0 |
| vm | seq | 1000000 | Set | 66 |  | 15.5 | 78.8 | 78.8 | 78.9 | 78.9 |
| vm | seq | 1000000 | shared Set | 3 | 0.05x | 15.4 | 18.9 | 19.0 | 19.1 | 19.1 |
| vm | seq | 20000 | Dict | 88 |  | 15.5 | 17.2 | 17.2 | 17.3 | 17.3 |
| vm | seq | 20000 | shared Dict | 89 | 1.01x | 15.5 | 17.2 | 17.3 | 17.3 | 17.3 |
| vm | seq | 20000 | Set | 66 |  | 15.5 | 16.8 | 16.8 | 16.9 | 16.9 |
| vm | seq | 20000 | shared Set | 71 | 1.08x | 15.6 | 16.9 | 17.0 | 17.0 | 17.0 |
| vm | rand | 1000000 | Dict | 82 |  | 14.6 | 93.5 | 93.5 | 93.6 | 93.6 |
| vm | rand | 1000000 | shared Dict | 30 | 0.37x | 14.6 | 43.6 | 44.0 | 44.0 | 44.0 |
| vm | rand | 1000000 | Set | 66 |  | 15.5 | 78.8 | 78.8 | 78.9 | 78.9 |
| vm | rand | 1000000 | shared Set | 20 | 0.30x | 14.7 | 34.0 | 34.1 | 34.2 | 34.2 |
| vm | rand | 20000 | Dict | 88 |  | 14.7 | 16.4 | 16.4 | 16.5 | 16.5 |
| vm | rand | 20000 | shared Dict | 122 | 1.39x | 14.7 | 17.0 | 17.1 | 17.2 | 17.2 |
| vm | rand | 20000 | Set | 66 |  | 14.7 | 16.0 | 16.0 | 16.1 | 16.1 |
| vm | rand | 20000 | shared Set | 100 | 1.52x | 14.7 | 16.6 | 16.7 | 16.7 | 16.7 |

## GC effect (shared Dict readers while churn tasks rewrite it)

Phases: 0 readers alone, 1 readers + churn, 2 readers alone, 3 churn again, 4 readers alone. Read latency is one `d[k]` (ns); `block p99` is the slowest 1% of 1024-read blocks (us), which holds the reader's yields and any reclaim its scheduler runs there. RSS (MiB) is the sampler's last reading in each phase: a limbo that is reclaimed and reused stays flat in phase 3; one that is not climbs again; `-` is a phase the sampler took no sample in (it was stranded behind a task that never yields). yield 0 runs the readers' and churners' loops without a `coop` yield, so their schedulers report no quiescent state while they run. The best trial (lowest RSS at the end).

| backend | churn | yield | churn Mops/s | phase | read Mops/s | p50 | p99 | block p99 (us) | RSS end (MiB) |
|---|---|---|---|---|---|---|---|---|---|
| native | delins | 0 | 4.51 | 0 | 60.79 | 50 | 70 | 90 | 14.6 |
| native | delins | 0 | 4.51 | 1 | 30.08 | 110 | 250 | 204 | 18.1 |
| native | delins | 0 | 4.51 | 2 | 61.89 | 50 | 62 | 73 | 18.1 |
| native | delins | 0 | 4.51 | 3 | 30.77 | 110 | 202 | 139 | 18.3 |
| native | delins | 0 | 4.51 | 4 | 61.89 | 50 | 62 | 73 | 18.3 |
| native | delins | 1 | 4.58 | 0 | 59.05 | 50 | 82 | 106 | 14.6 |
| native | delins | 1 | 4.58 | 1 | 30.35 | 110 | 202 | 155 | 18.1 |
| native | delins | 1 | 4.58 | 2 | 60.80 | 50 | 62 | 73 | 18.1 |
| native | delins | 1 | 4.58 | 3 | 30.27 | 110 | 202 | 155 | 18.2 |
| native | delins | 1 | 4.58 | 4 | 60.91 | 50 | 62 | 73 | 18.2 |
| native | replace | 0 | 4.42 | 0 | 60.34 | 50 | 82 | 90 | 14.6 |
| native | replace | 0 | 4.42 | 1 | 28.39 | 122 | 202 | 155 | 17.8 |
| native | replace | 0 | 4.42 | 2 | 61.59 | 50 | 62 | 73 | 17.8 |
| native | replace | 0 | 4.42 | 3 | 28.91 | 110 | 202 | 155 | 17.9 |
| native | replace | 0 | 4.42 | 4 | 61.52 | 50 | 62 | 73 | 17.9 |
| native | replace | 1 | 4.19 | 0 | 58.55 | 50 | 102 | 122 | 14.7 |
| native | replace | 1 | 4.19 | 1 | 24.23 | 130 | 510 | 483 | 17.9 |
| native | replace | 1 | 4.19 | 2 | 60.76 | 50 | 62 | 73 | 17.9 |
| native | replace | 1 | 4.19 | 3 | 27.99 | 122 | 202 | 155 | 17.9 |
| native | replace | 1 | 4.19 | 4 | 60.72 | 50 | 62 | 73 | 17.9 |
| vm | delins | 0 | 4.87 | 0 | 13.59 | 102 | 190 | 434 | 26.9 |
| vm | delins | 0 | 4.87 | 1 | 11.35 | 170 | 242 | 368 | 30.5 |
| vm | delins | 0 | 4.87 | 2 | 14.28 | 102 | 122 | 286 | 30.5 |
| vm | delins | 0 | 4.87 | 3 | 11.35 | 170 | 242 | 368 | 30.9 |
| vm | delins | 0 | 4.87 | 4 | 14.23 | 102 | 122 | 286 | 30.9 |
| vm | delins | 1 | 4.51 | 0 | 13.34 | 102 | 190 | 385 | 26.0 |
| vm | delins | 1 | 4.51 | 1 | 10.28 | 182 | 542 | 614 | 29.6 |
| vm | delins | 1 | 4.51 | 2 | 14.03 | 102 | 122 | 303 | 29.6 |
| vm | delins | 1 | 4.51 | 3 | 11.07 | 170 | 250 | 385 | 29.7 |
| vm | delins | 1 | 4.51 | 4 | 13.88 | 102 | 122 | 303 | 29.7 |
| vm | replace | 0 | 3.68 | 0 | 13.43 | 102 | 190 | 385 | 26.2 |
| vm | replace | 0 | 3.68 | 1 | 9.91 | 190 | 622 | 679 | 30.0 |
| vm | replace | 0 | 3.68 | 2 | 14.20 | 102 | 122 | 286 | 30.0 |
| vm | replace | 0 | 3.68 | 3 | 10.79 | 190 | 250 | 385 | 30.0 |
| vm | replace | 0 | 3.68 | 4 | 14.21 | 102 | 122 | 286 | 30.0 |
| vm | replace | 1 | 3.31 | 0 | 13.33 | 102 | 190 | 385 | 26.2 |
| vm | replace | 1 | 3.31 | 1 | 8.58 | 230 | 682 | 761 | 29.4 |
| vm | replace | 1 | 3.31 | 2 | 14.16 | 102 | 122 | 303 | 29.4 |
| vm | replace | 1 | 3.31 | 3 | 10.78 | 190 | 250 | 385 | 29.5 |
| vm | replace | 1 | 3.31 | 4 | 14.14 | 102 | 122 | 303 | 29.5 |

## Transaction blocks (bench_txn.velo)

W = S tasks. `hot`: every block reads 8 of 16 hot keys and increments the other 8; Mblocks/s for the blocks, the owner task running each block on its Dict (one round trip per block) and the batching owner (B=64 blocks per request). `fair` / `long`: one task runs 64-read or 10^4-read blocks among W-1 one-read-one-write ones; Mblocks/s for all of them and the wide task's own µs per block.

| backend | S | blocks | owner | batch (B=64) |
|---|---|---|---|---|
| native | 2 | 1.26 | 2.47 | 15.24 |
| native | 8 | 1.10 | 1.53 | 12.00 |
| native | 32 | 0.54 | 1.27 | 10.22 |
| vm | 2 | 0.72 | 0.32 | 0.87 |
| vm | 8 | 0.59 | 0.65 | 0.91 |
| vm | 32 | 0.34 | 0.45 | 0.91 |

| backend | shape | S | all blocks | wide µs/block |
|---|---|---|---|---|
| native | fair | 2 | 3.40 | 3.4 |
| native | fair | 8 | 1.99 | 7.1 |
| native | fair | 32 | 1.16 | 37.9 |
| native | long | 2 | 0.23 | 74.4 |
| native | long | 8 | 0.91 | 124.6 |
| native | long | 32 | 0.84 | 359.4 |
| vm | fair | 2 | 2.10 | 6.8 |
| vm | fair | 8 | 1.24 | 20.8 |
| vm | fair | 32 | 0.91 | 62.6 |
| vm | long | 2 | 0.05 | 316.8 |
| vm | long | 8 | 0.28 | 406.6 |
| vm | long | 32 | 0.47 | 1053.1 |

## SmallBank (bench_smallbank.velo)

T = S terminals running the OLTP-Bench mix (15% each, SendPayment 25%) on one `shared Dict[int, int]`, 1000 customers, 90% of the picks on the first 10. Committed transactions per second for each type (k/s, best of the trials) over the phase's wall time, so the columns follow the mix; `rolled back` (first trial) is the share of the issued transactions that rolled back (TransactSavings below zero, SendPayment short of funds). The program checks money conservation, the write-check rule and the balance snapshot exactly and exits 1 on a violation; how often a body re-ran is not visible to a velo program.

| backend | T | balance | deposit checking | transact savings | amalgamate | write check | send payment | total | rolled back |
|---|---|---|---|---|---|---|---|---|---|
| native | 1 | 516 | 516 | 311 | 517 | 518 | 355 | 2734 | 21% |
| native | 8 | 366 | 366 | 216 | 364 | 366 | 212 | 1893 | 22% |
| native | 16 | 264 | 263 | 152 | 262 | 263 | 131 | 1338 | 24% |
| vm | 1 | 73 | 73 | 46 | 74 | 75 | 59 | 402 | 19% |
| vm | 8 | 221 | 220 | 134 | 222 | 221 | 158 | 1178 | 20% |
| vm | 16 | 175 | 178 | 105 | 176 | 178 | 110 | 924 | 22% |
```

## bench_task_park

```
park/wake cycles : 200000
total            : 0.0177 s
per cycle        : 88.3 ns
```

## Delta vs 0.1.2

UNLIKE RUNS: this report's bench CPUs are `taskset -c 2,4`, the baseline's are
unpinned. Unpinned rows spread up to about 10% run to run; read a small
delta as noise.

### bench_bulk

(no baseline raw output in 0.1.2)

### bench_collections

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 2 | 22.7 | 17.3 | -23.8% |
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 2 | 21.5 | 19.7 | -8.4% |
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 2 | 37.1 | 34.3 | -7.5% |
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 2 | 75.4 | 75.3 | -0.1% |
| spsc single-thread push+pop # ns/pair | spsc single-thread push+pop # ns/pair | 1 | 1.0 | 0.9 | -10.0% |
| spsc cross-thread (# OS) push+pop # ns/item | spsc cross-thread (# OS) push+pop # ns/item | 2 | 41.4 | 2.4 | -94.2% |

7 line(s) paired (1 unchanged and omitted; a row shows the FIRST number that differs on its line), 2 current line(s) with no baseline partner.

### bench_lang_eval

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| #. straight-line arithmetic (# statements/run, no loop/call) | bytecode VM : # us/run # runs/s # stmts/s | 1 | 14.72 | 14.69 | -0.2% |
| #. straight-line arithmetic (# statements/run, no loop/call) | native C : # us/run # runs/s # stmts/s | 1 | 2.39 | 2.13 | -10.9% |
| #. straight-line arithmetic (# statements/run, no loop/call) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 6.15 | 6.91 | +12.4% |
| #. compute (nested loop L=# => # iters/run, sq() call each)  | bytecode VM : # us/run # runs/s # iters/s | 1 | 399.51 | 419.84 | +5.1% |
| #. compute (nested loop L=# => # iters/run, sq() call each)  | native C : # us/run # runs/s # iters/s | 1 | 18.16 | 10.02 | -44.8% |
| #. compute (nested loop L=# => # iters/run, sq() call each)  | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 22.01 | 41.89 | +90.3% |
| #. run rate (trivial task: return #) -- per-run setup floor  | bytecode VM : # us/run # runs/s | 1 | 2.67 | 2.35 | -12.0% |
| #. run rate (trivial task: return #) -- per-run setup floor  | native C : # us/run # runs/s | 1 | 2.31 | 2.02 | -12.6% |
| #. run rate (trivial task: return #) -- per-run setup floor  | C speedup : #x vs VM (compile+link: # ms, -O#) | 2 | 56 | 51 | -8.9% |
| #. spawn/join (# children/run; cooperative, single core) (#  | bytecode VM : # us/run # runs/s # completions/s | 1 | 6.66 | 12.48 | +87.4% |
| #. spawn/join (# children/run; cooperative, single core) (#  | native C : # us/run # runs/s # completions/s | 1 | 5.45 | 5.14 | -5.7% |
| #. spawn/join (# children/run; cooperative, single core) (#  | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 1.22 | 2.43 | +99.2% |
| #. ackermann ack(#,#) (recursion + if) (# runs) | bytecode VM : # us/run # runs/s | 1 | 961.19 | 928.02 | -3.5% |
| #. ackermann ack(#,#) (recursion + if) (# runs) | native C : # us/run # runs/s | 1 | 23.25 | 13.32 | -42.7% |
| #. ackermann ack(#,#) (recursion + if) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 41.34 | 69.67 | +68.5% |
| #. bubblesort (mutable list, n=#) (# runs) | bytecode VM : # us/run # runs/s | 1 | 561.26 | 512.39 | -8.7% |
| #. bubblesort (mutable list, n=#) (# runs) | native C : # us/run # runs/s | 1 | 6.25 | 6.07 | -2.9% |
| #. bubblesort (mutable list, n=#) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 89.73 | 84.37 | -6.0% |
| #. mandelbrot (float kernel, #x#) (# runs) | bytecode VM : # us/run # runs/s | 1 | 1665.35 | 1477.56 | -11.3% |
| #. mandelbrot (float kernel, #x#) (# runs) | native C : # us/run # runs/s | 1 | 53.35 | 40.69 | -23.7% |
| #. mandelbrot (float kernel, #x#) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 31.22 | 36.32 | +16.3% |
| #. n-queens (recursion + list mutation, n=#) (# runs) | bytecode VM : # us/run # runs/s | 1 | 13263.12 | 12387.13 | -6.6% |
| #. n-queens (recursion + list mutation, n=#) (# runs) | native C : # us/run # runs/s | 1 | 600.50 | 578.97 | -3.6% |
| #. n-queens (recursion + list mutation, n=#) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 22.09 | 21.40 | -3.1% |
| #. binary trees (struct alloc, depth #) (# runs) | bytecode VM : # us/run # runs/s | 1 | 903.05 | 925.85 | +2.5% |
| #. binary trees (struct alloc, depth #) (# runs) | native C : # us/run # runs/s | 1 | 42.85 | 22.36 | -47.8% |
| #. binary trees (struct alloc, depth #) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 21.07 | 41.40 | +96.5% |
| #. comprehensions (list/set/dict comp over range(#)) (# runs | bytecode VM : # us/run # runs/s | 1 | 45.32 | 38.74 | -14.5% |
| #. comprehensions (list/set/dict comp over range(#)) (# runs | native C : # us/run # runs/s | 1 | 12.84 | 6.73 | -47.6% |
| #. comprehensions (list/set/dict comp over range(#)) (# runs | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 3.53 | 5.76 | +63.2% |
| #. list ops (append/index read+write/len, n=#) (# runs) | bytecode VM : # us/run # runs/s | 1 | 422.71 | 414.93 | -1.8% |
| #. list ops (append/index read+write/len, n=#) (# runs) | native C : # us/run # runs/s | 1 | 6.78 | 6.92 | +2.1% |
| #. list ops (append/index read+write/len, n=#) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 62.34 | 59.94 | -3.8% |
| #. dict ops (insert + lookup, n=#, hashed) (# runs) | bytecode VM : # us/run # runs/s | 1 | 40.63 | 46.12 | +13.5% |
| #. dict ops (insert + lookup, n=#, hashed) (# runs) | native C : # us/run # runs/s | 1 | 9.57 | 7.75 | -19.0% |
| #. dict ops (insert + lookup, n=#, hashed) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 4.25 | 5.95 | +40.0% |
| #. set ops (add + in, n=#, hashed) (# runs) | bytecode VM : # us/run # runs/s | 1 | 58.71 | 55.79 | -5.0% |
| #. set ops (add + in, n=#, hashed) (# runs) | native C : # us/run # runs/s | 1 | 11.53 | 6.27 | -45.6% |
| #. set ops (add + in, n=#, hashed) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 5.09 | 8.90 | +74.9% |
| #. pattern matching (sum dispatch + literal/or/guard, #x) (# | bytecode VM : # us/run # runs/s | 1 | 393.92 | 429.48 | +9.0% |
| #. pattern matching (sum dispatch + literal/or/guard, #x) (# | native C : # us/run # runs/s | 1 | 8.25 | 8.48 | +2.8% |
| #. pattern matching (sum dispatch + literal/or/guard, #x) (# | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 47.72 | 50.67 | +6.2% |
| #. channels (producer/consumer, # send/recv) (# runs) | bytecode VM : # us/run # runs/s # send/recv/s | 1 | 40.34 | 38.95 | -3.4% |
| #. channels (producer/consumer, # send/recv) (# runs) | native C : # us/run # runs/s # send/recv/s | 1 | 8.38 | 8.30 | -1.0% |
| #. channels (producer/consumer, # send/recv) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 4.81 | 4.69 | -2.5% |
| #. strings (concat/str/len/startswith/upper, #x) (# runs) | bytecode VM : # us/run # runs/s | 1 | 99.11 | 92.09 | -7.1% |
| #. strings (concat/str/len/startswith/upper, #x) (# runs) | native C : # us/run # runs/s | 1 | 21.04 | 16.42 | -22.0% |
| #. strings (concat/str/len/startswith/upper, #x) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 4.71 | 5.61 | +19.1% |
| #. HTTP server throughput (# sequential GET / requests) (# r | bytecode VM : # us/run # runs/s # req/s | 1 | 1295.28 | 1277.64 | -1.4% |
| #. HTTP server throughput (# sequential GET / requests) (# r | native C : # us/run # runs/s # req/s | 1 | 946.62 | 805.97 | -14.9% |
| #. HTTP server throughput (# sequential GET / requests) (# r | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 1.37 | 1.59 | +16.1% |
| #. HTTPS/TLS round trip (# fresh handshakes + echo) (# runs) | bytecode VM : # us/run # runs/s # handshake+roundtrip/s | 1 | 18570.86 | 17514.73 | -5.7% |
| #. HTTPS/TLS round trip (# fresh handshakes + echo) (# runs) | native C : # us/run # runs/s # handshake+roundtrip/s | 1 | 18538.26 | 17319.78 | -6.6% |
| #. HTTPS/TLS round trip (# fresh handshakes + echo) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 1.00 | 1.01 | +1.0% |
| #. text classifier: train (logistic regression, # epochs) (# | bytecode VM : # us/run # runs/s # epoch/s | 1 | 21232.99 | 22787.98 | +7.3% |
| #. text classifier: train (logistic regression, # epochs) (# | native C : # us/run # runs/s # epoch/s | 1 | 13409.61 | 12845.95 | -4.2% |
| #. text classifier: train (logistic regression, # epochs) (# | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 1.58 | 1.77 | +12.0% |
| #. text classifier: predict (single-message batches, #x) (#  | bytecode VM : # us/run # runs/s # prediction/s | 1 | 22894.16 | 23816.76 | +4.0% |
| #. text classifier: predict (single-message batches, #x) (#  | native C : # us/run # runs/s # prediction/s | 1 | 13651.93 | 13775.17 | +0.9% |
| #. text classifier: predict (single-message batches, #x) (#  | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 1.68 | 1.73 | +3.0% |
| #. JSON parse (fixed document, #x) (# runs) | bytecode VM : # us/run # runs/s # parse/s | 1 | 11400.97 | 13994.91 | +22.8% |
| #. JSON parse (fixed document, #x) (# runs) | native C : # us/run # runs/s # parse/s | 1 | 1309.27 | 1165.21 | -11.0% |
| #. JSON parse (fixed document, #x) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 8.71 | 12.01 | +37.9% |
| #. tensor matmul #x# F# (pure-C kernel) (# runs) | bytecode VM : # us/run # runs/s | 1 | 764.16 | 656.76 | -14.1% |
| #. tensor matmul #x# F# (pure-C kernel) (# runs) | native C : # us/run # runs/s | 1 | 443.42 | 406.70 | -8.3% |
| #. tensor matmul #x# F# (pure-C kernel) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 1.72 | 1.61 | -6.4% |
| #. tensor matmul #x# F# (CBLAS-accelerated kernel) (# runs) | bytecode VM : # us/run # runs/s | 1 | 602.09 | 508.73 | -15.5% |
| #. tensor matmul #x# F# (CBLAS-accelerated kernel) (# runs) | native C : # us/run # runs/s | 1 | 15.42 | 14.69 | -4.7% |
| #. tensor matmul #x# F# (CBLAS-accelerated kernel) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 39.05 | 34.63 | -11.3% |
| #. keyed: Set[K] hand-written __hash__/__eq__ (n=#k) (# runs | bytecode VM : # us/run # runs/s | 1 | 3570.98 | 4634.04 | +29.8% |
| #. keyed: Set[K] hand-written __hash__/__eq__ (n=#k) (# runs | native C : # us/run # runs/s | 1 | 169.24 | 137.74 | -18.6% |
| #. keyed: Set[K] hand-written __hash__/__eq__ (n=#k) (# runs | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 21.10 | 33.64 | +59.4% |
| #. keyed: Set[K] @derive[eq, hash] (n=#k) (# runs) | bytecode VM : # us/run # runs/s | 1 | 1897.65 | 1802.88 | -5.0% |
| #. keyed: Set[K] @derive[eq, hash] (n=#k) (# runs) | native C : # us/run # runs/s | 1 | 440.19 | 316.85 | -28.0% |
| #. keyed: Set[K] @derive[eq, hash] (n=#k) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 4.31 | 5.69 | +32.0% |
| #. keyed: Set[int] baseline (n=#k) (# runs) | bytecode VM : # us/run # runs/s | 1 | 1073.33 | 1130.67 | +5.3% |
| #. keyed: Set[int] baseline (n=#k) (# runs) | native C : # us/run # runs/s | 1 | 277.54 | 247.46 | -10.8% |
| #. keyed: Set[int] baseline (n=#k) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 3.87 | 4.57 | +18.1% |
| #. keyed: Dict[K, int] hand-written dunders (n=#k) (# runs) | bytecode VM : # us/run # runs/s | 1 | 3847.70 | 4545.75 | +18.1% |
| #. keyed: Dict[K, int] hand-written dunders (n=#k) (# runs) | native C : # us/run # runs/s | 1 | 257.32 | 223.65 | -13.1% |
| #. keyed: Dict[K, int] hand-written dunders (n=#k) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 14.95 | 20.33 | +36.0% |
| #. keyed: control -- K(i) built, Set[int] keyed by k.x (n=#k | bytecode VM : # us/run # runs/s | 1 | 1430.06 | 1492.33 | +4.4% |
| #. keyed: control -- K(i) built, Set[int] keyed by k.x (n=#k | native C : # us/run # runs/s | 1 | 298.38 | 276.01 | -7.5% |
| #. keyed: control -- K(i) built, Set[int] keyed by k.x (n=#k | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 4.79 | 5.41 | +12.9% |
| #. parallel for (CPU-bound, # slots x #-step LCG; single sch | bytecode VM : # us/run # runs/s # slots/s | 1 | 18789.84 | 15532.75 | -17.3% |
| #. parallel for (CPU-bound, # slots x #-step LCG; single sch | native C : # us/run # runs/s # slots/s | 1 | 1922.19 | 1848.52 | -3.8% |
| #. parallel for (CPU-bound, # slots x #-step LCG; single sch | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 9.78 | 8.40 | -14.1% |
| #. spawn fan-out/join in a Domain (# CPU-bound children; sin | bytecode VM : # us/run # runs/s # children/s | 1 | 5107.99 | 3796.47 | -25.7% |
| #. spawn fan-out/join in a Domain (# CPU-bound children; sin | native C : # us/run # runs/s # children/s | 1 | 555.51 | 472.81 | -14.9% |
| #. spawn fan-out/join in a Domain (# CPU-bound children; sin | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 9.20 | 8.03 | -12.7% |
| #. keyed: Dict[int, int] baseline (n=#k) (# runs) | bytecode VM : # us/run # runs/s | 1 | 891.99 | 1037.61 | +16.3% |
| #. keyed: Dict[int, int] baseline (n=#k) (# runs) | native C : # us/run # runs/s | 1 | 367.17 | 300.66 | -18.1% |
| #. keyed: Dict[int, int] baseline (n=#k) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 2.43 | 3.45 | +42.0% |
| #. hot int loop (#M iterations: (s + i*#) % #) (# runs) | bytecode VM : # us/run # runs/s # iters/s | 1 | 54015.75 | 41473.39 | -23.2% |
| #. hot int loop (#M iterations: (s + i*#) % #) (# runs) | native C : # us/run # runs/s # iters/s | 1 | 4608.56 | 4214.27 | -8.6% |
| #. hot int loop (#M iterations: (s + i*#) % #) (# runs) | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 11.72 | 9.84 | -16.0% |
| #. hot float loop (#M iterations: recurrence + compare + acc | bytecode VM : # us/run # runs/s # iters/s | 1 | 66591.18 | 53209.66 | -20.1% |
| #. hot float loop (#M iterations: recurrence + compare + acc | native C : # us/run # runs/s # iters/s | 1 | 2145.52 | 2114.45 | -1.4% |
| #. hot float loop (#M iterations: recurrence + compare + acc | C speedup : #x vs VM (compile+link: # ms, -O#) | 1 | 31.04 | 25.16 | -18.9% |
| S#. List[int]: append, index read, index write, iterate, sli | n=# VM # ns/op native # ns/op (#x) | 2 | 34.9 | 32.2 | -7.7% |
| S#. List[int]: append, index read, index write, iterate, sli | n=# VM # ns/op native # ns/op (#x) | 2 | 34.4 | 30.7 | -10.8% |
| S#. List[int]: append, index read, index write, iterate, sli | n=# VM # ns/op native # ns/op (#x) | 2 | 33.4 | 30.8 | -7.8% |
| S#. List[int]: append, index read, index write, iterate, sli | n=# VM # ns/op native # ns/op (#x) | 2 | 34.7 | 31.0 | -10.7% |
| S#. Set[int]: add, lookup (`in`) | n=# VM # ns/op native # ns/op (#x) | 2 | 59.3 | 59.1 | -0.3% |
| S#. Set[int]: add, lookup (`in`) | n=# VM # ns/op native # ns/op (#x) | 2 | 62.9 | 56.2 | -10.7% |
| S#. Set[int]: add, lookup (`in`) | n=# VM # ns/op native # ns/op (#x) | 2 | 66.9 | 62.5 | -6.6% |
| S#. Dict[int, int]: set, get, `in` | n=# VM # ns/op native # ns/op (#x) | 2 | 36.6 | 40.8 | +11.5% |
| S#. Dict[int, int]: set, get, `in` | n=# VM # ns/op native # ns/op (#x) | 2 | 38.2 | 38.8 | +1.6% |
| S#. Dict[int, int]: set, get, `in` | n=# VM # ns/op native # ns/op (#x) | 2 | 42.4 | 42.9 | +1.2% |
| S#. Dict[str, int]: set, get, `in` (key built by str(i)) | n=# VM # ns/op native # ns/op (#x) | 2 | 82.4 | 84.6 | +2.7% |
| S#. Dict[str, int]: set, get, `in` (key built by str(i)) | n=# VM # ns/op native # ns/op (#x) | 2 | 75.5 | 82.6 | +9.4% |
| S#. Dict[str, int]: set, get, `in` (key built by str(i)) | n=# VM # ns/op native # ns/op (#x) | 2 | 75.0 | 86.9 | +15.9% |
| S#. str: concat in a loop, split, join | n=# VM # ns/op native # ns/op (#x) | 2 | 36.5 | 31.9 | -12.6% |
| S#. str: concat in a loop, split, join | n=# VM # ns/op native # ns/op (#x) | 2 | 706.1 | 27.5 | -96.1% |
| A#. integer hash (#-step LCG x repeat) (# spins x # kernels, | bytecode VM : # us/kernel # kernels/s | 1 | 2.770 | 2.169 | -21.7% |
| A#. integer hash (#-step LCG x repeat) (# spins x # kernels, | native C : # us/kernel # kernels/s | 1 | 0.278 | 0.248 | -10.8% |
| A#. integer hash (#-step LCG x repeat) (# spins x # kernels, | C speedup : #x vs VM | 1 | 9.96 | 8.73 | -12.3% |
| A#. recursion (fibonacci x repeat) (# spins x # kernels, flo | bytecode VM : # us/kernel # kernels/s | 1 | 98.969 | 102.919 | +4.0% |
| A#. recursion (fibonacci x repeat) (# spins x # kernels, flo | native C : # us/kernel # kernels/s | 1 | 2.178 | 2.091 | -4.0% |
| A#. recursion (fibonacci x repeat) (# spins x # kernels, flo | C speedup : #x vs VM | 1 | 45.45 | 49.21 | +8.3% |
| A#. float kernel (mandelbrot escape x repeat) (# spins x # k | bytecode VM : # us/kernel # kernels/s | 1 | 4.463 | 3.789 | -15.1% |
| A#. float kernel (mandelbrot escape x repeat) (# spins x # k | native C : # us/kernel # kernels/s | 2 | 8311884 | 8299880 | -0.1% |
| A#. float kernel (mandelbrot escape x repeat) (# spins x # k | C speedup : #x vs VM | 1 | 37.10 | 31.45 | -15.2% |
| A#. list build+sum (#-element x repeat) (# spins x # kernels | bytecode VM : # us/kernel # kernels/s | 1 | 4.655 | 4.723 | +1.5% |
| A#. list build+sum (#-element x repeat) (# spins x # kernels | native C : # us/kernel # kernels/s | 1 | 0.068 | 0.081 | +19.1% |
| A#. list build+sum (#-element x repeat) (# spins x # kernels | C speedup : #x vs VM | 1 | 68.50 | 58.25 | -15.0% |

170 line(s) paired (44 unchanged and omitted; a row shows the FIRST number that differs on its line), 35 current line(s) with no baseline partner.

### bench_multicore

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| yield n=# # tasks x # # s # Mops/s speedup #x | yield n=# # tasks x # # s # Mops/s speedup #x | 4 | 0.7702 | 0.7755 | +0.7% |
| yield n=# # tasks x # # s # Mops/s speedup #x | yield n=# # tasks x # # s # Mops/s speedup #x | 4 | 0.3896 | 0.3967 | +1.8% |
| yield n=# # tasks x # # s # Mops/s speedup #x | yield n=# # tasks x # # s # Mops/s speedup #x | 4 | 0.1950 | 0.2106 | +8.0% |
| yield n=# # tasks x # # s # Mops/s speedup #x | yield n=# # tasks x # # s # Mops/s speedup #x | 4 | 0.1066 | 0.1055 | -1.0% |
| yield n=# # tasks x # # s # Mops/s speedup #x | yield n=# # tasks x # # s # Mops/s speedup #x | 4 | 0.0616 | 0.0620 | +0.6% |
| spawn n=# # nodes # s # Mops/s speedup #x | spawn n=# # nodes # s # Mops/s speedup #x | 3 | 0.4569 | 0.4588 | +0.4% |
| spawn n=# # nodes # s # Mops/s speedup #x | spawn n=# # nodes # s # Mops/s speedup #x | 3 | 0.3315 | 0.3085 | -6.9% |
| spawn n=# # nodes # s # Mops/s speedup #x | spawn n=# # nodes # s # Mops/s speedup #x | 3 | 0.1897 | 0.1642 | -13.4% |
| spawn n=# # nodes # s # Mops/s speedup #x | spawn n=# # nodes # s # Mops/s speedup #x | 3 | 0.1350 | 0.1108 | -17.9% |
| spawn n=# # nodes # s # Mops/s speedup #x | spawn n=# # nodes # s # Mops/s speedup #x | 3 | 0.1758 | 0.1619 | -7.9% |
| pingpong n=# # pair x # rt # s # Mops/s speedup #x rt latenc | pingpong n=# # pair x # rt # s # Mops/s speedup #x rt latency # ns (local mailbox, no bus) | 4 | 0.0162 | 0.0160 | -1.2% |
| pingpong n=# # pair x # rt # s # Mops/s speedup #x rt latenc | pingpong n=# # pair x # rt # s # Mops/s speedup #x rt latency # ns (via bus) | 4 | 1.4996 | 0.7060 | -52.9% |
| pingpong n=# # pairs x # rt # s # Mops/s speedup #x rt laten | pingpong n=# # pairs x # rt # s # Mops/s speedup #x rt latency # ns (via bus) | 4 | 0.3352 | 0.7480 | +123.2% |
| pingpong n=# # pairs x # rt # s # Mops/s speedup #x rt laten | pingpong n=# # pairs x # rt # s # Mops/s speedup #x rt latency # ns (via bus) | 4 | 0.8047 | 0.2798 | -65.2% |
| pingpong n=# # pairs x # rt # s # Mops/s speedup #x rt laten | pingpong n=# # pairs x # rt # s # Mops/s speedup #x rt latency # ns (via bus) | 4 | 1.3030 | 0.5712 | -56.2% |
| imbalance n=# # tasks, steal on # s # Mops/s speedup #x | imbalance n=# # tasks, steal on # s # Mops/s speedup #x | 3 | 0.5055 | 0.4216 | -16.6% |
| imbalance n=# # tasks, steal on # s # Mops/s speedup #x stea | imbalance n=# # tasks, steal on # s # Mops/s speedup #x steal off # s (on/off #x) | 3 | 0.2178 | 0.2158 | -0.9% |
| imbalance n=# # tasks, steal on # s # Mops/s speedup #x stea | imbalance n=# # tasks, steal on # s # Mops/s speedup #x steal off # s (on/off #x) | 3 | 0.1135 | 0.1165 | +2.6% |
| imbalance n=# # tasks, steal on # s # Mops/s speedup #x stea | imbalance n=# # tasks, steal on # s # Mops/s speedup #x steal off # s (on/off #x) | 3 | 0.0735 | 0.0709 | -3.5% |
| imbalance n=# # tasks, steal on # s # Mops/s speedup #x stea | imbalance n=# # tasks, steal on # s # Mops/s speedup #x steal off # s (on/off #x) | 3 | 0.1980 | 0.0714 | -63.9% |
| yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x | yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x idled-out #/# | 4 | 0.7311 | 0.7286 | -0.3% |
| yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x | yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x idled-out #/# | 4 | 0.3679 | 0.3660 | -0.5% |
| yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x | yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x idled-out #/# | 4 | 0.1937 | 0.1851 | -4.4% |
| yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x | yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x idled-out #/# | 4 | 0.0974 | 0.0956 | -1.8% |
| yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x | yield/u n=# # tasks x # # s # Mops/s speedup #x vs paired #x idled-out #/# | 4 | 0.0489 | 0.0501 | +2.5% |
| spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idl | spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idled-out #/# | 3 | 0.3867 | 0.3870 | +0.1% |
| spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idl | spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idled-out #/# | 3 | 0.2469 | 0.2629 | +6.5% |
| spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idl | spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idled-out #/# | 3 | 0.1467 | 0.1404 | -4.3% |
| spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idl | spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idled-out #/# | 3 | 0.1179 | 0.0902 | -23.5% |
| spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idl | spawn/u n=# # nodes # s # Mops/s speedup #x vs paired #x idled-out #/# | 3 | 0.0770 | 0.0736 | -4.4% |
| pingpong/u n=# # pair x # rt # s # Mops/s speedup #x vs pair | pingpong/u n=# # pair x # rt # s # Mops/s speedup #x vs paired #x rt latency # ns (local mailbox, no bus) | 4 | 0.0084 | 0.0083 | -1.2% |
| pingpong/u n=# # pair x # rt # s # Mops/s speedup #x vs pair | pingpong/u n=# # pair x # rt # s # Mops/s speedup #x vs paired #x rt latency # ns (via bus) | 4 | 0.2106 | 0.0900 | -57.3% |
| pingpong/u n=# # pairs x # rt # s # Mops/s speedup #x vs pai | pingpong/u n=# # pairs x # rt # s # Mops/s speedup #x vs paired #x rt latency # ns (via bus) | 4 | 0.3079 | 0.0810 | -73.7% |
| pingpong/u n=# # pairs x # rt # s # Mops/s speedup #x vs pai | pingpong/u n=# # pairs x # rt # s # Mops/s speedup #x vs paired #x rt latency # ns (via bus) | 4 | 0.1368 | 0.0893 | -34.7% |
| pingpong/u n=# # pairs x # rt # s # Mops/s speedup #x vs pai | pingpong/u n=# # pairs x # rt # s # Mops/s speedup #x vs paired #x rt latency # ns (via bus) | 4 | 0.4680 | 0.1878 | -59.9% |
| imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs | imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs paired #x | 3 | 0.4172 | 0.4221 | +1.2% |
| imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs | imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs paired #x steal off # s (on/off #x) idled-out #/# | 3 | 0.2150 | 0.2132 | -0.8% |
| imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs | imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs paired #x steal off # s (on/off #x) idled-out #/# | 3 | 0.1113 | 0.1088 | -2.2% |
| imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs | imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs paired #x steal off # s (on/off #x) idled-out #/# | 3 | 0.0749 | 0.0664 | -11.3% |
| imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs | imbalance/u n=# # tasks, steal on # s # Mops/s speedup #x vs paired #x steal off # s (on/off #x) idled-out #/# | 3 | 0.1983 | 0.0633 | -68.1% |

40 line(s) paired (0 unchanged and omitted; a row shows the FIRST number that differs on its line), 1 current line(s) with no baseline partner.

### bench_ptrie

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| insert : # ns/op # M/s (with GC) ~# live bytes/key | insert : # ns/op # M/s (with GC) ~# live bytes/key | 1 | 155.6 | 163.7 | +5.2% |
| find hit : # ns/find # M/s | find hit : # ns/find # M/s | 1 | 57.6 | 32.8 | -43.1% |
| find miss: # ns/find # M/s | find miss: # ns/find # M/s | 1 | 29.7 | 20.4 | -31.3% |
| replace : # ns/op # M/s (with GC; reclaim is # ns/op of that | replace : # ns/op # M/s (with GC; reclaim is # ns/op of that) | 1 | 218.1 | 174.7 | -19.9% |
| reclaim : # ns/call over # calls, steady pending ~# nodes | reclaim : # ns/call over # calls, steady pending ~# nodes | 1 | 15624.7 | 8761.2 | -43.9% |
| insert : # ns/op # M/s (compute only, no GC) | insert : # ns/op # M/s (compute only, no GC) | 1 | 276.4 | 340.3 | +23.1% |
| allocation traffic (malloc+free of #-byte node blocks): | # pairs/op : # ns/op | 2 | 8.2 | 4.7 | -42.7% |
| allocation traffic (malloc+free of #-byte node blocks): | # pairs/op : # ns/op | 2 | 9.0 | 9.1 | +1.1% |
| allocation traffic (malloc+free of #-byte node blocks): | (a build/replace path-copies ~# nodes for N=#; compare to replace ns/op above) | 1 | 5 | 4 | -20.0% |
| interpretation (is Phase # warranted?): | - reclamation is #% of write cost (freeing scattered nodes); | 1 | 28 | 20 | -28.6% |
| interpretation (is Phase # warranted?): | - live overhead ~# bytes/key -> memory is NOT a concern, | 1 | 55 | 30 | -45.5% |

16 line(s) paired (5 unchanged and omitted; a row shows the FIRST number that differs on its line), 2 current line(s) with no baseline partner.

### bench_ptrie_attempts

(no baseline raw output in 0.1.2)

### bench_ptrie_census

(no baseline raw output in 0.1.2)

### bench_ptrie_writers

(no baseline raw output in 0.1.2)

### bench_regex

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| literal-run, group # only # # | literal-run, group # only # # | 2 | 10.03 | 9.75 | -2.8% |
| alternation*, group # only # # | alternation*, group # only # # | 2 | 8.77 | 8.48 | -3.3% |
| class+digits, group # only # # | class+digits, group # only # # | 2 | 10.80 | 10.69 | -1.0% |
| non-quantified groups # # | non-quantified groups # # | 1 | 26.35 | 26.96 | +2.3% |
| quantified group (ab)+ # # | quantified group (ab)+ # # | 1 | 11.91 | 12.57 | +5.5% |
| quantified group (\d+)(,\d+)* # # | quantified group (\d+)(,\d+)* # # | 1 | 16.70 | 16.83 | +0.8% |
| nested quantified ((a\|b)c)* # # | nested quantified ((a\|b)c)* # # | 1 | 16.19 | 16.71 | +3.2% |
| scanner (# rules) # # | scanner (# rules) # # | 2 | 11.91 | 12.09 | +1.5% |

9 line(s) paired (1 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

### bench_shared_coll

(no baseline raw output in 0.1.2)

### bench_task_park

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| total : # s | total : # s | 1 | 0.0172 | 0.0177 | +2.9% |
| per cycle : # ns | per cycle : # ns | 1 | 86.2 | 88.3 | +2.4% |

3 line(s) paired (1 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

## How to reproduce

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build build-rel -j8
tools/bench_report.sh --build-dir build-rel --out docs/reports/0.1.3/bench --cpus 2,4
```

Every bench binary above was run under `tools/memcap.sh`'s cage (8 GiB / 600s by default -- VELO_BENCH_REPORT_MEM_KB / VELO_BENCH_REPORT_TIMEOUT_S override it), matching this repo's "cage anything that runs generated or known-broken code" rule (bench_lang_eval compiles AND runs ~23 embedded domain.velo programs, both interpreted and natively-compiled).
