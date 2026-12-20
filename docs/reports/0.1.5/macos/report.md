<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.5 benchmark report

| Field | Value |
|---|---|
| Timestamp (UTC) | 2026-12-19T05:22:57Z |
| Timestamp (local) | 2026-12-19 07:22:57 +0200 |
| Velo version | 0.1.5 |
| CPU | Apple M6 (12 cores / 12 threads) |
| Cache | L1d 128 KiB / L2 20480 KiB / L3 n/a (sysctl reports no L3 cache) |
| Memory | 16.0 GB |
| OS | macOS 27.0 (26A425) (kernel 27.0.0) |
| Compiler | Apple clang version 21.0.0 (clang-2100.4.1.1) |
| libc | libSystem (macOS 27.0) (dynamic) |
| Git hash | 3f46a6901 (clean) |
| Git hash (full) | 3f46a69016dc954c1295575ecc1c41a53043b056 |
| Build type | Release |
| VELO_TENSOR_ACCEL | ON |
| VELO_HAVE_CBLAS | 1 |
| VELO_EXTERN (FFI) | ON |
| VELO_HAVE_SQLITE3 | 1 |
| CPU affinity | off |
| Load average (1/5/15m) | 1.71 1.73 1.74 |
| Bench CPUs | unpinned (macOS: foreground role, macos_qos) |


## bench_bulk

```
into M=10000 N=1000 single          119.9 ns/key
into M=10000 N=1000 auto             97.3 ns/key
into M=10000 N=1000 attempt          89.2 ns/key
into M=10000 N=1000 merge_walk       95.1 ns/key
into M=10000 N=1000 rebuild         216.6 ns/key
into M=10000 N=20000 single          127.7 ns/key
into M=10000 N=20000 auto             63.6 ns/key
into M=10000 N=20000 attempt          79.6 ns/key
into M=10000 N=20000 merge_walk       60.8 ns/key
into M=10000 N=20000 rebuild          64.9 ns/key
sets M=20000 overlap=50% union      single           1.44 ms
sets M=20000 overlap=50% union      auto             0.53 ms
sets M=20000 overlap=50% union      attempt          1.05 ms
sets M=20000 overlap=50% union      merge_walk       0.50 ms
sets M=20000 overlap=50% union      rebuild          0.57 ms
sets M=20000 overlap=50% intersect  single           1.53 ms
sets M=20000 overlap=50% intersect  auto             0.38 ms
sets M=20000 overlap=50% intersect  attempt          1.13 ms
sets M=20000 overlap=50% intersect  rebuild          0.36 ms
sets M=20000 overlap=50% difference single           1.38 ms
sets M=20000 overlap=50% difference auto             0.38 ms
sets M=20000 overlap=50% difference attempt          1.00 ms
sets M=20000 overlap=50% difference rebuild          0.37 ms
into M=10000 N=500 single          137.0 ns/key
into M=10000 N=500 auto            107.3 ns/key
```

## bench_collections

```
hashmap  n=1000     insert    14.1   hit     4.4   miss     3.5   iterate     0.8   ns/op
hashmap  n=10000    insert    14.3   hit     5.4   miss     4.4   iterate     1.0   ns/op
hashmap  n=100000   insert    26.5   hit     5.2   miss     4.3   iterate     3.8   ns/op
hashmap  n=1000000  insert    37.0   hit     9.6   miss     8.4   iterate     7.1   ns/op
spsc     single-thread        push+pop     2.5 ns/pair
spsc     cross-thread (2 OS)  push+pop    36.2 ns/item
mailbox  ring (capacity 1024 ) push+pop     0.6 ns/pair
region    1 chunk(s) of 512 B   create+fill+destroy    34.1 ns/region
region    8 chunk(s) of 512 B   create+fill+destroy   212.6 ns/region
bench_collections: all results verified
```

## bench_csv

```
# csv benchmark (report)

| Field | Value |
|---|---|
| Timestamp (UTC) | 2026-12-19T05:23:13Z |
| Timestamp (local) | 2026-12-19 07:23:13 +0200 |
| Velo version | 0.1.5 |
| CPU | Apple M6 (12 cores / 12 threads) |
| Cache | L1d 128 KiB / L2 20480 KiB / L3 n/a (sysctl reports no L3 cache) |
| Memory | 16.0 GB |
| OS | macOS 27.0 (26A425) (kernel 27.0.0) |
| Compiler | Apple clang version 21.0.0 (clang-2100.4.1.1) |
| libc | libSystem (macOS 27.0) (dynamic) |
| Git hash | 3f46a6901 (clean) |
| Git hash (full) | 3f46a69016dc954c1295575ecc1c41a53043b056 |
| Build type | Release |
| VELO_TENSOR_ACCEL | ON |
| VELO_HAVE_CBLAS | 1 |
| VELO_EXTERN (FFI) | ON |
| VELO_HAVE_SQLITE3 | 1 |
| CPU affinity | off |
| Load average (1/5/15m) | 1.71 1.73 1.74 |

Each row is one run's read of one file: wall time of the read
alone (process start excluded), MB/s over the file's bytes, and
the process's peak resident size.

| Contender | Shape | Mode | MB | Trial | s | MB/s | rows/s | Peak MB |
|---|---|---|---|---|---|---|---|---|
| velo-native | narrow | rows | 64.0 | 1 | 0.337 | 189.9 | 5668929 | - |
| velo-vm | narrow | rows | 8.0 | 1 | 0.460 | 17.4 | 532454 | - |
| py-reader | narrow | rows | 64.0 | 1 | 0.528 | 121.2 | 3618237 | 13.8 |
| py-reader | narrow | rows | 8.0 | 1 | 0.066 | 121.2 | 3711045 | 13.8 |
| velo-native | narrow | typed | 64.0 | 1 | 0.445 | 143.8 | 4293097 | - |
| velo-vm | narrow | typed | 8.0 | 1 | 0.637 | 12.6 | 384502 | - |
| py-typed | narrow | typed | 64.0 | 1 | 0.556 | 115.1 | 3436022 | 13.8 |
| py-typed | narrow | typed | 8.0 | 1 | 0.070 | 114.3 | 3498971 | 13.8 |
| py-dictreader | narrow | typed | 64.0 | 1 | 1.069 | 59.9 | 1787117 | 13.8 |
| py-dictreader | narrow | typed | 8.0 | 1 | 0.136 | 58.8 | 1800941 | 13.9 |
| py-pandas | narrow | typed | | | skipped | | | |
| py-pandas | narrow | typed | | | skipped | | | |
| velo-native | quoted | rows | 64.0 | 1 | 0.296 | 216.2 | 5420125 | - |
| velo-vm | quoted | rows | 8.0 | 1 | 0.395 | 20.3 | 518192 | - |
| py-reader | quoted | rows | 64.0 | 1 | 0.511 | 125.2 | 3139642 | 13.8 |
| py-reader | quoted | rows | 8.0 | 1 | 0.064 | 125.0 | 3198219 | 13.7 |
| velo-native | quoted | typed | 64.0 | 1 | 0.397 | 161.2 | 4041199 | - |
| velo-vm | quoted | typed | 8.0 | 1 | 0.545 | 14.7 | 375569 | - |
| py-typed | quoted | typed | 64.0 | 1 | 0.530 | 120.8 | 3027087 | 13.8 |
| py-typed | quoted | typed | 8.0 | 1 | 0.067 | 119.4 | 3055000 | 13.8 |
| py-dictreader | quoted | typed | 64.0 | 1 | 0.980 | 65.3 | 1637098 | 13.8 |
| py-dictreader | quoted | typed | 8.0 | 1 | 0.123 | 65.0 | 1664106 | 13.8 |
| py-pandas | quoted | typed | | | skipped | | | |
| py-pandas | quoted | typed | | | skipped | | | |
| velo-native | wide | rows | 64.0 | 1 | 0.215 | 297.7 | 529140 | - |
| velo-vm | wide | rows | 8.0 | 1 | 0.216 | 37.0 | 65838 | - |
| py-reader | wide | rows | 64.0 | 1 | 0.483 | 132.5 | 235538 | 13.8 |
| py-reader | wide | rows | 8.0 | 1 | 0.059 | 135.6 | 241034 | 13.8 |
```

## bench_lang_eval

