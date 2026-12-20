<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.0 benchmark report

| Field | Value |
|---|---|
| Timestamp (UTC) | 2026-09-18T18:45:25Z |
| Timestamp (local) | 2026-09-18 21:45:25 +0300 |
| Velo version | 0.1.0 |
| CPU | AMD Ryzen 9 9950X 16-Core Processor (16 cores / 32 threads) |
| Cache | L1d 768 KiB (16 instances) / L2 16 MiB (16 instances) / L3 64 MiB (2 instances) |
| Memory | 30.0 GB |
| OS | Ubuntu 26.04.1 LTS (kernel 7.0.0-30-generic) |
| Compiler | cc (Ubuntu 15.2.0-16ubuntu1) 15.2.0 |
| libc | ldd (Ubuntu GLIBC 2.43-2ubuntu2.4) 2.43 (dynamic) |
| Git hash | 2cfb1c4d (clean) |
| Git hash (full) | 2cfb1c4db2944a35bdc800b8ef367158b8731b5a |
| Build type | Release |
| VELO_TENSOR_ACCEL | ON |
| VELO_HAVE_CBLAS | 1 |
| VELO_EXTERN (FFI) | ON |
| VELO_HAVE_SQLITE3 | 1 |
| Load average at start (1/5/15m) | 0.56 2.85 3.68 |


## bench_lang_eval

