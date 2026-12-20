<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.0 benchmark report

| Field | Value |
|---|---|
| Timestamp (UTC) | 2026-11-15T08:33:38Z |
| Timestamp (local) | 2026-11-15 10:33:38 +0200 |
| Velo version | 0.1.0 |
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
| Load average (1/5/15m) | 0.58 0.86 2.35 |
| Bench CPUs | `taskset -c 2,4` (not: bench_multicore bench_ptrie_writers bench_ptrie_attempts bench_shared_coll) |


## bench_lang_eval

```
domain.velo backend benchmark: bytecode VM vs native C
============================================================

1. straight-line arithmetic (2000 statements/run, no loop/call)  (300 runs)
  bytecode VM :    275.28 us/run         3633 runs/s       7265226 stmts/s
                (compile once: 84.6 us)
  native C    :    248.01 us/run         4032 runs/s       8064158 stmts/s
  C speedup   :   1.11x vs VM   (compile+link: 68 ms, -O2)

2. compute  (nested loop L=100 => 10000 iters/run, sq() call each)  (300 runs)
  bytecode VM :    591.97 us/run         1689 runs/s      16892835 iters/s
                (compile once: 19.8 us)
  native C    :    250.32 us/run         3995 runs/s      39949344 iters/s
  C speedup   :   2.36x vs VM   (compile+link: 67 ms, -O2)

3. run rate (trivial task: return 1) -- per-run setup floor  (5000 runs)
  bytecode VM :    247.91 us/run         4034 runs/s
                (compile once: 4.9 us)
  native C    :    246.61 us/run         4055 runs/s
  C speedup   :   1.01x vs VM   (compile+link: 52 ms, -O2)

4. spawn/join (8 children/run; cooperative, single core)  (2000 runs)
  bytecode VM :    250.09 us/run         3999 runs/s         31988 completions/s
                (compile once: 8.1 us)
  native C    :    250.03 us/run         3999 runs/s         31996 completions/s
  C speedup   :   1.00x vs VM   (compile+link: 84 ms, -O2)

5. ackermann ack(3,5) (recursion + if)  (50 runs)
  bytecode VM :   1535.58 us/run          651 runs/s
                (compile once: 10.9 us)
  native C    :    250.16 us/run         3997 runs/s
  C speedup   :   6.14x vs VM   (compile+link: 51 ms, -O2)

6. bubblesort (mutable list, n=120)  (40 runs)
  bytecode VM :    684.79 us/run         1460 runs/s
                (compile once: 15.4 us)
  native C    :    250.36 us/run         3994 runs/s
  C speedup   :   2.74x vs VM   (compile+link: 67 ms, -O2)

7. mandelbrot (float kernel, 48x32)  (40 runs)
  bytecode VM :   2437.76 us/run          410 runs/s
                (compile once: 17.2 us)
  native C    :    283.55 us/run         3527 runs/s
  C speedup   :   8.60x vs VM   (compile+link: 51 ms, -O2)

8. n-queens (recursion + list mutation, n=9)  (20 runs)
  bytecode VM :  15562.33 us/run           64 runs/s
                (compile once: 16.1 us)
  native C    :    827.18 us/run         1209 runs/s
  C speedup   :  18.81x vs VM   (compile+link: 70 ms, -O2)

9. binary trees (struct alloc, depth 13)  (20 runs)
  bytecode VM :   1160.75 us/run          862 runs/s
                (compile once: 13.0 us)
  native C    :    251.96 us/run         3969 runs/s
  C speedup   :   4.61x vs VM   (compile+link: 63 ms, -O2)

10. comprehensions (list/set/dict comp over range(300))  (40 runs)
  bytecode VM :    283.84 us/run         3523 runs/s
                (compile once: 13.1 us)
  native C    :    251.47 us/run         3977 runs/s
  C speedup   :   1.13x vs VM   (compile+link: 82 ms, -O2)

11. list ops (append/index read+write/len, n=3000)  (40 runs)
  bytecode VM :    571.09 us/run         1751 runs/s
                (compile once: 14.0 us)
  native C    :    250.05 us/run         3999 runs/s
  C speedup   :   2.28x vs VM   (compile+link: 68 ms, -O2)

12. dict ops (insert + lookup, n=400, hashed)  (40 runs)
  bytecode VM :    276.63 us/run         3615 runs/s
                (compile once: 12.7 us)
  native C    :    279.13 us/run         3583 runs/s
  C speedup   :   0.99x vs VM   (compile+link: 67 ms, -O2)

13. set ops (add + in, n=400, hashed)  (40 runs)
  bytecode VM :    290.48 us/run         3443 runs/s
                (compile once: 15.8 us)
  native C    :    290.04 us/run         3448 runs/s
  C speedup   :   1.00x vs VM   (compile+link: 69 ms, -O2)

14. pattern matching (sum dispatch + literal/or/guard, 2000x)  (40 runs)
  bytecode VM :    655.05 us/run         1527 runs/s
                (compile once: 17.5 us)
  native C    :    249.62 us/run         4006 runs/s
  C speedup   :   2.62x vs VM   (compile+link: 63 ms, -O2)

15. channels (producer/consumer, 500 send/recv)  (200 runs, VM-only)
  bytecode VM :    267.64 us/run         3736 runs/s       1868173 send/recv/s
  (compile once: 13.7 us)

16. strings (concat/str/len/startswith/upper, 500x)  (40 runs)
  bytecode VM :    388.04 us/run         2577 runs/s
                (compile once: 7.5 us)
  native C    :    252.29 us/run         3964 runs/s
  C speedup   :   1.54x vs VM   (compile+link: 71 ms, -O2)

17. HTTP server throughput (50 sequential GET / requests)  (8 runs)
  bytecode VM :  22278.27 us/run           45 runs/s          2244 req/s
                (compile once: 139.0 us)
  native C    :  21865.05 us/run           46 runs/s          2287 req/s
  C speedup   :   1.02x vs VM   (compile+link: 529 ms, -O2)

18. HTTPS/TLS round trip (30 fresh handshakes + echo)  (5 runs)
  bytecode VM :  18257.01 us/run           55 runs/s          1643 handshake+roundtrip/s
                (compile once: 51.9 us)
  native C    :  17483.09 us/run           57 runs/s          1716 handshake+roundtrip/s
  C speedup   :   1.04x vs VM   (compile+link: 269 ms, -O2)

19. text classifier: train (logistic regression, 60 epochs)  (3 runs)
  bytecode VM :  22974.38 us/run           44 runs/s          2612 epoch/s
                (compile once: 1123.3 us)
  native C    :  14012.65 us/run           71 runs/s          4282 epoch/s
  C speedup   :   1.64x vs VM   (compile+link: 773 ms, -O2)

20. text classifier: predict (single-message batches, 500x)  (3 runs)
  bytecode VM :  24327.98 us/run           41 runs/s         20552 prediction/s
                (compile once: 1166.1 us)
  native C    :  15074.82 us/run           66 runs/s         33168 prediction/s
  C speedup   :   1.61x vs VM   (compile+link: 770 ms, -O2)

21. JSON parse (fixed document, 400x)  (20 runs)
  bytecode VM :  14350.75 us/run           70 runs/s         27873 parse/s
                (compile once: 135.0 us)
  native C    :   1388.62 us/run          720 runs/s        288055 parse/s
  C speedup   :  10.33x vs VM   (compile+link: 496 ms, -O2)

22. tensor matmul 64x64 F32 (pure-C kernel)  (50 runs)
  bytecode VM :    913.43 us/run         1095 runs/s
                (compile once: 20.8 us)
  native C    :    696.05 us/run         1437 runs/s
  C speedup   :   1.31x vs VM   (compile+link: 106 ms, -O2)

23. tensor matmul 64x64 F32 (CBLAS-accelerated kernel)  (50 runs)
  bytecode VM :    837.93 us/run         1193 runs/s
                (compile once: 22.2 us)
  native C    :    252.86 us/run         3955 runs/s
  C speedup   :   3.31x vs VM   (compile+link: 142 ms, -O2)

---- floor-amortized (per-kernel compute, engine floor divided out) ----

A1. integer hash (100-step LCG x repeat)  (8 spins x 3000 kernels, floor amortized)
  bytecode VM :     3.316 us/kernel        301545 kernels/s
  native C    :     0.329 us/kernel       3037559 kernels/s
  C speedup   :  10.07x vs VM

A2. recursion (fibonacci x repeat)  (8 spins x 1000 kernels, floor amortized)
  bytecode VM :    99.029 us/kernel         10098 kernels/s
  native C    :     1.301 us/kernel        768599 kernels/s
  C speedup   :  76.11x vs VM

A3. float kernel (mandelbrot escape x repeat)  (8 spins x 3000 kernels, floor amortized)
  bytecode VM :     5.983 us/kernel        167147 kernels/s
  native C    :     0.203 us/kernel       4926853 kernels/s
  C speedup   :  29.48x vs VM

A4. list build+sum (50-element x repeat)  (8 spins x 2000 kernels, floor amortized)
  bytecode VM :     3.936 us/kernel        254062 kernels/s
  native C    :     0.277 us/kernel       3616120 kernels/s
  C speedup   :  14.23x vs VM

note: every run includes one single-core engine create/run/destroy (see benchmark 3).
      the VM amortises compilation across runs.
```