```
domain.velo backend benchmark: bytecode VM vs native C
============================================================
bench method: 2 (docs/bench-method.md)
steady state: >= 200 ms per row and backend in 10 batches, 50 ms warm-up; median / min per run, cv = stddev/mean

---- engine phases (single core, 64 engine lives after 16875 warm-up) ----
  boot: scheduler create                 median     1.12 us  min     1.08 us
  boot: cluster boot + worker attach     median     0.04 us  min     0.04 us
  run: queue + run one trivial task      median     0.04 us  min     0.04 us
  shutdown: settle + cluster join        median     0.04 us  min     0.00 us
  shutdown: scheduler destroy            median     0.42 us  min     0.42 us
  boot + shutdown (no run)               median     1.63 us  min     1.58 us
  primitives (each on its own):
  wakeup pipe create + close             median     1.46 us  min     1.46 us
  thread spawn + join                    median     7.92 us  min     4.75 us
  map + first touch + unmap 256 KiB      median     7.21 us  min     6.96 us

---- process start (this harness = the VM's process; 10 spawns) ----
  start: exec to main                    median  2755.04 us  min  2690.42 us
  exit: main to the parent's waitpid     median   200.29 us  min   192.92 us

---- daemon mode (velo --serve; whole requests, 20 each, after 3 discarded) ----
  trivial: velo prog.velo (a process)              median    3217.0 us  min    3194.3 us
  trivial: velo --attach (a client process)        median    3468.8 us  min    3433.3 us
  trivial: veloattach (the small client)           median    1279.2 us  min    1265.1 us
  trivial: client half, cache warm                 median     461.3 us  min     449.3 us
  trivial: client half, uncached                   median     776.5 us  min     638.8 us
  stdlib imports: velo prog.velo (a process)       median  100255.6 us  min   99904.7 us
  stdlib imports: velo --attach (a client process) median    5617.3 us  min    5533.3 us
  stdlib imports: veloattach (the small client)    median    3344.8 us  min    3269.9 us
  stdlib imports: client half, cache warm          median    2439.8 us  min    2403.2 us
  stdlib imports: client half, uncached            median   98175.1 us  min   97448.9 us

1. straight-line arithmetic (2000 statements/run, no loop/call)
  bytecode VM : median       8.01 us/run  min       7.94 us/run  cv   0.5%  (K=3141 x 10)  249790206 stmts/s
                (first check 1538.0 us; best of 7: check 966.9 us, bytecode compile 434.4 us)
  native C    : median       0.00 us/run  min       0.00 us/run  cv   0.1%  (K=10000000 x 10)  [K at its cap: the C compiler folded the work away]
                (process: start 2557.0 us, exit 230.3 us; compile+link 175 ms, -O2, /usr/bin/cc)
  C speedup   :   n/a (work folded away)

2. compute  (nested loop L=100 => 10000 iters/run, sq() call each)
  bytecode VM : median     366.12 us/run  min     363.01 us/run  cv   0.8%  (K=63 x 10)  27313199 iters/s
                (first check 147.1 us; best of 7: check 95.4 us, bytecode compile 62.9 us)
  native C    : median       6.96 us/run  min       6.95 us/run  cv   0.4%  (K=1519 x 10)  1436828471 iters/s
                (process: start 2541.4 us, exit 225.5 us; compile+link 119 ms, -O2, /usr/bin/cc)
  C speedup   :  52.61x vs VM (medians)

3. run rate (trivial task: return 1) -- per-run floor, one engine life per run
  VM floor    : median       3.26 us/run  min       3.25 us/run  cv   0.5%  (K=7338 x 10)
                (first check 38.8 us; best of 7: check 21.8 us, bytecode compile 20.6 us)
  native floor: median       2.83 us/run  min       2.83 us/run  cv   0.2%  (K=3454 x 10)
                (process: start 2545.6 us, exit 226.4 us; compile+link 113 ms, -O2, /usr/bin/cc)
  C speedup   :   1.15x vs VM (medians)

4. spawn/join (8 children/run; cooperative, single core)
  bytecode VM : median       2.42 us/run  min       2.41 us/run  cv   0.3%  (K=14180 x 10)  3300285 completions/s
                (first check 73.8 us; best of 7: check 41.3 us, bytecode compile 27.4 us)
  native C    : median       0.82 us/run  min       0.82 us/run  cv   1.6%  (K=27472 x 10)  9710859 completions/s
                (process: start 2501.9 us, exit 225.6 us; compile+link 143 ms, -O2, /usr/bin/cc)
  C speedup   :   2.94x vs VM (medians)

5. ackermann ack(3,5) (recursion + if)
  bytecode VM : median     809.97 us/run  min     797.78 us/run  cv   0.6%  (K=28 x 10)
                (first check 87.9 us; best of 7: check 38.4 us, bytecode compile 28.6 us)
  native C    : median     101.46 us/run  min      99.67 us/run  cv   0.7%  (K=152 x 10)
                (process: start 2532.3 us, exit 228.5 us; compile+link 115 ms, -O2, /usr/bin/cc)
  C speedup   :   7.98x vs VM (medians)

6. bubblesort (mutable list, n=120)
  bytecode VM : median     386.25 us/run  min     383.71 us/run  cv   0.6%  (K=58 x 10)
                (first check 109.2 us; best of 7: check 36.5 us, bytecode compile 39.6 us)
  native C    : median       8.98 us/run  min       8.86 us/run  cv   0.6%  (K=1209 x 10)
                (process: start 2508.7 us, exit 228.8 us; compile+link 117 ms, -O2, /usr/bin/cc)
  C speedup   :  43.03x vs VM (medians)

7. mandelbrot (float kernel, 48x32)
  bytecode VM : median    1187.66 us/run  min    1182.71 us/run  cv   0.4%  (K=20 x 10)
                (first check 105.7 us; best of 7: check 38.5 us, bytecode compile 41.0 us)
  native C    : median      29.12 us/run  min      29.10 us/run  cv   0.1%  (K=722 x 10)
                (process: start 2522.3 us, exit 231.4 us; compile+link 115 ms, -O2, /usr/bin/cc)
  C speedup   :  40.79x vs VM (medians)

8. n-queens (recursion + list mutation, n=9)
  bytecode VM : median   14552.07 us/run  min   14110.58 us/run  cv   1.8%  (K=2 x 10)
                (first check 130.3 us; best of 7: check 43.0 us, bytecode compile 45.7 us)
  native C    : median     304.10 us/run  min     245.82 us/run  cv   8.3%  (K=50 x 10)
                (process: start 2523.2 us, exit 221.2 us; compile+link 119 ms, -O2, /usr/bin/cc)
  C speedup   :  47.85x vs VM (medians)

9. binary trees (struct alloc, depth 13)
  bytecode VM : median     818.62 us/run  min     809.12 us/run  cv   0.6%  (K=28 x 10)
                (first check 87.6 us; best of 7: check 36.0 us, bytecode compile 35.0 us)
  native C    : median      31.38 us/run  min      30.55 us/run  cv   3.3%  (K=564 x 10)
                (process: start 2571.0 us, exit 219.9 us; compile+link 117 ms, -O2, /usr/bin/cc)
  C speedup   :  26.09x vs VM (medians)

10. comprehensions (list/set/dict comp over range(300))
  bytecode VM : median      22.98 us/run  min      22.59 us/run  cv   0.7%  (K=1089 x 10)
                (first check 86.0 us; best of 7: check 32.8 us, bytecode compile 33.9 us)
  native C    : median       3.35 us/run  min       3.33 us/run  cv   0.5%  (K=3088 x 10)
                (process: start 2493.9 us, exit 222.0 us; compile+link 137 ms, -O2, /usr/bin/cc)
  C speedup   :   6.87x vs VM (medians)

11. list ops (append/index read+write/len, n=3000)
  bytecode VM : median     251.54 us/run  min     247.68 us/run  cv   0.8%  (K=87 x 10)
                (first check 97.9 us; best of 7: check 32.4 us, bytecode compile 37.1 us)
  native C    : median       4.64 us/run  min       4.64 us/run  cv   0.0%  (K=2615 x 10)
                (process: start 2545.8 us, exit 233.9 us; compile+link 115 ms, -O2, /usr/bin/cc)
  C speedup   :  54.20x vs VM (medians)

12. dict ops (insert + lookup, n=400, hashed)
  bytecode VM : median      27.69 us/run  min      27.51 us/run  cv   0.6%  (K=910 x 10)
                (first check 89.7 us; best of 7: check 29.0 us, bytecode compile 29.1 us)
  native C    : median       3.14 us/run  min       3.12 us/run  cv   0.8%  (K=3247 x 10)
                (process: start 2529.9 us, exit 232.0 us; compile+link 144 ms, -O2, /usr/bin/cc)
  C speedup   :   8.83x vs VM (medians)

13. set ops (add + in, n=400, hashed)
  bytecode VM : median      33.56 us/run  min      33.33 us/run  cv   0.6%  (K=741 x 10)
                (first check 101.9 us; best of 7: check 31.7 us, bytecode compile 34.0 us)
  native C    : median       3.42 us/run  min       3.38 us/run  cv   0.6%  (K=2980 x 10)
                (process: start 2532.1 us, exit 223.4 us; compile+link 137 ms, -O2, /usr/bin/cc)
  C speedup   :   9.81x vs VM (medians)

14. pattern matching (sum dispatch + literal/or/guard, 2000x)
  bytecode VM : median     335.32 us/run  min     327.86 us/run  cv   1.2%  (K=66 x 10)
                (first check 114.8 us; best of 7: check 40.1 us, bytecode compile 40.0 us)
  native C    : median       8.35 us/run  min       8.07 us/run  cv   1.7%  (K=1660 x 10)
                (process: start 2564.6 us, exit 224.4 us; compile+link 119 ms, -O2, /usr/bin/cc)
  C speedup   :  40.15x vs VM (medians)

15. channels (producer/consumer, 500 send/recv)
  bytecode VM : median      26.19 us/run  min      26.05 us/run  cv   0.2%  (K=956 x 10)  19094397 send/recv/s
                (first check 114.4 us; best of 7: check 40.0 us, bytecode compile 41.5 us)
  native C    : median       4.16 us/run  min       4.13 us/run  cv   0.3%  (K=3900 x 10)  120192929 send/recv/s
                (process: start 2558.7 us, exit 224.3 us; compile+link 144 ms, -O2, /usr/bin/cc)
  C speedup   :   6.29x vs VM (medians)

16. strings (concat/str/len/startswith/upper, 500x)
  bytecode VM : median      66.62 us/run  min      65.67 us/run  cv   0.7%  (K=377 x 10)
                (first check 107.1 us; best of 7: check 31.1 us, bytecode compile 35.2 us)
  native C    : median      16.37 us/run  min      16.16 us/run  cv   0.7%  (K=554 x 10)
                (process: start 2569.9 us, exit 223.8 us; compile+link 126 ms, -O2, /usr/bin/cc)
  C speedup   :   4.07x vs VM (medians)

17. HTTP server throughput (50 sequential GET / requests)
  bytecode VM : median    4191.43 us/run  min    4142.54 us/run  cv   1.0%  (K=6 x 10)  11929 req/s
                (first check 10543.8 us; best of 7: check 8739.9 us, bytecode compile 12700.2 us)
  native C    : median    3571.33 us/run  min    3515.17 us/run  cv   2.0%  (K=8 x 10)  14000 req/s
                (process: start 2509.3 us, exit 229.2 us; compile+link 1659 ms, -O2, /usr/bin/cc)
  C speedup   :   1.17x vs VM (medians)

18. HTTPS/TLS round trip (30 fresh handshakes + echo)
  bytecode VM : median   18304.08 us/run  min   18170.21 us/run  cv   0.7%  (K=1 x 10)  1639 handshake+roundtrip/s
                (first check 416.5 us; best of 7: check 197.7 us, bytecode compile 195.8 us)
  native C    : median   21862.88 us/run  min   21636.46 us/run  cv   0.4%  (K=1 x 10)  1372 handshake+roundtrip/s
                (process: start 2565.5 us, exit 224.3 us; compile+link 239 ms, -O2, /usr/bin/cc)
  C speedup   :   0.84x vs VM (medians)

19. text classifier: train (logistic regression, 60 epochs)
  bytecode VM : median   19561.17 us/run  min   19374.96 us/run  cv   0.7%  (K=1 x 10)  3067 epoch/s
                (first check 65605.6 us; best of 7: check 11165.2 us, bytecode compile 26493.2 us)
  native C    : median    9738.08 us/run  min    9711.75 us/run  cv   0.4%  (K=1 x 10)  6161 epoch/s
                (process: start 2551.5 us, exit 228.5 us; compile+link 412 ms, -O2, /usr/bin/cc)
  C speedup   :   2.01x vs VM (medians)

20. text classifier: predict (single-message batches, 500x)
  bytecode VM : median   21382.62 us/run  min   21278.33 us/run  cv   0.4%  (K=1 x 10)  23383 prediction/s
                (first check 65301.4 us; best of 7: check 11167.8 us, bytecode compile 26522.5 us)
  native C    : median   10375.71 us/run  min   10313.42 us/run  cv   0.3%  (K=1 x 10)  48189 prediction/s
                (process: start 2530.7 us, exit 221.3 us; compile+link 416 ms, -O2, /usr/bin/cc)
  C speedup   :   2.06x vs VM (medians)

21. JSON parse (fixed document, 400x)
  bytecode VM : median   12261.26 us/run  min   12216.96 us/run  cv   0.3%  (K=2 x 10)  32623 parse/s
                (first check 2436.5 us; best of 7: check 1851.0 us, bytecode compile 2776.2 us)
  native C    : median     699.70 us/run  min     693.17 us/run  cv   0.8%  (K=24 x 10)  571673 parse/s
                (process: start 2541.6 us, exit 223.6 us; compile+link 280 ms, -O2, /usr/bin/cc)
  C speedup   :  17.52x vs VM (medians)

22. tensor matmul 64x64 F32 (pure-C kernel)
  bytecode VM : median     685.18 us/run  min     674.22 us/run  cv   0.7%  (K=34 x 10)
                (first check 113.8 us; best of 7: check 39.9 us, bytecode compile 39.9 us)
  native C    : median     354.44 us/run  min     354.24 us/run  cv   0.0%  (K=42 x 10)
                (process: start 2512.8 us, exit 224.9 us; compile+link 150 ms, -O2, /usr/bin/cc)
  C speedup   :   1.93x vs VM (medians)

23. tensor matmul 64x64 F32 (CBLAS-accelerated kernel)
  bytecode VM : median     345.53 us/run  min     340.92 us/run  cv   1.9%  (K=57 x 10)
                (first check 117.5 us; best of 7: check 36.0 us, bytecode compile 40.4 us)
  native C    : median      13.52 us/run  min      13.48 us/run  cv   0.3%  (K=717 x 10)
                (process: start 2508.2 us, exit 224.1 us; compile+link 148 ms, -O2, /usr/bin/cc)
  C speedup   :  25.55x vs VM (medians)

24. keyed: Set[K] hand-written __hash__/__eq__ (n=10k)
  bytecode VM : median    5928.06 us/run  min    5905.61 us/run  cv   0.2%  (K=4 x 10)
                (first check 128.1 us; best of 7: check 40.0 us, bytecode compile 40.5 us)
  native C    : median     116.41 us/run  min     113.82 us/run  cv   5.3%  (K=122 x 10)
                (process: start 2539.8 us, exit 239.7 us; compile+link 148 ms, -O2, /usr/bin/cc)
  C speedup   :  50.93x vs VM (medians)

25. keyed: Set[K] @derive[eq, hash] (n=10k)
  bytecode VM : median    1146.71 us/run  min    1139.49 us/run  cv   0.3%  (K=21 x 10)
                (first check 224.8 us; best of 7: check 43.0 us, bytecode compile 44.5 us)
  native C    : median     124.05 us/run  min     121.99 us/run  cv   2.3%  (K=112 x 10)
                (process: start 2550.5 us, exit 223.9 us; compile+link 150 ms, -O2, /usr/bin/cc)
  C speedup   :   9.24x vs VM (medians)

26. keyed: Set[int] baseline (n=10k)
  bytecode VM : median     759.22 us/run  min     754.39 us/run  cv   0.8%  (K=30 x 10)
                (first check 101.5 us; best of 7: check 31.7 us, bytecode compile 35.0 us)
  native C    : median      87.55 us/run  min      87.07 us/run  cv   0.6%  (K=202 x 10)
                (process: start 2545.4 us, exit 226.7 us; compile+link 136 ms, -O2, /usr/bin/cc)
  C speedup   :   8.67x vs VM (medians)

27. keyed: Dict[K, int] hand-written dunders (n=10k)
  bytecode VM : median    5935.92 us/run  min    5928.19 us/run  cv   0.2%  (K=4 x 10)
                (first check 118.5 us; best of 7: check 36.7 us, bytecode compile 38.5 us)
  native C    : median     199.85 us/run  min     195.07 us/run  cv   5.2%  (K=92 x 10)
                (process: start 2562.3 us, exit 223.2 us; compile+link 155 ms, -O2, /usr/bin/cc)
  C speedup   :  29.70x vs VM (medians)

28. keyed: control -- K(i) built, Set[int] keyed by k.x (n=10k)
  bytecode VM : median    1137.06 us/run  min    1129.50 us/run  cv   0.4%  (K=21 x 10)
                (first check 129.5 us; best of 7: check 44.9 us, bytecode compile 49.5 us)
  native C    : median     153.31 us/run  min     151.80 us/run  cv   2.1%  (K=126 x 10)
                (process: start 2439.1 us, exit 223.9 us; compile+link 145 ms, -O2, /usr/bin/cc)
  C speedup   :   7.42x vs VM (medians)

29. parallel for (CPU-bound, 2000 slots x 300-step LCG; single scheduler)
  bytecode VM : median   10079.90 us/run  min   10003.23 us/run  cv   0.5%  (K=2 x 10)  198415 slots/s
                (first check 140.8 us; best of 7: check 49.2 us, bytecode compile 57.8 us)
  native C    : median    1867.53 us/run  min    1867.10 us/run  cv   0.1%  (K=10 x 10)  1070931 slots/s
                (process: start 2569.9 us, exit 244.6 us; compile+link 150 ms, -O2, /usr/bin/cc)
  C speedup   :   5.40x vs VM (medians)

30. spawn fan-out/join in a Domain (500 CPU-bound children; single scheduler)
  bytecode VM : median    2679.46 us/run  min    2662.12 us/run  cv   0.3%  (K=8 x 10)  186605 children/s
                (first check 116.6 us; best of 7: check 40.3 us, bytecode compile 44.0 us)
  native C    : median     508.51 us/run  min     508.38 us/run  cv   0.1%  (K=19 x 10)  983265 children/s
                (process: start 2549.0 us, exit 222.6 us; compile+link 146 ms, -O2, /usr/bin/cc)
  C speedup   :   5.27x vs VM (medians)

31. keyed: Dict[int, int] baseline (n=10k)
  bytecode VM : median     727.84 us/run  min     724.78 us/run  cv   0.4%  (K=31 x 10)
                (first check 94.9 us; best of 7: check 31.0 us, bytecode compile 31.8 us)
  native C    : median      94.96 us/run  min      94.62 us/run  cv   0.4%  (K=196 x 10)
                (process: start 2453.3 us, exit 224.0 us; compile+link 141 ms, -O2, /usr/bin/cc)
  C speedup   :   7.66x vs VM (medians)

32. hot int loop (2M iterations: (s + i*3) % 1000003)
  bytecode VM : median   33249.69 us/run  min   32364.50 us/run  cv   1.4%  (K=1 x 10)  60150941 iters/s
                (first check 76.8 us; best of 7: check 26.8 us, bytecode compile 26.2 us)
  native C    : median    5026.93 us/run  min    5025.80 us/run  cv   0.0%  (K=4 x 10)  397856963 iters/s
                (process: start 2546.5 us, exit 224.5 us; compile+link 114 ms, -O2, /usr/bin/cc)
  C speedup   :   6.61x vs VM (medians)

33. hot float loop (2M iterations: recurrence + compare + accumulate)
  bytecode VM : median   44237.17 us/run  min   44031.04 us/run  cv   0.3%  (K=1 x 10)  45210852 iters/s
                (first check 93.9 us; best of 7: check 31.7 us, bytecode compile 30.0 us)
  native C    : median    4208.26 us/run  min    4206.25 us/run  cv   0.0%  (K=4 x 10)  475256357 iters/s
                (process: start 2553.3 us, exit 221.5 us; compile+link 115 ms, -O2, /usr/bin/cc)
  C speedup   :  10.51x vs VM (medians)

---- size scaling: collections, ns per op (flat = O(1), ~10x per decade = linear) ----

S1. List[int]: append, index read, index write, iterate, slice
  n=1000     VM       20.1 ns/op   native        2.6 ns/op   (7.75x)
  n=10000    VM       40.6 ns/op   native        1.8 ns/op   (22.86x)
  n=100000   VM       38.2 ns/op   native        1.5 ns/op   (26.04x)
  n=1000000  VM       24.2 ns/op   native        1.3 ns/op   (19.32x)

S2. Set[int]: add, lookup (`in`)
  n=1000     VM       69.0 ns/op   native       15.8 ns/op   (4.38x)
  n=10000    VM       80.2 ns/op   native       23.8 ns/op   (3.37x)
  n=100000   VM       78.9 ns/op   native       33.5 ns/op   (2.35x)

S3. Dict[int, int]: set, get, `in`
  n=1000     VM       49.1 ns/op   native       11.8 ns/op   (4.16x)
  n=10000    VM       59.8 ns/op   native       15.2 ns/op   (3.93x)
  n=100000   VM       55.1 ns/op   native       24.4 ns/op   (2.26x)

S4. Dict[str, int]: set, get, `in` (key built by str(i))
  n=1000     VM      113.9 ns/op   native       69.2 ns/op   (1.65x)
  n=10000    VM      130.8 ns/op   native       74.5 ns/op   (1.76x)
  n=100000   VM      109.9 ns/op   native       73.5 ns/op   (1.50x)

S5. str: concat in a loop, split, join
  n=1000     VM       28.9 ns/op   native       13.2 ns/op   (2.19x)
  n=10000    VM       43.5 ns/op   native       12.2 ns/op   (3.57x)
  n=100000   VM       39.5 ns/op   native       12.6 ns/op   (3.13x)

34. JSON encode via to_json() + serialize (order, 400x)
  bytecode VM : median   16936.28 us/run  min   16851.21 us/run  cv   0.4%  (K=2 x 10)  23618 encode/s
                (first check 6131.1 us; best of 7: check 2333.8 us, bytecode compile 3263.9 us)
  native C    : median    2623.87 us/run  min    2582.33 us/run  cv   1.0%  (K=6 x 10)  152447 encode/s
                (process: start 2519.6 us, exit 229.3 us; compile+link 450 ms, -O2, /usr/bin/cc)
  C speedup   :   6.45x vs VM (medians)

35. JSON encode via json.encode, the writer path (order, 400x)
  bytecode VM : median    6591.96 us/run  min    6570.15 us/run  cv   0.2%  (K=3 x 10)  60680 encode/s
                (first check 3711.5 us; best of 7: check 2317.6 us, bytecode compile 3060.2 us)
  native C    : median    1594.59 us/run  min    1569.96 us/run  cv   1.0%  (K=7 x 10)  250849 encode/s
                (process: start 2550.2 us, exit 228.2 us; compile+link 404 ms, -O2, /usr/bin/cc)
  C speedup   :   4.13x vs VM (medians)

36. HTML build + render (10k-row table)
  bytecode VM : median   92389.94 us/run  min   91441.00 us/run  cv   0.5%  (K=1 x 10)  108237 rows/s
                (first check 3441.1 us; best of 7: check 2540.7 us, bytecode compile 3763.9 us)
  native C    : median   10374.90 us/run  min   10366.62 us/run  cv   0.1%  (K=1 x 10)  963865 rows/s
                (process: start 2556.9 us, exit 224.3 us; compile+link 323 ms, -O2, /usr/bin/cc)
  C speedup   :   8.91x vs VM (medians)

37. HTML 2000 cards, builder chain
  bytecode VM : median   37957.98 us/run  min   37690.46 us/run  cv   0.6%  (K=1 x 10)  52690 cards/s
                (first check 3477.6 us; best of 7: check 2655.1 us, bytecode compile 4108.8 us)
  native C    : median    3701.51 us/run  min    3685.04 us/run  cv   0.2%  (K=4 x 10)  540320 cards/s
                (process: start 2536.7 us, exit 221.2 us; compile+link 321 ms, -O2, /usr/bin/cc)
  C speedup   :  10.25x vs VM (medians)

38. HTML 2000 cards, @template
  bytecode VM : median   40396.19 us/run  min   40312.33 us/run  cv   0.3%  (K=1 x 10)  49510 cards/s
                (first check 21264.4 us; best of 7: check 5625.8 us, bytecode compile 13828.4 us)
  native C    : median    3847.44 us/run  min    3836.06 us/run  cv   0.2%  (K=4 x 10)  519827 cards/s
                (process: start 2524.1 us, exit 219.8 us; compile+link 326 ms, -O2, /usr/bin/cc)
  C speedup   :  10.50x vs VM (medians)

39. hash fast: Dict[int, int] (row 31, n=10k)
  bytecode VM : median     726.03 us/run  min     721.45 us/run  cv   0.6%  (K=31 x 10)
                (first check 95.1 us; best of 7: check 30.9 us, bytecode compile 35.0 us)
  native C    : median      94.06 us/run  min      92.97 us/run  cv   0.5%  (K=206 x 10)
                (process: start 2567.2 us, exit 227.7 us; compile+link 140 ms, -O2, /usr/bin/cc)
  C speedup   :   7.72x vs VM (medians)

39. hash fast: Dict[K, int] hand __hash__ (row 27, n=10k)
  bytecode VM : median    5776.29 us/run  min    5746.16 us/run  cv   0.4%  (K=4 x 10)
                (first check 114.5 us; best of 7: check 36.5 us, bytecode compile 44.9 us)
  native C    : median     104.91 us/run  min     103.49 us/run  cv   0.6%  (K=200 x 10)
                (process: start 2506.6 us, exit 227.9 us; compile+link 155 ms, -O2, /usr/bin/cc)
  C speedup   :  55.06x vs VM (medians)

39. hash fast: Dict[str, int] (row S4, n=10k)
  bytecode VM : median    2020.48 us/run  min    1998.77 us/run  cv   0.5%  (K=12 x 10)
                (first check 106.6 us; best of 7: check 36.8 us, bytecode compile 48.8 us)
  native C    : median     775.39 us/run  min     763.16 us/run  cv   0.7%  (K=22 x 10)
                (process: start 2481.0 us, exit 223.6 us; compile+link 148 ms, -O2, /usr/bin/cc)
  C speedup   :   2.61x vs VM (medians)

40. hash process: Dict[int, int] (row 31, n=10k)
  bytecode VM : median     741.85 us/run  min     736.04 us/run  cv   0.5%  (K=31 x 10)
                (first check 91.0 us; best of 7: check 30.8 us, bytecode compile 32.6 us)
  native C    : median      94.73 us/run  min      93.45 us/run  cv   0.8%  (K=210 x 10)
                (process: start 2466.9 us, exit 226.0 us; compile+link 141 ms, -O2, /usr/bin/cc)
  C speedup   :   7.83x vs VM (medians)

40. hash process: Dict[K, int] hand __hash__ (row 27, n=10k)
  bytecode VM : median    5924.14 us/run  min    5908.84 us/run  cv   0.4%  (K=4 x 10)
                (first check 115.6 us; best of 7: check 38.4 us, bytecode compile 38.8 us)
  native C    : median     201.88 us/run  min     197.20 us/run  cv   1.7%  (K=104 x 10)
                (process: start 2535.7 us, exit 228.3 us; compile+link 154 ms, -O2, /usr/bin/cc)
  C speedup   :  29.34x vs VM (medians)

40. hash process: Dict[str, int] (row S4, n=10k)
  bytecode VM : median    2220.34 us/run  min    2200.02 us/run  cv   0.4%  (K=10 x 10)
                (first check 106.8 us; best of 7: check 36.7 us, bytecode compile 49.5 us)
  native C    : median     969.77 us/run  min     964.50 us/run  cv   0.4%  (K=18 x 10)
                (process: start 2477.2 us, exit 222.7 us; compile+link 147 ms, -O2, /usr/bin/cc)
  C speedup   :   2.29x vs VM (medians)

41. hash container: Dict[int, int] (row 31, n=10k)
  bytecode VM : median     952.63 us/run  min     943.91 us/run  cv   0.6%  (K=25 x 10)
                (first check 91.7 us; best of 7: check 31.5 us, bytecode compile 32.9 us)
  native C    : median     486.61 us/run  min     485.46 us/run  cv   0.1%  (K=34 x 10)
                (process: start 2561.4 us, exit 225.6 us; compile+link 142 ms, -O2, /usr/bin/cc)
  C speedup   :   1.96x vs VM (medians)

41. hash container: Dict[K, int] hand __hash__ (row 27, n=10k)
  bytecode VM : median    6156.71 us/run  min    6130.26 us/run  cv   1.5%  (K=6 x 10)
                (first check 115.1 us; best of 7: check 37.3 us, bytecode compile 38.8 us)
  native C    : median     553.03 us/run  min     552.33 us/run  cv   0.1%  (K=28 x 10)
                (process: start 2540.6 us, exit 229.6 us; compile+link 154 ms, -O2, /usr/bin/cc)
  C speedup   :  11.13x vs VM (medians)

41. hash container: Dict[str, int] (row S4, n=10k)
  bytecode VM : median    2491.77 us/run  min    2457.52 us/run  cv   0.8%  (K=9 x 10)
                (first check 107.8 us; best of 7: check 37.2 us, bytecode compile 49.8 us)
  native C    : median    1196.25 us/run  min    1189.10 us/run  cv   0.4%  (K=14 x 10)
                (process: start 2568.0 us, exit 234.8 us; compile+link 148 ms, -O2, /usr/bin/cc)
  C speedup   :   2.08x vs VM (medians)

42. TOML parse (10 KB settings file, 20x)
  bytecode VM : median   88013.54 us/run  min   87890.79 us/run  cv   0.1%  (K=1 x 10)  227 parse/s
                (first check 24278.8 us; best of 7: check 21572.2 us, bytecode compile 13204.5 us)
  native C    : median    4888.03 us/run  min    4846.93 us/run  cv   0.5%  (K=4 x 10)  4092 parse/s
                (process: start 2542.0 us, exit 231.0 us; compile+link 680 ms, -O2, /usr/bin/cc)
  C speedup   :  18.01x vs VM (medians)

43. SVG build + render (10k rects)
  bytecode VM : median  214818.40 us/run  min  214586.71 us/run  cv   0.1%  (K=1 x 10)  46551 rects/s
                (first check 25532.3 us; best of 7: check 22770.5 us, bytecode compile 35720.7 us)
  native C    : median   20162.65 us/run  min   20072.12 us/run  cv   0.5%  (K=1 x 10)  495967 rects/s
                (process: start 2499.6 us, exit 223.1 us; compile+link 883 ms, -O2, /usr/bin/cc)
  C speedup   :  10.65x vs VM (medians)

44. zlib round trip (1 MB, levels 6 and 1, streamed inflate)
  bytecode VM : median   14128.85 us/run  min   14011.62 us/run  cv   1.1%  (K=2 x 10)
                (first check 718.3 us; best of 7: check 394.7 us, bytecode compile 437.7 us)
  native C    : median   11056.44 us/run  min   10886.04 us/run  cv   0.9%  (K=1 x 10)
                (process: start 2549.7 us, exit 239.2 us; compile+link 176 ms, -O2, /usr/bin/cc)
  C speedup   :   1.28x vs VM (medians)

45. XML parse + walk, then reader events (510 KB)
  bytecode VM : median  243755.67 us/run  min  241294.46 us/run  cv   0.6%  (K=1 x 10)
                (first check 12624.8 us; best of 7: check 10899.2 us, bytecode compile 16883.2 us)
  native C    : median   60484.65 us/run  min   60403.42 us/run  cv   0.9%  (K=1 x 10)
                (process: start 2481.3 us, exit 227.8 us; compile+link 673 ms, -O2, /usr/bin/cc)
  C speedup   :   4.03x vs VM (medians)

46. auto-parallel comprehension (square wave, 2000 x 100 harmonics; single scheduler)
  bytecode VM : median   12897.70 us/run  min   12805.00 us/run  cv   0.5%  (K=2 x 10)  155066 elements/s
                (first check 365.3 us; best of 7: check 86.4 us, bytecode compile 83.2 us)
  native C    : median     493.02 us/run  min     490.20 us/run  cv   0.5%  (K=36 x 10)  4056628 elements/s
                (process: start 2577.4 us, exit 229.9 us; compile+link 134 ms, -O2, /usr/bin/cc)
  C speedup   :  26.16x vs VM (medians)

47. markdown to_html (60 KB document)
  bytecode VM : median   64024.96 us/run  min   63837.21 us/run  cv   0.3%  (K=1 x 10)
                (first check 39286.5 us; best of 7: check 38128.2 us, bytecode compile 34240.0 us)
  native C    : median    5517.86 us/run  min    5464.61 us/run  cv   0.5%  (K=4 x 10)
                (process: start 2536.2 us, exit 235.2 us; compile+link 1238 ms, -O2, /usr/bin/cc)
  C speedup   :  11.60x vs VM (medians)

---- floor-amortized (per-kernel compute, engine floor divided out) ----

A1. integer hash (100-step LCG x repeat)  (3000 kernels per run)
  bytecode VM : median      1.688 us/kernel  min      1.684 us/kernel  cv   0.3%  (K=5 x 10)
                (first check 110.0 us; best of 7: check 31.8 us, bytecode compile 31.2 us)
  native C    : median      0.293 us/kernel  min      0.293 us/kernel  cv   0.1%  (K=15 x 10)
                (process: start 2485.3 us, exit 222.1 us; compile+link 115 ms, -O2, /usr/bin/cc)
  C speedup   :   5.76x vs VM (medians)

A2. recursion (fibonacci x repeat)  (1000 kernels per run)
  bytecode VM : median     96.319 us/kernel  min     95.896 us/kernel  cv   0.3%  (K=1 x 10)
                (first check 90.5 us; best of 7: check 31.5 us, bytecode compile 32.2 us)
  native C    : median      4.430 us/kernel  min      4.370 us/kernel  cv   5.0%  (K=4 x 10)
                (process: start 2495.0 us, exit 230.9 us; compile+link 115 ms, -O2, /usr/bin/cc)
  C speedup   :  21.74x vs VM (medians)

A3. float kernel (mandelbrot escape x repeat)  (3000 kernels per run)
  bytecode VM : median      3.297 us/kernel  min      3.279 us/kernel  cv   0.2%  (K=4 x 10)
                (first check 106.5 us; best of 7: check 34.8 us, bytecode compile 35.8 us)
  native C    : median      0.107 us/kernel  min      0.107 us/kernel  cv   0.0%  (K=58 x 10)
                (process: start 2534.4 us, exit 226.6 us; compile+link 115 ms, -O2, /usr/bin/cc)
  C speedup   :  30.79x vs VM (medians)

A4. list build+sum (50-element x repeat)  (2000 kernels per run)
  bytecode VM : median      3.122 us/kernel  min      3.071 us/kernel  cv   1.2%  (K=4 x 10)
                (first check 107.0 us; best of 7: check 33.0 us, bytecode compile 36.6 us)
  native C    : median      0.084 us/kernel  min      0.084 us/kernel  cv   0.8%  (K=84 x 10)
                (process: start 2461.3 us, exit 225.0 us; compile+link 115 ms, -O2, /usr/bin/cc)
  C speedup   :  36.99x vs VM (medians)

note: a steady figure is one call of the program's bench_main inside a running engine; the engine's boot and shutdown are the phases above, row 3 is one whole engine life per run.
      first check is one sample of a fresh AST; the rest are the best of 7, later checks re-reading it. Loading is untimed.
```