```
domain.velo backend benchmark: bytecode VM vs native C
============================================================

1. straight-line arithmetic (2000 statements/run, no loop/call)  (300 runs)
  bytecode VM :    267.13 us/run         3744 runs/s       7487008 stmts/s
                (compile once: 86.0 us)
  native C    :    246.71 us/run         4053 runs/s       8106848 stmts/s
  C speedup   :   1.08x vs VM   (compile+link: 59 ms, -O2)

2. compute  (nested loop L=100 => 10000 iters/run, sq() call each)  (300 runs)
  bytecode VM :    586.73 us/run         1704 runs/s      17043574 iters/s
                (compile once: 27.6 us)
  native C    :    250.42 us/run         3993 runs/s      39932275 iters/s
  C speedup   :   2.34x vs VM   (compile+link: 66 ms, -O2)

3. run rate (trivial task: return 1) -- per-run setup floor  (5000 runs)
  bytecode VM :    248.67 us/run         4021 runs/s
                (compile once: 6.5 us)
  native C    :    247.21 us/run         4045 runs/s
  C speedup   :   1.01x vs VM   (compile+link: 52 ms, -O2)

4. spawn/join (8 children/run; cooperative, single core)  (2000 runs)
  bytecode VM :    250.09 us/run         3999 runs/s         31989 completions/s
                (compile once: 11.2 us)
  native C    :    250.05 us/run         3999 runs/s         31994 completions/s
  C speedup   :   1.00x vs VM   (compile+link: 79 ms, -O2)

5. ackermann ack(3,5) (recursion + if)  (50 runs)
  bytecode VM :   1544.37 us/run          648 runs/s
                (compile once: 16.2 us)
  native C    :    249.92 us/run         4001 runs/s
  C speedup   :   6.18x vs VM   (compile+link: 50 ms, -O2)

6. bubblesort (mutable list, n=120)  (40 runs)
  bytecode VM :    710.67 us/run         1407 runs/s
                (compile once: 18.7 us)
  native C    :    250.96 us/run         3985 runs/s
  C speedup   :   2.83x vs VM   (compile+link: 80 ms, -O2)

7. mandelbrot (float kernel, 48x32)  (40 runs)
  bytecode VM :   2511.45 us/run          398 runs/s
                (compile once: 19.1 us)
  native C    :    284.36 us/run         3517 runs/s
  C speedup   :   8.83x vs VM   (compile+link: 53 ms, -O2)

8. n-queens (recursion + list mutation, n=9)  (20 runs)
  bytecode VM :  15593.71 us/run           64 runs/s
                (compile once: 25.5 us)
  native C    :    882.72 us/run         1133 runs/s
  C speedup   :  17.67x vs VM   (compile+link: 73 ms, -O2)

9. binary trees (struct alloc, depth 13)  (20 runs)
  bytecode VM :   1274.13 us/run          785 runs/s
                (compile once: 17.3 us)
  native C    :    267.01 us/run         3745 runs/s
  C speedup   :   4.77x vs VM   (compile+link: 68 ms, -O2)

10. comprehensions (list/set/dict comp over range(300))  (40 runs)
  bytecode VM :    281.79 us/run         3549 runs/s
                (compile once: 13.3 us)
  native C    :    253.91 us/run         3938 runs/s
  C speedup   :   1.11x vs VM   (compile+link: 91 ms, -O2)

11. list ops (append/index read+write/len, n=3000)  (40 runs)
  bytecode VM :    585.18 us/run         1709 runs/s
                (compile once: 15.1 us)
  native C    :    251.72 us/run         3973 runs/s
  C speedup   :   2.32x vs VM   (compile+link: 65 ms, -O2)

12. dict ops (insert + lookup, n=400, hashed)  (40 runs)
  bytecode VM :    279.23 us/run         3581 runs/s
                (compile once: 12.0 us)
  native C    :    287.69 us/run         3476 runs/s
  C speedup   :   0.97x vs VM   (compile+link: 75 ms, -O2)

13. set ops (add + in, n=400, hashed)  (40 runs)
  bytecode VM :    301.89 us/run         3312 runs/s
                (compile once: 15.5 us)
  native C    :    304.19 us/run         3287 runs/s
  C speedup   :   0.99x vs VM   (compile+link: 77 ms, -O2)

14. pattern matching (sum dispatch + literal/or/guard, 2000x)  (40 runs)
  bytecode VM :    657.67 us/run         1521 runs/s
                (compile once: 14.4 us)
  native C    :    250.55 us/run         3991 runs/s
  C speedup   :   2.62x vs VM   (compile+link: 70 ms, -O2)

15. channels (producer/consumer, 500 send/recv)  (200 runs, VM-only)
  bytecode VM :    269.72 us/run         3708 runs/s       1853781 send/recv/s
  (compile once: 20.9 us)

16. strings (concat/str/len/startswith/upper, 500x)  (40 runs)
  bytecode VM :    421.15 us/run         2374 runs/s
                (compile once: 6.0 us)
  native C    :    256.14 us/run         3904 runs/s
  C speedup   :   1.64x vs VM   (compile+link: 79 ms, -O2)

17. HTTP server throughput (50 sequential GET / requests)  (8 runs)
  bytecode VM :  22273.34 us/run           45 runs/s          2245 req/s
                (compile once: 137.4 us)
  native C    :  21534.32 us/run           46 runs/s          2322 req/s
  C speedup   :   1.03x vs VM   (compile+link: 531 ms, -O2)

18. HTTPS/TLS round trip (30 fresh handshakes + echo)  (5 runs)
  bytecode VM :  18560.39 us/run           54 runs/s          1616 handshake+roundtrip/s
                (compile once: 106.1 us)
  native C    :  18152.99 us/run           55 runs/s          1653 handshake+roundtrip/s
  C speedup   :   1.02x vs VM   (compile+link: 275 ms, -O2)

19. text classifier: train (logistic regression, 60 epochs)  (3 runs)
  bytecode VM :  22894.66 us/run           44 runs/s          2621 epoch/s
                (compile once: 1166.7 us)
  native C    :  14901.81 us/run           67 runs/s          4026 epoch/s
  C speedup   :   1.54x vs VM   (compile+link: 765 ms, -O2)

20. text classifier: predict (single-message batches, 500x)  (3 runs)
  bytecode VM :  25194.95 us/run           40 runs/s         19845 prediction/s
                (compile once: 1182.0 us)
  native C    :  15151.67 us/run           66 runs/s         33000 prediction/s
  C speedup   :   1.66x vs VM   (compile+link: 771 ms, -O2)

21. JSON parse (fixed document, 400x)  (20 runs)
  bytecode VM :  14943.71 us/run           67 runs/s         26767 parse/s
                (compile once: 143.7 us)
  native C    :   1406.48 us/run          711 runs/s        284398 parse/s
  C speedup   :  10.62x vs VM   (compile+link: 503 ms, -O2)

22. tensor matmul 64x64 F32 (pure-C kernel)  (50 runs)
  bytecode VM :    908.36 us/run         1101 runs/s
                (compile once: 18.5 us)
  native C    :    698.75 us/run         1431 runs/s
  C speedup   :   1.30x vs VM   (compile+link: 112 ms, -O2)

23. tensor matmul 64x64 F32 (CBLAS-accelerated kernel)  (50 runs)
  bytecode VM :    769.36 us/run         1300 runs/s
                (compile once: 27.7 us)
  native C    :    253.60 us/run         3943 runs/s
  C speedup   :   3.03x vs VM   (compile+link: 158 ms, -O2)

---- floor-amortized (per-kernel compute, engine floor divided out) ----

A1. integer hash (100-step LCG x repeat)  (8 spins x 3000 kernels, floor amortized)
  bytecode VM :     3.322 us/kernel        301065 kernels/s
  native C    :     0.334 us/kernel       2991510 kernels/s
  C speedup   :   9.94x vs VM

A2. recursion (fibonacci x repeat)  (8 spins x 1000 kernels, floor amortized)
  bytecode VM :    99.563 us/kernel         10044 kernels/s
  native C    :     1.452 us/kernel        688880 kernels/s
  C speedup   :  68.59x vs VM

A3. float kernel (mandelbrot escape x repeat)  (8 spins x 3000 kernels, floor amortized)
  bytecode VM :     5.975 us/kernel        167369 kernels/s
  native C    :     0.221 us/kernel       4523195 kernels/s
  C speedup   :  27.03x vs VM

A4. list build+sum (50-element x repeat)  (8 spins x 2000 kernels, floor amortized)
  bytecode VM :     4.106 us/kernel        243526 kernels/s
  native C    :     0.298 us/kernel       3358082 kernels/s
  C speedup   :  13.79x vs VM

note: every run includes one single-core engine create/run/destroy (see benchmark 3).
      the VM amortises compilation across runs.
```