## bench_ptrie

```
ptrie benchmark (WIDTH=5)  N=500000 keys  M=1000000 churn ops
------------------------------------------------------------
insert  :   153.4 ns/op        6.52 M/s   (with GC)   ~56 live bytes/key
find hit :    55.8 ns/find     17.91 M/s
find miss:    29.0 ns/find     34.46 M/s
replace :   223.4 ns/op        4.48 M/s   (with GC; reclaim is 61.9 ns/op of that)
reclaim : 15847.9 ns/call    over 3907 calls, steady pending ~1472 nodes
insert  :   280.8 ns/op        3.56 M/s   (compute only, no GC)
------------------------------------------------------------
allocation traffic (malloc+free of 48-byte node blocks):
  2 pairs/op :     8.9 ns/op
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

## bench_task_park

```
park/wake cycles : 200000
total            : 0.0173 s
per cycle        : 86.4 ns
```

## How to reproduce

```sh
cmake -B /var/tmp/velo-scratch/rel013-wt/v010/build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build /var/tmp/velo-scratch/rel013-wt/v010/build-rel -j8
tools/bench_report.sh --build-dir /var/tmp/velo-scratch/rel013-wt/v010/build-rel --out docs/reports/0.1.0/pinned --cpus 2,4
```

Every bench binary above was run under `tools/memcap.sh`'s cage (8 GiB / 600s by default -- VELO_BENCH_REPORT_MEM_KB / VELO_BENCH_REPORT_TIMEOUT_S override it), matching this repo's "cage anything that runs generated or known-broken code" rule (bench_lang_eval compiles AND runs ~23 embedded domain.velo programs, both interpreted and natively-compiled).