## bench_multicore

```
bench_multicore: 12 logical CPUs, sweep up to 12 schedulers, scale 100%, cpu affinity off
---- paired: every scheduler shares the cluster sync pair ----
yield       n=1  32768 tasks x 20          0.8137 s     0.805 Mops/s  speedup  1.00x
yield       n=2  32768 tasks x 20          0.4208 s     1.557 Mops/s  speedup  1.93x
yield       n=4  32768 tasks x 20          0.2207 s     2.969 Mops/s  speedup  3.69x
yield       n=8  32768 tasks x 20          0.1179 s     5.557 Mops/s  speedup  6.90x
spawn       n=1  1048575 nodes             0.3568 s     2.939 Mops/s  speedup  1.00x
spawn       n=2  1048575 nodes             0.2452 s     4.276 Mops/s  speedup  1.46x
spawn       n=4  1048575 nodes             0.1442 s     7.269 Mops/s  speedup  2.47x
spawn       n=8  1048575 nodes             0.0975 s    10.759 Mops/s  speedup  3.66x
pingpong    n=1  1 pair x 50000 rt         0.0038 s    26.659 Mops/s  speedup  1.00x  rt latency      75 ns (local mailbox, no bus)
pingpong    n=2  1 pair x 50000 rt         0.1681 s     0.595 Mops/s  speedup  0.02x  rt latency    3362 ns (via bus)
pingpong    n=4  2 pairs x 50000 rt        0.6434 s     0.311 Mops/s  speedup  0.01x  rt latency   12868 ns (via bus)
pingpong    n=8  4 pairs x 50000 rt        0.7556 s     0.529 Mops/s  speedup  0.02x  rt latency   15111 ns (via bus)
imbalance   n=1  200000 tasks, steal on    0.4845 s     0.413 Mops/s  speedup  1.00x
imbalance   n=2  200000 tasks, steal on    0.2619 s     0.764 Mops/s  speedup  1.85x  steal off 0.4845 s (on/off 1.85x)
imbalance   n=4  200000 tasks, steal on    0.1342 s     1.490 Mops/s  speedup  3.61x  steal off 0.4845 s (on/off 3.61x)
imbalance   n=8  200000 tasks, steal on    0.0813 s     2.459 Mops/s  speedup  5.96x  steal off 0.4845 s (on/off 5.96x)
---- unpaired (/u): no sync pair, the velo driver's ordinary cores; an idle core parks passive in a termination group ----
yield/u     n=1  32768 tasks x 20          0.8142 s     0.805 Mops/s  speedup  1.00x  vs paired  1.00x  idled-out 0/1
yield/u     n=2  32768 tasks x 20          0.4210 s     1.557 Mops/s  speedup  1.93x  vs paired  1.00x  idled-out 0/2
yield/u     n=4  32768 tasks x 20          0.2203 s     2.975 Mops/s  speedup  3.70x  vs paired  1.00x  idled-out 0/4
yield/u     n=8  32768 tasks x 20          0.1178 s     5.562 Mops/s  speedup  6.91x  vs paired  1.00x  idled-out 0/8
spawn/u     n=1  1048575 nodes             0.3526 s     2.974 Mops/s  speedup  1.00x  vs paired  1.01x  idled-out 0/1
spawn/u     n=2  1048575 nodes             0.2069 s     5.068 Mops/s  speedup  1.70x  vs paired  1.19x  idled-out 0/2
spawn/u     n=4  1048575 nodes             0.1381 s     7.591 Mops/s  speedup  2.55x  vs paired  1.04x  idled-out 0/4
spawn/u     n=8  1048575 nodes             0.0935 s    11.213 Mops/s  speedup  3.77x  vs paired  1.04x  idled-out 0/8
pingpong/u  n=1  1 pair x 50000 rt         0.0036 s    27.937 Mops/s  speedup  1.00x  vs paired  1.05x  rt latency      72 ns (local mailbox, no bus)
pingpong/u  n=2  1 pair x 50000 rt         0.0902 s     1.109 Mops/s  speedup  0.04x  vs paired  1.86x  rt latency    1804 ns (via bus)
pingpong/u  n=4  2 pairs x 50000 rt        0.1581 s     1.265 Mops/s  speedup  0.05x  vs paired  4.07x  rt latency    3163 ns (via bus)
pingpong/u  n=8  4 pairs x 50000 rt        0.2292 s     1.745 Mops/s  speedup  0.06x  vs paired  3.30x  rt latency    4584 ns (via bus)
imbalance/u n=1  200000 tasks, steal on    0.4845 s     0.413 Mops/s  speedup  1.00x  vs paired  1.00x
imbalance/u n=2  200000 tasks, steal on    0.2611 s     0.766 Mops/s  speedup  1.86x  vs paired  1.00x  steal off 0.4845 s (on/off 1.86x) idled-out 0/2
imbalance/u n=4  200000 tasks, steal on    0.1342 s     1.490 Mops/s  speedup  3.61x  vs paired  1.00x  steal off 0.4845 s (on/off 3.61x) idled-out 0/4
imbalance/u n=8  200000 tasks, steal on    0.0809 s     2.471 Mops/s  speedup  5.99x  vs paired  1.00x  steal off 0.4846 s (on/off 5.99x) idled-out 0/8
bench_multicore: all results verified
```

## bench_ptrie

```
ptrie benchmark (WIDTH=6)  N=500000 keys  M=1000000 churn ops  (bare thread)
------------------------------------------------------------
insert  :   150.2 ns/op        6.66 M/s   (with GC)   ~31910 live bytes/key
find hit :    20.7 ns/find     48.41 M/s
find miss:    15.0 ns/find     66.55 M/s
walk    :     3.4 ns/entry   291.38 M/s
replace :   162.4 ns/op        6.16 M/s   (with GC; reclaim is 29.2 ns/op of that)
reclaim :  7476.8 ns/call    over 3907 calls, steady pending ~1328 nodes
insert  :   203.9 ns/op        4.90 M/s   (compute only, no GC)
------------------------------------------------------------
allocation traffic (malloc+free of 48-byte node blocks):
  2 pairs/op :     5.6 ns/op
  4 pairs/op :     5.8 ns/op
  6 pairs/op :     5.9 ns/op
  8 pairs/op :     5.6 ns/op
  (a build/replace path-copies ~4 nodes for N=500000; compare to replace ns/op above)
------------------------------------------------------------
interpretation (is Phase 4 warranted?):
  - reclamation is 18% of write cost (freeing scattered nodes);
    an arena with bulk reset is where Phase 4 would help writes.
  - live overhead ~31910 bytes/key -> memory is NOT a concern,
    so compaction for footprint is not justified.
  - reads allocate nothing; their cost is cache misses per level,
    addressed by a wider WIDTH (fewer levels), not the allocator.
```

## bench_ptrie_append_off -- not run (takes its sizes as arguments; its own gate runs it)

## bench_ptrie_append_on -- not run (takes its sizes as arguments; its own gate runs it)

## bench_ptrie_attempts