## bench_ptrie

```
ptrie benchmark (WIDTH=5)  N=500000 keys  M=1000000 churn ops
------------------------------------------------------------
insert  :   153.8 ns/op        6.50 M/s   (with GC)   ~55 live bytes/key
find hit :    60.5 ns/find     16.52 M/s
find miss:    29.4 ns/find     33.96 M/s
replace :   235.7 ns/op        4.24 M/s   (with GC; reclaim is 64.3 ns/op of that)
reclaim : 16450.4 ns/call    over 3907 calls, steady pending ~1472 nodes
insert  :   282.9 ns/op        3.53 M/s   (compute only, no GC)
------------------------------------------------------------
allocation traffic (malloc+free of 48-byte node blocks):
  2 pairs/op :    11.0 ns/op
  4 pairs/op :     9.2 ns/op
  6 pairs/op :    13.8 ns/op
  8 pairs/op :    18.0 ns/op
  (a build/replace path-copies ~5 nodes for N=500000; compare to replace ns/op above)
------------------------------------------------------------
interpretation (is Phase 4 warranted?):
  - reclamation is 27% of write cost (freeing scattered nodes);
    an arena with bulk reset is where Phase 4 would help writes.
  - live overhead ~55 bytes/key -> memory is NOT a concern,
    so compaction for footprint is not justified.
  - reads allocate nothing; their cost is cache misses per level,
    addressed by a wider WIDTH (fewer levels), not the allocator.
```

## bench_task_park

```
park/wake cycles : 200000
total            : 0.0181 s
per cycle        : 90.7 ns
```

## How to reproduce

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build build-rel -j8
tools/bench_report.sh --build-dir build-rel --out docs/reports/0.1.0
```

Every bench binary above was run under `tools/memcap.sh`'s cage (8 GiB / 600s by default -- VELO_BENCH_REPORT_MEM_KB / VELO_BENCH_REPORT_TIMEOUT_S override it), matching this repo's "cage anything that runs generated or known-broken code" rule (bench_lang_eval compiles AND runs ~23 embedded domain.velo programs, both interpreted and natively-compiled).
