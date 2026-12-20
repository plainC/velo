<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.3 release report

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
| Previous release | 0.1.2 |
| Idle-box threshold (1m load) | 2.0 |

## Summary

| Section | Status | Delta vs previous | Seconds | Output |
|---|---|---|---|---|
| bench | ok | raw-output line pairing vs 0.1.2 | 176 | bench/report.md |
| memory | ok | per-program KB vs 0.1.2 | 118 | memory-20261115T152946Z.md |
| latency | ok | tsv vs 0.1.2 | 67 | latency-20261115T153144Z.md |
| declines | ok | vs docs/reports/declines-baseline.json | 10 | declines-20261115T152650Z.md |
| compiler | ok | tsv vs 0.1.2 | 104 | compiler-20261115T153301Z.md |
| static | ok | tsv vs 0.1.2 | 22 | static-20261115T153445Z.md |

A report, not a gate: nothing here is a threshold. Not yet covered (gitea #390): throughput, server, correctness health, footprint, test-suite health.

## bench

Status: ok, 176s.

Full output: [`bench/report.md`](bench/report.md)

| Field | Value |
|---|---|
| Bench CPUs | `taskset -c 2,4` (not: bench_multicore bench_ptrie_writers bench_ptrie_attempts bench_shared_coll) |


#### bench_bulk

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

#### bench_collections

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

#### bench_lang_eval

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

#### bench_multicore (unpinned: sweeps its own thread count)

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

#### bench_ptrie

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

#### bench_ptrie_append_off -- not run (takes its sizes as arguments; its own gate runs it)

#### bench_ptrie_append_on -- not run (takes its sizes as arguments; its own gate runs it)

#### bench_ptrie_attempts (unpinned: sweeps its own thread count)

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

#### bench_ptrie_writers (unpinned: sweeps its own thread count)

```
writers S=4 N=20000 M=20000 own build     11.912 Mops/s      6.7 ms
writers S=4 N=20000 M=20000 own replace   12.570 Mops/s      6.4 ms
writers S=4 N=20000 M=20000 own destroy  837.515 Mops/s      0.1 ms
writers peak RSS 16256 KB, after 15712 KB
```

#### bench_regex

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

#### bench_shared_coll (unpinned: sweeps its own thread count)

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

#### bench_task_park

```
park/wake cycles : 200000
total            : 0.0177 s
per cycle        : 88.3 ns
```

#### Delta vs 0.1.2

UNLIKE RUNS: this report's bench CPUs are `taskset -c 2,4`, the baseline's are
unpinned. Unpinned rows spread up to about 10% run to run; read a small
delta as noise.

##### bench_bulk

(no baseline raw output in 0.1.2)

##### bench_collections

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 2 | 22.7 | 17.3 | -23.8% |
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 2 | 21.5 | 19.7 | -8.4% |
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 2 | 37.1 | 34.3 | -7.5% |
| hashmap n=# insert # hit # miss # iterate # ns/op | hashmap n=# insert # hit # miss # iterate # ns/op | 2 | 75.4 | 75.3 | -0.1% |
| spsc single-thread push+pop # ns/pair | spsc single-thread push+pop # ns/pair | 1 | 1.0 | 0.9 | -10.0% |
| spsc cross-thread (# OS) push+pop # ns/item | spsc cross-thread (# OS) push+pop # ns/item | 2 | 41.4 | 2.4 | -94.2% |

7 line(s) paired (1 unchanged and omitted; a row shows the FIRST number that differs on its line), 2 current line(s) with no baseline partner.

##### bench_lang_eval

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

##### bench_multicore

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

##### bench_ptrie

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

##### bench_ptrie_attempts

(no baseline raw output in 0.1.2)

##### bench_ptrie_census

(no baseline raw output in 0.1.2)

##### bench_ptrie_writers

(no baseline raw output in 0.1.2)

##### bench_regex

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

##### bench_shared_coll

(no baseline raw output in 0.1.2)

##### bench_task_park

| Section | Line | Number # | Baseline | Current | Change |
|---|---|---|---|---|---|
| total : # s | total : # s | 1 | 0.0172 | 0.0177 | +2.9% |
| per cycle : # ns | per cycle : # ns | 1 | 86.2 | 88.3 | +2.4% |

3 line(s) paired (1 unchanged and omitted; a row shows the FIRST number that differs on its line), 0 current line(s) with no baseline partner.

#### How to reproduce

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build build-rel -j8
tools/bench_report.sh --build-dir build-rel --out docs/reports/0.1.3/bench --cpus 2,4
```

Every bench binary above was run under `tools/memcap.sh`'s cage (8 GiB / 600s by default -- VELO_BENCH_REPORT_MEM_KB / VELO_BENCH_REPORT_TIMEOUT_S override it), matching this repo's "cage anything that runs generated or known-broken code" rule (bench_lang_eval compiles AND runs ~23 embedded domain.velo programs, both interpreted and natively-compiled).

## memory

Status: ok, 118s.

Full output: [`memory-20261115T152946Z.md`](memory-20261115T152946Z.md)

| Field | Value |
|---|---|
| Per-run cage | 4194304 KB RSS cap (cgroup MemoryMax), 60s clock |
| Live at exit | n/a — no ASan build at /var/tmp/velo-scratch/rel013-wt/final/build-asan (cmake -B build-asan -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_FLAGS="-fsanitize=address -fno-omit-frame-pointer -g" -DCMAKE_EXE_LINKER_FLAGS=-fsanitize=address) |
| Delta baseline | 0.1.2 |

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
| ack | 11744 | 1928 | 3848/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | +1412 / +32 | VM exit 61; native exit 61 |
| align | 11792 | 1928 | 104/131072 | 128/132096 | struct 240B, future 1 | n/a / n/a | 0.00 | 0.00 | +1456 / -8 | VM exit 78; native exit 78 |
| args_echo | - | - | - | - | - | - | - | - | - | skipped: main takes arguments |
| arithmetic | 11644 | 2016 | 40/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | +1364 / +80 |  |
| array | 10588 | 2032 | 440/66560 | 960/65536 | array 5, range 1 | n/a / n/a | 0.00 | 0.00 | +328 / +60 | VM exit 18; native exit 18 |
| array_cross_container | 12116 | 1940 | 496/196864 | 744/133120 | list 1, array 4, struct 56B, string 1, dict 1, future 8 | n/a / n/a | 0.00 | 0.00 | +1652 / -8 | VM exit 205; native exit 205 |
| array_cross_region | 11132 | 1928 | 104/131072 | 592/131584 | array 4, struct 32B, future 4 | n/a / n/a | 0.00 | 0.00 | +792 / -8 | VM exit 194; native exit 194 |
| array_iteration | 11616 | 2024 | 176/66560 | 576/65536 | array 3 | n/a / n/a | 0.00 | 0.00 | +1348 / +48 | VM exit 20; native exit 20 |
| async_await_loop | 11872 | 1928 | 168/131072 | 0/0 | future 1 | n/a / n/a | 0.00 | 0.00 | +1508 / -8 | VM exit 146; native exit 146 |
| async_await_reread | 10960 | 1928 | 104/131072 | 0/0 | future 1 | n/a / n/a | 0.00 | 0.00 | +608 / -8 | VM exit 63; native exit 63 |
| async_await_scalar | 11940 | 1964 | 112/131072 | 0/0 | future 2 | n/a / n/a | 0.00 | 0.00 | +1496 / +28 | VM exit 47; native exit 47 |
| async_await_string | 10992 | 1964 | 88/131072 | 48/131584 | string 1, future 1 | n/a / n/a | 0.00 | 0.00 | +624 / -12 | VM exit 12; native exit 12 |
| async_bare_container | 11068 | 1928 | 184/132096 | 320/132096 | string 2, dict 1, set 1, future 1 | n/a / n/a | 0.00 | 0.00 | +588 / -52 | VM exit 33; native exit 33 |
| async_bare_list | 11228 | 1964 | 104/131072 | 144/66560 | list 2, string 2, future 1 | n/a / n/a | 0.00 | 0.00 | +972 / +28 | VM exit 7; native exit 7 |
| async_bare_struct_containers | 12084 | 1912 | 200/131584 | 600/132096 | list 1, struct 120B, string 2, dict 1, future 2 | n/a / n/a | 0.00 | 0.00 | +1768 / -8 | VM exit 24; native exit 24 |
| async_file | 11064 | 1960 | 296/66560 | 288/65536 | list 1, string 3 | n/a / n/a | 0.00 | 0.00 | +604 / -24 | VM exit 3; native exit 3 |
| async_grandchild_byref_arg | 11684 | 1968 | 96/196608 | 96/66048 | list 1, future 1 | n/a / n/a | 0.01 | 0.00 | +1224 / -12 | VM exit 7; native exit 7 |
| async_grandchildren | 11740 | 1968 | 88/262144 | 0/0 | future 1 | n/a / n/a | 0.01 | 0.00 | +1412 / -12 | VM exit 4; native exit 4 |
| async_guard | 12148 | 1956 | 336/65536 | 88/65536 | list 1, struct 24B | n/a / n/a | 0.00 | 0.00 | +1864 / +20 | VM exit 22; native exit 22 |
| async_match_collection | 10972 | 1960 | 248/65792 | 400/65536 | list 1, dict 1 | n/a / n/a | 0.00 | 0.00 | +832 / +24 | VM exit 27; native exit 27 |
| async_math | 11320 | 2516 | 152/65536 | 0/0 | range 1 | n/a / n/a | 0.01 | 0.00 | +992 / +48 | VM exit 30; native exit 30 |
| async_method | 11000 | 1928 | 176/66560 | 8/65536 | struct 24B | n/a / n/a | 0.00 | 0.00 | +696 / -48 |  |
| async_nested_domains | 11908 | 1964 | 128/262144 | 0/0 | future 3 | n/a / n/a | 0.01 | 0.00 | +1612 / +28 | VM exit 112; native exit 112 |
| async_range | 11800 | 1928 | 160/65536 | 0/0 | range 2 | n/a / n/a | 0.00 | 0.00 | +1384 / -40 | VM exit 39; native exit 39 |
| async_struct | 11780 | 1956 | 152/65536 | 16/65536 | struct 32B, range 1 | n/a / n/a | 0.01 | 0.00 | +1472 / -12 | VM exit 50; native exit 50 |
| async_struct_boundary | 10984 | 1964 | 96/131072 | 16/132096 | struct 64B, future 1 | n/a / n/a | 0.00 | 0.00 | +632 / -12 | VM exit 100; native exit 100 |
| async_struct_container | 11804 | 1972 | 184/132096 | 792/66560 | struct 32B, string 2, dict 1, set 1, future 1 | n/a / n/a | 0.00 | 0.00 | +1332 / +36 | VM exit 33; native exit 33 |
| async_struct_dict | 10768 | 1904 | 184/131584 | 616/132096 | struct 80B, string 2, dict 1, future 1 | n/a / n/a | 0.00 | 0.00 | +324 / -76 | VM exit 10; native exit 10 |
| async_struct_graph | 12104 | 1968 | 168/131072 | 304/66048 | struct 96B, future 1 | n/a / n/a | 0.00 | 0.00 | +1648 / -12 | VM exit 12; native exit 12 |
| async_struct_list | 10616 | 1968 | 96/131072 | 496/66048 | list 2, struct 32B, string 2, future 1 | n/a / n/a | 0.00 | 0.00 | +288 / +32 | VM exit 8; native exit 8 |
| async_struct_str | 10660 | 1964 | 96/131072 | 48/132096 | struct 64B, string 1, future 1 | n/a / n/a | 0.00 | 0.00 | +272 / -12 | VM exit 9; native exit 9 |
| async_struct_tree | 10580 | 1968 | 160/131072 | 896/66560 | list 4, struct 128B, future 1 | n/a / n/a | 0.00 | 0.00 | +252 / +32 | VM exit 16; native exit 16 |
| async_tally | 10972 | 1960 | 184/65792 | 304/65536 | dict 1, range 1 | n/a / n/a | 0.01 | 0.00 | +572 / +24 | VM exit 6; native exit 6 |
| autograd_basic | 44060 | 2024 | 3728/67776 | 752/65536 | list 201, array 3, struct 8960B, string 69, range 1 | n/a / n/a | 0.06 | 0.00 | +2352 / +88 |  |
| axis_reductions | 12128 | 1980 | 352/67584 | 2048/66560 | array 7, string 12 | n/a / n/a | 0.00 | 0.00 | +1536 / +44 | VM exit 39; native exit 39 |
| binary_trees | 11704 | 1896 | 240/65536 | 8176/65536 | struct 16352B | n/a / n/a | 0.00 | 0.00 | +1316 / -40 | VM exit 255; native exit 255 |
| bits | 11240 | 1964 | 3344/69632 | 304/65536 | - | n/a / n/a | 0.00 | 0.00 | +776 / +28 | VM exit 8; native exit 8 |
| booleans | 11768 | 1928 | 32/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | +1328 / -8 | VM exit 1; native exit 1 |
| bubblesort | 11760 | 1928 | 192/65536 | 512/131072 | list 1 | n/a / n/a | 0.00 | 0.00 | +1312 / -8 | VM exit 93; native exit 93 |
| bytes_basics | 10696 | 1960 | 440/66560 | 288/65536 | list 1, struct 32B, string 5 | n/a / n/a | 0.00 | 0.00 | +424 / +24 | VM exit 42; native exit 42 |
| calc_flat | 12592 | 1920 | 81984/148904 | 82040/196608 | list 1, struct 440B, string 18, dict 1, range 1 | n/a / n/a | 0.24 | 0.09 | n/a / n/a |  |
| chan_bounded | 10556 | 1928 | 168/196608 | 0/0 | future 2 | n/a / n/a | 0.00 | 0.00 | +92 / +56 | VM exit 42; native exit 42 |
| chan_close | 10600 | 1736 | 96/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | +128 / -200 | VM exit 3; native exit 3 |
| chan_domain_match | 10744 | 1928 | 88/131072 | 16/65536 | future 2 | n/a / n/a | 0.00 | 0.00 | +384 / -8 | VM exit 42; native exit 42 |
| chan_forwarder | 11764 | 1928 | 176/196608 | 32/67072 | string 1, future 2 | n/a / n/a | 0.00 | 0.00 | +1656 / +56 | VM exit 9; native exit 9 |
| chan_owner_backpressure | 11928 | 1928 | 168/131072 | 0/0 | future 1 | n/a / n/a | 0.00 | 0.00 | +1644 / -8 | VM exit 10; native exit 10 |
| chan_owner_feeds | 10612 | 1928 | 168/131072 | 0/0 | future 1 | n/a / n/a | 0.00 | 0.00 | +344 / -8 | VM exit 42; native exit 42 |
| chan_owner_recv | 11880 | 1928 | 88/196608 | 0/0 | future 2 | n/a / n/a | 0.00 | 0.00 | +1424 / -8 | VM exit 42; native exit 42 |
| chan_producer_branches | 10904 | 1736 | 168/196608 | 0/0 | future 2 | n/a / n/a | 0.00 | 0.00 | +576 / -136 | VM exit 22; native exit 22 |
| chan_recv_byref | 11804 | 1924 | 88/196608 | 32/66048 | string 1, future 2 | n/a / n/a | 0.00 | 0.00 | +1408 / -12 | VM exit 11; native exit 11 |
| chan_sync_helper | 10544 | 1928 | 168/131072 | 0/0 | future 1 | n/a / n/a | 0.00 | 0.00 | +92 / -8 | VM exit 42; native exit 42 |
| chan_two_consumers | 10972 | 1928 | 168/327680 | 0/0 | future 4 | n/a / n/a | 0.00 | 0.00 | +492 / -8 | VM exit 100; native exit 100 |
| channels | 10932 | 1900 | 168/327680 | 0/0 | future 4 | n/a / n/a | 0.00 | 0.00 | +468 / -32 | VM exit 6; native exit 6 |
| char_result | 10968 | 1928 | 80/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | +624 / -4 | VM exit 228; native exit 228 |
| classifier_serve | - | - | - | - | - | - | - | - | - | skipped: main takes arguments |
| classifier_train | - | - | - | - | - | - | - | - | - | skipped: main takes arguments |
| closures | 10896 | 1960 | 704/66560 | 128/65536 | struct 64B | n/a / n/a | 0.00 | 0.00 | +604 / +24 | VM exit 42; native exit 42 |
| command_args | 10704 | 1928 | 256/65536 | 416/65536 | list 4 | n/a / n/a | 0.00 | 0.00 | +324 / -8 | VM exit 7; native exit 7 |
| command_dispatch | 10680 | 1956 | 96/65536 | 48/65536 | - | n/a / n/a | 0.00 | 0.00 | +316 / +20 | VM exit 200; native exit 200 |
| compile_reflection | 11824 | 1956 | 184/67584 | 24/65536 | struct 56B | n/a / n/a | 0.00 | 0.00 | +1476 / +20 | VM exit 42; native exit 42 |
| comprehension_iterables | 11624 | 1928 | 184/66304 | 1090/65536 | list 2, string 6, dict 1, set 2 | n/a / n/a | 0.00 | 0.00 | +1340 / +20 | VM exit 31; native exit 31 |
| comprehensions | 10604 | 1928 | 384/66304 | 768/65536 | list 1, dict 1, set 1, range 3 | n/a / n/a | 0.00 | 0.00 | +276 / +20 | VM exit 145; native exit 145 |
| concurrency | 10876 | 1924 | 80/196608 | 0/0 | future 2 | n/a / n/a | 0.00 | 0.00 | +404 / -48 | VM exit 42; native exit 42 |
| const_generics | 11852 | 1956 | 264/66560 | 192/66560 | list 1 | n/a / n/a | 0.00 | 0.00 | +1428 / +20 | VM exit 8; native exit 8 |
| const_tables | 11948 | 1928 | 328/66304 | 1288/65536 | list 2, string 1, dict 3, set 1 | n/a / n/a | 0.00 | 0.00 | +1508 / -8 | VM exit 30; native exit 30 |
| control_flow | 10820 | 1928 | 40/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | +532 / +32 | VM exit 120; native exit 120 |
| coop_for | 10876 | 1928 | 152/65536 | 0/0 | range 1 | n/a / n/a | 0.00 | 0.00 | +640 / -8 | VM exit 68; native exit 68 |
| coop_for_list | 11788 | 1928 | 176/65536 | 16432/65536 | list 1, range 1 | n/a / n/a | 0.00 | 0.00 | +1476 / -8 | VM exit 152; native exit 152 |
| coop_index_scan | 11720 | 1928 | 160/65536 | 80/65536 | list 1, range 1 | n/a / n/a | 0.00 | 0.00 | +1408 / -8 | VM exit 100; native exit 100 |
| coop_loop | 10624 | 1928 | 152/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | +208 / -8 | VM exit 68; native exit 68 |
| coop_scan | 12000 | 1928 | 160/65536 | 34/65536 | string 1 | n/a / n/a | 0.00 | 0.00 | +1524 / -8 | VM exit 13; native exit 13 |
| coop_search | 10728 | 1928 | 152/65536 | 0/0 | range 1 | n/a / n/a | 0.00 | 0.00 | +248 / -8 | VM exit 42; native exit 42 |
| coop_set | 11740 | 1928 | 160/65792 | 200/65536 | set 1 | n/a / n/a | 0.00 | 0.00 | +1260 / -8 | VM exit 100; native exit 100 |
| copy_on_write | 11500 | 1736 | 96/131072 | 72/131584 | list 1, future 1 | n/a / n/a | 0.00 | 0.00 | +1180 / -196 | VM exit 7; native exit 7 |
| cuda_hello | 172908 | 147904 | 488/67584 | 12587666/12845245 | list 15, array 6, struct 232B, string 16, range 1 | n/a / n/a | 0.39 | 0.23 | +1048 / +408 |  |
| dataflow | 11852 | 1924 | 104/196608 | 0/0 | future 2 | n/a / n/a | 0.00 | 0.00 | +1444 / -12 | VM exit 60; native exit 60 |
| datasets_demo | 13328 | 1924 | 1232/69632 | 192/65536 | list 2, struct 32B | n/a / n/a | 0.01 | 0.00 | +1316 / -48 | VM exit 3; native exit 3 |
| datetime | 12144 | 1936 | 240/65536 | 352/65536 | struct 320B, string 1 | n/a / n/a | 0.00 | 0.00 | +876 / -12 | VM exit 210; native exit 210 |
| default_args | 10928 | 1924 | 440/66560 | 480/65536 | string 5, range 1 | n/a / n/a | 0.00 | 0.00 | +464 / -12 | VM exit 54; native exit 54 |
| deferred_gate | 12172 | 1964 | 264/199680 | 16/131072 | future 2 | n/a / n/a | 0.01 | 0.01 | +1856 / -12 |  |
| derive | 10912 | 1928 | 352/66560 | 312/65536 | struct 304B | n/a / n/a | 0.00 | 0.00 | +468 / -8 | VM exit 42; native exit 42 |
| derive_iter | 11748 | 1928 | 440/68608 | 3384/65536 | list 15, struct 784B, set 5 | n/a / n/a | 0.02 | 0.00 | +584 / -8 | VM exit 42; native exit 42 |
| derive_name | 11960 | 1928 | 168/66560 | 304/65536 | string 3 | n/a / n/a | 0.00 | 0.00 | +1532 / +24 | VM exit 10; native exit 10 |
| dict_compare | 11928 | 1928 | 792/67840 | 1632/65536 | string 4, dict 5 | n/a / n/a | 0.00 | 0.00 | +1652 / -8 | VM exit 42; native exit 42 |
| dict_int_match | 10676 | 1736 | 240/65792 | 248/65536 | dict 1 | n/a / n/a | 0.00 | 0.00 | +252 / -200 | VM exit 42; native exit 42 |
| dict_int_mutate | 11784 | 1928 | 184/65792 | 248/65536 | dict 1 | n/a / n/a | 0.00 | 0.00 | +1320 / -8 | VM exit 21; native exit 21 |
| dicts | 10696 | 1928 | 184/65792 | 368/65536 | dict 1 | n/a / n/a | 0.00 | 0.00 | +300 / -8 | VM exit 19; native exit 19 |
| domain_deadline | 11000 | 1960 | 96/197632 | 0/0 | future 2 | n/a / n/a | 0.05 | 0.05 | +680 / +24 | VM exit 7; native exit 7 |
| domain_escape_error | 10852 | 1928 | 352/199680 | 112/131072 | struct 32B, string 1, future 1 | n/a / n/a | 0.20 | 0.20 | +572 / -8 | VM exit 3; native exit 3 |
| domain_in_loop | 11728 | 1924 | 160/131072 | 0/0 | range 1, future 1 | n/a / n/a | 0.00 | 0.00 | +1348 / -12 | VM exit 42; native exit 42 |
| domain_sleep | 11872 | 1960 | 96/131072 | 0/0 | future 1 | n/a / n/a | 0.00 | 0.00 | +1388 / +24 | VM exit 9; native exit 9 |
| dotted | 11516 | 2292 | 160/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | +896 / +48 | VM exit 11; native exit 11 |
| double_buffer | 11700 | 1928 | 176/198656 | 128/131072 | string 2, future 2 | n/a / n/a | 0.00 | 0.00 | +1412 / -8 | VM exit 60; native exit 60 |
| echo_server | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| elementwise_kernels | 19904 | 2524 | 7256/66560 | 3520/65536 | list 60, array 9, struct 1952B, string 24, range 1 | n/a / n/a | 0.02 | 0.00 | +1084 / -24 |  |
| entry_fallible_str_faults | 11844 | 1928 | 96/131072 | 112/65536 | list 1, struct 24B | n/a / n/a | 0.00 | 0.00 | +1532 / -8 | VM exit 1; native exit 1 |
| entry_none_result | 11724 | 1928 | 88/66560 | 16/65536 | - | n/a / n/a | 0.00 | 0.00 | +1264 / -8 |  |
| enum_main | 11976 | 1924 | 32/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | +1688 / -12 | VM exit 2; native exit 2 |
| enums | 11840 | 1924 | 32/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | +1580 / -12 | VM exit 2; native exit 2 |
| errors | 11288 | 1928 | 336/66560 | 80/65536 | struct 48B | n/a / n/a | 0.00 | 0.00 | +968 / -8 | VM exit 106; native exit 106 |
| escape_join | 12248 | 1984 | 160/263168 | 72/131072 | struct 24B, future 2 | n/a / n/a | 0.01 | 0.00 | +1944 / +48 | VM exit 7; native exit 7 |
| expr_tree | 10924 | 1924 | 488/65616 | 352/65536 | list 2, struct 160B | n/a / n/a | 0.00 | 0.00 | +596 / -12 | VM exit 9; native exit 9 |
| extern_bool | 10700 | 2016 | 440/66560 | 64/65536 | - | n/a / n/a | 0.00 | 0.00 | +264 / +80 | VM exit 1; native exit 1 |
| extern_out | 11848 | 2256 | 56/65536 | 16/65536 | list 2 | n/a / n/a | 0.00 | 0.00 | +1372 / -44 | VM exit 192; native exit 192 |
| extern_view | 11908 | 1956 | 352/66560 | 96/65536 | string 3 | n/a / n/a | 0.00 | 0.00 | +1416 / +20 | VM exit 127; native exit 127 |
| fallible_generator | 12100 | 1912 | 384/65536 | 144/65536 | list 1, struct 24B, range 1 | n/a / n/a | 0.00 | 0.00 | +1452 / +4 | VM exit 23; native exit 23 |
| fallible_tuple | 12084 | 1928 | 320/131072 | 128/132096 | list 2, struct 80B, string 3, future 2 | n/a / n/a | 0.00 | 0.00 | +1636 / +68 | VM exit 117; native exit 117 |
| fanout | 11660 | 1928 | 168/131072 | 0/0 | range 1, future 1 | n/a / n/a | 0.00 | 0.00 | +1288 / -8 | VM exit 29; native exit 29 |
| fanout_list | 10644 | 1928 | 176/131072 | 72/65536 | list 1, future 1 | n/a / n/a | 0.00 | 0.00 | +336 / +56 | VM exit 120; native exit 120 |
| field_defaults | 10768 | 1924 | 112/65536 | 136/65536 | struct 120B | n/a / n/a | 0.00 | 0.00 | +308 / -12 | VM exit 160; native exit 160 |
| flags_enum | 10704 | 1928 | 40/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | +260 / -8 | VM exit 37; native exit 37 |
| function_value_tables | 12312 | 1928 | 528/67840 | 1936/65536 | list 3, struct 224B, string 18, dict 1, range 1 | n/a / n/a | 0.00 | 0.00 | +1980 / -8 |  |
| functions | 12012 | 1736 | 176/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | +1704 / -196 | VM exit 66; native exit 66 |
| gather_sum | 10776 | 1928 | 160/131072 | 0/0 | range 1, future 1 | n/a / n/a | 0.00 | 0.00 | +408 / -8 | VM exit 29; native exit 29 |
| generator_tasks | 11096 | 1928 | 160/65536 | 112/65536 | list 1, range 1 | n/a / n/a | 0.00 | 0.00 | +808 / -8 | VM exit 34; native exit 34 |
| generic_struct_cross | 10884 | 1928 | 88/131072 | 8/132096 | struct 48B, future 1 | n/a / n/a | 0.00 | 0.00 | +400 / -8 | VM exit 30; native exit 30 |
| generic_struct_graph_cross | 12056 | 1968 | 104/131072 | 304/66048 | struct 128B, future 1 | n/a / n/a | 0.00 | 0.00 | +1852 / -12 | VM exit 60; native exit 60 |
| generics | 10896 | 1928 | 112/65536 | 128/65536 | list 1, struct 80B | n/a / n/a | 0.00 | 0.00 | +564 / -8 | VM exit 65; native exit 65 |
| grad_descent | 48968 | 6776 | 4536/67760 | 191024/196608 | list 298, array 1009, struct 11352B, string 96, range 2 | n/a / n/a | 0.07 | 0.00 | +3548 / -244 |  |
| http_counter | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| http_hello | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| http_parse | 21180 | 1940 | 896/69632 | 3328/65536 | list 7, struct 416B, string 41 | n/a / n/a | 0.03 | 0.00 | +3128 / -12 | VM exit 15; native exit 15 |
| http_response | 21464 | 1928 | 824/69632 | 2496/66560 | list 10, struct 720B, string 19 | n/a / n/a | 0.03 | 0.00 | +3604 / -8 | VM exit 161; native exit 161 |
| http_routes | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| http_stats | - | - | - | - | - | - | - | - | - | skipped: main takes arguments |
| inline_await | 11832 | 1928 | 160/131072 | 0/0 | range 1, future 1 | n/a / n/a | 0.00 | 0.00 | +1508 / -8 | VM exit 30; native exit 30 |
| lambda_in_async | 12304 | 1968 | 120/131072 | 32/65536 | struct 32B, future 1 | n/a / n/a | 0.00 | 0.00 | +1824 / +32 | VM exit 120; native exit 120 |
| linked_list | 12312 | 1928 | 144/65536 | 48/65536 | struct 96B | n/a / n/a | 0.00 | 0.00 | +1856 / -8 | VM exit 60; native exit 60 |
| list_of_sums | 11944 | 1912 | 288/131184 | 432/66048 | list 1, struct 88B, future 1 | n/a / n/a | 0.00 | 0.00 | +1572 / -76 | VM exit 59; native exit 59 |
| list_str_compare | 11824 | 1864 | 352/66560 | 592/65536 | list 3, string 4 | n/a / n/a | 0.00 | 0.00 | +1516 / -72 | VM exit 42; native exit 42 |
| lists | 10796 | 1728 | 112/65536 | 96/65536 | list 1 | n/a / n/a | 0.00 | 0.00 | +344 / -208 | VM exit 118; native exit 118 |
| macro_item | 16940 | 1928 | 184/66560 | 64/65536 | list 23, struct 864B, string 5 | n/a / n/a | 0.02 | 0.00 | +2412 / +24 | VM exit 34; native exit 34 |
| macro_procedural | 16644 | 1956 | 96/66560 | 240/65536 | list 2, struct 96B, string 3 | n/a / n/a | 0.02 | 0.00 | +2032 / +20 | VM exit 20; native exit 20 |
| macro_template | 10984 | 1952 | 264/66560 | 496/65536 | string 7 | n/a / n/a | 0.00 | 0.00 | +644 / +16 |  |
| mandelbrot | 11644 | 1736 | 80/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | +1316 / -200 | VM exit 174; native exit 174 |
| match_captures | 12048 | 1928 | 288/65536 | 160/65536 | list 1, struct 32B | n/a / n/a | 0.00 | 0.00 | +1676 / -8 | VM exit 30; native exit 30 |
| match_park | 10824 | 1924 | 96/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | +516 / +20 | VM exit 42; native exit 42 |
| match_strings | 10900 | 1928 | 176/65536 | 240/65536 | - | n/a / n/a | 0.00 | 0.00 | +668 / -8 | VM exit 14; native exit 14 |
| math | 11948 | 2568 | 176/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | +1252 / +60 | VM exit 11; native exit 11 |
| matmul | 12876 | 2036 | 304/69632 | 1776/65536 | array 7, string 15 | n/a / n/a | 0.00 | 0.00 | +1936 / +116 | VM exit 164; native exit 164 |
| mixed_native | 10756 | 1956 | 240/65536 | 16/65536 | struct 32B, range 1 | n/a / n/a | 0.00 | 0.00 | +440 / +20 | VM exit 10; native exit 10 |
| model_roundtrip | 16312 | 1964 | 1256/69120 | 6064/199680 | list 6, array 12, struct 192B, string 40, dict 2 | n/a / n/a | 0.01 | 0.00 | +2268 / -16 |  |
| multi_generic_struct_cross | 10976 | 1928 | 96/131072 | 40/132096 | struct 72B, future 1 | n/a / n/a | 0.00 | 0.00 | +812 / -4 | VM exit 32; native exit 32 |
| mutable_lists | 10876 | 1928 | 104/65536 | 96/65536 | list 1 | n/a / n/a | 0.00 | 0.00 | +416 / -8 | VM exit 171; native exit 171 |
| named_loop_async | 11808 | 1968 | 1584/134144 | 32/131072 | range 2, future 2 | n/a / n/a | 0.00 | 0.00 | +1336 / +32 |  |
| named_loop_sync | 12004 | 1928 | 1936/68608 | 112/65536 | range 2 | n/a / n/a | 0.00 | 0.00 | +1796 / -8 |  |
| nested_generic_box | 12064 | 1960 | 176/66560 | 40/65536 | struct 72B | n/a / n/a | 0.00 | 0.00 | n/a / n/a |  |
| nested_generics | 10672 | 1928 | 248/65792 | 688/65536 | list 5, struct 64B, dict 1 | n/a / n/a | 0.00 | 0.00 | +292 / -8 | VM exit 42; native exit 42 |
| nqueens | 11584 | 1928 | 592/65536 | 64/131072 | list 1 | n/a / n/a | 0.00 | 0.00 | +1104 / -8 | VM exit 92; native exit 92 |
| one_liners | 10736 | 1928 | 192/65536 | 80/65536 | list 1 | n/a / n/a | 0.00 | 0.00 | +408 / -8 | VM exit 87; native exit 87 |
| operators | 11788 | 1700 | 56/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | +1444 / -236 | VM exit 6; native exit 6 |
| parallel_for_capture | 11792 | 1924 | 120/720896 | 512/65536 | array 2, range 1, future 10 | n/a / n/a | 0.00 | 0.00 | +1488 / -12 | VM exit 165; native exit 165 |
| parallel_for_min | 11700 | 1924 | 104/720896 | 272/65536 | array 1, range 1, future 10 | n/a / n/a | 0.00 | 0.00 | +1376 / -12 | VM exit 29; native exit 29 |
| parallel_for_nd | 12348 | 1900 | 176/262144 | 224/131072 | array 1, range 1, future 3 | n/a / n/a | 0.00 | 0.00 | +2072 / -36 | VM exit 66; native exit 66 |
| paths | 12408 | 1928 | 1672/134144 | 3280/69632 | list 1, struct 552B, string 61 | n/a / n/a | 0.00 | 0.00 | +1452 / -8 | VM exit 3; native exit 3 |
| pattern_matching | 12028 | 1928 | 216/65792 | 384/65536 | list 1, struct 56B, dict 1 | n/a / n/a | 0.00 | 0.00 | +1644 / -8 | VM exit 30; native exit 30 |
| poll_loop | 10816 | 1956 | 152/65536 | 0/0 | range 1 | n/a / n/a | 0.01 | 0.01 | +384 / +20 | VM exit 45; native exit 45 |
| print | 11056 | 1964 | 2288/134656 | 1120/65536 | list 5, struct 96B, string 3, dict 1, set 1 | n/a / n/a | 0.00 | 0.00 | +604 / +28 |  |
| priority | 12392 | 1988 | 192/533504 | 32/131072 | future 9 | n/a / n/a | 0.01 | 0.00 | +2104 / -4 | VM exit 13; native exit 13 |
| protocol_await_result | 11964 | 1972 | 112/131072 | 264/66048 | struct 32B, future 1 | n/a / n/a | 0.00 | 0.00 | +1520 / +36 | VM exit 20; native exit 20 |
| protocol_in_async | 11756 | 1928 | 224/131072 | 32/65536 | struct 56B, future 1 | n/a / n/a | 0.00 | 0.00 | +1400 / -8 | VM exit 42; native exit 42 |
| protocol_list | 10752 | 1928 | 272/65568 | 128/65536 | list 1, struct 56B | n/a / n/a | 0.00 | 0.00 | +352 / -8 | VM exit 34; native exit 34 |
| protocol_select | 11920 | 1928 | 128/131072 | 264/66048 | struct 32B, future 1 | n/a / n/a | 0.00 | 0.00 | +1456 / -60 | VM exit 12; native exit 12 |
| protocol_spawn_arg | 11964 | 1976 | 112/131072 | 264/66048 | struct 24B, future 1 | n/a / n/a | 0.00 | 0.00 | +1668 / -12 | VM exit 36; native exit 36 |
| query_as_demo | 24876 | 6616 | 1448/66560 | 192/65536 | list 200, struct 6624B, string 158 | n/a / n/a | 0.03 | 0.00 | +2208 / +48 |  |
| random | 12312 | 1924 | 328/66560 | 8/65536 | struct 24B | n/a / n/a | 0.00 | 0.00 | +1924 / -12 | VM exit 40; native exit 40 |
| range | 10712 | 1928 | 104/65536 | 0/0 | range 1 | n/a / n/a | 0.00 | 0.00 | +324 / -8 | VM exit 141; native exit 141 |
| raw_socket | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| read_input | 11680 | 1928 | 176/66560 | 128/65536 | list 1, string 3 | n/a / n/a | 0.00 | 0.00 | +1388 / -8 | VM exit 3; native exit 3 |
| refine_narrow | 11980 | 1928 | 288/65536 | 352/65536 | list 3, struct 64B | n/a / n/a | 0.00 | 0.00 | +1516 / -8 | VM exit 163; native exit 163 |
| refine_of | 11272 | 1736 | 408/65536 | 368/65536 | list 2, struct 192B | n/a / n/a | 0.00 | 0.00 | +960 / -200 | VM exit 172; native exit 172 |
| reflection | 11832 | 1924 | 96/65536 | 32/65536 | - | n/a / n/a | 0.00 | 0.00 | +1480 / -12 | VM exit 31; native exit 31 |
| regex | 11644 | 2004 | 208/65536 | 368/66560 | list 1, string 4 | n/a / n/a | 0.00 | 0.00 | +1164 / -8 | VM exit 21; native exit 21 |
| secrets | 12136 | 1928 | 384/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | +1592 / -8 | VM exit 42; native exit 42 |
| select | 12144 | 1960 | 112/196608 | 0/0 | future 2 | n/a / n/a | 0.05 | 0.05 | +1816 / +24 | VM exit 200; native exit 200 |
| select_multi_byref | 10604 | 1964 | 96/197632 | 48/132096 | string 1, future 2 | n/a / n/a | 0.20 | 0.20 | +356 / -12 |  |
| select_multi_byref_loop | 10812 | 1964 | 176/263168 | 64/132608 | string 2, range 1, future 4 | n/a / n/a | 0.07 | 0.06 | +444 / -12 |  |
| select_typed_cases | 12064 | 1964 | 112/196608 | 80/66048 | string 2, future 2 | n/a / n/a | 0.03 | 0.03 | +1764 / -12 | VM exit 27; native exit 27 |
| sets | 11924 | 1736 | 152/65792 | 200/65536 | set 1 | n/a / n/a | 0.00 | 0.00 | +1472 / -200 | VM exit 14; native exit 14 |
| shapes | 11824 | 1928 | 192/65536 | 32/65536 | struct 56B | n/a / n/a | 0.00 | 0.00 | +1496 / -8 | VM exit 37; native exit 37 |
| shared_counter | 12160 | 2536 | 264/328704 | 0/0 | range 1, future 4 | n/a / n/a | 0.00 | 0.00 | n/a / n/a |  |
| sizeof | 11688 | 1928 | 88/65536 | 16/65536 | struct 32B | n/a / n/a | 0.00 | 0.00 | +1252 / +24 | VM exit 45; native exit 45 |
| socket_accept_if | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| socket_owner_child | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| socket_struct_helper | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| socket_write_after_close | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| sort | 12560 | 1924 | 624/65536 | 2944/79872 | list 36 | n/a / n/a | 0.00 | 0.00 | +1676 / -12 | VM exit 42; native exit 42 |
| sql_parse_demo | 12788 | 1960 | 792/67584 | 61360/65536 | list 13, struct 6960B, string 594 | n/a / n/a | 0.01 | 0.00 | +672 / -8 |  |
| sqlite3 | 13420 | 3696 | 256/65536 | 240/65536 | list 7, string 1 | n/a / n/a | 0.00 | 0.00 | +1772 / -228 | VM exit 244; native exit 244 |
| str_comprehensions | 11884 | 1964 | 384/66560 | 1648/65536 | string 23, dict 2, set 1, range 3 | n/a / n/a | 0.00 | 0.00 | +1568 / +28 | VM exit 41; native exit 41 |
| str_enum | 11740 | 1928 | 344/66560 | 264/65536 | list 1, string 1 | n/a / n/a | 0.00 | 0.00 | +1260 / -4 | VM exit 3; native exit 3 |
| string_methods | 10764 | 1928 | 136/65536 | 336/65536 | string 6 | n/a / n/a | 0.00 | 0.00 | +308 / +84 | VM exit 95; native exit 95 |
| strings | 11824 | 1928 | 184/65536 | 112/65536 | string 2 | n/a / n/a | 0.00 | 0.00 | +1588 / -8 | VM exit 12; native exit 12 |
| struct_invariant | 11656 | 1928 | 568/65536 | 944/65536 | list 10, struct 480B | n/a / n/a | 0.00 | 0.00 | +984 / -8 | VM exit 255; native exit 255 |
| structs | 10716 | 1928 | 128/66560 | 24/65536 | struct 56B | n/a / n/a | 0.00 | 0.00 | +408 / +84 | VM exit 23; native exit 23 |
| sum_await_result | 11776 | 1976 | 192/131072 | 264/66048 | struct 24B, future 1 | n/a / n/a | 0.00 | 0.00 | +1412 / -12 | VM exit 25; native exit 25 |
| sum_in_async | 10904 | 1964 | 200/131072 | 8/65536 | struct 24B, future 1 | n/a / n/a | 0.00 | 0.00 | +280 / -16 | VM exit 26; native exit 26 |
| sum_select | 11080 | 1976 | 192/131072 | 264/66048 | struct 32B, future 1 | n/a / n/a | 0.00 | 0.00 | +740 / -12 | VM exit 12; native exit 12 |
| sum_spawn_arg | 10788 | 1928 | 176/196608 | 264/66560 | struct 56B, future 2 | n/a / n/a | 0.00 | 0.00 | +648 / -60 | VM exit 37; native exit 37 |
| sys | 11768 | 1928 | 192/65536 | 96/65536 | list 1, string 1 | n/a / n/a | 0.00 | 0.00 | +1316 / -8 |  |
| task_result | 10808 | 1928 | 168/131072 | 88/131584 | list 1, future 1 | n/a / n/a | 0.00 | 0.00 | +372 / +56 | VM exit 60; native exit 60 |
| tcp_echo | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| tensor_kernels | 11092 | 6780 | 616/67584 | 5952/65536 | array 17, string 23 | n/a / n/a | 0.00 | 0.00 | +304 / -100 | VM exit 152; native exit 152 |
| tensor_views | 10928 | 1968 | 352/67584 | 2256/65536 | array 5, string 14 | n/a / n/a | 0.00 | 0.00 | +464 / +32 | VM exit 99; native exit 99 |
| term_progress | 13476 | 1956 | 600/66560 | 832/66560 | list 1, struct 80B, string 31, range 2 | n/a / n/a | 0.09 | 0.08 | n/a / n/a |  |
| text_scan | 11164 | 1700 | 184/65536 | 34/65536 | string 1 | n/a / n/a | 0.00 | 0.00 | +840 / -236 | VM exit 236; native exit 236 |
| tls_echo | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| tls_no_session | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| traffic_light | 11664 | 1956 | 96/65536 | 0/0 | - | n/a / n/a | 0.00 | 0.00 | +1360 / +20 | VM exit 30; native exit 30 |
| tui_top | - | - | - | - | - | - | - | - | - | skipped: reads stdin |
| tuples | 10668 | 1928 | 192/65536 | 88/65536 | list 2, struct 24B | n/a / n/a | 0.00 | 0.00 | +348 / -8 | VM exit 76; native exit 76 |
| types | 10664 | 2016 | 112/65536 | 72/65536 | list 1 | n/a / n/a | 0.00 | 0.00 | +356 / +80 |  |
| valuetask_in_async | 12312 | 1928 | 96/131072 | 0/0 | future 1 | n/a / n/a | 0.00 | 0.00 | +1836 / -48 | VM exit 71; native exit 71 |
| varargs | 11548 | 1928 | 296/67072 | 992/65536 | list 4, dict 4 | n/a / n/a | 0.00 | 0.00 | +1228 / -8 | VM exit 96; native exit 96 |
| write_file | 10920 | 1928 | 296/67584 | 272/65536 | list 1, string 3 | n/a / n/a | 0.00 | 0.00 | +720 / +4 | VM exit 3; native exit 3 |
| ws_echo | - | - | - | - | - | - | - | - | - | skipped: opens sockets |

#### Set: apps

| program | VM peak KB | native peak KB | arena VM | arena native | pools (VM) | live at exit | VM s | native s | delta KB (VM / native) | notes |
|---|---:|---:|---|---|---|---|---:|---:|---|---|
| httpbench | - | - | - | - | - | - | - | - | - | skipped: main takes arguments |
| velodump | 17116 | 1928 | 760/66560 | 32480/67584 | list 2, struct 3312B, string 617 | n/a / n/a | 0.01 | 0.00 | +3572 / -8 |  |
| velofmt | 16648 | 1948 | 968/69632 | 35426/65536 | list 4, struct 3312B, string 649 | n/a / n/a | 0.01 | 0.00 | +2816 / -60 |  |
| veloscan | 13924 | - | 0/0 | - | - | n/a / n/a | 0.01 | - | +668 / n/a | native declined; VM exit 1 |

#### Set: workloads

| program | VM peak KB | native peak KB | arena VM | arena native | pools (VM) | live at exit | VM s | native s | delta KB (VM / native) | notes |
|---|---:|---:|---|---|---|---|---:|---:|---|---|
| accept_spawn_loop | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| call_scope_loop | 11632 | 1924 | 81984/148904 | 82040/196608 | list 1, string 4, dict 1, range 1 | n/a / n/a | 0.40 | 0.31 | n/a / n/a |  |
| carried_field | 11860 | 1924 | 176/66560 | 192/65536 | struct 32B, string 3, range 1 | n/a / n/a | 0.15 | 0.09 | n/a / n/a |  |
| carry_64k | 10908 | 2468 | 272/66560 | 260144/720902 | string 3 | n/a / n/a | 0.32 | 0.16 | n/a / n/a |  |
| carry_inner_kept | 11064 | 1960 | 240/66560 | 327680/393216 | list 1, string 1, range 2 | n/a / n/a | 0.00 | 0.00 | n/a / n/a |  |
| coop_for_fstring_loop | 10972 | 1928 | 160/66560 | 128/65536 | string 2, range 1 | n/a / n/a | 0.08 | 0.05 | n/a / n/a |  |
| cycle_widen_trees | 12152 | 1928 | 240/66560 | 240/65536 | struct 480B, range 1 | n/a / n/a | 0.33 | 0.05 | n/a / n/a |  |
| dict_cell_loop | 11816 | 1708 | 2600/69656 | 3328/65536 | struct 992B, dict 1 | n/a / n/a | 0.43 | 0.23 | +1528 / -228 |  |
| dunder_unrelated_loop | 10848 | 1960 | 168/66560 | 224/65536 | list 1, struct 48B, string 2 | n/a / n/a | 0.23 | 0.15 | n/a / n/a |  |
| exit_edge_loop | 12032 | 1864 | 360/66560 | 816/65536 | struct 48B, string 8, range 2 | n/a / n/a | 0.31 | 0.22 | n/a / n/a |  |
| extern_borrow_loop | 19952 | 1908 | 352/67584 | 528/65536 | string 7, range 1 | n/a / n/a | 0.50 | 0.30 | n/a / n/a |  |
| fan_out | 89268 | 5800 | 144/655426560 | 0/0 | future 10000 | n/a / n/a | 0.10 | 0.00 | +8784 / +52 |  |
| frame_depth | 130284 | 9892 | 57600144/57607168 | - | - | n/a / n/a | 0.75 | 0.17 | +15296 / +52 | native crashed |
| gen_body_loop | 11076 | 2000 | 152/66560 | 176/65536 | string 3 | n/a / n/a | 0.11 | 0.08 | +676 / +64 |  |
| gen_fallible_pull | 11924 | 1928 | 304/66560 | 1208/65536 | struct 24B, string 17, range 1 | n/a / n/a | 0.11 | 0.07 | n/a / n/a |  |
| gen_instance_break | 11884 | 1732 | 232/66560 | 2048/131072 | list 1, string 4 | n/a / n/a | 0.05 | 0.03 | +1604 / -200 |  |
| gen_instance_only | 11212 | 1924 | 232/66560 | 2048/131072 | list 1, string 4 | n/a / n/a | 0.04 | 0.02 | +868 / -12 |  |
| gen_instance_propagate | 11800 | 1928 | 288/66560 | 184/65536 | struct 24B, string 3 | n/a / n/a | 0.04 | 0.02 | n/a / n/a |  |
| gen_instance_return | 10640 | 2000 | 248/66560 | 176/65536 | string 3 | n/a / n/a | 0.04 | 0.02 | +252 / +128 |  |
| gen_instances | 11112 | 2000 | 224/66560 | 224/65536 | string 4 | n/a / n/a | 0.04 | 0.02 | +876 / +64 |  |
| header_range_break_loop | 11552 | 1928 | 81984/148904 | 82040/196608 | dict 1, range 2 | n/a / n/a | 0.18 | 0.08 | n/a / n/a |  |
| header_range_fail_loop | 10940 | 1928 | 81984/148904 | 82040/196608 | struct 24B, dict 1, range 2 | n/a / n/a | 0.16 | 0.04 | n/a / n/a |  |
| header_range_loop | 10760 | 1924 | 81984/148904 | 82040/196608 | dict 1, range 2 | n/a / n/a | 0.21 | 0.11 | n/a / n/a |  |
| header_range_return_loop | 10652 | 1928 | 81984/148904 | 82040/196608 | dict 1, range 2 | n/a / n/a | 0.09 | 0.03 | n/a / n/a |  |
| http_keepalive | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| keyed_loop | 11852 | 1928 | 4040/74080 | 7248/65536 | dict 1, set 1 | n/a / n/a | 1.01 | 0.73 | +1540 / -8 |  |
| list_cell_append_1m | 34496 | 25252 | 16000000/16843776 | 24454176/24576000 | list 1, struct 24B | n/a / n/a | 0.10 | 0.01 | +852 / -8144 |  |
| list_cell_replace_loop | 11656 | 17384 | 16000/82944 | 16032416/16056320 | list 1, struct 24B | n/a / n/a | 0.05 | 0.01 | +1336 / +48 |  |
| list_grow_turns | 26628 | 17572 | 184/66560 | 16908224/16973824 | list 2 | n/a / n/a | 0.15 | 0.00 | n/a / n/a |  |
| list_slice_loop | 12272 | 2216 | 176/66560 | 327680/553216 | list 2 | n/a / n/a | 0.07 | 0.06 | n/a / n/a |  |
| list_slots_1m | 73176 | 64932 | 120/66560 | 67371536/67633152 | list 9 | n/a / n/a | 0.56 | 0.03 | +972 / -65228 |  |
| ll_accumulator | 11936 | 1924 | 328/66560 | 113712/326656 | string 2000, range 1 | n/a / n/a | 0.10 | 0.08 | n/a / n/a |  |
| ll_accumulator_param | 24588 | 9636 | 200/66560 | 9524134/9927590 | list 1, string 200000, range 1 | n/a / n/a | 0.01 | 0.00 | n/a / n/a |  |
| ll_call_fall_off | 12068 | 1928 | 536/67328 | 28336/66560 | list 301, string 7, dict 1, range 2 | n/a / n/a | 0.64 | 0.59 | n/a / n/a |  |
| ll_call_list | 10992 | 1928 | 184/66560 | 64189/130048 | list 1, string 1000, range 1 | n/a / n/a | 0.14 | 0.13 | n/a / n/a |  |
| ll_call_scope | 12076 | 1928 | 536/67328 | 28336/66560 | list 301, string 7, dict 1, range 2 | n/a / n/a | 0.65 | 0.59 | n/a / n/a |  |
| ll_dict_str_keys | 12204 | 1900 | 81984/148904 | 114048/196608 | string 1000, dict 1, range 1 | n/a / n/a | 0.12 | 0.09 | n/a / n/a |  |
| ll_index_ring | 10972 | 2000 | 264/66560 | 53216/131072 | list 1, string 1000, range 1 | n/a / n/a | 0.08 | 0.07 | n/a / n/a |  |
| ll_list_append | 11948 | 1928 | 176/66560 | 64192/131072 | list 1, string 1000, range 1 | n/a / n/a | 0.16 | 0.13 | n/a / n/a |  |
| ll_param_list | 10684 | 1928 | 200/66560 | 64189/130048 | list 1, string 1000, range 1 | n/a / n/a | 0.13 | 0.13 | n/a / n/a |  |
| ll_set_add | 11928 | 1864 | 65632/132264 | 97696/196608 | string 1000, set 1, range 1 | n/a / n/a | 0.14 | 0.11 | n/a / n/a |  |
| macro_arg_stdin_loop | - | - | - | - | - | - | - | - | - | skipped: reads stdin |
| nested_index_callee | 11808 | 1928 | 88/66560 | 3312/65536 | list 41, struct 1312B, string 1 | n/a / n/a | 0.00 | 0.00 | +940 / -8 |  |
| nested_inner_rewind | 10780 | 1928 | 10232/77152 | 31904/131072 | list 1, string 100, dict 1, range 2 | n/a / n/a | 0.16 | 0.14 | n/a / n/a |  |
| nested_str_calls | 11320 | 1956 | 88/66560 | 1312/65536 | string 80 | n/a / n/a | 0.00 | 0.00 | +912 / +20 |  |
| read_chunk_stdin | - | - | - | - | - | - | - | - | - | skipped: reads stdin |
| recv_loop | 15948 | 6088 | 160/132096 | 176/65536 | string 3, range 1, future 1 | n/a / n/a | 0.05 | 0.03 | +2136 / +308 |  |
| select_loop | 13764 | 3240 | 168/132096 | 0/0 | future 1 | n/a / n/a | 0.60 | 0.29 | +76 / -476 |  |
| self_call_loop | 11264 | 1928 | 1832/66560 | 2400/65536 | string 30, range 10 | n/a / n/a | 0.32 | 0.26 | n/a / n/a |  |
| shared_dict_str_keys | 12968 | 3300 | 152/66560 | 128/65536 | string 2, range 1 | n/a / n/a | 0.22 | 0.19 | n/a / n/a |  |
| spawn_await_loop | 14740 | 3496 | 168/132096 | 0/0 | future 1 | n/a / n/a | 1.15 | 0.58 | +1232 / +4 |  |
| spawn_await_str_loop | 13800 | 3500 | 168/132096 | 128/66560 | string 2, future 1 | n/a / n/a | 1.72 | 0.89 | +160 / -268 |  |
| stdin_read_twice | - | - | - | - | - | - | - | - | - | skipped: reads stdin |
| stdin_redirect | - | - | - | - | - | - | - | - | - | skipped: reads stdin |
| stdout_redirect_fds | 12484 | 2248 | 440/66560 | 357168/458752 | list 1, string 10005, range 1 | n/a / n/a | 0.01 | 0.00 | n/a / n/a |  |
| stdout_slot_loop | 11860 | 1956 | 160/66560 | 336/65536 | string 3, range 1 | n/a / n/a | 0.19 | 0.15 | n/a / n/a |  |
| str_append_loop | 19800 | 6564 | 264/66560 | 5559256/5816280 | string 200000 | n/a / n/a | 0.02 | 0.00 | n/a / n/a |  |
| str_loop | 10852 | 1996 | 176/66560 | 240/65536 | string 4 | n/a / n/a | 0.24 | 0.19 | +508 / +60 |  |
| struct_cells_1m | 81916 | 56424 | 168/66560 | 56448280/56557568 | list 1, struct 64000000B | n/a / n/a | 0.16 | 0.03 | +560 / -8212 |  |
| struct_chan_inflight_1m | 441120 | 665668 | 160/132096 | 32/512065536 | struct 48B, range 1, future 1 | n/a / n/a | 0.26 | 0.26 | +33292 / +32380 |  |
| struct_slots_1m | 49908 | 25252 | 104/66560 | 24454160/24576000 | list 1, struct 32000000B | n/a / n/a | 0.10 | 0.01 | +580 / -8144 |  |
| tls_write_loop | - | - | - | - | - | - | - | - | - | skipped: opens sockets |
| tuple_pairs | 38572 | 9380 | 168/66560 | 8562704/8650752 | list 200001 | n/a / n/a | 0.03 | 0.00 | +584 / -2508 |  |

Machine form: `memory-20261115T152946Z.tsv`; per-program stats-run stderr under `raw/memory-20261115T152946Z/`.

## latency

Status: ok, 67s.

Full output: [`latency-20261115T153144Z.md`](latency-20261115T153144Z.md)

| Field | Value |
|---|---|
| Slice budget | 50 ms (VELO_CONFIG_SLICE_BUDGET_NS) |

Percentiles are log2-bucket upper bounds clamped to the exact max
(overstate by under 2x). Slice = one `run_fn` call; wait = enqueue to
dispatch. A report, not a gate. Probe jitter and the delta column are
pass 2. Raw numbers: `latency-20261115T153144Z.tsv`.

| Program | Backend | Status | Slice p50 | p99 | max | Over budget | Wait p50 | p99 | max |
|---|---|---|---|---|---|---|---|---|---|
| examples/ack.velo | vm | ok | 4.1 us | 68.4 us | 68.4 us | 0 | - | - | - |
| examples/ack.velo | native | ok | 5.5 us | 5.5 us | 5.5 us | 0 | - | - | - |
| examples/align.velo | vm | ok | 4.1 us | 19.5 us | 19.5 us | 0 | 1.0 us | 1.2 us | 1.2 us |
| examples/align.velo | native | ok | 4.1 us | 6.6 us | 6.6 us | 0 | 512 ns | 2.0 us | 2.0 us |
| examples/arithmetic.velo | vm | ok | 4.1 us | 9.9 us | 9.9 us | 0 | - | - | - |
| examples/arithmetic.velo | native | ok | 310 ns | 310 ns | 310 ns | 0 | - | - | - |
| examples/array.velo | vm | ok | 8.2 us | 39.1 us | 39.1 us | 0 | - | - | - |
| examples/array.velo | native | ok | 16.8 us | 16.8 us | 16.8 us | 0 | - | - | - |
| examples/array_cross_container.velo | vm | ok | 1.0 us | 27.1 us | 27.1 us | 0 | 128 ns | 2.6 us | 2.6 us |
| examples/array_cross_container.velo | native | ok | 1.0 us | 5.8 us | 5.8 us | 0 | 128 ns | 2.7 us | 2.7 us |
| examples/array_cross_region.velo | vm | ok | 4.1 us | 19.1 us | 19.1 us | 0 | 128 ns | 1.2 us | 1.2 us |
| examples/array_cross_region.velo | native | ok | 2.0 us | 10.8 us | 10.8 us | 0 | 128 ns | 1.2 us | 1.2 us |
| examples/array_iteration.velo | vm | ok | 4.1 us | 26.7 us | 26.7 us | 0 | - | - | - |
| examples/array_iteration.velo | native | ok | 14.1 us | 14.1 us | 14.1 us | 0 | - | - | - |
| examples/async_await_loop.velo | vm | ok | 512 ns | 8.2 us | 16.6 us | 0 | 128 ns | 1.0 us | 1.4 us |
| examples/async_await_loop.velo | native | ok | 256 ns | 2.0 us | 5.8 us | 0 | 128 ns | 1.0 us | 2.0 us |
| examples/async_await_reread.velo | vm | ok | 4.1 us | 11.5 us | 11.5 us | 0 | 1.2 us | 1.2 us | 1.2 us |
| examples/async_await_reread.velo | native | ok | 2.0 us | 2.6 us | 2.6 us | 0 | 990 ns | 990 ns | 990 ns |
| examples/async_await_scalar.velo | vm | ok | 2.0 us | 13.1 us | 13.1 us | 0 | 256 ns | 1.1 us | 1.1 us |
| examples/async_await_scalar.velo | native | ok | 512 ns | 6.0 us | 6.0 us | 0 | 256 ns | 1.1 us | 1.1 us |
| examples/async_await_string.velo | vm | ok | 4.1 us | 11.5 us | 11.5 us | 0 | 1.0 us | 1.4 us | 1.4 us |
| examples/async_await_string.velo | native | ok | 2.0 us | 5.0 us | 5.0 us | 0 | 512 ns | 1.1 us | 1.1 us |
| examples/async_bare_container.velo | vm | ok | 8.2 us | 23.9 us | 23.9 us | 0 | 1.0 us | 1.2 us | 1.2 us |
| examples/async_bare_container.velo | native | ok | 4.1 us | 9.3 us | 9.3 us | 0 | 512 ns | 3.2 us | 3.2 us |
| examples/async_bare_list.velo | vm | ok | 8.2 us | 16.3 us | 16.3 us | 0 | 1.0 us | 1.2 us | 1.2 us |
| examples/async_bare_list.velo | native | ok | 2.0 us | 7.3 us | 7.3 us | 0 | 512 ns | 1.2 us | 1.2 us |
| examples/async_bare_struct_containers.velo | vm | ok | 4.1 us | 17.7 us | 17.7 us | 0 | 256 ns | 1.3 us | 1.3 us |
| examples/async_bare_struct_containers.velo | native | ok | 2.0 us | 12.3 us | 12.3 us | 0 | 512 ns | 8.4 us | 8.4 us |
| examples/async_file.velo | vm | ok | 16.4 us | 42.7 us | 42.7 us | 0 | - | - | - |
| examples/async_file.velo | native | ok | 8.2 us | 46.6 us | 46.6 us | 0 | - | - | - |
| examples/async_grandchild_byref_arg.velo | vm | ok | 4.1 us | 19.3 us | 19.3 us | 0 | 512 ns | 2.9 us | 2.9 us |
| examples/async_grandchild_byref_arg.velo | native | ok | 1.0 us | 4.0 us | 4.0 us | 0 | 256 ns | 1.4 us | 1.4 us |
| examples/async_grandchildren.velo | vm | ok | 4.1 us | 11.6 us | 11.6 us | 0 | 256 ns | 1.3 us | 1.3 us |
| examples/async_grandchildren.velo | native | ok | 1.0 us | 3.2 us | 3.2 us | 0 | 256 ns | 1.6 us | 1.6 us |
| examples/async_guard.velo | vm | ok | 4.1 us | 8.3 us | 8.3 us | 0 | - | - | - |
| examples/async_guard.velo | native | ok | 512 ns | 1.6 us | 1.6 us | 0 | - | - | - |
| examples/async_match_collection.velo | vm | ok | 7.4 us | 7.4 us | 7.4 us | 0 | - | - | - |
| examples/async_match_collection.velo | native | ok | 2.0 us | 2.4 us | 2.4 us | 0 | - | - | - |
| examples/async_math.velo | vm | ok | 4.1 us | 8.2 us | 8.2 us | 0 | - | - | - |
| examples/async_math.velo | native | ok | 512 ns | 3.8 us | 3.8 us | 0 | - | - | - |
| examples/async_method.velo | vm | ok | 8.2 us | 11.6 us | 11.6 us | 0 | - | - | - |
| examples/async_method.velo | native | ok | 512 ns | 6.3 us | 6.3 us | 0 | 512 ns | 1.0 us | 1.0 us |
| examples/async_nested_domains.velo | vm | ok | 1.0 us | 17.5 us | 17.5 us | 0 | 4.1 us | 9.8 us | 9.8 us |
| examples/async_nested_domains.velo | native | ok | 128 ns | 3.6 us | 3.6 us | 0 | 2.0 us | 2.3 us | 2.3 us |
| examples/async_range.velo | vm | ok | 4.1 us | 10.1 us | 10.1 us | 0 | - | - | - |
| examples/async_range.velo | native | ok | 128 ns | 460 ns | 460 ns | 0 | - | - | - |
| examples/async_struct.velo | vm | ok | 2.0 us | 8.0 us | 8.0 us | 0 | - | - | - |
| examples/async_struct.velo | native | ok | 128 ns | 3.6 us | 3.6 us | 0 | - | - | - |
| examples/async_struct_boundary.velo | vm | ok | 4.1 us | 15.1 us | 15.1 us | 0 | 1.0 us | 1.6 us | 1.6 us |
| examples/async_struct_boundary.velo | native | ok | 2.0 us | 6.6 us | 6.6 us | 0 | 512 ns | 1.2 us | 1.2 us |
| examples/async_struct_container.velo | vm | ok | 8.2 us | 13.6 us | 13.6 us | 0 | 1.0 us | 1.3 us | 1.3 us |
| examples/async_struct_container.velo | native | ok | 7.1 us | 7.1 us | 7.1 us | 0 | 1.0 us | 1.4 us | 1.4 us |
| examples/async_struct_dict.velo | vm | ok | 4.1 us | 22.2 us | 22.2 us | 0 | 1.0 us | 2.4 us | 2.4 us |
| examples/async_struct_dict.velo | native | ok | 2.0 us | 9.5 us | 9.5 us | 0 | 512 ns | 1.0 us | 1.0 us |
| examples/async_struct_graph.velo | vm | ok | 8.2 us | 18.3 us | 18.3 us | 0 | 1.0 us | 1.2 us | 1.2 us |
| examples/async_struct_graph.velo | native | ok | 2.0 us | 9.0 us | 9.0 us | 0 | 512 ns | 1.2 us | 1.2 us |
| examples/async_struct_list.velo | vm | ok | 8.2 us | 13.2 us | 13.2 us | 0 | 1.0 us | 1.5 us | 1.5 us |
| examples/async_struct_list.velo | native | ok | 2.0 us | 5.2 us | 5.2 us | 0 | 1.0 us | 1.3 us | 1.3 us |
| examples/async_struct_str.velo | vm | ok | 8.2 us | 16.4 us | 16.4 us | 0 | 1.0 us | 1.4 us | 1.4 us |
| examples/async_struct_str.velo | native | ok | 2.0 us | 6.5 us | 6.5 us | 0 | 512 ns | 1.0 us | 1.0 us |
| examples/async_struct_tree.velo | vm | ok | 4.1 us | 18.3 us | 18.3 us | 0 | 1.0 us | 1.7 us | 1.7 us |
| examples/async_struct_tree.velo | native | ok | 1.0 us | 8.3 us | 8.3 us | 0 | 512 ns | 1.0 us | 1.0 us |
| examples/async_tally.velo | vm | ok | 512 ns | 9.8 us | 9.8 us | 0 | - | - | - |
| examples/async_tally.velo | native | ok | 1.0 us | 3.2 us | 3.2 us | 0 | - | - | - |
| examples/autograd_basic.velo | vm | ok | 8.2 us | 27.6 us | 27.6 us | 0 | - | - | - |
| examples/autograd_basic.velo | native | ok | 12.1 us | 12.1 us | 12.1 us | 0 | - | - | - |
| examples/axis_reductions.velo | vm | ok | 4.1 us | 44.8 us | 44.8 us | 0 | - | - | - |
| examples/axis_reductions.velo | native | ok | 27.7 us | 27.7 us | 27.7 us | 0 | - | - | - |
| examples/binary_trees.velo | vm | ok | 4.1 us | 73.9 us | 73.9 us | 0 | - | - | - |
| examples/binary_trees.velo | native | ok | 9.9 us | 9.9 us | 9.9 us | 0 | - | - | - |
| examples/bits.velo | vm | ok | 4.1 us | 24.8 us | 24.8 us | 0 | - | - | - |
| examples/bits.velo | native | ok | 8.1 us | 8.1 us | 8.1 us | 0 | - | - | - |
| examples/booleans.velo | vm | ok | 2.0 us | 10.1 us | 10.1 us | 0 | - | - | - |
| examples/booleans.velo | native | ok | 350 ns | 350 ns | 350 ns | 0 | - | - | - |
| examples/bubblesort.velo | vm | ok | 4.1 us | 78.2 us | 78.2 us | 0 | - | - | - |
| examples/bubblesort.velo | native | ok | 17.4 us | 17.4 us | 17.4 us | 0 | - | - | - |
| examples/bytes_basics.velo | vm | ok | 4.1 us | 23.9 us | 23.9 us | 0 | - | - | - |
| examples/bytes_basics.velo | native | ok | 14.8 us | 14.8 us | 14.8 us | 0 | - | - | - |
| examples/calc_flat.velo | vm | ok | 4.1 us | 245.2 ms | 245.2 ms | 1 | - | - | - |
| examples/calc_flat.velo | native | ok | 86.6 ms | 86.6 ms | 86.6 ms | 1 | - | - | - |
| examples/chan_bounded.velo | vm | ok | 4.1 us | 16.1 us | 16.1 us | 0 | 2.0 us | 4.4 us | 4.4 us |
| examples/chan_bounded.velo | native | ok | 1.0 us | 3.2 us | 3.2 us | 0 | 1.0 us | 1.1 us | 1.1 us |
| examples/chan_close.velo | vm | ok | 4.1 us | 15.2 us | 15.2 us | 0 | - | - | - |
| examples/chan_close.velo | native | ok | 1.6 us | 1.6 us | 1.6 us | 0 | - | - | - |
| examples/chan_domain_match.velo | vm | ok | 4.1 us | 16.7 us | 16.7 us | 0 | 1.6 us | 1.6 us | 1.6 us |
| examples/chan_domain_match.velo | native | ok | 2.0 us | 6.5 us | 6.5 us | 0 | 1.0 us | 2.0 us | 2.0 us |
| examples/chan_forwarder.velo | vm | ok | 4.1 us | 16.5 us | 16.5 us | 0 | 8.2 us | 12.4 us | 12.4 us |
| examples/chan_forwarder.velo | native | ok | 1.0 us | 5.5 us | 5.5 us | 0 | 1.0 us | 4.9 us | 4.9 us |
| examples/chan_owner_backpressure.velo | vm | ok | 1.0 us | 17.1 us | 17.1 us | 0 | 512 ns | 4.7 us | 4.7 us |
| examples/chan_owner_backpressure.velo | native | ok | 256 ns | 3.5 us | 3.5 us | 0 | 256 ns | 2.4 us | 2.4 us |
| examples/chan_owner_feeds.velo | vm | ok | 4.1 us | 14.9 us | 14.9 us | 0 | 2.0 us | 2.5 us | 2.5 us |
| examples/chan_owner_feeds.velo | native | ok | 2.0 us | 5.1 us | 5.1 us | 0 | 1.0 us | 2.2 us | 2.2 us |
| examples/chan_owner_recv.velo | vm | ok | 4.1 us | 14.6 us | 14.6 us | 0 | 8.2 us | 9.9 us | 9.9 us |
| examples/chan_owner_recv.velo | native | ok | 1.0 us | 4.7 us | 4.7 us | 0 | 2.0 us | 2.9 us | 2.9 us |
| examples/chan_producer_branches.velo | vm | ok | 4.1 us | 19.8 us | 19.8 us | 0 | 4.1 us | 6.2 us | 6.2 us |
| examples/chan_producer_branches.velo | native | ok | 1.0 us | 4.3 us | 4.3 us | 0 | 1.0 us | 1.3 us | 1.3 us |
| examples/chan_recv_byref.velo | vm | ok | 4.1 us | 14.5 us | 14.5 us | 0 | 4.1 us | 5.6 us | 5.6 us |
| examples/chan_recv_byref.velo | native | ok | 2.0 us | 3.2 us | 3.2 us | 0 | 1.0 us | 4.5 us | 4.5 us |
| examples/chan_sync_helper.velo | vm | ok | 4.1 us | 15.7 us | 15.7 us | 0 | 2.0 us | 4.2 us | 4.2 us |
| examples/chan_sync_helper.velo | native | ok | 2.0 us | 3.0 us | 3.0 us | 0 | 821 ns | 821 ns | 821 ns |
| examples/chan_two_consumers.velo | vm | ok | 2.0 us | 17.9 us | 17.9 us | 0 | 8.2 us | 10.8 us | 10.8 us |
| examples/chan_two_consumers.velo | native | ok | 1.0 us | 6.1 us | 6.1 us | 0 | 4.1 us | 5.2 us | 5.2 us |
| examples/channels.velo | vm | ok | 2.0 us | 24.0 us | 24.0 us | 0 | 8.2 us | 12.0 us | 12.0 us |
| examples/channels.velo | native | ok | 512 ns | 5.5 us | 5.5 us | 0 | 3.7 us | 3.7 us | 3.7 us |
| examples/char_result.velo | vm | ok | 4.1 us | 10.3 us | 10.3 us | 0 | - | - | - |
| examples/char_result.velo | native | ok | 160 ns | 160 ns | 160 ns | 0 | - | - | - |
| examples/closures.velo | vm | ok | 4.1 us | 18.8 us | 18.8 us | 0 | - | - | - |
| examples/closures.velo | native | ok | 5.7 us | 5.7 us | 5.7 us | 0 | - | - | - |
| examples/command_args.velo | vm | ok | 4.1 us | 16.6 us | 16.6 us | 0 | - | - | - |
| examples/command_args.velo | native | ok | 1.9 us | 1.9 us | 1.9 us | 0 | - | - | - |
| examples/command_dispatch.velo | vm | ok | 7.1 us | 7.1 us | 7.1 us | 0 | - | - | - |
| examples/command_dispatch.velo | native | ok | 1.0 us | 1.4 us | 1.4 us | 0 | - | - | - |
| examples/compile_reflection.velo | vm | ok | 4.1 us | 20.6 us | 20.6 us | 0 | - | - | - |
| examples/compile_reflection.velo | native | ok | 11.5 us | 11.5 us | 11.5 us | 0 | - | - | - |
| examples/comprehension_iterables.velo | vm | ok | 4.1 us | 24.5 us | 24.5 us | 0 | - | - | - |
| examples/comprehension_iterables.velo | native | ok | 4.4 us | 4.4 us | 4.4 us | 0 | - | - | - |
| examples/comprehensions.velo | vm | ok | 2.0 us | 22.5 us | 22.5 us | 0 | - | - | - |
| examples/comprehensions.velo | native | ok | 3.4 us | 3.4 us | 3.4 us | 0 | - | - | - |
| examples/concurrency.velo | vm | ok | 2.0 us | 13.5 us | 13.5 us | 0 | 4.1 us | 8.1 us | 8.1 us |
| examples/concurrency.velo | native | ok | 128 ns | 4.7 us | 4.7 us | 0 | 1.4 us | 1.4 us | 1.4 us |
| examples/const_generics.velo | vm | ok | 4.1 us | 22.4 us | 22.4 us | 0 | - | - | - |
| examples/const_generics.velo | native | ok | 6.2 us | 6.2 us | 6.2 us | 0 | - | - | - |
| examples/const_tables.velo | vm | ok | 4.1 us | 24.5 us | 24.5 us | 0 | - | - | - |
| examples/const_tables.velo | native | ok | 5.1 us | 5.1 us | 5.1 us | 0 | - | - | - |
| examples/control_flow.velo | vm | ok | 4.1 us | 11.3 us | 11.3 us | 0 | - | - | - |
| examples/control_flow.velo | native | ok | 210 ns | 210 ns | 210 ns | 0 | - | - | - |
| examples/coop_for.velo | vm | ok | 30.6 us | 30.6 us | 30.6 us | 0 | - | - | - |
| examples/coop_for.velo | native | ok | 980 ns | 980 ns | 980 ns | 0 | - | - | - |
| examples/coop_for_list.velo | vm | ok | 32.8 us | 103.0 us | 103.0 us | 0 | - | - | - |
| examples/coop_for_list.velo | native | ok | 4.1 us | 10.8 us | 10.8 us | 0 | - | - | - |
| examples/coop_index_scan.velo | vm | ok | 4.1 us | 14.5 us | 14.5 us | 0 | - | - | - |
| examples/coop_index_scan.velo | native | ok | 1.6 us | 1.6 us | 1.6 us | 0 | - | - | - |
| examples/coop_loop.velo | vm | ok | 32.8 us | 34.7 us | 34.7 us | 0 | - | - | - |
| examples/coop_loop.velo | native | ok | 1.6 us | 1.6 us | 1.6 us | 0 | - | - | - |
| examples/coop_scan.velo | vm | ok | 4.1 us | 13.1 us | 13.1 us | 0 | - | - | - |
| examples/coop_scan.velo | native | ok | 2.4 us | 2.4 us | 2.4 us | 0 | - | - | - |
| examples/coop_search.velo | vm | ok | 4.1 us | 12.5 us | 12.5 us | 0 | - | - | - |
| examples/coop_search.velo | native | ok | 420 ns | 420 ns | 420 ns | 0 | - | - | - |
| examples/coop_set.velo | vm | ok | 4.1 us | 14.1 us | 14.1 us | 0 | - | - | - |
| examples/coop_set.velo | native | ok | 2.3 us | 2.3 us | 2.3 us | 0 | - | - | - |
| examples/copy_on_write.velo | vm | ok | 4.1 us | 15.8 us | 15.8 us | 0 | 1.0 us | 1.2 us | 1.2 us |
| examples/copy_on_write.velo | native | ok | 4.1 us | 4.7 us | 4.7 us | 0 | 512 ns | 3.2 us | 3.2 us |
| examples/cuda_hello.velo | vm | ok | 4.1 us | 358.1 ms | 358.1 ms | 1 | - | - | - |
| examples/cuda_hello.velo | native | ok | 185.9 ms | 185.9 ms | 185.9 ms | 1 | - | - | - |
| examples/dataflow.velo | vm | ok | 2.0 us | 15.3 us | 15.3 us | 0 | 2.0 us | 8.6 us | 8.6 us |
| examples/dataflow.velo | native | ok | 512 ns | 4.1 us | 4.1 us | 0 | 2.0 us | 2.0 us | 2.0 us |
| examples/datasets_demo.velo | vm | ok | 4.1 us | 27.0 us | 27.0 us | 0 | - | - | - |
| examples/datasets_demo.velo | native | ok | 9.6 us | 9.6 us | 9.6 us | 0 | - | - | - |
| examples/datetime.velo | vm | ok | 4.1 us | 42.2 us | 42.2 us | 0 | - | - | - |
| examples/datetime.velo | native | ok | 15.6 us | 15.6 us | 15.6 us | 0 | - | - | - |
| examples/default_args.velo | vm | ok | 4.1 us | 23.3 us | 23.3 us | 0 | - | - | - |
| examples/default_args.velo | native | ok | 4.8 us | 4.8 us | 4.8 us | 0 | - | - | - |
| examples/deferred_gate.velo | vm | ok | 4.1 us | 20.8 us | 20.8 us | 0 | 1.0 us | 10.0 ms | 10.0 ms |
| examples/deferred_gate.velo | native | ok | 1.0 us | 9.2 us | 9.2 us | 0 | 512 ns | 10.0 ms | 10.0 ms |
| examples/derive.velo | vm | ok | 4.1 us | 22.2 us | 22.2 us | 0 | - | - | - |
| examples/derive.velo | native | ok | 7.2 us | 7.2 us | 7.2 us | 0 | - | - | - |
| examples/derive_iter.velo | vm | ok | 8.2 us | 53.6 us | 53.6 us | 0 | - | - | - |
| examples/derive_iter.velo | native | ok | 15.3 us | 15.3 us | 15.3 us | 0 | - | - | - |
| examples/derive_name.velo | vm | ok | 4.1 us | 18.1 us | 18.1 us | 0 | - | - | - |
| examples/derive_name.velo | native | ok | 7.1 us | 7.1 us | 7.1 us | 0 | - | - | - |
| examples/dict_compare.velo | vm | ok | 4.1 us | 19.3 us | 19.3 us | 0 | - | - | - |
| examples/dict_compare.velo | native | ok | 4.7 us | 4.7 us | 4.7 us | 0 | - | - | - |
| examples/dict_int_match.velo | vm | ok | 2.0 us | 16.1 us | 16.1 us | 0 | - | - | - |
| examples/dict_int_match.velo | native | ok | 1.9 us | 1.9 us | 1.9 us | 0 | - | - | - |
| examples/dict_int_mutate.velo | vm | ok | 4.1 us | 17.8 us | 17.8 us | 0 | - | - | - |
| examples/dict_int_mutate.velo | native | ok | 2.5 us | 2.5 us | 2.5 us | 0 | - | - | - |
| examples/dicts.velo | vm | ok | 2.0 us | 18.6 us | 18.6 us | 0 | - | - | - |
| examples/dicts.velo | native | ok | 2.3 us | 2.3 us | 2.3 us | 0 | - | - | - |
| examples/domain_deadline.velo | vm | ok | 4.1 us | 19.9 us | 19.9 us | 0 | 1.0 us | 3.1 us | 3.1 us |
| examples/domain_deadline.velo | native | ok | 1.0 us | 5.2 us | 5.2 us | 0 | 512 ns | 2.2 us | 2.2 us |
| examples/domain_escape_error.velo | vm | ok | 8.2 us | 17.2 us | 17.2 us | 0 | 2.0 us | 3.0 us | 3.0 us |
| examples/domain_escape_error.velo | native | ok | 2.0 us | 12.1 us | 12.1 us | 0 | 1.0 us | 2.2 us | 2.2 us |
| examples/domain_in_loop.velo | vm | ok | 1.0 us | 14.6 us | 14.6 us | 0 | 128 ns | 1.5 us | 1.5 us |
| examples/domain_in_loop.velo | native | ok | 512 ns | 2.8 us | 2.8 us | 0 | 128 ns | 730 ns | 730 ns |
| examples/domain_sleep.velo | vm | ok | 4.1 us | 13.2 us | 13.2 us | 0 | 512 ns | 1.3 us | 1.3 us |
| examples/domain_sleep.velo | native | ok | 2.0 us | 5.7 us | 5.7 us | 0 | 512 ns | 1.0 us | 1.0 us |
| examples/dotted.velo | vm | ok | 2.0 us | 22.6 us | 22.6 us | 0 | - | - | - |
| examples/dotted.velo | native | ok | 1.9 us | 1.9 us | 1.9 us | 0 | - | - | - |
| examples/double_buffer.velo | vm | ok | 2.0 us | 18.6 us | 18.6 us | 0 | 2.0 us | 9.5 us | 9.5 us |
| examples/double_buffer.velo | native | ok | 512 ns | 6.8 us | 6.8 us | 0 | 1.0 us | 6.2 us | 6.2 us |
| examples/elementwise_kernels.velo | vm | ok | 4.1 us | 50.5 us | 50.5 us | 0 | - | - | - |
| examples/elementwise_kernels.velo | native | ok | 27.7 us | 27.7 us | 27.7 us | 0 | - | - | - |
| examples/entry_fallible_str_faults.velo | vm | ok | 4.1 us | 17.9 us | 17.9 us | 0 | - | - | - |
| examples/entry_fallible_str_faults.velo | native | ok | 3.2 us | 3.2 us | 3.2 us | 0 | - | - | - |
| examples/entry_none_result.velo | vm | ok | 4.1 us | 15.0 us | 15.0 us | 0 | - | - | - |
| examples/entry_none_result.velo | native | ok | 3.3 us | 3.3 us | 3.3 us | 0 | - | - | - |
| examples/enum_main.velo | vm | ok | 2.0 us | 10.7 us | 10.7 us | 0 | - | - | - |
| examples/enum_main.velo | native | ok | 130 ns | 130 ns | 130 ns | 0 | - | - | - |
| examples/enums.velo | vm | ok | 4.1 us | 10.1 us | 10.1 us | 0 | - | - | - |
| examples/enums.velo | native | ok | 140 ns | 140 ns | 140 ns | 0 | - | - | - |
| examples/errors.velo | vm | ok | 4.1 us | 20.7 us | 20.7 us | 0 | - | - | - |
| examples/errors.velo | native | ok | 4.4 us | 4.4 us | 4.4 us | 0 | - | - | - |
| examples/escape_join.velo | vm | ok | 8.2 us | 11.8 us | 11.8 us | 0 | 1.0 us | 8.3 us | 8.3 us |
| examples/escape_join.velo | native | ok | 1.0 us | 6.1 us | 6.1 us | 0 | 512 ns | 2.8 us | 2.8 us |
| examples/expr_tree.velo | vm | ok | 4.1 us | 19.0 us | 19.0 us | 0 | - | - | - |
| examples/expr_tree.velo | native | ok | 1.7 us | 1.7 us | 1.7 us | 0 | - | - | - |
| examples/extern_bool.velo | vm | ok | 8.2 us | 30.9 us | 30.9 us | 0 | - | - | - |
| examples/extern_bool.velo | native | ok | 6.0 us | 6.0 us | 6.0 us | 0 | - | - | - |
| examples/extern_out.velo | vm | ok | 4.1 us | 26.4 us | 26.4 us | 0 | - | - | - |
| examples/extern_out.velo | native | ok | 3.7 us | 3.7 us | 3.7 us | 0 | - | - | - |
| examples/extern_view.velo | vm | ok | 4.1 us | 25.4 us | 25.4 us | 0 | - | - | - |
| examples/extern_view.velo | native | ok | 5.5 us | 5.5 us | 5.5 us | 0 | - | - | - |
| examples/fallible_generator.velo | vm | ok | 4.1 us | 26.5 us | 26.5 us | 0 | - | - | - |
| examples/fallible_generator.velo | native | ok | 3.1 us | 3.1 us | 3.1 us | 0 | - | - | - |
| examples/fallible_tuple.velo | vm | ok | 4.1 us | 18.3 us | 18.3 us | 0 | 256 ns | 1.4 us | 1.4 us |
| examples/fallible_tuple.velo | native | ok | 2.0 us | 5.8 us | 5.8 us | 0 | 256 ns | 2.4 us | 2.4 us |
| examples/fanout.velo | vm | ok | 512 ns | 19.4 us | 19.4 us | 0 | 128 ns | 1.2 us | 1.2 us |
| examples/fanout.velo | native | ok | 256 ns | 4.6 us | 4.6 us | 0 | 128 ns | 1.8 us | 1.8 us |
| examples/fanout_list.velo | vm | ok | 1.0 us | 12.8 us | 12.8 us | 0 | 128 ns | 1.2 us | 1.2 us |
| examples/fanout_list.velo | native | ok | 512 ns | 3.3 us | 3.3 us | 0 | 128 ns | 720 ns | 720 ns |
| examples/field_defaults.velo | vm | ok | 4.1 us | 14.4 us | 14.4 us | 0 | - | - | - |
| examples/field_defaults.velo | native | ok | 1.2 us | 1.2 us | 1.2 us | 0 | - | - | - |
| examples/flags_enum.velo | vm | ok | 4.1 us | 12.4 us | 12.4 us | 0 | - | - | - |
| examples/flags_enum.velo | native | ok | 200 ns | 200 ns | 200 ns | 0 | - | - | - |
| examples/function_value_tables.velo | vm | ok | 4.1 us | 33.6 us | 33.6 us | 0 | - | - | - |
| examples/function_value_tables.velo | native | ok | 11.3 us | 11.3 us | 11.3 us | 0 | - | - | - |
| examples/functions.velo | vm | ok | 4.1 us | 15.3 us | 15.3 us | 0 | - | - | - |
| examples/functions.velo | native | ok | 660 ns | 660 ns | 660 ns | 0 | - | - | - |
| examples/gather_sum.velo | vm | ok | 512 ns | 13.3 us | 13.3 us | 0 | 128 ns | 1.2 us | 1.2 us |
| examples/gather_sum.velo | native | ok | 256 ns | 3.4 us | 3.4 us | 0 | 128 ns | 870 ns | 870 ns |
| examples/generator_tasks.velo | vm | ok | 2.0 us | 23.0 us | 23.0 us | 0 | - | - | - |
| examples/generator_tasks.velo | native | ok | 3.2 us | 3.2 us | 3.2 us | 0 | - | - | - |
| examples/generic_struct_cross.velo | vm | ok | 4.1 us | 17.3 us | 17.3 us | 0 | 1.3 us | 1.3 us | 1.3 us |
| examples/generic_struct_cross.velo | native | ok | 4.1 us | 8.2 us | 8.2 us | 0 | 512 ns | 2.4 us | 2.4 us |
| examples/generic_struct_graph_cross.velo | vm | ok | 4.1 us | 18.2 us | 18.2 us | 0 | 1.0 us | 1.3 us | 1.3 us |
| examples/generic_struct_graph_cross.velo | native | ok | 512 ns | 6.5 us | 6.5 us | 0 | 512 ns | 1.3 us | 1.3 us |
| examples/generics.velo | vm | ok | 4.1 us | 14.2 us | 14.2 us | 0 | - | - | - |
| examples/generics.velo | native | ok | 1.4 us | 1.4 us | 1.4 us | 0 | - | - | - |
| examples/grad_descent.velo | vm | ok | 8.2 us | 273.9 us | 273.9 us | 0 | - | - | - |
| examples/grad_descent.velo | native | ok | 147.4 us | 147.4 us | 147.4 us | 0 | - | - | - |
| examples/inline_await.velo | vm | ok | 512 ns | 15.5 us | 15.5 us | 0 | 128 ns | 1.1 us | 1.1 us |
| examples/inline_await.velo | native | ok | 256 ns | 4.4 us | 4.4 us | 0 | 128 ns | 1.8 us | 1.8 us |
| examples/lambda_in_async.velo | vm | ok | 8.2 us | 12.8 us | 12.8 us | 0 | 1.0 us | 1.4 us | 1.4 us |
| examples/lambda_in_async.velo | native | ok | 512 ns | 4.7 us | 4.7 us | 0 | 1.0 us | 1.0 us | 1.0 us |
| examples/linked_list.velo | vm | ok | 2.0 us | 13.3 us | 13.3 us | 0 | - | - | - |
| examples/linked_list.velo | native | ok | 1.2 us | 1.2 us | 1.2 us | 0 | - | - | - |
| examples/list_of_sums.velo | vm | ok | 4.1 us | 21.2 us | 21.2 us | 0 | 1.0 us | 1.5 us | 1.5 us |
| examples/list_of_sums.velo | native | ok | 2.0 us | 7.4 us | 7.4 us | 0 | 512 ns | 1.3 us | 1.3 us |
| examples/list_str_compare.velo | vm | ok | 4.1 us | 16.8 us | 16.8 us | 0 | - | - | - |
| examples/list_str_compare.velo | native | ok | 2.6 us | 2.6 us | 2.6 us | 0 | - | - | - |
| examples/lists.velo | vm | ok | 4.1 us | 15.1 us | 15.1 us | 0 | - | - | - |
| examples/lists.velo | native | ok | 1.3 us | 1.3 us | 1.3 us | 0 | - | - | - |
| examples/macro_item.velo | vm | ok | 4.1 us | 14.6 us | 14.6 us | 0 | - | - | - |
| examples/macro_item.velo | native | ok | 4.7 us | 4.7 us | 4.7 us | 0 | - | - | - |
| examples/macro_procedural.velo | vm | ok | 8.2 us | 15.6 us | 15.6 us | 0 | - | - | - |
| examples/macro_procedural.velo | native | ok | 6.8 us | 6.8 us | 6.8 us | 0 | - | - | - |
| examples/macro_template.velo | vm | ok | 4.1 us | 21.0 us | 21.0 us | 0 | - | - | - |
| examples/macro_template.velo | native | ok | 6.6 us | 6.6 us | 6.6 us | 0 | - | - | - |
| examples/mandelbrot.velo | vm | ok | 2.0 us | 569.7 us | 569.7 us | 0 | - | - | - |
| examples/mandelbrot.velo | native | ok | 56.2 us | 56.2 us | 56.2 us | 0 | - | - | - |
| examples/match_captures.velo | vm | ok | 4.1 us | 15.8 us | 15.8 us | 0 | - | - | - |
| examples/match_captures.velo | native | ok | 2.2 us | 2.2 us | 2.2 us | 0 | - | - | - |
| examples/match_park.velo | vm | ok | 8.0 us | 8.0 us | 8.0 us | 0 | - | - | - |
| examples/match_park.velo | native | ok | 64 ns | 440 ns | 440 ns | 0 | - | - | - |
| examples/match_strings.velo | vm | ok | 2.0 us | 15.3 us | 15.3 us | 0 | - | - | - |
| examples/match_strings.velo | native | ok | 2.7 us | 2.7 us | 2.7 us | 0 | - | - | - |
| examples/math.velo | vm | ok | 4.1 us | 30.6 us | 30.6 us | 0 | - | - | - |
| examples/math.velo | native | ok | 6.6 us | 6.6 us | 6.6 us | 0 | - | - | - |
| examples/matmul.velo | vm | ok | 16.4 us | 64.9 us | 64.9 us | 0 | - | - | - |
| examples/matmul.velo | native | ok | 39.6 us | 39.6 us | 39.6 us | 0 | - | - | - |
| examples/mixed_native.velo | vm | ok | 4.1 us | 11.0 us | 11.0 us | 0 | - | - | - |
| examples/mixed_native.velo | native | ok | 256 ns | 1.8 us | 1.8 us | 0 | - | - | - |
| examples/model_roundtrip.velo | vm | ok | 4.1 us | 112.3 us | 112.3 us | 0 | - | - | - |
| examples/model_roundtrip.velo | native | ok | 89.2 us | 89.2 us | 89.2 us | 0 | - | - | - |
| examples/multi_generic_struct_cross.velo | vm | ok | 8.2 us | 14.9 us | 14.9 us | 0 | 1.0 us | 1.5 us | 1.5 us |
| examples/multi_generic_struct_cross.velo | native | ok | 2.0 us | 5.4 us | 5.4 us | 0 | 512 ns | 1.0 us | 1.0 us |
| examples/mutable_lists.velo | vm | ok | 4.1 us | 17.4 us | 17.4 us | 0 | - | - | - |
| examples/mutable_lists.velo | native | ok | 1.5 us | 1.5 us | 1.5 us | 0 | - | - | - |
| examples/named_loop_async.velo | vm | ok | 1.0 us | 14.6 us | 14.6 us | 0 | 128 ns | 1.1 us | 1.1 us |
| examples/named_loop_async.velo | native | ok | 1.0 us | 5.8 us | 5.8 us | 0 | 128 ns | 700 ns | 700 ns |
| examples/named_loop_sync.velo | vm | ok | 8.2 us | 87.2 us | 87.2 us | 0 | - | - | - |
| examples/named_loop_sync.velo | native | ok | 268.9 us | 268.9 us | 268.9 us | 0 | - | - | - |
| examples/nested_generic_box.velo | vm | ok | 2.0 us | 18.8 us | 18.8 us | 0 | - | - | - |
| examples/nested_generic_box.velo | native | ok | 5.2 us | 5.2 us | 5.2 us | 0 | - | - | - |
| examples/nested_generics.velo | vm | ok | 4.1 us | 21.6 us | 21.6 us | 0 | - | - | - |
| examples/nested_generics.velo | native | ok | 2.4 us | 2.4 us | 2.4 us | 0 | - | - | - |
| examples/nqueens.velo | vm | ok | 2.0 us | 2.6 ms | 2.6 ms | 0 | - | - | - |
| examples/nqueens.velo | native | ok | 512.1 us | 512.1 us | 512.1 us | 0 | - | - | - |
| examples/one_liners.velo | vm | ok | 2.0 us | 16.2 us | 16.2 us | 0 | - | - | - |
| examples/one_liners.velo | native | ok | 1.4 us | 1.4 us | 1.4 us | 0 | - | - | - |
| examples/operators.velo | vm | ok | 2.0 us | 11.2 us | 11.2 us | 0 | - | - | - |
| examples/operators.velo | native | ok | 450 ns | 450 ns | 450 ns | 0 | - | - | - |
| examples/parallel_for_capture.velo | vm | ok | 256 ns | 44.8 us | 44.8 us | 0 | 22.6 us | 22.6 us | 22.6 us |
| examples/parallel_for_capture.velo | native | ok | 64 ns | 4.8 us | 4.8 us | 0 | 4.1 us | 4.1 us | 4.1 us |
| examples/parallel_for_min.velo | vm | ok | 128 ns | 30.8 us | 30.8 us | 0 | 16.4 us | 22.5 us | 22.5 us |
| examples/parallel_for_min.velo | native | ok | 32 ns | 7.9 us | 7.9 us | 0 | 5.1 us | 5.1 us | 5.1 us |
| examples/parallel_for_nd.velo | vm | ok | 4.1 us | 18.2 us | 18.2 us | 0 | 8.2 us | 14.9 us | 14.9 us |
| examples/parallel_for_nd.velo | native | ok | 2.0 us | 6.8 us | 6.8 us | 0 | 4.1 us | 9.2 us | 9.2 us |
| examples/paths.velo | vm | ok | 8.2 us | 156.5 us | 156.5 us | 0 | - | - | - |
| examples/paths.velo | native | ok | 62.0 us | 62.0 us | 62.0 us | 0 | - | - | - |
| examples/pattern_matching.velo | vm | ok | 8.2 us | 22.5 us | 22.5 us | 0 | - | - | - |
| examples/pattern_matching.velo | native | ok | 2.2 us | 2.2 us | 2.2 us | 0 | - | - | - |
| examples/poll_loop.velo | vm | ok | 128 ns | 9.2 us | 9.2 us | 0 | - | - | - |
| examples/poll_loop.velo | native | ok | 128 ns | 400 ns | 400 ns | 0 | - | - | - |
| examples/print.velo | vm | ok | 4.1 us | 46.0 us | 46.0 us | 0 | - | - | - |
| examples/print.velo | native | ok | 18.7 us | 18.7 us | 18.7 us | 0 | - | - | - |
| examples/priority.velo | vm | ok | 1.0 us | 21.8 us | 21.8 us | 0 | 2.0 us | 29.3 us | 29.3 us |
| examples/priority.velo | native | ok | 1.0 us | 7.6 us | 7.6 us | 0 | 1.0 us | 21.1 us | 21.1 us |
| examples/protocol_await_result.velo | vm | ok | 8.2 us | 13.1 us | 13.1 us | 0 | 1.0 us | 1.2 us | 1.2 us |
| examples/protocol_await_result.velo | native | ok | 2.0 us | 4.6 us | 4.6 us | 0 | 512 ns | 1.4 us | 1.4 us |
| examples/protocol_in_async.velo | vm | ok | 8.2 us | 12.8 us | 12.8 us | 0 | 1.0 us | 1.1 us | 1.1 us |
| examples/protocol_in_async.velo | native | ok | 512 ns | 4.5 us | 4.5 us | 0 | 1.0 us | 1.0 us | 1.0 us |
| examples/protocol_list.velo | vm | ok | 2.0 us | 15.5 us | 15.5 us | 0 | - | - | - |
| examples/protocol_list.velo | native | ok | 2.6 us | 2.6 us | 2.6 us | 0 | - | - | - |
| examples/protocol_select.velo | vm | ok | 8.2 us | 14.8 us | 14.8 us | 0 | 1.5 us | 1.5 us | 1.5 us |
| examples/protocol_select.velo | native | ok | 2.0 us | 6.0 us | 6.0 us | 0 | 1.0 us | 1.2 us | 1.2 us |
| examples/protocol_spawn_arg.velo | vm | ok | 4.1 us | 17.9 us | 17.9 us | 0 | 1.0 us | 1.4 us | 1.4 us |
| examples/protocol_spawn_arg.velo | native | ok | 512 ns | 4.2 us | 4.2 us | 0 | 512 ns | 2.8 us | 2.8 us |
| examples/query_as_demo.velo | vm | ok | 4.1 us | 729.8 us | 729.8 us | 0 | - | - | - |
| examples/query_as_demo.velo | native | ok | 237.9 us | 237.9 us | 237.9 us | 0 | - | - | - |
| examples/random.velo | vm | ok | 4.1 us | 19.2 us | 19.2 us | 0 | - | - | - |
| examples/random.velo | native | ok | 2.9 us | 2.9 us | 2.9 us | 0 | - | - | - |
| examples/range.velo | vm | ok | 2.0 us | 14.0 us | 14.0 us | 0 | - | - | - |
| examples/range.velo | native | ok | 720 ns | 720 ns | 720 ns | 0 | - | - | - |
| examples/refine_narrow.velo | vm | ok | 4.1 us | 19.4 us | 19.4 us | 0 | - | - | - |
| examples/refine_narrow.velo | native | ok | 1.7 us | 1.7 us | 1.7 us | 0 | - | - | - |
| examples/refine_of.velo | vm | ok | 4.1 us | 20.6 us | 20.6 us | 0 | - | - | - |
| examples/refine_of.velo | native | ok | 1.9 us | 1.9 us | 1.9 us | 0 | - | - | - |
| examples/reflection.velo | vm | ok | 2.0 us | 17.8 us | 17.8 us | 0 | - | - | - |
| examples/reflection.velo | native | ok | 1.3 us | 1.3 us | 1.3 us | 0 | - | - | - |
| examples/regex.velo | vm | ok | 4.1 us | 45.0 us | 45.0 us | 0 | - | - | - |
| examples/regex.velo | native | ok | 18.2 us | 18.2 us | 18.2 us | 0 | - | - | - |
| examples/secrets.velo | vm | ok | 4.1 us | 112.0 us | 112.0 us | 0 | - | - | - |
| examples/secrets.velo | native | ok | 24.7 us | 24.7 us | 24.7 us | 0 | - | - | - |
| examples/select.velo | vm | ok | 4.1 us | 14.7 us | 14.7 us | 0 | 1.0 us | 3.4 us | 3.4 us |
| examples/select.velo | native | ok | 256 ns | 5.1 us | 5.1 us | 0 | 256 ns | 1.2 us | 1.2 us |
| examples/select_multi_byref.velo | vm | ok | 4.1 us | 15.3 us | 15.3 us | 0 | 1.0 us | 2.8 us | 2.8 us |
| examples/select_multi_byref.velo | native | ok | 4.1 us | 7.5 us | 7.5 us | 0 | 512 ns | 1.3 us | 1.3 us |
| examples/select_multi_byref_loop.velo | vm | ok | 2.0 us | 23.4 us | 23.4 us | 0 | 512 ns | 3.2 us | 3.2 us |
| examples/select_multi_byref_loop.velo | native | ok | 1.0 us | 5.4 us | 5.4 us | 0 | 256 ns | 1.4 us | 1.4 us |
| examples/select_typed_cases.velo | vm | ok | 2.0 us | 23.2 us | 23.2 us | 0 | 512 ns | 4.2 us | 4.2 us |
| examples/select_typed_cases.velo | native | ok | 1.0 us | 5.9 us | 5.9 us | 0 | 512 ns | 2.1 us | 2.1 us |
| examples/sets.velo | vm | ok | 4.1 us | 22.7 us | 22.7 us | 0 | - | - | - |
| examples/sets.velo | native | ok | 1.9 us | 1.9 us | 1.9 us | 0 | - | - | - |
| examples/shapes.velo | vm | ok | 2.0 us | 14.0 us | 14.0 us | 0 | - | - | - |
| examples/shapes.velo | native | ok | 1.3 us | 1.3 us | 1.3 us | 0 | - | - | - |
| examples/shared_counter.velo | vm | ok | 65.5 us | 88.6 us | 88.6 us | 0 | 256.2 us | 256.2 us | 256.2 us |
| examples/shared_counter.velo | native | ok | 32.8 us | 63.8 us | 63.8 us | 0 | 190.1 us | 190.1 us | 190.1 us |
| examples/sizeof.velo | vm | ok | 4.1 us | 12.1 us | 12.1 us | 0 | - | - | - |
| examples/sizeof.velo | native | ok | 950 ns | 950 ns | 950 ns | 0 | - | - | - |
| examples/sort.velo | vm | ok | 2.0 us | 36.5 us | 36.5 us | 0 | - | - | - |
| examples/sort.velo | native | ok | 9.1 us | 9.1 us | 9.1 us | 0 | - | - | - |
| examples/sql_parse_demo.velo | vm | ok | 4.1 us | 314.6 us | 314.6 us | 0 | - | - | - |
| examples/sql_parse_demo.velo | native | ok | 114.5 us | 114.5 us | 114.5 us | 0 | - | - | - |
| examples/sqlite3.velo | vm | ok | 8.2 us | 311.9 us | 311.9 us | 0 | - | - | - |
| examples/sqlite3.velo | native | ok | 197.0 us | 197.0 us | 197.0 us | 0 | - | - | - |
| examples/str_comprehensions.velo | vm | ok | 4.1 us | 23.7 us | 23.7 us | 0 | - | - | - |
| examples/str_comprehensions.velo | native | ok | 5.6 us | 5.6 us | 5.6 us | 0 | - | - | - |
| examples/str_enum.velo | vm | ok | 4.1 us | 20.3 us | 20.3 us | 0 | - | - | - |
| examples/str_enum.velo | native | ok | 4.8 us | 4.8 us | 4.8 us | 0 | - | - | - |
| examples/string_methods.velo | vm | ok | 2.0 us | 15.3 us | 15.3 us | 0 | - | - | - |
| examples/string_methods.velo | native | ok | 2.4 us | 2.4 us | 2.4 us | 0 | - | - | - |
| examples/strings.velo | vm | ok | 2.0 us | 15.4 us | 15.4 us | 0 | - | - | - |
| examples/strings.velo | native | ok | 3.5 us | 3.5 us | 3.5 us | 0 | - | - | - |
| examples/struct_invariant.velo | vm | ok | 4.1 us | 25.0 us | 25.0 us | 0 | - | - | - |
| examples/struct_invariant.velo | native | ok | 6.4 us | 6.4 us | 6.4 us | 0 | - | - | - |
| examples/structs.velo | vm | ok | 4.1 us | 21.7 us | 21.7 us | 0 | - | - | - |
| examples/structs.velo | native | ok | 5.2 us | 5.2 us | 5.2 us | 0 | - | - | - |
| examples/sum_await_result.velo | vm | ok | 8.2 us | 13.5 us | 13.5 us | 0 | 1.0 us | 1.5 us | 1.5 us |
| examples/sum_await_result.velo | native | ok | 2.0 us | 4.8 us | 4.8 us | 0 | 512 ns | 1.1 us | 1.1 us |
| examples/sum_in_async.velo | vm | ok | 8.2 us | 15.3 us | 15.3 us | 0 | 1.4 us | 1.4 us | 1.4 us |
| examples/sum_in_async.velo | native | ok | 512 ns | 6.2 us | 6.2 us | 0 | 512 ns | 1.1 us | 1.1 us |
| examples/sum_select.velo | vm | ok | 8.2 us | 14.1 us | 14.1 us | 0 | 1.4 us | 1.4 us | 1.4 us |
| examples/sum_select.velo | native | ok | 4.1 us | 6.4 us | 6.4 us | 0 | 1.0 us | 2.6 us | 2.6 us |
| examples/sum_spawn_arg.velo | vm | ok | 4.1 us | 23.4 us | 23.4 us | 0 | 4.1 us | 9.5 us | 9.5 us |
| examples/sum_spawn_arg.velo | native | ok | 512 ns | 6.9 us | 6.9 us | 0 | 1.5 us | 1.5 us | 1.5 us |
| examples/sys.velo | vm | ok | 4.1 us | 22.1 us | 22.1 us | 0 | - | - | - |
| examples/sys.velo | native | ok | 2.9 us | 2.9 us | 2.9 us | 0 | - | - | - |
| examples/task_result.velo | vm | ok | 4.1 us | 12.3 us | 12.3 us | 0 | 1.0 us | 1.4 us | 1.4 us |
| examples/task_result.velo | native | ok | 5.6 us | 5.6 us | 5.6 us | 0 | 512 ns | 1.2 us | 1.2 us |
| examples/tensor_kernels.velo | vm | ok | 4.1 us | 72.5 us | 72.5 us | 0 | - | - | - |
| examples/tensor_kernels.velo | native | ok | 50.1 us | 50.1 us | 50.1 us | 0 | - | - | - |
| examples/tensor_views.velo | vm | ok | 4.1 us | 29.1 us | 29.1 us | 0 | - | - | - |
| examples/tensor_views.velo | native | ok | 9.5 us | 9.5 us | 9.5 us | 0 | - | - | - |
| examples/term_progress.velo | vm | ok | 2.0 us | 35.8 us | 35.8 us | 0 | - | - | - |
| examples/term_progress.velo | native | ok | 8.2 us | 14.8 us | 14.8 us | 0 | - | - | - |
| examples/text_scan.velo | vm | ok | 4.1 us | 15.5 us | 15.5 us | 0 | - | - | - |
| examples/text_scan.velo | native | ok | 3.3 us | 3.3 us | 3.3 us | 0 | - | - | - |
| examples/traffic_light.velo | vm | ok | 6.7 us | 6.7 us | 6.7 us | 0 | - | - | - |
| examples/traffic_light.velo | native | ok | 64 ns | 790 ns | 790 ns | 0 | - | - | - |
| examples/tuples.velo | vm | ok | 2.0 us | 16.5 us | 16.5 us | 0 | - | - | - |
| examples/tuples.velo | native | ok | 2.4 us | 2.4 us | 2.4 us | 0 | - | - | - |
| examples/types.velo | vm | ok | 4.1 us | 14.9 us | 14.9 us | 0 | - | - | - |
| examples/types.velo | native | ok | 1.7 us | 1.7 us | 1.7 us | 0 | - | - | - |
| examples/valuetask_in_async.velo | vm | ok | 8.2 us | 18.3 us | 18.3 us | 0 | 1.0 us | 1.6 us | 1.6 us |
| examples/valuetask_in_async.velo | native | ok | 512 ns | 4.4 us | 4.4 us | 0 | 1.0 us | 1.1 us | 1.1 us |
| examples/varargs.velo | vm | ok | 4.1 us | 23.2 us | 23.2 us | 0 | - | - | - |
| examples/varargs.velo | native | ok | 7.4 us | 7.4 us | 7.4 us | 0 | - | - | - |
| examples/write_file.velo | vm | ok | 2.0 us | 49.3 us | 49.3 us | 0 | - | - | - |
| examples/write_file.velo | native | ok | 56.6 us | 56.6 us | 56.6 us | 0 | - | - | - |
| tests/rss/call_scope_loop.velo | vm | ok | 4.1 us | 413.6 ms | 413.6 ms | 1 | - | - | - |
| tests/rss/call_scope_loop.velo | native | ok | 301.2 ms | 301.2 ms | 301.2 ms | 1 | - | - | - |
| tests/rss/carried_field.velo | vm | ok | 2.0 us | 152.9 ms | 152.9 ms | 1 | - | - | - |
| tests/rss/carried_field.velo | native | ok | 94.5 ms | 94.5 ms | 94.5 ms | 1 | - | - | - |
| tests/rss/carry_64k.velo | vm | ok | 4.1 us | 356.6 ms | 356.6 ms | 1 | - | - | - |
| tests/rss/carry_64k.velo | native | ok | 157.6 ms | 157.6 ms | 157.6 ms | 1 | - | - | - |
| tests/rss/carry_inner_kept.velo | vm | ok | 4.1 us | 3.7 ms | 3.7 ms | 0 | - | - | - |
| tests/rss/carry_inner_kept.velo | native | ok | 1.2 ms | 1.2 ms | 1.2 ms | 0 | - | - | - |
| tests/rss/coop_for_fstring_loop.velo | vm | ok | 131.1 us | 209.8 us | 209.8 us | 0 | - | - | - |
| tests/rss/coop_for_fstring_loop.velo | native | ok | 131.1 us | 136.4 us | 136.4 us | 0 | - | - | - |
| tests/rss/cycle_widen_trees.velo | vm | ok | 2.0 us | 330.9 ms | 330.9 ms | 1 | - | - | - |
| tests/rss/cycle_widen_trees.velo | native | ok | 48.1 ms | 48.1 ms | 48.1 ms | 0 | - | - | - |
| tests/rss/dict_cell_loop.velo | vm | ok | 4.1 us | 422.0 ms | 422.0 ms | 1 | - | - | - |
| tests/rss/dict_cell_loop.velo | native | ok | 223.2 ms | 223.2 ms | 223.2 ms | 1 | - | - | - |
| tests/rss/dunder_unrelated_loop.velo | vm | ok | 2.0 us | 230.8 ms | 230.8 ms | 1 | - | - | - |
| tests/rss/dunder_unrelated_loop.velo | native | ok | 160.6 ms | 160.6 ms | 160.6 ms | 1 | - | - | - |
| tests/rss/exit_edge_loop.velo | vm | ok | 8.2 us | 300.0 ms | 300.0 ms | 1 | - | - | - |
| tests/rss/exit_edge_loop.velo | native | ok | 225.3 ms | 225.3 ms | 225.3 ms | 1 | - | - | - |
| tests/rss/extern_borrow_loop.velo | vm | ok | 2.0 us | 469.3 ms | 469.3 ms | 1 | - | - | - |
| tests/rss/extern_borrow_loop.velo | native | ok | 311.6 ms | 311.6 ms | 311.6 ms | 1 | - | - | - |
| tests/rss/fan_out.velo | vm | ok | 128 ns | 512 ns | 84.6 ms | 1 | 4.2 ms | 84.7 ms | 84.7 ms |
| tests/rss/fan_out.velo | native | ok | 64 ns | 64 ns | 1.4 ms | 0 | 1.0 ms | 1.4 ms | 1.4 ms |
| tests/rss/frame_depth.velo | vm | ok | 2.0 us | 640.3 ms | 640.3 ms | 1 | - | - | - |
| tests/rss/frame_depth.velo | native | crashed11 | - | - | - | 0 | - | - | - |
| tests/rss/gen_body_loop.velo | vm | ok | 4.1 us | 109.2 ms | 109.2 ms | 1 | - | - | - |
| tests/rss/gen_body_loop.velo | native | ok | 83.3 ms | 83.3 ms | 83.3 ms | 1 | - | - | - |
| tests/rss/gen_fallible_pull.velo | vm | ok | 2.0 us | 117.0 ms | 117.0 ms | 1 | - | - | - |
| tests/rss/gen_fallible_pull.velo | native | ok | 76.9 ms | 76.9 ms | 76.9 ms | 1 | - | - | - |
| tests/rss/gen_instance_break.velo | vm | ok | 4.1 us | 53.7 ms | 53.7 ms | 1 | - | - | - |
| tests/rss/gen_instance_break.velo | native | ok | 31.6 ms | 31.6 ms | 31.6 ms | 0 | - | - | - |
| tests/rss/gen_instance_only.velo | vm | ok | 2.0 us | 40.3 ms | 40.3 ms | 0 | - | - | - |
| tests/rss/gen_instance_only.velo | native | ok | 24.4 ms | 24.4 ms | 24.4 ms | 0 | - | - | - |
| tests/rss/gen_instance_propagate.velo | vm | ok | 4.1 us | 43.1 ms | 43.1 ms | 0 | - | - | - |
| tests/rss/gen_instance_propagate.velo | native | ok | 19.3 ms | 19.3 ms | 19.3 ms | 0 | - | - | - |
| tests/rss/gen_instance_return.velo | vm | ok | 2.0 us | 36.8 ms | 36.8 ms | 0 | - | - | - |
| tests/rss/gen_instance_return.velo | native | ok | 19.2 ms | 19.2 ms | 19.2 ms | 0 | - | - | - |
| tests/rss/gen_instances.velo | vm | ok | 4.1 us | 39.4 ms | 39.4 ms | 0 | - | - | - |
| tests/rss/gen_instances.velo | native | ok | 23.1 ms | 23.1 ms | 23.1 ms | 0 | - | - | - |
| tests/rss/header_range_break_loop.velo | vm | ok | 4.1 us | 174.4 ms | 174.4 ms | 1 | - | - | - |
| tests/rss/header_range_break_loop.velo | native | ok | 85.9 ms | 85.9 ms | 85.9 ms | 1 | - | - | - |
| tests/rss/header_range_fail_loop.velo | vm | ok | 2.0 us | 153.5 ms | 153.5 ms | 1 | - | - | - |
| tests/rss/header_range_fail_loop.velo | native | ok | 47.4 ms | 47.4 ms | 47.4 ms | 0 | - | - | - |
| tests/rss/header_range_loop.velo | vm | ok | 4.1 us | 214.9 ms | 214.9 ms | 1 | - | - | - |
| tests/rss/header_range_loop.velo | native | ok | 117.2 ms | 117.2 ms | 117.2 ms | 1 | - | - | - |
| tests/rss/header_range_return_loop.velo | vm | ok | 4.1 us | 92.0 ms | 92.0 ms | 1 | - | - | - |
| tests/rss/header_range_return_loop.velo | native | ok | 32.7 ms | 32.7 ms | 32.7 ms | 0 | - | - | - |
| tests/rss/keyed_loop.velo | vm | ok | 4.1 us | 982.1 ms | 982.1 ms | 1 | - | - | - |
| tests/rss/keyed_loop.velo | native | ok | 714.9 ms | 714.9 ms | 714.9 ms | 1 | - | - | - |
| tests/rss/list_cell_append_1m.velo | vm | ok | 4.1 us | 98.8 ms | 98.8 ms | 1 | - | - | - |
| tests/rss/list_cell_append_1m.velo | native | ok | 14.9 ms | 14.9 ms | 14.9 ms | 0 | - | - | - |
| tests/rss/list_cell_replace_loop.velo | vm | ok | 2.0 us | 48.5 ms | 48.5 ms | 0 | - | - | - |
| tests/rss/list_cell_replace_loop.velo | native | ok | 14.6 ms | 14.6 ms | 14.6 ms | 0 | - | - | - |
| tests/rss/list_grow_turns.velo | vm | ok | 4.1 us | 150.9 ms | 150.9 ms | 1 | - | - | - |
| tests/rss/list_grow_turns.velo | native | ok | 9.3 ms | 9.3 ms | 9.3 ms | 0 | - | - | - |
| tests/rss/list_slice_loop.velo | vm | ok | 4.1 us | 70.0 ms | 70.0 ms | 1 | - | - | - |
| tests/rss/list_slice_loop.velo | native | ok | 68.2 ms | 68.2 ms | 68.2 ms | 1 | - | - | - |
| tests/rss/list_slots_1m.velo | vm | ok | 4.1 us | 546.7 ms | 546.7 ms | 1 | - | - | - |
| tests/rss/list_slots_1m.velo | native | ok | 34.3 ms | 34.3 ms | 34.3 ms | 0 | - | - | - |
| tests/rss/ll_accumulator.velo | vm | ok | 2.0 us | 94.1 ms | 94.1 ms | 1 | - | - | - |
| tests/rss/ll_accumulator.velo | native | ok | 89.6 ms | 89.6 ms | 89.6 ms | 1 | - | - | - |
| tests/rss/ll_accumulator_param.velo | vm | ok | 2.0 us | 12.5 ms | 12.5 ms | 0 | - | - | - |
| tests/rss/ll_accumulator_param.velo | native | ok | 5.9 ms | 5.9 ms | 5.9 ms | 0 | - | - | - |
| tests/rss/ll_call_fall_off.velo | vm | ok | 4.1 us | 651.3 ms | 651.3 ms | 1 | - | - | - |
| tests/rss/ll_call_fall_off.velo | native | ok | 592.1 ms | 592.1 ms | 592.1 ms | 1 | - | - | - |
| tests/rss/ll_call_list.velo | vm | ok | 2.0 us | 133.8 ms | 133.8 ms | 1 | - | - | - |
| tests/rss/ll_call_list.velo | native | ok | 131.4 ms | 131.4 ms | 131.4 ms | 1 | - | - | - |
| tests/rss/ll_call_scope.velo | vm | ok | 2.0 us | 647.8 ms | 647.8 ms | 1 | - | - | - |
| tests/rss/ll_call_scope.velo | native | ok | 604.0 ms | 604.0 ms | 604.0 ms | 1 | - | - | - |
| tests/rss/ll_dict_str_keys.velo | vm | ok | 4.1 us | 118.3 ms | 118.3 ms | 1 | - | - | - |
| tests/rss/ll_dict_str_keys.velo | native | ok | 99.6 ms | 99.6 ms | 99.6 ms | 1 | - | - | - |
| tests/rss/ll_index_ring.velo | vm | ok | 2.0 us | 80.5 ms | 80.5 ms | 1 | - | - | - |
| tests/rss/ll_index_ring.velo | native | ok | 75.4 ms | 75.4 ms | 75.4 ms | 1 | - | - | - |
| tests/rss/ll_list_append.velo | vm | ok | 4.1 us | 161.8 ms | 161.8 ms | 1 | - | - | - |
| tests/rss/ll_list_append.velo | native | ok | 131.9 ms | 131.9 ms | 131.9 ms | 1 | - | - | - |
| tests/rss/ll_param_list.velo | vm | ok | 4.1 us | 135.9 ms | 135.9 ms | 1 | - | - | - |
| tests/rss/ll_param_list.velo | native | ok | 136.9 ms | 136.9 ms | 136.9 ms | 1 | - | - | - |
| tests/rss/ll_set_add.velo | vm | ok | 4.1 us | 139.3 ms | 139.3 ms | 1 | - | - | - |
| tests/rss/ll_set_add.velo | native | ok | 109.3 ms | 109.3 ms | 109.3 ms | 1 | - | - | - |
| tests/rss/nested_index_callee.velo | vm | ok | 4.1 us | 23.3 us | 23.3 us | 0 | - | - | - |
| tests/rss/nested_index_callee.velo | native | ok | 14.6 us | 14.6 us | 14.6 us | 0 | - | - | - |
| tests/rss/nested_inner_rewind.velo | vm | ok | 2.0 us | 167.1 ms | 167.1 ms | 1 | - | - | - |
| tests/rss/nested_inner_rewind.velo | native | ok | 149.8 ms | 149.8 ms | 149.8 ms | 1 | - | - | - |
| tests/rss/nested_str_calls.velo | vm | ok | 4.1 us | 25.9 us | 25.9 us | 0 | - | - | - |
| tests/rss/nested_str_calls.velo | native | ok | 6.3 us | 6.3 us | 6.3 us | 0 | - | - | - |
| tests/rss/recv_loop.velo | vm | ok | 32.8 us | 36.4 ms | 36.4 ms | 0 | 4.1 us | 9.5 ms | 9.5 ms |
| tests/rss/recv_loop.velo | native | ok | 8.4 ms | 25.9 ms | 25.9 ms | 0 | 2.0 us | 4.6 ms | 4.6 ms |
| tests/rss/select_loop.velo | vm | ok | 256 ns | 1.0 us | 23.9 us | 0 | 128 ns | 128 ns | 50.7 us |
| tests/rss/select_loop.velo | native | ok | 128 ns | 256 ns | 17.4 us | 0 | 128 ns | 128 ns | 18.4 us |
| tests/rss/self_call_loop.velo | vm | ok | 4.1 us | 308.4 ms | 308.4 ms | 1 | - | - | - |
| tests/rss/self_call_loop.velo | native | ok | 256.8 ms | 256.8 ms | 256.8 ms | 1 | - | - | - |
| tests/rss/shared_dict_str_keys.velo | vm | ok | 16.4 us | 262.1 us | 377.7 us | 0 | - | - | - |
| tests/rss/shared_dict_str_keys.velo | native | ok | 32.8 us | 262.1 us | 468.0 us | 0 | - | - | - |
| tests/rss/spawn_await_loop.velo | vm | ok | 256 ns | 1.0 us | 155.4 us | 0 | 128 ns | 128 ns | 35.3 us |
| tests/rss/spawn_await_loop.velo | native | ok | 128 ns | 256 ns | 21.9 us | 0 | 128 ns | 128 ns | 37.1 us |
| tests/rss/spawn_await_str_loop.velo | vm | ok | 512 ns | 1.0 us | 31.5 us | 0 | 128 ns | 128 ns | 88.7 us |
| tests/rss/spawn_await_str_loop.velo | native | ok | 256 ns | 512 ns | 26.1 us | 0 | 128 ns | 128 ns | 33.7 us |
| tests/rss/stdout_redirect_fds.velo | vm | ok | 8.2 us | 3.7 ms | 3.7 ms | 0 | - | - | - |
| tests/rss/stdout_redirect_fds.velo | native | ok | 2.9 ms | 2.9 ms | 2.9 ms | 0 | - | - | - |
| tests/rss/stdout_slot_loop.velo | vm | ok | 4.1 us | 201.0 ms | 201.0 ms | 1 | - | - | - |
| tests/rss/stdout_slot_loop.velo | native | ok | 166.8 ms | 166.8 ms | 166.8 ms | 1 | - | - | - |
| tests/rss/str_append_loop.velo | vm | ok | 4.1 us | 18.4 ms | 18.4 ms | 0 | - | - | - |
| tests/rss/str_append_loop.velo | native | ok | 7.3 ms | 7.3 ms | 7.3 ms | 0 | - | - | - |
| tests/rss/str_loop.velo | vm | ok | 4.1 us | 243.5 ms | 243.5 ms | 1 | - | - | - |
| tests/rss/str_loop.velo | native | ok | 199.5 ms | 199.5 ms | 199.5 ms | 1 | - | - | - |
| tests/rss/struct_cells_1m.velo | vm | ok | 4.1 us | 163.6 ms | 163.6 ms | 1 | - | - | - |
| tests/rss/struct_cells_1m.velo | native | ok | 30.5 ms | 30.5 ms | 30.5 ms | 0 | - | - | - |
| tests/rss/struct_chan_inflight_1m.velo | vm | ok | 32.8 us | 169.2 ms | 169.2 ms | 2 | 4.1 us | 169.3 ms | 169.3 ms |
| tests/rss/struct_chan_inflight_1m.velo | native | ok | 134.2 ms | 150.7 ms | 150.7 ms | 2 | 1.0 us | 150.7 ms | 150.7 ms |
| tests/rss/struct_slots_1m.velo | vm | ok | 4.1 us | 98.9 ms | 98.9 ms | 1 | - | - | - |
| tests/rss/struct_slots_1m.velo | native | ok | 13.5 ms | 13.5 ms | 13.5 ms | 0 | - | - | - |
| tests/rss/tuple_pairs.velo | vm | ok | 4.1 us | 32.0 ms | 32.0 ms | 0 | - | - | - |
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
- `examples/http_stats.velo`: network
- `examples/raw_socket.velo`: network
- `examples/read_input.velo`: stdin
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

#### Delta vs 0.1.2

Baseline: `latency-20261030T182155Z.tsv`. Cells are baseline -> current in ns (overruns: a count). A report, not a gate.

| Key | slice_p99_ns | slice_max_ns | overruns | wait_p99_ns |
|---|---|---|---|---|
| examples/ack.velo / vm | 69890 -> 68440 (-2.1%) | 69890 -> 68440 (-2.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/ack.velo / native | 5900 -> 5450 (-7.6%) | 5900 -> 5450 (-7.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/align.velo / vm | 16630 -> 19490 (+17.2%) | 16630 -> 19490 (+17.2%) | 0 -> 0 (0.0%) | 1180 -> 1180 (+0.0%) |
| examples/align.velo / native | 4341 -> 6560 (+51.1%) | 4341 -> 6560 (+51.1%) | 0 -> 0 (0.0%) | 940 -> 2020 (+114.9%) |
| examples/arithmetic.velo / vm | 9490 -> 9930 (+4.6%) | 9490 -> 9930 (+4.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/arithmetic.velo / native | 290 -> 310 (+6.9%) | 290 -> 310 (+6.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/array.velo / vm | 36030 -> 39110 (+8.5%) | 36030 -> 39110 (+8.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/array.velo / native | 17130 -> 16840 (-1.7%) | 17130 -> 16840 (-1.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/array_cross_container.velo / vm | 24681 -> 27101 (+9.8%) | 24681 -> 27101 (+9.8%) | 0 -> 0 (0.0%) | 1300 -> 2650 (+103.8%) |
| examples/array_cross_container.velo / native | 8170 -> 5800 (-29.0%) | 8170 -> 5800 (-29.0%) | 0 -> 0 (0.0%) | 3800 -> 2730 (-28.2%) |
| examples/array_cross_region.velo / vm | 27670 -> 19130 (-30.9%) | 27670 -> 19130 (-30.9%) | 0 -> 0 (0.0%) | 1140 -> 1210 (+6.1%) |
| examples/array_cross_region.velo / native | 6070 -> 10820 (+78.3%) | 6070 -> 10820 (+78.3%) | 0 -> 0 (0.0%) | 640 -> 1250 (+95.3%) |
| examples/array_iteration.velo / vm | 25150 -> 26740 (+6.3%) | 25150 -> 26740 (+6.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/array_iteration.velo / native | 15020 -> 14080 (-6.3%) | 15020 -> 14080 (-6.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_await_loop.velo / vm | 8192 -> 8192 (+0.0%) | 17030 -> 16630 (-2.3%) | 0 -> 0 (0.0%) | 1024 -> 1024 (+0.0%) |
| examples/async_await_loop.velo / native | 1024 -> 2048 (+100.0%) | 2500 -> 5761 (+130.4%) | 0 -> 0 (0.0%) | 930 -> 1024 (+10.1%) |
| examples/async_await_reread.velo / vm | 12050 -> 11490 (-4.6%) | 12050 -> 11490 (-4.6%) | 0 -> 0 (0.0%) | 1160 -> 1210 (+4.3%) |
| examples/async_await_reread.velo / native | 2590 -> 2560 (-1.2%) | 2590 -> 2560 (-1.2%) | 0 -> 0 (0.0%) | 860 -> 990 (+15.1%) |
| examples/async_await_scalar.velo / vm | 16130 -> 13090 (-18.8%) | 16130 -> 13090 (-18.8%) | 0 -> 0 (0.0%) | 2680 -> 1060 (-60.4%) |
| examples/async_await_scalar.velo / native | 3490 -> 5950 (+70.5%) | 3490 -> 5950 (+70.5%) | 0 -> 0 (0.0%) | 840 -> 1140 (+35.7%) |
| examples/async_await_string.velo / vm | 13000 -> 11480 (-11.7%) | 13000 -> 11480 (-11.7%) | 0 -> 0 (0.0%) | 1060 -> 1370 (+29.2%) |
| examples/async_await_string.velo / native | 4090 -> 5000 (+22.2%) | 4090 -> 5000 (+22.2%) | 0 -> 0 (0.0%) | 1060 -> 1100 (+3.8%) |
| examples/async_bare_container.velo / vm | 21770 -> 23940 (+10.0%) | 21770 -> 23940 (+10.0%) | 0 -> 0 (0.0%) | 1360 -> 1240 (-8.8%) |
| examples/async_bare_container.velo / native | 7230 -> 9270 (+28.2%) | 7230 -> 9270 (+28.2%) | 0 -> 0 (0.0%) | 1720 -> 3180 (+84.9%) |
| examples/async_bare_list.velo / vm | 16830 -> 16330 (-3.0%) | 16830 -> 16330 (-3.0%) | 0 -> 0 (0.0%) | 990 -> 1210 (+22.2%) |
| examples/async_bare_list.velo / native | 3580 -> 7350 (+105.3%) | 3580 -> 7350 (+105.3%) | 0 -> 0 (0.0%) | 1350 -> 1250 (-7.4%) |
| examples/async_bare_struct_containers.velo / vm | 16410 -> 17690 (+7.8%) | 16410 -> 17690 (+7.8%) | 0 -> 0 (0.0%) | 2590 -> 1310 (-49.4%) |
| examples/async_bare_struct_containers.velo / native | 6190 -> 12340 (+99.4%) | 6190 -> 12340 (+99.4%) | 0 -> 0 (0.0%) | 900 -> 8440 (+837.8%) |
| examples/async_file.velo / vm | 37860 -> 42730 (+12.9%) | 37860 -> 42730 (+12.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_file.velo / native | 41260 -> 46560 (+12.8%) | 41260 -> 46560 (+12.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_grandchild_byref_arg.velo / vm | 21910 -> 19320 (-11.8%) | 21910 -> 19320 (-11.8%) | 0 -> 0 (0.0%) | 2990 -> 2910 (-2.7%) |
| examples/async_grandchild_byref_arg.velo / native | 5060 -> 3960 (-21.7%) | 5060 -> 3960 (-21.7%) | 0 -> 0 (0.0%) | 1100 -> 1350 (+22.7%) |
| examples/async_grandchildren.velo / vm | 12401 -> 11640 (-6.1%) | 12401 -> 11640 (-6.1%) | 0 -> 0 (0.0%) | 1070 -> 1300 (+21.5%) |
| examples/async_grandchildren.velo / native | 4190 -> 3160 (-24.6%) | 4190 -> 3160 (-24.6%) | 0 -> 0 (0.0%) | 1110 -> 1630 (+46.8%) |
| examples/async_guard.velo / vm | 7860 -> 8350 (+6.2%) | 7860 -> 8350 (+6.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_guard.velo / native | 1070 -> 1620 (+51.4%) | 1070 -> 1620 (+51.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_match_collection.velo / vm | 8880 -> 7440 (-16.2%) | 8880 -> 7440 (-16.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_match_collection.velo / native | 1160 -> 2350 (+102.6%) | 1160 -> 2350 (+102.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_math.velo / vm | 8110 -> 8200 (+1.1%) | 8110 -> 8200 (+1.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_math.velo / native | 2870 -> 3770 (+31.4%) | 2870 -> 3770 (+31.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_method.velo / vm | 9390 -> 11610 (+23.6%) | 9390 -> 11610 (+23.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_method.velo / native | 6380 -> 6310 (-1.1%) | 6380 -> 6310 (-1.1%) | 0 -> 0 (0.0%) | 820 -> 1030 (+25.6%) |
| examples/async_nested_domains.velo / vm | 18400 -> 17530 (-4.7%) | 18400 -> 17530 (-4.7%) | 0 -> 0 (0.0%) | 8220 -> 9820 (+19.5%) |
| examples/async_nested_domains.velo / native | 4260 -> 3640 (-14.6%) | 4260 -> 3640 (-14.6%) | 0 -> 0 (0.0%) | 2530 -> 2290 (-9.5%) |
| examples/async_range.velo / vm | 7130 -> 10130 (+42.1%) | 7130 -> 10130 (+42.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_range.velo / native | 780 -> 460 (-41.0%) | 780 -> 460 (-41.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_struct.velo / vm | 8690 -> 7970 (-8.3%) | 8690 -> 7970 (-8.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_struct.velo / native | 890 -> 3580 (+302.2%) | 890 -> 3580 (+302.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_struct_boundary.velo / vm | 17740 -> 15050 (-15.2%) | 17740 -> 15050 (-15.2%) | 0 -> 0 (0.0%) | 1050 -> 1570 (+49.5%) |
| examples/async_struct_boundary.velo / native | 3200 -> 6580 (+105.6%) | 3200 -> 6580 (+105.6%) | 0 -> 0 (0.0%) | 730 -> 1200 (+64.4%) |
| examples/async_struct_container.velo / vm | 16360 -> 13600 (-16.9%) | 16360 -> 13600 (-16.9%) | 0 -> 0 (0.0%) | 1110 -> 1340 (+20.7%) |
| examples/async_struct_container.velo / native | 7290 -> 7110 (-2.5%) | 7290 -> 7110 (-2.5%) | 0 -> 0 (0.0%) | 1100 -> 1430 (+30.0%) |
| examples/async_struct_dict.velo / vm | 25690 -> 22240 (-13.4%) | 25690 -> 22240 (-13.4%) | 0 -> 0 (0.0%) | 2710 -> 2350 (-13.3%) |
| examples/async_struct_dict.velo / native | 5700 -> 9540 (+67.4%) | 5700 -> 9540 (+67.4%) | 0 -> 0 (0.0%) | 1060 -> 1020 (-3.8%) |
| examples/async_struct_graph.velo / vm | 18600 -> 18331 (-1.4%) | 18600 -> 18331 (-1.4%) | 0 -> 0 (0.0%) | 1030 -> 1180 (+14.6%) |
| examples/async_struct_graph.velo / native | 5460 -> 9030 (+65.4%) | 5460 -> 9030 (+65.4%) | 0 -> 0 (0.0%) | 720 -> 1220 (+69.4%) |
| examples/async_struct_list.velo / vm | 13070 -> 13200 (+1.0%) | 13070 -> 13200 (+1.0%) | 0 -> 0 (0.0%) | 1350 -> 1470 (+8.9%) |
| examples/async_struct_list.velo / native | 2730 -> 5220 (+91.2%) | 2730 -> 5220 (+91.2%) | 0 -> 0 (0.0%) | 900 -> 1320 (+46.7%) |
| examples/async_struct_str.velo / vm | 19720 -> 16360 (-17.0%) | 19720 -> 16360 (-17.0%) | 0 -> 0 (0.0%) | 1100 -> 1350 (+22.7%) |
| examples/async_struct_str.velo / native | 7330 -> 6470 (-11.7%) | 7330 -> 6470 (-11.7%) | 0 -> 0 (0.0%) | 1400 -> 1040 (-25.7%) |
| examples/async_struct_tree.velo / vm | 20440 -> 18270 (-10.6%) | 20440 -> 18270 (-10.6%) | 0 -> 0 (0.0%) | 1020 -> 1660 (+62.7%) |
| examples/async_struct_tree.velo / native | 7360 -> 8281 (+12.5%) | 7360 -> 8281 (+12.5%) | 0 -> 0 (0.0%) | 1090 -> 1030 (-5.5%) |
| examples/async_tally.velo / vm | 9590 -> 9820 (+2.4%) | 9590 -> 9820 (+2.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/async_tally.velo / native | 1370 -> 3190 (+132.8%) | 1370 -> 3190 (+132.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/autograd_basic.velo / vm | 23460 -> 27620 (+17.7%) | 23460 -> 27620 (+17.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/autograd_basic.velo / native | 12950 -> 12070 (-6.8%) | 12950 -> 12070 (-6.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/axis_reductions.velo / vm | 48030 -> 44800 (-6.7%) | 48030 -> 44800 (-6.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/axis_reductions.velo / native | 26540 -> 27700 (+4.4%) | 26540 -> 27700 (+4.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/binary_trees.velo / vm | 65040 -> 73890 (+13.6%) | 65040 -> 73890 (+13.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/binary_trees.velo / native | 10250 -> 9890 (-3.5%) | 10250 -> 9890 (-3.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/bits.velo / vm | 25440 -> 24770 (-2.6%) | 25440 -> 24770 (-2.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/bits.velo / native | 8340 -> 8090 (-3.0%) | 8340 -> 8090 (-3.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/booleans.velo / vm | 9430 -> 10050 (+6.6%) | 9430 -> 10050 (+6.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/booleans.velo / native | 250 -> 350 (+40.0%) | 250 -> 350 (+40.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/bubblesort.velo / vm | 83410 -> 78180 (-6.3%) | 83410 -> 78180 (-6.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/bubblesort.velo / native | 17660 -> 17350 (-1.8%) | 17660 -> 17350 (-1.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/bytes_basics.velo / vm | 20050 -> 23870 (+19.1%) | 20050 -> 23870 (+19.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/bytes_basics.velo / native | 6950 -> 14780 (+112.7%) | 6950 -> 14780 (+112.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/calc_flat.velo / vm | new | new | new | new |
| examples/calc_flat.velo / native | new | new | new | new |
| examples/chan_bounded.velo / vm | 16510 -> 16060 (-2.7%) | 16510 -> 16060 (-2.7%) | 0 -> 0 (0.0%) | 4010 -> 4430 (+10.5%) |
| examples/chan_bounded.velo / native | 3000 -> 3210 (+7.0%) | 3000 -> 3210 (+7.0%) | 0 -> 0 (0.0%) | 1090 -> 1150 (+5.5%) |
| examples/chan_close.velo / vm | 14890 -> 15190 (+2.0%) | 14890 -> 15190 (+2.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/chan_close.velo / native | 920 -> 1560 (+69.6%) | 920 -> 1560 (+69.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/chan_domain_match.velo / vm | 13671 -> 16740 (+22.4%) | 13671 -> 16740 (+22.4%) | 0 -> 0 (0.0%) | 1470 -> 1650 (+12.2%) |
| examples/chan_domain_match.velo / native | 4650 -> 6530 (+40.4%) | 4650 -> 6530 (+40.4%) | 0 -> 0 (0.0%) | 950 -> 2040 (+114.7%) |
| examples/chan_forwarder.velo / vm | 15420 -> 16460 (+6.7%) | 15420 -> 16460 (+6.7%) | 0 -> 0 (0.0%) | 10580 -> 12390 (+17.1%) |
| examples/chan_forwarder.velo / native | 3740 -> 5530 (+47.9%) | 3740 -> 5530 (+47.9%) | 0 -> 0 (0.0%) | 3270 -> 4940 (+51.1%) |
| examples/chan_owner_backpressure.velo / vm | 20070 -> 17080 (-14.9%) | 20070 -> 17080 (-14.9%) | 0 -> 0 (0.0%) | 4850 -> 4700 (-3.1%) |
| examples/chan_owner_backpressure.velo / native | 3430 -> 3500 (+2.0%) | 3430 -> 3500 (+2.0%) | 0 -> 0 (0.0%) | 1090 -> 2350 (+115.6%) |
| examples/chan_owner_feeds.velo / vm | 17570 -> 14891 (-15.2%) | 17570 -> 14891 (-15.2%) | 0 -> 0 (0.0%) | 3270 -> 2480 (-24.2%) |
| examples/chan_owner_feeds.velo / native | 2980 -> 5070 (+70.1%) | 2980 -> 5070 (+70.1%) | 0 -> 0 (0.0%) | 810 -> 2190 (+170.4%) |
| examples/chan_owner_recv.velo / vm | 17760 -> 14640 (-17.6%) | 17760 -> 14640 (-17.6%) | 0 -> 0 (0.0%) | 8370 -> 9920 (+18.5%) |
| examples/chan_owner_recv.velo / native | 3520 -> 4740 (+34.7%) | 3520 -> 4740 (+34.7%) | 0 -> 0 (0.0%) | 2110 -> 2880 (+36.5%) |
| examples/chan_producer_branches.velo / vm | 18900 -> 19780 (+4.7%) | 18900 -> 19780 (+4.7%) | 0 -> 0 (0.0%) | 5610 -> 6150 (+9.6%) |
| examples/chan_producer_branches.velo / native | 5630 -> 4290 (-23.8%) | 5630 -> 4290 (-23.8%) | 0 -> 0 (0.0%) | 1620 -> 1260 (-22.2%) |
| examples/chan_recv_byref.velo / vm | 12560 -> 14480 (+15.3%) | 12560 -> 14480 (+15.3%) | 0 -> 0 (0.0%) | 4390 -> 5600 (+27.6%) |
| examples/chan_recv_byref.velo / native | 3860 -> 3160 (-18.1%) | 3860 -> 3160 (-18.1%) | 0 -> 0 (0.0%) | 2390 -> 4530 (+89.5%) |
| examples/chan_sync_helper.velo / vm | 15370 -> 15740 (+2.4%) | 15370 -> 15740 (+2.4%) | 0 -> 0 (0.0%) | 3330 -> 4250 (+27.6%) |
| examples/chan_sync_helper.velo / native | 3820 -> 2990 (-21.7%) | 3820 -> 2990 (-21.7%) | 0 -> 0 (0.0%) | 1000 -> 821 (-17.9%) |
| examples/chan_two_consumers.velo / vm | 21550 -> 17850 (-17.2%) | 21550 -> 17850 (-17.2%) | 0 -> 0 (0.0%) | 10050 -> 10831 (+7.8%) |
| examples/chan_two_consumers.velo / native | 3930 -> 6110 (+55.5%) | 3930 -> 6110 (+55.5%) | 0 -> 0 (0.0%) | 2670 -> 5180 (+94.0%) |
| examples/channels.velo / vm | 17260 -> 23990 (+39.0%) | 17260 -> 23990 (+39.0%) | 0 -> 0 (0.0%) | 10090 -> 11961 (+18.5%) |
| examples/channels.velo / native | 4820 -> 5450 (+13.1%) | 4820 -> 5450 (+13.1%) | 0 -> 0 (0.0%) | 3290 -> 3680 (+11.9%) |
| examples/char_result.velo / vm | 7250 -> 10290 (+41.9%) | 7250 -> 10290 (+41.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/char_result.velo / native | 200 -> 160 (-20.0%) | 200 -> 160 (-20.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/closures.velo / vm | 15540 -> 18810 (+21.0%) | 15540 -> 18810 (+21.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/closures.velo / native | 6060 -> 5661 (-6.6%) | 6060 -> 5661 (-6.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/command_args.velo / vm | 15910 -> 16600 (+4.3%) | 15910 -> 16600 (+4.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/command_args.velo / native | 1650 -> 1880 (+13.9%) | 1650 -> 1880 (+13.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/command_dispatch.velo / vm | 5900 -> 7060 (+19.7%) | 5900 -> 7060 (+19.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/command_dispatch.velo / native | 1090 -> 1370 (+25.7%) | 1090 -> 1370 (+25.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/compile_reflection.velo / vm | 23200 -> 20630 (-11.1%) | 23200 -> 20630 (-11.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/compile_reflection.velo / native | 5650 -> 11530 (+104.1%) | 5650 -> 11530 (+104.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/comprehension_iterables.velo / vm | 19270 -> 24460 (+26.9%) | 19270 -> 24460 (+26.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/comprehension_iterables.velo / native | 3510 -> 4380 (+24.8%) | 3510 -> 4380 (+24.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/comprehensions.velo / vm | 20160 -> 22460 (+11.4%) | 20160 -> 22460 (+11.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/comprehensions.velo / native | 3450 -> 3350 (-2.9%) | 3450 -> 3350 (-2.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/concurrency.velo / vm | 15850 -> 13460 (-15.1%) | 15850 -> 13460 (-15.1%) | 0 -> 0 (0.0%) | 5080 -> 8050 (+58.5%) |
| examples/concurrency.velo / native | 2540 -> 4730 (+86.2%) | 2540 -> 4730 (+86.2%) | 0 -> 0 (0.0%) | 1160 -> 1440 (+24.1%) |
| examples/const_generics.velo / vm | 19410 -> 22350 (+15.1%) | 19410 -> 22350 (+15.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/const_generics.velo / native | 5760 -> 6250 (+8.5%) | 5760 -> 6250 (+8.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/const_tables.velo / vm | 22520 -> 24520 (+8.9%) | 22520 -> 24520 (+8.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/const_tables.velo / native | 5310 -> 5090 (-4.1%) | 5310 -> 5090 (-4.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/control_flow.velo / vm | 11970 -> 11340 (-5.3%) | 11970 -> 11340 (-5.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/control_flow.velo / native | 190 -> 210 (+10.5%) | 190 -> 210 (+10.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_for.velo / vm | 28880 -> 30600 (+6.0%) | 28880 -> 30600 (+6.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_for.velo / native | 1270 -> 980 (-22.8%) | 1270 -> 980 (-22.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_for_list.velo / vm | 95940 -> 102980 (+7.3%) | 95940 -> 102980 (+7.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_for_list.velo / native | 12060 -> 10790 (-10.5%) | 12060 -> 10790 (-10.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_index_scan.velo / vm | 15500 -> 14480 (-6.6%) | 15500 -> 14480 (-6.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_index_scan.velo / native | 1090 -> 1600 (+46.8%) | 1090 -> 1600 (+46.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_loop.velo / vm | 31290 -> 34690 (+10.9%) | 31290 -> 34690 (+10.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_loop.velo / native | 1570 -> 1650 (+5.1%) | 1570 -> 1650 (+5.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_scan.velo / vm | 10780 -> 13120 (+21.7%) | 10780 -> 13120 (+21.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_scan.velo / native | 1350 -> 2350 (+74.1%) | 1350 -> 2350 (+74.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_search.velo / vm | 12420 -> 12490 (+0.6%) | 12420 -> 12490 (+0.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_search.velo / native | 380 -> 420 (+10.5%) | 380 -> 420 (+10.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_set.velo / vm | 12200 -> 14050 (+15.2%) | 12200 -> 14050 (+15.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/coop_set.velo / native | 2310 -> 2330 (+0.9%) | 2310 -> 2330 (+0.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/copy_on_write.velo / vm | 17950 -> 15800 (-12.0%) | 17950 -> 15800 (-12.0%) | 0 -> 0 (0.0%) | 970 -> 1170 (+20.6%) |
| examples/copy_on_write.velo / native | 7240 -> 4720 (-34.8%) | 7240 -> 4720 (-34.8%) | 0 -> 0 (0.0%) | 940 -> 3220 (+242.6%) |
| examples/cuda_hello.velo / vm | 299139145 -> 358081727 (+19.7%) | 299139145 -> 358081727 (+19.7%) | 1 -> 1 (+0.0%) | - -> - |
| examples/cuda_hello.velo / native | 152032748 -> 185916686 (+22.3%) | 152032748 -> 185916686 (+22.3%) | 1 -> 1 (+0.0%) | - -> - |
| examples/dataflow.velo / vm | 14070 -> 15251 (+8.4%) | 14070 -> 15251 (+8.4%) | 0 -> 0 (0.0%) | 7120 -> 8590 (+20.6%) |
| examples/dataflow.velo / native | 2830 -> 4110 (+45.2%) | 2830 -> 4110 (+45.2%) | 0 -> 0 (0.0%) | 1300 -> 2040 (+56.9%) |
| examples/datasets_demo.velo / vm | 23450 -> 26990 (+15.1%) | 23450 -> 26990 (+15.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/datasets_demo.velo / native | 9620 -> 9560 (-0.6%) | 9620 -> 9560 (-0.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/datetime.velo / vm | 40560 -> 42210 (+4.1%) | 40560 -> 42210 (+4.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/datetime.velo / native | 13960 -> 15600 (+11.7%) | 13960 -> 15600 (+11.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/default_args.velo / vm | 18300 -> 23280 (+27.2%) | 18300 -> 23280 (+27.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/default_args.velo / native | 4640 -> 4820 (+3.9%) | 4640 -> 4820 (+3.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/deferred_gate.velo / vm | 19080 -> 20800 (+9.0%) | 19080 -> 20800 (+9.0%) | 0 -> 0 (0.0%) | 10065255 -> 10017092 (-0.5%) |
| examples/deferred_gate.velo / native | 9420 -> 9160 (-2.8%) | 9420 -> 9160 (-2.8%) | 0 -> 0 (0.0%) | 10066405 -> 10016193 (-0.5%) |
| examples/derive.velo / vm | 21300 -> 22220 (+4.3%) | 21300 -> 22220 (+4.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/derive.velo / native | 7060 -> 7210 (+2.1%) | 7060 -> 7210 (+2.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/derive_iter.velo / vm | 50491 -> 53631 (+6.2%) | 50491 -> 53631 (+6.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/derive_iter.velo / native | 13280 -> 15350 (+15.6%) | 13280 -> 15350 (+15.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/derive_name.velo / vm | 17630 -> 18120 (+2.8%) | 17630 -> 18120 (+2.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/derive_name.velo / native | 3900 -> 7060 (+81.0%) | 3900 -> 7060 (+81.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/dict_compare.velo / vm | 18090 -> 19340 (+6.9%) | 18090 -> 19340 (+6.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/dict_compare.velo / native | 3230 -> 4690 (+45.2%) | 3230 -> 4690 (+45.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/dict_int_match.velo / vm | 16450 -> 16060 (-2.4%) | 16450 -> 16060 (-2.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/dict_int_match.velo / native | 1530 -> 1890 (+23.5%) | 1530 -> 1890 (+23.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/dict_int_mutate.velo / vm | 15810 -> 17750 (+12.3%) | 15810 -> 17750 (+12.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/dict_int_mutate.velo / native | 2800 -> 2520 (-10.0%) | 2800 -> 2520 (-10.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/dicts.velo / vm | 14780 -> 18620 (+26.0%) | 14780 -> 18620 (+26.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/dicts.velo / native | 1880 -> 2260 (+20.2%) | 1880 -> 2260 (+20.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/domain_deadline.velo / vm | 14580 -> 19950 (+36.8%) | 14580 -> 19950 (+36.8%) | 0 -> 0 (0.0%) | 2800 -> 3130 (+11.8%) |
| examples/domain_deadline.velo / native | 4730 -> 5200 (+9.9%) | 4730 -> 5200 (+9.9%) | 0 -> 0 (0.0%) | 1570 -> 2170 (+38.2%) |
| examples/domain_escape_error.velo / vm | 15770 -> 17170 (+8.9%) | 15770 -> 17170 (+8.9%) | 0 -> 0 (0.0%) | 3020 -> 2980 (-1.3%) |
| examples/domain_escape_error.velo / native | 16590 -> 12090 (-27.1%) | 16590 -> 12090 (-27.1%) | 0 -> 0 (0.0%) | 3050 -> 2230 (-26.9%) |
| examples/domain_in_loop.velo / vm | 22540 -> 14620 (-35.1%) | 22540 -> 14620 (-35.1%) | 0 -> 0 (0.0%) | 2990 -> 1500 (-49.8%) |
| examples/domain_in_loop.velo / native | 2830 -> 2830 (+0.0%) | 2830 -> 2830 (+0.0%) | 0 -> 0 (0.0%) | 1000 -> 730 (-27.0%) |
| examples/domain_sleep.velo / vm | 19270 -> 13250 (-31.2%) | 19270 -> 13250 (-31.2%) | 0 -> 0 (0.0%) | 1110 -> 1320 (+18.9%) |
| examples/domain_sleep.velo / native | 3050 -> 5700 (+86.9%) | 3050 -> 5700 (+86.9%) | 0 -> 0 (0.0%) | 770 -> 1030 (+33.8%) |
| examples/dotted.velo / vm | 22730 -> 22570 (-0.7%) | 22730 -> 22570 (-0.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/dotted.velo / native | 1270 -> 1900 (+49.6%) | 1270 -> 1900 (+49.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/double_buffer.velo / vm | 19170 -> 18580 (-3.1%) | 19170 -> 18580 (-3.1%) | 0 -> 0 (0.0%) | 7840 -> 9520 (+21.4%) |
| examples/double_buffer.velo / native | 5980 -> 6850 (+14.5%) | 5980 -> 6850 (+14.5%) | 0 -> 0 (0.0%) | 5710 -> 6170 (+8.1%) |
| examples/elementwise_kernels.velo / vm | 49780 -> 50450 (+1.3%) | 49780 -> 50450 (+1.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/elementwise_kernels.velo / native | 28540 -> 27700 (-2.9%) | 28540 -> 27700 (-2.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/entry_fallible_str_faults.velo / vm | 23580 -> 17910 (-24.0%) | 23580 -> 17910 (-24.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/entry_fallible_str_faults.velo / native | 4070 -> 3160 (-22.4%) | 4070 -> 3160 (-22.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/entry_none_result.velo / vm | 12530 -> 15040 (+20.0%) | 12530 -> 15040 (+20.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/entry_none_result.velo / native | 4100 -> 3260 (-20.5%) | 4100 -> 3260 (-20.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/enum_main.velo / vm | 13460 -> 10670 (-20.7%) | 13460 -> 10670 (-20.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/enum_main.velo / native | 100 -> 130 (+30.0%) | 100 -> 130 (+30.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/enums.velo / vm | 10350 -> 10050 (-2.9%) | 10350 -> 10050 (-2.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/enums.velo / native | 120 -> 140 (+16.7%) | 120 -> 140 (+16.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/errors.velo / vm | 18660 -> 20700 (+10.9%) | 18660 -> 20700 (+10.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/errors.velo / native | 4960 -> 4370 (-11.9%) | 4960 -> 4370 (-11.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/escape_join.velo / vm | 14440 -> 11820 (-18.1%) | 14440 -> 11820 (-18.1%) | 0 -> 0 (0.0%) | 7550 -> 8330 (+10.3%) |
| examples/escape_join.velo / native | 5410 -> 6060 (+12.0%) | 5410 -> 6060 (+12.0%) | 0 -> 0 (0.0%) | 1290 -> 2830 (+119.4%) |
| examples/expr_tree.velo / vm | 14720 -> 19030 (+29.3%) | 14720 -> 19030 (+29.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/expr_tree.velo / native | 1800 -> 1740 (-3.3%) | 1800 -> 1740 (-3.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/extern_bool.velo / vm | 26750 -> 30930 (+15.6%) | 26750 -> 30930 (+15.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/extern_bool.velo / native | 6960 -> 6030 (-13.4%) | 6960 -> 6030 (-13.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/extern_out.velo / vm | 25720 -> 26390 (+2.6%) | 25720 -> 26390 (+2.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/extern_out.velo / native | 3320 -> 3710 (+11.7%) | 3320 -> 3710 (+11.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/extern_view.velo / vm | 23420 -> 25390 (+8.4%) | 23420 -> 25390 (+8.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/extern_view.velo / native | 6150 -> 5510 (-10.4%) | 6150 -> 5510 (-10.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/fallible_generator.velo / vm | 31610 -> 26520 (-16.1%) | 31610 -> 26520 (-16.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/fallible_generator.velo / native | 2170 -> 3060 (+41.0%) | 2170 -> 3060 (+41.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/fallible_tuple.velo / vm | 22920 -> 18330 (-20.0%) | 22920 -> 18330 (-20.0%) | 0 -> 0 (0.0%) | 840 -> 1410 (+67.9%) |
| examples/fallible_tuple.velo / native | 3560 -> 5800 (+62.9%) | 3560 -> 5800 (+62.9%) | 0 -> 0 (0.0%) | 1010 -> 2420 (+139.6%) |
| examples/fanout.velo / vm | 16580 -> 19360 (+16.8%) | 16580 -> 19360 (+16.8%) | 0 -> 0 (0.0%) | 990 -> 1230 (+24.2%) |
| examples/fanout.velo / native | 3380 -> 4630 (+37.0%) | 3380 -> 4630 (+37.0%) | 0 -> 0 (0.0%) | 830 -> 1820 (+119.3%) |
| examples/fanout_list.velo / vm | 17910 -> 12790 (-28.6%) | 17910 -> 12790 (-28.6%) | 0 -> 0 (0.0%) | 1010 -> 1190 (+17.8%) |
| examples/fanout_list.velo / native | 4200 -> 3310 (-21.2%) | 4200 -> 3310 (-21.2%) | 0 -> 0 (0.0%) | 820 -> 720 (-12.2%) |
| examples/field_defaults.velo / vm | 13390 -> 14430 (+7.8%) | 13390 -> 14430 (+7.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/field_defaults.velo / native | 950 -> 1170 (+23.2%) | 950 -> 1170 (+23.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/flags_enum.velo / vm | 12880 -> 12360 (-4.0%) | 12880 -> 12360 (-4.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/flags_enum.velo / native | 250 -> 200 (-20.0%) | 250 -> 200 (-20.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/function_value_tables.velo / vm | 30930 -> 33630 (+8.7%) | 30930 -> 33630 (+8.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/function_value_tables.velo / native | 11440 -> 11350 (-0.8%) | 11440 -> 11350 (-0.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/functions.velo / vm | 14110 -> 15330 (+8.6%) | 14110 -> 15330 (+8.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/functions.velo / native | 640 -> 660 (+3.1%) | 640 -> 660 (+3.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/gather_sum.velo / vm | 14720 -> 13310 (-9.6%) | 14720 -> 13310 (-9.6%) | 0 -> 0 (0.0%) | 1180 -> 1210 (+2.5%) |
| examples/gather_sum.velo / native | 4330 -> 3380 (-21.9%) | 4330 -> 3380 (-21.9%) | 0 -> 0 (0.0%) | 790 -> 870 (+10.1%) |
| examples/generator_tasks.velo / vm | 20770 -> 22960 (+10.5%) | 20770 -> 22960 (+10.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/generator_tasks.velo / native | 1810 -> 3190 (+76.2%) | 1810 -> 3190 (+76.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/generic_struct_cross.velo / vm | 15920 -> 17320 (+8.8%) | 15920 -> 17320 (+8.8%) | 0 -> 0 (0.0%) | 1180 -> 1310 (+11.0%) |
| examples/generic_struct_cross.velo / native | 4820 -> 8240 (+71.0%) | 4820 -> 8240 (+71.0%) | 0 -> 0 (0.0%) | 860 -> 2350 (+173.3%) |
| examples/generic_struct_graph_cross.velo / vm | 19560 -> 18200 (-7.0%) | 19560 -> 18200 (-7.0%) | 0 -> 0 (0.0%) | 1240 -> 1320 (+6.5%) |
| examples/generic_struct_graph_cross.velo / native | 5710 -> 6480 (+13.5%) | 5710 -> 6480 (+13.5%) | 0 -> 0 (0.0%) | 760 -> 1280 (+68.4%) |
| examples/generics.velo / vm | 15520 -> 14250 (-8.2%) | 15520 -> 14250 (-8.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/generics.velo / native | 1720 -> 1410 (-18.0%) | 1720 -> 1410 (-18.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/grad_descent.velo / vm | 228651 -> 273901 (+19.8%) | 228651 -> 273901 (+19.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/grad_descent.velo / native | 150611 -> 147351 (-2.2%) | 150611 -> 147351 (-2.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/inline_await.velo / vm | 18000 -> 15470 (-14.1%) | 18000 -> 15470 (-14.1%) | 0 -> 0 (0.0%) | 940 -> 1130 (+20.2%) |
| examples/inline_await.velo / native | 2630 -> 4360 (+65.8%) | 2630 -> 4360 (+65.8%) | 0 -> 0 (0.0%) | 660 -> 1760 (+166.7%) |
| examples/lambda_in_async.velo / vm | 13480 -> 12850 (-4.7%) | 13480 -> 12850 (-4.7%) | 0 -> 0 (0.0%) | 2480 -> 1370 (-44.8%) |
| examples/lambda_in_async.velo / native | 4210 -> 4690 (+11.4%) | 4210 -> 4690 (+11.4%) | 0 -> 0 (0.0%) | 3080 -> 1030 (-66.6%) |
| examples/linked_list.velo / vm | 11800 -> 13330 (+13.0%) | 11800 -> 13330 (+13.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/linked_list.velo / native | 1510 -> 1230 (-18.5%) | 1510 -> 1230 (-18.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/list_of_sums.velo / vm | 24550 -> 21220 (-13.6%) | 24550 -> 21220 (-13.6%) | 0 -> 0 (0.0%) | 1030 -> 1460 (+41.7%) |
| examples/list_of_sums.velo / native | 4920 -> 7390 (+50.2%) | 4920 -> 7390 (+50.2%) | 0 -> 0 (0.0%) | 750 -> 1330 (+77.3%) |
| examples/list_str_compare.velo / vm | 18630 -> 16790 (-9.9%) | 18630 -> 16790 (-9.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/list_str_compare.velo / native | 1600 -> 2570 (+60.6%) | 1600 -> 2570 (+60.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/lists.velo / vm | 13610 -> 15050 (+10.6%) | 13610 -> 15050 (+10.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/lists.velo / native | 1600 -> 1270 (-20.6%) | 1600 -> 1270 (-20.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/macro_item.velo / vm | 11880 -> 14610 (+23.0%) | 11880 -> 14610 (+23.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/macro_item.velo / native | 4850 -> 4740 (-2.3%) | 4850 -> 4740 (-2.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/macro_procedural.velo / vm | 12500 -> 15570 (+24.6%) | 12500 -> 15570 (+24.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/macro_procedural.velo / native | 6490 -> 6820 (+5.1%) | 6490 -> 6820 (+5.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/macro_template.velo / vm | 15930 -> 21030 (+32.0%) | 15930 -> 21030 (+32.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/macro_template.velo / native | 6750 -> 6600 (-2.2%) | 6750 -> 6600 (-2.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/mandelbrot.velo / vm | 632402 -> 569722 (-9.9%) | 632402 -> 569722 (-9.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/mandelbrot.velo / native | 58580 -> 56170 (-4.1%) | 58580 -> 56170 (-4.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/match_captures.velo / vm | 22990 -> 15770 (-31.4%) | 22990 -> 15770 (-31.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/match_captures.velo / native | 1320 -> 2180 (+65.2%) | 1320 -> 2180 (+65.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/match_park.velo / vm | 5420 -> 8010 (+47.8%) | 5420 -> 8010 (+47.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/match_park.velo / native | 590 -> 440 (-25.4%) | 590 -> 440 (-25.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/match_strings.velo / vm | 15060 -> 15260 (+1.3%) | 15060 -> 15260 (+1.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/match_strings.velo / native | 1180 -> 2720 (+130.5%) | 1180 -> 2720 (+130.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/math.velo / vm | 24150 -> 30620 (+26.8%) | 24150 -> 30620 (+26.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/math.velo / native | 4640 -> 6590 (+42.0%) | 4640 -> 6590 (+42.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/matmul.velo / vm | 65110 -> 64880 (-0.4%) | 65110 -> 64880 (-0.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/matmul.velo / native | 40241 -> 39620 (-1.5%) | 40241 -> 39620 (-1.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/mixed_native.velo / vm | 10470 -> 11030 (+5.3%) | 10470 -> 11030 (+5.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/mixed_native.velo / native | 1380 -> 1800 (+30.4%) | 1380 -> 1800 (+30.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/model_roundtrip.velo / vm | 97980 -> 112350 (+14.7%) | 97980 -> 112350 (+14.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/model_roundtrip.velo / native | 81270 -> 89191 (+9.7%) | 81270 -> 89191 (+9.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/multi_generic_struct_cross.velo / vm | 18170 -> 14890 (-18.1%) | 18170 -> 14890 (-18.1%) | 0 -> 0 (0.0%) | 1130 -> 1490 (+31.9%) |
| examples/multi_generic_struct_cross.velo / native | 3160 -> 5430 (+71.8%) | 3160 -> 5430 (+71.8%) | 0 -> 0 (0.0%) | 680 -> 1000 (+47.1%) |
| examples/mutable_lists.velo / vm | 14580 -> 17450 (+19.7%) | 14580 -> 17450 (+19.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/mutable_lists.velo / native | 1500 -> 1510 (+0.7%) | 1500 -> 1510 (+0.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/named_loop_async.velo / vm | 13310 -> 14590 (+9.6%) | 13310 -> 14590 (+9.6%) | 0 -> 0 (0.0%) | 980 -> 1110 (+13.3%) |
| examples/named_loop_async.velo / native | 7090 -> 5770 (-18.6%) | 7090 -> 5770 (-18.6%) | 0 -> 0 (0.0%) | 1120 -> 700 (-37.5%) |
| examples/named_loop_sync.velo / vm | 76940 -> 87161 (+13.3%) | 76940 -> 87161 (+13.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/named_loop_sync.velo / native | 335471 -> 268901 (-19.8%) | 335471 -> 268901 (-19.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/nested_generic_box.velo / vm | new | new | new | new |
| examples/nested_generic_box.velo / native | new | new | new | new |
| examples/nested_generics.velo / vm | 18210 -> 21560 (+18.4%) | 18210 -> 21560 (+18.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/nested_generics.velo / native | 2020 -> 2440 (+20.8%) | 2020 -> 2440 (+20.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/nqueens.velo / vm | 2524387 -> 2577668 (+2.1%) | 2524387 -> 2577668 (+2.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/nqueens.velo / native | 488011 -> 512132 (+4.9%) | 488011 -> 512132 (+4.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/one_liners.velo / vm | 14670 -> 16210 (+10.5%) | 14670 -> 16210 (+10.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/one_liners.velo / native | 1450 -> 1390 (-4.1%) | 1450 -> 1390 (-4.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/operators.velo / vm | 10280 -> 11190 (+8.9%) | 10280 -> 11190 (+8.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/operators.velo / native | 630 -> 450 (-28.6%) | 630 -> 450 (-28.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/parallel_for_capture.velo / vm | 30360 -> 44830 (+47.7%) | 30360 -> 44830 (+47.7%) | 0 -> 0 (0.0%) | 14630 -> 22630 (+54.7%) |
| examples/parallel_for_capture.velo / native | 5670 -> 4840 (-14.6%) | 5670 -> 4840 (-14.6%) | 0 -> 0 (0.0%) | 3000 -> 4070 (+35.7%) |
| examples/parallel_for_min.velo / vm | 27120 -> 30820 (+13.6%) | 27120 -> 30820 (+13.6%) | 0 -> 0 (0.0%) | 15320 -> 22540 (+47.1%) |
| examples/parallel_for_min.velo / native | 5250 -> 7890 (+50.3%) | 5250 -> 7890 (+50.3%) | 0 -> 0 (0.0%) | 3080 -> 5120 (+66.2%) |
| examples/parallel_for_nd.velo / vm | 21630 -> 18180 (-16.0%) | 21630 -> 18180 (-16.0%) | 0 -> 0 (0.0%) | 12290 -> 14880 (+21.1%) |
| examples/parallel_for_nd.velo / native | 4640 -> 6800 (+46.6%) | 4640 -> 6800 (+46.6%) | 0 -> 0 (0.0%) | 6650 -> 9230 (+38.8%) |
| examples/paths.velo / vm | 141540 -> 156461 (+10.5%) | 141540 -> 156461 (+10.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/paths.velo / native | 43240 -> 61950 (+43.3%) | 43240 -> 61950 (+43.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/pattern_matching.velo / vm | 21210 -> 22540 (+6.3%) | 21210 -> 22540 (+6.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/pattern_matching.velo / native | 1980 -> 2200 (+11.1%) | 1980 -> 2200 (+11.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/poll_loop.velo / vm | 7900 -> 9230 (+16.8%) | 7900 -> 9230 (+16.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/poll_loop.velo / native | 600 -> 400 (-33.3%) | 600 -> 400 (-33.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/print.velo / vm | 39210 -> 46050 (+17.4%) | 39210 -> 46050 (+17.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/print.velo / native | 15730 -> 18740 (+19.1%) | 15730 -> 18740 (+19.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/priority.velo / vm | 19480 -> 21760 (+11.7%) | 19480 -> 21760 (+11.7%) | 0 -> 0 (0.0%) | 24520 -> 29300 (+19.5%) |
| examples/priority.velo / native | 4030 -> 7560 (+87.6%) | 4030 -> 7560 (+87.6%) | 0 -> 0 (0.0%) | 12850 -> 21050 (+63.8%) |
| examples/protocol_await_result.velo / vm | 14050 -> 13100 (-6.8%) | 14050 -> 13100 (-6.8%) | 0 -> 0 (0.0%) | 1170 -> 1210 (+3.4%) |
| examples/protocol_await_result.velo / native | 2650 -> 4640 (+75.1%) | 2650 -> 4640 (+75.1%) | 0 -> 0 (0.0%) | 830 -> 1360 (+63.9%) |
| examples/protocol_in_async.velo / vm | 15990 -> 12850 (-19.6%) | 15990 -> 12850 (-19.6%) | 0 -> 0 (0.0%) | 1030 -> 1100 (+6.8%) |
| examples/protocol_in_async.velo / native | 2430 -> 4500 (+85.2%) | 2430 -> 4500 (+85.2%) | 0 -> 0 (0.0%) | 790 -> 1020 (+29.1%) |
| examples/protocol_list.velo / vm | 16980 -> 15540 (-8.5%) | 16980 -> 15540 (-8.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/protocol_list.velo / native | 1870 -> 2620 (+40.1%) | 1870 -> 2620 (+40.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/protocol_select.velo / vm | 13430 -> 14810 (+10.3%) | 13430 -> 14810 (+10.3%) | 0 -> 0 (0.0%) | 1910 -> 1480 (-22.5%) |
| examples/protocol_select.velo / native | 3380 -> 6000 (+77.5%) | 3380 -> 6000 (+77.5%) | 0 -> 0 (0.0%) | 850 -> 1220 (+43.5%) |
| examples/protocol_spawn_arg.velo / vm | 25330 -> 17900 (-29.3%) | 25330 -> 17900 (-29.3%) | 0 -> 0 (0.0%) | 1390 -> 1450 (+4.3%) |
| examples/protocol_spawn_arg.velo / native | 4070 -> 4250 (+4.4%) | 4070 -> 4250 (+4.4%) | 0 -> 0 (0.0%) | 740 -> 2840 (+283.8%) |
| examples/query_as_demo.velo / vm | 795442 -> 729832 (-8.2%) | 795442 -> 729832 (-8.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/query_as_demo.velo / native | 234281 -> 237931 (+1.6%) | 234281 -> 237931 (+1.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/random.velo / vm | 17940 -> 19190 (+7.0%) | 17940 -> 19190 (+7.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/random.velo / native | 2570 -> 2910 (+13.2%) | 2570 -> 2910 (+13.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/range.velo / vm | 15041 -> 14010 (-6.9%) | 15041 -> 14010 (-6.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/range.velo / native | 790 -> 720 (-8.9%) | 790 -> 720 (-8.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/refine_narrow.velo / vm | 23311 -> 19390 (-16.8%) | 23311 -> 19390 (-16.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/refine_narrow.velo / native | 1520 -> 1710 (+12.5%) | 1520 -> 1710 (+12.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/refine_of.velo / vm | 19020 -> 20640 (+8.5%) | 19020 -> 20640 (+8.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/refine_of.velo / native | 2350 -> 1940 (-17.4%) | 2350 -> 1940 (-17.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/reflection.velo / vm | 11410 -> 17750 (+55.6%) | 11410 -> 17750 (+55.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/reflection.velo / native | 770 -> 1320 (+71.4%) | 770 -> 1320 (+71.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/regex.velo / vm | 42930 -> 45031 (+4.9%) | 42930 -> 45031 (+4.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/regex.velo / native | 18150 -> 18230 (+0.4%) | 18150 -> 18230 (+0.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/secrets.velo / vm | 102520 -> 111950 (+9.2%) | 102520 -> 111950 (+9.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/secrets.velo / native | 23270 -> 24660 (+6.0%) | 23270 -> 24660 (+6.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/select.velo / vm | 17060 -> 14670 (-14.0%) | 17060 -> 14670 (-14.0%) | 0 -> 0 (0.0%) | 3480 -> 3370 (-3.2%) |
| examples/select.velo / native | 3380 -> 5080 (+50.3%) | 3380 -> 5080 (+50.3%) | 0 -> 0 (0.0%) | 3420 -> 1250 (-63.5%) |
| examples/select_multi_byref.velo / vm | 16790 -> 15330 (-8.7%) | 16790 -> 15330 (-8.7%) | 0 -> 0 (0.0%) | 2190 -> 2750 (+25.6%) |
| examples/select_multi_byref.velo / native | 25650 -> 7530 (-70.6%) | 25650 -> 7530 (-70.6%) | 0 -> 0 (0.0%) | 1610 -> 1340 (-16.8%) |
| examples/select_multi_byref_loop.velo / vm | 22321 -> 23370 (+4.7%) | 22321 -> 23370 (+4.7%) | 0 -> 0 (0.0%) | 2360 -> 3240 (+37.3%) |
| examples/select_multi_byref_loop.velo / native | 5170 -> 5430 (+5.0%) | 5170 -> 5430 (+5.0%) | 0 -> 0 (0.0%) | 1560 -> 1440 (-7.7%) |
| examples/select_typed_cases.velo / vm | 17090 -> 23230 (+35.9%) | 17090 -> 23230 (+35.9%) | 0 -> 0 (0.0%) | 2890 -> 4180 (+44.6%) |
| examples/select_typed_cases.velo / native | 4250 -> 5920 (+39.3%) | 4250 -> 5920 (+39.3%) | 0 -> 0 (0.0%) | 1560 -> 2120 (+35.9%) |
| examples/sets.velo / vm | 14180 -> 22700 (+60.1%) | 14180 -> 22700 (+60.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/sets.velo / native | 1580 -> 1930 (+22.2%) | 1580 -> 1930 (+22.2%) | 0 -> 0 (0.0%) | - -> - |
| examples/shapes.velo / vm | 15720 -> 13980 (-11.1%) | 15720 -> 13980 (-11.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/shapes.velo / native | 1090 -> 1300 (+19.3%) | 1090 -> 1300 (+19.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/shared_counter.velo / vm | new | new | new | new |
| examples/shared_counter.velo / native | new | new | new | new |
| examples/sizeof.velo / vm | 9910 -> 12130 (+22.4%) | 9910 -> 12130 (+22.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/sizeof.velo / native | 790 -> 950 (+20.3%) | 790 -> 950 (+20.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/sort.velo / vm | 34260 -> 36451 (+6.4%) | 34260 -> 36451 (+6.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/sort.velo / native | 4890 -> 9110 (+86.3%) | 4890 -> 9110 (+86.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/sql_parse_demo.velo / vm | 264751 -> 314611 (+18.8%) | 264751 -> 314611 (+18.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/sql_parse_demo.velo / native | 85060 -> 114511 (+34.6%) | 85060 -> 114511 (+34.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/sqlite3.velo / vm | 302630 -> 311922 (+3.1%) | 302630 -> 311922 (+3.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/sqlite3.velo / native | 194881 -> 197000 (+1.1%) | 194881 -> 197000 (+1.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/str_comprehensions.velo / vm | 21430 -> 23731 (+10.7%) | 21430 -> 23731 (+10.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/str_comprehensions.velo / native | 7320 -> 5580 (-23.8%) | 7320 -> 5580 (-23.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/str_enum.velo / vm | 19580 -> 20340 (+3.9%) | 19580 -> 20340 (+3.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/str_enum.velo / native | 4230 -> 4750 (+12.3%) | 4230 -> 4750 (+12.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/string_methods.velo / vm | 17910 -> 15320 (-14.5%) | 17910 -> 15320 (-14.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/string_methods.velo / native | 2811 -> 2430 (-13.6%) | 2811 -> 2430 (-13.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/strings.velo / vm | 12430 -> 15410 (+24.0%) | 12430 -> 15410 (+24.0%) | 0 -> 0 (0.0%) | - -> - |
| examples/strings.velo / native | 3690 -> 3500 (-5.1%) | 3690 -> 3500 (-5.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/struct_invariant.velo / vm | 23281 -> 24970 (+7.3%) | 23281 -> 24970 (+7.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/struct_invariant.velo / native | 2640 -> 6440 (+143.9%) | 2640 -> 6440 (+143.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/structs.velo / vm | 15980 -> 21720 (+35.9%) | 15980 -> 21720 (+35.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/structs.velo / native | 5740 -> 5230 (-8.9%) | 5740 -> 5230 (-8.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/sum_await_result.velo / vm | 17310 -> 13530 (-21.8%) | 17310 -> 13530 (-21.8%) | 0 -> 0 (0.0%) | 1010 -> 1500 (+48.5%) |
| examples/sum_await_result.velo / native | 2680 -> 4750 (+77.2%) | 2680 -> 4750 (+77.2%) | 0 -> 0 (0.0%) | 920 -> 1150 (+25.0%) |
| examples/sum_in_async.velo / vm | 13640 -> 15330 (+12.4%) | 13640 -> 15330 (+12.4%) | 0 -> 0 (0.0%) | 1220 -> 1400 (+14.8%) |
| examples/sum_in_async.velo / native | 4140 -> 6250 (+51.0%) | 4140 -> 6250 (+51.0%) | 0 -> 0 (0.0%) | 1620 -> 1050 (-35.2%) |
| examples/sum_select.velo / vm | 13340 -> 14060 (+5.4%) | 13340 -> 14060 (+5.4%) | 0 -> 0 (0.0%) | 1790 -> 1350 (-24.6%) |
| examples/sum_select.velo / native | 3410 -> 6440 (+88.9%) | 3410 -> 6440 (+88.9%) | 0 -> 0 (0.0%) | 1140 -> 2630 (+130.7%) |
| examples/sum_spawn_arg.velo / vm | 20380 -> 23431 (+15.0%) | 20380 -> 23431 (+15.0%) | 0 -> 0 (0.0%) | 7550 -> 9510 (+26.0%) |
| examples/sum_spawn_arg.velo / native | 6330 -> 6940 (+9.6%) | 6330 -> 6940 (+9.6%) | 0 -> 0 (0.0%) | 2040 -> 1530 (-25.0%) |
| examples/sys.velo / vm | 20450 -> 22050 (+7.8%) | 20450 -> 22050 (+7.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/sys.velo / native | 1030 -> 2890 (+180.6%) | 1030 -> 2890 (+180.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/task_result.velo / vm | 16290 -> 12260 (-24.7%) | 16290 -> 12260 (-24.7%) | 0 -> 0 (0.0%) | 2850 -> 1360 (-52.3%) |
| examples/task_result.velo / native | 3450 -> 5610 (+62.6%) | 3450 -> 5610 (+62.6%) | 0 -> 0 (0.0%) | 890 -> 1200 (+34.8%) |
| examples/tensor_kernels.velo / vm | 75950 -> 72470 (-4.6%) | 75950 -> 72470 (-4.6%) | 0 -> 0 (0.0%) | - -> - |
| examples/tensor_kernels.velo / native | 44700 -> 50130 (+12.1%) | 44700 -> 50130 (+12.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/tensor_views.velo / vm | 26500 -> 29120 (+9.9%) | 26500 -> 29120 (+9.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/tensor_views.velo / native | 9630 -> 9520 (-1.1%) | 9630 -> 9520 (-1.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/term_progress.velo / vm | new | new | new | new |
| examples/term_progress.velo / native | new | new | new | new |
| examples/text_scan.velo / vm | 15360 -> 15490 (+0.8%) | 15360 -> 15490 (+0.8%) | 0 -> 0 (0.0%) | - -> - |
| examples/text_scan.velo / native | 1910 -> 3290 (+72.3%) | 1910 -> 3290 (+72.3%) | 0 -> 0 (0.0%) | - -> - |
| examples/traffic_light.velo / vm | 5940 -> 6680 (+12.5%) | 5940 -> 6680 (+12.5%) | 0 -> 0 (0.0%) | - -> - |
| examples/traffic_light.velo / native | 350 -> 790 (+125.7%) | 350 -> 790 (+125.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/tuples.velo / vm | 16750 -> 16460 (-1.7%) | 16750 -> 16460 (-1.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/tuples.velo / native | 1740 -> 2400 (+37.9%) | 1740 -> 2400 (+37.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/types.velo / vm | 15000 -> 14900 (-0.7%) | 15000 -> 14900 (-0.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/types.velo / native | 1060 -> 1690 (+59.4%) | 1060 -> 1690 (+59.4%) | 0 -> 0 (0.0%) | - -> - |
| examples/valuetask_in_async.velo / vm | 16120 -> 18330 (+13.7%) | 16120 -> 18330 (+13.7%) | 0 -> 0 (0.0%) | 1100 -> 1590 (+44.5%) |
| examples/valuetask_in_async.velo / native | 2540 -> 4380 (+72.4%) | 2540 -> 4380 (+72.4%) | 0 -> 0 (0.0%) | 1030 -> 1060 (+2.9%) |
| examples/varargs.velo / vm | 20950 -> 23200 (+10.7%) | 20950 -> 23200 (+10.7%) | 0 -> 0 (0.0%) | - -> - |
| examples/varargs.velo / native | 6720 -> 7400 (+10.1%) | 6720 -> 7400 (+10.1%) | 0 -> 0 (0.0%) | - -> - |
| examples/write_file.velo / vm | 50280 -> 49330 (-1.9%) | 50280 -> 49330 (-1.9%) | 0 -> 0 (0.0%) | - -> - |
| examples/write_file.velo / native | 52230 -> 56650 (+8.5%) | 52230 -> 56650 (+8.5%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/call_scope_loop.velo / vm | new | new | new | new |
| tests/rss/call_scope_loop.velo / native | new | new | new | new |
| tests/rss/carried_field.velo / vm | new | new | new | new |
| tests/rss/carried_field.velo / native | new | new | new | new |
| tests/rss/carry_64k.velo / vm | new | new | new | new |
| tests/rss/carry_64k.velo / native | new | new | new | new |
| tests/rss/carry_inner_kept.velo / vm | new | new | new | new |
| tests/rss/carry_inner_kept.velo / native | new | new | new | new |
| tests/rss/coop_for_fstring_loop.velo / vm | new | new | new | new |
| tests/rss/coop_for_fstring_loop.velo / native | new | new | new | new |
| tests/rss/cycle_widen_trees.velo / vm | new | new | new | new |
| tests/rss/cycle_widen_trees.velo / native | new | new | new | new |
| tests/rss/dict_cell_loop.velo / vm | 400681767 -> 422005585 (+5.3%) | 400681767 -> 422005585 (+5.3%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/dict_cell_loop.velo / native | 194829845 -> 223215417 (+14.6%) | 194829845 -> 223215417 (+14.6%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/dunder_unrelated_loop.velo / vm | new | new | new | new |
| tests/rss/dunder_unrelated_loop.velo / native | new | new | new | new |
| tests/rss/exit_edge_loop.velo / vm | new | new | new | new |
| tests/rss/exit_edge_loop.velo / native | new | new | new | new |
| tests/rss/extern_borrow_loop.velo / vm | new | new | new | new |
| tests/rss/extern_borrow_loop.velo / native | new | new | new | new |
| tests/rss/fan_out.velo / vm | 512 -> 512 (+0.0%) | 87526768 -> 84635576 (-3.3%) | 1 -> 1 (+0.0%) | 87563448 -> 84673655 (-3.3%) |
| tests/rss/fan_out.velo / native | 64 -> 64 (+0.0%) | 1249433 -> 1388314 (+11.1%) | 0 -> 0 (0.0%) | 1247553 -> 1384364 (+11.0%) |
| tests/rss/frame_depth.velo / vm | 620866545 -> 640343906 (+3.1%) | 620866545 -> 640343906 (+3.1%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/frame_depth.velo / native | - -> - | - -> - | 0 -> 0 (0.0%) | - -> - |
| tests/rss/gen_body_loop.velo / vm | 105570443 -> 109221576 (+3.5%) | 105570443 -> 109221576 (+3.5%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/gen_body_loop.velo / native | 93654734 -> 83348941 (-11.0%) | 93654734 -> 83348941 (-11.0%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/gen_fallible_pull.velo / vm | new | new | new | new |
| tests/rss/gen_fallible_pull.velo / native | new | new | new | new |
| tests/rss/gen_instance_break.velo / vm | 43916579 -> 53697065 (+22.3%) | 43916579 -> 53697065 (+22.3%) | 0 -> 1 (n/a) | - -> - |
| tests/rss/gen_instance_break.velo / native | 35426088 -> 31565212 (-10.9%) | 35426088 -> 31565212 (-10.9%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/gen_instance_only.velo / vm | 35243218 -> 40340002 (+14.5%) | 35243218 -> 40340002 (+14.5%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/gen_instance_only.velo / native | 25889924 -> 24391739 (-5.8%) | 25889924 -> 24391739 (-5.8%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/gen_instance_propagate.velo / vm | new | new | new | new |
| tests/rss/gen_instance_propagate.velo / native | new | new | new | new |
| tests/rss/gen_instance_return.velo / vm | 31336878 -> 36768970 (+17.3%) | 31336878 -> 36768970 (+17.3%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/gen_instance_return.velo / native | 19923470 -> 19232103 (-3.5%) | 19923470 -> 19232103 (-3.5%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/gen_instances.velo / vm | 36433411 -> 39377238 (+8.1%) | 36433411 -> 39377238 (+8.1%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/gen_instances.velo / native | 24604022 -> 23054735 (-6.3%) | 24604022 -> 23054735 (-6.3%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/header_range_break_loop.velo / vm | new | new | new | new |
| tests/rss/header_range_break_loop.velo / native | new | new | new | new |
| tests/rss/header_range_fail_loop.velo / vm | new | new | new | new |
| tests/rss/header_range_fail_loop.velo / native | new | new | new | new |
| tests/rss/header_range_loop.velo / vm | new | new | new | new |
| tests/rss/header_range_loop.velo / native | new | new | new | new |
| tests/rss/header_range_return_loop.velo / vm | new | new | new | new |
| tests/rss/header_range_return_loop.velo / native | new | new | new | new |
| tests/rss/keyed_loop.velo / vm | 938995287 -> 982122390 (+4.6%) | 938995287 -> 982122390 (+4.6%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/keyed_loop.velo / native | 602449939 -> 714930929 (+18.7%) | 602449939 -> 714930929 (+18.7%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/list_cell_append_1m.velo / vm | 103116197 -> 98813082 (-4.2%) | 103116197 -> 98813082 (-4.2%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/list_cell_append_1m.velo / native | 17209863 -> 14869929 (-13.6%) | 17209863 -> 14869929 (-13.6%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/list_cell_replace_loop.velo / vm | 46843806 -> 48525849 (+3.6%) | 46843806 -> 48525849 (+3.6%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/list_cell_replace_loop.velo / native | 13286553 -> 14579417 (+9.7%) | 13286553 -> 14579417 (+9.7%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/list_grow_turns.velo / vm | new | new | new | new |
| tests/rss/list_grow_turns.velo / native | new | new | new | new |
| tests/rss/list_slice_loop.velo / vm | new | new | new | new |
| tests/rss/list_slice_loop.velo / native | new | new | new | new |
| tests/rss/list_slots_1m.velo / vm | 602300389 -> 546739331 (-9.2%) | 602300389 -> 546739331 (-9.2%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/list_slots_1m.velo / native | 51196238 -> 34328732 (-32.9%) | 51196238 -> 34328732 (-32.9%) | 1 -> 0 (-100.0%) | - -> - |
| tests/rss/ll_accumulator.velo / vm | new | new | new | new |
| tests/rss/ll_accumulator.velo / native | new | new | new | new |
| tests/rss/ll_accumulator_param.velo / vm | new | new | new | new |
| tests/rss/ll_accumulator_param.velo / native | new | new | new | new |
| tests/rss/ll_call_fall_off.velo / vm | new | new | new | new |
| tests/rss/ll_call_fall_off.velo / native | new | new | new | new |
| tests/rss/ll_call_list.velo / vm | new | new | new | new |
| tests/rss/ll_call_list.velo / native | new | new | new | new |
| tests/rss/ll_call_scope.velo / vm | new | new | new | new |
| tests/rss/ll_call_scope.velo / native | new | new | new | new |
| tests/rss/ll_dict_str_keys.velo / vm | new | new | new | new |
| tests/rss/ll_dict_str_keys.velo / native | new | new | new | new |
| tests/rss/ll_index_ring.velo / vm | new | new | new | new |
| tests/rss/ll_index_ring.velo / native | new | new | new | new |
| tests/rss/ll_list_append.velo / vm | new | new | new | new |
| tests/rss/ll_list_append.velo / native | new | new | new | new |
| tests/rss/ll_param_list.velo / vm | new | new | new | new |
| tests/rss/ll_param_list.velo / native | new | new | new | new |
| tests/rss/ll_set_add.velo / vm | new | new | new | new |
| tests/rss/ll_set_add.velo / native | new | new | new | new |
| tests/rss/nested_index_callee.velo / vm | 25320 -> 23320 (-7.9%) | 25320 -> 23320 (-7.9%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/nested_index_callee.velo / native | 7970 -> 14630 (+83.6%) | 7970 -> 14630 (+83.6%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/nested_inner_rewind.velo / vm | new | new | new | new |
| tests/rss/nested_inner_rewind.velo / native | new | new | new | new |
| tests/rss/nested_str_calls.velo / vm | 22421 -> 25950 (+15.7%) | 22421 -> 25950 (+15.7%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/nested_str_calls.velo / native | 7440 -> 6350 (-14.7%) | 7440 -> 6350 (-14.7%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/recv_loop.velo / vm | 35177968 -> 36446589 (+3.6%) | 35177968 -> 36446589 (+3.6%) | 0 -> 0 (0.0%) | 8615081 -> 9489540 (+10.2%) |
| tests/rss/recv_loop.velo / native | 28719762 -> 25861484 (-10.0%) | 28719762 -> 25861484 (-10.0%) | 0 -> 0 (0.0%) | 3619489 -> 4570365 (+26.3%) |
| tests/rss/select_loop.velo / vm | 1024 -> 1024 (+0.0%) | 149990 -> 23880 (-84.1%) | 0 -> 0 (0.0%) | 128 -> 128 (+0.0%) |
| tests/rss/select_loop.velo / native | 256 -> 256 (+0.0%) | 25120 -> 17370 (-30.9%) | 0 -> 0 (0.0%) | 128 -> 128 (+0.0%) |
| tests/rss/self_call_loop.velo / vm | new | new | new | new |
| tests/rss/self_call_loop.velo / native | new | new | new | new |
| tests/rss/shared_dict_str_keys.velo / vm | new | new | new | new |
| tests/rss/shared_dict_str_keys.velo / native | new | new | new | new |
| tests/rss/spawn_await_loop.velo / vm | 1024 -> 1024 (+0.0%) | 108360 -> 155400 (+43.4%) | 0 -> 0 (0.0%) | 128 -> 128 (+0.0%) |
| tests/rss/spawn_await_loop.velo / native | 256 -> 256 (+0.0%) | 14260 -> 21880 (+53.4%) | 0 -> 0 (0.0%) | 128 -> 128 (+0.0%) |
| tests/rss/spawn_await_str_loop.velo / vm | 1024 -> 1024 (+0.0%) | 147290 -> 31501 (-78.6%) | 0 -> 0 (0.0%) | 128 -> 128 (+0.0%) |
| tests/rss/spawn_await_str_loop.velo / native | 512 -> 512 (+0.0%) | 34750 -> 26090 (-24.9%) | 0 -> 0 (0.0%) | 128 -> 128 (+0.0%) |
| tests/rss/stdout_redirect_fds.velo / vm | new | new | new | new |
| tests/rss/stdout_redirect_fds.velo / native | new | new | new | new |
| tests/rss/stdout_slot_loop.velo / vm | new | new | new | new |
| tests/rss/stdout_slot_loop.velo / native | new | new | new | new |
| tests/rss/str_append_loop.velo / vm | new | new | new | new |
| tests/rss/str_append_loop.velo / native | new | new | new | new |
| tests/rss/str_loop.velo / vm | 235066655 -> 243534963 (+3.6%) | 235066655 -> 243534963 (+3.6%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/str_loop.velo / native | 252771769 -> 199488100 (-21.1%) | 252771769 -> 199488100 (-21.1%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/struct_cells_1m.velo / vm | 165418862 -> 163585253 (-1.1%) | 165418862 -> 163585253 (-1.1%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/struct_cells_1m.velo / native | 31837149 -> 30517329 (-4.1%) | 31837149 -> 30517329 (-4.1%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/struct_chan_inflight_1m.velo / vm | 153605412 -> 169205971 (+10.2%) | 153605412 -> 169205971 (+10.2%) | 2 -> 2 (+0.0%) | 153673952 -> 169275242 (+10.2%) |
| tests/rss/struct_chan_inflight_1m.velo / native | 126953346 -> 150718751 (+18.7%) | 126953346 -> 150718751 (+18.7%) | 2 -> 2 (+0.0%) | 126959106 -> 150723391 (+18.7%) |
| tests/rss/struct_slots_1m.velo / vm | 103772639 -> 98922803 (-4.7%) | 103772639 -> 98922803 (-4.7%) | 1 -> 1 (+0.0%) | - -> - |
| tests/rss/struct_slots_1m.velo / native | 14417366 -> 13499024 (-6.4%) | 14417366 -> 13499024 (-6.4%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/tuple_pairs.velo / vm | 31184447 -> 32041504 (+2.7%) | 31184447 -> 32041504 (+2.7%) | 0 -> 0 (0.0%) | - -> - |
| tests/rss/tuple_pairs.velo / native | 4310430 -> 4265254 (-1.0%) | 4310430 -> 4265254 (-1.0%) | 0 -> 0 (0.0%) | - -> - |

## declines

Status: ok, 10s.

Full output: [`declines-20261115T152650Z.md`](declines-20261115T152650Z.md)

### domain.velo C-backend decline census (gitea #326)

Programs considered: **280**
  - native (fully lowers): **241**
  - declined (at least one gate refused): **0**
  - other outcome (skipped/error/killed): **39**

#### By category

| category | native | declined | other | total |
|---|---|---|---|---|
| apps_velo | 3 | 0 | 0 | 3 |
| examples | 216 | 0 | 0 | 216 |
| lang_cases | 0 | 0 | 1 | 1 |
| modules | 22 | 0 | 0 | 22 |
| stdlib | 0 | 0 | 38 | 38 |

#### Outcomes

| outcome | count |
|---|---|
| native | 241 |
| skip_no_entrypoint | 38 |
| skip_not_swept_this_run | 1 |

#### Decline rules, by DECLINE-RECORD count (a program's cascade counts once per gate, not once per program)

| rule | count | message | example programs |
|---|---|---|---|



## compiler

Status: ok, 104s.

Full output: [`compiler-20261115T153301Z.md`](compiler-20261115T153301Z.md)

| Field | Value |
|---|---|
| Timed emit repeats | 3 (median) |
| C compile | cc, tools/codegen_parity.cflags + -O2, compile+link |

check_ms is the front end plus the recording check (`--why-not-rewind`, no backend); emit_ms adds the C backend; cc_ms is one caged compile+link of the emitted C plus the codegen driver (it includes the cage's ~100 ms scope startup). A report, not a gate. Raw numbers: `compiler-20261115T153301Z.tsv`.

Totals over 216 compiled program(s): check 1762 ms, emit 2413 ms, C 290220 lines / 12743248 bytes, cc 69677 ms, binaries 58911960 bytes. 0 declined, 0 other non-ok.

| Program | Status | Check ms | Emit ms | C lines | C bytes | cc ms | Binary bytes |
|---|---|---|---|---|---|---|---|
| examples/ack.velo | ok | 5 | 5 | 76 | 2207 | 93 | 235544 |
| examples/align.velo | ok | 5 | 6 | 559 | 21002 | 168 | 249248 |
| examples/args_echo.velo | ok | 5 | 5 | 127 | 4944 | 261 | 261200 |
| examples/arithmetic.velo | ok | 5 | 5 | 121 | 4169 | 98 | 244376 |
| examples/array.velo | ok | 6 | 6 | 570 | 23288 | 327 | 270448 |
| examples/array_cross_container.velo | ok | 6 | 8 | 2100 | 82408 | 515 | 292248 |
| examples/array_cross_region.velo | ok | 5 | 6 | 1290 | 49627 | 353 | 271248 |
| examples/array_iteration.velo | ok | 6 | 6 | 333 | 12957 | 295 | 265976 |
| examples/async_await_loop.velo | ok | 5 | 6 | 387 | 13968 | 145 | 244608 |
| examples/async_await_reread.velo | ok | 5 | 6 | 375 | 13452 | 146 | 244608 |
| examples/async_await_scalar.velo | ok | 6 | 6 | 565 | 20725 | 159 | 248760 |
| examples/async_await_string.velo | ok | 5 | 5 | 458 | 17186 | 172 | 248976 |
| examples/async_bare_container.velo | ok | 5 | 6 | 488 | 18733 | 249 | 253568 |
| examples/async_bare_list.velo | ok | 6 | 6 | 483 | 18362 | 188 | 249104 |
| examples/async_bare_struct_containers.velo | ok | 5 | 6 | 842 | 33155 | 307 | 266208 |
| examples/async_file.velo | ok | 5 | 5 | 440 | 17396 | 309 | 273824 |
| examples/async_grandchild_byref_arg.velo | ok | 5 | 5 | 734 | 28118 | 211 | 253288 |
| examples/async_grandchildren.velo | ok | 5 | 6 | 819 | 31381 | 199 | 252984 |
| examples/async_guard.velo | ok | 5 | 6 | 376 | 12906 | 137 | 244296 |
| examples/async_match_collection.velo | ok | 5 | 6 | 271 | 9313 | 192 | 248584 |
| examples/async_math.velo | ok | 6 | 6 | 165 | 5268 | 109 | 239888 |
| examples/async_method.velo | ok | 5 | 6 | 575 | 21630 | 300 | 266072 |
| examples/async_nested_domains.velo | ok | 5 | 6 | 582 | 21711 | 170 | 248720 |
| examples/async_range.velo | ok | 5 | 6 | 176 | 5723 | 107 | 239888 |
| examples/async_struct.velo | ok | 6 | 6 | 256 | 8698 | 117 | 240032 |
| examples/async_struct_boundary.velo | ok | 5 | 6 | 504 | 19068 | 170 | 249016 |
| examples/async_struct_container.velo | ok | 5 | 6 | 525 | 20654 | 271 | 257688 |
| examples/async_struct_dict.velo | ok | 5 | 6 | 589 | 23261 | 273 | 257712 |
| examples/async_struct_graph.velo | ok | 6 | 6 | 642 | 23655 | 213 | 253360 |
| examples/async_struct_list.velo | ok | 6 | 6 | 504 | 20203 | 246 | 257440 |
| examples/async_struct_str.velo | ok | 5 | 6 | 509 | 19357 | 180 | 249080 |
| examples/async_struct_tree.velo | ok | 6 | 6 | 601 | 22807 | 247 | 253352 |
| examples/async_tally.velo | ok | 5 | 5 | 207 | 7206 | 195 | 248552 |
| examples/autograd_basic.velo | ok | 61 | 62 | 433 | 16826 | 307 | 266224 |
| examples/axis_reductions.velo | ok | 5 | 6 | 751 | 31969 | 456 | 287272 |
| examples/binary_trees.velo | ok | 5 | 6 | 213 | 8040 | 115 | 240096 |
| examples/bits.velo | ok | 6 | 6 | 321 | 14603 | 293 | 270216 |
| examples/booleans.velo | ok | 5 | 6 | 109 | 3775 | 99 | 235744 |
| examples/bubblesort.velo | ok | 5 | 6 | 246 | 10348 | 137 | 244104 |
| examples/bytes_basics.velo | ok | 5 | 6 | 426 | 16478 | 327 | 269944 |
| examples/calc_flat.velo | ok | 6 | 7 | 992 | 43256 | 439 | 282640 |
| examples/chan_bounded.velo | ok | 6 | 5 | 558 | 20315 | 159 | 248760 |
| examples/chan_close.velo | ok | 5 | 5 | 184 | 6130 | 108 | 239888 |
| examples/chan_domain_match.velo | ok | 6 | 6 | 888 | 32895 | 210 | 253640 |
| examples/chan_forwarder.velo | ok | 6 | 5 | 816 | 30711 | 201 | 253520 |
| examples/chan_owner_backpressure.velo | ok | 6 | 6 | 476 | 17314 | 156 | 248680 |
| examples/chan_owner_feeds.velo | ok | 6 | 6 | 462 | 16765 | 141 | 248680 |
| examples/chan_owner_recv.velo | ok | 5 | 6 | 390 | 13806 | 133 | 244256 |
| examples/chan_producer_branches.velo | ok | 6 | 6 | 598 | 22089 | 167 | 248760 |
| examples/chan_recv_byref.velo | ok | 5 | 5 | 647 | 24340 | 190 | 249352 |
| examples/chan_sync_helper.velo | ok | 5 | 6 | 447 | 16195 | 152 | 248720 |
| examples/chan_two_consumers.velo | ok | 5 | 6 | 663 | 24523 | 178 | 248856 |
| examples/channels.velo | ok | 5 | 5 | 591 | 22009 | 163 | 248856 |
| examples/char_result.velo | ok | 5 | 5 | 61 | 1829 | 103 | 235504 |
| examples/classifier_serve.velo | ok | 86 | 170 | 26732 | 1256330 | 3486 | 743320 |
| examples/classifier_train.velo | ok | 80 | 102 | 10539 | 546980 | 1591 | 432176 |
| examples/closures.velo | ok | 5 | 6 | 354 | 16176 | 302 | 266048 |
| examples/command_args.velo | ok | 5 | 5 | 148 | 5897 | 142 | 239920 |
| examples/command_dispatch.velo | ok | 5 | 6 | 214 | 7177 | 123 | 244224 |
| examples/compile_reflection.velo | ok | 6 | 6 | 343 | 11961 | 264 | 261432 |
| examples/comprehension_iterables.velo | ok | 5 | 6 | 204 | 8581 | 198 | 248632 |
| examples/comprehensions.velo | ok | 6 | 6 | 203 | 8128 | 180 | 244344 |
| examples/concurrency.velo | ok | 5 | 6 | 302 | 11057 | 128 | 244208 |
| examples/const_generics.velo | ok | 6 | 6 | 184 | 6947 | 269 | 261568 |
| examples/const_tables.velo | ok | 5 | 6 | 235 | 9934 | 252 | 256824 |
| examples/control_flow.velo | ok | 6 | 6 | 81 | 2202 | 90 | 235592 |
| examples/coop_for.velo | ok | 6 | 6 | 87 | 2657 | 93 | 235504 |
| examples/coop_for_list.velo | ok | 5 | 6 | 142 | 4967 | 106 | 235832 |
| examples/coop_index_scan.velo | ok | 6 | 6 | 188 | 6399 | 126 | 240112 |
| examples/coop_loop.velo | ok | 5 | 6 | 87 | 2647 | 88 | 235504 |
| examples/coop_scan.velo | ok | 5 | 5 | 133 | 4341 | 110 | 235848 |
| examples/coop_search.velo | ok | 6 | 6 | 161 | 5346 | 99 | 235696 |
| examples/coop_set.velo | ok | 5 | 6 | 185 | 6571 | 159 | 244304 |
| examples/copy_on_write.velo | ok | 5 | 6 | 461 | 17225 | 171 | 249040 |
| examples/cuda_hello.velo | ok | 9 | 12 | 4681 | 206849 | 654 | 318984 |
| examples/dataflow.velo | ok | 5 | 6 | 425 | 15600 | 153 | 248680 |
| examples/datasets_demo.velo | ok | 9 | 14 | 3123 | 141423 | 807 | 330416 |
| examples/datetime.velo | ok | 7 | 9 | 2372 | 104774 | 447 | 291840 |
| examples/default_args.velo | ok | 6 | 6 | 182 | 7893 | 300 | 265408 |
| examples/deferred_gate.velo | ok | 5 | 6 | 760 | 28901 | 332 | 274888 |
| examples/derive.velo | ok | 6 | 6 | 493 | 20278 | 327 | 270504 |
| examples/derive_iter.velo | ok | 23 | 25 | 1946 | 90372 | 457 | 286816 |
| examples/derive_name.velo | ok | 5 | 6 | 210 | 8378 | 299 | 261120 |
| examples/dict_compare.velo | ok | 5 | 6 | 223 | 8708 | 216 | 252888 |
| examples/dict_int_match.velo | ok | 6 | 6 | 122 | 4169 | 159 | 239968 |
| examples/dict_int_mutate.velo | ok | 6 | 6 | 172 | 6693 | 171 | 244248 |
| examples/dicts.velo | ok | 6 | 5 | 142 | 5176 | 179 | 248480 |
| examples/domain_deadline.velo | ok | 6 | 5 | 675 | 25755 | 326 | 274648 |
| examples/domain_escape_error.velo | ok | 5 | 6 | 1098 | 43984 | 384 | 278944 |
| examples/domain_in_loop.velo | ok | 6 | 6 | 373 | 13597 | 146 | 244624 |
| examples/domain_sleep.velo | ok | 5 | 6 | 385 | 13836 | 141 | 244624 |
| examples/dotted.velo | ok | 6 | 6 | 124 | 4286 | 106 | 240000 |
| examples/double_buffer.velo | ok | 6 | 7 | 796 | 30071 | 359 | 278792 |
| examples/echo_server.velo | ok | 6 | 6 | 1355 | 52706 | 426 | 307048 |
| examples/elementwise_kernels.velo | ok | 19 | 19 | 559 | 24669 | 358 | 274712 |
| examples/entry_fallible_str_faults.velo | ok | 5 | 6 | 271 | 9990 | 289 | 265400 |
| examples/entry_none_result.velo | ok | 5 | 5 | 100 | 3762 | 241 | 260976 |
| examples/enum_main.velo | ok | 5 | 5 | 65 | 1934 | 89 | 235544 |
| examples/enums.velo | ok | 6 | 6 | 76 | 2456 | 91 | 235552 |
| examples/errors.velo | ok | 5 | 6 | 358 | 13356 | 266 | 261240 |
| examples/escape_join.velo | ok | 6 | 6 | 1236 | 48405 | 389 | 279064 |
| examples/expr_tree.velo | ok | 5 | 6 | 349 | 14149 | 131 | 239880 |
| examples/extern_bool.velo | ok | 6 | 6 | 149 | 5908 | 268 | 261416 |
| examples/extern_out.velo | ok | 6 | 6 | 332 | 10886 | 117 | 240064 |
| examples/extern_view.velo | ok | 5 | 5 | 383 | 20820 | 271 | 261552 |
| examples/fallible_generator.velo | ok | 5 | 6 | 733 | 27784 | 172 | 248616 |
| examples/fallible_tuple.velo | ok | 6 | 6 | 1151 | 46628 | 243 | 257496 |
| examples/fanout.velo | ok | 6 | 6 | 383 | 13838 | 147 | 244624 |
| examples/fanout_list.velo | ok | 6 | 5 | 469 | 17310 | 162 | 249048 |
| examples/field_defaults.velo | ok | 5 | 6 | 186 | 6484 | 119 | 244160 |
| examples/flags_enum.velo | ok | 6 | 6 | 88 | 2811 | 97 | 235552 |
| examples/function_value_tables.velo | ok | 6 | 6 | 818 | 39217 | 386 | 275040 |
| examples/functions.velo | ok | 5 | 5 | 80 | 2279 | 112 | 235616 |
| examples/gather_sum.velo | ok | 6 | 6 | 374 | 13673 | 147 | 244624 |
| examples/generator_tasks.velo | ok | 5 | 6 | 366 | 13013 | 140 | 244336 |
| examples/generic_struct_cross.velo | ok | 5 | 6 | 485 | 18191 | 167 | 249008 |
| examples/generic_struct_graph_cross.velo | ok | 5 | 6 | 568 | 23238 | 230 | 253384 |
| examples/generics.velo | ok | 6 | 6 | 219 | 7461 | 130 | 244224 |
| examples/grad_descent.velo | ok | 66 | 65 | 777 | 34151 | 467 | 287712 |
| examples/http_counter.velo | ok | 27 | 92 | 22736 | 1039104 | 2828 | 631072 |
| examples/http_hello.velo | ok | 27 | 73 | 17661 | 805201 | 2203 | 554272 |
| examples/http_parse.velo | ok | 25 | 29 | 2880 | 140523 | 652 | 311728 |
| examples/http_response.velo | ok | 26 | 31 | 4690 | 210849 | 706 | 339120 |
| examples/http_routes.velo | ok | 28 | 94 | 21897 | 1002709 | 2762 | 618600 |
| examples/http_stats.velo | ok | 37 | 99 | 21079 | 965418 | 2663 | 779880 |
| examples/inline_await.velo | ok | 5 | 6 | 382 | 14021 | 140 | 244624 |
| examples/lambda_in_async.velo | ok | 5 | 6 | 666 | 27160 | 203 | 253512 |
| examples/linked_list.velo | ok | 5 | 5 | 224 | 8026 | 110 | 240000 |
| examples/list_of_sums.velo | ok | 6 | 6 | 804 | 31512 | 255 | 257432 |
| examples/list_str_compare.velo | ok | 6 | 6 | 83 | 3607 | 157 | 239920 |
| examples/lists.velo | ok | 5 | 6 | 144 | 5055 | 118 | 240048 |
| examples/macro_item.velo | ok | 17 | 18 | 324 | 11444 | 285 | 261456 |
| examples/macro_procedural.velo | ok | 17 | 18 | 117 | 4676 | 254 | 261104 |
| examples/macro_template.velo | ok | 6 | 5 | 144 | 6018 | 267 | 261208 |
| examples/mandelbrot.velo | ok | 5 | 6 | 208 | 8397 | 107 | 235744 |
| examples/match_captures.velo | ok | 5 | 6 | 284 | 9757 | 122 | 235832 |
| examples/match_park.velo | ok | 5 | 6 | 177 | 5680 | 98 | 235696 |
| examples/match_strings.velo | ok | 5 | 6 | 167 | 6633 | 151 | 239936 |
| examples/math.velo | ok | 6 | 6 | 134 | 4623 | 108 | 240000 |
| examples/matmul.velo | ok | 7 | 7 | 1025 | 43523 | 439 | 287672 |
| examples/mixed_native.velo | ok | 6 | 6 | 262 | 8590 | 127 | 240072 |
| examples/model_roundtrip.velo | ok | 13 | 17 | 2844 | 136438 | 791 | 322096 |
| examples/multi_generic_struct_cross.velo | ok | 5 | 5 | 534 | 20053 | 174 | 249016 |
| examples/mutable_lists.velo | ok | 5 | 5 | 220 | 8229 | 110 | 244104 |
| examples/named_loop_async.velo | ok | 6 | 6 | 951 | 37265 | 364 | 279040 |
| examples/named_loop_sync.velo | ok | 6 | 6 | 830 | 47465 | 338 | 274232 |
| examples/nested_generic_box.velo | ok | 5 | 6 | 344 | 13636 | 269 | 261408 |
| examples/nested_generics.velo | ok | 5 | 6 | 281 | 10641 | 194 | 248520 |
| examples/nqueens.velo | ok | 5 | 6 | 294 | 11153 | 134 | 244184 |
| examples/one_liners.velo | ok | 5 | 6 | 108 | 3365 | 101 | 235768 |
| examples/operators.velo | ok | 5 | 5 | 143 | 4868 | 102 | 235744 |
| examples/parallel_for_capture.velo | ok | 5 | 6 | 461 | 17484 | 163 | 244904 |
| examples/parallel_for_min.velo | ok | 5 | 6 | 406 | 14975 | 152 | 244848 |
| examples/parallel_for_nd.velo | ok | 6 | 6 | 511 | 19304 | 186 | 249136 |
| examples/paths.velo | ok | 7 | 10 | 2188 | 90574 | 590 | 304472 |
| examples/pattern_matching.velo | ok | 6 | 6 | 388 | 12507 | 145 | 240232 |
| examples/poll_loop.velo | ok | 5 | 6 | 143 | 4488 | 99 | 235696 |
| examples/print.velo | ok | 5 | 5 | 407 | 17493 | 402 | 278904 |
| examples/priority.velo | ok | 6 | 7 | 2458 | 92950 | 520 | 305312 |
| examples/protocol_await_result.velo | ok | 5 | 5 | 737 | 28699 | 217 | 253344 |
| examples/protocol_in_async.velo | ok | 6 | 6 | 629 | 23619 | 166 | 249176 |
| examples/protocol_list.velo | ok | 6 | 6 | 331 | 12022 | 129 | 244248 |
| examples/protocol_select.velo | ok | 6 | 5 | 779 | 30164 | 219 | 253344 |
| examples/protocol_spawn_arg.velo | ok | 6 | 6 | 723 | 27858 | 212 | 253344 |
| examples/query_as_demo.velo | ok | 27 | 28 | 1126 | 47538 | 419 | 287480 |
| examples/random.velo | ok | 6 | 6 | 389 | 14233 | 137 | 244384 |
| examples/range.velo | ok | 5 | 6 | 173 | 6610 | 104 | 239888 |
| examples/raw_socket.velo | ok | 6 | 6 | 1655 | 65940 | 446 | 311248 |
| examples/read_input.velo | ok | 5 | 5 | 199 | 7932 | 283 | 269640 |
| examples/refine_narrow.velo | ok | 6 | 5 | 229 | 8592 | 145 | 239960 |
| examples/refine_of.velo | ok | 6 | 6 | 489 | 19418 | 158 | 248536 |
| examples/reflection.velo | ok | 6 | 6 | 86 | 2749 | 102 | 235784 |
| examples/regex.velo | ok | 6 | 7 | 379 | 14769 | 188 | 291424 |
| examples/secrets.velo | ok | 5 | 7 | 449 | 15998 | 123 | 240536 |
| examples/select.velo | ok | 6 | 6 | 458 | 16739 | 153 | 248672 |
| examples/select_multi_byref.velo | ok | 5 | 6 | 597 | 23017 | 327 | 270152 |
| examples/select_multi_byref_loop.velo | ok | 5 | 6 | 606 | 23535 | 340 | 270320 |
| examples/select_typed_cases.velo | ok | 6 | 6 | 666 | 25175 | 205 | 253264 |
| examples/sets.velo | ok | 5 | 6 | 70 | 2346 | 148 | 240024 |
| examples/shapes.velo | ok | 6 | 6 | 294 | 10526 | 118 | 240120 |
| examples/shared_counter.velo | ok | 5 | 6 | 469 | 18344 | 306 | 402824 |
| examples/sizeof.velo | ok | 5 | 6 | 146 | 4475 | 105 | 235648 |
| examples/socket_accept_if.velo | ok | 6 | 6 | 1362 | 53321 | 427 | 307048 |
| examples/socket_owner_child.velo | ok | 6 | 7 | 1328 | 50202 | 269 | 281848 |
| examples/socket_struct_helper.velo | ok | 5 | 5 | 1067 | 43700 | 440 | 311712 |
| examples/socket_write_after_close.velo | ok | 6 | 7 | 1321 | 51563 | 268 | 281800 |
| examples/sort.velo | ok | 6 | 7 | 771 | 29929 | 211 | 252752 |
| examples/sql_parse_demo.velo | ok | 10 | 14 | 3647 | 188321 | 715 | 330568 |
| examples/sqlite3.velo | ok | 6 | 8 | 956 | 35823 | 209 | 253608 |
| examples/str_comprehensions.velo | ok | 5 | 6 | 180 | 7560 | 186 | 248720 |
| examples/str_enum.velo | ok | 5 | 6 | 255 | 10015 | 305 | 265448 |
| examples/string_methods.velo | ok | 6 | 6 | 198 | 7248 | 172 | 248296 |
| examples/strings.velo | ok | 5 | 5 | 166 | 5945 | 155 | 244384 |
| examples/struct_invariant.velo | ok | 6 | 7 | 913 | 40575 | 219 | 252936 |
| examples/structs.velo | ok | 6 | 6 | 330 | 11525 | 265 | 261232 |
| examples/sum_await_result.velo | ok | 6 | 6 | 726 | 27943 | 221 | 253248 |
| examples/sum_in_async.velo | ok | 6 | 6 | 606 | 22007 | 159 | 248960 |
| examples/sum_select.velo | ok | 6 | 6 | 749 | 28895 | 222 | 253248 |
| examples/sum_spawn_arg.velo | ok | 6 | 6 | 795 | 30572 | 223 | 253288 |
| examples/sys.velo | ok | 6 | 6 | 155 | 5616 | 146 | 240168 |
| examples/task_result.velo | ok | 6 | 6 | 502 | 19019 | 178 | 249048 |
| examples/tcp_echo.velo | ok | 6 | 7 | 1332 | 52133 | 429 | 307048 |
| examples/tensor_kernels.velo | ok | 6 | 7 | 851 | 41194 | 527 | 296360 |
| examples/tensor_views.velo | ok | 6 | 6 | 485 | 23193 | 371 | 274520 |
| examples/term_progress.velo | ok | 8 | 10 | 1685 | 68151 | 541 | 348072 |
| examples/text_scan.velo | ok | 5 | 6 | 196 | 7424 | 130 | 244120 |
| examples/tls_echo.velo | ok | 7 | 10 | 3847 | 154439 | 722 | 366272 |
| examples/tls_no_session.velo | ok | 6 | 6 | 647 | 25372 | 313 | 285720 |
| examples/traffic_light.velo | ok | 5 | 6 | 206 | 6653 | 102 | 239880 |
| examples/tui_top.velo | ok | 29 | 110 | 15903 | 772654 | 1888 | 566152 |
| examples/tuples.velo | ok | 5 | 5 | 241 | 8423 | 120 | 240008 |
| examples/types.velo | ok | 5 | 6 | 135 | 4662 | 112 | 248736 |
| examples/valuetask_in_async.velo | ok | 6 | 6 | 627 | 25623 | 149 | 249256 |
| examples/varargs.velo | ok | 6 | 5 | 270 | 11000 | 343 | 273816 |
| examples/write_file.velo | ok | 5 | 5 | 496 | 20077 | 325 | 273848 |
| examples/ws_echo.velo | ok | 51 | 157 | 27258 | 1230620 | 3325 | 714440 |

#### Front-end time per pass

Self time of each front-end phase (`VELO_CHECK_STATS=1`, the fastest of 3 `--why-not-rewind` runs per program), in us, over the programs that checked; a nested phase (a macro's sub-check, an f-string's sub-lex) is counted in its own row, never twice. Raw numbers: `frontend-20261115T153301Z.tsv`.

| Pass | Programs | Sum us | p50 us | p99 us |
|---|---|---|---|---|
| lex | 216 | 135017.7 | 74.8 | 8651.9 |
| parse | 216 | 30595.8 | 17.3 | 1924.4 |
| load | 216 | 7799.8 | 29.3 | 132.9 |
| meta_actions | 216 | 22.5 | 0.1 | 0.2 |
| decls | 216 | 3389.1 | 2.9 | 245.2 |
| synth | 216 | 17953.3 | 3.8 | 3100.9 |
| sigs | 216 | 29763.5 | 8.1 | 4708.8 |
| infer | 216 | 130136.5 | 3.5 | 15640.7 |
| bodies | 216 | 110991.7 | 40.1 | 9892.6 |
| mono | 216 | 1431.7 | 0.7 | 140.5 |
| defer_waits | 216 | 2724.0 | 1.4 | 211.4 |
| gen_waits | 216 | 63.5 | 0.1 | 2.5 |
| dunder_waits | 216 | 87.8 | 0.1 | 4.3 |
| dunder_readonly | 216 | 2218.3 | 1.1 | 166.1 |
| tls_ctx | 216 | 5446.4 | 2.5 | 410.4 |
| place | 216 | 18353.1 | 10.5 | 1681.5 |
| meta_check | 216 | 276.1 | 0.3 | 16.5 |
| check | 216 | 39493.5 | 12.4 | 4929.9 |
| compile | 7 | 20037.0 | 900.6 | 6510.5 |
| total | 216 | 555797.3 | 217.6 | 55917.2 |

#### Front-end budget vs 0.1.2

**FLAG: front-end total (us) grew +31.4% vs the baseline (382831.0 -> 502849.4 over 208 programs; budget 25%).** A flag, not a failure.

#### Delta vs 0.1.2

Baseline: `compiler-20261030T182248Z.tsv`. Cells are baseline -> current. A report, not a gate.

| Key | check_ms | emit_ms | c_bytes | cc_ms | bin_bytes |
|---|---|---|---|---|---|
| examples/ack.velo | 5 -> 5 (+0.0%) | 5 -> 5 (+0.0%) | 1900 -> 2207 (+16.2%) | 101 -> 93 (-7.9%) | 169144 -> 235544 (+39.3%) |
| examples/align.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 18831 -> 21002 (+11.5%) | 171 -> 168 (-1.8%) | 178576 -> 249248 (+39.6%) |
| examples/args_echo.velo | 5 -> 5 (+0.0%) | 6 -> 5 (-16.7%) | 4861 -> 4944 (+1.7%) | 257 -> 261 (+1.6%) | 191048 -> 261200 (+36.7%) |
| examples/arithmetic.velo | 5 -> 5 (+0.0%) | 5 -> 5 (+0.0%) | 4079 -> 4169 (+2.2%) | 96 -> 98 (+2.1%) | 177936 -> 244376 (+37.3%) |
| examples/array.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 22814 -> 23288 (+2.1%) | 323 -> 327 (+1.2%) | 204344 -> 270448 (+32.3%) |
| examples/array_cross_container.velo | 6 -> 6 (+0.0%) | 7 -> 8 (+14.3%) | 75970 -> 82408 (+8.5%) | 478 -> 515 (+7.7%) | 213048 -> 292248 (+37.2%) |
| examples/array_cross_region.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 44467 -> 49627 (+11.6%) | 339 -> 353 (+4.1%) | 200184 -> 271248 (+35.5%) |
| examples/array_iteration.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 12795 -> 12957 (+1.3%) | 297 -> 295 (-0.7%) | 195776 -> 265976 (+35.9%) |
| examples/async_await_loop.velo | 5 -> 5 (+0.0%) | 5 -> 6 (+20.0%) | 13667 -> 13968 (+2.2%) | 146 -> 145 (-0.7%) | 178168 -> 244608 (+37.3%) |
| examples/async_await_reread.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 13151 -> 13452 (+2.3%) | 141 -> 146 (+3.5%) | 178168 -> 244608 (+37.3%) |
| examples/async_await_scalar.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 20320 -> 20725 (+2.0%) | 166 -> 159 (-4.2%) | 178208 -> 248760 (+39.6%) |
| examples/async_await_string.velo | 5 -> 5 (+0.0%) | 5 -> 5 (+0.0%) | 15259 -> 17186 (+12.6%) | 159 -> 172 (+8.2%) | 178264 -> 248976 (+39.7%) |
| examples/async_bare_container.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 16775 -> 18733 (+11.7%) | 230 -> 249 (+8.3%) | 182856 -> 253568 (+38.7%) |
| examples/async_bare_list.velo | 5 -> 6 (+20.0%) | 5 -> 6 (+20.0%) | 16439 -> 18362 (+11.7%) | 179 -> 188 (+5.0%) | 178392 -> 249104 (+39.6%) |
| examples/async_bare_struct_containers.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 29832 -> 33155 (+11.1%) | 276 -> 307 (+11.2%) | 191312 -> 266208 (+39.1%) |
| examples/async_file.velo | 5 -> 5 (+0.0%) | 5 -> 5 (+0.0%) | 16609 -> 17396 (+4.7%) | 301 -> 309 (+2.7%) | 214272 -> 273824 (+27.8%) |
| examples/async_grandchild_byref_arg.velo | 5 -> 5 (+0.0%) | 6 -> 5 (-16.7%) | 24973 -> 28118 (+12.6%) | 210 -> 211 (+0.5%) | 182512 -> 253288 (+38.8%) |
| examples/async_grandchildren.velo | 5 -> 5 (+0.0%) | 5 -> 6 (+20.0%) | 30688 -> 31381 (+2.3%) | 199 -> 199 (+0.0%) | 182376 -> 252984 (+38.7%) |
| examples/async_guard.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 11324 -> 12906 (+14.0%) | 126 -> 137 (+8.7%) | 173688 -> 244296 (+40.7%) |
| examples/async_match_collection.velo | 6 -> 5 (-16.7%) | 5 -> 6 (+20.0%) | 8475 -> 9313 (+9.9%) | 159 -> 192 (+20.8%) | 177992 -> 248584 (+39.7%) |
| examples/async_math.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 5172 -> 5268 (+1.9%) | 99 -> 109 (+10.1%) | 169304 -> 239888 (+41.7%) |
| examples/async_method.velo | 5 -> 5 (+0.0%) | 5 -> 6 (+20.0%) | 19671 -> 21630 (+10.0%) | 295 -> 300 (+1.7%) | 195688 -> 266072 (+36.0%) |
| examples/async_nested_domains.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 21350 -> 21711 (+1.7%) | 157 -> 170 (+8.3%) | 178128 -> 248720 (+39.6%) |
| examples/async_range.velo | 5 -> 5 (+0.0%) | 5 -> 6 (+20.0%) | 5621 -> 5723 (+1.8%) | 101 -> 107 (+5.9%) | 165208 -> 239888 (+45.2%) |
| examples/async_struct.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 7925 -> 8698 (+9.8%) | 107 -> 117 (+9.3%) | 173520 -> 240032 (+38.3%) |
| examples/async_struct_boundary.velo | 5 -> 5 (+0.0%) | 5 -> 6 (+20.0%) | 16903 -> 19068 (+12.8%) | 154 -> 170 (+10.4%) | 178296 -> 249016 (+39.7%) |
| examples/async_struct_container.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 18649 -> 20654 (+10.8%) | 262 -> 271 (+3.4%) | 186976 -> 257688 (+37.8%) |
| examples/async_struct_dict.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 20309 -> 23261 (+14.5%) | 242 -> 273 (+12.8%) | 187048 -> 257712 (+37.8%) |
| examples/async_struct_graph.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 21505 -> 23655 (+10.0%) | 201 -> 213 (+6.0%) | 182632 -> 253360 (+38.7%) |
| examples/async_struct_list.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 18245 -> 20203 (+10.7%) | 238 -> 246 (+3.4%) | 186776 -> 257440 (+37.8%) |
| examples/async_struct_str.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 17202 -> 19357 (+12.5%) | 173 -> 180 (+4.0%) | 178360 -> 249080 (+39.7%) |
| examples/async_struct_tree.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 20547 -> 22807 (+11.0%) | 212 -> 247 (+16.5%) | 186768 -> 253352 (+35.7%) |
| examples/async_tally.velo | 6 -> 5 (-16.7%) | 6 -> 5 (-16.7%) | 5956 -> 7206 (+21.0%) | 154 -> 195 (+26.6%) | 177976 -> 248552 (+39.7%) |
| examples/autograd_basic.velo | 50 -> 61 (+22.0%) | 49 -> 62 (+26.5%) | 16446 -> 16826 (+2.3%) | 308 -> 307 (-0.3%) | 196024 -> 266224 (+35.8%) |
| examples/axis_reductions.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 30707 -> 31969 (+4.1%) | 444 -> 456 (+2.7%) | 212880 -> 287272 (+34.9%) |
| examples/binary_trees.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 7871 -> 8040 (+2.1%) | 105 -> 115 (+9.5%) | 173704 -> 240096 (+38.2%) |
| examples/bits.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 14077 -> 14603 (+3.7%) | 299 -> 293 (-2.0%) | 200064 -> 270216 (+35.1%) |
| examples/booleans.velo | 5 -> 5 (+0.0%) | 5 -> 6 (+20.0%) | 3691 -> 3775 (+2.3%) | 98 -> 99 (+1.0%) | 165208 -> 235744 (+42.7%) |
| examples/bubblesort.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 9714 -> 10348 (+6.5%) | 132 -> 137 (+3.8%) | 173608 -> 244104 (+40.6%) |
| examples/bytes_basics.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 14768 -> 16478 (+11.6%) | 297 -> 327 (+10.1%) | 199688 -> 269944 (+35.2%) |
| examples/calc_flat.velo | new | new | new | new | new |
| examples/chan_bounded.velo | 5 -> 6 (+20.0%) | 6 -> 5 (-16.7%) | 19904 -> 20315 (+2.1%) | 155 -> 159 (+2.6%) | 178216 -> 248760 (+39.6%) |
| examples/chan_close.velo | 5 -> 5 (+0.0%) | 6 -> 5 (-16.7%) | 6004 -> 6130 (+2.1%) | 101 -> 108 (+6.9%) | 173440 -> 239888 (+38.3%) |
| examples/chan_domain_match.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 28840 -> 32895 (+14.1%) | 181 -> 210 (+16.0%) | 182704 -> 253640 (+38.8%) |
| examples/chan_forwarder.velo | 5 -> 6 (+20.0%) | 6 -> 5 (-16.7%) | 27416 -> 30711 (+12.0%) | 188 -> 201 (+6.9%) | 182696 -> 253520 (+38.8%) |
| examples/chan_owner_backpressure.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 16977 -> 17314 (+2.0%) | 153 -> 156 (+2.0%) | 178136 -> 248680 (+39.6%) |
| examples/chan_owner_feeds.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 16416 -> 16765 (+2.1%) | 144 -> 141 (-2.1%) | 178136 -> 248680 (+39.6%) |
| examples/chan_owner_recv.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 13626 -> 13806 (+1.3%) | 139 -> 133 (-4.3%) | 173712 -> 244256 (+40.6%) |
| examples/chan_producer_branches.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 21648 -> 22089 (+2.0%) | 157 -> 167 (+6.4%) | 178216 -> 248760 (+39.6%) |
| examples/chan_recv_byref.velo | 5 -> 5 (+0.0%) | 5 -> 5 (+0.0%) | 21105 -> 24340 (+15.3%) | 173 -> 190 (+9.8%) | 178576 -> 249352 (+39.6%) |
| examples/chan_sync_helper.velo | 5 -> 5 (+0.0%) | 5 -> 6 (+20.0%) | 15864 -> 16195 (+2.1%) | 145 -> 152 (+4.8%) | 178176 -> 248720 (+39.6%) |
| examples/chan_two_consumers.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 24064 -> 24523 (+1.9%) | 167 -> 178 (+6.6%) | 178256 -> 248856 (+39.6%) |
| examples/channels.velo | 5 -> 5 (+0.0%) | 5 -> 5 (+0.0%) | 21574 -> 22009 (+2.0%) | 163 -> 163 (+0.0%) | 178256 -> 248856 (+39.6%) |
| examples/char_result.velo | 6 -> 5 (-16.7%) | 5 -> 5 (+0.0%) | 1769 -> 1829 (+3.4%) | 102 -> 103 (+1.0%) | 165008 -> 235504 (+42.7%) |
| examples/classifier_serve.velo | 50 -> 86 (+72.0%) | 119 -> 170 (+42.9%) | 1153171 -> 1256330 (+8.9%) | 3175 -> 3486 (+9.8%) | 642224 -> 743320 (+15.7%) |
| examples/classifier_train.velo | 66 -> 80 (+21.2%) | 88 -> 102 (+15.9%) | 525724 -> 546980 (+4.0%) | 1495 -> 1591 (+6.4%) | 363832 -> 432176 (+18.8%) |
| examples/closures.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 15493 -> 16176 (+4.4%) | 295 -> 302 (+2.4%) | 195888 -> 266048 (+35.8%) |
| examples/command_args.velo | 5 -> 5 (+0.0%) | 6 -> 5 (-16.7%) | 4787 -> 5897 (+23.2%) | 132 -> 142 (+7.6%) | 169464 -> 239920 (+41.6%) |
| examples/command_dispatch.velo | 5 -> 5 (+0.0%) | 5 -> 6 (+20.0%) | 6392 -> 7177 (+12.3%) | 120 -> 123 (+2.5%) | 173632 -> 244224 (+40.7%) |
| examples/compile_reflection.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 11355 -> 11961 (+5.3%) | 259 -> 264 (+1.9%) | 191232 -> 261432 (+36.7%) |
| examples/comprehension_iterables.velo | 5 -> 5 (+0.0%) | 5 -> 6 (+20.0%) | 4642 -> 8581 (+84.9%) | 172 -> 198 (+15.1%) | 177944 -> 248632 (+39.7%) |
| examples/comprehensions.velo | 5 -> 6 (+20.0%) | 5 -> 6 (+20.0%) | 7979 -> 8128 (+1.9%) | 162 -> 180 (+11.1%) | 177936 -> 244344 (+37.3%) |
| examples/concurrency.velo | 5 -> 5 (+0.0%) | 5 -> 6 (+20.0%) | 10901 -> 11057 (+1.4%) | 128 -> 128 (+0.0%) | 173664 -> 244208 (+40.6%) |
| examples/const_generics.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 6305 -> 6947 (+10.2%) | 255 -> 269 (+5.5%) | 191248 -> 261568 (+36.8%) |
| examples/const_tables.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 9494 -> 9934 (+4.6%) | 223 -> 252 (+13.0%) | 182224 -> 256824 (+40.9%) |
| examples/control_flow.velo | 5 -> 6 (+20.0%) | 5 -> 6 (+20.0%) | 2142 -> 2202 (+2.8%) | 91 -> 90 (-1.1%) | 165096 -> 235592 (+42.7%) |
| examples/coop_for.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 2591 -> 2657 (+2.5%) | 93 -> 93 (+0.0%) | 165008 -> 235504 (+42.7%) |
| examples/coop_for_list.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 4285 -> 4967 (+15.9%) | 108 -> 106 (-1.9%) | 169368 -> 235832 (+39.2%) |
| examples/coop_index_scan.velo | 6 -> 6 (+0.0%) | 5 -> 6 (+20.0%) | 5638 -> 6399 (+13.5%) | 118 -> 126 (+6.8%) | 173608 -> 240112 (+38.3%) |
| examples/coop_loop.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 2581 -> 2647 (+2.6%) | 86 -> 88 (+2.3%) | 165008 -> 235504 (+42.7%) |
| examples/coop_scan.velo | 5 -> 5 (+0.0%) | 5 -> 5 (+0.0%) | 3659 -> 4341 (+18.6%) | 112 -> 110 (-1.8%) | 169384 -> 235848 (+39.2%) |
| examples/coop_search.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 5232 -> 5346 (+2.2%) | 100 -> 99 (-1.0%) | 165160 -> 235696 (+42.7%) |
| examples/coop_set.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 3591 -> 6571 (+83.0%) | 124 -> 159 (+28.2%) | 169464 -> 244304 (+44.2%) |
| examples/copy_on_write.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 14982 -> 17225 (+15.0%) | 160 -> 171 (+6.9%) | 178328 -> 249040 (+39.7%) |
| examples/cuda_hello.velo | 8 -> 9 (+12.5%) | 13 -> 12 (-7.7%) | 202627 -> 206849 (+2.1%) | 659 -> 654 (-0.8%) | 248800 -> 318984 (+28.2%) |
| examples/dataflow.velo | 5 -> 5 (+0.0%) | 5 -> 6 (+20.0%) | 15299 -> 15600 (+2.0%) | 153 -> 153 (+0.0%) | 178136 -> 248680 (+39.6%) |
| examples/datasets_demo.velo | 8 -> 9 (+12.5%) | 11 -> 14 (+27.3%) | 130289 -> 141423 (+8.5%) | 715 -> 807 (+12.9%) | 262072 -> 330416 (+26.1%) |
| examples/datetime.velo | 7 -> 7 (+0.0%) | 9 -> 9 (+0.0%) | 83291 -> 104774 (+25.8%) | 312 -> 447 (+43.3%) | 226808 -> 291840 (+28.7%) |
| examples/default_args.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 7241 -> 7893 (+9.0%) | 281 -> 300 (+6.8%) | 195208 -> 265408 (+36.0%) |
| examples/deferred_gate.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 25747 -> 28901 (+12.2%) | 327 -> 332 (+1.5%) | 200264 -> 274888 (+37.3%) |
| examples/derive.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 20124 -> 20278 (+0.8%) | 320 -> 327 (+2.2%) | 200280 -> 270504 (+35.1%) |
| examples/derive_iter.velo | 7 -> 23 (+228.6%) | 8 -> 25 (+212.5%) | 89630 -> 90372 (+0.8%) | 520 -> 457 (-12.1%) | 220512 -> 286816 (+30.1%) |
| examples/derive_name.velo | 5 -> 5 (+0.0%) | 5 -> 6 (+20.0%) | 5598 -> 8378 (+49.7%) | 271 -> 299 (+10.3%) | 195008 -> 261120 (+33.9%) |
| examples/dict_compare.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 8511 -> 8708 (+2.3%) | 207 -> 216 (+4.3%) | 182400 -> 252888 (+38.6%) |
| examples/dict_int_match.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 3254 -> 4169 (+28.1%) | 128 -> 159 (+24.2%) | 169512 -> 239968 (+41.6%) |
| examples/dict_int_mutate.velo | 6 -> 6 (+0.0%) | 5 -> 6 (+20.0%) | 6544 -> 6693 (+2.3%) | 152 -> 171 (+12.5%) | 173752 -> 244248 (+40.6%) |
| examples/dicts.velo | 5 -> 6 (+20.0%) | 5 -> 5 (+0.0%) | 5057 -> 5176 (+2.4%) | 164 -> 179 (+9.1%) | 177976 -> 248480 (+39.6%) |
| examples/domain_deadline.velo | 6 -> 6 (+0.0%) | 6 -> 5 (-16.7%) | 22904 -> 25755 (+12.4%) | 323 -> 326 (+0.9%) | 200072 -> 274648 (+37.3%) |
| examples/domain_escape_error.velo | 6 -> 5 (-16.7%) | 5 -> 6 (+20.0%) | 40843 -> 43984 (+7.7%) | 381 -> 384 (+0.8%) | 212512 -> 278944 (+31.3%) |
| examples/domain_in_loop.velo | 6 -> 6 (+0.0%) | 5 -> 6 (+20.0%) | 13314 -> 13597 (+2.1%) | 143 -> 146 (+2.1%) | 178176 -> 244624 (+37.3%) |
| examples/domain_sleep.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 13541 -> 13836 (+2.2%) | 141 -> 141 (+0.0%) | 178176 -> 244624 (+37.3%) |
| examples/dotted.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 4214 -> 4286 (+1.7%) | 101 -> 106 (+5.0%) | 169464 -> 240000 (+41.6%) |
| examples/double_buffer.velo | 6 -> 6 (+0.0%) | 6 -> 7 (+16.7%) | 27132 -> 30071 (+10.8%) | 340 -> 359 (+5.6%) | 204192 -> 278792 (+36.5%) |
| examples/echo_server.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 47674 -> 52706 (+10.6%) | 405 -> 426 (+5.2%) | 232760 -> 307048 (+31.9%) |
| examples/elementwise_kernels.velo | 18 -> 19 (+5.6%) | 20 -> 19 (-5.0%) | 24489 -> 24669 (+0.7%) | 355 -> 358 (+0.8%) | 204512 -> 274712 (+34.3%) |
| examples/entry_fallible_str_faults.velo | 5 -> 5 (+0.0%) | 5 -> 6 (+20.0%) | 9391 -> 9990 (+6.4%) | 270 -> 289 (+7.0%) | 194888 -> 265400 (+36.2%) |
| examples/entry_none_result.velo | 5 -> 5 (+0.0%) | 6 -> 5 (-16.7%) | 3679 -> 3762 (+2.3%) | 245 -> 241 (-1.6%) | 190816 -> 260976 (+36.8%) |
| examples/enum_main.velo | 5 -> 5 (+0.0%) | 6 -> 5 (-16.7%) | 1874 -> 1934 (+3.2%) | 91 -> 89 (-2.2%) | 165048 -> 235544 (+42.7%) |
| examples/enums.velo | 5 -> 6 (+20.0%) | 5 -> 6 (+20.0%) | 2396 -> 2456 (+2.5%) | 85 -> 91 (+7.1%) | 165048 -> 235552 (+42.7%) |
| examples/errors.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 13107 -> 13356 (+1.9%) | 260 -> 266 (+2.3%) | 195176 -> 261240 (+33.8%) |
| examples/escape_join.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 44240 -> 48405 (+9.4%) | 379 -> 389 (+2.6%) | 208400 -> 279064 (+33.9%) |
| examples/expr_tree.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 13989 -> 14149 (+1.1%) | 136 -> 131 (-3.7%) | 169424 -> 239880 (+41.6%) |
| examples/extern_bool.velo | 5 -> 6 (+20.0%) | 5 -> 6 (+20.0%) | 5709 -> 5908 (+3.5%) | 252 -> 268 (+6.3%) | 191168 -> 261416 (+36.7%) |
| examples/extern_out.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 10519 -> 10886 (+3.5%) | 105 -> 117 (+11.4%) | 173632 -> 240064 (+38.3%) |
| examples/extern_view.velo | 6 -> 5 (-16.7%) | 6 -> 5 (-16.7%) | 20688 -> 20820 (+0.6%) | 259 -> 271 (+4.6%) | 191352 -> 261552 (+36.7%) |
| examples/fallible_generator.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 26724 -> 27784 (+4.0%) | 167 -> 172 (+3.0%) | 178112 -> 248616 (+39.6%) |
| examples/fallible_tuple.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 44161 -> 46628 (+5.6%) | 241 -> 243 (+0.8%) | 186776 -> 257496 (+37.9%) |
| examples/fanout.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 13549 -> 13838 (+2.1%) | 147 -> 147 (+0.0%) | 178176 -> 244624 (+37.3%) |
| examples/fanout_list.velo | 5 -> 6 (+20.0%) | 6 -> 5 (-16.7%) | 15373 -> 17310 (+12.6%) | 163 -> 162 (-0.6%) | 178336 -> 249048 (+39.7%) |
| examples/field_defaults.velo | 5 -> 5 (+0.0%) | 5 -> 6 (+20.0%) | 6388 -> 6484 (+1.5%) | 119 -> 119 (+0.0%) | 173664 -> 244160 (+40.6%) |
| examples/flags_enum.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 2751 -> 2811 (+2.2%) | 94 -> 97 (+3.2%) | 165048 -> 235552 (+42.7%) |
| examples/function_value_tables.velo | 6 -> 6 (+0.0%) | 7 -> 6 (-14.3%) | 37670 -> 39217 (+4.1%) | 386 -> 386 (+0.0%) | 204832 -> 275040 (+34.3%) |
| examples/functions.velo | 6 -> 5 (-16.7%) | 6 -> 5 (-16.7%) | 2219 -> 2279 (+2.7%) | 109 -> 112 (+2.8%) | 169216 -> 235616 (+39.2%) |
| examples/gather_sum.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 13390 -> 13673 (+2.1%) | 140 -> 147 (+5.0%) | 178176 -> 244624 (+37.3%) |
| examples/generator_tasks.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 12599 -> 13013 (+3.3%) | 144 -> 140 (-2.8%) | 173784 -> 244336 (+40.6%) |
| examples/generic_struct_cross.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 16046 -> 18191 (+13.4%) | 160 -> 167 (+4.4%) | 178296 -> 249008 (+39.7%) |
| examples/generic_struct_graph_cross.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 20985 -> 23238 (+10.7%) | 206 -> 230 (+11.7%) | 182696 -> 253384 (+38.7%) |
| examples/generics.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 7359 -> 7461 (+1.4%) | 128 -> 130 (+1.6%) | 173720 -> 244224 (+40.6%) |
| examples/grad_descent.velo | 55 -> 66 (+20.0%) | 55 -> 65 (+18.2%) | 33869 -> 34151 (+0.8%) | 460 -> 467 (+1.5%) | 213416 -> 287712 (+34.8%) |
| examples/http_counter.velo | 24 -> 27 (+12.5%) | 71 -> 92 (+29.6%) | 872277 -> 1039104 (+19.1%) | 2402 -> 2828 (+17.7%) | 521248 -> 631072 (+21.1%) |
| examples/http_hello.velo | 23 -> 27 (+17.4%) | 59 -> 73 (+23.7%) | 666921 -> 805201 (+20.7%) | 1873 -> 2203 (+17.6%) | 445080 -> 554272 (+24.5%) |
| examples/http_parse.velo | 22 -> 25 (+13.6%) | 25 -> 29 (+16.0%) | 136577 -> 140523 (+2.9%) | 636 -> 652 (+2.5%) | 245512 -> 311728 (+27.0%) |
| examples/http_response.velo | 23 -> 26 (+13.0%) | 25 -> 31 (+24.0%) | 170546 -> 210849 (+23.6%) | 650 -> 706 (+8.6%) | 274136 -> 339120 (+23.7%) |
| examples/http_routes.velo | 23 -> 28 (+21.7%) | 68 -> 94 (+38.2%) | 851195 -> 1002709 (+17.8%) | 2350 -> 2762 (+17.5%) | 508856 -> 618600 (+21.6%) |
| examples/http_stats.velo | new | new | new | new | new |
| examples/inline_await.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 13738 -> 14021 (+2.1%) | 145 -> 140 (-3.4%) | 178176 -> 244624 (+37.3%) |
| examples/lambda_in_async.velo | 5 -> 5 (+0.0%) | 5 -> 6 (+20.0%) | 24699 -> 27160 (+10.0%) | 189 -> 203 (+7.4%) | 182800 -> 253512 (+38.7%) |
| examples/linked_list.velo | 5 -> 5 (+0.0%) | 6 -> 5 (-16.7%) | 7862 -> 8026 (+2.1%) | 103 -> 110 (+6.8%) | 173616 -> 240000 (+38.2%) |
| examples/list_of_sums.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 28948 -> 31512 (+8.9%) | 232 -> 255 (+9.9%) | 186712 -> 257432 (+37.9%) |
| examples/list_str_compare.velo | 5 -> 6 (+20.0%) | 5 -> 6 (+20.0%) | 3547 -> 3607 (+1.7%) | 146 -> 157 (+7.5%) | 177704 -> 239920 (+35.0%) |
| examples/lists.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 4959 -> 5055 (+1.9%) | 113 -> 118 (+4.4%) | 173640 -> 240048 (+38.2%) |
| examples/macro_item.velo | 13 -> 17 (+30.8%) | 13 -> 18 (+38.5%) | 10753 -> 11444 (+6.4%) | 263 -> 285 (+8.4%) | 191208 -> 261456 (+36.7%) |
| examples/macro_procedural.velo | 13 -> 17 (+30.8%) | 13 -> 18 (+38.5%) | 4593 -> 4676 (+1.8%) | 262 -> 254 (-3.1%) | 190944 -> 261104 (+36.7%) |
| examples/macro_template.velo | 5 -> 6 (+20.0%) | 6 -> 5 (-16.7%) | 5935 -> 6018 (+1.4%) | 267 -> 267 (+0.0%) | 195144 -> 261208 (+33.9%) |
| examples/mandelbrot.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 8217 -> 8397 (+2.2%) | 102 -> 107 (+4.9%) | 169304 -> 235744 (+39.2%) |
| examples/match_captures.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 9619 -> 9757 (+1.4%) | 111 -> 122 (+9.9%) | 169472 -> 235832 (+39.2%) |
| examples/match_park.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 5560 -> 5680 (+2.2%) | 101 -> 98 (-3.0%) | 169256 -> 235696 (+39.3%) |
| examples/match_strings.velo | 5 -> 5 (+0.0%) | 5 -> 6 (+20.0%) | 3875 -> 6633 (+71.2%) | 117 -> 151 (+29.1%) | 173520 -> 239936 (+38.3%) |
| examples/math.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 4545 -> 4623 (+1.7%) | 101 -> 108 (+6.9%) | 173560 -> 240000 (+38.3%) |
| examples/matmul.velo | 6 -> 7 (+16.7%) | 7 -> 7 (+0.0%) | 42605 -> 43523 (+2.2%) | 430 -> 439 (+2.1%) | 213336 -> 287672 (+34.8%) |
| examples/mixed_native.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 7607 -> 8590 (+12.9%) | 114 -> 127 (+11.4%) | 173568 -> 240072 (+38.3%) |
| examples/model_roundtrip.velo | 11 -> 13 (+18.2%) | 14 -> 17 (+21.4%) | 129290 -> 136438 (+5.5%) | 771 -> 791 (+2.6%) | 270376 -> 322096 (+19.1%) |
| examples/multi_generic_struct_cross.velo | 5 -> 5 (+0.0%) | 6 -> 5 (-16.7%) | 17896 -> 20053 (+12.1%) | 169 -> 174 (+3.0%) | 178304 -> 249016 (+39.7%) |
| examples/mutable_lists.velo | 5 -> 5 (+0.0%) | 5 -> 5 (+0.0%) | 8103 -> 8229 (+1.6%) | 116 -> 110 (-5.2%) | 173608 -> 244104 (+40.6%) |
| examples/named_loop_async.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 34091 -> 37265 (+9.3%) | 355 -> 364 (+2.5%) | 204440 -> 279040 (+36.5%) |
| examples/named_loop_sync.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 47152 -> 47465 (+0.7%) | 332 -> 338 (+1.8%) | 214784 -> 274232 (+27.7%) |
| examples/nested_generic_box.velo | new | new | new | new | new |
| examples/nested_generics.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 10438 -> 10641 (+1.9%) | 183 -> 194 (+6.0%) | 178024 -> 248520 (+39.6%) |
| examples/nqueens.velo | 6 -> 5 (-16.7%) | 7 -> 6 (-14.3%) | 10499 -> 11153 (+6.2%) | 112 -> 134 (+19.6%) | 173688 -> 244184 (+40.6%) |
| examples/one_liners.velo | 5 -> 5 (+0.0%) | 5 -> 6 (+20.0%) | 3305 -> 3365 (+1.8%) | 99 -> 101 (+2.0%) | 169408 -> 235768 (+39.2%) |
| examples/operators.velo | 5 -> 5 (+0.0%) | 6 -> 5 (-16.7%) | 4766 -> 4868 (+2.1%) | 94 -> 102 (+8.5%) | 165208 -> 235744 (+42.7%) |
| examples/parallel_for_capture.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 15899 -> 17484 (+10.0%) | 160 -> 163 (+1.9%) | 178320 -> 244904 (+37.3%) |
| examples/parallel_for_min.velo | 5 -> 5 (+0.0%) | 5 -> 6 (+20.0%) | 13414 -> 14975 (+11.6%) | 157 -> 152 (-3.2%) | 178272 -> 244848 (+37.3%) |
| examples/parallel_for_nd.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 17491 -> 19304 (+10.4%) | 174 -> 186 (+6.9%) | 178464 -> 249136 (+39.6%) |
| examples/paths.velo | 7 -> 7 (+0.0%) | 9 -> 10 (+11.1%) | 77644 -> 90574 (+16.7%) | 465 -> 590 (+26.9%) | 225496 -> 304472 (+35.0%) |
| examples/pattern_matching.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 10694 -> 12507 (+17.0%) | 137 -> 145 (+5.8%) | 173872 -> 240232 (+38.2%) |
| examples/poll_loop.velo | 6 -> 5 (-16.7%) | 6 -> 6 (+0.0%) | 4392 -> 4488 (+2.2%) | 99 -> 99 (+0.0%) | 165160 -> 235696 (+42.7%) |
| examples/print.velo | 5 -> 5 (+0.0%) | 6 -> 5 (-16.7%) | 16810 -> 17493 (+4.1%) | 365 -> 402 (+10.1%) | 204560 -> 278904 (+36.3%) |
| examples/priority.velo | 6 -> 6 (+0.0%) | 7 -> 7 (+0.0%) | 81534 -> 92950 (+14.0%) | 490 -> 520 (+6.1%) | 225784 -> 305312 (+35.2%) |
| examples/protocol_await_result.velo | 5 -> 5 (+0.0%) | 6 -> 5 (-16.7%) | 26444 -> 28699 (+8.5%) | 201 -> 217 (+8.0%) | 182632 -> 253344 (+38.7%) |
| examples/protocol_in_async.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 21398 -> 23619 (+10.4%) | 163 -> 166 (+1.8%) | 178400 -> 249176 (+39.7%) |
| examples/protocol_list.velo | 5 -> 6 (+20.0%) | 5 -> 6 (+20.0%) | 11444 -> 12022 (+5.1%) | 126 -> 129 (+2.4%) | 173760 -> 244248 (+40.6%) |
| examples/protocol_select.velo | 5 -> 6 (+20.0%) | 6 -> 5 (-16.7%) | 27891 -> 30164 (+8.1%) | 205 -> 219 (+6.8%) | 182632 -> 253344 (+38.7%) |
| examples/protocol_spawn_arg.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 25833 -> 27858 (+7.8%) | 190 -> 212 (+11.6%) | 182632 -> 253344 (+38.7%) |
| examples/query_as_demo.velo | 22 -> 27 (+22.7%) | 25 -> 28 (+12.0%) | 43432 -> 47538 (+9.5%) | 371 -> 419 (+12.9%) | 208960 -> 287480 (+37.6%) |
| examples/random.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 13504 -> 14233 (+5.4%) | 120 -> 137 (+14.2%) | 173888 -> 244384 (+40.5%) |
| examples/range.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 6484 -> 6610 (+1.9%) | 99 -> 104 (+5.1%) | 169360 -> 239888 (+41.6%) |
| examples/raw_socket.velo | 5 -> 6 (+20.0%) | 7 -> 6 (-14.3%) | 60597 -> 65940 (+8.8%) | 423 -> 446 (+5.4%) | 236952 -> 311248 (+31.4%) |
| examples/read_input.velo | 5 -> 5 (+0.0%) | 6 -> 5 (-16.7%) | 7890 -> 7932 (+0.5%) | 274 -> 283 (+3.3%) | 210144 -> 269640 (+28.3%) |
| examples/refine_narrow.velo | 6 -> 6 (+0.0%) | 5 -> 5 (+0.0%) | 8526 -> 8592 (+0.8%) | 134 -> 145 (+8.2%) | 169504 -> 239960 (+41.6%) |
| examples/refine_of.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 19026 -> 19418 (+2.1%) | 154 -> 158 (+2.6%) | 178040 -> 248536 (+39.6%) |
| examples/reflection.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 2689 -> 2749 (+2.2%) | 99 -> 102 (+3.0%) | 165328 -> 235784 (+42.6%) |
| examples/regex.velo | 6 -> 6 (+0.0%) | 6 -> 7 (+16.7%) | 12667 -> 14769 (+16.6%) | 155 -> 188 (+21.3%) | 220520 -> 291424 (+32.2%) |
| examples/secrets.velo | 6 -> 5 (-16.7%) | 6 -> 7 (+16.7%) | 15854 -> 15998 (+0.9%) | 120 -> 123 (+2.5%) | 174144 -> 240536 (+38.1%) |
| examples/select.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 16420 -> 16739 (+1.9%) | 148 -> 153 (+3.4%) | 178128 -> 248672 (+39.6%) |
| examples/select_multi_byref.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 21038 -> 23017 (+9.4%) | 327 -> 327 (+0.0%) | 199784 -> 270152 (+35.2%) |
| examples/select_multi_byref_loop.velo | 5 -> 5 (+0.0%) | 5 -> 6 (+20.0%) | 21542 -> 23535 (+9.3%) | 320 -> 340 (+6.2%) | 199952 -> 270320 (+35.2%) |
| examples/select_typed_cases.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 22282 -> 25175 (+13.0%) | 186 -> 205 (+10.2%) | 182488 -> 253264 (+38.8%) |
| examples/sets.velo | 5 -> 5 (+0.0%) | 5 -> 6 (+20.0%) | 2286 -> 2346 (+2.6%) | 126 -> 148 (+17.5%) | 173600 -> 240024 (+38.3%) |
| examples/shapes.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 10166 -> 10526 (+3.5%) | 114 -> 118 (+3.5%) | 173728 -> 240120 (+38.2%) |
| examples/shared_counter.velo | new | new | new | new | new |
| examples/sizeof.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 4403 -> 4475 (+1.6%) | 102 -> 105 (+2.9%) | 165192 -> 235648 (+42.7%) |
| examples/socket_accept_if.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 48342 -> 53321 (+10.3%) | 401 -> 427 (+6.5%) | 232760 -> 307048 (+31.9%) |
| examples/socket_owner_child.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 44626 -> 50202 (+12.5%) | 255 -> 269 (+5.5%) | 207168 -> 281848 (+36.0%) |
| examples/socket_struct_helper.velo | new | new | new | new | new |
| examples/socket_write_after_close.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 46165 -> 51563 (+11.7%) | 246 -> 268 (+8.9%) | 207192 -> 281800 (+36.0%) |
| examples/sort.velo | 6 -> 6 (+0.0%) | 6 -> 7 (+16.7%) | 25391 -> 29929 (+17.9%) | 232 -> 211 (-9.1%) | 181920 -> 252752 (+38.9%) |
| examples/sql_parse_demo.velo | 9 -> 10 (+11.1%) | 12 -> 14 (+16.7%) | 180293 -> 188321 (+4.5%) | 668 -> 715 (+7.0%) | 256136 -> 330568 (+29.1%) |
| examples/sqlite3.velo | 6 -> 6 (+0.0%) | 7 -> 8 (+14.3%) | 33198 -> 35823 (+7.9%) | 164 -> 209 (+27.4%) | 178896 -> 253608 (+41.8%) |
| examples/str_comprehensions.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 7441 -> 7560 (+1.6%) | 166 -> 186 (+12.0%) | 178232 -> 248720 (+39.5%) |
| examples/str_enum.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 7198 -> 10015 (+39.1%) | 270 -> 305 (+13.0%) | 195240 -> 265448 (+36.0%) |
| examples/string_methods.velo | 5 -> 6 (+20.0%) | 5 -> 6 (+20.0%) | 7122 -> 7248 (+1.8%) | 162 -> 172 (+6.2%) | 177792 -> 248296 (+39.7%) |
| examples/strings.velo | 5 -> 5 (+0.0%) | 6 -> 5 (-16.7%) | 5309 -> 5945 (+12.0%) | 139 -> 155 (+11.5%) | 173856 -> 244384 (+40.6%) |
| examples/struct_invariant.velo | 6 -> 6 (+0.0%) | 7 -> 7 (+0.0%) | 39990 -> 40575 (+1.5%) | 216 -> 219 (+1.4%) | 182488 -> 252936 (+38.6%) |
| examples/structs.velo | 5 -> 6 (+20.0%) | 5 -> 6 (+20.0%) | 11423 -> 11525 (+0.9%) | 260 -> 265 (+1.9%) | 191032 -> 261232 (+36.7%) |
| examples/sum_await_result.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 25890 -> 27943 (+7.9%) | 201 -> 221 (+10.0%) | 182536 -> 253248 (+38.7%) |
| examples/sum_in_async.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 19972 -> 22007 (+10.2%) | 156 -> 159 (+1.9%) | 178248 -> 248960 (+39.7%) |
| examples/sum_select.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 26836 -> 28895 (+7.7%) | 197 -> 222 (+12.7%) | 182536 -> 253248 (+38.7%) |
| examples/sum_spawn_arg.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 28459 -> 30572 (+7.4%) | 206 -> 223 (+8.3%) | 182624 -> 253288 (+38.7%) |
| examples/sys.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 4347 -> 5616 (+29.2%) | 121 -> 146 (+20.7%) | 173664 -> 240168 (+38.3%) |
| examples/task_result.velo | 5 -> 6 (+20.0%) | 6 -> 6 (+0.0%) | 16521 -> 19019 (+15.1%) | 166 -> 178 (+7.2%) | 178336 -> 249048 (+39.7%) |
| examples/tcp_echo.velo | 5 -> 6 (+20.0%) | 6 -> 7 (+16.7%) | 47172 -> 52133 (+10.5%) | 407 -> 429 (+5.4%) | 232760 -> 307048 (+31.9%) |
| examples/tensor_kernels.velo | 5 -> 6 (+20.0%) | 7 -> 7 (+0.0%) | 40570 -> 41194 (+1.5%) | 522 -> 527 (+1.0%) | 222064 -> 296360 (+33.5%) |
| examples/tensor_views.velo | 6 -> 6 (+0.0%) | 6 -> 6 (+0.0%) | 22785 -> 23193 (+1.8%) | 370 -> 371 (+0.3%) | 204320 -> 274520 (+34.4%) |
| examples/term_progress.velo | new | new | new | new | new |
| examples/text_scan.velo | 5 -> 5 (+0.0%) | 6 -> 6 (+0.0%) | 7274 -> 7424 (+2.1%) | 124 -> 130 (+4.8%) | 173624 -> 244120 (+40.6%) |
| examples/tls_echo.velo | 7 -> 7 (+0.0%) | 10 -> 10 (+0.0%) | 142881 -> 154439 (+8.1%) | 713 -> 722 (+1.3%) | 303840 -> 366272 (+20.5%) |
| examples/tls_no_session.velo | new | new | new | new | new |
| examples/traffic_light.velo | 5 -> 5 (+0.0%) | 5 -> 6 (+20.0%) | 6527 -> 6653 (+1.9%) | 102 -> 102 (+0.0%) | 169352 -> 239880 (+41.6%) |
| examples/tui_top.velo | new | new | new | new | new |
| examples/tuples.velo | 5 -> 5 (+0.0%) | 6 -> 5 (-16.7%) | 8229 -> 8423 (+2.4%) | 115 -> 120 (+4.3%) | 173608 -> 240008 (+38.2%) |
| examples/types.velo | 5 -> 5 (+0.0%) | 5 -> 6 (+20.0%) | 4572 -> 4662 (+2.0%) | 116 -> 112 (-3.4%) | 178240 -> 248736 (+39.6%) |
| examples/valuetask_in_async.velo | 6 -> 6 (+0.0%) | 5 -> 6 (+20.0%) | 23183 -> 25623 (+10.5%) | 148 -> 149 (+0.7%) | 178496 -> 249256 (+39.6%) |
| examples/varargs.velo | 6 -> 6 (+0.0%) | 5 -> 5 (+0.0%) | 10330 -> 11000 (+6.5%) | 317 -> 343 (+8.2%) | 199520 -> 273816 (+37.2%) |
| examples/write_file.velo | 5 -> 5 (+0.0%) | 6 -> 5 (-16.7%) | 19919 -> 20077 (+0.8%) | 325 -> 325 (+0.0%) | 214400 -> 273848 (+27.7%) |
| examples/ws_echo.velo | 30 -> 51 (+70.0%) | 84 -> 157 (+86.9%) | 1052757 -> 1230620 (+16.9%) | 2901 -> 3325 (+14.6%) | 591568 -> 714440 (+20.8%) |

## static

Status: ok, 22s.

Full output: [`static-20261115T153445Z.md`](static-20261115T153445Z.md)

| Field | Value |
|---|---|
| Opaque census | ran (exit 0; 0 = holds, 1 = baseline regressed or a round-trip issue, 77 = no corpus) |
| Corpus root | final |

How static and how native the language is, as numbers over time. Native declines by `--why-not-native` rule are the `declines` section (tools/decline_census.sh). A report, not a gate. Raw: `static-20261115T153445Z.tsv`.

#### Counters

| Metric | Value |
|---|---|
| vm.tag_read_sites | 8 |
| velo.passes | 1 |
| velo.pass_lines | 177 |
| velo.stdlib_lines | 23264 |
| velo.apps | 4 |
| velo.modules | 26 |
| gen.units | 1 |
| c.lang_lines | 231286 |

#### Rewind eligibility (`--why-not-rewind`, first escape reason per scope)

(programs_swept / programs_not_checking: programs run; a program that does not check, or a velo without the verb, counts as not checking.)

| Verdict | Scopes |
|---|---|
| await-outer-future | 1 |
| budget | 1 |
| dict-set-store | 1 |
| eligible | 494 |
| extern-arg | 14 |
| func-value-call | 7 |
| lazy-pull | 5 |
| mints-handle | 36 |
| outer-binding | 13 |
| outer-mutation | 12 |
| outer-receiver | 8 |
| parallel-loop | 6 |
| retaining-builtin | 2 |
| return | 105 |
| shared-arg | 1 |
| spawn-shares | 6 |
| unknown-callee | 55 |
| yield-in-scope | 10 |
| programs_swept | 219 |
| programs_not_checking | 0 |

#### Opaque census (AST nodes outside the curated `ast` surface)

| Kind | Now | Checked-in baseline | Change |
|---|---|---|---|
| AWAIT | 156 | 156 | +0 |
| CANCEL | 44 | 44 | +0 |
| COMPREHENSION | 11 | 11 | +0 |
| LAMBDA | 9 | 9 | +0 |
| MATCH | 26 | 26 | +0 |
| SELECT | 11 | 11 | +0 |
| SPAWN | 246 | 246 | +0 |
| YIELD | 8 | 8 | +0 |

#### Delta vs 0.1.2

Baseline: `static-20261030T182416Z.tsv`. A report, not a gate.

| Key | value |
|---|---|
| vm.tag_read_sites | 11 -> 8 (-27.3%) |
| velo.passes | 1 -> 1 (+0.0%) |
| velo.pass_lines | 175 -> 177 (+1.1%) |
| velo.stdlib_lines | 20202 -> 23264 (+15.2%) |
| velo.apps | 4 -> 4 (+0.0%) |
| velo.modules | 16 -> 26 (+62.5%) |
| gen.units | 16 -> 1 (-93.8%) |
| c.lang_lines | 203357 -> 231286 (+13.7%) |
| rewind.await-outer-future | 1 -> 1 (+0.0%) |
| rewind.budget | new |
| rewind.dict-set-store | 2 -> 1 (-50.0%) |
| rewind.eligible | 180 -> 494 (+174.4%) |
| rewind.extern-arg | new |
| rewind.func-value-call | 1 -> 7 (+600.0%) |
| rewind.lazy-pull | 5 -> 5 (+0.0%) |
| rewind.mints-handle | 6 -> 36 (+500.0%) |
| rewind.outer-binding | 11 -> 13 (+18.2%) |
| rewind.outer-mutation | 7 -> 12 (+71.4%) |
| rewind.outer-receiver | 11 -> 8 (-27.3%) |
| rewind.parallel-loop | 3 -> 6 (+100.0%) |
| rewind.retaining-builtin | new |
| rewind.return | new |
| rewind.shared-arg | 16 -> 1 (-93.8%) |
| rewind.spawn-shares | 1 -> 6 (+500.0%) |
| rewind.unknown-callee | 33 -> 55 (+66.7%) |
| rewind.yield-in-scope | 10 -> 10 (+0.0%) |
| rewind.programs_swept | 211 -> 219 (+3.8%) |
| rewind.programs_not_checking | 0 -> 0 (0.0%) |
| opaque.AWAIT | 114 -> 156 (+36.8%) |
| opaque.CANCEL | 23 -> 44 (+91.3%) |
| opaque.COMPREHENSION | 11 -> 11 (+0.0%) |
| opaque.LAMBDA | 9 -> 9 (+0.0%) |
| opaque.MATCH | 12 -> 26 (+116.7%) |
| opaque.SELECT | 9 -> 11 (+22.2%) |
| opaque.SPAWN | 180 -> 246 (+36.7%) |
| opaque.YIELD | 8 -> 8 (+0.0%) |
| rewind.dispatch | gone |
| rewind.propagate | gone |

## How to reproduce

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build build-rel -j8
tools/release_report.sh --build-dir build-rel --cpus 2,4
```