```
bench_ptrie_attempts: scale 100%, up to 8 writers
bench_ptrie_attempts: load1 n/a at start
one attempt = `body` reads + one increment of a shared counter; a re-run takes the commit gate
  body   W   commits    holds hold-mean-ns  hold-max-ns   reruns/c   limbo-pk  commits/s
     1   1     20000        0            0            0      0.000         64   12310223
     1   2     40000    21341          152         1166      0.534        256    6616264
     1   4     80000    37244          163         1125      0.466        192    6040566
     1   8    160000    42613          320         9208      0.266        206    4628837
    64   1      4000        0            0            0      0.000         64    1294254
    64   2      8000     7828          885         4542      0.979        128     947119
    64   4     16000    15918         1160         9833      0.995        124     744700
    64   8     32000    30831         1686        12208      0.963        116     475335
 10000   1       100        0            0            0      0.000         64      14833
 10000   2       200      199        66479        70250      0.995        128      12774
 10000   4       400      399        92800       128250      0.998        126      10816
 10000   8       800      799       127471       373708      0.999        126       7865
bench_ptrie_attempts: load1 n/a at end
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
      width 3B:96.0% 4B:4.0%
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
   (e) variable-width child offsets: 21 nodes, saves 5.4% (no width tag counted)
      width 3B:81.0% 4B:19.0%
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
      width 1B:0.0% 2B:0.1% 3B:28.3% 4B:71.6%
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

== str keys, unseeded FNV (N=1000): 1 tries, 1000 keys, 272 nodes, 24.7 node B/key, 4.67 children/node
   sparse (1-2 children) 65.4%   dense (missing <= 2) 0.4%   leaf nodes 0.0%
   children  1:0.0% 2:65.4% 3-4:27.6% 5-8:0.7% 9-16:0.4% 17-32:0.0% 33-64:5.9%
   prefix len 0:99.3% 1:0.7%
   no prefix 99.3%, all-zero prefix 0.0% of nodes
   full 1, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 1 dense + 178 list nodes, saves 5.8%
   (a) L1 expanded child: 23 parents fold 244 children, saves 23.0% (largest parent 1432 B)
   (a) L2 inline pair: 23 parents fold 172 children, saves 21.5% (largest parent 1016 B)
   inline: 1000 keys (100.0%) in 271 nodes
   node bytes: headers 17.6% (4.35 B/key), datamap 8.8% (2.17), inline entries 64.8% (16.00), child pointers 8.8% (2.17),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 26.98 B/key (+9.3%: a header-free region saves 8.5% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 23.66 B/key (-4.2% vs node B/key); with a 12-byte header too 23.55 B/key (-4.6% vs node B/key, 0 of 272 nodes wide)
   (d) 4-byte child words: 271 words, saves 4.4%
   (e) variable-width child offsets: 24 nodes, saves 4.8% (no width tag counted)
      width 3B:50.0% 4B:50.0%
   (f) inline key suffix: 1000 entries in 271 nodes, saves 6.5% (no width tag counted)
      key bytes 6B:94.1% 7B:5.9%
   (f) padded: suffixes padded to a word: saves 1.9%
   (f) dynamic: per-node suffix width, padded: saves 1.9%
      width 5B:1.1% 6B:93.0% 7B:5.9%
   (kb) buckets of 2..2 keys: 172 buckets hold 344 keys (34.4%), net saves 11.1% of node + bucket bytes (2.75 B/key; lost 0.0%)
      tag bytes 6B:4.1% 7B:95.9%
   (kb) buckets of 2..4 keys: 246 buckets hold 587 keys (58.7%), net saves 16.7% of node + bucket bytes (4.13 B/key; lost 0.0%)
      tag bytes 6B:0.4% 7B:99.6%
   (kb) buckets of 2..8 keys: 248 buckets hold 600 keys (60.0%), net saves 17.0% of node + bucket bytes (4.19 B/key; lost 0.0%)
      tag bytes 7B:100.0%
   (kb) buckets of 2..16 keys: 248 buckets hold 600 keys (60.0%), net saves 17.0% of node + bucket bytes (4.19 B/key; lost 0.0%)
      tag bytes 7B:100.0%

== str keys, unseeded FNV (N=1000000): 1 tries, 1000000 keys, 168542 nodes, 21.4 node B/key, 6.93 children/node
   sparse (1-2 children) 56.0%   dense (missing <= 2) 0.6%   leaf nodes 0.0%
   children  1:0.0% 2:56.0% 3-4:4.5% 5-8:2.1% 9-16:29.6% 17-32:7.2% 33-64:0.6%
   prefix len 0:99.1% 1:0.8% 2:0.0% 3:0.0%
   no prefix 99.1%, all-zero prefix 0.0% of nodes
   full 1041, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 1041 dense + 94339 list nodes, saves 3.6%
   (a) L1 expanded child: 51936 parents fold 100135 children, saves 9.3% (largest parent 664 B)
   (a) L2 inline pair: 50516 parents fold 93983 children, saves 12.2% (largest parent 608 B)
   inline: 1000000 keys (100.0%) in 167501 nodes
   node bytes: headers 12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 23.00 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.84 B/key (-2.6% vs node B/key); with a 12-byte header too 20.58 B/key (-3.7% vs node B/key, 0 of 168542 nodes wide)
   (d) 4-byte child words: 168541 words, saves 3.2%
   (e) variable-width child offsets: 53355 nodes, saves 3.3% (no width tag counted)
      width 1B:0.0% 2B:0.1% 3B:31.8% 4B:68.1%
   (f) inline key suffix: 1000000 entries in 167501 nodes, saves 10.4% (no width tag counted)
      key bytes 3B:0.0% 4B:1.1% 5B:59.8% 6B:39.1%
   (f) padded: suffixes padded to a word: saves 6.8%
   (f) dynamic: per-node suffix width, padded: saves 6.8%
      width 3B:0.0% 4B:1.3% 5B:59.5% 6B:39.1%
   (kb) buckets of 2..2 keys: 93983 buckets hold 187966 keys (18.8%), net saves 7.0% of node + bucket bytes (1.50 B/key; lost 0.0%)
      tag bytes 5B:6.7% 6B:93.3%
   (kb) buckets of 2..4 keys: 101582 buckets hold 211607 keys (21.2%), net saves 7.7% of node + bucket bytes (1.64 B/key; lost 0.0%)
      tag bytes 5B:5.9% 6B:94.1%
   (kb) buckets of 2..8 keys: 102989 buckets hold 225567 keys (22.6%), net saves 8.0% of node + bucket bytes (1.71 B/key; lost 0.0%)
      tag bytes 5B:5.8% 6B:94.2%
   (kb) buckets of 2..16 keys: 97137 buckets hold 658441 keys (65.8%), net saves 18.8% of node + bucket bytes (4.01 B/key; lost 0.0%)
      tag bytes 5B:3.3% 6B:96.7%

== str keys, shared Dict path (N=1000000): 1 tries, 1000000 keys, 168576 nodes, 21.4 node B/key, 6.93 children/node
   sparse (1-2 children) 56.0%   dense (missing <= 2) 0.6%   leaf nodes 0.0%
   children  1:0.0% 2:56.0% 3-4:4.5% 5-8:2.1% 9-16:29.6% 17-32:7.2% 33-64:0.6%
   prefix len 0:99.1% 1:0.9% 2:0.0%
   no prefix 99.1%, all-zero prefix 0.0% of nodes
   full 1041, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 1041 dense + 94455 list nodes, saves 3.6%
   (a) L1 expanded child: 51884 parents fold 100163 children, saves 9.3% (largest parent 600 B)
   (a) L2 inline pair: 50397 parents fold 94130 children, saves 12.2% (largest parent 544 B)
   inline: 1000000 keys (100.0%) in 167536 nodes
   node bytes: headers 12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 23.00 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.84 B/key (-2.6% vs node B/key); with a 12-byte header too 20.58 B/key (-3.7% vs node B/key, 0 of 168576 nodes wide)
   (d) 4-byte child words: 168575 words, saves 3.2%
   (e) variable-width child offsets: 53302 nodes, saves 3.3% (no width tag counted)
      width 1B:0.0% 2B:0.1% 3B:32.8% 4B:67.1%
   (f) inline key suffix: 1000000 entries in 167536 nodes, saves 10.4% (no width tag counted)
      key bytes 3B:0.0% 4B:1.1% 5B:59.8% 6B:39.1%
   (f) padded: suffixes padded to a word: saves 6.8%
   (f) dynamic: per-node suffix width, padded: saves 6.8%
      width 3B:0.0% 4B:1.3% 5B:59.6% 6B:39.1%
   (kb) buckets of 2..2 keys: 94130 buckets hold 188260 keys (18.8%), net saves 7.0% of node + bucket bytes (1.51 B/key; lost 0.0%)
      tag bytes 4B:0.0% 5B:6.7% 6B:93.3%
   (kb) buckets of 2..4 keys: 101658 buckets hold 211672 keys (21.2%), net saves 7.7% of node + bucket bytes (1.64 B/key; lost 0.0%)
      tag bytes 5B:6.0% 6B:94.0%
   (kb) buckets of 2..8 keys: 103043 buckets hold 225489 keys (22.5%), net saves 8.0% of node + bucket bytes (1.71 B/key; lost 0.0%)
      tag bytes 5B:5.8% 6B:94.2%
   (kb) buckets of 2..16 keys: 97259 buckets hold 657963 keys (65.8%), net saves 18.8% of node + bucket bytes (4.01 B/key; lost 0.0%)
      tag bytes 5B:3.3% 6B:96.7%

== json dom (N=1000000): 250001 tries, 1094128 keys, 313494 nodes, 20.8 node B/key, 3.69 children/node
   sparse (1-2 children) 46.4%   dense (missing <= 2) 0.3%   leaf nodes 20.2%
   children  1:3.3% 2:43.2% 3-4:26.6% 5-8:26.6% 9-16:0.0% 17-32:0.0% 33-64:0.3%
   prefix len 0:80.1% 8:0.0% 10:19.9%
   no prefix 80.1%, all-zero prefix 0.0% of nodes
   full 991, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 991 dense + 125000 list nodes, saves 4.4%
   (a) L1 expanded child: 62500 parents fold 62500 children, saves 4.4% (largest parent 152 B)
   (a) L2 inline pair: 62500 parents fold 62500 children, saves 6.6% (largest parent 144 B)
   inline: 812500 keys (74.3%) in 250000 nodes
   node bytes: headers 22.0% (4.58 B/key), datamap 8.8% (1.83), inline entries 57.1% (11.88), child pointers 2.2% (0.46),
      deepest entries 9.9% (2.06), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 23.80 B/key (+14.3%: a header-free region saves 12.5% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.81 B/key (-0.0% vs node B/key); with a 12-byte header too 20.81 B/key (-0.0% vs node B/key, 62501 of 313494 nodes wide)
   (d) 4-byte child words: 63493 words, saves 1.1%
   (e) variable-width child offsets: 62517 nodes, saves 1.3% (no width tag counted)
      width 1B:0.0% 2B:0.2% 3B:58.3% 4B:41.5%
   (f) inline key suffix: 812500 entries in 250000 nodes, saves 0.5% (no width tag counted)
      key bytes 7B:25.0% 8B:75.0%
   (f) padded: suffixes padded to a word: saves 0.0%
   (f) dynamic: per-node suffix width, padded: saves 0.0%
      width 7B:25.0% 8B:75.0%
   (kb) buckets of 2..2 keys: 135287 buckets hold 270574 keys (24.7%), net saves 8.4% of node + bucket bytes (1.75 B/key; lost 0.4%)
      tag bytes 8B:100.0%
   (kb) buckets of 2..4 keys: 218833 buckets hold 594230 keys (54.3%), net saves 11.0% of node + bucket bytes (2.28 B/key; lost 2.2%)
      tag bytes 8B:100.0%
   (kb) buckets of 2..8 keys: 239673 buckets hold 1021301 keys (93.3%), net saves 16.5% of node + bucket bytes (3.42 B/key; lost 5.5%)
      tag bytes 8B:100.0%
   (kb) buckets of 2..16 keys: 239673 buckets hold 1021301 keys (93.3%), net saves 16.5% of node + bucket bytes (3.42 B/key; lost 5.5%)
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
      width 3B:3.4% 4B:96.6%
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
   (e) variable-width child offsets: 46082 nodes, saves 4.5% (no width tag counted)
      width 1B:0.0% 2B:0.0% 3B:26.8% 4B:73.2%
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
      width 1B:0.1% 2B:0.4% 3B:5.6% 4B:94.0%
   (f) inline key suffix: n/a for 593744 keyed nodes (the stored word is the key; its path, the hash, is not stored)
   (kb) buckets of 2..2 keys: 500000 buckets hold 1000000 keys (100.0%), net saves 26.0% of node + bucket bytes (12.01 B/key; lost 0.0%)
      tag bytes 3B:0.0% 4B:0.2% 5B:11.0% 6B:88.8%
   (kb) buckets of 2..4 keys: 472713 buckets hold 1000000 keys (100.0%), net saves 28.8% of node + bucket bytes (13.31 B/key; lost 0.0%)
      tag bytes 5B:0.7% 6B:99.3%
   (kb) buckets of 2..8 keys: 452932 buckets hold 1000000 keys (100.0%), net saves 30.1% of node + bucket bytes (13.91 B/key; lost 0.0%)
      tag bytes 5B:0.0% 6B:100.0%
   (kb) buckets of 2..16 keys: 271245 buckets hold 1000000 keys (100.0%), net saves 39.8% of node + bucket bytes (18.40 B/key; lost 0.0%)
      tag bytes 6B:100.0%

== keyed str, shared Dict (N=1000): 1 tries, 1000 keys, 281 nodes, 25.0 node B/key, 4.56 children/node
   sparse (1-2 children) 65.1%   dense (missing <= 2) 0.4%   leaf nodes 0.0%
   children  1:0.0% 2:65.1% 3-4:28.1% 5-8:0.7% 9-16:0.4% 17-32:0.0% 33-64:5.7%
   prefix len 0:100.0%
   no prefix 100.0%, all-zero prefix 0.0% of nodes
   full 1, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 1 dense + 183 list nodes, saves 5.9%
   (a) L1 expanded child: 19 parents fold 259 children, saves 24.3% (largest parent 1392 B)
   (a) L2 inline pair: 19 parents fold 180 children, saves 22.5% (largest parent 936 B)
   inline: 1000 keys (100.0%) in 280 nodes
   node bytes: headers 18.0% (4.50 B/key), datamap 9.0% (2.24), inline entries 64.1% (16.00), child pointers 9.0% (2.24),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 27.31 B/key (+9.4%: a header-free region saves 8.6% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 23.90 B/key (-4.3% vs node B/key); with a 12-byte header too 23.82 B/key (-4.6% vs node B/key, 0 of 281 nodes wide)
   (d) 4-byte child words: 280 words, saves 4.5%
   (e) variable-width child offsets: 20 nodes, saves 4.5% (no width tag counted)
      width 3B:10.0% 4B:90.0%
   (f) inline key suffix: n/a for 281 keyed nodes (the stored word is the key; its path, the hash, is not stored)
   (kb) buckets of 2..2 keys: 180 buckets hold 360 keys (36.0%), net saves 5.8% of node + bucket bytes (1.44 B/key; lost 0.0%)
      tag bytes 1B:100.0%
   (kb) buckets of 2..4 keys: 259 buckets hold 615 keys (61.5%), net saves 8.7% of node + bucket bytes (2.17 B/key; lost 0.0%)
      tag bytes 1B:100.0%
   (kb) buckets of 2..8 keys: 261 buckets hold 625 keys (62.5%), net saves 8.7% of node + bucket bytes (2.18 B/key; lost 0.0%)
      tag bytes 1B:100.0%
   (kb) buckets of 2..16 keys: 261 buckets hold 625 keys (62.5%), net saves 8.7% of node + bucket bytes (2.18 B/key; lost 0.0%)
      tag bytes 1B:100.0%

== keyed str, shared Dict (N=1000000): 1 tries, 1000000 keys, 168576 nodes, 21.4 node B/key, 6.93 children/node
   sparse (1-2 children) 56.0%   dense (missing <= 2) 0.6%   leaf nodes 0.0%
   children  1:0.0% 2:56.0% 3-4:4.5% 5-8:2.1% 9-16:29.6% 17-32:7.2% 33-64:0.6%
   prefix len 0:99.1% 1:0.9% 2:0.0%
   no prefix 99.1%, all-zero prefix 0.0% of nodes
   full 1041, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 1041 dense + 94455 list nodes, saves 3.6%
   (a) L1 expanded child: 51884 parents fold 100163 children, saves 9.3% (largest parent 600 B)
   (a) L2 inline pair: 50397 parents fold 94130 children, saves 12.2% (largest parent 544 B)
   inline: 1000000 keys (100.0%) in 167536 nodes
   node bytes: headers 12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 23.00 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.84 B/key (-2.6% vs node B/key); with a 12-byte header too 20.58 B/key (-3.7% vs node B/key, 0 of 168576 nodes wide)
   (d) 4-byte child words: 168575 words, saves 3.2%
   (e) variable-width child offsets: 53302 nodes, saves 3.2% (no width tag counted)
      width 1B:0.0% 2B:0.1% 3B:25.1% 4B:74.8%
   (f) inline key suffix: n/a for 168576 keyed nodes (the stored word is the key; its path, the hash, is not stored)
   (kb) buckets of 2..2 keys: 94130 buckets hold 188260 keys (18.8%), net saves 3.5% of node + bucket bytes (0.75 B/key; lost 0.0%)
      tag bytes 1B:99.6% 2B:0.4% 3B:0.0%
   (kb) buckets of 2..4 keys: 101658 buckets hold 211672 keys (21.2%), net saves 3.9% of node + bucket bytes (0.82 B/key; lost 0.0%)
      tag bytes 1B:99.6% 2B:0.4% 3B:0.0%
   (kb) buckets of 2..8 keys: 103043 buckets hold 225489 keys (22.5%), net saves 4.0% of node + bucket bytes (0.86 B/key; lost 0.0%)
      tag bytes 1B:99.4% 2B:0.6% 3B:0.0%
   (kb) buckets of 2..16 keys: 97259 buckets hold 657963 keys (65.8%), net saves 8.4% of node + bucket bytes (1.80 B/key; lost 0.0%)
      tag bytes 1B:88.2% 2B:11.7% 3B:0.1%

== keyed points, shared Dict (N=1000000): 1 tries, 1000000 keys, 168792 nodes, 21.4 node B/key, 6.92 children/node
   sparse (1-2 children) 56.1%   dense (missing <= 2) 0.6%   leaf nodes 0.0%
   children  1:0.0% 2:56.1% 3-4:4.5% 5-8:2.1% 9-16:29.6% 17-32:7.1% 33-64:0.6%
   prefix len 0:99.1% 1:0.9% 2:0.0%
   no prefix 99.1%, all-zero prefix 0.0% of nodes
   full 1041, missing-1 0, missing-2 0
   (b) n/a at WIDTH=6: the bitmap alone is 64 bits
   (c) bitmap-free one-word header: 1041 dense + 94614 list nodes, saves 3.6%
   (a) L1 expanded child: 51911 parents fold 100411 children, saves 9.3% (largest parent 680 B)
   (a) L2 inline pair: 50499 parents fold 94287 children, saves 12.2% (largest parent 560 B)
   inline: 1000000 keys (100.0%) in 167752 nodes
   node bytes: headers 12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),
      deepest entries 0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B
   (o) node bytes as malloc chunks 23.00 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.84 B/key (-2.6% vs node B/key); with a 12-byte header too 20.59 B/key (-3.7% vs node B/key, 0 of 168792 nodes wide)
   (d) 4-byte child words: 168791 words, saves 3.2%
   (e) variable-width child offsets: 53296 nodes, saves 3.3% (no width tag counted)
      width 1B:0.0% 2B:0.1% 3B:26.4% 4B:73.5%
   (f) inline key suffix: n/a for 168792 keyed nodes (the stored word is the key; its path, the hash, is not stored)
   (kb) buckets of 2..2 keys: 94287 buckets hold 188574 keys (18.9%), net saves 3.5% of node + bucket bytes (0.75 B/key; lost 0.0%)
      tag bytes 1B:99.6% 2B:0.4% 3B:0.0%
   (kb) buckets of 2..4 keys: 101870 buckets hold 212168 keys (21.2%), net saves 3.9% of node + bucket bytes (0.83 B/key; lost 0.0%)
      tag bytes 1B:99.6% 2B:0.4% 3B:0.0%
   (kb) buckets of 2..8 keys: 103214 buckets hold 226028 keys (22.6%), net saves 4.0% of node + bucket bytes (0.86 B/key; lost 0.0%)
      tag bytes 1B:99.4% 2B:0.6% 3B:0.0%
   (kb) buckets of 2..16 keys: 97701 buckets hold 658507 keys (65.9%), net saves 8.4% of node + bucket bytes (1.79 B/key; lost 0.0%)
      tag bytes 1B:88.4% 2B:11.6% 3B:0.1%
```

## bench_ptrie_shapes

```
bench_ptrie_shapes (ptrie WIDTH=6)  seed 5220  queries 1000  min clock 50 ms  query budget 300 ms
bytes: the structure's own requested bytes per key, key text excluded (B+text adds the str a key word points at); hash+sort's includes its sorted index (4 B/key)

== words  n=1000  avg len 9.7  max len 22  avg shared prefix with the previous key 2.7  (keys built in 1 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed      89.6     89.0     43.1     32.7     27.9     3.50      4.1    11.21     24.7     35.3     64.4
radix             32.1     30.4     45.5     34.9      5.5     0.05      4.1     0.94     49.3     49.3        -
sorted-array      69.7      4.9     57.2     49.8      0.8     0.07      4.1     0.26     16.4     27.1     24.5
btree             34.7     26.1     63.2     55.2      0.8     0.07      4.1     0.29     25.0     35.7        -
hash+sort         11.3     11.3     30.6     28.2      0.8     0.08      4.1     0.29     53.2     63.9     26.6

== urls  n=1000  avg len 53.2  max len 103  avg shared prefix with the previous key 28.0  (keys built in 2 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed      94.4     94.3     54.9     40.2     52.1    12.55    134.4    22.83     25.6     79.8     71.9
radix             51.5     46.5     60.1     52.4      6.3     0.88    134.4     1.04     67.1     67.1        -
sorted-array     118.9      7.4    106.9    104.1      0.8     0.71    134.4     0.62     16.4     70.7     51.6
btree             86.4     68.9    115.2    111.4      0.8     0.75    134.4     0.67     26.1     80.4        -
hash+sort         15.8     15.9     38.4     31.9      0.8     0.78    134.4     0.68     53.2    107.4     58.8

== symbols  n=1000  avg len 41.6  max len 78  avg shared prefix with the previous key 21.4  (keys built in 2 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed      91.1     91.9     52.3     35.5     41.0     8.31    117.4    15.00     25.1     67.7     68.7
radix             42.1     36.2     50.3     44.2      6.0     0.74    117.4     0.94     61.4     61.4        -
sorted-array      97.0      7.2     89.8     85.5      0.8     0.48    117.4     0.43     16.4     59.1     37.7
btree             64.9     49.1     95.3     89.9      0.8     0.52    117.4     0.46     26.7     69.3        -
hash+sort         14.6     14.7     36.7     30.6      0.8     0.48    117.4     0.46     53.2     95.8     37.7

== ipv4  n=1000  avg len 12.8  max len 14  avg shared prefix with the previous key 9.0  (keys built in 1 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed      92.7     92.1     44.5     32.8     38.8     3.97      1.8    15.12     25.0     38.8     67.4
radix             38.0     29.9     47.1     38.9      4.4     0.04      1.8     0.70     47.0     47.0        -
sorted-array      91.8      6.2     82.2     76.1      0.8     0.11      1.8     0.40     16.4     30.3     35.7
btree             59.1     46.2     85.6     79.9      0.8     0.12      1.8     0.45     26.7     40.5        -
hash+sort         12.0     11.9     30.4     26.3      0.8     0.12      1.8     0.43     53.2     67.0     35.1

== u64  n=1000  avg len 8.0  max len 8  avg shared prefix with the previous key 0.0  (keys built in 0 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-plain       68.7     64.0     11.4     11.9      2.3        -        -     1.12     25.3     25.3     24.7
radix             19.5     19.3      8.1      5.9      4.7        -        -     0.61     42.1     42.1        -
sorted-array      51.4      3.3      7.0      6.6      0.8        -        -     0.20     16.4     16.4     13.4
btree             16.3     11.5     18.6     19.3      0.8        -        -     0.21     26.1     26.1        -
hash+sort          5.3      5.2      6.6     11.7      0.8        -        -     0.21     53.2     53.2     15.3

== words  n=100000  avg len 10.8  max len 26  avg shared prefix with the previous key 4.7  (keys built in 48 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     174.7    174.9     61.4     42.0    132.2   856.40    358.1  1260.63     26.1     37.9    119.3
radix            101.2     75.7     88.5     74.8     16.5     4.92    345.7     2.11     47.2     47.2        -
sorted-array         -      9.8    184.2    179.8      0.8     1.07    345.7     0.56     21.0     32.8    126.1
btree            174.4     94.7    186.5    176.9      0.8     1.35    345.7     0.65     25.5     37.3        -
hash+sort         41.9     41.3     39.2     31.5      0.8     1.58    345.7     0.82     66.9     78.7    158.1

== urls  n=100000  avg len 54.8  max len 123  avg shared prefix with the previous key 30.0  (keys built in 89 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     187.7    189.4     82.0     60.2    212.9  1855.47   1647.2  2014.40     26.0     81.8    133.8
radix            146.6     99.2    120.3    116.7     21.4    14.17   1226.7     2.76     67.5     67.5        -
sorted-array         -     11.9    289.6    288.7      0.8     7.35   1226.7     1.27     21.0     76.8    208.8
btree            275.1    190.9    296.6    298.3      0.8     8.04   1226.7     1.40     25.6     81.4        -
hash+sort         50.3     50.7     55.7     49.2      0.8    10.43   1226.7     1.88     66.9    122.7    251.3

== symbols  n=100000  avg len 41.9  max len 105  avg shared prefix with the previous key 22.3  (keys built in 76 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     183.1    186.3     80.0     50.2    166.8   982.91   1118.4  1220.96     26.1     69.0    128.3
radix            127.8     92.2    107.7     96.7     20.9     8.59    860.7     2.65     61.2     61.2        -
sorted-array         -     12.1    243.2    238.6      0.8     4.51    860.7     0.88     21.0     63.9    160.9
btree            227.1    132.9    249.3    244.4      0.8     4.86    860.7     0.99     25.6     68.6        -
hash+sort         47.2     47.6     52.1     41.3      0.8     6.28    860.7     1.26     66.9    109.9    201.1

== ipv4  n=100000  avg len 13.3  max len 15  avg shared prefix with the previous key 10.6  (keys built in 44 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     174.7    173.5     65.5     40.9    160.0  1221.57      4.6  1482.40     26.1     40.4    115.8
radix            115.2     71.9     87.8     81.0     10.1     0.12      4.8     1.52     48.5     48.5        -
sorted-array         -     10.1    211.2    210.7      0.8     0.26      4.8     0.88     21.0     35.2    154.4
btree            204.1    123.5    218.3    217.4      0.8     0.27      4.8     0.96     25.5     39.8        -
hash+sort         38.5     38.2     38.8     28.2      0.8     0.36      4.8     1.28     66.9     81.2    194.9

== u64  n=100000  avg len 8.0  max len 8  avg shared prefix with the previous key 0.0  (keys built in 11 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-plain      139.9    123.2     17.0     17.3      4.7        -        -   173.87     26.1     26.1     65.3
radix             33.2     22.2     16.3     15.0      8.1        -        -     1.03     43.7     43.7        -
sorted-array         -      3.2     24.8     23.9      0.8        -        -     0.23     21.0     21.0     48.9
btree             59.3     21.7     39.0     39.5      0.8        -        -     0.25     25.4     25.4        -
hash+sort         20.4     19.9      6.4     10.4      0.8        -        -     0.31     66.9     66.9     69.2

== words  n=1000000  avg len 11.1  max len 27  avg shared prefix with the previous key 6.0  (keys built in 620 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     261.5    259.2    149.8     88.3    193.9 16120.20   3131.4 20939.12     21.4     33.5    167.0
radix            230.3    131.0    277.0    218.3     36.4   101.18   3202.6     4.60     47.7     47.7        -
sorted-array         -     22.5    552.6    562.8      0.8    21.88   3202.6     1.67     16.8     28.9    184.3
btree            406.9    154.1    540.4    546.8      1.2    30.85   3202.6     1.95     25.5     37.6        -
hash+sort         81.5     81.8    127.9     99.8      1.9    48.96   3202.6     3.89     54.3     66.5    263.1

== urls  n=1000000  avg len 53.9  max len 125  avg shared prefix with the previous key 29.2  (keys built in 1066 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     300.1    299.5    181.4    149.1    315.9 31896.16    325.5 40762.17     21.4     76.3    217.4
radix            292.4    188.0    318.0    262.3     44.6    63.15   2622.7     5.12     67.3     67.3        -
sorted-array         -     32.6    806.9    856.8      0.8    29.21   2622.7     3.33     16.8     71.7    308.7
btree            643.3    292.1    808.2    861.2      1.1    31.44   2622.7     3.75     25.5     80.4        -
hash+sort        115.6    115.6    158.3    147.2      1.8    55.66   2622.7     7.23     54.3    109.3    424.6

== symbols  n=1000000  avg len 41.6  max len 108  avg shared prefix with the previous key 22.0  (keys built in 896 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     295.1    293.1    185.4    143.0    238.1 16961.28    640.4 22319.02     21.4     64.0    195.7
radix            261.9    173.6    335.5    232.2     41.1    42.52   1841.5     4.96     61.0     61.0        -
sorted-array         -     31.9    719.5    751.6      0.8    15.58   1841.5     2.62     16.8     59.3    237.3
btree            576.3    218.9    719.7    773.0      1.1    18.40   1841.5     3.09     25.4     68.0        -
hash+sort        101.5    100.7    157.4    125.5      1.8    29.61   1841.5     5.45     54.3     96.9    313.3

== ipv4  n=1000000  avg len 13.2  max len 15  avg shared prefix with the previous key 10.6  (keys built in 585 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-hashed     268.2    265.6    153.8     87.9    223.4 20212.04      4.2 23750.34     21.4     35.6    166.5
radix            236.7    122.1    238.3    199.7     27.5     0.37      5.4     3.28     48.0     48.0        -
sorted-array         -     25.3    594.5    617.4      0.8     0.75      5.4     2.20     16.8     31.0    216.2
btree            455.1    188.1    581.5    626.1      1.2     1.07      5.4     2.72     25.5     39.7        -
hash+sort         79.2     79.9    130.2    101.6      1.9     1.86      5.4     4.62     54.3     68.5    301.4

== u64  n=1000000  avg len 8.0  max len 8  avg shared prefix with the previous key 0.0  (keys built in 146 ms)
shape          ins-rnd ins-sort      hit     miss     iter   prefix pfx-keys    range    B/key   B+text     bulk
                ns/key   ns/key    ns/op    ns/op   ns/key     us/q   keys/q     us/q                     ns/key
ptrie-plain      161.7    141.0     26.0     18.4      3.6        -        -  1453.27     21.4     21.4     72.9
radix             44.4     19.3     52.7     20.3     14.5        -        -     1.79     39.0     39.0        -
sorted-array         -      3.2     38.9     32.0      0.8        -        -     0.28     16.8     16.8     59.2
btree             82.2     29.4     66.1     64.5      1.0        -        -     0.34     25.4     25.4        -
hash+sort         24.4     24.5     15.6     29.1      1.8        -        -     1.06     54.3     54.3     92.7

all answers match the oracle
```

## bench_ptrie_writers

```
writers S=4 N=20000 M=20000 own build     13.367 Mops/s      6.0 ms
writers S=4 N=20000 M=20000 own replace   14.237 Mops/s      5.6 ms
writers S=4 N=20000 M=20000 own destroy 1052.630 Mops/s      0.1 ms
writers peak RSS 24051712 KB, after 0 KB
```

## bench_regex

```
bench_regex: 1000000-byte subjects, best of 5
row                                       ns/byte    matched
literal-run, group 0 only                   10.26    1000000
alternation*, group 0 only                  12.08    1000000
class+digits, group 0 only                   9.57     999999
non-quantified groups                       22.17    1000000
quantified group (ab)+                      10.55    1000000
quantified group (\d+)(,\d+)*               14.92    1000000
nested quantified ((a|b)c)*                 16.58    1000000
scanner (3 rules)                           14.68    1000000
```

## bench_served_dict

```
tasks per client scheduler: 1
inbox: lanes
qos: USER_INTERACTIVE on every engine thread (no pinning)
served_dict round1 shared S=1 read=95% uniform ops/s 23281321 p50 40 p99 120 p99.9 160 ns scheduler ops/s min 23281321 max 23281321
served_dict round2 shared S=1 read=95% uniform ops/s 23291839 p50 40 p99 120 p99.9 160 ns scheduler ops/s min 23291839 max 23291839
served_dict round3 shared S=1 read=95% uniform ops/s 23273611 p50 40 p99 120 p99.9 160 ns scheduler ops/s min 23273611 max 23273611
served_dict summary shared S=1 read=95% uniform ops/s median 23281321 min 23273611 max 23291839 p99.9 median 160 ns rounds 3
served_dict round1 served S=1 read=95% uniform ops/s 2688746 p50 320 p99 448 p99.9 576 ns scheduler ops/s min 2688746 max 2688746
served_dict round2 served S=1 read=95% uniform ops/s 2708765 p50 320 p99 448 p99.9 576 ns scheduler ops/s min 2708765 max 2708765
served_dict round3 served S=1 read=95% uniform ops/s 2851894 p50 320 p99 448 p99.9 576 ns scheduler ops/s min 2851894 max 2851894
served_dict summary served S=1 read=95% uniform ops/s median 2708765 min 2688746 max 2851894 p99.9 median 576 ns rounds 3
served_dict round1 shared S=1 read=5% uniform ops/s 6468897 p50 120 p99 160 p99.9 3072 ns scheduler ops/s min 6468897 max 6468897
served_dict round2 shared S=1 read=5% uniform ops/s 6465614 p50 120 p99 160 p99.9 3072 ns scheduler ops/s min 6465614 max 6465614
served_dict round3 shared S=1 read=5% uniform ops/s 6453693 p50 120 p99 160 p99.9 3072 ns scheduler ops/s min 6453693 max 6453693
served_dict summary shared S=1 read=5% uniform ops/s median 6465614 min 6453693 max 6468897 p99.9 median 3072 ns rounds 3
served_dict round1 served S=1 read=5% uniform ops/s 2827867 p50 320 p99 416 p99.9 576 ns scheduler ops/s min 2827867 max 2827867
served_dict round2 served S=1 read=5% uniform ops/s 2836329 p50 320 p99 416 p99.9 576 ns scheduler ops/s min 2836329 max 2836329
served_dict round3 served S=1 read=5% uniform ops/s 2840871 p50 320 p99 416 p99.9 576 ns scheduler ops/s min 2840871 max 2840871
served_dict summary served S=1 read=5% uniform ops/s median 2836329 min 2827867 max 2840871 p99.9 median 576 ns rounds 3
served_dict round1 shared S=2 read=95% uniform ops/s 35090492 p50 40 p99 240 p99.9 320 ns scheduler ops/s min 17498143 max 17592348
served_dict round2 shared S=2 read=95% uniform ops/s 35134270 p50 40 p99 240 p99.9 320 ns scheduler ops/s min 17494459 max 17639811
served_dict round3 shared S=2 read=95% uniform ops/s 35130310 p50 40 p99 240 p99.9 320 ns scheduler ops/s min 17486548 max 17643762
served_dict summary shared S=2 read=95% uniform ops/s median 35130310 min 35090492 max 35134270 p99.9 median 320 ns rounds 3
served_dict round1 served S=2 read=95% uniform ops/s 3496824 p50 512 p99 768 p99.9 1152 ns scheduler ops/s min 1742245 max 1754579
served_dict round2 served S=2 read=95% uniform ops/s 3486784 p50 512 p99 768 p99.9 1152 ns scheduler ops/s min 1734424 max 1752359
served_dict round3 served S=2 read=95% uniform ops/s 3482640 p50 512 p99 768 p99.9 1152 ns scheduler ops/s min 1713078 max 1769562
served_dict summary served S=2 read=95% uniform ops/s median 3486784 min 3482640 max 3496824 p99.9 median 1152 ns rounds 3
served_dict round1 shared S=2 read=5% uniform ops/s 6628290 p50 240 p99 448 p99.9 20480 ns scheduler ops/s min 3313251 max 3315039
served_dict round2 shared S=2 read=5% uniform ops/s 6659876 p50 240 p99 448 p99.9 20480 ns scheduler ops/s min 3329298 max 3330578
served_dict round3 shared S=2 read=5% uniform ops/s 6635219 p50 240 p99 448 p99.9 20480 ns scheduler ops/s min 3310449 max 3324770
served_dict summary shared S=2 read=5% uniform ops/s median 6635219 min 6628290 max 6659876 p99.9 median 20480 ns rounds 3
served_dict round1 served S=2 read=5% uniform ops/s 3487872 p50 512 p99 768 p99.9 1152 ns scheduler ops/s min 1725734 max 1762138
served_dict round2 served S=2 read=5% uniform ops/s 3483398 p50 512 p99 768 p99.9 1152 ns scheduler ops/s min 1723911 max 1759486
served_dict round3 served S=2 read=5% uniform ops/s 3485561 p50 512 p99 768 p99.9 1152 ns scheduler ops/s min 1692649 max 1792912
served_dict summary served S=2 read=5% uniform ops/s median 3485561 min 3483398 max 3487872 p99.9 median 1152 ns rounds 3
served_dict round1 shared S=4 read=95% uniform ops/s 57494124 p50 40 p99 288 p99.9 448 ns scheduler ops/s min 14306777 max 14424172
served_dict round2 shared S=4 read=95% uniform ops/s 57064791 p50 40 p99 320 p99.9 480 ns scheduler ops/s min 14135029 max 14421773
served_dict round3 shared S=4 read=95% uniform ops/s 57080547 p50 40 p99 320 p99.9 480 ns scheduler ops/s min 14056868 max 14511757
served_dict summary shared S=4 read=95% uniform ops/s median 57080547 min 57064791 max 57494124 p99.9 median 480 ns rounds 3
served_dict round1 served S=4 read=95% uniform ops/s 5691078 p50 576 p99 1024 p99.9 1536 ns scheduler ops/s min 1379981 max 1463584
served_dict round2 served S=4 read=95% uniform ops/s 5704966 p50 576 p99 1024 p99.9 1408 ns scheduler ops/s min 1385880 max 1470601
served_dict round3 served S=4 read=95% uniform ops/s 5683581 p50 576 p99 1152 p99.9 1536 ns scheduler ops/s min 1385629 max 1469946
served_dict summary served S=4 read=95% uniform ops/s median 5691078 min 5683581 max 5704966 p99.9 median 1536 ns rounds 3
served_dict round1 shared S=4 read=5% uniform ops/s 7615836 p50 416 p99 1024 p99.9 26624 ns scheduler ops/s min 1666492 max 2131196
served_dict round2 shared S=4 read=5% uniform ops/s 7310135 p50 416 p99 1664 p99.9 24576 ns scheduler ops/s min 1548254 max 2060245
served_dict round3 shared S=4 read=5% uniform ops/s 7310925 p50 416 p99 1664 p99.9 24576 ns scheduler ops/s min 1548554 max 2073011
served_dict summary shared S=4 read=5% uniform ops/s median 7310925 min 7310135 max 7615836 p99.9 median 24576 ns rounds 3
served_dict round1 served S=4 read=5% uniform ops/s 5688246 p50 576 p99 1024 p99.9 1536 ns scheduler ops/s min 1384941 max 1458114
served_dict round2 served S=4 read=5% uniform ops/s 5699040 p50 576 p99 1024 p99.9 1408 ns scheduler ops/s min 1384080 max 1481345
served_dict round3 served S=4 read=5% uniform ops/s 5680983 p50 576 p99 1024 p99.9 1536 ns scheduler ops/s min 1387517 max 1463352
served_dict summary served S=4 read=5% uniform ops/s median 5688246 min 5680983 max 5699040 p99.9 median 1536 ns rounds 3
```

## bench_shared_coll

```
# Shared collections through the language (bench/shared_coll)

| Field | Value |
|---|---|
| Timestamp (UTC) | 2026-12-19T05:29:40Z |
| Timestamp (local) | 2026-12-19 07:29:40 +0200 |
| Velo version | 0.1.5 |
| CPU | Apple M6 (12 cores / 12 threads) |
| Cache | L1d 128 KiB / L2 20480 KiB / L3 n/a (sysctl reports no L3 cache) |
| Memory | 16.0 GB |
| OS | macOS 27.0 (26A425) (kernel 27.0.0) |
| Compiler | Apple clang version 21.0.0 (clang-2100.4.1.1) |
| libc | libSystem (macOS 27.0) (dynamic) |
| Git hash | 3f46a6901 (clean) |
| Git hash (full) | 3f46a69016dc954c1295575ecc1c41a53043b056 |
| Build type | Release |
| VELO_TENSOR_ACCEL | ON |
| VELO_HAVE_CBLAS | 1 |
| VELO_EXTERN (FFI) | ON |
| VELO_HAVE_SQLITE3 | 1 |
| CPU affinity | off |
| Load average (1/5/15m) | 9.61 5.73 3.39 |


Profile `report`, build `build-rel`. 1-minute load at run start: min 2.51, max 13.67; at the end 9.61. A row measured above load 1 is not an idle-box number.

## Speed (Mops/s, best of the trials ± spread)

W = S client tasks, one per scheduler. `served` is the served Dict (every op one message to its owner task, gitea #1189), `sv/sh` it over the shared Dict; `ratio` is the shared Dict over the best control (owner or batching owner) at the same S; `active` counts the schedulers whose slice time reached a tenth of the busiest one's in the shared Dict run (VELO_SCHEDSTATS). The floor rows are one task: a local `Dict` and a `shared Dict`.

### native, rand keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 48.46 | | | | | | |
| 99 | shared Dict floor | 51.33 | | | | | | |
| 99 | 1 | 51.96 | 7.87 | 0.15x | 6.54 | 44.17 | 1.2x | 1/1 |
| 99 | 8 | 180.61 | 3.63 | 0.02x | 0.89 | 32.19 | 5.6x | 8/8 |
| 99 | 32 | 195.93 | 3.37 | 0.02x | 0.27 | 9.15 | 21.4x | 32/32 |
| 90 | Dict floor | 54.75 | | | | | | |
| 90 | shared Dict floor | 35.48 | | | | | | |
| 90 | 1 | 35.45 | 7.84 | 0.22x | 6.41 | 39.91 | 0.9x | 1/1 |
| 90 | 8 | 49.86 | 3.59 | 0.07x | 0.99 | 16.86 | 3.0x | 8/8 |
| 90 | 32 | 39.92 | 2.95 | 0.07x | 0.23 | 8.35 | 4.8x | 32/32 |
| 50 | Dict floor | 41.16 | | | | | | |
| 50 | shared Dict floor | 14.97 | | | | | | |
| 50 | 1 | 14.74 | 7.62 | 0.52x | 6.00 | 31.07 | 0.5x | 1/1 |
| 50 | 8 | 10.44 | 3.59 | 0.34x | 0.95 | 6.11 | 1.7x | 8/8 |
| 50 | 32 | 6.25 | 3.38 | 0.54x | 0.20 | 3.16 | 2.0x | 32/32 |

### native, dense keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 135.23 | | | | | | |
| 99 | shared Dict floor | 88.21 | | | | | | |
| 99 | 1 | 88.45 | 7.79 | 0.09x | 6.54 | 53.88 | 1.6x | 1/1 |
| 99 | 8 | 265.29 | 3.63 | 0.01x | 0.98 | 35.09 | 7.6x | 8/8 |
| 99 | 32 | 274.31 | 3.30 | 0.01x | 0.40 | 9.49 | 28.9x | 32/32 |
| 90 | Dict floor | 104.87 | | | | | | |
| 90 | shared Dict floor | 54.56 | | | | | | |
| 90 | 1 | 54.46 | 7.77 | 0.14x | 6.39 | 50.61 | 1.1x | 1/1 |
| 90 | 8 | 52.14 | 3.59 | 0.07x | 0.96 | 18.53 | 2.8x | 8/8 |
| 90 | 32 | 23.97 | 3.41 | 0.14x | 0.23 | 8.42 | 2.8x | 32/32 |
| 50 | Dict floor | 58.81 | | | | | | |
| 50 | shared Dict floor | 19.87 | | | | | | |
| 50 | 1 | 19.93 | 7.66 | 0.38x | 5.94 | 34.22 | 0.6x | 1/1 |
| 50 | 8 | 10.64 | 3.59 | 0.34x | 0.95 | 6.20 | 1.7x | 8/8 |
| 50 | 32 | 5.03 | 3.15 | 0.63x | 0.19 | 3.20 | 1.6x | 32/32 |

### native, enum keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 86.77 | | | | | | |
| 99 | shared Dict floor | 93.70 | | | | | | |
| 99 | 1 | 92.91 | - | - | 6.56 | 51.11 | 1.8x | 1/1 |
| 99 | 8 | 263.47 | - | - | 0.88 | 40.80 | 6.5x | 8/8 |
| 99 | 32 | 303.65 | - | - | 0.23 | 9.87 | 30.8x | 32/32 |
| 90 | Dict floor | 106.18 | | | | | | |
| 90 | shared Dict floor | 62.27 | | | | | | |
| 90 | 1 | 62.25 | - | - | 6.55 | 44.18 | 1.4x | 1/1 |
| 90 | 8 | 47.15 | - | - | 0.98 | 39.30 | 1.2x | 8/8 |
| 90 | 32 | 37.81 | - | - | 0.44 | 9.74 | 3.9x | 32/32 |
| 50 | Dict floor | 91.56 | | | | | | |
| 50 | shared Dict floor | 25.98 | | | | | | |
| 50 | 1 | 25.86 | - | - | 6.56 | 41.39 | 0.6x | 1/1 |
| 50 | 8 | 9.25 | - | - | 0.96 | 45.13 | 0.2x | 8/8 |
| 50 | 32 | 5.68 | - | - | 0.18 | 9.45 | 0.6x | 32/32 |

### native, str keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 35.35 | | | | | | |
| 99 | shared Dict floor | 25.45 | | | | | | |
| 99 | 1 | 25.23 | - | - | 6.06 | 30.80 | 0.8x | 1/1 |
| 99 | 8 | 103.89 | - | - | 1.00 | 23.67 | 4.4x | 8/8 |
| 99 | 32 | 123.31 | - | - | 0.34 | 8.89 | 13.9x | 32/32 |
| 90 | Dict floor | 35.24 | | | | | | |
| 90 | shared Dict floor | 20.03 | | | | | | |
| 90 | 1 | 19.94 | - | - | 5.96 | 29.91 | 0.7x | 1/1 |
| 90 | 8 | 42.98 | - | - | 0.99 | 16.65 | 2.6x | 8/8 |
| 90 | 32 | 31.68 | - | - | 0.28 | 8.38 | 3.8x | 32/32 |
| 50 | Dict floor | 31.08 | | | | | | |
| 50 | shared Dict floor | 10.75 | | | | | | |
| 50 | 1 | 10.79 | - | - | 5.64 | 24.17 | 0.4x | 1/1 |
| 50 | 8 | 9.88 | - | - | 0.98 | 8.03 | 1.2x | 8/8 |
| 50 | 32 | 4.96 | - | - | 0.18 | 4.42 | 1.1x | 32/32 |

### vm, rand keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 3.64 | | | | | | |
| 99 | shared Dict floor | 3.40 | | | | | | |
| 99 | 1 | 3.39 | 2.69 | 0.79x | 2.09 | 2.61 | 1.3x | 1/1 |
| 99 | 8 | 16.90 | 3.21 | 0.19x | 0.95 | 5.94 | 2.8x | 8/8 |
| 99 | 32 | 22.46 | 2.70 | 0.12x | 0.41 | 5.88 | 3.8x | 32/32 |
| 90 | Dict floor | 3.58 | | | | | | |
| 90 | shared Dict floor | 3.27 | | | | | | |
| 90 | 1 | 3.25 | 2.67 | 0.82x | 2.06 | 2.58 | 1.3x | 1/1 |
| 90 | 8 | 14.63 | 3.23 | 0.22x | 1.01 | 5.15 | 2.8x | 8/8 |
| 90 | 32 | 18.10 | 2.89 | 0.16x | 0.33 | 4.39 | 4.1x | 32/32 |
| 50 | Dict floor | 3.32 | | | | | | |
| 50 | shared Dict floor | 2.82 | | | | | | |
| 50 | 1 | 2.81 | 2.62 | 0.93x | 1.98 | 2.45 | 1.2x | 1/1 |
| 50 | 8 | 8.81 | 3.21 | 0.36x | 0.86 | 3.12 | 2.8x | 8/8 |
| 50 | 32 | 7.55 | 2.65 | 0.35x | 0.22 | 1.86 | 4.1x | 32/32 |

### vm, dense keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 4.09 | | | | | | |
| 99 | shared Dict floor | 3.95 | | | | | | |
| 99 | 1 | 3.95 | 2.92 | 0.74x | 2.19 | 2.77 | 1.4x | 1/1 |
| 99 | 8 | 18.69 | 3.27 | 0.17x | 0.85 | 6.04 | 3.1x | 8/8 |
| 99 | 32 | 26.28 | 2.67 | 0.10x | 0.32 | 5.97 | 4.4x | 32/32 |
| 90 | Dict floor | 3.97 | | | | | | |
| 90 | shared Dict floor | 3.79 | | | | | | |
| 90 | 1 | 3.79 | 2.89 | 0.76x | 2.20 | 2.71 | 1.4x | 1/1 |
| 90 | 8 | 17.29 | 3.30 | 0.19x | 1.09 | 5.33 | 3.2x | 8/8 |
| 90 | 32 | 20.99 | 2.61 | 0.12x | 0.20 | 4.36 | 4.8x | 32/32 |
| 50 | Dict floor | 3.62 | | | | | | |
| 50 | shared Dict floor | 3.28 | | | | | | |
| 50 | 1 | 3.24 | 2.78 | 0.86x | 2.06 | 2.56 | 1.3x | 1/1 |
| 50 | 8 | 9.37 | 3.26 | 0.35x | 0.92 | 3.19 | 2.9x | 8/8 |
| 50 | 32 | 4.38 | 2.99 | 0.68x | 0.24 | 1.92 | 2.3x | 32/32 |

### vm, enum keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 3.95 | | | | | | |
| 99 | shared Dict floor | 3.94 | | | | | | |
| 99 | 1 | 3.92 | - | - | 2.21 | 2.80 | 1.4x | 1/1 |
| 99 | 8 | 19.23 | - | - | 0.96 | 6.10 | 3.2x | 8/8 |
| 99 | 32 | 25.97 | - | - | 0.30 | 6.14 | 4.2x | 32/32 |
| 90 | Dict floor | 3.89 | | | | | | |
| 90 | shared Dict floor | 3.84 | | | | | | |
| 90 | 1 | 3.79 | - | - | 2.19 | 2.72 | 1.4x | 1/1 |
| 90 | 8 | 17.27 | - | - | 0.95 | 5.96 | 2.9x | 8/8 |
| 90 | 32 | 21.51 | - | - | 0.26 | 5.97 | 3.6x | 32/32 |
| 50 | Dict floor | 3.81 | | | | | | |
| 50 | shared Dict floor | 3.44 | | | | | | |
| 50 | 1 | 3.51 | - | - | 2.15 | 2.69 | 1.3x | 1/1 |
| 50 | 8 | 8.79 | - | - | 1.16 | 5.50 | 1.6x | 8/8 |
| 50 | 32 | 8.10 | - | - | 0.41 | 5.85 | 1.4x | 32/32 |

### vm, str keys

| mix | S | shared Dict | served | sv/sh | owner | batch (B=64) | ratio | active |
|---|---|---|---|---|---|---|---|---|
| 99 | Dict floor | 3.81 | | | | | | |
| 99 | shared Dict floor | 3.53 | | | | | | |
| 99 | 1 | 3.42 | - | - | 2.11 | 2.76 | 1.2x | 1/1 |
| 99 | 8 | 16.58 | - | - | 0.93 | 5.51 | 3.0x | 8/8 |
| 99 | 32 | 20.48 | - | - | 0.33 | 5.58 | 3.7x | 32/32 |
| 90 | Dict floor | 3.79 | | | | | | |
| 90 | shared Dict floor | 3.37 | | | | | | |
| 90 | 1 | 3.38 | - | - | 2.15 | 2.64 | 1.3x | 1/1 |
| 90 | 8 | 14.74 | - | - | 0.92 | 4.83 | 3.1x | 8/8 |
| 90 | 32 | 16.27 | - | - | 0.31 | 4.11 | 4.0x | 32/32 |
| 50 | Dict floor | 3.37 | | | | | | |
| 50 | shared Dict floor | 2.79 | | | | | | |
| 50 | 1 | 2.81 | - | - | 1.95 | 2.51 | 1.1x | 1/1 |
| 50 | 8 | 8.61 | - | - | 0.96 | 3.04 | 2.8x | 8/8 |
| 50 | 32 | 6.74 | - | - | 0.23 | 1.89 | 3.6x | 32/32 |

## Latency (ns, p50 / p99, the lowest over the trials)

Every op of the timed phase is bracketed by a `monotonic_ns()` pair, so each value includes one pair's cost (p50 of a bare pair: native 2 ns, vm 42 ns). The histogram's buckets are 4 ns wide below 16 us. `batch` is one batching-owner round trip of 64 ops. del/ins exist only for the int and str key sets (an enum task owns no key to delete).

### native, mix 99

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | 86 / 126 | 2 / 42 | - |
| rand | floor_shared | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 82 / 126 | 126 / 126 | 82 / 126 | 82 / 126 | - |
| rand | shared | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 82 / 126 | 86 / 166 | 82 / 126 | 82 / 126 | - |
| rand | shared | 8 | 42 / 166 | 42 / 210 | 42 / 166 | 250 / 750 | 294 / 834 | 294 / 874 | 294 / 834 | - |
| rand | shared | 32 | 42 / 290 | 42 / 290 | 42 / 290 | 374 / 1502 | 374 / 1166 | 374 / 1290 | 374 / 1042 | - |
| rand | served | 1 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | 166 / 166 | 126 / 166 | 126 / 166 | - |
| rand | served | 8 | 2002 / 4042 | 2002 / 4082 | 2002 / 4002 | 2042 / 4210 | 2042 / 4042 | 2002 / 3794 | 2002 / 4126 | - |
| rand | served | 32 | 2874 / 73728 | 2874 / 73728 | 2874 / 73728 | 2874 / 73728 | 2874 / 73728 | 2918 / 73728 | 2874 / 73728 | - |
| rand | owner | 1 | 126 / 210 | 126 / 210 | 126 / 210 | 126 / 210 | 126 / 210 | 250 / 334 | 166 / 210 | - |
| rand | owner | 8 | 4918 / 24576 | 5002 / 24576 | 4958 / 24576 | 5250 / 24576 | 4502 / 24576 | 6710 / 24576 | 4874 / 24576 | - |
| rand | owner | 32 | 90112 / 303104 | 90112 / 303104 | 90112 / 303104 | 73728 / 303104 | 90112 / 303104 | 106496 / 303104 | 90112 / 335872 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 918 / 1250 |
| rand | batch | 8 | - | - | - | - | - | - | - | 11502 / 73728 |
| rand | batch | 32 | - | - | - | - | - | - | - | 237568 / 319488 |
| dense | floor | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | 126 / 126 | 2 / 42 | - |
| dense | floor_shared | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 82 / 126 | 86 / 126 | 82 / 126 | 82 / 86 | - |
| dense | shared | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 82 / 126 | 82 / 126 | 82 / 126 | 82 / 126 | - |
| dense | shared | 8 | 42 / 210 | 2 / 210 | 2 / 166 | 290 / 1002 | 294 / 834 | 290 / 958 | 250 / 1166 | - |
| dense | shared | 32 | 42 / 250 | 42 / 250 | 2 / 210 | 418 / 1458 | 418 / 1166 | 418 / 1958 | 418 / 73728 | - |
| dense | served | 1 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | 166 / 166 | 126 / 166 | 126 / 166 | - |
| dense | served | 8 | 2002 / 4042 | 2002 / 4042 | 2002 / 4042 | 2002 / 3918 | 2002 / 3666 | 2002 / 3958 | 2042 / 4250 | - |
| dense | served | 32 | 2834 / 90112 | 2834 / 90112 | 2834 / 90112 | 2834 / 73728 | 2874 / 90112 | 2874 / 172032 | 2874 / 73728 | - |
| dense | owner | 1 | 126 / 210 | 126 / 210 | 126 / 210 | 126 / 210 | 126 / 210 | 250 / 294 | 166 / 210 | - |
| dense | owner | 8 | 5002 / 24576 | 5042 / 24576 | 5002 / 24576 | 5210 / 40960 | 5002 / 24576 | 6750 / 24576 | 5082 / 24576 | - |
| dense | owner | 32 | 122880 / 303104 | 122880 / 303104 | 122880 / 303104 | 139264 / 286720 | 122880 / 286720 | 122880 / 319488 | 122880 / 303104 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 750 / 1210 |
| dense | batch | 8 | - | - | - | - | - | - | - | 9626 / 57344 |
| dense | batch | 32 | - | - | - | - | - | - | - | 221184 / 303104 |
| enum | floor | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | - | - | - |
| enum | floor_shared | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 42 / 86 | 82 / 126 | - | - | - |
| enum | shared | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 42 / 86 | 82 / 126 | - | - | - |
| enum | shared | 8 | 2 / 210 | 2 / 210 | 2 / 166 | 210 / 834 | 250 / 834 | - | - | - |
| enum | shared | 32 | 2 / 250 | 2 / 250 | 2 / 210 | 210 / 1042 | 250 / 874 | - | - | - |
| enum | owner | 1 | 126 / 166 | 126 / 210 | 126 / 210 | 126 / 210 | 126 / 210 | - | - | - |
| enum | owner | 8 | 4834 / 24576 | 4874 / 24576 | 4834 / 24576 | 4874 / 24576 | 4666 / 24576 | - | - | - |
| enum | owner | 32 | 90112 / 303104 | 90112 / 303104 | 90112 / 303104 | 90112 / 303104 | 73728 / 286720 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 750 / 1210 |
| enum | batch | 8 | - | - | - | - | - | - | - | 6710 / 40960 |
| enum | batch | 32 | - | - | - | - | - | - | - | 188416 / 270336 |
| str | floor | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 42 / 42 | 2 / 42 | 126 / 166 | 42 / 82 | - |
| str | floor_shared | 1 | 42 / 82 | 42 / 86 | 42 / 86 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | - |
| str | shared | 1 | 42 / 86 | 42 / 86 | 42 / 86 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | - |
| str | shared | 8 | 82 / 210 | 82 / 210 | 82 / 250 | 374 / 874 | 334 / 794 | 334 / 1042 | 374 / 918 | - |
| str | shared | 32 | 82 / 210 | 82 / 210 | 82 / 210 | 418 / 1626 | 418 / 874 | 418 / 1166 | 458 / 1082 | - |
| str | owner | 1 | 166 / 210 | 166 / 210 | 166 / 210 | 166 / 210 | 166 / 210 | 250 / 294 | 166 / 210 | - |
| str | owner | 8 | 4710 / 24576 | 4710 / 24576 | 4750 / 24576 | 5042 / 24576 | 4542 / 24576 | 6210 / 24576 | 4918 / 24576 | - |
| str | owner | 32 | 106496 / 303104 | 106496 / 303104 | 106496 / 303104 | 122880 / 303104 | 106496 / 303104 | 139264 / 319488 | 122880 / 335872 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 1582 / 1874 |
| str | batch | 8 | - | - | - | - | - | - | - | 24576 / 40960 |
| str | batch | 32 | - | - | - | - | - | - | - | 221184 / 303104 |

### native, mix 90

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | 86 / 126 | 2 / 42 | - |
| rand | floor_shared | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 82 / 126 | 86 / 126 | 82 / 126 | 82 / 126 | - |
| rand | shared | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 82 / 126 | 86 / 126 | 82 / 126 | 82 / 126 | - |
| rand | shared | 8 | 42 / 334 | 42 / 334 | 42 / 334 | 418 / 7710 | 418 / 6002 | 418 / 6542 | 374 / 2210 | - |
| rand | shared | 32 | 126 / 418 | 126 / 418 | 126 / 418 | 874 / 12418 | 874 / 12874 | 874 / 12710 | 750 / 11166 | - |
| rand | served | 1 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | - |
| rand | served | 8 | 2042 / 4042 | 2042 / 4042 | 2042 / 4042 | 2042 / 4082 | 2042 / 4082 | 2042 / 4042 | 2042 / 4042 | - |
| rand | served | 32 | 2834 / 73728 | 2834 / 73728 | 2834 / 73728 | 2834 / 73728 | 2834 / 73728 | 2834 / 73728 | 2834 / 73728 | - |
| rand | owner | 1 | 126 / 210 | 126 / 210 | 126 / 210 | 126 / 210 | 126 / 210 | 250 / 294 | 166 / 210 | - |
| rand | owner | 8 | 4958 / 24576 | 4958 / 24576 | 4918 / 24576 | 5002 / 24576 | 5002 / 24576 | 6750 / 24576 | 4834 / 24576 | - |
| rand | owner | 32 | 155648 / 303104 | 155648 / 303104 | 155648 / 303104 | 172032 / 303104 | 172032 / 303104 | 172032 / 319488 | 172032 / 303104 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 1086 / 1458 |
| rand | batch | 8 | - | - | - | - | - | - | - | 24576 / 40960 |
| rand | batch | 32 | - | - | - | - | - | - | - | 237568 / 286720 |
| dense | floor | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | 126 / 166 | 2 / 42 | - |
| dense | floor_shared | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 82 / 126 | 82 / 126 | 82 / 126 | 82 / 86 | - |
| dense | shared | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 82 / 126 | 82 / 126 | 82 / 86 | 82 / 86 | - |
| dense | shared | 8 | 42 / 294 | 42 / 294 | 42 / 250 | 502 / 11834 | 502 / 10542 | 502 / 11042 | 458 / 11502 | - |
| dense | shared | 32 | 42 / 294 | 42 / 294 | 2 / 250 | 1918 / 122880 | 918 / 106496 | 1502 / 122880 | 626 / 106496 | - |
| dense | served | 1 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | - |
| dense | served | 8 | 2042 / 4086 | 2042 / 4082 | 2042 / 4082 | 2042 / 4086 | 2042 / 3958 | 2042 / 4086 | 2042 / 4042 | - |
| dense | served | 32 | 2834 / 73728 | 2834 / 73728 | 2834 / 73728 | 2834 / 73728 | 2834 / 73728 | 2834 / 73728 | 2834 / 73728 | - |
| dense | owner | 1 | 126 / 210 | 126 / 210 | 126 / 210 | 126 / 166 | 126 / 210 | 250 / 294 | 166 / 210 | - |
| dense | owner | 8 | 4958 / 24576 | 5002 / 24576 | 5002 / 24576 | 5166 / 24576 | 5002 / 24576 | 6710 / 24576 | 5126 / 24576 | - |
| dense | owner | 32 | 139264 / 303104 | 139264 / 303104 | 139264 / 303104 | 172032 / 303104 | 155648 / 303104 | 172032 / 303104 | 172032 / 286720 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 794 / 1250 |
| dense | batch | 8 | - | - | - | - | - | - | - | 24576 / 40960 |
| dense | batch | 32 | - | - | - | - | - | - | - | 253952 / 335872 |
| enum | floor | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | - | - | - |
| enum | floor_shared | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 42 / 86 | 42 / 86 | - | - | - |
| enum | shared | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 42 / 86 | 42 / 86 | - | - | - |
| enum | shared | 8 | 42 / 250 | 42 / 250 | 42 / 210 | 502 / 9210 | 542 / 8834 | - | - | - |
| enum | shared | 32 | 42 / 458 | 42 / 458 | 42 / 418 | 750 / 122880 | 794 / 90112 | - | - | - |
| enum | owner | 1 | 126 / 166 | 126 / 210 | 126 / 210 | 126 / 210 | 126 / 210 | - | - | - |
| enum | owner | 8 | 4834 / 24576 | 4834 / 24576 | 4834 / 24576 | 4794 / 24576 | 4834 / 24576 | - | - | - |
| enum | owner | 32 | 106496 / 303104 | 106496 / 303104 | 106496 / 303104 | 106496 / 303104 | 106496 / 303104 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 918 / 1290 |
| enum | batch | 8 | - | - | - | - | - | - | - | 7710 / 57344 |
| enum | batch | 32 | - | - | - | - | - | - | - | 172032 / 286720 |
| str | floor | 1 | 42 / 42 | 2 / 42 | 42 / 42 | 42 / 42 | 2 / 42 | 126 / 166 | 2 / 42 | - |
| str | floor_shared | 1 | 42 / 86 | 42 / 86 | 42 / 86 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | - |
| str | shared | 1 | 42 / 86 | 42 / 86 | 42 / 86 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | - |
| str | shared | 8 | 82 / 374 | 82 / 374 | 86 / 374 | 418 / 5834 | 418 / 4334 | 418 / 6626 | 374 / 2458 | - |
| str | shared | 32 | 126 / 418 | 126 / 418 | 126 / 418 | 710 / 8082 | 710 / 6918 | 710 / 7582 | 626 / 4250 | - |
| str | owner | 1 | 166 / 210 | 166 / 210 | 166 / 210 | 166 / 210 | 166 / 210 | 250 / 294 | 166 / 210 | - |
| str | owner | 8 | 4750 / 24576 | 4794 / 24576 | 4794 / 24576 | 4918 / 24576 | 4874 / 24576 | 5874 / 24576 | 4626 / 24576 | - |
| str | owner | 32 | 139264 / 303104 | 139264 / 303104 | 139264 / 303104 | 155648 / 303104 | 155648 / 303104 | 155648 / 303104 | 155648 / 303104 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 1626 / 1958 |
| str | batch | 8 | - | - | - | - | - | - | - | 24576 / 40960 |
| str | batch | 32 | - | - | - | - | - | - | - | 253952 / 319488 |

### native, mix 50

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | 82 / 126 | 2 / 42 | - |
| rand | floor_shared | 1 | 42 / 42 | 2 / 42 | 2 / 42 | 82 / 126 | 86 / 126 | 82 / 126 | 82 / 126 | - |
| rand | shared | 1 | 42 / 42 | 2 / 42 | 2 / 42 | 82 / 126 | 86 / 126 | 82 / 126 | 82 / 126 | - |
| rand | shared | 8 | 86 / 334 | 126 / 334 | 86 / 334 | 750 / 24576 | 794 / 24576 | 834 / 24576 | 710 / 24576 | - |
| rand | shared | 32 | 126 / 502 | 126 / 458 | 126 / 458 | 1210 / 155648 | 1250 / 172032 | 1126 / 155648 | 918 / 106496 | - |
| rand | served | 1 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | - |
| rand | served | 8 | 2002 / 4042 | 2002 / 4042 | 2002 / 4086 | 2002 / 4042 | 2002 / 4082 | 2002 / 4082 | 2002 / 4126 | - |
| rand | served | 32 | 2166 / 24576 | 2166 / 24576 | 2166 / 24576 | 2166 / 24576 | 2166 / 24576 | 2166 / 24576 | 2166 / 24576 | - |
| rand | owner | 1 | 126 / 210 | 126 / 210 | 126 / 210 | 126 / 210 | 126 / 210 | 250 / 294 | 166 / 210 | - |
| rand | owner | 8 | 5210 / 24576 | 5210 / 24576 | 5210 / 24576 | 5418 / 24576 | 5294 / 24576 | 7002 / 24576 | 5294 / 24576 | - |
| rand | owner | 32 | 172032 / 303104 | 172032 / 303104 | 172032 / 303104 | 188416 / 303104 | 188416 / 303104 | 188416 / 303104 | 188416 / 303104 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 1542 / 2082 |
| rand | batch | 8 | - | - | - | - | - | - | - | 73728 / 106496 |
| rand | batch | 32 | - | - | - | - | - | - | - | 647168 / 892928 |
| dense | floor | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | 82 / 126 | 2 / 42 | - |
| dense | floor_shared | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 82 / 126 | 82 / 126 | 82 / 86 | 82 / 86 | - |
| dense | shared | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 82 / 126 | 82 / 126 | 82 / 86 | 82 / 86 | - |
| dense | shared | 8 | 42 / 334 | 82 / 334 | 42 / 250 | 874 / 6750 | 874 / 24576 | 874 / 24576 | 750 / 24576 | - |
| dense | shared | 32 | 42 / 294 | 42 / 294 | 2 / 250 | 2210 / 106496 | 1210 / 106496 | 2082 / 106496 | 874 / 106496 | - |
| dense | served | 1 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | - |
| dense | served | 8 | 2002 / 4042 | 2042 / 4002 | 2002 / 4042 | 2002 / 4126 | 2002 / 4042 | 2002 / 4042 | 2042 / 4166 | - |
| dense | served | 32 | 2794 / 73728 | 2794 / 73728 | 2794 / 73728 | 2794 / 73728 | 2794 / 73728 | 2794 / 73728 | 2794 / 73728 | - |
| dense | owner | 1 | 126 / 210 | 126 / 210 | 126 / 210 | 126 / 210 | 126 / 210 | 250 / 294 | 166 / 210 | - |
| dense | owner | 8 | 5250 / 24576 | 5250 / 24576 | 5250 / 24576 | 5374 / 24576 | 5294 / 24576 | 7002 / 24576 | 5250 / 24576 | - |
| dense | owner | 32 | 188416 / 303104 | 188416 / 303104 | 188416 / 303104 | 204800 / 303104 | 204800 / 303104 | 204800 / 303104 | 188416 / 303104 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 1374 / 2086 |
| dense | batch | 8 | - | - | - | - | - | - | - | 73728 / 106496 |
| dense | batch | 32 | - | - | - | - | - | - | - | 647168 / 811008 |
| enum | floor | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | 2 / 42 | - | - | - |
| enum | floor_shared | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 42 / 86 | 42 / 86 | - | - | - |
| enum | shared | 1 | 2 / 42 | 2 / 42 | 2 / 42 | 42 / 86 | 42 / 86 | - | - | - |
| enum | shared | 8 | 42 / 290 | 42 / 290 | 42 / 250 | 666 / 8126 | 834 / 13374 | - | - | - |
| enum | shared | 32 | 42 / 334 | 42 / 334 | 42 / 294 | 834 / 57344 | 958 / 57344 | - | - | - |
| enum | owner | 1 | 126 / 210 | 126 / 210 | 126 / 210 | 126 / 210 | 126 / 210 | - | - | - |
| enum | owner | 8 | 4834 / 24576 | 4874 / 24576 | 4834 / 24576 | 4874 / 24576 | 4834 / 24576 | - | - | - |
| enum | owner | 32 | 90112 / 303104 | 90112 / 303104 | 90112 / 303104 | 106496 / 303104 | 106496 / 303104 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 1086 / 1418 |
| enum | batch | 8 | - | - | - | - | - | - | - | 5666 / 40960 |
| enum | batch | 32 | - | - | - | - | - | - | - | 237568 / 303104 |
| str | floor | 1 | 42 / 42 | 2 / 42 | 42 / 42 | 42 / 42 | 2 / 42 | 82 / 126 | 2 / 42 | - |
| str | floor_shared | 1 | 42 / 86 | 42 / 86 | 42 / 86 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | - |
| str | shared | 1 | 42 / 86 | 42 / 86 | 42 / 86 | 126 / 166 | 126 / 166 | 126 / 166 | 126 / 166 | - |
| str | shared | 8 | 126 / 374 | 126 / 374 | 126 / 374 | 794 / 24576 | 834 / 24576 | 834 / 24576 | 710 / 7126 | - |
| str | shared | 32 | 166 / 542 | 166 / 542 | 166 / 542 | 1210 / 139264 | 1210 / 139264 | 1210 / 139264 | 958 / 73728 | - |
| str | owner | 1 | 166 / 210 | 166 / 210 | 166 / 210 | 166 / 210 | 166 / 210 | 250 / 294 | 166 / 210 | - |
| str | owner | 8 | 4794 / 24576 | 4794 / 24576 | 4794 / 24576 | 4874 / 24576 | 4874 / 24576 | 5918 / 24576 | 4794 / 24576 | - |
| str | owner | 32 | 188416 / 303104 | 188416 / 303104 | 188416 / 303104 | 188416 / 303104 | 188416 / 303104 | 188416 / 303104 | 188416 / 303104 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 2126 / 2666 |
| str | batch | 8 | - | - | - | - | - | - | - | 57344 / 73728 |
| str | batch | 32 | - | - | - | - | - | - | - | 466944 / 565248 |

### vm, mix 99

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 82 / 126 | 126 / 126 | 126 / 126 | 166 / 210 | 210 / 250 | 250 / 250 | 166 / 210 | - |
| rand | floor_shared | 1 | 86 / 126 | 126 / 126 | 126 / 166 | 210 / 250 | 210 / 294 | 210 / 250 | 210 / 294 | - |
| rand | shared | 1 | 86 / 126 | 126 / 126 | 126 / 166 | 210 / 250 | 210 / 294 | 210 / 250 | 210 / 250 | - |
| rand | shared | 8 | 126 / 374 | 166 / 374 | 166 / 334 | 458 / 3166 | 458 / 3002 | 458 / 3126 | 458 / 3126 | - |
| rand | shared | 32 | 166 / 374 | 166 / 374 | 166 / 374 | 458 / 3126 | 458 / 3042 | 458 / 3086 | 458 / 3082 | - |
| rand | served | 1 | 166 / 210 | 166 / 210 | 166 / 210 | 210 / 290 | 210 / 250 | 210 / 250 | 210 / 294 | - |
| rand | served | 8 | 1834 / 3542 | 1874 / 3626 | 1874 / 3502 | 1874 / 4750 | 1918 / 3790 | 1834 / 3710 | 1958 / 3458 | - |
| rand | served | 32 | 2834 / 90112 | 2834 / 90112 | 2834 / 90112 | 2918 / 106496 | 2834 / 90112 | 2874 / 73728 | 2958 / 73728 | - |
| rand | owner | 1 | 290 / 334 | 294 / 334 | 294 / 334 | 374 / 418 | 374 / 458 | 418 / 542 | 374 / 418 | - |
| rand | owner | 8 | 4294 / 24576 | 4334 / 24576 | 4294 / 24576 | 4042 / 24576 | 4542 / 24576 | 6874 / 24576 | 4834 / 24576 | - |
| rand | owner | 32 | 40960 / 942080 | 40960 / 729088 | 40960 / 1122304 | 40960 / 188416 | 40960 / 1302528 | 40960 / 253952 | 40960 / 565248 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 7418 / 8210 |
| rand | batch | 8 | - | - | - | - | - | - | - | 40960 / 73728 |
| rand | batch | 32 | - | - | - | - | - | - | - | 270336 / 2203648 |
| dense | floor | 1 | 86 / 126 | 126 / 126 | 126 / 126 | 166 / 210 | 166 / 250 | 210 / 250 | 166 / 210 | - |
| dense | floor_shared | 1 | 82 / 126 | 126 / 126 | 126 / 126 | 166 / 294 | 210 / 250 | 210 / 250 | 210 / 250 | - |
| dense | shared | 1 | 82 / 126 | 126 / 126 | 86 / 126 | 166 / 290 | 210 / 250 | 210 / 250 | 210 / 250 | - |
| dense | shared | 8 | 126 / 294 | 126 / 294 | 126 / 294 | 374 / 3126 | 374 / 3086 | 374 / 3126 | 374 / 3374 | - |
| dense | shared | 32 | 126 / 334 | 166 / 334 | 166 / 334 | 418 / 3002 | 418 / 3002 | 418 / 1002 | 418 / 1166 | - |
| dense | served | 1 | 166 / 250 | 166 / 250 | 166 / 250 | 210 / 294 | 210 / 290 | 210 / 250 | 250 / 294 | - |
| dense | served | 8 | 1874 / 3666 | 1874 / 3626 | 1874 / 3542 | 1918 / 3918 | 1958 / 3582 | 1958 / 3542 | 1874 / 4542 | - |
| dense | served | 32 | 2958 / 40960 | 2958 / 57344 | 2958 / 40960 | 3042 / 40960 | 2958 / 40960 | 3002 / 1548288 | 3042 / 57344 | - |
| dense | owner | 1 | 294 / 334 | 290 / 334 | 294 / 334 | 374 / 418 | 374 / 418 | 418 / 542 | 374 / 418 | - |
| dense | owner | 8 | 4918 / 24576 | 4958 / 24576 | 4874 / 24576 | 5042 / 24576 | 4250 / 24576 | 6750 / 24576 | 4918 / 40960 | - |
| dense | owner | 32 | 40960 / 303104 | 40960 / 303104 | 40960 / 303104 | 40960 / 303104 | 40960 / 1875968 | 57344 / 303104 | 40960 / 303104 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 7542 / 8294 |
| dense | batch | 8 | - | - | - | - | - | - | - | 40960 / 73728 |
| dense | batch | 32 | - | - | - | - | - | - | - | 286720 / 2744320 |
| enum | floor | 1 | 86 / 126 | 126 / 126 | 126 / 166 | 166 / 210 | 210 / 250 | - | - | - |
| enum | floor_shared | 1 | 86 / 126 | 86 / 126 | 86 / 126 | 166 / 210 | 210 / 250 | - | - | - |
| enum | shared | 1 | 86 / 126 | 126 / 126 | 126 / 126 | 166 / 210 | 166 / 210 | - | - | - |
| enum | shared | 8 | 126 / 334 | 166 / 334 | 126 / 334 | 334 / 3042 | 334 / 3082 | - | - | - |
| enum | shared | 32 | 166 / 334 | 166 / 334 | 166 / 334 | 334 / 1334 | 334 / 2958 | - | - | - |
| enum | owner | 1 | 294 / 334 | 294 / 334 | 294 / 334 | 374 / 418 | 374 / 418 | - | - | - |
| enum | owner | 8 | 4458 / 24576 | 4458 / 24576 | 4458 / 24576 | 4210 / 24576 | 4418 / 40960 | - | - | - |
| enum | owner | 32 | 57344 / 286720 | 57344 / 286720 | 57344 / 286720 | 57344 / 286720 | 57344 / 286720 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 8042 / 8666 |
| enum | batch | 8 | - | - | - | - | - | - | - | 40960 / 73728 |
| enum | batch | 32 | - | - | - | - | - | - | - | 286720 / 2678784 |
| str | floor | 1 | 126 / 166 | 126 / 166 | 126 / 166 | 210 / 250 | 210 / 250 | 250 / 294 | 210 / 294 | - |
| str | floor_shared | 1 | 126 / 166 | 126 / 166 | 126 / 166 | 250 / 294 | 250 / 294 | 250 / 334 | 250 / 294 | - |
| str | shared | 1 | 126 / 166 | 126 / 166 | 126 / 166 | 250 / 374 | 250 / 294 | 250 / 294 | 250 / 334 | - |
| str | shared | 8 | 210 / 418 | 210 / 418 | 210 / 418 | 542 / 4542 | 458 / 3166 | 502 / 3294 | 542 / 3334 | - |
| str | shared | 32 | 210 / 418 | 210 / 458 | 210 / 458 | 582 / 1710 | 502 / 1042 | 542 / 1166 | 586 / 1126 | - |
| str | owner | 1 | 294 / 374 | 294 / 374 | 294 / 374 | 374 / 418 | 374 / 458 | 458 / 502 | 374 / 418 | - |
| str | owner | 8 | 4374 / 24576 | 4418 / 24576 | 4374 / 24576 | 3874 / 24576 | 4750 / 40960 | 5958 / 24576 | 4918 / 24576 | - |
| str | owner | 32 | 57344 / 286720 | 57344 / 286720 | 57344 / 286720 | 40960 / 286720 | 57344 / 303104 | 57344 / 270336 | 57344 / 286720 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 8418 / 9210 |
| str | batch | 8 | - | - | - | - | - | - | - | 40960 / 73728 |
| str | batch | 32 | - | - | - | - | - | - | - | 303104 / 2269184 |

### vm, mix 90

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 86 / 126 | 86 / 126 | 86 / 126 | 126 / 210 | 126 / 166 | 210 / 250 | 126 / 210 | - |
| rand | floor_shared | 1 | 86 / 126 | 126 / 126 | 126 / 166 | 210 / 250 | 210 / 250 | 210 / 250 | 210 / 250 | - |
| rand | shared | 1 | 126 / 126 | 126 / 126 | 126 / 166 | 166 / 250 | 210 / 250 | 210 / 250 | 210 / 250 | - |
| rand | shared | 8 | 166 / 502 | 166 / 502 | 166 / 502 | 418 / 2918 | 418 / 1374 | 374 / 2918 | 374 / 1458 | - |
| rand | shared | 32 | 210 / 542 | 210 / 542 | 210 / 542 | 542 / 1582 | 542 / 1374 | 542 / 1502 | 502 / 1374 | - |
| rand | served | 1 | 166 / 210 | 166 / 210 | 166 / 210 | 210 / 250 | 210 / 250 | 210 / 250 | 210 / 250 | - |
| rand | served | 8 | 1874 / 3586 | 1874 / 3542 | 1874 / 3586 | 1874 / 3458 | 1874 / 3542 | 1918 / 3666 | 1918 / 3790 | - |
| rand | served | 32 | 2334 / 40960 | 2334 / 40960 | 2334 / 40960 | 2334 / 40960 | 2334 / 40960 | 2334 / 40960 | 2374 / 40960 | - |
| rand | owner | 1 | 294 / 334 | 294 / 334 | 294 / 334 | 334 / 374 | 334 / 374 | 418 / 458 | 334 / 374 | - |
| rand | owner | 8 | 4334 / 24576 | 4334 / 24576 | 4294 / 24576 | 4666 / 24576 | 4418 / 24576 | 6166 / 24576 | 4666 / 24576 | - |
| rand | owner | 32 | 172032 / 303104 | 172032 / 303104 | 172032 / 303104 | 188416 / 303104 | 188416 / 303104 | 204800 / 319488 | 188416 / 303104 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 7834 / 8542 |
| rand | batch | 8 | - | - | - | - | - | - | - | 40960 / 73728 |
| rand | batch | 32 | - | - | - | - | - | - | - | 401408 / 2203648 |
| dense | floor | 1 | 86 / 126 | 86 / 126 | 126 / 126 | 126 / 210 | 126 / 166 | 210 / 250 | 126 / 210 | - |
| dense | floor_shared | 1 | 86 / 126 | 86 / 126 | 86 / 126 | 166 / 210 | 210 / 210 | 166 / 210 | 166 / 210 | - |
| dense | shared | 1 | 86 / 126 | 86 / 126 | 86 / 126 | 166 / 210 | 210 / 210 | 166 / 210 | 166 / 210 | - |
| dense | shared | 8 | 126 / 418 | 166 / 418 | 166 / 418 | 374 / 2874 | 374 / 1210 | 374 / 1626 | 374 / 1166 | - |
| dense | shared | 32 | 166 / 458 | 166 / 458 | 166 / 418 | 502 / 1502 | 502 / 1294 | 502 / 1458 | 502 / 1334 | - |
| dense | served | 1 | 166 / 210 | 166 / 250 | 166 / 250 | 210 / 250 | 210 / 250 | 210 / 250 | 210 / 250 | - |
| dense | served | 8 | 1794 / 3290 | 1834 / 3290 | 1834 / 3294 | 1834 / 3374 | 1834 / 3250 | 1834 / 3458 | 1834 / 3294 | - |
| dense | served | 32 | 2834 / 73728 | 2834 / 73728 | 2834 / 73728 | 2874 / 73728 | 2874 / 90112 | 2874 / 90112 | 2874 / 90112 | - |
| dense | owner | 1 | 294 / 334 | 294 / 334 | 294 / 334 | 334 / 374 | 334 / 374 | 374 / 458 | 334 / 374 | - |
| dense | owner | 8 | 4086 / 24576 | 4086 / 24576 | 4042 / 24576 | 4082 / 24576 | 4294 / 24576 | 5874 / 24576 | 4166 / 24576 | - |
| dense | owner | 32 | 73728 / 286720 | 73728 / 286720 | 73728 / 286720 | 73728 / 286720 | 73728 / 303104 | 73728 / 303104 | 90112 / 303104 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 7958 / 8582 |
| dense | batch | 8 | - | - | - | - | - | - | - | 40960 / 73728 |
| dense | batch | 32 | - | - | - | - | - | - | - | 417792 / 2121728 |
| enum | floor | 1 | 126 / 126 | 126 / 126 | 126 / 126 | 126 / 210 | 126 / 166 | - | - | - |
| enum | floor_shared | 1 | 86 / 126 | 126 / 126 | 126 / 126 | 166 / 210 | 166 / 210 | - | - | - |
| enum | shared | 1 | 86 / 126 | 126 / 126 | 126 / 126 | 166 / 210 | 166 / 210 | - | - | - |
| enum | shared | 8 | 126 / 418 | 166 / 418 | 166 / 418 | 334 / 2874 | 334 / 1166 | - | - | - |
| enum | shared | 32 | 166 / 418 | 166 / 418 | 166 / 418 | 334 / 1082 | 334 / 1042 | - | - | - |
| enum | owner | 1 | 294 / 334 | 294 / 334 | 294 / 334 | 294 / 374 | 334 / 374 | - | - | - |
| enum | owner | 8 | 4418 / 24576 | 4418 / 24576 | 4458 / 24576 | 4502 / 24576 | 4374 / 24576 | - | - | - |
| enum | owner | 32 | 57344 / 286720 | 57344 / 286720 | 57344 / 286720 | 57344 / 286720 | 57344 / 286720 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 8334 / 9126 |
| enum | batch | 8 | - | - | - | - | - | - | - | 40960 / 73728 |
| enum | batch | 32 | - | - | - | - | - | - | - | 286720 / 2318336 |
| str | floor | 1 | 126 / 166 | 126 / 166 | 126 / 166 | 166 / 210 | 166 / 210 | 210 / 250 | 166 / 210 | - |
| str | floor_shared | 1 | 126 / 166 | 126 / 166 | 126 / 166 | 250 / 294 | 250 / 294 | 250 / 294 | 210 / 290 | - |
| str | shared | 1 | 126 / 166 | 126 / 166 | 126 / 166 | 250 / 294 | 250 / 294 | 250 / 294 | 210 / 250 | - |
| str | shared | 8 | 210 / 582 | 210 / 582 | 210 / 582 | 458 / 3002 | 418 / 1334 | 458 / 3042 | 418 / 1294 | - |
| str | shared | 32 | 210 / 582 | 210 / 586 | 210 / 626 | 582 / 1502 | 542 / 1418 | 586 / 1542 | 542 / 1334 | - |
| str | owner | 1 | 294 / 334 | 294 / 334 | 294 / 334 | 334 / 418 | 334 / 418 | 418 / 458 | 334 / 374 | - |
| str | owner | 8 | 4710 / 24576 | 4790 / 24576 | 4710 / 24576 | 4874 / 24576 | 4918 / 24576 | 6250 / 24576 | 4334 / 24576 | - |
| str | owner | 32 | 139264 / 286720 | 139264 / 303104 | 139264 / 286720 | 139264 / 286720 | 139264 / 286720 | 155648 / 319488 | 139264 / 303104 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 9002 / 9794 |
| str | batch | 8 | - | - | - | - | - | - | - | 57344 / 90112 |
| str | batch | 32 | - | - | - | - | - | - | - | 450560 / 1925120 |

### vm, mix 50

| keys | contender | S | get | in_hit | in_miss | set | add | del | ins | batch |
|---|---|---|---|---|---|---|---|---|---|---|
| rand | floor | 1 | 86 / 126 | 86 / 126 | 126 / 126 | 126 / 166 | 126 / 166 | 210 / 250 | 126 / 166 | - |
| rand | floor_shared | 1 | 126 / 126 | 126 / 126 | 126 / 166 | 166 / 210 | 210 / 250 | 210 / 250 | 210 / 210 | - |
| rand | shared | 1 | 126 / 126 | 126 / 126 | 126 / 166 | 210 / 210 | 210 / 250 | 210 / 250 | 210 / 210 | - |
| rand | shared | 8 | 210 / 582 | 210 / 582 | 210 / 582 | 542 / 3710 | 542 / 3666 | 542 / 4294 | 542 / 3290 | - |
| rand | shared | 32 | 250 / 626 | 250 / 626 | 250 / 626 | 750 / 3210 | 750 / 3082 | 710 / 3126 | 710 / 2750 | - |
| rand | served | 1 | 166 / 210 | 166 / 250 | 210 / 250 | 210 / 250 | 210 / 250 | 210 / 250 | 210 / 250 | - |
| rand | served | 8 | 1834 / 3626 | 1834 / 3626 | 1834 / 3626 | 1874 / 3582 | 1874 / 3582 | 1874 / 3626 | 1874 / 3542 | - |
| rand | served | 32 | 2294 / 40960 | 2294 / 40960 | 2290 / 40960 | 2294 / 40960 | 2294 / 40960 | 2294 / 40960 | 2294 / 40960 | - |
| rand | owner | 1 | 294 / 334 | 290 / 334 | 294 / 334 | 294 / 374 | 334 / 374 | 374 / 458 | 294 / 374 | - |
| rand | owner | 8 | 4794 / 24576 | 4834 / 24576 | 4790 / 24576 | 5002 / 24576 | 4874 / 24576 | 6626 / 40960 | 4834 / 24576 | - |
| rand | owner | 32 | 172032 / 303104 | 172032 / 303104 | 172032 / 303104 | 221184 / 303104 | 204800 / 303104 | 221184 / 319488 | 204800 / 303104 | - |
| rand | batch | 1 | - | - | - | - | - | - | - | 8918 / 10126 |
| rand | batch | 8 | - | - | - | - | - | - | - | 106496 / 155648 |
| rand | batch | 32 | - | - | - | - | - | - | - | 1040384 / 1400832 |
| dense | floor | 1 | 86 / 126 | 126 / 126 | 126 / 126 | 126 / 166 | 126 / 166 | 210 / 210 | 126 / 166 | - |
| dense | floor_shared | 1 | 82 / 126 | 86 / 126 | 86 / 126 | 166 / 210 | 166 / 210 | 166 / 210 | 166 / 210 | - |
| dense | shared | 1 | 86 / 126 | 86 / 126 | 86 / 126 | 166 / 210 | 210 / 210 | 166 / 210 | 166 / 210 | - |
| dense | shared | 8 | 166 / 458 | 166 / 458 | 166 / 418 | 502 / 3710 | 502 / 3750 | 502 / 4710 | 502 / 4002 | - |
| dense | shared | 32 | 250 / 502 | 250 / 502 | 210 / 458 | 874 / 3834 | 918 / 4002 | 874 / 3834 | 874 / 3418 | - |
| dense | served | 1 | 166 / 210 | 166 / 210 | 166 / 210 | 166 / 250 | 210 / 250 | 210 / 210 | 210 / 250 | - |
| dense | served | 8 | 1834 / 3502 | 1834 / 3502 | 1834 / 3582 | 1874 / 3582 | 1874 / 3542 | 1874 / 3542 | 1874 / 3542 | - |
| dense | served | 32 | 3002 / 40960 | 3002 / 40960 | 2958 / 40960 | 3002 / 40960 | 3002 / 40960 | 3002 / 40960 | 3002 / 40960 | - |
| dense | owner | 1 | 294 / 334 | 290 / 334 | 294 / 334 | 294 / 374 | 334 / 374 | 374 / 418 | 294 / 374 | - |
| dense | owner | 8 | 5002 / 24576 | 5002 / 24576 | 4958 / 24576 | 5210 / 24576 | 5002 / 24576 | 6918 / 24576 | 5210 / 24576 | - |
| dense | owner | 32 | 172032 / 286720 | 172032 / 286720 | 172032 / 286720 | 172032 / 303104 | 172032 / 303104 | 172032 / 303104 | 172032 / 286720 | - |
| dense | batch | 1 | - | - | - | - | - | - | - | 9082 / 10294 |
| dense | batch | 8 | - | - | - | - | - | - | - | 106496 / 139264 |
| dense | batch | 32 | - | - | - | - | - | - | - | 1024000 / 2039808 |
| enum | floor | 1 | 126 / 126 | 126 / 126 | 126 / 126 | 126 / 166 | 166 / 166 | - | - | - |
| enum | floor_shared | 1 | 126 / 126 | 126 / 126 | 126 / 126 | 166 / 210 | 166 / 210 | - | - | - |
| enum | shared | 1 | 86 / 126 | 126 / 126 | 86 / 126 | 166 / 210 | 166 / 210 | - | - | - |
| enum | shared | 8 | 166 / 458 | 166 / 458 | 166 / 458 | 458 / 6834 | 502 / 6834 | - | - | - |
| enum | shared | 32 | 210 / 458 | 250 / 458 | 210 / 458 | 666 / 2418 | 666 / 2626 | - | - | - |
| enum | owner | 1 | 294 / 334 | 294 / 334 | 294 / 334 | 294 / 374 | 334 / 374 | - | - | - |
| enum | owner | 8 | 4082 / 24576 | 3958 / 24576 | 4002 / 24576 | 3958 / 24576 | 3958 / 24576 | - | - | - |
| enum | owner | 32 | 172032 / 286720 | 172032 / 286720 | 172032 / 286720 | 172032 / 286720 | 172032 / 286720 | - | - | - |
| enum | batch | 1 | - | - | - | - | - | - | - | 8918 / 9918 |
| enum | batch | 8 | - | - | - | - | - | - | - | 40960 / 73728 |
| enum | batch | 32 | - | - | - | - | - | - | - | 303104 / 2203648 |
| str | floor | 1 | 126 / 166 | 126 / 166 | 126 / 166 | 166 / 210 | 166 / 210 | 210 / 250 | 166 / 210 | - |
| str | floor_shared | 1 | 126 / 166 | 126 / 166 | 126 / 166 | 250 / 294 | 250 / 294 | 250 / 294 | 210 / 250 | - |
| str | shared | 1 | 126 / 166 | 126 / 166 | 126 / 166 | 250 / 294 | 250 / 294 | 250 / 294 | 210 / 250 | - |
| str | shared | 8 | 250 / 626 | 250 / 626 | 250 / 666 | 542 / 3502 | 542 / 3418 | 582 / 3210 | 542 / 2542 | - |
| str | shared | 32 | 294 / 666 | 294 / 666 | 294 / 710 | 834 / 3334 | 834 / 3126 | 834 / 3210 | 750 / 2874 | - |
| str | owner | 1 | 334 / 374 | 294 / 374 | 334 / 374 | 334 / 374 | 334 / 418 | 418 / 502 | 334 / 374 | - |
| str | owner | 8 | 4626 / 24576 | 4666 / 24576 | 4586 / 24576 | 4874 / 24576 | 4790 / 24576 | 6586 / 24576 | 4666 / 24576 | - |
| str | owner | 32 | 122880 / 286720 | 122880 / 286720 | 122880 / 286720 | 122880 / 286720 | 122880 / 286720 | 122880 / 303104 | 122880 / 286720 | - |
| str | batch | 1 | - | - | - | - | - | - | - | 10250 / 11582 |
| str | batch | 8 | - | - | - | - | - | - | - | 122880 / 155648 |
| str | batch | 32 | - | - | - | - | - | - | - | 1040384 / 2203648 |

## Memory (one task builds n keys, then deletes them; RSS)

RSS in MiB from /proc/self/statm: `built` after the build, `drained` right after deleting every key, `settled` after a further 50 ms park; `peak` is VmHWM. bytes/key is (built - base) / n. The lowest over the trials.

| backend | keys | n | collection | bytes/key | vs control | base | built | drained | settled | peak |
|---|---|---|---|---|---|---|---|---|---|---|
| native | seq | 1000000 | Dict | 0 |  | - | - | - | - | - |
| native | seq | 1000000 | shared Dict | 0 |  | - | - | - | - | - |
| native | seq | 1000000 | Set | 0 |  | - | - | - | - | - |
| native | seq | 1000000 | shared Set | 0 |  | - | - | - | - | - |
| native | seq | 20000 | Dict | 0 |  | - | - | - | - | - |
| native | seq | 20000 | shared Dict | 0 |  | - | - | - | - | - |
| native | seq | 20000 | Set | 0 |  | - | - | - | - | - |
| native | seq | 20000 | shared Set | 0 |  | - | - | - | - | - |
| native | rand | 1000000 | Dict | 0 |  | - | - | - | - | - |
| native | rand | 1000000 | shared Dict | 0 |  | - | - | - | - | - |
| native | rand | 1000000 | Set | 0 |  | - | - | - | - | - |
| native | rand | 1000000 | shared Set | 0 |  | - | - | - | - | - |
| native | rand | 20000 | Dict | 0 |  | - | - | - | - | - |
| native | rand | 20000 | shared Dict | 0 |  | - | - | - | - | - |
| native | rand | 20000 | Set | 0 |  | - | - | - | - | - |
| native | rand | 20000 | shared Set | 0 |  | - | - | - | - | - |
| vm | seq | 1000000 | Dict | 0 |  | - | - | - | - | - |
| vm | seq | 1000000 | shared Dict | 0 |  | - | - | - | - | - |
| vm | seq | 1000000 | Set | 0 |  | - | - | - | - | - |
| vm | seq | 1000000 | shared Set | 0 |  | - | - | - | - | - |
| vm | seq | 20000 | Dict | 0 |  | - | - | - | - | - |
| vm | seq | 20000 | shared Dict | 0 |  | - | - | - | - | - |
| vm | seq | 20000 | Set | 0 |  | - | - | - | - | - |
| vm | seq | 20000 | shared Set | 0 |  | - | - | - | - | - |
| vm | rand | 1000000 | Dict | 0 |  | - | - | - | - | - |
| vm | rand | 1000000 | shared Dict | 0 |  | - | - | - | - | - |
| vm | rand | 1000000 | Set | 0 |  | - | - | - | - | - |
| vm | rand | 1000000 | shared Set | 0 |  | - | - | - | - | - |
| vm | rand | 20000 | Dict | 0 |  | - | - | - | - | - |
| vm | rand | 20000 | shared Dict | 0 |  | - | - | - | - | - |
| vm | rand | 20000 | Set | 0 |  | - | - | - | - | - |
| vm | rand | 20000 | shared Set | 0 |  | - | - | - | - | - |

## GC effect (shared Dict readers while churn tasks rewrite it)

Phases: 0 readers alone, 1 readers + churn, 2 readers alone, 3 churn again, 4 readers alone. Read latency is one `d[k]` (ns); `block p99` is the slowest 1% of 1024-read blocks (us), which holds the reader's yields and any reclaim its scheduler runs there. RSS (MiB) is the sampler's last reading in each phase: a limbo that is reclaimed and reused stays flat in phase 3; one that is not climbs again; `-` is a phase the sampler took no sample in (it was stranded behind a task that never yields). yield 0 runs the readers' and churners' loops without a `coop` yield, so their schedulers report no quiescent state while they run. The best trial (lowest RSS at the end).

| backend | churn | yield | churn Mops/s | phase | read Mops/s | p50 | p99 | block p99 (us) | RSS end (MiB) |
|---|---|---|---|---|---|---|---|---|---|
| native | delins | 0 | 6.38 | 0 | 78.90 | 42 | 86 | 73 | - |
| native | delins | 0 | 6.38 | 1 | 40.04 | 82 | 210 | 139 | - |
| native | delins | 0 | 6.38 | 2 | 79.86 | 42 | 86 | 73 | - |
| native | delins | 0 | 6.38 | 3 | 40.73 | 82 | 210 | 139 | - |
| native | delins | 0 | 6.38 | 4 | 79.50 | 42 | 86 | 73 | - |
| native | delins | 1 | 6.40 | 0 | 74.20 | 42 | 86 | 57 | - |
| native | delins | 1 | 6.40 | 1 | 41.75 | 82 | 166 | 139 | - |
| native | delins | 1 | 6.40 | 2 | 74.25 | 42 | 86 | 73 | - |
| native | delins | 1 | 6.40 | 3 | 39.80 | 82 | 210 | 139 | - |
| native | delins | 1 | 6.40 | 4 | 74.70 | 42 | 86 | 73 | - |
| native | replace | 0 | 5.70 | 0 | 79.09 | 42 | 86 | 73 | - |
| native | replace | 0 | 5.70 | 1 | 41.35 | 82 | 210 | 139 | - |
| native | replace | 0 | 5.70 | 2 | 81.36 | 42 | 86 | 73 | - |
| native | replace | 0 | 5.70 | 3 | 40.87 | 82 | 210 | 139 | - |
| native | replace | 0 | 5.70 | 4 | 81.52 | 42 | 86 | 73 | - |
| native | replace | 1 | 5.64 | 0 | 70.20 | 42 | 86 | 90 | - |
| native | replace | 1 | 5.64 | 1 | 41.50 | 82 | 210 | 139 | - |
| native | replace | 1 | 5.64 | 2 | 73.65 | 42 | 86 | 73 | - |
| native | replace | 1 | 5.64 | 3 | 40.88 | 82 | 210 | 139 | - |
| native | replace | 1 | 5.64 | 4 | 74.10 | 42 | 86 | 73 | - |
| vm | delins | 0 | 5.58 | 0 | 14.30 | 86 | 166 | 335 | - |
| vm | delins | 0 | 5.58 | 1 | 12.28 | 166 | 250 | 385 | - |
| vm | delins | 0 | 5.58 | 2 | 14.38 | 86 | 166 | 352 | - |
| vm | delins | 0 | 5.58 | 3 | 12.28 | 166 | 250 | 385 | - |
| vm | delins | 0 | 5.58 | 4 | 14.18 | 86 | 166 | 352 | - |
| vm | delins | 1 | 5.54 | 0 | 13.81 | 126 | 166 | 352 | - |
| vm | delins | 1 | 5.54 | 1 | 12.29 | 166 | 250 | 368 | - |
| vm | delins | 1 | 5.54 | 2 | 14.26 | 86 | 166 | 352 | - |
| vm | delins | 1 | 5.54 | 3 | 12.23 | 166 | 250 | 385 | - |
| vm | delins | 1 | 5.54 | 4 | 14.22 | 86 | 166 | 352 | - |
| vm | replace | 0 | 4.40 | 0 | 14.32 | 86 | 166 | 352 | - |
| vm | replace | 0 | 4.40 | 1 | 12.00 | 166 | 250 | 401 | - |
| vm | replace | 0 | 4.40 | 2 | 14.18 | 126 | 166 | 352 | - |
| vm | replace | 0 | 4.40 | 3 | 11.96 | 166 | 250 | 385 | - |
| vm | replace | 0 | 4.40 | 4 | 14.40 | 86 | 166 | 352 | - |
| vm | replace | 1 | 4.23 | 0 | 14.35 | 86 | 126 | 335 | - |
| vm | replace | 1 | 4.23 | 1 | 11.91 | 166 | 250 | 401 | - |
| vm | replace | 1 | 4.23 | 2 | 14.41 | 86 | 166 | 352 | - |
| vm | replace | 1 | 4.23 | 3 | 11.57 | 166 | 458 | 630 | - |
| vm | replace | 1 | 4.23 | 4 | 14.35 | 86 | 166 | 352 | - |

## Transaction blocks (bench_txn.velo)

W = S tasks. `hot`: every block reads 8 of 16 hot keys and increments the other 8; Mblocks/s for the blocks, the owner task running each block on its Dict (one round trip per block) and the batching owner (B=64 blocks per request). `fair` / `long`: one task runs 64-read or 10^4-read blocks among W-1 one-read-one-write ones; Mblocks/s for all of them and the wide task's own µs per block.

| backend | S | blocks | owner | batch (B=64) |
|---|---|---|---|---|
| native | 2 | 1.29 | 2.14 | 14.22 |
| native | 8 | 0.72 | 0.93 | 12.91 |
| native | 32 | 0.81 | 0.20 | 8.43 |
| vm | 2 | 0.69 | 0.45 | 1.20 |
| vm | 8 | 0.42 | 0.74 | 1.21 |
| vm | 32 | 0.42 | 0.16 | 1.21 |

| backend | shape | S | all blocks | wide µs/block |
|---|---|---|---|---|
| native | fair | 2 | 3.29 | 3.1 |
| native | fair | 8 | 2.15 | 10.8 |
| native | fair | 32 | 2.90 | 135.5 |
| native | long | 2 | 0.28 | 60.9 |
| native | long | 8 | 0.92 | 122.3 |
| native | long | 32 | 1.99 | 249.0 |
| vm | fair | 2 | 2.01 | 7.0 |
| vm | fair | 8 | 1.88 | 11.0 |
| vm | fair | 32 | 1.85 | 212.9 |
| vm | long | 2 | 0.06 | 263.1 |
| vm | long | 8 | 0.33 | 338.3 |
| vm | long | 32 | 0.96 | 512.6 |

## SmallBank (bench_smallbank.velo)

T = S terminals running the OLTP-Bench mix (15% each, SendPayment 25%) on one `shared Dict[int, int]`, 1000 customers, 90% of the picks on the first 10. Committed transactions per second for each type (k/s, best of the trials) over the phase's wall time, so the columns follow the mix; `rolled back` (first trial) is the share of the issued transactions that rolled back (TransactSavings below zero, SendPayment short of funds). The program checks money conservation, the write-check rule and the balance snapshot exactly and exits 1 on a violation; how often a body re-ran is not visible to a velo program.

| backend | T | balance | deposit checking | transact savings | amalgamate | write check | send payment | total | rolled back |
|---|---|---|---|---|---|---|---|---|---|
| native | 1 | 460 | 461 | 277 | 461 | 462 | 317 | 2441 | 21% |
| native | 8 | 285 | 285 | 168 | 284 | 285 | 165 | 1475 | 22% |
| native | 16 | 267 | 266 | 156 | 265 | 266 | 155 | 1378 | 22% |
| vm | 1 | 82 | 81 | 51 | 82 | 83 | 65 | 447 | 19% |
| vm | 8 | 219 | 217 | 132 | 220 | 218 | 160 | 1170 | 20% |
| vm | 16 | 138 | 141 | 84 | 139 | 140 | 100 | 745 | 20% |
```

## bench_sodium

```
# sodium benchmark (report)

| Field | Value |
|---|---|
| Timestamp (UTC) | 2026-12-19T05:29:42Z |
| Timestamp (local) | 2026-12-19 07:29:42 +0200 |
| Velo version | 0.1.5 |
| CPU | Apple M6 (12 cores / 12 threads) |
| Cache | L1d 128 KiB / L2 20480 KiB / L3 n/a (sysctl reports no L3 cache) |
| Memory | 16.0 GB |
| OS | macOS 27.0 (26A425) (kernel 27.0.0) |
| Compiler | Apple clang version 21.0.0 (clang-2100.4.1.1) |
| libc | libSystem (macOS 27.0) (dynamic) |
| Git hash | 3f46a6901 (clean) |
| Git hash (full) | 3f46a69016dc954c1295575ecc1c41a53043b056 |
| Build type | Release |
| VELO_TENSOR_ACCEL | ON |
| VELO_HAVE_CBLAS | 1 |
| VELO_EXTERN (FFI) | ON |
| VELO_HAVE_SQLITE3 | 1 |
| CPU affinity | off |
| Load average (1/5/15m) | 9.61 5.73 3.39 |

Each row is one run of one operation's loop: its wall time alone
(process start excluded), the rate, and the process's peak
resident size. x25519: client sessions (one X25519 and one
BLAKE2b each); argon2: Argon2id derivations, 2 passes over 64 MiB;
aead: XChaCha20-Poly1305 over 64 KiB chunks, as MB/s.

| Contender | Operation | n | Trial | s | Rate | Peak MB |
|---|---|---|---|---|---|---|
| velo-native | x25519 | 4000 | 1 | 0.109 | 36697.2 /s | - |
| velo-vm | x25519 | 4000 | 1 | 0.087 | 45977.0 /s | - |
| py-pynacl | x25519 | | | skipped | | |
| velo-native | argon2 | 10 | 1 | 0.350 | 28.6 /s | - |
| velo-vm | argon2 | 10 | 1 | 0.349 | 28.7 /s | - |
| py-pynacl | argon2 | | | skipped | | |
| velo-native | aead | 4096 | 1 | 0.315 | 812.7 MB/s | - |
| velo-vm | aead | 4096 | 1 | 0.309 | 828.5 MB/s | - |
| py-pynacl | aead | | | skipped | | |
```

## bench_task_park

```
park/wake cycles : 200000
total            : 0.0072 s
per cycle        : 36.2 ns
```

## How to reproduce

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build build-rel -j8
tools/bench_report.sh --build-dir build-rel --out /var/tmp/velo-scratch/rel015-macf3-out/macos
```

Every bench binary above was run under `tools/memcap.sh`'s cage (8 GiB / 600s by default -- VELO_BENCH_REPORT_MEM_KB / VELO_BENCH_REPORT_TIMEOUT_S override it), matching this repo's "cage anything that runs generated or known-broken code" rule (bench_lang_eval compiles AND runs ~23 embedded domain.velo programs, both interpreted and natively-compiled).
