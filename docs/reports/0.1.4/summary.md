<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.4 benchmark summary: Linux, Windows, macOS

Written by `tools/bench_summary.py` from [Linux](linux/report.md), [Windows](windows/report.md), [macOS](macos/report.md). A cell is its platform report's line from the first number on, as printed (whitespace runs collapsed), next to the line's words up to that number; `-` means the platform printed no such line. Nothing is computed, converted or rounded: read a number in its report for its context. Rows pair by text, so a line whose words differ between the platforms (a different sweep size, say) is a row of its own.

UNLIKE RUNS (the platforms differ in how the benches ran; read a small difference as the setup, not the code):

- Bench CPUs: Linux unpinned; Windows unpinned; macOS unpinned (macOS: foreground role, macos_qos)
- Build type: Linux Release; Windows Release (multi-config); macOS Release

## Environment

| Field | Linux | Windows | macOS |
|---|---|---|---|
| Timestamp (UTC) | `2026-12-02T05:04:31Z` | `2026-12-02T05:35:59Z` | `2026-12-02T05:39:35Z` |
| Timestamp (local) | `2026-12-02 07:04:31 +0200` | `2026-12-02 07:35:59 +0200` | `2026-12-02 07:39:35 +0200` |
| Velo version | `0.1.4` | `0.1.4` | `0.1.4` |
| CPU | `AMD Ryzen 9 9950X 16-Core Processor (16 cores / 32 threads)` | `11th Gen Intel(R) Core(TM) i7-11700 @ 2.50GHz (8 cores / 16 threads)` | `Apple M6 (12 cores / 12 threads)` |
| Cache | `L1d 768 KiB (16 instances) / L2 16 MiB (16 instances) / L3 64 MiB (2 instances)` | `L1d 384 KiB (8 instances) / L2 4096 KiB (8 instances) / L3 16384 KiB (1 instance)` | `L1d 128 KiB / L2 20480 KiB / L3 n/a (sysctl reports no L3 cache)` |
| Memory | `30.0 GB` | `15.6 GB` | `16.0 GB` |
| OS | `Ubuntu 26.04.1 LTS (kernel 7.0.0-38-generic)` | `Microsoft Windows 11 Home (build 26300, 10.0.26300)` | `macOS 27.0 (26A425) (kernel 27.0.0)` |
| Compiler | `cc (Ubuntu 15.2.0-16ubuntu1) 15.2.0` | `MSVC 19.52.37029.0` | `Apple clang version 21.0.0 (clang-2100.4.1.1)` |
| libc | `ldd (Ubuntu GLIBC 2.43-2ubuntu2.7) 2.43 (dynamic)` | `Universal CRT (MSVC runtime, dynamic)` | `libSystem (macOS 27.0) (dynamic)` |
| Git hash | `1ce017285 (clean)` | `1ce017285 (clean)` | `1ce017285 (clean)` |
| Git hash (full) | `1ce01728504ff0885ea5e69a0c835b5d327a45fc` | `1ce01728504ff0885ea5e69a0c835b5d327a45fc` | `1ce01728504ff0885ea5e69a0c835b5d327a45fc` |
| Build type | `Release` | `Release (multi-config)` | `Release` |
| VELO_TENSOR_ACCEL | `ON` | `ON` | `ON` |
| VELO_HAVE_CBLAS | `1` | `1` | `1` |
| VELO_EXTERN (FFI) | `ON` | `ON` | `ON` |
| VELO_HAVE_SQLITE3 | `1` | `1` | `1` |
| CPU affinity | `off` | `off` | `off` |
| Load average (1/5/15m) | `0.69 2.29 4.75` | `1.60 (Windows: busy share x 16 threads, one sample; no load average)` | `1.99 3.85 4.29` |
| Native C |  | `cl /O2 /std:c11 (C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` |  |
| Bench CPUs | `unpinned` | `unpinned` | `unpinned (macOS: foreground role, macos_qos)` |

## bench_lang_eval

The language: VM and native C per program, engine phases, process start, daemon mode, HTTP and HTTPS.

Source: [Linux](linux/report.md) line 73; [Windows](windows/report.md) line 73; [macOS](macos/report.md) line 73.

| Row | Linux | Windows | macOS | Notes |
|---|---|---|---|---|
| **`domain.velo backend benchmark: bytecode VM vs native C`** | |  |  |  |
| `bench method:` | `2 (docs/bench-method.md)` | `2 (docs/bench-method.md)` | `2 (docs/bench-method.md)` |  |
| `steady state: >=` | `200 ms per row and backend in 10 batches, 50 ms warm-up; median / min per run, cv = stddev/mean` | `200 ms per row and backend in 10 batches, 50 ms warm-up; median / min per run, cv = stddev/mean` | `200 ms per row and backend in 10 batches, 50 ms warm-up; median / min per run, cv = stddev/mean` |  |
| **`---- engine phases (single core, 64 engine lives after 24622 warm-up) ----`** | |  |  |  |
| (heading as printed) | `---- engine phases (single core, 64 engine lives after 24622 warm-up) ----` | `---- engine phases (single core, 64 engine lives after 286 warm-up) ----` | `---- engine phases (single core, 64 engine lives after 9120 warm-up) ----` |  |
| `boot: scheduler create median` | `0.42 us min 0.40 us` | `131.35 us min 127.20 us` | `1.54 us min 1.54 us` |  |
| `boot: cluster boot + worker attach median` | `0.09 us min 0.08 us` | `0.70 us min 0.60 us` | `0.08 us min 0.04 us` |  |
| `run: queue + run one trivial task median` | `0.14 us min 0.14 us` | `0.80 us min 0.70 us` | `0.08 us min 0.04 us` |  |
| `shutdown: settle + cluster join median` | `0.08 us min 0.08 us` | `0.30 us min 0.30 us` | `0.08 us min 0.04 us` |  |
| `shutdown: scheduler destroy median` | `0.47 us min 0.45 us` | `20.30 us min 20.10 us` | `0.58 us min 0.54 us` |  |
| `boot + shutdown (no run) median` | `1.05 us min 1.03 us` | `152.70 us min 148.30 us` | `2.29 us min 2.25 us` |  |
| **`---- daemon mode: n/a (no daemon on Windows) ----`** | |  |  | not on Linux, macOS |
| **`primitives (each on its own):`** | |  |  | not on Windows |
| `wakeup pipe create + close median` | `0.73 us min 0.71 us` | - | `1.50 us min 1.46 us` | not on Windows |
| `thread spawn + join median` | `13.58 us min 12.89 us` | - | `9.21 us min 7.29 us` | not on Windows |
| `map + first touch + unmap` | `256 KiB median 24.35 us min 24.13 us` | - | `256 KiB median 7.23 us min 6.92 us` | not on Windows |
| **`---- process start (this harness = the VM's process; 10 spawns) ----`** | |  |  | not on Windows |
| `start: exec to main median` | `1645.23 us min 1329.67 us` | - | `2642.06 us min 2579.88 us` | not on Windows |
| `exit: main to the parent's waitpid median` | `107.49 us min 101.14 us` | - | `196.94 us min 187.54 us` | not on Windows |
| **`---- daemon mode (velo --serve; whole requests, 20 each, after 3 discarded) ----`** | |  |  | not on Windows |
| `trivial: velo prog.velo (a process) median` | `2940.7 us min 2646.1 us` | - | `3433.8 us min 3398.5 us` | not on Windows |
| `trivial: velo --attach (a client process) median` | `2092.5 us min 2024.9 us` | - | `3385.7 us min 3361.9 us` | not on Windows |
| `trivial: veloattach (the small client) median` | `773.3 us min 748.1 us` | - | `2306.2 us min 1674.0 us` | not on Windows |
| `trivial: client half, cache warm median` | `540.2 us min 530.0 us` | - | `553.5 us min 501.4 us` | not on Windows |
| `trivial: client half, uncached median` | `1553.1 us min 1514.1 us` | - | `1100.9 us min 896.7 us` | not on Windows |
| `stdlib imports: velo prog.velo (a process) median` | `102800.2 us min 99728.6 us` | - | `67318.4 us min 67007.6 us` | not on Windows |
| `stdlib imports: velo --attach (a client process) median` | `5931.2 us min 5719.7 us` | - | `5046.9 us min 5005.1 us` | not on Windows |
| `stdlib imports: veloattach (the small client) median` | `4978.6 us min 4694.2 us` | - | `2896.3 us min 2817.6 us` | not on Windows |
| `stdlib imports: client half, cache warm median` | `4896.9 us min 4251.2 us` | - | `2023.2 us min 1972.4 us` | not on Windows |
| `stdlib imports: client half, uncached median` | `96690.2 us min 93429.6 us` | - | `64565.1 us min 64173.2 us` | not on Windows |
| **`1. straight-line arithmetic (2000 statements/run, no loop/call)`** | |  |  |  |
| `bytecode VM : median` | `12.28 us/run min 12.27 us/run cv 0.2% (K=2074 x 10) 162807140 stmts/s` | `19.62 us/run min 18.80 us/run cv 1.7% (K=1127 x 10) 101924538 stmts/s` | `10.16 us/run min 10.14 us/run cv 0.3% (K=2432 x 10) 196801900 stmts/s` |  |
| `(first check` | `2008.7 us; best of 7: check 1670.3 us, bytecode compile 612.9 us)` | `12154.2 us; best of 7: check 3300.2 us, bytecode compile 1257.0 us)` | `1564.3 us; best of 7: check 897.5 us, bytecode compile 435.0 us)` |  |
| `native C : median` | `0.00 us/run min 0.00 us/run cv 0.1% (K=10000000 x 10) [K at its cap: the C compiler folded the work away]` | `0.00 us/run min 0.00 us/run cv 1.6% (K=10000000 x 10) [K at its cap: the C compiler folded the work away]` | `0.00 us/run min 0.00 us/run cv 0.2% (K=10000000 x 10) [K at its cap: the C compiler folded the work away]` |  |
| `(process: start` | `338.5 us, exit 54.9 us; compile+link 108 ms, -O2, /usr/bin/cc)` | `12506.7 us, exit 3716.2 us; compile+link 750 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2493.6 us, exit 194.2 us; compile+link 88 ms, -O2, /usr/bin/cc)` |  |
| **`C speedup : n/a (work folded away)`** | |  |  |  |
| **`2. compute (nested loop L=100 => 10000 iters/run, sq() call each)`** | |  |  |  |
| `bytecode VM : median` | `447.32 us/run min 443.14 us/run cv 0.4% (K=55 x 10) 22355238 iters/s` | `853.02 us/run min 851.13 us/run cv 0.1% (K=40 x 10) 11723020 iters/s` | `384.22 us/run min 382.33 us/run cv 1.2% (K=61 x 10) 26026874 iters/s` |  |
| `(first check` | `369.8 us; best of 7: check 162.3 us, bytecode compile 79.4 us)` | `2643.0 us; best of 7: check 1225.0 us, bytecode compile 771.0 us)` | `249.7 us; best of 7: check 94.6 us, bytecode compile 64.4 us)` |  |
| `native C : median` | `9.78 us/run min 9.77 us/run cv 0.2% (K=3924 x 10) 1022877054 iters/s` | `12.05 us/run min 12.02 us/run cv 0.6% (K=2564 x 10) 829961477 iters/s` | `5.71 us/run min 5.61 us/run cv 3.2% (K=1745 x 10) 1751704014 iters/s` |  |
| `(process: start` | `301.6 us, exit 55.7 us; compile+link 128 ms, -O2, /usr/bin/cc)` | `8229.5 us, exit 1885.8 us; compile+link 476 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2516.9 us, exit 201.9 us; compile+link 91 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `45.76x vs VM (medians)` | `70.80x vs VM (medians)` | `67.30x vs VM (medians)` |  |
| **`3. run rate (trivial task: return 1) -- per-run floor, one engine life per run`** | |  |  |  |
| `VM floor : median` | `2.28 us/run min 2.26 us/run cv 0.8% (K=10000 x 10)` | `151.71 us/run min 151.24 us/run cv 0.3% (K=144 x 10)` | `3.03 us/run min 3.03 us/run cv 0.2% (K=7820 x 10)` |  |
| `(first check` | `272.9 us; best of 7: check 41.4 us, bytecode compile 34.3 us)` | `490.8 us; best of 7: check 135.4 us, bytecode compile 112.9 us)` | `147.3 us; best of 7: check 24.3 us, bytecode compile 19.8 us)` |  |
| `native floor: median` | `1.96 us/run min 1.95 us/run cv 0.3% (K=11570 x 10)` | `161.77 us/run min 160.76 us/run cv 0.3% (K=153 x 10)` | `2.78 us/run min 2.78 us/run cv 0.3% (K=3423 x 10)` |  |
| `(process: start` | `330.2 us, exit 66.3 us; compile+link 82 ms, -O2, /usr/bin/cc)` | `4174.4 us, exit 1156.8 us; compile+link 300 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2467.8 us, exit 200.4 us; compile+link 75 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `1.17x vs VM (medians)` | `0.94x vs VM (medians)` | `1.09x vs VM (medians)` |  |
| **`4. spawn/join (8 children/run; cooperative, single core)`** | |  |  |  |
| `bytecode VM : median` | `2.84 us/run min 2.83 us/run cv 0.5% (K=9992 x 10) 2814477 completions/s` | `13.66 us/run min 13.29 us/run cv 2.2% (K=776 x 10) 585495 completions/s` | `2.25 us/run min 2.25 us/run cv 0.1% (K=15748 x 10) 3558208 completions/s` |  |
| `(first check` | `328.6 us; best of 7: check 75.0 us, bytecode compile 40.5 us)` | `615.9 us; best of 7: check 171.5 us, bytecode compile 137.4 us)` | `173.8 us; best of 7: check 40.0 us, bytecode compile 25.7 us)` |  |
| `native C : median` | `1.74 us/run min 1.74 us/run cv 1.9% (K=20000 x 10) 4585055 completions/s` | `3.64 us/run min 3.42 us/run cv 4.3% (K=6690 x 10) 2199659 completions/s` | `0.79 us/run min 0.77 us/run cv 1.5% (K=14888 x 10) 10129403 completions/s` |  |
| `(process: start` | `345.7 us, exit 57.4 us; compile+link 178 ms, -O2, /usr/bin/cc)` | `12002.6 us, exit 3771.5 us; compile+link 473 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2498.4 us, exit 200.5 us; compile+link 104 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `1.63x vs VM (medians)` | `3.76x vs VM (medians)` | `2.85x vs VM (medians)` |  |
| **`5. ackermann ack(3,5) (recursion + if)`** | |  |  |  |
| `bytecode VM : median` | `962.26 us/run min 961.09 us/run cv 0.3% (K=25 x 10)` | `1927.66 us/run min 1921.03 us/run cv 0.2% (K=16 x 10)` | `950.46 us/run min 891.31 us/run cv 4.3% (K=27 x 10)` |  |
| `(first check` | `331.3 us; best of 7: check 85.0 us, bytecode compile 45.1 us)` | `1697.0 us; best of 7: check 452.6 us, bytecode compile 287.1 us)` | `209.9 us; best of 7: check 42.9 us, bytecode compile 26.8 us)` |  |
| `native C : median` | `34.48 us/run min 34.40 us/run cv 0.4% (K=605 x 10)` | `59.68 us/run min 59.25 us/run cv 0.4% (K=438 x 10)` | `91.86 us/run min 91.80 us/run cv 0.0% (K=160 x 10)` |  |
| `(process: start` | `322.1 us, exit 68.5 us; compile+link 106 ms, -O2, /usr/bin/cc)` | `10746.4 us, exit 2928.3 us; compile+link 383 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2471.7 us, exit 186.1 us; compile+link 78 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `27.91x vs VM (medians)` | `32.30x vs VM (medians)` | `10.35x vs VM (medians)` |  |
| **`6. bubblesort (mutable list, n=120)`** | |  |  |  |
| `bytecode VM : median` | `509.43 us/run min 508.31 us/run cv 0.1% (K=45 x 10)` | `1239.13 us/run min 1237.11 us/run cv 0.5% (K=24 x 10)` | `423.07 us/run min 416.19 us/run cv 1.3% (K=53 x 10)` |  |
| `(first check` | `275.8 us; best of 7: check 71.3 us, bytecode compile 52.8 us)` | `1120.5 us; best of 7: check 644.6 us, bytecode compile 453.1 us)` | `190.8 us; best of 7: check 36.2 us, bytecode compile 44.9 us)` |  |
| `native C : median` | `2.97 us/run min 2.96 us/run cv 0.5% (K=8108 x 10)` | `29.63 us/run min 29.52 us/run cv 0.3% (K=938 x 10)` | `8.08 us/run min 7.69 us/run cv 2.7% (K=1214 x 10)` |  |
| `(process: start` | `193.2 us, exit 36.4 us; compile+link 145 ms, -O2, /usr/bin/cc)` | `11218.1 us, exit 3572.3 us; compile+link 506 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2505.9 us, exit 199.1 us; compile+link 97 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `171.67x vs VM (medians)` | `41.81x vs VM (medians)` | `52.34x vs VM (medians)` |  |
| **`7. mandelbrot (float kernel, 48x32)`** | |  |  |  |
| `bytecode VM : median` | `1493.79 us/run min 1490.09 us/run cv 0.2% (K=16 x 10)` | `3057.26 us/run min 3028.79 us/run cv 4.7% (K=8 x 10)` | `1379.44 us/run min 1355.27 us/run cv 1.0% (K=17 x 10)` |  |
| `(first check` | `304.2 us; best of 7: check 62.9 us, bytecode compile 46.8 us)` | `1184.3 us; best of 7: check 258.8 us, bytecode compile 221.0 us)` | `179.0 us; best of 7: check 36.8 us, bytecode compile 40.6 us)` |  |
| `native C : median` | `37.75 us/run min 37.63 us/run cv 0.3% (K=599 x 10)` | `71.83 us/run min 71.75 us/run cv 0.1% (K=334 x 10)` | `22.59 us/run min 22.58 us/run cv 0.1% (K=728 x 10)` |  |
| `(process: start` | `274.5 us, exit 56.3 us; compile+link 106 ms, -O2, /usr/bin/cc)` | `8492.5 us, exit 3033.2 us; compile+link 427 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2432.3 us, exit 197.1 us; compile+link 81 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `39.58x vs VM (medians)` | `42.56x vs VM (medians)` | `61.06x vs VM (medians)` |  |
| **`8. n-queens (recursion + list mutation, n=9)`** | |  |  |  |
| `bytecode VM : median` | `12514.95 us/run min 12495.03 us/run cv 2.1% (K=2 x 10)` | `24349.80 us/run min 24298.50 us/run cv 1.6% (K=1 x 10)` | `13272.17 us/run min 13201.67 us/run cv 0.3% (K=2 x 10)` |  |
| `(first check` | `359.9 us; best of 7: check 86.7 us, bytecode compile 60.2 us)` | `1313.6 us; best of 7: check 529.6 us, bytecode compile 388.3 us)` | `205.3 us; best of 7: check 41.5 us, bytecode compile 43.1 us)` |  |
| `native C : median` | `535.18 us/run min 533.47 us/run cv 0.2% (K=52 x 10)` | `953.53 us/run min 951.46 us/run cv 0.8% (K=38 x 10)` | `295.15 us/run min 230.56 us/run cv 13.1% (K=46 x 10)` |  |
| `(process: start` | `246.1 us, exit 47.0 us; compile+link 146 ms, -O2, /usr/bin/cc)` | `9903.0 us, exit 2814.1 us; compile+link 506 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2519.6 us, exit 192.4 us; compile+link 100 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `23.38x vs VM (medians)` | `25.54x vs VM (medians)` | `44.97x vs VM (medians)` |  |
| **`9. binary trees (struct alloc, depth 13)`** | |  |  |  |
| `bytecode VM : median` | `959.64 us/run min 951.41 us/run cv 0.7% (K=24 x 10)` | `1929.13 us/run min 1892.35 us/run cv 1.0% (K=10 x 10)` | `884.85 us/run min 860.10 us/run cv 2.5% (K=24 x 10)` |  |
| `(first check` | `369.5 us; best of 7: check 70.6 us, bytecode compile 45.2 us)` | `1868.6 us; best of 7: check 179.1 us, bytecode compile 136.9 us)` | `184.9 us; best of 7: check 35.4 us, bytecode compile 30.3 us)` |  |
| `native C : median` | `26.70 us/run min 26.66 us/run cv 0.2% (K=970 x 10)` | `100.08 us/run min 99.76 us/run cv 0.3% (K=310 x 10)` | `37.26 us/run min 36.35 us/run cv 5.3% (K=460 x 10)` |  |
| `(process: start` | `330.3 us, exit 69.5 us; compile+link 128 ms, -O2, /usr/bin/cc)` | `10186.2 us, exit 2866.8 us; compile+link 439 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2493.5 us, exit 196.2 us; compile+link 93 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `35.94x vs VM (medians)` | `19.28x vs VM (medians)` | `23.75x vs VM (medians)` |  |
| **`10. comprehensions (list/set/dict comp over range(300))`** | |  |  |  |
| `bytecode VM : median` | `33.07 us/run min 33.01 us/run cv 0.1% (K=768 x 10)` | `59.34 us/run min 59.24 us/run cv 0.3% (K=392 x 10)` | `24.81 us/run min 24.62 us/run cv 0.4% (K=1009 x 10)` |  |
| `(first check` | `291.0 us; best of 7: check 64.8 us, bytecode compile 45.6 us)` | `1139.4 us; best of 7: check 170.9 us, bytecode compile 150.2 us)` | `178.8 us; best of 7: check 34.2 us, bytecode compile 32.1 us)` |  |
| `native C : median` | `3.74 us/run min 3.73 us/run cv 0.3% (K=6703 x 10)` | `6.53 us/run min 6.46 us/run cv 0.6% (K=5872 x 10)` | `3.01 us/run min 2.99 us/run cv 0.7% (K=4612 x 10)` |  |
| `(process: start` | `349.5 us, exit 70.7 us; compile+link 196 ms, -O2, /usr/bin/cc)` | `4979.1 us, exit 1431.2 us; compile+link 501 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2490.3 us, exit 204.1 us; compile+link 109 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `8.83x vs VM (medians)` | `9.09x vs VM (medians)` | `8.24x vs VM (medians)` |  |
| **`11. list ops (append/index read+write/len, n=3000)`** | |  |  |  |
| `bytecode VM : median` | `389.63 us/run min 388.72 us/run cv 0.3% (K=57 x 10)` | `794.22 us/run min 790.09 us/run cv 0.3% (K=21 x 10)` | `296.56 us/run min 293.45 us/run cv 0.6% (K=72 x 10)` |  |
| `(first check` | `363.9 us; best of 7: check 66.3 us, bytecode compile 47.2 us)` | `605.0 us; best of 7: check 165.7 us, bytecode compile 153.7 us)` | `181.3 us; best of 7: check 30.1 us, bytecode compile 31.1 us)` |  |
| `native C : median` | `2.75 us/run min 2.75 us/run cv 0.1% (K=9754 x 10)` | `14.81 us/run min 14.76 us/run cv 0.5% (K=1660 x 10)` | `4.59 us/run min 4.59 us/run cv 0.1% (K=3474 x 10)` |  |
| `(process: start` | `385.0 us, exit 73.7 us; compile+link 142 ms, -O2, /usr/bin/cc)` | `13280.1 us, exit 4244.6 us; compile+link 525 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2426.1 us, exit 195.0 us; compile+link 97 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `141.47x vs VM (medians)` | `53.64x vs VM (medians)` | `64.63x vs VM (medians)` |  |
| **`12. dict ops (insert + lookup, n=400, hashed)`** | |  |  |  |
| `bytecode VM : median` | `33.53 us/run min 33.35 us/run cv 2.4% (K=729 x 10)` | `72.31 us/run min 72.00 us/run cv 0.4% (K=73 x 10)` | `29.24 us/run min 28.78 us/run cv 1.2% (K=885 x 10)` |  |
| `(first check` | `407.5 us; best of 7: check 59.1 us, bytecode compile 41.8 us)` | `1984.2 us; best of 7: check 197.4 us, bytecode compile 176.6 us)` | `168.1 us; best of 7: check 30.3 us, bytecode compile 28.7 us)` |  |
| `native C : median` | `4.36 us/run min 4.34 us/run cv 0.8% (K=6014 x 10)` | `7.73 us/run min 7.62 us/run cv 1.4% (K=4726 x 10)` | `2.91 us/run min 2.90 us/run cv 0.2% (K=3000 x 10)` |  |
| `(process: start` | `241.5 us, exit 43.8 us; compile+link 173 ms, -O2, /usr/bin/cc)` | `5592.8 us, exit 1619.0 us; compile+link 511 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2454.3 us, exit 196.4 us; compile+link 112 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `7.69x vs VM (medians)` | `9.36x vs VM (medians)` | `10.03x vs VM (medians)` |  |
| **`13. set ops (add + in, n=400, hashed)`** | |  |  |  |
| `bytecode VM : median` | `47.15 us/run min 47.07 us/run cv 0.1% (K=537 x 10)` | `88.81 us/run min 88.60 us/run cv 0.2% (K=265 x 10)` | `33.90 us/run min 33.69 us/run cv 0.5% (K=742 x 10)` |  |
| `(first check` | `287.8 us; best of 7: check 57.0 us, bytecode compile 44.9 us)` | `559.1 us; best of 7: check 169.6 us, bytecode compile 142.7 us)` | `175.7 us; best of 7: check 31.3 us, bytecode compile 30.3 us)` |  |
| `native C : median` | `2.95 us/run min 2.94 us/run cv 0.7% (K=8172 x 10)` | `7.53 us/run min 7.44 us/run cv 0.6% (K=4730 x 10)` | `3.30 us/run min 3.25 us/run cv 0.6% (K=5196 x 10)` |  |
| `(process: start` | `284.6 us, exit 61.3 us; compile+link 168 ms, -O2, /usr/bin/cc)` | `5111.2 us, exit 1423.0 us; compile+link 441 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2486.2 us, exit 194.8 us; compile+link 105 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `15.97x vs VM (medians)` | `11.79x vs VM (medians)` | `10.28x vs VM (medians)` |  |
| **`14. pattern matching (sum dispatch + literal/or/guard, 2000x)`** | |  |  |  |
| `bytecode VM : median` | `429.09 us/run min 428.24 us/run cv 0.2% (K=54 x 10)` | `919.86 us/run min 914.87 us/run cv 0.6% (K=19 x 10)` | `361.52 us/run min 356.14 us/run cv 0.8% (K=65 x 10)` |  |
| `(first check` | `300.7 us; best of 7: check 79.1 us, bytecode compile 56.7 us)` | `617.3 us; best of 7: check 198.1 us, bytecode compile 199.7 us)` | `205.3 us; best of 7: check 38.0 us, bytecode compile 35.6 us)` |  |
| `native C : median` | `7.02 us/run min 7.01 us/run cv 1.0% (K=2898 x 10)` | `17.11 us/run min 16.98 us/run cv 0.6% (K=1381 x 10)` | `8.93 us/run min 8.71 us/run cv 1.4% (K=1654 x 10)` |  |
| `(process: start` | `322.9 us, exit 62.0 us; compile+link 135 ms, -O2, /usr/bin/cc)` | `13196.8 us, exit 3582.2 us; compile+link 453 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2485.5 us, exit 199.9 us; compile+link 96 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `61.11x vs VM (medians)` | `53.77x vs VM (medians)` | `40.48x vs VM (medians)` |  |
| **`15. channels (producer/consumer, 500 send/recv)`** | |  |  |  |
| `bytecode VM : median` | `34.46 us/run min 34.41 us/run cv 0.1% (K=738 x 10) 14508054 send/recv/s` | `68.90 us/run min 68.76 us/run cv 0.2% (K=512 x 10) 7257079 send/recv/s` | `29.17 us/run min 28.79 us/run cv 1.0% (K=850 x 10) 17143736 send/recv/s` |  |
| `(first check` | `375.3 us; best of 7: check 72.7 us, bytecode compile 55.5 us)` | `2444.3 us; best of 7: check 720.8 us, bytecode compile 699.3 us)` | `192.2 us; best of 7: check 37.5 us, bytecode compile 36.8 us)` |  |
| `native C : median` | `6.33 us/run min 6.32 us/run cv 0.2% (K=3737 x 10) 78965240 send/recv/s` | `10.41 us/run min 10.32 us/run cv 0.8% (K=2051 x 10) 48043925 send/recv/s` | `4.28 us/run min 4.27 us/run cv 0.7% (K=3620 x 10) 116929470 send/recv/s` |  |
| `(process: start` | `325.4 us, exit 68.3 us; compile+link 207 ms, -O2, /usr/bin/cc)` | `12902.7 us, exit 4321.0 us; compile+link 494 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2437.0 us, exit 206.3 us; compile+link 109 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `5.44x vs VM (medians)` | `6.62x vs VM (medians)` | `6.82x vs VM (medians)` |  |
| **`16. strings (concat/str/len/startswith/upper, 500x)`** | |  |  |  |
| `bytecode VM : median` | `89.82 us/run min 89.56 us/run cv 0.3% (K=282 x 10)` | `216.23 us/run min 215.79 us/run cv 0.3% (K=97 x 10)` | `68.79 us/run min 67.32 us/run cv 1.5% (K=342 x 10)` |  |
| `(first check` | `337.9 us; best of 7: check 56.5 us, bytecode compile 46.0 us)` | `2142.8 us; best of 7: check 405.1 us, bytecode compile 435.1 us)` | `177.6 us; best of 7: check 31.7 us, bytecode compile 34.4 us)` |  |
| `native C : median` | `13.79 us/run min 13.76 us/run cv 0.4% (K=1893 x 10)` | `33.93 us/run min 33.60 us/run cv 0.5% (K=699 x 10)` | `18.07 us/run min 17.85 us/run cv 0.5% (K=900 x 10)` |  |
| `(process: start` | `369.8 us, exit 73.5 us; compile+link 142 ms, -O2, /usr/bin/cc)` | `9167.2 us, exit 3544.3 us; compile+link 472 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2438.9 us, exit 192.6 us; compile+link 95 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `6.51x vs VM (medians)` | `6.37x vs VM (medians)` | `3.81x vs VM (medians)` |  |
| **`17. HTTP server throughput (50 sequential GET / requests)`** | |  |  | not on Windows |
| `bytecode VM : median` | `1277.33 us/run min 1272.65 us/run cv 0.4% (K=30 x 10) 39144 req/s` | - | `3943.41 us/run min 3898.15 us/run cv 0.6% (K=6 x 10) 12679 req/s` | not on Windows |
| `(first check` | `9649.2 us; best of 7: check 8268.9 us, bytecode compile 9157.1 us)` | - | `6045.5 us; best of 7: check 4674.3 us, bytecode compile 7364.2 us)` | not on Windows |
| `native C : median` | `794.40 us/run min 776.03 us/run cv 5.7% (K=46 x 10) 62941 req/s` | - | `3262.45 us/run min 3180.84 us/run cv 1.5% (K=4 x 10) 15326 req/s` | not on Windows |
| `(process: start` | `336.4 us, exit 58.9 us; compile+link 2457 ms, -O2, /usr/bin/cc)` | - | `2437.8 us, exit 188.3 us; compile+link 1401 ms, -O2, /usr/bin/cc)` | not on Windows |
| `C speedup :` | `1.61x vs VM (medians)` | - | `1.21x vs VM (medians)` | not on Windows |
| **`18. HTTPS/TLS round trip (30 fresh handshakes + echo)`** | |  |  | not on Windows |
| `bytecode VM : median` | `17137.88 us/run min 17054.56 us/run cv 2.5% (K=1 x 10) 1751 handshake+roundtrip/s` | - | `18212.81 us/run min 18080.75 us/run cv 0.4% (K=1 x 10) 1647 handshake+roundtrip/s` | not on Windows |
| `(first check` | `755.7 us; best of 7: check 329.8 us, bytecode compile 287.1 us)` | - | `475.6 us; best of 7: check 165.7 us, bytecode compile 176.6 us)` | not on Windows |
| `native C : median` | `16999.74 us/run min 16964.82 us/run cv 1.9% (K=2 x 10) 1765 handshake+roundtrip/s` | - | `21787.67 us/run min 21688.00 us/run cv 0.2% (K=1 x 10) 1377 handshake+roundtrip/s` | not on Windows |
| `(process: start` | `613.7 us, exit 72.7 us; compile+link 422 ms, -O2, /usr/bin/cc)` | - | `2442.9 us, exit 201.7 us; compile+link 198 ms, -O2, /usr/bin/cc)` | not on Windows |
| `C speedup :` | `1.01x vs VM (medians)` | - | `0.84x vs VM (medians)` | not on Windows |
| **`19. text classifier: train (logistic regression, 60 epochs)`** | |  |  |  |
| `bytecode VM : median` | `20607.70 us/run min 20417.68 us/run cv 0.4% (K=1 x 10) 2912 epoch/s` | `52286.50 us/run min 52092.10 us/run cv 0.3% (K=1 x 10) 1148 epoch/s` | `20250.90 us/run min 19983.75 us/run cv 0.9% (K=1 x 10) 2963 epoch/s` |  |
| `(first check` | `38059.6 us; best of 7: check 6095.7 us, bytecode compile 9369.3 us)` | `81970.0 us; best of 7: check 12376.0 us, bytecode compile 18622.3 us)` | `28948.2 us; best of 7: check 3350.0 us, bytecode compile 7639.5 us)` |  |
| `native C : median` | `12203.82 us/run min 12165.50 us/run cv 0.7% (K=2 x 10) 4916 epoch/s` | `18623.95 us/run min 18490.30 us/run cv 0.9% (K=1 x 10) 3222 epoch/s` | `9675.48 us/run min 9655.83 us/run cv 0.4% (K=1 x 10) 6201 epoch/s` |  |
| `(process: start` | `1152.3 us, exit 80.6 us; compile+link 912 ms, -O2, /usr/bin/cc)` | `9398.2 us, exit 2707.7 us; compile+link 1493 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2493.5 us, exit 191.6 us; compile+link 374 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `1.69x vs VM (medians)` | `2.81x vs VM (medians)` | `2.09x vs VM (medians)` |  |
| **`20. text classifier: predict (single-message batches, 500x)`** | |  |  |  |
| `bytecode VM : median` | `23090.86 us/run min 23016.44 us/run cv 0.3% (K=1 x 10) 21654 prediction/s` | `59272.75 us/run min 57035.50 us/run cv 1.6% (K=1 x 10) 8436 prediction/s` | `21969.92 us/run min 21767.46 us/run cv 0.4% (K=1 x 10) 22758 prediction/s` |  |
| `(first check` | `36174.1 us; best of 7: check 5307.7 us, bytecode compile 9029.5 us)` | `85039.9 us; best of 7: check 11141.1 us, bytecode compile 18643.6 us)` | `28747.5 us; best of 7: check 3353.8 us, bytecode compile 7898.0 us)` |  |
| `native C : median` | `12847.54 us/run min 12811.64 us/run cv 1.1% (K=2 x 10) 38918 prediction/s` | `20426.65 us/run min 19792.60 us/run cv 1.6% (K=1 x 10) 24478 prediction/s` | `10318.58 us/run min 10266.17 us/run cv 0.2% (K=1 x 10) 48456 prediction/s` |  |
| `(process: start` | `974.5 us, exit 77.5 us; compile+link 930 ms, -O2, /usr/bin/cc)` | `10329.9 us, exit 3353.9 us; compile+link 1368 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2472.9 us, exit 192.5 us; compile+link 376 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `1.80x vs VM (medians)` | `2.90x vs VM (medians)` | `2.13x vs VM (medians)` |  |
| **`21. JSON parse (fixed document, 400x)`** | |  |  |  |
| `bytecode VM : median` | `15103.46 us/run min 14981.71 us/run cv 0.4% (K=2 x 10) 26484 parse/s` | `32791.20 us/run min 32681.20 us/run cv 0.5% (K=1 x 10) 12198 parse/s` | `11426.28 us/run min 11378.67 us/run cv 0.4% (K=2 x 10) 35007 parse/s` |  |
| `(first check` | `3983.8 us; best of 7: check 3135.7 us, bytecode compile 2373.5 us)` | `25727.2 us; best of 7: check 5951.0 us, bytecode compile 5051.7 us)` | `2312.0 us; best of 7: check 1617.4 us, bytecode compile 1782.8 us)` |  |
| `native C : median` | `812.42 us/run min 807.41 us/run cv 0.4% (K=36 x 10) 492359 parse/s` | `1671.03 us/run min 1624.42 us/run cv 2.3% (K=18 x 10) 239374 parse/s` | `826.61 us/run min 675.97 us/run cv 9.0% (K=22 x 10) 483901 parse/s` |  |
| `(process: start` | `301.6 us, exit 53.2 us; compile+link 682 ms, -O2, /usr/bin/cc)` | `9369.4 us, exit 2875.3 us; compile+link 1004 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2444.4 us, exit 191.8 us; compile+link 229 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `18.59x vs VM (medians)` | `19.62x vs VM (medians)` | `13.82x vs VM (medians)` |  |
| **`22. tensor matmul 64x64 F32 (pure-C kernel)`** | |  |  |  |
| `bytecode VM : median` | `667.48 us/run min 661.77 us/run cv 0.9% (K=35 x 10)` | `1341.54 us/run min 1335.93 us/run cv 0.3% (K=9 x 10)` | `721.02 us/run min 718.65 us/run cv 0.3% (K=32 x 10)` |  |
| `(first check` | `328.7 us; best of 7: check 73.8 us, bytecode compile 52.9 us)` | `776.3 us; best of 7: check 214.6 us, bytecode compile 198.8 us)` | `200.7 us; best of 7: check 37.3 us, bytecode compile 34.5 us)` |  |
| `native C : median` | `411.22 us/run min 405.53 us/run cv 2.8% (K=56 x 10)` | `397.93 us/run min 396.64 us/run cv 0.6% (K=72 x 10)` | `353.36 us/run min 353.22 us/run cv 0.0% (K=48 x 10)` |  |
| `(process: start` | `343.3 us, exit 57.2 us; compile+link 184 ms, -O2, /usr/bin/cc)` | `8216.5 us, exit 2395.8 us; compile+link 495 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2513.2 us, exit 198.6 us; compile+link 119 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `1.62x vs VM (medians)` | `3.37x vs VM (medians)` | `2.04x vs VM (medians)` |  |
| **`23. tensor matmul 64x64 F32 (CBLAS-accelerated kernel)`** | |  |  |  |
| `bytecode VM : median` | `521.33 us/run min 519.25 us/run cv 0.2% (K=47 x 10)` | `1063.21 us/run min 1059.76 us/run cv 0.4% (K=17 x 10)` | `390.18 us/run min 386.13 us/run cv 0.6% (K=55 x 10)` |  |
| `(first check` | `333.0 us; best of 7: check 72.8 us, bytecode compile 54.9 us)` | `651.1 us; best of 7: check 232.8 us, bytecode compile 203.7 us)` | `196.6 us; best of 7: check 37.0 us, bytecode compile 34.7 us)` |  |
| `native C : median` | `14.21 us/run min 14.18 us/run cv 0.1% (K=1061 x 10)` | `123.52 us/run min 122.73 us/run cv 0.9% (K=171 x 10)` | `13.63 us/run min 13.61 us/run cv 0.1% (K=1242 x 10)` |  |
| `(process: start` | `972.7 us, exit 78.6 us; compile+link 219 ms, -O2, /usr/bin/cc)` | `10457.2 us, exit 3005.0 us; compile+link 507 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2502.3 us, exit 195.9 us; compile+link 124 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `36.70x vs VM (medians)` | `8.61x vs VM (medians)` | `28.62x vs VM (medians)` |  |
| **`24. keyed: Set[K] hand-written __hash__/__eq__ (n=10k)`** | |  |  |  |
| `bytecode VM : median` | `4521.12 us/run min 4493.53 us/run cv 0.4% (K=5 x 10)` | `16498.35 us/run min 16395.00 us/run cv 0.3% (K=1 x 10)` | `5610.38 us/run min 5567.62 us/run cv 0.5% (K=4 x 10)` |  |
| `(first check` | `355.8 us; best of 7: check 89.6 us, bytecode compile 68.5 us)` | `1591.5 us; best of 7: check 519.0 us, bytecode compile 411.7 us)` | `198.3 us; best of 7: check 40.2 us, bytecode compile 45.5 us)` |  |
| `native C : median` | `74.29 us/run min 73.91 us/run cv 0.4% (K=329 x 10)` | `202.61 us/run min 200.89 us/run cv 0.7% (K=113 x 10)` | `89.74 us/run min 89.41 us/run cv 0.3% (K=102 x 10)` |  |
| `(process: start` | `310.7 us, exit 61.7 us; compile+link 184 ms, -O2, /usr/bin/cc)` | `13686.6 us, exit 4034.4 us; compile+link 467 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2442.4 us, exit 203.3 us; compile+link 113 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `60.86x vs VM (medians)` | `81.43x vs VM (medians)` | `62.52x vs VM (medians)` |  |
| **`25. keyed: Set[K] @derive[eq, hash] (n=10k)`** | |  |  |  |
| `bytecode VM : median` | `1810.04 us/run min 1803.02 us/run cv 1.9% (K=13 x 10)` | `3164.77 us/run min 3146.67 us/run cv 0.4% (K=6 x 10)` | `1133.29 us/run min 1117.94 us/run cv 1.3% (K=22 x 10)` |  |
| `(first check` | `446.9 us; best of 7: check 85.0 us, bytecode compile 60.6 us)` | `2343.5 us; best of 7: check 476.2 us, bytecode compile 478.1 us)` | `200.6 us; best of 7: check 41.9 us, bytecode compile 44.8 us)` |  |
| `native C : median` | `213.02 us/run min 208.14 us/run cv 1.6% (K=113 x 10)` | `552.63 us/run min 544.91 us/run cv 1.4% (K=39 x 10)` | `114.37 us/run min 112.51 us/run cv 1.8% (K=124 x 10)` |  |
| `(process: start` | `284.8 us, exit 51.2 us; compile+link 199 ms, -O2, /usr/bin/cc)` | `8275.1 us, exit 2711.5 us; compile+link 497 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2526.8 us, exit 198.7 us; compile+link 115 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `8.50x vs VM (medians)` | `5.73x vs VM (medians)` | `9.91x vs VM (medians)` |  |
| **`26. keyed: Set[int] baseline (n=10k)`** | |  |  |  |
| `bytecode VM : median` | `1033.57 us/run min 1031.65 us/run cv 0.1% (K=23 x 10)` | `1967.81 us/run min 1962.39 us/run cv 0.7% (K=16 x 10)` | `833.49 us/run min 830.26 us/run cv 0.5% (K=27 x 10)` |  |
| `(first check` | `299.0 us; best of 7: check 64.8 us, bytecode compile 46.1 us)` | `1444.5 us; best of 7: check 462.4 us, bytecode compile 467.7 us)` | `189.1 us; best of 7: check 31.2 us, bytecode compile 32.5 us)` |  |
| `native C : median` | `134.38 us/run min 131.30 us/run cv 1.7% (K=153 x 10)` | `358.73 us/run min 356.90 us/run cv 0.3% (K=82 x 10)` | `80.94 us/run min 78.17 us/run cv 3.1% (K=170 x 10)` |  |
| `(process: start` | `285.5 us, exit 53.1 us; compile+link 167 ms, -O2, /usr/bin/cc)` | `9159.1 us, exit 2521.7 us; compile+link 545 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2505.6 us, exit 196.0 us; compile+link 105 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `7.69x vs VM (medians)` | `5.49x vs VM (medians)` | `10.30x vs VM (medians)` |  |
| **`27. keyed: Dict[K, int] hand-written dunders (n=10k)`** | |  |  |  |
| `bytecode VM : median` | `4256.51 us/run min 4242.86 us/run cv 0.3% (K=5 x 10)` | `15883.95 us/run min 15832.40 us/run cv 0.3% (K=1 x 10)` | `5697.76 us/run min 5650.11 us/run cv 0.5% (K=4 x 10)` |  |
| `(first check` | `310.3 us; best of 7: check 77.6 us, bytecode compile 55.6 us)` | `638.0 us; best of 7: check 191.7 us, bytecode compile 177.2 us)` | `195.2 us; best of 7: check 40.0 us, bytecode compile 41.6 us)` |  |
| `native C : median` | `169.67 us/run min 168.61 us/run cv 0.3% (K=150 x 10)` | `297.21 us/run min 293.70 us/run cv 1.2% (K=71 x 10)` | `137.52 us/run min 95.47 us/run cv 16.4% (K=174 x 10)` |  |
| `(process: start` | `345.8 us, exit 56.6 us; compile+link 202 ms, -O2, /usr/bin/cc)` | `9434.0 us, exit 3133.8 us; compile+link 495 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2436.0 us, exit 195.6 us; compile+link 117 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `25.09x vs VM (medians)` | `53.44x vs VM (medians)` | `41.43x vs VM (medians)` |  |
| **`28. keyed: control -- K(i) built, Set[int] keyed by k.x (n=10k)`** | |  |  |  |
| `bytecode VM : median` | `1501.47 us/run min 1499.06 us/run cv 0.2% (K=15 x 10)` | `3056.51 us/run min 3048.88 us/run cv 0.8% (K=4 x 10)` | `1257.16 us/run min 1247.42 us/run cv 0.5% (K=19 x 10)` |  |
| `(first check` | `338.2 us; best of 7: check 83.6 us, bytecode compile 59.7 us)` | `745.5 us; best of 7: check 203.3 us, bytecode compile 187.9 us)` | `199.0 us; best of 7: check 42.0 us, bytecode compile 43.3 us)` |  |
| `native C : median` | `258.82 us/run min 257.47 us/run cv 0.3% (K=88 x 10)` | `551.23 us/run min 547.75 us/run cv 1.3% (K=40 x 10)` | `210.10 us/run min 205.67 us/run cv 1.0% (K=88 x 10)` |  |
| `(process: start` | `341.5 us, exit 60.6 us; compile+link 199 ms, -O2, /usr/bin/cc)` | `12683.7 us, exit 3823.1 us; compile+link 519 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2481.6 us, exit 198.9 us; compile+link 112 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `5.80x vs VM (medians)` | `5.54x vs VM (medians)` | `5.98x vs VM (medians)` |  |
| **`29. parallel for (CPU-bound, 2000 slots x 300-step LCG; single scheduler)`** | |  |  |  |
| `bytecode VM : median` | `14555.89 us/run min 14217.73 us/run cv 1.7% (K=2 x 10) 137401 slots/s` | `34387.35 us/run min 33896.90 us/run cv 1.1% (K=1 x 10) 58161 slots/s` | `13682.86 us/run min 13505.77 us/run cv 0.7% (K=2 x 10) 146168 slots/s` |  |
| `(first check` | `440.6 us; best of 7: check 72.2 us, bytecode compile 58.2 us)` | `1981.7 us; best of 7: check 426.0 us, bytecode compile 376.0 us)` | `203.3 us; best of 7: check 37.9 us, bytecode compile 39.8 us)` |  |
| `native C : median` | `1804.71 us/run min 1800.89 us/run cv 0.1% (K=16 x 10) 1108210 slots/s` | `2908.53 us/run min 2886.34 us/run cv 0.4% (K=12 x 10) 687632 slots/s` | `2010.54 us/run min 2008.20 us/run cv 0.1% (K=8 x 10) 994759 slots/s` |  |
| `(process: start` | `238.5 us, exit 54.9 us; compile+link 232 ms, -O2, /usr/bin/cc)` | `4073.9 us, exit 1178.7 us; compile+link 594 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2473.8 us, exit 197.7 us; compile+link 125 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `8.07x vs VM (medians)` | `11.82x vs VM (medians)` | `6.81x vs VM (medians)` |  |
| **`30. spawn fan-out/join in a Domain (500 CPU-bound children; single scheduler)`** | |  |  |  |
| `bytecode VM : median` | `3651.24 us/run min 3632.54 us/run cv 0.3% (K=6 x 10) 136940 children/s` | `7468.38 us/run min 7362.55 us/run cv 0.7% (K=2 x 10) 66949 children/s` | `3489.58 us/run min 3432.06 us/run cv 0.9% (K=6 x 10) 143284 children/s` |  |
| `(first check` | `578.8 us; best of 7: check 76.5 us, bytecode compile 60.4 us)` | `617.3 us; best of 7: check 196.2 us, bytecode compile 196.6 us)` | `199.5 us; best of 7: check 40.3 us, bytecode compile 42.6 us)` |  |
| `native C : median` | `456.06 us/run min 455.82 us/run cv 0.1% (K=52 x 10) 1096357 children/s` | `754.23 us/run min 746.05 us/run cv 0.5% (K=34 x 10) 662931 children/s` | `505.97 us/run min 505.84 us/run cv 0.1% (K=20 x 10) 988197 children/s` |  |
| `(process: start` | `366.3 us, exit 71.0 us; compile+link 183 ms, -O2, /usr/bin/cc)` | `11654.8 us, exit 3131.7 us; compile+link 513 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2479.1 us, exit 193.6 us; compile+link 108 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `8.01x vs VM (medians)` | `9.90x vs VM (medians)` | `6.90x vs VM (medians)` |  |
| **`31. keyed: Dict[int, int] baseline (n=10k)`** | |  |  |  |
| `bytecode VM : median` | `840.66 us/run min 838.77 us/run cv 0.2% (K=27 x 10)` | `1785.39 us/run min 1778.22 us/run cv 1.3% (K=4 x 10)` | `782.56 us/run min 778.56 us/run cv 0.8% (K=29 x 10)` |  |
| `(first check` | `351.5 us; best of 7: check 63.7 us, bytecode compile 45.6 us)` | `592.5 us; best of 7: check 151.7 us, bytecode compile 141.5 us)` | `176.2 us; best of 7: check 29.3 us, bytecode compile 30.8 us)` |  |
| `native C : median` | `173.54 us/run min 170.11 us/run cv 4.2% (K=121 x 10)` | `383.42 us/run min 380.81 us/run cv 0.7% (K=72 x 10)` | `89.02 us/run min 86.31 us/run cv 1.8% (K=140 x 10)` |  |
| `(process: start` | `344.7 us, exit 62.1 us; compile+link 171 ms, -O2, /usr/bin/cc)` | `13853.6 us, exit 4335.1 us; compile+link 473 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2505.4 us, exit 198.5 us; compile+link 109 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `4.84x vs VM (medians)` | `4.66x vs VM (medians)` | `8.79x vs VM (medians)` |  |
| **`32. hot int loop (2M iterations: (s + i*3) % 1000003)`** | |  |  |  |
| `bytecode VM : median` | `41520.01 us/run min 41457.98 us/run cv 0.7% (K=1 x 10) 48169541 iters/s` | `78093.05 us/run min 77912.10 us/run cv 3.4% (K=1 x 10) 25610474 iters/s` | `38564.60 us/run min 37302.62 us/run cv 2.4% (K=1 x 10) 51861028 iters/s` |  |
| `(first check` | `274.4 us; best of 7: check 50.2 us, bytecode compile 41.4 us)` | `526.2 us; best of 7: check 165.1 us, bytecode compile 120.6 us)` | `162.6 us; best of 7: check 27.8 us, bytecode compile 25.4 us)` |  |
| `native C : median` | `4204.81 us/run min 4203.92 us/run cv 0.1% (K=5 x 10) 475645692 iters/s` | `6213.40 us/run min 6144.20 us/run cv 0.4% (K=1 x 10) 321884958 iters/s` | `5026.71 us/run min 5025.20 us/run cv 0.1% (K=4 x 10) 397874287 iters/s` |  |
| `(process: start` | `326.7 us, exit 63.6 us; compile+link 98 ms, -O2, /usr/bin/cc)` | `12415.8 us, exit 3928.8 us; compile+link 408 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2413.7 us, exit 196.1 us; compile+link 82 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `9.87x vs VM (medians)` | `12.57x vs VM (medians)` | `7.67x vs VM (medians)` |  |
| **`33. hot float loop (2M iterations: recurrence + compare + accumulate)`** | |  |  |  |
| `bytecode VM : median` | `53948.99 us/run min 53843.21 us/run cv 0.2% (K=1 x 10) 37072059 iters/s` | `105860.65 us/run min 105406.40 us/run cv 0.4% (K=1 x 10) 18892761 iters/s` | `51291.33 us/run min 49679.08 us/run cv 2.3% (K=1 x 10) 38992942 iters/s` |  |
| `(first check` | `304.3 us; best of 7: check 58.2 us, bytecode compile 44.8 us)` | `1972.2 us; best of 7: check 411.9 us, bytecode compile 385.0 us)` | `165.4 us; best of 7: check 31.6 us, bytecode compile 28.5 us)` |  |
| `native C : median` | `2105.39 us/run min 2104.66 us/run cv 0.0% (K=10 x 10) 949941954 iters/s` | `4133.74 us/run min 4131.04 us/run cv 0.1% (K=5 x 10) 483823366 iters/s` | `3348.07 us/run min 3346.31 us/run cv 0.1% (K=6 x 10) 597358570 iters/s` |  |
| `(process: start` | `340.7 us, exit 67.4 us; compile+link 102 ms, -O2, /usr/bin/cc)` | `10166.7 us, exit 3235.6 us; compile+link 394 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2423.3 us, exit 195.1 us; compile+link 84 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `25.62x vs VM (medians)` | `25.61x vs VM (medians)` | `15.32x vs VM (medians)` |  |
| **`---- size scaling: collections, ns per op (flat = O(1), ~10x per decade = linear) ----`** | |  |  |  |
| **`S1. List[int]: append, index read, index write, iterate, slice`** | |  |  |  |
| `n=1000 VM` | `30.4 ns/op native 1.6 ns/op (19.31x)` | `74.4 ns/op native 57.3 ns/op (1.30x)` | `25.0 ns/op native 2.8 ns/op (8.97x)` |  |
| `n=10000 VM` | `28.8 ns/op native 1.0 ns/op (27.67x)` | `173.5 ns/op native 6.6 ns/op (26.34x)` | `58.0 ns/op native 2.0 ns/op (29.51x)` |  |
| `n=100000 VM` | `32.1 ns/op native 0.7 ns/op (43.51x)` | `70.0 ns/op native 13.0 ns/op (5.40x)` | `54.3 ns/op native 1.9 ns/op (29.25x)` |  |
| `n=1000000 VM` | `29.0 ns/op native 0.7 ns/op (44.13x)` | `67.6 ns/op native 5.7 ns/op (11.89x)` | `29.0 ns/op native 1.3 ns/op (22.09x)` |  |
| **`` S2. Set[int]: add, lookup (`in`) ``** | |  |  |  |
| `n=1000 VM` | `52.6 ns/op native 5.6 ns/op (9.32x)` | `425.7 ns/op native 177.8 ns/op (2.39x)` | `100.3 ns/op native 23.6 ns/op (4.25x)` |  |
| `n=10000 VM` | `53.9 ns/op native 12.1 ns/op (4.45x)` | `338.2 ns/op native 137.2 ns/op (2.47x)` | `111.1 ns/op native 23.6 ns/op (4.71x)` |  |
| `n=100000 VM` | `70.6 ns/op native 18.4 ns/op (3.84x)` | `230.6 ns/op native 58.0 ns/op (3.98x)` | `97.7 ns/op native 40.1 ns/op (2.43x)` |  |
| **`` S3. Dict[int, int]: set, get, `in` ``** | |  |  |  |
| `n=1000 VM` | `32.3 ns/op native 5.1 ns/op (6.33x)` | `295.3 ns/op native 125.1 ns/op (2.36x)` | `75.0 ns/op native 12.6 ns/op (5.93x)` |  |
| `n=10000 VM` | `37.4 ns/op native 12.9 ns/op (2.90x)` | `226.4 ns/op native 92.6 ns/op (2.45x)` | `69.7 ns/op native 19.5 ns/op (3.57x)` |  |
| `n=100000 VM` | `38.3 ns/op native 14.8 ns/op (2.58x)` | `161.6 ns/op native 28.2 ns/op (5.73x)` | `71.9 ns/op native 28.8 ns/op (2.50x)` |  |
| **`` S4. Dict[str, int]: set, get, `in` (key built by str(i)) ``** | |  |  |  |
| `n=1000 VM` | `82.5 ns/op native 21.9 ns/op (3.77x)` | `644.1 ns/op native 268.4 ns/op (2.40x)` | `164.4 ns/op native 61.7 ns/op (2.66x)` |  |
| `n=10000 VM` | `85.0 ns/op native 27.3 ns/op (3.11x)` | `392.6 ns/op native 159.3 ns/op (2.46x)` | `133.1 ns/op native 78.5 ns/op (1.70x)` |  |
| `n=100000 VM` | `90.2 ns/op native 35.7 ns/op (2.52x)` | `312.2 ns/op native 94.3 ns/op (3.31x)` | `118.3 ns/op native 85.3 ns/op (1.39x)` |  |
| **`S5. str: concat in a loop, split, join`** | |  |  |  |
| `n=1000 VM` | `30.3 ns/op native 10.3 ns/op (2.94x)` | `239.3 ns/op native 113.1 ns/op (2.12x)` | `44.1 ns/op native 14.6 ns/op (3.03x)` |  |
| `n=10000 VM` | `27.7 ns/op native 8.9 ns/op (3.11x)` | `208.3 ns/op native 104.6 ns/op (1.99x)` | `43.1 ns/op native 38.7 ns/op (1.11x)` |  |
| `n=100000 VM` | `28.6 ns/op native 7.3 ns/op (3.90x)` | `131.2 ns/op native 63.9 ns/op (2.06x)` | `50.6 ns/op native 18.4 ns/op (2.75x)` |  |
| **`34. JSON encode via to_json() + serialize (order, 400x)`** | |  |  |  |
| `bytecode VM : median` | `21986.96 us/run min 21713.35 us/run cv 1.1% (K=1 x 10) 18193 encode/s` | `52604.05 us/run min 52350.20 us/run cv 0.3% (K=1 x 10) 7604 encode/s` | `17710.42 us/run min 17456.54 us/run cv 0.7% (K=2 x 10) 22586 encode/s` |  |
| `(first check` | `5132.1 us; best of 7: check 3786.3 us, bytecode compile 2988.5 us)` | `10189.0 us; best of 7: check 7628.2 us, bytecode compile 6287.0 us)` | `7453.7 us; best of 7: check 2441.0 us, bytecode compile 2630.9 us)` |  |
| `native C : median` | `3765.45 us/run min 3760.04 us/run cv 0.1% (K=6 x 10) 106229 encode/s` | `10368.20 us/run min 10232.20 us/run cv 0.8% (K=1 x 10) 38580 encode/s` | `3015.89 us/run min 2959.86 us/run cv 1.4% (K=4 x 10) 132631 encode/s` |  |
| `(process: start` | `316.8 us, exit 59.3 us; compile+link 1126 ms, -O2, /usr/bin/cc)` | `15176.0 us, exit 4534.4 us; compile+link 987 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2466.0 us, exit 194.1 us; compile+link 381 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `5.84x vs VM (medians)` | `5.07x vs VM (medians)` | `5.87x vs VM (medians)` |  |
| **`35. JSON encode via json.encode, the writer path (order, 400x)`** | |  |  |  |
| `bytecode VM : median` | `9091.26 us/run min 9034.62 us/run cv 0.6% (K=4 x 10) 43998 encode/s` | `21753.95 us/run min 21588.80 us/run cv 0.4% (K=1 x 10) 18387 encode/s` | `7237.18 us/run min 7154.64 us/run cv 0.6% (K=3 x 10) 55270 encode/s` |  |
| `(first check` | `5426.8 us; best of 7: check 3860.1 us, bytecode compile 3030.6 us)` | `13331.2 us; best of 7: check 7530.8 us, bytecode compile 6288.4 us)` | `3419.5 us; best of 7: check 2063.7 us, bytecode compile 2278.4 us)` |  |
| `native C : median` | `2483.22 us/run min 2479.53 us/run cv 0.1% (K=9 x 10) 161081 encode/s` | `6168.05 us/run min 6125.60 us/run cv 0.5% (K=1 x 10) 64850 encode/s` | `1732.00 us/run min 1717.31 us/run cv 0.9% (K=8 x 10) 230947 encode/s` |  |
| `(process: start` | `361.2 us, exit 66.4 us; compile+link 993 ms, -O2, /usr/bin/cc)` | `11134.5 us, exit 3614.8 us; compile+link 963 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2456.7 us, exit 196.7 us; compile+link 352 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `3.66x vs VM (medians)` | `3.53x vs VM (medians)` | `4.18x vs VM (medians)` |  |
| **`36. HTML build + render (10k-row table)`** | |  |  |  |
| `bytecode VM : median` | `96884.21 us/run min 96111.12 us/run cv 0.4% (K=1 x 10) 103216 rows/s` | `233701.20 us/run min 232789.60 us/run cv 0.3% (K=1 x 10) 42790 rows/s` | `78791.27 us/run min 78292.67 us/run cv 0.3% (K=1 x 10) 126918 rows/s` |  |
| `(first check` | `4171.3 us; best of 7: check 3457.7 us, bytecode compile 2509.2 us)` | `10589.2 us; best of 7: check 7395.4 us, bytecode compile 5302.9 us)` | `2739.0 us; best of 7: check 1999.6 us, bytecode compile 1771.5 us)` |  |
| `native C : median` | `26639.82 us/run min 26543.98 us/run cv 0.3% (K=2 x 10) 375378 rows/s` | `28645.75 us/run min 28405.80 us/run cv 0.7% (K=1 x 10) 349092 rows/s` | `11656.46 us/run min 11554.46 us/run cv 1.0% (K=1 x 10) 857894 rows/s` |  |
| `(process: start` | `342.5 us, exit 62.4 us; compile+link 730 ms, -O2, /usr/bin/cc)` | `12467.8 us, exit 3421.1 us; compile+link 866 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2505.0 us, exit 195.9 us; compile+link 252 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `3.64x vs VM (medians)` | `8.16x vs VM (medians)` | `6.76x vs VM (medians)` |  |
| **`37. HTML 2000 cards, builder chain`** | |  |  |  |
| `bytecode VM : median` | `43555.82 us/run min 43255.05 us/run cv 0.3% (K=1 x 10) 45918 cards/s` | `101547.00 us/run min 100921.30 us/run cv 0.3% (K=1 x 10) 19695 cards/s` | `35401.48 us/run min 35309.79 us/run cv 0.4% (K=1 x 10) 56495 cards/s` |  |
| `(first check` | `4516.3 us; best of 7: check 4007.0 us, bytecode compile 2558.5 us)` | `9149.6 us; best of 7: check 7478.7 us, bytecode compile 5479.9 us)` | `2761.7 us; best of 7: check 2037.4 us, bytecode compile 1865.8 us)` |  |
| `native C : median` | `5260.67 us/run min 5250.73 us/run cv 0.1% (K=5 x 10) 380180 cards/s` | `10483.75 us/run min 9992.30 us/run cv 2.5% (K=1 x 10) 190771 cards/s` | `27608.90 us/run min 26955.62 us/run cv 1.7% (K=2 x 10) 72440 cards/s` |  |
| `(process: start` | `356.5 us, exit 57.5 us; compile+link 721 ms, -O2, /usr/bin/cc)` | `13228.5 us, exit 3768.3 us; compile+link 850 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2489.6 us, exit 192.2 us; compile+link 253 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `8.28x vs VM (medians)` | `9.69x vs VM (medians)` | `1.28x vs VM (medians)` |  |
| **`38. HTML 2000 cards, @template`** | |  |  |  |
| `bytecode VM : median` | `45317.99 us/run min 44712.71 us/run cv 0.6% (K=1 x 10) 44133 cards/s` | `108120.30 us/run min 107629.50 us/run cv 0.4% (K=1 x 10) 18498 cards/s` | `37111.85 us/run min 36839.00 us/run cv 0.8% (K=1 x 10) 53891 cards/s` |  |
| `(first check` | `27670.5 us; best of 7: check 8209.4 us, bytecode compile 14057.6 us)` | `58114.4 us; best of 7: check 15929.3 us, bytecode compile 27586.4 us)` | `19599.8 us; best of 7: check 4924.0 us, bytecode compile 11070.2 us)` |  |
| `native C : median` | `5151.55 us/run min 5113.10 us/run cv 0.7% (K=4 x 10) 388232 cards/s` | `11334.30 us/run min 10991.10 us/run cv 2.3% (K=1 x 10) 176456 cards/s` | `24935.74 us/run min 24736.08 us/run cv 2.6% (K=2 x 10) 80206 cards/s` |  |
| `(process: start` | `368.0 us, exit 67.1 us; compile+link 732 ms, -O2, /usr/bin/cc)` | `14555.5 us, exit 4483.6 us; compile+link 813 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2493.1 us, exit 199.7 us; compile+link 253 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `8.80x vs VM (medians)` | `9.54x vs VM (medians)` | `1.49x vs VM (medians)` |  |
| **`---- floor-amortized (per-kernel compute, engine floor divided out) ----`** | |  |  |  |
| **`A1. integer hash (100-step LCG x repeat) (3000 kernels per run)`** | |  |  |  |
| `bytecode VM : median` | `2.181 us/kernel min 2.177 us/kernel cv 0.3% (K=6 x 10)` | `4.044 us/kernel min 4.000 us/kernel cv 3.0% (K=1 x 10)` | `1.701 us/kernel min 1.690 us/kernel cv 1.3% (K=4 x 10)` |  |
| `(first check` | `291.1 us; best of 7: check 62.6 us, bytecode compile 42.7 us)` | `1040.9 us; best of 7: check 279.3 us, bytecode compile 284.3 us)` | `179.2 us; best of 7: check 29.2 us, bytecode compile 26.5 us)` |  |
| `native C : median` | `0.245 us/kernel min 0.245 us/kernel cv 0.0% (K=48 x 10)` | `0.371 us/kernel min 0.371 us/kernel cv 0.0% (K=22 x 10)` | `0.293 us/kernel min 0.293 us/kernel cv 0.0% (K=13 x 10)` |  |
| `(process: start` | `286.1 us, exit 62.7 us; compile+link 100 ms, -O2, /usr/bin/cc)` | `7549.7 us, exit 2390.5 us; compile+link 432 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2508.9 us, exit 203.9 us; compile+link 83 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `8.89x vs VM (medians)` | `10.90x vs VM (medians)` | `5.81x vs VM (medians)` |  |
| **`A2. recursion (fibonacci x repeat) (1000 kernels per run)`** | |  |  |  |
| `bytecode VM : median` | `113.827 us/kernel min 113.240 us/kernel cv 1.1% (K=1 x 10)` | `214.407 us/kernel min 211.834 us/kernel cv 0.7% (K=1 x 10)` | `97.973 us/kernel min 97.496 us/kernel cv 0.9% (K=1 x 10)` |  |
| `(first check` | `281.7 us; best of 7: check 62.6 us, bytecode compile 43.6 us)` | `1349.2 us; best of 7: check 381.8 us, bytecode compile 347.8 us)` | `176.0 us; best of 7: check 31.7 us, bytecode compile 26.2 us)` |  |
| `native C : median` | `2.580 us/kernel min 2.538 us/kernel cv 2.5% (K=8 x 10)` | `12.324 us/kernel min 12.308 us/kernel cv 0.1% (K=1 x 10)` | `4.436 us/kernel min 3.906 us/kernel cv 7.5% (K=4 x 10)` |  |
| `(process: start` | `312.1 us, exit 65.5 us; compile+link 109 ms, -O2, /usr/bin/cc)` | `12314.6 us, exit 3116.7 us; compile+link 422 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2442.7 us, exit 195.1 us; compile+link 84 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `44.11x vs VM (medians)` | `17.40x vs VM (medians)` | `22.08x vs VM (medians)` |  |
| **`A3. float kernel (mandelbrot escape x repeat) (3000 kernels per run)`** | |  |  |  |
| `bytecode VM : median` | `3.838 us/kernel min 3.830 us/kernel cv 0.4% (K=2 x 10)` | `7.419 us/kernel min 7.394 us/kernel cv 0.2% (K=1 x 10)` | `3.431 us/kernel min 3.393 us/kernel cv 1.7% (K=2 x 10)` |  |
| `(first check` | `298.5 us; best of 7: check 68.0 us, bytecode compile 49.7 us)` | `2035.3 us; best of 7: check 370.3 us, bytecode compile 322.2 us)` | `183.7 us; best of 7: check 36.7 us, bytecode compile 33.3 us)` |  |
| `native C : median` | `0.119 us/kernel min 0.119 us/kernel cv 0.7% (K=67 x 10)` | `0.227 us/kernel min 0.227 us/kernel cv 0.1% (K=35 x 10)` | `0.090 us/kernel min 0.090 us/kernel cv 0.0% (K=48 x 10)` |  |
| `(process: start` | `314.9 us, exit 64.4 us; compile+link 106 ms, -O2, /usr/bin/cc)` | `11916.7 us, exit 3554.2 us; compile+link 450 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2523.4 us, exit 200.5 us; compile+link 82 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `32.32x vs VM (medians)` | `32.65x vs VM (medians)` | `38.20x vs VM (medians)` |  |
| **`A4. list build+sum (50-element x repeat) (2000 kernels per run)`** | |  |  |  |
| `bytecode VM : median` | `4.408 us/kernel min 4.398 us/kernel cv 0.2% (K=4 x 10)` | `9.110 us/kernel min 9.086 us/kernel cv 0.1% (K=1 x 10)` | `3.369 us/kernel min 3.352 us/kernel cv 0.8% (K=3 x 10)` |  |
| `(first check` | `297.8 us; best of 7: check 64.7 us, bytecode compile 54.0 us)` | `1836.0 us; best of 7: check 176.3 us, bytecode compile 176.6 us)` | `181.6 us; best of 7: check 35.1 us, bytecode compile 36.8 us)` |  |
| `native C : median` | `0.056 us/kernel min 0.055 us/kernel cv 0.8% (K=217 x 10)` | `0.172 us/kernel min 0.169 us/kernel cv 1.2% (K=61 x 10)` | `0.076 us/kernel min 0.075 us/kernel cv 0.7% (K=116 x 10)` |  |
| `(process: start` | `299.7 us, exit 61.8 us; compile+link 146 ms, -O2, /usr/bin/cc)` | `11609.5 us, exit 2936.8 us; compile+link 466 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2512.6 us, exit 208.7 us; compile+link 96 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `79.17x vs VM (medians)` | `52.83x vs VM (medians)` | `44.17x vs VM (medians)` |  |
| **`note: a steady figure is one call of the program's bench_main inside a running engine; the engine's boot and shutdown are the phases above, row 3 is one whole engine life per run.`** | |  |  |  |
| `first check is one sample of a fresh AST; the rest are the best of` | `7, later checks re-reading it. Loading is untimed.` | `7, later checks re-reading it. Loading is untimed.` | `7, later checks re-reading it. Loading is untimed.` |  |

## bench_task_park

Task park/wake cycle.

Source: [Linux](linux/report.md) line 1684; [Windows](windows/report.md) line 997; [macOS](macos/report.md) line 1677.

| Row | Linux | Windows | macOS | Notes |
|---|---|---|---|---|
| `park/wake cycles :` | `200000` | `200000` | `200000` |  |
| `total :` | `0.0187 s` | `0.0353 s` | `0.0217 s` |  |
| `per cycle :` | `93.5 ns` | `176.3 ns` | `108.7 ns` |  |

## bench_multicore

Multicore scheduler: yield, spawn, ping-pong and work stealing over a scheduler sweep sized by the box.

Source: [Linux](linux/report.md) line 437; [Windows](windows/report.md) line 405; [macOS](macos/report.md) line 437.

| Row | Linux | Windows | macOS | Notes |
|---|---|---|---|---|
| `bench_multicore:` | `32 logical CPUs, sweep up to 16 schedulers, scale 100%, cpu affinity off` | `16 logical CPUs, sweep up to 16 schedulers, scale 100%, cpu affinity off` | `12 logical CPUs, sweep up to 12 schedulers, scale 100%, cpu affinity off` |  |
| **`---- paired: every scheduler shares the cluster sync pair ----`** | |  |  |  |
| `yield n=1` | `32768 tasks x 20 0.7312 s 0.896 Mops/s speedup 1.00x` | `32768 tasks x 20 0.9707 s 0.675 Mops/s speedup 1.00x` | `32768 tasks x 20 0.8371 s 0.783 Mops/s speedup 1.00x` |  |
| `yield n=2` | `32768 tasks x 20 0.3696 s 1.773 Mops/s speedup 1.98x` | `32768 tasks x 20 0.4786 s 1.369 Mops/s speedup 2.03x` | `32768 tasks x 20 0.4208 s 1.557 Mops/s speedup 1.99x` |  |
| `yield n=4` | `32768 tasks x 20 0.1853 s 3.536 Mops/s speedup 3.95x` | `32768 tasks x 20 0.2411 s 2.718 Mops/s speedup 4.03x` | `32768 tasks x 20 0.2199 s 2.981 Mops/s speedup 3.81x` |  |
| `yield n=8` | `32768 tasks x 20 0.0945 s 6.938 Mops/s speedup 7.74x` | `32768 tasks x 20 0.1223 s 5.361 Mops/s speedup 7.94x` | `32768 tasks x 20 0.1180 s 5.556 Mops/s speedup 7.10x` |  |
| `yield n=16` | `32768 tasks x 20 0.0486 s 13.488 Mops/s speedup 15.05x` | `32768 tasks x 20 0.0638 s 10.276 Mops/s speedup 15.22x` | - | not on macOS |
| `spawn n=1` | `1048575 nodes 0.3962 s 2.647 Mops/s speedup 1.00x` | `1048575 nodes 0.5040 s 2.080 Mops/s speedup 1.00x` | `1048575 nodes 0.3564 s 2.942 Mops/s speedup 1.00x` |  |
| `spawn n=2` | `1048575 nodes 0.2453 s 4.274 Mops/s speedup 1.61x` | `1048575 nodes 0.3395 s 3.088 Mops/s speedup 1.48x` | `1048575 nodes 0.2610 s 4.017 Mops/s speedup 1.37x` |  |
| `spawn n=4` | `1048575 nodes 0.1470 s 7.132 Mops/s speedup 2.69x` | `1048575 nodes 0.1895 s 5.534 Mops/s speedup 2.66x` | `1048575 nodes 0.1440 s 7.284 Mops/s speedup 2.48x` |  |
| `spawn n=8` | `1048575 nodes 0.1084 s 9.670 Mops/s speedup 3.65x` | `1048575 nodes 0.0996 s 10.524 Mops/s speedup 5.06x` | `1048575 nodes 0.0929 s 11.291 Mops/s speedup 3.84x` |  |
| `spawn n=16` | `1048575 nodes 0.0760 s 13.806 Mops/s speedup 5.22x` | `1048575 nodes 0.0622 s 16.863 Mops/s speedup 8.11x` | - | not on macOS |
| `pingpong n=1` | `1 pair x 50000 rt 0.0092 s 10.860 Mops/s speedup 1.00x rt latency 184 ns (local mailbox, no bus)` | `1 pair x 50000 rt 0.0153 s 6.544 Mops/s speedup 1.00x rt latency 306 ns (local mailbox, no bus)` | `1 pair x 50000 rt 0.0036 s 27.702 Mops/s speedup 1.00x rt latency 72 ns (local mailbox, no bus)` |  |
| `pingpong n=2` | `1 pair x 50000 rt 0.3676 s 0.272 Mops/s speedup 0.03x rt latency 7353 ns (via bus)` | `1 pair x 50000 rt 0.4775 s 0.209 Mops/s speedup 0.03x rt latency 9551 ns (via bus)` | `1 pair x 50000 rt 0.1984 s 0.504 Mops/s speedup 0.02x rt latency 3967 ns (via bus)` |  |
| `pingpong n=4` | `2 pairs x 50000 rt 0.1905 s 1.050 Mops/s speedup 0.10x rt latency 3811 ns (via bus)` | `2 pairs x 50000 rt 0.4984 s 0.401 Mops/s speedup 0.06x rt latency 9969 ns (via bus)` | `2 pairs x 50000 rt 0.6702 s 0.298 Mops/s speedup 0.01x rt latency 13405 ns (via bus)` |  |
| `pingpong n=8` | `4 pairs x 50000 rt 0.3371 s 1.187 Mops/s speedup 0.11x rt latency 6741 ns (via bus)` | `4 pairs x 50000 rt 0.4284 s 0.934 Mops/s speedup 0.14x rt latency 8568 ns (via bus)` | `4 pairs x 50000 rt 0.7561 s 0.529 Mops/s speedup 0.02x rt latency 15123 ns (via bus)` |  |
| `pingpong n=16` | `8 pairs x 50000 rt 0.5130 s 1.560 Mops/s speedup 0.14x rt latency 10260 ns (via bus)` | `8 pairs x 50000 rt 0.3754 s 2.131 Mops/s speedup 0.33x rt latency 7508 ns (via bus)` | - | not on macOS |
| `imbalance n=1` | `200000 tasks, steal on 0.4179 s 0.479 Mops/s speedup 1.00x` | `200000 tasks, steal on 0.5435 s 0.368 Mops/s speedup 1.00x` | `200000 tasks, steal on 0.4846 s 0.413 Mops/s speedup 1.00x` |  |
| `imbalance n=2` | `200000 tasks, steal on 0.2139 s 0.935 Mops/s speedup 1.95x steal off 0.4216 s (on/off 1.97x)` | `200000 tasks, steal on 0.2888 s 0.693 Mops/s speedup 1.88x steal off 0.5525 s (on/off 1.91x)` | `200000 tasks, steal on 0.2607 s 0.767 Mops/s speedup 1.86x steal off 0.4846 s (on/off 1.86x)` |  |
| `imbalance n=4` | `200000 tasks, steal on 0.1109 s 1.803 Mops/s speedup 3.77x steal off 0.4205 s (on/off 3.79x)` | `200000 tasks, steal on 0.1476 s 1.355 Mops/s speedup 3.68x steal off 0.5465 s (on/off 3.70x)` | `200000 tasks, steal on 0.1342 s 1.490 Mops/s speedup 3.61x steal off 0.4847 s (on/off 3.61x)` |  |
| `imbalance n=8` | `200000 tasks, steal on 0.0641 s 3.119 Mops/s speedup 6.52x steal off 0.4207 s (on/off 6.56x)` | `200000 tasks, steal on 0.0768 s 2.605 Mops/s speedup 7.08x steal off 0.5434 s (on/off 7.08x)` | `200000 tasks, steal on 0.0812 s 2.463 Mops/s speedup 5.97x steal off 0.4847 s (on/off 5.97x)` |  |
| `imbalance n=16` | `200000 tasks, steal on 0.0682 s 2.934 Mops/s speedup 6.13x steal off 0.4183 s (on/off 6.14x)` | `200000 tasks, steal on 0.0818 s 2.446 Mops/s speedup 6.65x steal off 0.5434 s (on/off 6.65x)` | - | not on macOS |
| **`---- unpaired (/u): no sync pair, the velo driver's ordinary cores; an idle core parks passive in a termination group ----`** | |  |  |  |
| `yield/u n=1` | `32768 tasks x 20 0.7349 s 0.892 Mops/s speedup 1.00x vs paired 0.99x idled-out 0/1` | `32768 tasks x 20 0.9481 s 0.691 Mops/s speedup 1.00x vs paired 1.02x idled-out 0/1` | `32768 tasks x 20 0.8138 s 0.805 Mops/s speedup 1.00x vs paired 1.03x idled-out 0/1` |  |
| `yield/u n=2` | `32768 tasks x 20 0.3673 s 1.784 Mops/s speedup 2.00x vs paired 1.01x idled-out 0/2` | `32768 tasks x 20 0.4816 s 1.361 Mops/s speedup 1.97x vs paired 0.99x idled-out 0/2` | `32768 tasks x 20 0.4201 s 1.560 Mops/s speedup 1.94x vs paired 1.00x idled-out 0/2` |  |
| `yield/u n=4` | `32768 tasks x 20 0.1831 s 3.579 Mops/s speedup 4.01x vs paired 1.01x idled-out 0/4` | `32768 tasks x 20 0.2431 s 2.695 Mops/s speedup 3.90x vs paired 0.99x idled-out 0/4` | `32768 tasks x 20 0.2202 s 2.977 Mops/s speedup 3.70x vs paired 1.00x idled-out 0/4` |  |
| `yield/u n=8` | `32768 tasks x 20 0.0957 s 6.850 Mops/s speedup 7.68x vs paired 0.99x idled-out 0/8` | `32768 tasks x 20 0.1215 s 5.395 Mops/s speedup 7.81x vs paired 1.01x idled-out 0/8` | `32768 tasks x 20 0.1176 s 5.574 Mops/s speedup 6.92x vs paired 1.00x idled-out 0/8` |  |
| `yield/u n=16` | `32768 tasks x 20 0.0498 s 13.172 Mops/s speedup 14.77x vs paired 0.98x idled-out 0/16` | `32768 tasks x 20 0.0630 s 10.404 Mops/s speedup 15.05x vs paired 1.01x idled-out 0/16` | - | not on macOS |
| `spawn/u n=1` | `1048575 nodes 0.3923 s 2.673 Mops/s speedup 1.00x vs paired 1.01x idled-out 0/1` | `1048575 nodes 0.4947 s 2.119 Mops/s speedup 1.00x vs paired 1.02x idled-out 0/1` | `1048575 nodes 0.3523 s 2.977 Mops/s speedup 1.00x vs paired 1.01x idled-out 0/1` |  |
| `spawn/u n=2` | `1048575 nodes 0.2344 s 4.474 Mops/s speedup 1.67x vs paired 1.05x idled-out 0/2` | `1048575 nodes 0.5085 s 2.062 Mops/s speedup 0.97x vs paired 0.67x idled-out 0/2` | `1048575 nodes 0.2424 s 4.325 Mops/s speedup 1.45x vs paired 1.08x idled-out 0/2` |  |
| `spawn/u n=4` | `1048575 nodes 0.1494 s 7.016 Mops/s speedup 2.63x vs paired 0.98x idled-out 0/4` | `1048575 nodes 0.1878 s 5.584 Mops/s speedup 2.63x vs paired 1.01x idled-out 0/4` | `1048575 nodes 0.1375 s 7.628 Mops/s speedup 2.56x vs paired 1.05x idled-out 0/4` |  |
| `spawn/u n=8` | `1048575 nodes 0.1169 s 8.973 Mops/s speedup 3.36x vs paired 0.93x idled-out 0/8` | `1048575 nodes 0.0987 s 10.627 Mops/s speedup 5.01x vs paired 1.01x idled-out 0/8` | `1048575 nodes 0.0952 s 11.018 Mops/s speedup 3.70x vs paired 0.98x idled-out 0/8` |  |
| `spawn/u n=16` | `1048575 nodes 0.0750 s 13.981 Mops/s speedup 5.23x vs paired 1.01x idled-out 0/16` | `1048575 nodes 0.0612 s 17.131 Mops/s speedup 8.08x vs paired 1.02x idled-out 0/16` | - | not on macOS |
| `pingpong/u n=1` | `1 pair x 50000 rt 0.0081 s 12.346 Mops/s speedup 1.00x vs paired 1.14x rt latency 162 ns (local mailbox, no bus)` | `1 pair x 50000 rt 0.0151 s 6.618 Mops/s speedup 1.00x vs paired 1.01x rt latency 302 ns (local mailbox, no bus)` | `1 pair x 50000 rt 0.0034 s 29.471 Mops/s speedup 1.00x vs paired 1.06x rt latency 68 ns (local mailbox, no bus)` |  |
| `pingpong/u n=2` | `1 pair x 50000 rt 0.0617 s 1.622 Mops/s speedup 0.13x vs paired 5.96x rt latency 1233 ns (via bus)` | `1 pair x 50000 rt 0.5360 s 0.187 Mops/s speedup 0.03x vs paired 0.89x rt latency 10720 ns (via bus)` | `1 pair x 50000 rt 0.0883 s 1.133 Mops/s speedup 0.04x vs paired 2.25x rt latency 1766 ns (via bus)` |  |
| `pingpong/u n=4` | `2 pairs x 50000 rt 0.1027 s 1.948 Mops/s speedup 0.16x vs paired 1.86x rt latency 2054 ns (via bus)` | `2 pairs x 50000 rt 0.3899 s 0.513 Mops/s speedup 0.08x vs paired 1.28x rt latency 7798 ns (via bus)` | `2 pairs x 50000 rt 0.1636 s 1.222 Mops/s speedup 0.04x vs paired 4.10x rt latency 3272 ns (via bus)` |  |
| `pingpong/u n=8` | `4 pairs x 50000 rt 0.1347 s 2.970 Mops/s speedup 0.24x vs paired 2.50x rt latency 2693 ns (via bus)` | `4 pairs x 50000 rt 0.4198 s 0.953 Mops/s speedup 0.14x vs paired 1.02x rt latency 8396 ns (via bus)` | `4 pairs x 50000 rt 0.2281 s 1.754 Mops/s speedup 0.06x vs paired 3.32x rt latency 4562 ns (via bus)` |  |
| `pingpong/u n=16` | `8 pairs x 50000 rt 0.2364 s 3.384 Mops/s speedup 0.27x vs paired 2.17x rt latency 4728 ns (via bus)` | `8 pairs x 50000 rt 0.3824 s 2.092 Mops/s speedup 0.32x vs paired 0.98x rt latency 7648 ns (via bus)` | - | not on macOS |
| `imbalance/u n=1` | `200000 tasks, steal on 0.4196 s 0.477 Mops/s speedup 1.00x vs paired 1.00x` | `200000 tasks, steal on 0.5450 s 0.367 Mops/s speedup 1.00x vs paired 1.00x` | `200000 tasks, steal on 0.4846 s 0.413 Mops/s speedup 1.00x vs paired 1.00x` |  |
| `imbalance/u n=2` | `200000 tasks, steal on 0.2139 s 0.935 Mops/s speedup 1.96x vs paired 1.00x steal off 0.4187 s (on/off 1.96x) idled-out 0/2` | `200000 tasks, steal on 0.2824 s 0.708 Mops/s speedup 1.93x vs paired 1.02x steal off 0.5468 s (on/off 1.94x) idled-out 0/2` | `200000 tasks, steal on 0.2616 s 0.765 Mops/s speedup 1.85x vs paired 1.00x steal off 0.4847 s (on/off 1.85x) idled-out 0/2` |  |
| `imbalance/u n=4` | `200000 tasks, steal on 0.1114 s 1.796 Mops/s speedup 3.77x vs paired 1.00x steal off 0.4198 s (on/off 3.77x) idled-out 0/4` | `200000 tasks, steal on 0.1460 s 1.370 Mops/s speedup 3.73x vs paired 1.01x steal off 0.5514 s (on/off 3.78x) idled-out 0/4` | `200000 tasks, steal on 0.1342 s 1.491 Mops/s speedup 3.61x vs paired 1.00x steal off 0.4847 s (on/off 3.61x) idled-out 0/4` |  |
| `imbalance/u n=8` | `200000 tasks, steal on 0.0668 s 2.996 Mops/s speedup 6.29x vs paired 0.96x steal off 0.4202 s (on/off 6.29x) idled-out 0/8` | `200000 tasks, steal on 0.0755 s 2.648 Mops/s speedup 7.22x vs paired 1.02x steal off 0.5434 s (on/off 7.20x) idled-out 0/8` | `200000 tasks, steal on 0.0808 s 2.474 Mops/s speedup 5.99x vs paired 1.00x steal off 0.4846 s (on/off 6.00x) idled-out 0/8` |  |
| `imbalance/u n=16` | `200000 tasks, steal on 0.0687 s 2.910 Mops/s speedup 6.10x vs paired 0.99x steal off 0.4193 s (on/off 6.10x) idled-out 0/16` | `200000 tasks, steal on 0.0748 s 2.673 Mops/s speedup 7.28x vs paired 1.09x steal off 0.5436 s (on/off 7.26x) idled-out 0/16` | - | not on macOS |
| **`bench_multicore: all results verified`** | |  |  |  |

## bench_collections

Collections: hashmap, spsc queue, mailbox, region.

Source: [Linux](linux/report.md) line 58; [Windows](windows/report.md) line 58; [macOS](macos/report.md) line 58.

| Row | Linux | Windows | macOS | Notes |
|---|---|---|---|---|
| `hashmap n=1000 insert` | `18.5 hit 4.5 miss 3.6 iterate 0.6 ns/op` | `68.3 hit 8.1 miss 6.3 iterate 1.3 ns/op` | `25.2 hit 5.3 miss 3.9 iterate 0.9 ns/op` |  |
| `hashmap n=10000 insert` | `19.7 hit 5.6 miss 5.2 iterate 0.7 ns/op` | `77.3 hit 9.7 miss 9.2 iterate 3.8 ns/op` | `14.9 hit 5.1 miss 4.3 iterate 1.0 ns/op` |  |
| `hashmap n=100000 insert` | `34.8 hit 8.1 miss 6.7 iterate 6.2 ns/op` | `110.4 hit 11.8 miss 10.1 iterate 9.1 ns/op` | `26.6 hit 5.3 miss 4.3 iterate 4.0 ns/op` |  |
| `hashmap n=1000000 insert` | `74.1 hit 18.1 miss 17.6 iterate 12.1 ns/op` | `171.6 hit 41.5 miss 38.8 iterate 17.0 ns/op` | `36.6 hit 9.7 miss 8.4 iterate 7.0 ns/op` |  |
| `spsc single-thread push+pop` | `0.9 ns/pair` | `1.4 ns/pair` | `2.6 ns/pair` |  |
| `spsc cross-thread (2 OS) push+pop` | `5.8 ns/item` | `12.2 ns/item` | `49.7 ns/item` |  |
| `mailbox ring (capacity` | `1024 ) push+pop 1.0 ns/pair` | `1024 ) push+pop 2.3 ns/pair` | `1024 ) push+pop 0.6 ns/pair` |  |
| `region` | `1 chunk(s) of 512 B create+fill+destroy 27.0 ns/region` | `1 chunk(s) of 512 B create+fill+destroy 94.4 ns/region` | `1 chunk(s) of 512 B create+fill+destroy 32.5 ns/region` |  |
| `region` | `8 chunk(s) of 512 B create+fill+destroy 130.8 ns/region` | `8 chunk(s) of 512 B create+fill+destroy 442.0 ns/region` | `8 chunk(s) of 512 B create+fill+destroy 195.2 ns/region` |  |
| **`bench_collections: all results verified`** | |  |  |  |

## bench_bulk

Bulk insert into a ptrie map.

Source: [Linux](linux/report.md) line 28; [Windows](windows/report.md) line 28; [macOS](macos/report.md) line 28.

| Row | Linux | Windows | macOS | Notes |
|---|---|---|---|---|
| `into M=10000 N=1000 single` | `147.2 ns/key` | `477.7 ns/key` | `340.8 ns/key` |  |
| `into M=10000 N=1000 auto` | `127.2 ns/key` | `275.8 ns/key` | `228.9 ns/key` |  |
| `into M=10000 N=1000 attempt` | `101.9 ns/key` | `237.7 ns/key` | `190.6 ns/key` |  |
| `into M=10000 N=1000 merge_walk` | `142.5 ns/key` | `248.6 ns/key` | `196.6 ns/key` |  |
| `into M=10000 N=1000 rebuild` | `353.1 ns/key` | `712.9 ns/key` | `545.4 ns/key` |  |
| `into M=10000 N=20000 single` | `149.9 ns/key` | `294.8 ns/key` | `266.1 ns/key` |  |
| `into M=10000 N=20000 auto` | `107.1 ns/key` | `160.2 ns/key` | `119.7 ns/key` |  |
| `into M=10000 N=20000 attempt` | `101.4 ns/key` | `183.6 ns/key` | `145.0 ns/key` |  |
| `into M=10000 N=20000 merge_walk` | `98.4 ns/key` | `151.8 ns/key` | `99.2 ns/key` |  |
| `into M=10000 N=20000 rebuild` | `104.7 ns/key` | `178.4 ns/key` | `104.7 ns/key` |  |
| `sets M=20000 overlap=50% union single` | `1.74 ms` | `3.36 ms` | `1.98 ms` |  |
| `sets M=20000 overlap=50% union auto` | `0.71 ms` | `1.43 ms` | `0.67 ms` |  |
| `sets M=20000 overlap=50% union attempt` | `1.19 ms` | `2.62 ms` | `1.27 ms` |  |
| `sets M=20000 overlap=50% union merge_walk` | `0.67 ms` | `1.41 ms` | `0.55 ms` |  |
| `sets M=20000 overlap=50% union rebuild` | `0.76 ms` | `1.83 ms` | `0.58 ms` |  |
| `sets M=20000 overlap=50% intersect single` | `1.83 ms` | `3.65 ms` | `1.49 ms` |  |
| `sets M=20000 overlap=50% intersect auto` | `0.50 ms` | `1.26 ms` | `0.38 ms` |  |
| `sets M=20000 overlap=50% intersect attempt` | `1.21 ms` | `2.56 ms` | `1.13 ms` |  |
| `sets M=20000 overlap=50% intersect rebuild` | `0.47 ms` | `1.32 ms` | `0.36 ms` |  |
| `sets M=20000 overlap=50% difference single` | `1.66 ms` | `3.20 ms` | `1.40 ms` |  |
| `sets M=20000 overlap=50% difference auto` | `0.47 ms` | `1.24 ms` | `0.38 ms` |  |
| `sets M=20000 overlap=50% difference attempt` | `1.13 ms` | `2.35 ms` | `1.00 ms` |  |
| `sets M=20000 overlap=50% difference rebuild` | `0.46 ms` | `1.20 ms` | `0.37 ms` |  |
| `into M=10000 N=500 single` | `144.3 ns/key` | `288.7 ns/key` | `135.5 ns/key` |  |
| `into M=10000 N=500 auto` | `118.1 ns/key` | `231.2 ns/key` | `111.9 ns/key` |  |

## bench_ptrie

ptrie: insert, find, walk, replace, reclaim.

Source: [Linux](linux/report.md) line 486; [Windows](windows/report.md) line 454; [macOS](macos/report.md) line 478.

| Row | Linux | Windows | macOS | Notes |
|---|---|---|---|---|
| **`ptrie benchmark (WIDTH=6) N=500000 keys M=1000000 churn ops (bare thread)`** | |  |  |  |
| `insert :` | `188.3 ns/op 5.31 M/s (with GC) ~29 live bytes/key` | `373.1 ns/op 2.68 M/s (with GC) ~31 live bytes/key` | `193.1 ns/op 5.18 M/s (with GC) ~31944 live bytes/key` |  |
| `find hit :` | `35.0 ns/find 28.59 M/s` | `89.8 ns/find 11.13 M/s` | `20.6 ns/find 48.49 M/s` |  |
| `find miss:` | `21.1 ns/find 47.47 M/s` | `44.4 ns/find 22.53 M/s` | `14.9 ns/find 66.93 M/s` |  |
| `walk :` | `4.5 ns/entry 221.45 M/s` | `10.1 ns/entry 99.02 M/s` | `3.4 ns/entry 292.23 M/s` |  |
| `replace :` | `193.6 ns/op 5.17 M/s (with GC; reclaim is 41.0 ns/op of that)` | `450.0 ns/op 2.22 M/s (with GC; reclaim is 89.7 ns/op of that)` | `165.3 ns/op 6.05 M/s (with GC; reclaim is 29.1 ns/op of that)` |  |
| `reclaim :` | `10482.3 ns/call over 3907 calls, steady pending ~1328 nodes` | `22947.9 ns/call over 3907 calls, steady pending ~1328 nodes` | `7445.6 ns/call over 3907 calls, steady pending ~1328 nodes` |  |
| `insert :` | `315.0 ns/op 3.17 M/s (compute only, no GC)` | `662.2 ns/op 1.51 M/s (compute only, no GC)` | `203.8 ns/op 4.91 M/s (compute only, no GC)` |  |
| **`allocation traffic (malloc+free of 48-byte node blocks):`** | |  |  |  |
| (starts `2`, #1) | `2 pairs/op : 4.7 ns/op` | `2 pairs/op : 55.5 ns/op` | `2 pairs/op : 5.7 ns/op` |  |
| (starts `4`, #1) | `4 pairs/op : 9.1 ns/op` | `4 pairs/op : 110.2 ns/op` | `4 pairs/op : 5.7 ns/op` |  |
| (starts `6`, #1) | `6 pairs/op : 13.5 ns/op` | `6 pairs/op : 177.1 ns/op` | `6 pairs/op : 5.5 ns/op` |  |
| (starts `8`, #1) | `8 pairs/op : 18.0 ns/op` | `8 pairs/op : 226.3 ns/op` | `8 pairs/op : 5.5 ns/op` |  |
| **`(a build/replace path-copies ~4 nodes for N=500000; compare to replace ns/op above)`** | |  |  |  |
| **`interpretation (is Phase 4 warranted?):`** | |  |  |  |
| `- reclamation is` | `21% of write cost (freeing scattered nodes);` | `20% of write cost (freeing scattered nodes);` | `18% of write cost (freeing scattered nodes);` |  |
| `an arena with bulk reset is where Phase` | `4 would help writes.` | `4 would help writes.` | `4 would help writes.` |  |
| **`- live overhead ~31944 bytes/key -> memory is NOT a concern,`** | |  |  | not on Linux, Windows |
| **`- live overhead ~31 bytes/key -> memory is NOT a concern,`** | |  |  | not on Linux, macOS |
| **`- live overhead ~29 bytes/key -> memory is NOT a concern,`** | |  |  | not on Windows, macOS |
| **`so compaction for footprint is not justified.`** | |  |  |  |
| **`- reads allocate nothing; their cost is cache misses per level,`** | |  |  |  |
| **`addressed by a wider WIDTH (fewer levels), not the allocator.`** | |  |  |  |

## bench_ptrie_writers

ptrie: concurrent writers.

Source: [Linux](linux/report.md) line 950; [Windows](windows/report.md) line 918; [macOS](macos/report.md) line 942.

| Row | Linux | Windows | macOS | Notes |
|---|---|---|---|---|
| `writers S=4 N=20000 M=20000 own build` | `9.791 Mops/s 8.2 ms` | `9.077 Mops/s 8.8 ms` | `7.265 Mops/s 11.0 ms` |  |
| `writers S=4 N=20000 M=20000 own replace` | `11.325 Mops/s 7.1 ms` | `9.032 Mops/s 8.9 ms` | `7.702 Mops/s 10.4 ms` |  |
| `writers S=4 N=20000 M=20000 own destroy` | `808.898 Mops/s 0.1 ms` | `544.218 Mops/s 0.1 ms` | `410.257 Mops/s 0.2 ms` |  |
| `writers peak RSS` | `15700 KB, after 15536 KB` | `19856 KB, after 0 KB` | `24051712 KB, after 0 KB` |  |

## bench_ptrie_attempts

ptrie: commit attempts under contention.

Source: [Linux](linux/report.md) line 519; [Windows](windows/report.md) line 487; [macOS](macos/report.md) line 511.

| Row | Linux | Windows | macOS | Notes |
|---|---|---|---|---|
| `bench_ptrie_attempts: scale` | `100%, up to 8 writers` | `100%, up to 8 writers` | `100%, up to 8 writers` |  |
| **`bench_ptrie_attempts: load1 n/a at start`** | |  |  | not on Linux |
| `bench_ptrie_attempts: load1` | `1.93 at start` | - | - | not on Windows, macOS |
| **`` one attempt = `body` reads + one increment of a shared counter; a re-run takes the commit gate ``** | |  |  |  |
| **`body W commits holds hold-mean-ns hold-max-ns reruns/c limbo-pk commits/s`** | |  |  |  |
| (starts `1`, #1) | `1 1 20000 0 0 0 0.000 64 6182359` | `1 1 20000 0 0 0 0.000 64 2760524` | `1 1 20000 0 0 0 0.000 64 4737278` |  |
| (starts `1`, #2) | `1 2 40000 27387 187 14790 0.685 172 4572526` | `1 2 40000 35906 342 7900 0.898 512 2163074` | `1 2 40000 19359 306 6542 0.484 192 3259829` |  |
| (starts `1`, #3) | `1 4 80000 79029 424 30790 0.988 240 1757409` | `1 4 80000 79745 387 5300 0.997 128 2022091` | `1 4 80000 41148 233 7917 0.514 252 3883040` |  |
| (starts `1`, #4) | `1 8 160000 155456 399 12850 0.972 274 1795878` | `1 8 160000 154609 451 97400 0.966 2158 1774938` | `1 8 160000 49290 322 13583 0.308 378 3822603` |  |
| (starts `64`, #1) | `64 1 4000 0 0 0 0.000 64 846203` | `64 1 4000 0 0 0 0.000 64 365380` | `64 1 4000 0 0 0 0.000 64 1309561` |  |
| (starts `64`, #2) | `64 2 8000 7853 1444 15390 0.982 128 500381` | `64 2 8000 7945 2699 11600 0.993 128 298076` | `64 2 8000 7872 904 5125 0.984 128 933035` |  |
| (starts `64`, #3) | `64 4 16000 15955 1322 32920 0.997 126 692908` | `64 4 16000 15949 2795 12300 0.997 114 336462` | `64 4 16000 15919 1181 8083 0.995 128 725032` |  |
| (starts `64`, #4) | `64 8 32000 31956 1563 16440 0.999 128 564755` | `64 8 32000 31697 3269 189100 0.991 256 292749` | `64 8 32000 31096 1718 11583 0.972 124 466364` |  |
| (starts `10000`, #1) | `10000 1 100 0 0 0 0.000 64 9523` | `10000 1 100 0 0 0 0.000 64 4579` | `10000 1 100 0 0 0 0.000 64 14678` |  |
| (starts `10000`, #2) | `10000 2 200 199 103647 225861 0.995 128 7958` | `10000 2 200 199 211675 289000 0.995 128 4010` | `10000 2 200 199 66901 83208 0.995 128 12823` |  |
| (starts `10000`, #3) | `10000 4 400 397 102709 123571 0.993 128 9643` | `10000 4 400 399 215962 873600 0.998 128 4405` | `10000 4 400 399 93060 128958 0.998 126 10790` |  |
| (starts `10000`, #4) | `10000 8 800 799 104555 216971 0.999 126 9527` | `10000 8 800 798 252282 558600 0.998 124 3925` | `10000 8 800 799 128217 215916 0.999 126 7818` |  |
| **`bench_ptrie_attempts: load1 n/a at end`** | |  |  | not on Linux |
| `bench_ptrie_attempts: load1` | `1.93 at end` | - | - | not on Windows, macOS |

## bench_ptrie_census

ptrie: node layout census (counts, not times).

Source: [Linux](linux/report.md) line 541; [Windows](windows/report.md) line 509; [macOS](macos/report.md) line 533.

| Row | Linux | Windows | macOS | Notes |
|---|---|---|---|---|
| `ptrie cluster census: WIDTH=6,` | `16-byte header, 8-byte child word` | `16-byte header, 8-byte child word` | `16-byte header, 8-byte child word` |  |
| **`each (a)-(c) row is an alternative against today's layout; the rows are not additive`** | |  |  |  |
| **`== seq ints (N=1000): 1 tries, 1000 keys, 17 nodes, 8.4 node B/key, 59.76 children/node`** | |  |  |  |
| `sparse (1-2 children)` | `0.0% dense (missing <= 2) 88.2% leaf nodes 94.1%` | `0.0% dense (missing <= 2) 88.2% leaf nodes 94.1%` | `0.0% dense (missing <= 2) 88.2% leaf nodes 94.1%` |  |
| `children` | `1:0.0% 2:0.0% 3-4:0.0% 5-8:0.0% 9-16:5.9% 17-32:0.0% 33-64:94.1%` | `1:0.0% 2:0.0% 3-4:0.0% 5-8:0.0% 9-16:5.9% 17-32:0.0% 33-64:94.1%` | `1:0.0% 2:0.0% 3-4:0.0% 5-8:0.0% 9-16:5.9% 17-32:0.0% 33-64:94.1%` |  |
| `prefix len` | `0:94.1% 9:5.9%` | `0:94.1% 9:5.9%` | `0:94.1% 9:5.9%` |  |
| `no prefix` | `94.1%, all-zero prefix 0.0% of nodes` | `94.1%, all-zero prefix 0.0% of nodes` | `94.1%, all-zero prefix 0.0% of nodes` |  |
| `full` | `15, missing-1 0, missing-2 0` | `15, missing-1 0, missing-2 0` | `15, missing-1 0, missing-2 0` |  |
| `(b) n/a at WIDTH=6: the bitmap alone is` | `64 bits` | `64 bits` | `64 bits` |  |
| `(c) bitmap-free one-word header:` | `15 dense + 0 list nodes, saves 1.4%` | `15 dense + 0 list nodes, saves 1.4%` | `15 dense + 0 list nodes, saves 1.4%` |  |
| `(a) L1 expanded child:` | `0 parents fold 0 children, saves 0.0% (largest parent 0 B)` | `0 parents fold 0 children, saves 0.0% (largest parent 0 B)` | `0 parents fold 0 children, saves 0.0% (largest parent 0 B)` |  |
| `(a) L2 inline pair:` | `0 parents fold 0 children, saves 0.0% (largest parent 0 B)` | `0 parents fold 0 children, saves 0.0% (largest parent 0 B)` | `0 parents fold 0 children, saves 0.0% (largest parent 0 B)` |  |
| `inline:` | `0 keys (0.0%) in 0 nodes` | `0 keys (0.0%) in 0 nodes` | `0 keys (0.0%) in 0 nodes` |  |
| `node bytes: headers` | `3.2% (0.27 B/key), datamap 0.0% (0.00), inline entries 0.0% (0.00), child pointers 1.5% (0.13),` | `3.2% (0.27 B/key), datamap 0.0% (0.00), inline entries 0.0% (0.00), child pointers 1.5% (0.13),` | `3.2% (0.27 B/key), datamap 0.0% (0.00), inline entries 0.0% (0.00), child pointers 1.5% (0.13),` |  |
| `deepest entries` | `95.2% (8.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `95.2% (8.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `95.2% (8.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` |  |
| `(o) node bytes as malloc chunks` | `8.67 B/key (+3.2%: a header-free region saves 3.1% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 8.34 B/key (-0.8% vs node B/key); with a 12-byte header too 8.34 B/key (-0.7% vs node B/key, 1 of 17 nodes wide)` | `8.67 B/key (+3.2%: a header-free region saves 3.1% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 8.34 B/key (-0.8% vs node B/key); with a 12-byte header too 8.34 B/key (-0.7% vs node B/key, 1 of 17 nodes wide)` | `8.67 B/key (+3.2%: a header-free region saves 3.1% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 8.34 B/key (-0.8% vs node B/key); with a 12-byte header too 8.34 B/key (-0.7% vs node B/key, 1 of 17 nodes wide)` |  |
| `(d)` | `4-byte child words: 16 words, saves 0.8%` | `4-byte child words: 16 words, saves 0.8%` | `4-byte child words: 16 words, saves 0.8%` |  |
| `(e) variable-width child offsets:` | `1 nodes, saves 1.0% (no width tag counted)` | `1 nodes, saves 1.0% (no width tag counted)` | `1 nodes, saves 1.0% (no width tag counted)` |  |
| `width` | `3B:100.0%` | `3B:100.0%` | `3B:100.0%` |  |
| `(f) inline key suffix:` | `0 entries in 0 nodes, saves 0.0% (no width tag counted)` | `0 entries in 0 nodes, saves 0.0% (no width tag counted)` | `0 entries in 0 nodes, saves 0.0% (no width tag counted)` |  |
| `(kb) buckets of` | `2..2 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` | `2..2 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` | `2..2 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` |  |
| `(kb) buckets of` | `2..4 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` | `2..4 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` | `2..4 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` |  |
| `(kb) buckets of` | `2..8 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` | `2..8 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` | `2..8 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` |  |
| `(kb) buckets of` | `2..16 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` | `2..16 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` | `2..16 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` |  |
| **`== seq ints (N=1000000): 1 tries, 1000000 keys, 15875 nodes, 8.4 node B/key, 63.99 children/node`** | |  |  |  |
| `sparse (1-2 children)` | `0.0% dense (missing <= 2) 100.0% leaf nodes 98.4%` | `0.0% dense (missing <= 2) 100.0% leaf nodes 98.4%` | `0.0% dense (missing <= 2) 100.0% leaf nodes 98.4%` |  |
| `children` | `1:0.0% 2:0.0% 3-4:0.0% 5-8:0.0% 9-16:0.0% 17-32:0.0% 33-64:100.0%` | `1:0.0% 2:0.0% 3-4:0.0% 5-8:0.0% 9-16:0.0% 17-32:0.0% 33-64:100.0%` | `1:0.0% 2:0.0% 3-4:0.0% 5-8:0.0% 9-16:0.0% 17-32:0.0% 33-64:100.0%` |  |
| `prefix len` | `0:100.0% 7:0.0%` | `0:100.0% 7:0.0%` | `0:100.0% 7:0.0%` |  |
| `no prefix` | `100.0%, all-zero prefix 0.0% of nodes` | `100.0%, all-zero prefix 0.0% of nodes` | `100.0%, all-zero prefix 0.0% of nodes` |  |
| `full` | `15872, missing-1 0, missing-2 0` | `15872, missing-1 0, missing-2 0` | `15872, missing-1 0, missing-2 0` |  |
| `(b) n/a at WIDTH=6: the bitmap alone is` | `64 bits` | `64 bits` | `64 bits` |  |
| `(c) bitmap-free one-word header:` | `15872 dense + 0 list nodes, saves 1.5%` | `15872 dense + 0 list nodes, saves 1.5%` | `15872 dense + 0 list nodes, saves 1.5%` |  |
| `(a) L1 expanded child:` | `0 parents fold 0 children, saves 0.0% (largest parent 0 B)` | `0 parents fold 0 children, saves 0.0% (largest parent 0 B)` | `0 parents fold 0 children, saves 0.0% (largest parent 0 B)` |  |
| `(a) L2 inline pair:` | `0 parents fold 0 children, saves 0.0% (largest parent 0 B)` | `0 parents fold 0 children, saves 0.0% (largest parent 0 B)` | `0 parents fold 0 children, saves 0.0% (largest parent 0 B)` |  |
| `inline:` | `0 keys (0.0%) in 0 nodes` | `0 keys (0.0%) in 0 nodes` | `0 keys (0.0%) in 0 nodes` |  |
| `node bytes: headers` | `3.0% (0.25 B/key), datamap 0.0% (0.00), inline entries 0.0% (0.00), child pointers 1.5% (0.13),` | `3.0% (0.25 B/key), datamap 0.0% (0.00), inline entries 0.0% (0.00), child pointers 1.5% (0.13),` | `3.0% (0.25 B/key), datamap 0.0% (0.00), inline entries 0.0% (0.00), child pointers 1.5% (0.13),` |  |
| `deepest entries` | `95.5% (8.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `95.5% (8.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `95.5% (8.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` |  |
| `(o) node bytes as malloc chunks` | `8.63 B/key (+3.0%: a header-free region saves 2.9% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 8.32 B/key (-0.8% vs node B/key); with a 12-byte header too 8.32 B/key (-0.8% vs node B/key, 1 of 15875 nodes wide)` | `8.63 B/key (+3.0%: a header-free region saves 2.9% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 8.32 B/key (-0.8% vs node B/key); with a 12-byte header too 8.32 B/key (-0.8% vs node B/key, 1 of 15875 nodes wide)` | `8.63 B/key (+3.0%: a header-free region saves 2.9% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 8.32 B/key (-0.8% vs node B/key); with a 12-byte header too 8.32 B/key (-0.8% vs node B/key, 1 of 15875 nodes wide)` |  |
| `(d)` | `4-byte child words: 15874 words, saves 0.8%` | `4-byte child words: 15874 words, saves 0.8%` | `4-byte child words: 15874 words, saves 0.8%` |  |
| `(e) variable-width child offsets:` | `250 nodes, saves 0.9% (no width tag counted)` | `250 nodes, saves 0.9% (no width tag counted)` | `250 nodes, saves 0.9% (no width tag counted)` |  |
| `width` | `3B:96.0% 4B:4.0%` | `3B:96.0% 4B:4.0%` | `3B:96.0% 4B:4.0%` |  |
| `(f) inline key suffix:` | `0 entries in 0 nodes, saves 0.0% (no width tag counted)` | `0 entries in 0 nodes, saves 0.0% (no width tag counted)` | `0 entries in 0 nodes, saves 0.0% (no width tag counted)` |  |
| `(kb) buckets of` | `2..2 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` | `2..2 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` | `2..2 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` |  |
| `(kb) buckets of` | `2..4 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` | `2..4 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` | `2..4 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` |  |
| `(kb) buckets of` | `2..8 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` | `2..8 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` | `2..8 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` |  |
| `(kb) buckets of` | `2..16 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` | `2..16 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` | `2..16 keys: 0 buckets hold 0 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` |  |
| **`== random ints (N=1000): 1 tries, 1000 keys, 287 nodes, 25.2 node B/key, 4.48 children/node`** | |  |  |  |
| `sparse (1-2 children)` | `69.3% dense (missing <= 2) 0.3% leaf nodes 0.0%` | `69.3% dense (missing <= 2) 0.3% leaf nodes 0.0%` | `69.3% dense (missing <= 2) 0.3% leaf nodes 0.0%` |  |
| `children` | `1:0.0% 2:69.3% 3-4:23.7% 5-8:1.0% 9-16:0.3% 17-32:0.3% 33-64:5.2%` | `1:0.0% 2:69.3% 3-4:23.7% 5-8:1.0% 9-16:0.3% 17-32:0.3% 33-64:5.2%` | `1:0.0% 2:69.3% 3-4:23.7% 5-8:1.0% 9-16:0.3% 17-32:0.3% 33-64:5.2%` |  |
| `prefix len` | `0:99.7% 1:0.3%` | `0:99.7% 1:0.3%` | `0:99.7% 1:0.3%` |  |
| `no prefix` | `99.7%, all-zero prefix 0.0% of nodes` | `99.7%, all-zero prefix 0.0% of nodes` | `99.7%, all-zero prefix 0.0% of nodes` |  |
| `full` | `1, missing-1 0, missing-2 0` | `1, missing-1 0, missing-2 0` | `1, missing-1 0, missing-2 0` |  |
| `(b) n/a at WIDTH=6: the bitmap alone is` | `64 bits` | `64 bits` | `64 bits` |  |
| `(c) bitmap-free one-word header:` | `1 dense + 199 list nodes, saves 6.4%` | `1 dense + 199 list nodes, saves 6.4%` | `1 dense + 199 list nodes, saves 6.4%` |  |
| `(a) L1 expanded child:` | `20 parents fold 262 children, saves 24.3% (largest parent 1408 B)` | `20 parents fold 262 children, saves 24.3% (largest parent 1408 B)` | `20 parents fold 262 children, saves 24.3% (largest parent 1408 B)` |  |
| `(a) L2 inline pair:` | `20 parents fold 197 children, saves 24.4% (largest parent 976 B)` | `20 parents fold 197 children, saves 24.4% (largest parent 976 B)` | `20 parents fold 197 children, saves 24.4% (largest parent 976 B)` |  |
| `inline:` | `1000 keys (100.0%) in 286 nodes` | `1000 keys (100.0%) in 286 nodes` | `1000 keys (100.0%) in 286 nodes` |  |
| `node bytes: headers` | `18.2% (4.59 B/key), datamap 9.1% (2.29), inline entries 63.6% (16.00), child pointers 9.1% (2.29),` | `18.2% (4.59 B/key), datamap 9.1% (2.29), inline entries 63.6% (16.00), child pointers 9.1% (2.29),` | `18.2% (4.59 B/key), datamap 9.1% (2.29), inline entries 63.6% (16.00), child pointers 9.1% (2.29),` |  |
| `deepest entries` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` |  |
| `(o) node bytes as malloc chunks` | `27.57 B/key (+9.5%: a header-free region saves 8.7% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 24.07 B/key (-4.4% vs node B/key); with a 12-byte header too 23.98 B/key (-4.7% vs node B/key, 0 of 287 nodes wide)` | `27.57 B/key (+9.5%: a header-free region saves 8.7% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 24.07 B/key (-4.4% vs node B/key); with a 12-byte header too 23.98 B/key (-4.7% vs node B/key, 0 of 287 nodes wide)` | `27.57 B/key (+9.5%: a header-free region saves 8.7% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 24.07 B/key (-4.4% vs node B/key); with a 12-byte header too 23.98 B/key (-4.7% vs node B/key, 0 of 287 nodes wide)` |  |
| `(d)` | `4-byte child words: 286 words, saves 4.5%` | `4-byte child words: 286 words, saves 4.5%` | `4-byte child words: 286 words, saves 4.5%` |  |
| `(e) variable-width child offsets:` | `21 nodes, saves 5.4% (no width tag counted)` | `21 nodes, saves 5.4% (no width tag counted)` | `21 nodes, saves 5.4% (no width tag counted)` |  |
| `width` | `3B:81.0% 4B:19.0%` | `3B:81.0% 4B:19.0%` | `3B:81.0% 4B:19.0%` |  |
| `(f) inline key suffix:` | `1000 entries in 286 nodes, saves 6.5% (no width tag counted)` | `1000 entries in 286 nodes, saves 6.5% (no width tag counted)` | `1000 entries in 286 nodes, saves 6.5% (no width tag counted)` |  |
| `key bytes` | `6B:94.4% 7B:5.6%` | `6B:94.4% 7B:5.6%` | `6B:94.4% 7B:5.6%` |  |
| `(f) padded: suffixes padded to a word: saves` | `1.8%` | `1.8%` | `1.8%` |  |
| `(f) dynamic: per-node suffix width, padded: saves` | `1.8%` | `1.8%` | `1.8%` |  |
| `width` | `6B:94.4% 7B:5.6%` | `6B:94.4% 7B:5.6%` | `6B:94.4% 7B:5.6%` |  |
| `(kb) buckets of` | `2..2 keys: 197 buckets hold 394 keys (39.4%), net saves 12.5% of node + bucket bytes (3.15 B/key; lost 0.0%)` | `2..2 keys: 197 buckets hold 394 keys (39.4%), net saves 12.5% of node + bucket bytes (3.15 B/key; lost 0.0%)` | `2..2 keys: 197 buckets hold 394 keys (39.4%), net saves 12.5% of node + bucket bytes (3.15 B/key; lost 0.0%)` |  |
| `tag bytes` | `6B:2.0% 7B:98.0%` | `6B:2.0% 7B:98.0%` | `6B:2.0% 7B:98.0%` |  |
| `(kb) buckets of` | `2..4 keys: 263 buckets hold 614 keys (61.4%), net saves 17.1% of node + bucket bytes (4.30 B/key; lost 0.0%)` | `2..4 keys: 263 buckets hold 614 keys (61.4%), net saves 17.1% of node + bucket bytes (4.30 B/key; lost 0.0%)` | `2..4 keys: 263 buckets hold 614 keys (61.4%), net saves 17.1% of node + bucket bytes (4.30 B/key; lost 0.0%)` |  |
| `tag bytes` | `6B:0.4% 7B:99.6%` | `6B:0.4% 7B:99.6%` | `6B:0.4% 7B:99.6%` |  |
| `(kb) buckets of` | `2..8 keys: 266 buckets hold 633 keys (63.3%), net saves 17.4% of node + bucket bytes (4.38 B/key; lost 0.0%)` | `2..8 keys: 266 buckets hold 633 keys (63.3%), net saves 17.4% of node + bucket bytes (4.38 B/key; lost 0.0%)` | `2..8 keys: 266 buckets hold 633 keys (63.3%), net saves 17.4% of node + bucket bytes (4.38 B/key; lost 0.0%)` |  |
| `tag bytes` | `7B:100.0%` | `7B:100.0%` | `7B:100.0%` |  |
| `(kb) buckets of` | `2..16 keys: 266 buckets hold 633 keys (63.3%), net saves 17.4% of node + bucket bytes (4.38 B/key; lost 0.0%)` | `2..16 keys: 266 buckets hold 633 keys (63.3%), net saves 17.4% of node + bucket bytes (4.38 B/key; lost 0.0%)` | `2..16 keys: 266 buckets hold 633 keys (63.3%), net saves 17.4% of node + bucket bytes (4.38 B/key; lost 0.0%)` |  |
| `tag bytes` | `7B:100.0%` | `7B:100.0%` | `7B:100.0%` |  |
| **`== random ints (N=1000000): 1 tries, 1000000 keys, 168601 nodes, 21.4 node B/key, 6.93 children/node`** | |  |  |  |
| `sparse (1-2 children)` | `56.1% dense (missing <= 2) 0.6% leaf nodes 0.0%` | `56.1% dense (missing <= 2) 0.6% leaf nodes 0.0%` | `56.1% dense (missing <= 2) 0.6% leaf nodes 0.0%` |  |
| `children` | `1:0.0% 2:56.1% 3-4:4.5% 5-8:2.1% 9-16:29.6% 17-32:7.2% 33-64:0.6%` | `1:0.0% 2:56.1% 3-4:4.5% 5-8:2.1% 9-16:29.6% 17-32:7.2% 33-64:0.6%` | `1:0.0% 2:56.1% 3-4:4.5% 5-8:2.1% 9-16:29.6% 17-32:7.2% 33-64:0.6%` |  |
| `prefix len` | `0:99.1% 1:0.9% 2:0.0%` | `0:99.1% 1:0.9% 2:0.0%` | `0:99.1% 1:0.9% 2:0.0%` |  |
| `no prefix` | `99.1%, all-zero prefix 0.0% of nodes` | `99.1%, all-zero prefix 0.0% of nodes` | `99.1%, all-zero prefix 0.0% of nodes` |  |
| `full` | `1041, missing-1 0, missing-2 0` | `1041, missing-1 0, missing-2 0` | `1041, missing-1 0, missing-2 0` |  |
| `(b) n/a at WIDTH=6: the bitmap alone is` | `64 bits` | `64 bits` | `64 bits` |  |
| `(c) bitmap-free one-word header:` | `1041 dense + 94531 list nodes, saves 3.6%` | `1041 dense + 94531 list nodes, saves 3.6%` | `1041 dense + 94531 list nodes, saves 3.6%` |  |
| `(a) L1 expanded child:` | `51897 parents fold 100184 children, saves 9.3% (largest parent 640 B)` | `51897 parents fold 100184 children, saves 9.3% (largest parent 640 B)` | `51897 parents fold 100184 children, saves 9.3% (largest parent 640 B)` |  |
| `(a) L2 inline pair:` | `50544 parents fold 94218 children, saves 12.2% (largest parent 560 B)` | `50544 parents fold 94218 children, saves 12.2% (largest parent 560 B)` | `50544 parents fold 94218 children, saves 12.2% (largest parent 560 B)` |  |
| `inline:` | `1000000 keys (100.0%) in 167560 nodes` | `1000000 keys (100.0%) in 167560 nodes` | `1000000 keys (100.0%) in 167560 nodes` |  |
| `node bytes: headers` | `12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),` | `12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),` | `12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),` |  |
| `deepest entries` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` |  |
| `(o) node bytes as malloc chunks` | `23.00 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.84 B/key (-2.6% vs node B/key); with a 12-byte header too 20.59 B/key (-3.7% vs node B/key, 0 of 168601 nodes wide)` | `23.00 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.84 B/key (-2.6% vs node B/key); with a 12-byte header too 20.59 B/key (-3.7% vs node B/key, 0 of 168601 nodes wide)` | `23.00 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.84 B/key (-2.6% vs node B/key); with a 12-byte header too 20.59 B/key (-3.7% vs node B/key, 0 of 168601 nodes wide)` |  |
| `(d)` | `4-byte child words: 168600 words, saves 3.2%` | `4-byte child words: 168600 words, saves 3.2%` | `4-byte child words: 168600 words, saves 3.2%` |  |
| `(e) variable-width child offsets:` | `53314 nodes, saves 3.3% (no width tag counted)` | `53314 nodes, saves 3.3% (no width tag counted)` | `53314 nodes, saves 3.3% (no width tag counted)` |  |
| `width` | `1B:0.0% 2B:0.1% 3B:28.3% 4B:71.6%` | `1B:0.0% 2B:0.1% 3B:28.3% 4B:71.6%` | `1B:0.0% 2B:0.1% 3B:28.3% 4B:71.6%` |  |
| `(f) inline key suffix:` | `1000000 entries in 167560 nodes, saves 10.4% (no width tag counted)` | `1000000 entries in 167560 nodes, saves 10.4% (no width tag counted)` | `1000000 entries in 167560 nodes, saves 10.4% (no width tag counted)` |  |
| `key bytes` | `3B:0.0% 4B:1.1% 5B:59.8% 6B:39.1%` | `3B:0.0% 4B:1.1% 5B:59.8% 6B:39.1%` | `3B:0.0% 4B:1.1% 5B:59.8% 6B:39.1%` |  |
| `(f) padded: suffixes padded to a word: saves` | `6.8%` | `6.8%` | `6.8%` |  |
| `(f) dynamic: per-node suffix width, padded: saves` | `6.8%` | `6.8%` | `6.8%` |  |
| `width` | `3B:0.0% 4B:1.3% 5B:59.6% 6B:39.1%` | `3B:0.0% 4B:1.3% 5B:59.6% 6B:39.1%` | `3B:0.0% 4B:1.3% 5B:59.6% 6B:39.1%` |  |
| `(kb) buckets of` | `2..2 keys: 94218 buckets hold 188436 keys (18.8%), net saves 7.0% of node + bucket bytes (1.51 B/key; lost 0.0%)` | `2..2 keys: 94218 buckets hold 188436 keys (18.8%), net saves 7.0% of node + bucket bytes (1.51 B/key; lost 0.0%)` | `2..2 keys: 94218 buckets hold 188436 keys (18.8%), net saves 7.0% of node + bucket bytes (1.51 B/key; lost 0.0%)` |  |
| `tag bytes` | `5B:6.4% 6B:93.6%` | `5B:6.4% 6B:93.6%` | `5B:6.4% 6B:93.6%` |  |
| `(kb) buckets of` | `2..4 keys: 101707 buckets hold 211750 keys (21.2%), net saves 7.7% of node + bucket bytes (1.64 B/key; lost 0.0%)` | `2..4 keys: 101707 buckets hold 211750 keys (21.2%), net saves 7.7% of node + bucket bytes (1.64 B/key; lost 0.0%)` | `2..4 keys: 101707 buckets hold 211750 keys (21.2%), net saves 7.7% of node + bucket bytes (1.64 B/key; lost 0.0%)` |  |
| `tag bytes` | `5B:5.7% 6B:94.3%` | `5B:5.7% 6B:94.3%` | `5B:5.7% 6B:94.3%` |  |
| `(kb) buckets of` | `2..8 keys: 103073 buckets hold 225551 keys (22.6%), net saves 8.0% of node + bucket bytes (1.71 B/key; lost 0.0%)` | `2..8 keys: 103073 buckets hold 225551 keys (22.6%), net saves 8.0% of node + bucket bytes (1.71 B/key; lost 0.0%)` | `2..8 keys: 103073 buckets hold 225551 keys (22.6%), net saves 8.0% of node + bucket bytes (1.71 B/key; lost 0.0%)` |  |
| `tag bytes` | `5B:5.6% 6B:94.4%` | `5B:5.6% 6B:94.4%` | `5B:5.6% 6B:94.4%` |  |
| `(kb) buckets of` | `2..16 keys: 97268 buckets hold 657868 keys (65.8%), net saves 18.8% of node + bucket bytes (4.01 B/key; lost 0.0%)` | `2..16 keys: 97268 buckets hold 657868 keys (65.8%), net saves 18.8% of node + bucket bytes (4.01 B/key; lost 0.0%)` | `2..16 keys: 97268 buckets hold 657868 keys (65.8%), net saves 18.8% of node + bucket bytes (4.01 B/key; lost 0.0%)` |  |
| `tag bytes` | `5B:3.2% 6B:96.8%` | `5B:3.2% 6B:96.8%` | `5B:3.2% 6B:96.8%` |  |
| **`== str keys, unseeded FNV (N=1000): 1 tries, 1000 keys, 423 nodes, 28.9 node B/key, 3.36 children/node`** | |  |  |  |
| `sparse (1-2 children)` | `27.9% dense (missing <= 2) 0.0% leaf nodes 0.0%` | `27.9% dense (missing <= 2) 0.0% leaf nodes 0.0%` | `27.9% dense (missing <= 2) 0.0% leaf nodes 0.0%` |  |
| `children` | `1:0.0% 2:27.9% 3-4:66.2% 5-8:4.7% 9-16:1.2% 17-32:0.0% 33-64:0.0%` | `1:0.0% 2:27.9% 3-4:66.2% 5-8:4.7% 9-16:1.2% 17-32:0.0% 33-64:0.0%` | `1:0.0% 2:27.9% 3-4:66.2% 5-8:4.7% 9-16:1.2% 17-32:0.0% 33-64:0.0%` |  |
| `prefix len` | `0:97.9% 1:2.1%` | `0:97.9% 1:2.1%` | `0:97.9% 1:2.1%` |  |
| `no prefix` | `97.9%, all-zero prefix 0.9% of nodes` | `97.9%, all-zero prefix 0.9% of nodes` | `97.9%, all-zero prefix 0.9% of nodes` |  |
| `full` | `0, missing-1 0, missing-2 0` | `0, missing-1 0, missing-2 0` | `0, missing-1 0, missing-2 0` |  |
| `(b) n/a at WIDTH=6: the bitmap alone is` | `64 bits` | `64 bits` | `64 bits` |  |
| `(c) bitmap-free one-word header:` | `0 dense + 118 list nodes, saves 3.3%` | `0 dense + 118 list nodes, saves 3.3%` | `0 dense + 118 list nodes, saves 3.3%` |  |
| `(a) L1 expanded child:` | `102 parents fold 289 children, saves 21.2% (largest parent 216 B)` | `102 parents fold 289 children, saves 21.2% (largest parent 216 B)` | `102 parents fold 289 children, saves 21.2% (largest parent 216 B)` |  |
| `(a) L2 inline pair:` | `75 parents fold 104 children, saves 9.5% (largest parent 160 B)` | `75 parents fold 104 children, saves 9.5% (largest parent 160 B)` | `75 parents fold 104 children, saves 9.5% (largest parent 160 B)` |  |
| `inline:` | `1000 keys (100.0%) in 340 nodes` | `1000 keys (100.0%) in 340 nodes` | `1000 keys (100.0%) in 340 nodes` |  |
| `node bytes: headers` | `23.4% (6.77 B/key), datamap 9.4% (2.72), inline entries 55.4% (16.00), child pointers 11.7% (3.38),` | `23.4% (6.77 B/key), datamap 9.4% (2.72), inline entries 55.4% (16.00), child pointers 11.7% (3.38),` | `23.4% (6.77 B/key), datamap 9.4% (2.72), inline entries 55.4% (16.00), child pointers 11.7% (3.38),` |  |
| `deepest entries` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` |  |
| `(o) node bytes as malloc chunks` | `32.70 B/key (+13.3%: a header-free region saves 11.7% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 27.47 B/key (-4.8% vs node B/key); with a 12-byte header too 26.88 B/key (-6.9% vs node B/key, 0 of 423 nodes wide)` | `32.70 B/key (+13.3%: a header-free region saves 11.7% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 27.47 B/key (-4.8% vs node B/key); with a 12-byte header too 26.88 B/key (-6.9% vs node B/key, 0 of 423 nodes wide)` | `32.70 B/key (+13.3%: a header-free region saves 11.7% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 27.47 B/key (-4.8% vs node B/key); with a 12-byte header too 26.88 B/key (-6.9% vs node B/key, 0 of 423 nodes wide)` |  |
| `(d)` | `4-byte child words: 422 words, saves 5.8%` | `4-byte child words: 422 words, saves 5.8%` | `4-byte child words: 422 words, saves 5.8%` |  |
| `(e) variable-width child offsets:` | `127 nodes, saves 6.7% (no width tag counted)` | `127 nodes, saves 6.7% (no width tag counted)` | `127 nodes, saves 6.7% (no width tag counted)` |  |
| `width` | `2B:0.8% 3B:59.1% 4B:40.2%` | `2B:0.8% 3B:59.1% 4B:40.2%` | `2B:0.8% 3B:59.1% 4B:40.2%` |  |
| `(f) inline key suffix:` | `1000 entries in 340 nodes, saves 10.1% (no width tag counted)` | `1000 entries in 340 nodes, saves 10.1% (no width tag counted)` | `1000 entries in 340 nodes, saves 10.1% (no width tag counted)` |  |
| `key bytes` | `5B:87.1% 6B:12.9%` | `5B:87.1% 6B:12.9%` | `5B:87.1% 6B:12.9%` |  |
| `(f) padded: suffixes padded to a word: saves` | `5.3%` | `5.3%` | `5.3%` |  |
| `(f) dynamic: per-node suffix width, padded: saves` | `5.3%` | `5.3%` | `5.3%` |  |
| `width` | `5B:90.6% 6B:9.4%` | `5B:90.6% 6B:9.4%` | `5B:90.6% 6B:9.4%` |  |
| `(kb) buckets of` | `2..2 keys: 104 buckets hold 208 keys (20.8%), net saves 5.8% of node + bucket bytes (1.66 B/key; lost 0.0%)` | `2..2 keys: 104 buckets hold 208 keys (20.8%), net saves 5.8% of node + bucket bytes (1.66 B/key; lost 0.0%)` | `2..2 keys: 104 buckets hold 208 keys (20.8%), net saves 5.8% of node + bucket bytes (1.66 B/key; lost 0.0%)` |  |
| `tag bytes` | `6B:100.0%` | `6B:100.0%` | `6B:100.0%` |  |
| `(kb) buckets of` | `2..4 keys: 295 buckets hold 924 keys (92.4%), net saves 20.5% of node + bucket bytes (5.90 B/key; lost 0.0%)` | `2..4 keys: 295 buckets hold 924 keys (92.4%), net saves 20.5% of node + bucket bytes (5.90 B/key; lost 0.0%)` | `2..4 keys: 295 buckets hold 924 keys (92.4%), net saves 20.5% of node + bucket bytes (5.90 B/key; lost 0.0%)` |  |
| `tag bytes` | `6B:100.0%` | `6B:100.0%` | `6B:100.0%` |  |
| `(kb) buckets of` | `2..8 keys: 287 buckets hold 932 keys (93.2%), net saves 22.0% of node + bucket bytes (6.34 B/key; lost 0.0%)` | `2..8 keys: 287 buckets hold 932 keys (93.2%), net saves 22.0% of node + bucket bytes (6.34 B/key; lost 0.0%)` | `2..8 keys: 287 buckets hold 932 keys (93.2%), net saves 22.0% of node + bucket bytes (6.34 B/key; lost 0.0%)` |  |
| `tag bytes` | `6B:100.0%` | `6B:100.0%` | `6B:100.0%` |  |
| `(kb) buckets of` | `2..16 keys: 109 buckets hold 999 keys (99.9%), net saves 41.9% of node + bucket bytes (12.10 B/key; lost 0.0%)` | `2..16 keys: 109 buckets hold 999 keys (99.9%), net saves 41.9% of node + bucket bytes (12.10 B/key; lost 0.0%)` | `2..16 keys: 109 buckets hold 999 keys (99.9%), net saves 41.9% of node + bucket bytes (12.10 B/key; lost 0.0%)` |  |
| `tag bytes` | `6B:98.2% 7B:1.8%` | `6B:98.2% 7B:1.8%` | `6B:98.2% 7B:1.8%` |  |
| **`== str keys, unseeded FNV (N=1000000): 1 tries, 1000000 keys, 346020 nodes, 26.9 node B/key, 3.89 children/node`** | |  |  |  |
| `sparse (1-2 children)` | `31.0% dense (missing <= 2) 0.0% leaf nodes 0.0%` | `31.0% dense (missing <= 2) 0.0% leaf nodes 0.0%` | `31.0% dense (missing <= 2) 0.0% leaf nodes 0.0%` |  |
| `children` | `1:0.0% 2:31.0% 3-4:56.5% 5-8:8.0% 9-16:3.9% 17-32:0.3% 33-64:0.3%` | `1:0.0% 2:31.0% 3-4:56.5% 5-8:8.0% 9-16:3.9% 17-32:0.3% 33-64:0.3%` | `1:0.0% 2:31.0% 3-4:56.5% 5-8:8.0% 9-16:3.9% 17-32:0.3% 33-64:0.3%` |  |
| `prefix len` | `0:99.8% 1:0.2%` | `0:99.8% 1:0.2%` | `0:99.8% 1:0.2%` |  |
| `no prefix` | `99.8%, all-zero prefix 0.1% of nodes` | `99.8%, all-zero prefix 0.1% of nodes` | `99.8%, all-zero prefix 0.1% of nodes` |  |
| `full` | `20, missing-1 11, missing-2 21` | `20, missing-1 11, missing-2 21` | `20, missing-1 11, missing-2 21` |  |
| `(b) n/a at WIDTH=6: the bitmap alone is` | `64 bits` | `64 bits` | `64 bits` |  |
| `(c) bitmap-free one-word header:` | `52 dense + 107138 list nodes, saves 3.2%` | `52 dense + 107138 list nodes, saves 3.2%` | `52 dense + 107138 list nodes, saves 3.2%` |  |
| `(a) L1 expanded child:` | `52164 parents fold 282804 children, saves 23.7% (largest parent 1496 B)` | `52164 parents fold 282804 children, saves 23.7% (largest parent 1496 B)` | `52164 parents fold 282804 children, saves 23.7% (largest parent 1496 B)` |  |
| `(a) L2 inline pair:` | `45144 parents fold 106400 children, saves 11.3% (largest parent 616 B)` | `45144 parents fold 106400 children, saves 11.3% (largest parent 616 B)` | `45144 parents fold 106400 children, saves 11.3% (largest parent 616 B)` |  |
| `inline:` | `1000000 keys (100.0%) in 324706 nodes` | `1000000 keys (100.0%) in 324706 nodes` | `1000000 keys (100.0%) in 324706 nodes` |  |
| `node bytes: headers` | `20.6% (5.54 B/key), datamap 9.7% (2.60), inline entries 59.5% (16.00), child pointers 10.3% (2.77),` | `20.6% (5.54 B/key), datamap 9.7% (2.60), inline entries 59.5% (16.00), child pointers 10.3% (2.77),` | `20.6% (5.54 B/key), datamap 9.7% (2.60), inline entries 59.5% (16.00), child pointers 10.3% (2.77),` |  |
| `deepest entries` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` |  |
| `(o) node bytes as malloc chunks` | `29.88 B/key (+11.1%: a header-free region saves 10.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 25.63 B/key (-4.7% vs node B/key); with a 12-byte header too 25.40 B/key (-5.6% vs node B/key, 0 of 346020 nodes wide)` | `29.88 B/key (+11.1%: a header-free region saves 10.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 25.63 B/key (-4.7% vs node B/key); with a 12-byte header too 25.40 B/key (-5.6% vs node B/key, 0 of 346020 nodes wide)` | `29.88 B/key (+11.1%: a header-free region saves 10.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 25.63 B/key (-4.7% vs node B/key); with a 12-byte header too 25.40 B/key (-5.6% vs node B/key, 0 of 346020 nodes wide)` |  |
| `(d)` | `4-byte child words: 346019 words, saves 5.1%` | `4-byte child words: 346019 words, saves 5.1%` | `4-byte child words: 346019 words, saves 5.1%` |  |
| `(e) variable-width child offsets:` | `53200 nodes, saves 5.3% (no width tag counted)` | `53200 nodes, saves 5.3% (no width tag counted)` | `53200 nodes, saves 5.3% (no width tag counted)` |  |
| `width` | `1B:0.0% 2B:2.2% 3B:21.2% 4B:76.6%` | `1B:0.0% 2B:2.2% 3B:21.2% 4B:76.6%` | `1B:0.0% 2B:2.2% 3B:21.2% 4B:76.6%` |  |
| `(f) inline key suffix:` | `1000000 entries in 324706 nodes, saves 10.9% (no width tag counted)` | `1000000 entries in 324706 nodes, saves 10.9% (no width tag counted)` | `1000000 entries in 324706 nodes, saves 10.9% (no width tag counted)` |  |
| `key bytes` | `3B:0.0% 4B:0.4% 5B:89.9% 6B:9.7%` | `3B:0.0% 4B:0.4% 5B:89.9% 6B:9.7%` | `3B:0.0% 4B:0.4% 5B:89.9% 6B:9.7%` |  |
| `(f) padded: suffixes padded to a word: saves` | `6.0%` | `6.0%` | `6.0%` |  |
| `(f) dynamic: per-node suffix width, padded: saves` | `6.4%` | `6.4%` | `6.4%` |  |
| `width` | `3B:0.0% 4B:6.0% 5B:86.6% 6B:7.3%` | `3B:0.0% 4B:6.0% 5B:86.6% 6B:7.3%` | `3B:0.0% 4B:6.0% 5B:86.6% 6B:7.3%` |  |
| `(kb) buckets of` | `2..2 keys: 106400 buckets hold 212800 keys (21.3%), net saves 6.3% of node + bucket bytes (1.70 B/key; lost 0.0%)` | `2..2 keys: 106400 buckets hold 212800 keys (21.3%), net saves 6.3% of node + bucket bytes (1.70 B/key; lost 0.0%)` | `2..2 keys: 106400 buckets hold 212800 keys (21.3%), net saves 6.3% of node + bucket bytes (1.70 B/key; lost 0.0%)` |  |
| `tag bytes` | `5B:1.4% 6B:98.6%` | `5B:1.4% 6B:98.6%` | `5B:1.4% 6B:98.6%` |  |
| `(kb) buckets of` | `2..4 keys: 283321 buckets hold 873235 keys (87.3%), net saves 20.7% of node + bucket bytes (5.58 B/key; lost 0.0%)` | `2..4 keys: 283321 buckets hold 873235 keys (87.3%), net saves 20.7% of node + bucket bytes (5.58 B/key; lost 0.0%)` | `2..4 keys: 283321 buckets hold 873235 keys (87.3%), net saves 20.7% of node + bucket bytes (5.58 B/key; lost 0.0%)` |  |
| `tag bytes` | `5B:0.5% 6B:99.5%` | `5B:0.5% 6B:99.5%` | `5B:0.5% 6B:99.5%` |  |
| `(kb) buckets of` | `2..8 keys: 291144 buckets hold 931431 keys (93.1%), net saves 21.9% of node + bucket bytes (5.88 B/key; lost 0.0%)` | `2..8 keys: 291144 buckets hold 931431 keys (93.1%), net saves 21.9% of node + bucket bytes (5.88 B/key; lost 0.0%)` | `2..8 keys: 291144 buckets hold 931431 keys (93.1%), net saves 21.9% of node + bucket bytes (5.88 B/key; lost 0.0%)` |  |
| `tag bytes` | `5B:0.1% 6B:99.9%` | `5B:0.1% 6B:99.9%` | `5B:0.1% 6B:99.9%` |  |
| `(kb) buckets of` | `2..16 keys: 246742 buckets hold 949198 keys (94.9%), net saves 27.1% of node + bucket bytes (7.30 B/key; lost 0.0%)` | `2..16 keys: 246742 buckets hold 949198 keys (94.9%), net saves 27.1% of node + bucket bytes (7.30 B/key; lost 0.0%)` | `2..16 keys: 246742 buckets hold 949198 keys (94.9%), net saves 27.1% of node + bucket bytes (7.30 B/key; lost 0.0%)` |  |
| `tag bytes` | `5B:0.1% 6B:99.9%` | `5B:0.1% 6B:99.9%` | `5B:0.1% 6B:99.9%` |  |
| **`== str keys, shared Dict path (N=1000000): 1 tries, 1000000 keys, 168497 nodes, 21.4 node B/key, 6.93 children/node`** | |  |  |  |
| `sparse (1-2 children)` | `56.0% dense (missing <= 2) 0.6% leaf nodes 0.0%` | `56.0% dense (missing <= 2) 0.6% leaf nodes 0.0%` | `56.0% dense (missing <= 2) 0.6% leaf nodes 0.0%` |  |
| `children` | `1:0.0% 2:56.0% 3-4:4.6% 5-8:2.0% 9-16:29.7% 17-32:7.2% 33-64:0.6%` | `1:0.0% 2:56.0% 3-4:4.6% 5-8:2.0% 9-16:29.7% 17-32:7.2% 33-64:0.6%` | `1:0.0% 2:56.0% 3-4:4.6% 5-8:2.0% 9-16:29.7% 17-32:7.2% 33-64:0.6%` |  |
| `prefix len` | `0:99.1% 1:0.8% 2:0.0%` | `0:99.1% 1:0.8% 2:0.0%` | `0:99.1% 1:0.8% 2:0.0%` |  |
| `no prefix` | `99.1%, all-zero prefix 0.0% of nodes` | `99.1%, all-zero prefix 0.0% of nodes` | `99.1%, all-zero prefix 0.0% of nodes` |  |
| `full` | `1041, missing-1 0, missing-2 0` | `1041, missing-1 0, missing-2 0` | `1041, missing-1 0, missing-2 0` |  |
| `(b) n/a at WIDTH=6: the bitmap alone is` | `64 bits` | `64 bits` | `64 bits` |  |
| `(c) bitmap-free one-word header:` | `1041 dense + 94307 list nodes, saves 3.6%` | `1041 dense + 94307 list nodes, saves 3.6%` | `1041 dense + 94307 list nodes, saves 3.6%` |  |
| `(a) L1 expanded child:` | `51867 parents fold 100133 children, saves 9.3% (largest parent 664 B)` | `51867 parents fold 100133 children, saves 9.3% (largest parent 664 B)` | `51867 parents fold 100133 children, saves 9.3% (largest parent 664 B)` |  |
| `(a) L2 inline pair:` | `50402 parents fold 93975 children, saves 12.2% (largest parent 592 B)` | `50402 parents fold 93975 children, saves 12.2% (largest parent 592 B)` | `50402 parents fold 93975 children, saves 12.2% (largest parent 592 B)` |  |
| `inline:` | `1000000 keys (100.0%) in 167456 nodes` | `1000000 keys (100.0%) in 167456 nodes` | `1000000 keys (100.0%) in 167456 nodes` |  |
| `node bytes: headers` | `12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),` | `12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),` | `12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),` |  |
| `deepest entries` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` |  |
| `(o) node bytes as malloc chunks` | `22.99 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.84 B/key (-2.6% vs node B/key); with a 12-byte header too 20.58 B/key (-3.7% vs node B/key, 0 of 168497 nodes wide)` | `22.99 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.84 B/key (-2.6% vs node B/key); with a 12-byte header too 20.58 B/key (-3.7% vs node B/key, 0 of 168497 nodes wide)` | `22.99 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.84 B/key (-2.6% vs node B/key); with a 12-byte header too 20.58 B/key (-3.7% vs node B/key, 0 of 168497 nodes wide)` |  |
| `(d)` | `4-byte child words: 168496 words, saves 3.2%` | `4-byte child words: 168496 words, saves 3.2%` | `4-byte child words: 168496 words, saves 3.2%` |  |
| `(e) variable-width child offsets:` | `53266 nodes, saves 3.3% (no width tag counted)` | `53266 nodes, saves 3.3% (no width tag counted)` | `53266 nodes, saves 3.3% (no width tag counted)` |  |
| `width` | `1B:0.0% 2B:0.1% 3B:28.1% 4B:71.8%` | `1B:0.0% 2B:0.1% 3B:28.1% 4B:71.8%` | `1B:0.0% 2B:0.1% 3B:28.1% 4B:71.8%` |  |
| `(f) inline key suffix:` | `1000000 entries in 167456 nodes, saves 10.4% (no width tag counted)` | `1000000 entries in 167456 nodes, saves 10.4% (no width tag counted)` | `1000000 entries in 167456 nodes, saves 10.4% (no width tag counted)` |  |
| `key bytes` | `3B:0.0% 4B:1.1% 5B:59.8% 6B:39.1%` | `3B:0.0% 4B:1.1% 5B:59.8% 6B:39.1%` | `3B:0.0% 4B:1.1% 5B:59.8% 6B:39.1%` |  |
| `(f) padded: suffixes padded to a word: saves` | `6.8%` | `6.8%` | `6.8%` |  |
| `(f) dynamic: per-node suffix width, padded: saves` | `6.8%` | `6.8%` | `6.8%` |  |
| `width` | `3B:0.0% 4B:1.3% 5B:59.6% 6B:39.1%` | `3B:0.0% 4B:1.3% 5B:59.6% 6B:39.1%` | `3B:0.0% 4B:1.3% 5B:59.6% 6B:39.1%` |  |
| `(kb) buckets of` | `2..2 keys: 93975 buckets hold 187950 keys (18.8%), net saves 7.0% of node + bucket bytes (1.50 B/key; lost 0.0%)` | `2..2 keys: 93975 buckets hold 187950 keys (18.8%), net saves 7.0% of node + bucket bytes (1.50 B/key; lost 0.0%)` | `2..2 keys: 93975 buckets hold 187950 keys (18.8%), net saves 7.0% of node + bucket bytes (1.50 B/key; lost 0.0%)` |  |
| `tag bytes` | `4B:0.0% 5B:6.6% 6B:93.3%` | `4B:0.0% 5B:6.6% 6B:93.3%` | `4B:0.0% 5B:6.6% 6B:93.3%` |  |
| `(kb) buckets of` | `2..4 keys: 101580 buckets hold 211610 keys (21.2%), net saves 7.7% of node + bucket bytes (1.64 B/key; lost 0.0%)` | `2..4 keys: 101580 buckets hold 211610 keys (21.2%), net saves 7.7% of node + bucket bytes (1.64 B/key; lost 0.0%)` | `2..4 keys: 101580 buckets hold 211610 keys (21.2%), net saves 7.7% of node + bucket bytes (1.64 B/key; lost 0.0%)` |  |
| `tag bytes` | `5B:5.9% 6B:94.1%` | `5B:5.9% 6B:94.1%` | `5B:5.9% 6B:94.1%` |  |
| `(kb) buckets of` | `2..8 keys: 102891 buckets hold 224935 keys (22.5%), net saves 8.0% of node + bucket bytes (1.71 B/key; lost 0.0%)` | `2..8 keys: 102891 buckets hold 224935 keys (22.5%), net saves 8.0% of node + bucket bytes (1.71 B/key; lost 0.0%)` | `2..8 keys: 102891 buckets hold 224935 keys (22.5%), net saves 8.0% of node + bucket bytes (1.71 B/key; lost 0.0%)` |  |
| `tag bytes` | `5B:5.8% 6B:94.2%` | `5B:5.8% 6B:94.2%` | `5B:5.8% 6B:94.2%` |  |
| `(kb) buckets of` | `2..16 keys: 97122 buckets hold 658054 keys (65.8%), net saves 18.8% of node + bucket bytes (4.01 B/key; lost 0.0%)` | `2..16 keys: 97122 buckets hold 658054 keys (65.8%), net saves 18.8% of node + bucket bytes (4.01 B/key; lost 0.0%)` | `2..16 keys: 97122 buckets hold 658054 keys (65.8%), net saves 18.8% of node + bucket bytes (4.01 B/key; lost 0.0%)` |  |
| `tag bytes` | `5B:3.3% 6B:96.7%` | `5B:3.3% 6B:96.7%` | `5B:3.3% 6B:96.7%` |  |
| **`== json dom (N=1000000): 250001 tries, 1094128 keys, 375994 nodes, 22.6 node B/key, 3.25 children/node`** | |  |  |  |
| `sparse (1-2 children)` | `38.7% dense (missing <= 2) 0.3% leaf nodes 16.9%` | `38.7% dense (missing <= 2) 0.3% leaf nodes 16.9%` | `38.7% dense (missing <= 2) 0.3% leaf nodes 16.9%` |  |
| `children` | `1:2.7% 2:36.0% 3-4:55.5% 5-8:5.5% 9-16:0.0% 17-32:0.0% 33-64:0.3%` | `1:2.7% 2:36.0% 3-4:55.5% 5-8:5.5% 9-16:0.0% 17-32:0.0% 33-64:0.3%` | `1:2.7% 2:36.0% 3-4:55.5% 5-8:5.5% 9-16:0.0% 17-32:0.0% 33-64:0.3%` |  |
| `prefix len` | `0:66.8% 1:16.6% 8:0.0% 10:16.6%` | `0:66.8% 1:16.6% 8:0.0% 10:16.6%` | `0:66.8% 1:16.6% 8:0.0% 10:16.6%` |  |
| `no prefix` | `66.8%, all-zero prefix 0.0% of nodes` | `66.8%, all-zero prefix 0.0% of nodes` | `66.8%, all-zero prefix 0.0% of nodes` |  |
| `full` | `991, missing-1 0, missing-2 0` | `991, missing-1 0, missing-2 0` | `991, missing-1 0, missing-2 0` |  |
| `(b) n/a at WIDTH=6: the bitmap alone is` | `64 bits` | `64 bits` | `64 bits` |  |
| `(c) bitmap-free one-word header:` | `991 dense + 125000 list nodes, saves 4.1%` | `991 dense + 125000 list nodes, saves 4.1%` | `991 dense + 125000 list nodes, saves 4.1%` |  |
| `(a) L1 expanded child:` | `62500 parents fold 125000 children, saves 10.1% (largest parent 160 B)` | `62500 parents fold 125000 children, saves 10.1% (largest parent 160 B)` | `62500 parents fold 125000 children, saves 10.1% (largest parent 160 B)` |  |
| `(a) L2 inline pair:` | `62500 parents fold 62500 children, saves 6.1% (largest parent 104 B)` | `62500 parents fold 62500 children, saves 6.1% (largest parent 104 B)` | `62500 parents fold 62500 children, saves 6.1% (largest parent 104 B)` |  |
| `inline:` | `812500 keys (74.3%) in 312500 nodes` | `812500 keys (74.3%) in 312500 nodes` | `812500 keys (74.3%) in 312500 nodes` |  |
| `node bytes: headers` | `24.3% (5.50 B/key), datamap 10.1% (2.28), inline entries 52.5% (11.88), child pointers 4.1% (0.92),` | `24.3% (5.50 B/key), datamap 10.1% (2.28), inline entries 52.5% (11.88), child pointers 4.1% (0.92),` | `24.3% (5.50 B/key), datamap 10.1% (2.28), inline entries 52.5% (11.88), child pointers 4.1% (0.92),` |  |
| `deepest entries` | `9.1% (2.06), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `9.1% (2.06), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `9.1% (2.06), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` |  |
| `(o) node bytes as malloc chunks` | `25.63 B/key (+13.2%: a header-free region saves 11.6% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 22.18 B/key (-2.0% vs node B/key); with a 12-byte header too 22.64 B/key (-0.0% vs node B/key, 62501 of 375994 nodes wide)` | `25.63 B/key (+13.2%: a header-free region saves 11.6% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 22.18 B/key (-2.0% vs node B/key); with a 12-byte header too 22.64 B/key (-0.0% vs node B/key, 62501 of 375994 nodes wide)` | `25.63 B/key (+13.2%: a header-free region saves 11.6% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 22.18 B/key (-2.0% vs node B/key); with a 12-byte header too 22.64 B/key (-0.0% vs node B/key, 62501 of 375994 nodes wide)` |  |
| `(d)` | `4-byte child words: 125993 words, saves 2.0%` | `4-byte child words: 125993 words, saves 2.0%` | `4-byte child words: 125993 words, saves 2.0%` |  |
| `(e) variable-width child offsets:` | `62517 nodes, saves 2.2% (no width tag counted)` | `62517 nodes, saves 2.2% (no width tag counted)` | `62517 nodes, saves 2.2% (no width tag counted)` |  |
| `width` | `2B:0.0% 3B:24.6% 4B:75.4%` | `2B:0.0% 3B:24.6% 4B:75.4%` | `2B:0.0% 3B:24.6% 4B:75.4%` |  |
| `(f) inline key suffix:` | `812500 entries in 312500 nodes, saves 1.8% (no width tag counted)` | `812500 entries in 312500 nodes, saves 1.8% (no width tag counted)` | `812500 entries in 312500 nodes, saves 1.8% (no width tag counted)` |  |
| `key bytes` | `7B:60.0% 8B:40.0%` | `7B:60.0% 8B:40.0%` | `7B:60.0% 8B:40.0%` |  |
| `(f) padded: suffixes padded to a word: saves` | `0.0%` | `0.0%` | `0.0%` |  |
| `(f) dynamic: per-node suffix width, padded: saves` | `0.0%` | `0.0%` | `0.0%` |  |
| `width` | `7B:60.0% 8B:40.0%` | `7B:60.0% 8B:40.0%` | `7B:60.0% 8B:40.0%` |  |
| `(kb) buckets of` | `2..2 keys: 135287 buckets hold 270574 keys (24.7%), net saves 7.7% of node + bucket bytes (1.75 B/key; lost 0.3%)` | `2..2 keys: 135287 buckets hold 270574 keys (24.7%), net saves 7.7% of node + bucket bytes (1.75 B/key; lost 0.3%)` | `2..2 keys: 135287 buckets hold 270574 keys (24.7%), net saves 7.7% of node + bucket bytes (1.75 B/key; lost 0.3%)` |  |
| `tag bytes` | `8B:100.0%` | `8B:100.0%` | `8B:100.0%` |  |
| `(kb) buckets of` | `2..4 keys: 281333 buckets hold 781730 keys (71.4%), net saves 14.1% of node + bucket bytes (3.20 B/key; lost 2.0%)` | `2..4 keys: 281333 buckets hold 781730 keys (71.4%), net saves 14.1% of node + bucket bytes (3.20 B/key; lost 2.0%)` | `2..4 keys: 281333 buckets hold 781730 keys (71.4%), net saves 14.1% of node + bucket bytes (3.20 B/key; lost 2.0%)` |  |
| `tag bytes` | `8B:100.0%` | `8B:100.0%` | `8B:100.0%` |  |
| `(kb) buckets of` | `2..8 keys: 239673 buckets hold 1021301 keys (93.3%), net saves 23.2% of node + bucket bytes (5.25 B/key; lost 5.1%)` | `2..8 keys: 239673 buckets hold 1021301 keys (93.3%), net saves 23.2% of node + bucket bytes (5.25 B/key; lost 5.1%)` | `2..8 keys: 239673 buckets hold 1021301 keys (93.3%), net saves 23.2% of node + bucket bytes (5.25 B/key; lost 5.1%)` |  |
| `tag bytes` | `8B:100.0%` | `8B:100.0%` | `8B:100.0%` |  |
| `(kb) buckets of` | `2..16 keys: 239673 buckets hold 1021301 keys (93.3%), net saves 23.2% of node + bucket bytes (5.25 B/key; lost 5.1%)` | `2..16 keys: 239673 buckets hold 1021301 keys (93.3%), net saves 23.2% of node + bucket bytes (5.25 B/key; lost 5.1%)` | `2..16 keys: 239673 buckets hold 1021301 keys (93.3%), net saves 23.2% of node + bucket bytes (5.25 B/key; lost 5.1%)` |  |
| `tag bytes` | `8B:100.0%` | `8B:100.0%` | `8B:100.0%` |  |
| **`== int lists (N=1000000): 102 tries, 1000000 keys, 15992 nodes, 8.4 node B/key, 63.52 children/node`** | |  |  |  |
| `sparse (1-2 children)` | `0.2% dense (missing <= 2) 98.9% leaf nodes 98.2%` | `0.2% dense (missing <= 2) 98.9% leaf nodes 98.2%` | `0.2% dense (missing <= 2) 98.9% leaf nodes 98.2%` |  |
| `children` | `1:0.1% 2:0.1% 3-4:0.1% 5-8:0.2% 9-16:0.1% 17-32:0.3% 33-64:99.2%` | `1:0.1% 2:0.1% 3-4:0.1% 5-8:0.2% 9-16:0.1% 17-32:0.3% 33-64:99.2%` | `1:0.1% 2:0.1% 3-4:0.1% 5-8:0.2% 9-16:0.1% 17-32:0.3% 33-64:99.2%` |  |
| `prefix len` | `0:99.4% 1:0.0% 8:0.1% 9:0.2% 10:0.3%` | `0:99.4% 1:0.0% 8:0.1% 9:0.2% 10:0.3%` | `0:99.4% 1:0.0% 8:0.1% 9:0.2% 10:0.3%` |  |
| `no prefix` | `99.4%, all-zero prefix 0.0% of nodes` | `99.4%, all-zero prefix 0.0% of nodes` | `99.4%, all-zero prefix 0.0% of nodes` |  |
| `full` | `15820, missing-1 0, missing-2 4` | `15820, missing-1 0, missing-2 4` | `15820, missing-1 0, missing-2 4` |  |
| `(b) n/a at WIDTH=6: the bitmap alone is` | `64 bits` | `64 bits` | `64 bits` |  |
| `(c) bitmap-free one-word header:` | `15824 dense + 5 list nodes, saves 1.5%` | `15824 dense + 5 list nodes, saves 1.5%` | `15824 dense + 5 list nodes, saves 1.5%` |  |
| `(a) L1 expanded child:` | `0 parents fold 0 children, saves 0.0% (largest parent 0 B)` | `0 parents fold 0 children, saves 0.0% (largest parent 0 B)` | `0 parents fold 0 children, saves 0.0% (largest parent 0 B)` |  |
| `(a) L2 inline pair:` | `2 parents fold 2 children, saves 0.0% (largest parent 368 B)` | `2 parents fold 2 children, saves 0.0% (largest parent 368 B)` | `2 parents fold 2 children, saves 0.0% (largest parent 368 B)` |  |
| `inline:` | `1 keys (0.0%) in 1 nodes` | `1 keys (0.0%) in 1 nodes` | `1 keys (0.0%) in 1 nodes` |  |
| `node bytes: headers` | `3.1% (0.26 B/key), datamap 0.0% (0.00), inline entries 0.0% (0.00), child pointers 1.5% (0.13),` | `3.1% (0.26 B/key), datamap 0.0% (0.00), inline entries 0.0% (0.00), child pointers 1.5% (0.13),` | `3.1% (0.26 B/key), datamap 0.0% (0.00), inline entries 0.0% (0.00), child pointers 1.5% (0.13),` |  |
| `deepest entries` | `95.4% (8.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `95.4% (8.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `95.4% (8.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` |  |
| `(o) node bytes as malloc chunks` | `8.64 B/key (+3.0%: a header-free region saves 3.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 8.32 B/key (-0.8% vs node B/key); with a 12-byte header too 8.32 B/key (-0.8% vs node B/key, 102 of 15992 nodes wide)` | `8.64 B/key (+3.0%: a header-free region saves 3.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 8.32 B/key (-0.8% vs node B/key); with a 12-byte header too 8.32 B/key (-0.8% vs node B/key, 102 of 15992 nodes wide)` | `8.64 B/key (+3.0%: a header-free region saves 3.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 8.32 B/key (-0.8% vs node B/key); with a 12-byte header too 8.32 B/key (-0.8% vs node B/key, 102 of 15992 nodes wide)` |  |
| `(d)` | `4-byte child words: 15890 words, saves 0.8%` | `4-byte child words: 15890 words, saves 0.8%` | `4-byte child words: 15890 words, saves 0.8%` |  |
| `(e) variable-width child offsets:` | `295 nodes, saves 0.8% (no width tag counted)` | `295 nodes, saves 0.8% (no width tag counted)` | `295 nodes, saves 0.8% (no width tag counted)` |  |
| `width` | `3B:0.7% 4B:99.3%` | `3B:0.7% 4B:99.3%` | `3B:0.7% 4B:99.3%` |  |
| `(f) inline key suffix:` | `1 entries in 1 nodes, saves 0.0% (no width tag counted)` | `1 entries in 1 nodes, saves 0.0% (no width tag counted)` | `1 entries in 1 nodes, saves 0.0% (no width tag counted)` |  |
| `key bytes` | `1B:100.0%` | `1B:100.0%` | `1B:100.0%` |  |
| `(f) padded: suffixes padded to a word: saves` | `0.0%` | `0.0%` | `0.0%` |  |
| `(f) dynamic: per-node suffix width, padded: saves` | `0.0%` | `0.0%` | `0.0%` |  |
| `width` | `1B:100.0%` | `1B:100.0%` | `1B:100.0%` |  |
| `(kb) buckets of` | `2..2 keys: 10 buckets hold 20 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` | `2..2 keys: 10 buckets hold 20 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` | `2..2 keys: 10 buckets hold 20 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` |  |
| `tag bytes` | `1B:20.0% 8B:80.0%` | `1B:20.0% 8B:80.0%` | `1B:20.0% 8B:80.0%` |  |
| `(kb) buckets of` | `2..4 keys: 19 buckets hold 52 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` | `2..4 keys: 19 buckets hold 52 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` | `2..4 keys: 19 buckets hold 52 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` |  |
| `tag bytes` | `1B:26.3% 8B:73.7%` | `1B:26.3% 8B:73.7%` | `1B:26.3% 8B:73.7%` |  |
| `(kb) buckets of` | `2..8 keys: 34 buckets hold 148 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` | `2..8 keys: 34 buckets hold 148 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` | `2..8 keys: 34 buckets hold 148 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` |  |
| `tag bytes` | `1B:26.5% 8B:73.5%` | `1B:26.5% 8B:73.5%` | `1B:26.5% 8B:73.5%` |  |
| `(kb) buckets of` | `2..16 keys: 41 buckets hold 232 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` | `2..16 keys: 41 buckets hold 232 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` | `2..16 keys: 41 buckets hold 232 keys (0.0%), net saves 0.0% of node + bucket bytes (0.00 B/key; lost 0.0%)` |  |
| `tag bytes` | `1B:36.6% 8B:63.4%` | `1B:36.6% 8B:63.4%` | `1B:36.6% 8B:63.4%` |  |
| **`== small sets (N=1000000): 30608 tries, 1000013 keys, 314252 nodes, 25.8 node B/key, 4.08 children/node`** | |  |  |  |
| `sparse (1-2 children)` | `37.4% dense (missing <= 2) 5.3% leaf nodes 0.2%` | `37.4% dense (missing <= 2) 5.3% leaf nodes 0.2%` | `37.4% dense (missing <= 2) 5.3% leaf nodes 0.2%` |  |
| `children` | `1:0.2% 2:37.3% 3-4:38.7% 5-8:15.6% 9-16:8.2% 17-32:0.0% 33-64:0.0%` | `1:0.2% 2:37.3% 3-4:38.7% 5-8:15.6% 9-16:8.2% 17-32:0.0% 33-64:0.0%` | `1:0.2% 2:37.3% 3-4:38.7% 5-8:15.6% 9-16:8.2% 17-32:0.0% 33-64:0.0%` |  |
| `prefix len` | `0:99.3% 1:0.6% 2:0.0% 10:0.2%` | `0:99.3% 1:0.6% 2:0.0% 10:0.2%` | `0:99.3% 1:0.6% 2:0.0% 10:0.2%` |  |
| `no prefix` | `99.3%, all-zero prefix 0.0% of nodes` | `99.3%, all-zero prefix 0.0% of nodes` | `99.3%, all-zero prefix 0.0% of nodes` |  |
| `full` | `7192, missing-1 5894, missing-2 3714` | `7192, missing-1 5894, missing-2 3714` | `7192, missing-1 5894, missing-2 3714` |  |
| `(b) n/a at WIDTH=6: the bitmap alone is` | `64 bits` | `64 bits` | `64 bits` |  |
| `(c) bitmap-free one-word header:` | `16800 dense + 117173 list nodes, saves 4.2%` | `16800 dense + 117173 list nodes, saves 4.2%` | `16800 dense + 117173 list nodes, saves 4.2%` |  |
| `(a) L1 expanded child:` | `45715 parents fold 223500 children, saves 19.4% (largest parent 952 B)` | `45715 parents fold 223500 children, saves 19.4% (largest parent 952 B)` | `45715 parents fold 223500 children, saves 19.4% (largest parent 952 B)` |  |
| `(a) L2 inline pair:` | `45091 parents fold 113306 children, saves 12.7% (largest parent 448 B)` | `45091 parents fold 113306 children, saves 12.7% (largest parent 448 B)` | `45091 parents fold 113306 children, saves 12.7% (largest parent 448 B)` |  |
| `inline:` | `999533 keys (100.0%) in 312306 nodes` | `999533 keys (100.0%) in 312306 nodes` | `999533 keys (100.0%) in 312306 nodes` |  |
| `node bytes: headers` | `19.5% (5.03 B/key), datamap 9.7% (2.50), inline entries 62.0% (15.99), child pointers 8.8% (2.27),` | `19.5% (5.03 B/key), datamap 9.7% (2.50), inline entries 62.0% (15.99), child pointers 8.8% (2.27),` | `19.5% (5.03 B/key), datamap 9.7% (2.50), inline entries 62.0% (15.99), child pointers 8.8% (2.27),` |  |
| `deepest entries` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` |  |
| `(o) node bytes as malloc chunks` | `28.56 B/key (+10.7%: a header-free region saves 9.7% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 24.78 B/key (-3.9% vs node B/key); with a 12-byte header too 24.53 B/key (-4.9% vs node B/key, 480 of 314252 nodes wide)` | `28.56 B/key (+10.7%: a header-free region saves 9.7% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 24.78 B/key (-3.9% vs node B/key); with a 12-byte header too 24.53 B/key (-4.9% vs node B/key, 480 of 314252 nodes wide)` | `28.56 B/key (+10.7%: a header-free region saves 9.7% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 24.78 B/key (-3.9% vs node B/key); with a 12-byte header too 24.53 B/key (-4.9% vs node B/key, 480 of 314252 nodes wide)` |  |
| `(d)` | `4-byte child words: 283644 words, saves 4.4%` | `4-byte child words: 283644 words, saves 4.4%` | `4-byte child words: 283644 words, saves 4.4%` |  |
| `(e) variable-width child offsets:` | `46082 nodes, saves 4.4% (no width tag counted)` | `46082 nodes, saves 4.4% (no width tag counted)` | `46082 nodes, saves 4.4% (no width tag counted)` |  |
| `width` | `2B:0.0% 3B:15.7% 4B:84.2%` | `2B:0.0% 3B:15.7% 4B:84.2%` | `2B:0.0% 3B:15.7% 4B:84.2%` |  |
| `(f) inline key suffix:` | `999533 entries in 312306 nodes, saves 3.6% (no width tag counted)` | `999533 entries in 312306 nodes, saves 3.6% (no width tag counted)` | `999533 entries in 312306 nodes, saves 3.6% (no width tag counted)` |  |
| `key bytes` | `5B:0.0% 6B:6.4% 7B:84.4% 8B:9.2%` | `5B:0.0% 6B:6.4% 7B:84.4% 8B:9.2%` | `5B:0.0% 6B:6.4% 7B:84.4% 8B:9.2%` |  |
| `(f) padded: suffixes padded to a word: saves` | `0.1%` | `0.1%` | `0.1%` |  |
| `(f) dynamic: per-node suffix width, padded: saves` | `0.1%` | `0.1%` | `0.1%` |  |
| `width` | `5B:0.0% 6B:6.4% 7B:84.5% 8B:9.1%` | `5B:0.0% 6B:6.4% 7B:84.5% 8B:9.1%` | `5B:0.0% 6B:6.4% 7B:84.5% 8B:9.1%` |  |
| `(kb) buckets of` | `2..2 keys: 113788 buckets hold 227576 keys (22.8%), net saves 7.1% of node + bucket bytes (1.82 B/key; lost 0.0%)` | `2..2 keys: 113788 buckets hold 227576 keys (22.8%), net saves 7.1% of node + bucket bytes (1.82 B/key; lost 0.0%)` | `2..2 keys: 113788 buckets hold 227576 keys (22.8%), net saves 7.1% of node + bucket bytes (1.82 B/key; lost 0.0%)` |  |
| `tag bytes` | `6B:0.0% 7B:16.3% 8B:83.6%` | `6B:0.0% 7B:16.3% 8B:83.6%` | `6B:0.0% 7B:16.3% 8B:83.6%` |  |
| `(kb) buckets of` | `2..4 keys: 226502 buckets hold 621185 keys (62.1%), net saves 15.0% of node + bucket bytes (3.87 B/key; lost 0.0%)` | `2..4 keys: 226502 buckets hold 621185 keys (62.1%), net saves 15.0% of node + bucket bytes (3.87 B/key; lost 0.0%)` | `2..4 keys: 226502 buckets hold 621185 keys (62.1%), net saves 15.0% of node + bucket bytes (3.87 B/key; lost 0.0%)` |  |
| `tag bytes` | `6B:0.0% 7B:5.0% 8B:95.0%` | `6B:0.0% 7B:5.0% 8B:95.0%` | `6B:0.0% 7B:5.0% 8B:95.0%` |  |
| `(kb) buckets of` | `2..8 keys: 265970 buckets hold 890317 keys (89.0%), net saves 19.0% of node + bucket bytes (4.89 B/key; lost 0.0%)` | `2..8 keys: 265970 buckets hold 890317 keys (89.0%), net saves 19.0% of node + bucket bytes (4.89 B/key; lost 0.0%)` | `2..8 keys: 265970 buckets hold 890317 keys (89.0%), net saves 19.0% of node + bucket bytes (4.89 B/key; lost 0.0%)` |  |
| `tag bytes` | `7B:0.4% 8B:99.6%` | `7B:0.4% 8B:99.6%` | `7B:0.4% 8B:99.6%` |  |
| `(kb) buckets of` | `2..16 keys: 259337 buckets hold 922361 keys (92.2%), net saves 20.0% of node + bucket bytes (5.15 B/key; lost 0.0%)` | `2..16 keys: 259337 buckets hold 922361 keys (92.2%), net saves 20.0% of node + bucket bytes (5.15 B/key; lost 0.0%)` | `2..16 keys: 259337 buckets hold 922361 keys (92.2%), net saves 20.0% of node + bucket bytes (5.15 B/key; lost 0.0%)` |  |
| `tag bytes` | `7B:0.1% 8B:99.9%` | `7B:0.1% 8B:99.9%` | `7B:0.1% 8B:99.9%` |  |
| **`== keyed ints (N=1000000): 1 tries, 1000000 keys, 593744 nodes, 26.2 node B/key, 1.84 children/node`** | |  |  |  |
| `sparse (1-2 children)` | `88.8% dense (missing <= 2) 0.2% leaf nodes 84.2%` | `88.8% dense (missing <= 2) 0.2% leaf nodes 84.2%` | `88.8% dense (missing <= 2) 0.2% leaf nodes 84.2%` |  |
| `children` | `1:84.2% 2:4.6% 3-4:1.5% 5-8:6.3% 9-16:3.2% 17-32:0.0% 33-64:0.2%` | `1:84.2% 2:4.6% 3-4:1.5% 5-8:6.3% 9-16:3.2% 17-32:0.0% 33-64:0.2%` | `1:84.2% 2:4.6% 3-4:1.5% 5-8:6.3% 9-16:3.2% 17-32:0.0% 33-64:0.2%` |  |
| `prefix len` | `0:15.7% 1:0.1% 2:0.0% 3:0.0% 4:0.2% 5:9.3% 6:74.8% 7:0.0%` | `0:15.7% 1:0.1% 2:0.0% 3:0.0% 4:0.2% 5:9.3% 6:74.8% 7:0.0%` | `0:15.7% 1:0.1% 2:0.0% 3:0.0% 4:0.2% 5:9.3% 6:74.8% 7:0.0%` |  |
| `no prefix` | `15.7%, all-zero prefix 0.0% of nodes` | `15.7%, all-zero prefix 0.0% of nodes` | `15.7%, all-zero prefix 0.0% of nodes` |  |
| `full` | `1009, missing-1 29, missing-2 3` | `1009, missing-1 29, missing-2 3` | `1009, missing-1 29, missing-2 3` |  |
| `(b) n/a at WIDTH=6: the bitmap alone is` | `64 bits` | `64 bits` | `64 bits` |  |
| `(c) bitmap-free one-word header:` | `1041 dense + 527456 list nodes, saves 16.1%` | `1041 dense + 527456 list nodes, saves 16.1%` | `1041 dense + 527456 list nodes, saves 16.1%` |  |
| `(a) L1 expanded child:` | `0 parents fold 0 children, saves 0.0% (largest parent 0 B)` | `0 parents fold 0 children, saves 0.0% (largest parent 0 B)` | `0 parents fold 0 children, saves 0.0% (largest parent 0 B)` |  |
| `(a) L2 inline pair:` | `0 parents fold 0 children, saves 0.0% (largest parent 0 B)` | `0 parents fold 0 children, saves 0.0% (largest parent 0 B)` | `0 parents fold 0 children, saves 0.0% (largest parent 0 B)` |  |
| `inline:` | `0 keys (0.0%) in 0 nodes` | `0 keys (0.0%) in 0 nodes` | `0 keys (0.0%) in 0 nodes` |  |
| `node bytes: headers` | `36.2% (9.50 B/key), datamap 0.0% (0.00), inline entries 0.0% (0.00), child pointers 18.1% (4.75),` | `36.2% (9.50 B/key), datamap 0.0% (0.00), inline entries 0.0% (0.00), child pointers 18.1% (4.75),` | `36.2% (9.50 B/key), datamap 0.0% (0.00), inline entries 0.0% (0.00), child pointers 18.1% (4.75),` |  |
| `deepest entries` | `30.5% (8.00), bucket masks 15.2% (4.00); buckets (outside node B/key) 20000000 B` | `30.5% (8.00), bucket masks 15.2% (4.00); buckets (outside node B/key) 20000000 B` | `30.5% (8.00), bucket masks 15.2% (4.00); buckets (outside node B/key) 20000000 B` |  |
| `(o) node bytes as malloc chunks` | `31.48 B/key (+19.9%: a header-free region saves 16.6% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 24.01 B/key (-8.5% vs node B/key); with a 12-byte header too 27.72 B/key (+5.6% vs node B/key, 497077 of 593744 nodes wide)` | `31.48 B/key (+19.9%: a header-free region saves 16.6% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 24.01 B/key (-8.5% vs node B/key); with a 12-byte header too 27.72 B/key (+5.6% vs node B/key, 497077 of 593744 nodes wide)` | `31.48 B/key (+19.9%: a header-free region saves 16.6% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 24.01 B/key (-8.5% vs node B/key); with a 12-byte header too 27.72 B/key (+5.6% vs node B/key, 497077 of 593744 nodes wide)` |  |
| `(d)` | `4-byte child words: 593743 words, saves 9.0%` | `4-byte child words: 593743 words, saves 9.0%` | `4-byte child words: 593743 words, saves 9.0%` |  |
| `(e) variable-width child offsets:` | `93744 nodes, saves 9.1% (no width tag counted)` | `93744 nodes, saves 9.1% (no width tag counted)` | `93744 nodes, saves 9.1% (no width tag counted)` |  |
| `width` | `1B:0.1% 2B:0.4% 3B:6.4% 4B:93.2%` | `1B:0.1% 2B:0.4% 3B:6.4% 4B:93.2%` | `1B:0.1% 2B:0.4% 3B:6.4% 4B:93.2%` |  |
| `(f) inline key suffix: n/a for` | `593744 keyed nodes (the stored word is the key; its path, the hash, is not stored)` | `593744 keyed nodes (the stored word is the key; its path, the hash, is not stored)` | `593744 keyed nodes (the stored word is the key; its path, the hash, is not stored)` |  |
| `(kb) buckets of` | `2..2 keys: 500000 buckets hold 1000000 keys (100.0%), net saves 26.0% of node + bucket bytes (12.01 B/key; lost 0.0%)` | `2..2 keys: 500000 buckets hold 1000000 keys (100.0%), net saves 26.0% of node + bucket bytes (12.01 B/key; lost 0.0%)` | `2..2 keys: 500000 buckets hold 1000000 keys (100.0%), net saves 26.0% of node + bucket bytes (12.01 B/key; lost 0.0%)` |  |
| `tag bytes` | `3B:0.0% 4B:0.2% 5B:11.0% 6B:88.8%` | `3B:0.0% 4B:0.2% 5B:11.0% 6B:88.8%` | `3B:0.0% 4B:0.2% 5B:11.0% 6B:88.8%` |  |
| `(kb) buckets of` | `2..4 keys: 472713 buckets hold 1000000 keys (100.0%), net saves 28.8% of node + bucket bytes (13.31 B/key; lost 0.0%)` | `2..4 keys: 472713 buckets hold 1000000 keys (100.0%), net saves 28.8% of node + bucket bytes (13.31 B/key; lost 0.0%)` | `2..4 keys: 472713 buckets hold 1000000 keys (100.0%), net saves 28.8% of node + bucket bytes (13.31 B/key; lost 0.0%)` |  |
| `tag bytes` | `5B:0.7% 6B:99.3%` | `5B:0.7% 6B:99.3%` | `5B:0.7% 6B:99.3%` |  |
| `(kb) buckets of` | `2..8 keys: 452932 buckets hold 1000000 keys (100.0%), net saves 30.1% of node + bucket bytes (13.91 B/key; lost 0.0%)` | `2..8 keys: 452932 buckets hold 1000000 keys (100.0%), net saves 30.1% of node + bucket bytes (13.91 B/key; lost 0.0%)` | `2..8 keys: 452932 buckets hold 1000000 keys (100.0%), net saves 30.1% of node + bucket bytes (13.91 B/key; lost 0.0%)` |  |
| `tag bytes` | `5B:0.0% 6B:100.0%` | `5B:0.0% 6B:100.0%` | `5B:0.0% 6B:100.0%` |  |
| `(kb) buckets of` | `2..16 keys: 271245 buckets hold 1000000 keys (100.0%), net saves 39.8% of node + bucket bytes (18.40 B/key; lost 0.0%)` | `2..16 keys: 271245 buckets hold 1000000 keys (100.0%), net saves 39.8% of node + bucket bytes (18.40 B/key; lost 0.0%)` | `2..16 keys: 271245 buckets hold 1000000 keys (100.0%), net saves 39.8% of node + bucket bytes (18.40 B/key; lost 0.0%)` |  |
| `tag bytes` | `6B:100.0%` | `6B:100.0%` | `6B:100.0%` |  |
| **`== keyed str, shared Dict (N=1000): 1 tries, 1000 keys, 277 nodes, 24.8 node B/key, 4.61 children/node`** | |  |  |  |
| `sparse (1-2 children)` | `68.2% dense (missing <= 2) 0.4% leaf nodes 0.0%` | `68.2% dense (missing <= 2) 0.4% leaf nodes 0.0%` | `68.2% dense (missing <= 2) 0.4% leaf nodes 0.0%` |  |
| `children` | `1:0.0% 2:68.2% 3-4:24.5% 5-8:1.1% 9-16:0.4% 17-32:0.7% 33-64:5.1%` | `1:0.0% 2:68.2% 3-4:24.5% 5-8:1.1% 9-16:0.4% 17-32:0.7% 33-64:5.1%` | `1:0.0% 2:68.2% 3-4:24.5% 5-8:1.1% 9-16:0.4% 17-32:0.7% 33-64:5.1%` |  |
| `prefix len` | `0:100.0%` | `0:100.0%` | `0:100.0%` |  |
| `no prefix` | `100.0%, all-zero prefix 0.0% of nodes` | `100.0%, all-zero prefix 0.0% of nodes` | `100.0%, all-zero prefix 0.0% of nodes` |  |
| `full` | `1, missing-1 0, missing-2 0` | `1, missing-1 0, missing-2 0` | `1, missing-1 0, missing-2 0` |  |
| `(b) n/a at WIDTH=6: the bitmap alone is` | `64 bits` | `64 bits` | `64 bits` |  |
| `(c) bitmap-free one-word header:` | `1 dense + 189 list nodes, saves 6.1%` | `1 dense + 189 list nodes, saves 6.1%` | `1 dense + 189 list nodes, saves 6.1%` |  |
| `(a) L1 expanded child:` | `18 parents fold 255 children, saves 24.1% (largest parent 1536 B)` | `18 parents fold 255 children, saves 24.1% (largest parent 1536 B)` | `18 parents fold 255 children, saves 24.1% (largest parent 1536 B)` |  |
| `(a) L2 inline pair:` | `18 parents fold 188 children, saves 23.6% (largest parent 1080 B)` | `18 parents fold 188 children, saves 23.6% (largest parent 1080 B)` | `18 parents fold 188 children, saves 23.6% (largest parent 1080 B)` |  |
| `inline:` | `1000 keys (100.0%) in 276 nodes` | `1000 keys (100.0%) in 276 nodes` | `1000 keys (100.0%) in 276 nodes` |  |
| `node bytes: headers` | `17.8% (4.43 B/key), datamap 8.9% (2.21), inline entries 64.4% (16.00), child pointers 8.9% (2.21),` | `17.8% (4.43 B/key), datamap 8.9% (2.21), inline entries 64.4% (16.00), child pointers 8.9% (2.21),` | `17.8% (4.43 B/key), datamap 8.9% (2.21), inline entries 64.4% (16.00), child pointers 8.9% (2.21),` |  |
| `deepest entries` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` |  |
| `(o) node bytes as malloc chunks` | `27.14 B/key (+9.2%: a header-free region saves 8.4% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 23.78 B/key (-4.3% vs node B/key); with a 12-byte header too 23.71 B/key (-4.6% vs node B/key, 0 of 277 nodes wide)` | `27.14 B/key (+9.2%: a header-free region saves 8.4% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 23.78 B/key (-4.3% vs node B/key); with a 12-byte header too 23.71 B/key (-4.6% vs node B/key, 0 of 277 nodes wide)` | `27.14 B/key (+9.2%: a header-free region saves 8.4% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 23.78 B/key (-4.3% vs node B/key); with a 12-byte header too 23.71 B/key (-4.6% vs node B/key, 0 of 277 nodes wide)` |  |
| `(d)` | `4-byte child words: 276 words, saves 4.4%` | `4-byte child words: 276 words, saves 4.4%` | `4-byte child words: 276 words, saves 4.4%` |  |
| `(e) variable-width child offsets:` | `19 nodes, saves 4.4% (no width tag counted)` | `19 nodes, saves 4.4% (no width tag counted)` | `19 nodes, saves 4.4% (no width tag counted)` |  |
| `width` | `4B:100.0%` | `4B:100.0%` | `4B:100.0%` |  |
| `(f) inline key suffix: n/a for` | `277 keyed nodes (the stored word is the key; its path, the hash, is not stored)` | `277 keyed nodes (the stored word is the key; its path, the hash, is not stored)` | `277 keyed nodes (the stored word is the key; its path, the hash, is not stored)` |  |
| `(kb) buckets of` | `2..2 keys: 188 buckets hold 376 keys (37.6%), net saves 6.1% of node + bucket bytes (1.50 B/key; lost 0.0%)` | `2..2 keys: 188 buckets hold 376 keys (37.6%), net saves 6.1% of node + bucket bytes (1.50 B/key; lost 0.0%)` | `2..2 keys: 188 buckets hold 376 keys (37.6%), net saves 6.1% of node + bucket bytes (1.50 B/key; lost 0.0%)` |  |
| `tag bytes` | `1B:100.0%` | `1B:100.0%` | `1B:100.0%` |  |
| `(kb) buckets of` | `2..4 keys: 255 buckets hold 598 keys (59.8%), net saves 8.5% of node + bucket bytes (2.10 B/key; lost 0.0%)` | `2..4 keys: 255 buckets hold 598 keys (59.8%), net saves 8.5% of node + bucket bytes (2.10 B/key; lost 0.0%)` | `2..4 keys: 255 buckets hold 598 keys (59.8%), net saves 8.5% of node + bucket bytes (2.10 B/key; lost 0.0%)` |  |
| `tag bytes` | `1B:99.2% 2B:0.8%` | `1B:99.2% 2B:0.8%` | `1B:99.2% 2B:0.8%` |  |
| `(kb) buckets of` | `2..8 keys: 258 buckets hold 613 keys (61.3%), net saves 8.6% of node + bucket bytes (2.13 B/key; lost 0.0%)` | `2..8 keys: 258 buckets hold 613 keys (61.3%), net saves 8.6% of node + bucket bytes (2.13 B/key; lost 0.0%)` | `2..8 keys: 258 buckets hold 613 keys (61.3%), net saves 8.6% of node + bucket bytes (2.13 B/key; lost 0.0%)` |  |
| `tag bytes` | `1B:99.2% 2B:0.8%` | `1B:99.2% 2B:0.8%` | `1B:99.2% 2B:0.8%` |  |
| `(kb) buckets of` | `2..16 keys: 258 buckets hold 613 keys (61.3%), net saves 8.6% of node + bucket bytes (2.13 B/key; lost 0.0%)` | `2..16 keys: 258 buckets hold 613 keys (61.3%), net saves 8.6% of node + bucket bytes (2.13 B/key; lost 0.0%)` | `2..16 keys: 258 buckets hold 613 keys (61.3%), net saves 8.6% of node + bucket bytes (2.13 B/key; lost 0.0%)` |  |
| `tag bytes` | `1B:99.2% 2B:0.8%` | `1B:99.2% 2B:0.8%` | `1B:99.2% 2B:0.8%` |  |
| **`== keyed str, shared Dict (N=1000000): 1 tries, 1000000 keys, 168497 nodes, 21.4 node B/key, 6.93 children/node`** | |  |  |  |
| `sparse (1-2 children)` | `56.0% dense (missing <= 2) 0.6% leaf nodes 0.0%` | `56.0% dense (missing <= 2) 0.6% leaf nodes 0.0%` | `56.0% dense (missing <= 2) 0.6% leaf nodes 0.0%` |  |
| `children` | `1:0.0% 2:56.0% 3-4:4.6% 5-8:2.0% 9-16:29.7% 17-32:7.2% 33-64:0.6%` | `1:0.0% 2:56.0% 3-4:4.6% 5-8:2.0% 9-16:29.7% 17-32:7.2% 33-64:0.6%` | `1:0.0% 2:56.0% 3-4:4.6% 5-8:2.0% 9-16:29.7% 17-32:7.2% 33-64:0.6%` |  |
| `prefix len` | `0:99.1% 1:0.8% 2:0.0%` | `0:99.1% 1:0.8% 2:0.0%` | `0:99.1% 1:0.8% 2:0.0%` |  |
| `no prefix` | `99.1%, all-zero prefix 0.0% of nodes` | `99.1%, all-zero prefix 0.0% of nodes` | `99.1%, all-zero prefix 0.0% of nodes` |  |
| `full` | `1041, missing-1 0, missing-2 0` | `1041, missing-1 0, missing-2 0` | `1041, missing-1 0, missing-2 0` |  |
| `(b) n/a at WIDTH=6: the bitmap alone is` | `64 bits` | `64 bits` | `64 bits` |  |
| `(c) bitmap-free one-word header:` | `1041 dense + 94307 list nodes, saves 3.6%` | `1041 dense + 94307 list nodes, saves 3.6%` | `1041 dense + 94307 list nodes, saves 3.6%` |  |
| `(a) L1 expanded child:` | `51867 parents fold 100133 children, saves 9.3% (largest parent 664 B)` | `51867 parents fold 100133 children, saves 9.3% (largest parent 664 B)` | `51867 parents fold 100133 children, saves 9.3% (largest parent 664 B)` |  |
| `(a) L2 inline pair:` | `50402 parents fold 93975 children, saves 12.2% (largest parent 592 B)` | `50402 parents fold 93975 children, saves 12.2% (largest parent 592 B)` | `50402 parents fold 93975 children, saves 12.2% (largest parent 592 B)` |  |
| `inline:` | `1000000 keys (100.0%) in 167456 nodes` | `1000000 keys (100.0%) in 167456 nodes` | `1000000 keys (100.0%) in 167456 nodes` |  |
| `node bytes: headers` | `12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),` | `12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),` | `12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),` |  |
| `deepest entries` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` |  |
| `(o) node bytes as malloc chunks` | `22.99 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.84 B/key (-2.6% vs node B/key); with a 12-byte header too 20.58 B/key (-3.7% vs node B/key, 0 of 168497 nodes wide)` | `22.99 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.84 B/key (-2.6% vs node B/key); with a 12-byte header too 20.58 B/key (-3.7% vs node B/key, 0 of 168497 nodes wide)` | `22.99 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.84 B/key (-2.6% vs node B/key); with a 12-byte header too 20.58 B/key (-3.7% vs node B/key, 0 of 168497 nodes wide)` |  |
| `(d)` | `4-byte child words: 168496 words, saves 3.2%` | `4-byte child words: 168496 words, saves 3.2%` | `4-byte child words: 168496 words, saves 3.2%` |  |
| `(e) variable-width child offsets:` | `53266 nodes, saves 3.2% (no width tag counted)` | `53266 nodes, saves 3.2% (no width tag counted)` | `53266 nodes, saves 3.2% (no width tag counted)` |  |
| `width` | `1B:0.0% 2B:0.1% 3B:23.0% 4B:76.9%` | `1B:0.0% 2B:0.1% 3B:23.0% 4B:76.9%` | `1B:0.0% 2B:0.1% 3B:23.0% 4B:76.9%` |  |
| `(f) inline key suffix: n/a for` | `168497 keyed nodes (the stored word is the key; its path, the hash, is not stored)` | `168497 keyed nodes (the stored word is the key; its path, the hash, is not stored)` | `168497 keyed nodes (the stored word is the key; its path, the hash, is not stored)` |  |
| `(kb) buckets of` | `2..2 keys: 93975 buckets hold 187950 keys (18.8%), net saves 3.5% of node + bucket bytes (0.75 B/key; lost 0.0%)` | `2..2 keys: 93975 buckets hold 187950 keys (18.8%), net saves 3.5% of node + bucket bytes (0.75 B/key; lost 0.0%)` | `2..2 keys: 93975 buckets hold 187950 keys (18.8%), net saves 3.5% of node + bucket bytes (0.75 B/key; lost 0.0%)` |  |
| `tag bytes` | `1B:99.6% 2B:0.4% 3B:0.0%` | `1B:99.6% 2B:0.4% 3B:0.0%` | `1B:99.6% 2B:0.4% 3B:0.0%` |  |
| `(kb) buckets of` | `2..4 keys: 101580 buckets hold 211610 keys (21.2%), net saves 3.9% of node + bucket bytes (0.82 B/key; lost 0.0%)` | `2..4 keys: 101580 buckets hold 211610 keys (21.2%), net saves 3.9% of node + bucket bytes (0.82 B/key; lost 0.0%)` | `2..4 keys: 101580 buckets hold 211610 keys (21.2%), net saves 3.9% of node + bucket bytes (0.82 B/key; lost 0.0%)` |  |
| `tag bytes` | `1B:99.5% 2B:0.5% 3B:0.0%` | `1B:99.5% 2B:0.5% 3B:0.0%` | `1B:99.5% 2B:0.5% 3B:0.0%` |  |
| `(kb) buckets of` | `2..8 keys: 102891 buckets hold 224935 keys (22.5%), net saves 4.0% of node + bucket bytes (0.86 B/key; lost 0.0%)` | `2..8 keys: 102891 buckets hold 224935 keys (22.5%), net saves 4.0% of node + bucket bytes (0.86 B/key; lost 0.0%)` | `2..8 keys: 102891 buckets hold 224935 keys (22.5%), net saves 4.0% of node + bucket bytes (0.86 B/key; lost 0.0%)` |  |
| `tag bytes` | `1B:99.3% 2B:0.7% 3B:0.0%` | `1B:99.3% 2B:0.7% 3B:0.0%` | `1B:99.3% 2B:0.7% 3B:0.0%` |  |
| `(kb) buckets of` | `2..16 keys: 97122 buckets hold 658054 keys (65.8%), net saves 8.4% of node + bucket bytes (1.80 B/key; lost 0.0%)` | `2..16 keys: 97122 buckets hold 658054 keys (65.8%), net saves 8.4% of node + bucket bytes (1.80 B/key; lost 0.0%)` | `2..16 keys: 97122 buckets hold 658054 keys (65.8%), net saves 8.4% of node + bucket bytes (1.80 B/key; lost 0.0%)` |  |
| `tag bytes` | `1B:88.4% 2B:11.6% 3B:0.1%` | `1B:88.4% 2B:11.6% 3B:0.1%` | `1B:88.4% 2B:11.6% 3B:0.1%` |  |
| **`== keyed points, shared Dict (N=1000000): 1 tries, 1000000 keys, 168872 nodes, 21.4 node B/key, 6.92 children/node`** | |  |  |  |
| `sparse (1-2 children)` | `56.1% dense (missing <= 2) 0.6% leaf nodes 0.0%` | `56.1% dense (missing <= 2) 0.6% leaf nodes 0.0%` | `56.1% dense (missing <= 2) 0.6% leaf nodes 0.0%` |  |
| `children` | `1:0.0% 2:56.1% 3-4:4.5% 5-8:2.1% 9-16:29.6% 17-32:7.1% 33-64:0.6%` | `1:0.0% 2:56.1% 3-4:4.5% 5-8:2.1% 9-16:29.6% 17-32:7.1% 33-64:0.6%` | `1:0.0% 2:56.1% 3-4:4.5% 5-8:2.1% 9-16:29.6% 17-32:7.1% 33-64:0.6%` |  |
| `prefix len` | `0:99.1% 1:0.9% 2:0.0%` | `0:99.1% 1:0.9% 2:0.0%` | `0:99.1% 1:0.9% 2:0.0%` |  |
| `no prefix` | `99.1%, all-zero prefix 0.0% of nodes` | `99.1%, all-zero prefix 0.0% of nodes` | `99.1%, all-zero prefix 0.0% of nodes` |  |
| `full` | `1041, missing-1 0, missing-2 0` | `1041, missing-1 0, missing-2 0` | `1041, missing-1 0, missing-2 0` |  |
| `(b) n/a at WIDTH=6: the bitmap alone is` | `64 bits` | `64 bits` | `64 bits` |  |
| `(c) bitmap-free one-word header:` | `1041 dense + 94680 list nodes, saves 3.6%` | `1041 dense + 94680 list nodes, saves 3.6%` | `1041 dense + 94680 list nodes, saves 3.6%` |  |
| `(a) L1 expanded child:` | `51961 parents fold 100361 children, saves 9.3% (largest parent 648 B)` | `51961 parents fold 100361 children, saves 9.3% (largest parent 648 B)` | `51961 parents fold 100361 children, saves 9.3% (largest parent 648 B)` |  |
| `(a) L2 inline pair:` | `50584 parents fold 94320 children, saves 12.2% (largest parent 560 B)` | `50584 parents fold 94320 children, saves 12.2% (largest parent 560 B)` | `50584 parents fold 94320 children, saves 12.2% (largest parent 560 B)` |  |
| `inline:` | `1000000 keys (100.0%) in 167831 nodes` | `1000000 keys (100.0%) in 167831 nodes` | `1000000 keys (100.0%) in 167831 nodes` |  |
| `node bytes: headers` | `12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),` | `12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),` | `12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),` |  |
| `deepest entries` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` |  |
| `(o) node bytes as malloc chunks` | `23.01 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.85 B/key (-2.6% vs node B/key); with a 12-byte header too 20.59 B/key (-3.8% vs node B/key, 0 of 168872 nodes wide)` | `23.01 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.85 B/key (-2.6% vs node B/key); with a 12-byte header too 20.59 B/key (-3.8% vs node B/key, 0 of 168872 nodes wide)` | `23.01 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.85 B/key (-2.6% vs node B/key); with a 12-byte header too 20.59 B/key (-3.8% vs node B/key, 0 of 168872 nodes wide)` |  |
| `(d)` | `4-byte child words: 168871 words, saves 3.2%` | `4-byte child words: 168871 words, saves 3.2%` | `4-byte child words: 168871 words, saves 3.2%` |  |
| `(e) variable-width child offsets:` | `53422 nodes, saves 3.2% (no width tag counted)` | `53422 nodes, saves 3.2% (no width tag counted)` | `53422 nodes, saves 3.2% (no width tag counted)` |  |
| `width` | `1B:0.0% 2B:0.1% 3B:23.7% 4B:76.2%` | `1B:0.0% 2B:0.1% 3B:23.7% 4B:76.2%` | `1B:0.0% 2B:0.1% 3B:23.7% 4B:76.2%` |  |
| `(f) inline key suffix: n/a for` | `168872 keyed nodes (the stored word is the key; its path, the hash, is not stored)` | `168872 keyed nodes (the stored word is the key; its path, the hash, is not stored)` | `168872 keyed nodes (the stored word is the key; its path, the hash, is not stored)` |  |
| `(kb) buckets of` | `2..2 keys: 94320 buckets hold 188640 keys (18.9%), net saves 3.5% of node + bucket bytes (0.75 B/key; lost 0.0%)` | `2..2 keys: 94320 buckets hold 188640 keys (18.9%), net saves 3.5% of node + bucket bytes (0.75 B/key; lost 0.0%)` | `2..2 keys: 94320 buckets hold 188640 keys (18.9%), net saves 3.5% of node + bucket bytes (0.75 B/key; lost 0.0%)` |  |
| `tag bytes` | `1B:99.6% 2B:0.4%` | `1B:99.6% 2B:0.4%` | `1B:99.6% 2B:0.4%` |  |
| `(kb) buckets of` | `2..4 keys: 101914 buckets hold 212298 keys (21.2%), net saves 3.9% of node + bucket bytes (0.83 B/key; lost 0.0%)` | `2..4 keys: 101914 buckets hold 212298 keys (21.2%), net saves 3.9% of node + bucket bytes (0.83 B/key; lost 0.0%)` | `2..4 keys: 101914 buckets hold 212298 keys (21.2%), net saves 3.9% of node + bucket bytes (0.83 B/key; lost 0.0%)` |  |
| `tag bytes` | `1B:99.5% 2B:0.5%` | `1B:99.5% 2B:0.5%` | `1B:99.5% 2B:0.5%` |  |
| `(kb) buckets of` | `2..8 keys: 103321 buckets hold 226627 keys (22.7%), net saves 4.0% of node + bucket bytes (0.86 B/key; lost 0.0%)` | `2..8 keys: 103321 buckets hold 226627 keys (22.7%), net saves 4.0% of node + bucket bytes (0.86 B/key; lost 0.0%)` | `2..8 keys: 103321 buckets hold 226627 keys (22.7%), net saves 4.0% of node + bucket bytes (0.86 B/key; lost 0.0%)` |  |
| `tag bytes` | `1B:99.3% 2B:0.7%` | `1B:99.3% 2B:0.7%` | `1B:99.3% 2B:0.7%` |  |
| `(kb) buckets of` | `2..16 keys: 97467 buckets hold 658036 keys (65.8%), net saves 8.4% of node + bucket bytes (1.80 B/key; lost 0.0%)` | `2..16 keys: 97467 buckets hold 658036 keys (65.8%), net saves 8.4% of node + bucket bytes (1.80 B/key; lost 0.0%)` | `2..16 keys: 97467 buckets hold 658036 keys (65.8%), net saves 8.4% of node + bucket bytes (1.80 B/key; lost 0.0%)` |  |
| `tag bytes` | `1B:88.2% 2B:11.7% 3B:0.1%` | `1B:88.2% 2B:11.7% 3B:0.1%` | `1B:88.2% 2B:11.7% 3B:0.1%` |  |

## bench_regex

Regex scan speed.

Source: [Linux](linux/report.md) line 959; [Windows](windows/report.md) line 927; [macOS](macos/report.md) line 951.

| Row | Linux | Windows | macOS | Notes |
|---|---|---|---|---|
| `bench_regex:` | `1000000-byte subjects, best of 5` | `1000000-byte subjects, best of 5` | `1000000-byte subjects, best of 5` |  |
| **`row ns/byte matched`** | |  |  |  |
| `literal-run, group` | `0 only 9.97 1000000` | `0 only 19.65 1000000` | `0 only 9.81 1000000` |  |
| `alternation*, group` | `0 only 8.69 1000000` | `0 only 18.38 1000000` | `0 only 10.52 1000000` |  |
| `class+digits, group` | `0 only 11.12 999999` | `0 only 24.76 999999` | `0 only 8.00 999999` |  |
| `non-quantified groups` | `26.53 1000000` | `46.36 1000000` | `20.57 1000000` |  |
| `quantified group (ab)+` | `11.74 1000000` | `20.06 1000000` | `9.41 1000000` |  |
| `quantified group (\d+)(,\d+)*` | `16.56 1000000` | `31.99 1000000` | `14.95 1000000` |  |
| `nested quantified ((a\|b)c)*` | `16.79 1000000` | `29.46 1000000` | `13.99 1000000` |  |
| `scanner (3 rules)` | `12.09 1000000` | `26.18 1000000` | `13.08 1000000` |  |

## bench_served_dict

Served vs shared Dict.

Source: [Linux](linux/report.md) line 974; [Windows](windows/report.md) line 942; [macOS](macos/report.md) line 966.

| Row | Linux | Windows | macOS | Notes |
|---|---|---|---|---|
| `tasks per client scheduler:` | `1` | `1` | `1` |  |
| **`inbox: lanes`** | |  |  |  |
| **`qos: USER_INTERACTIVE on every engine thread (no pinning)`** | |  |  | not on Linux, Windows |
| `served_dict round1 shared S=1 read=95% uniform ops/s` | - | - | `23096946 p50 40 p99 120 p99.9 160 ns scheduler ops/s min 23096946 max 23096946` | not on Linux, Windows |
| `served_dict round2 shared S=1 read=95% uniform ops/s` | - | - | `23103704 p50 40 p99 120 p99.9 160 ns scheduler ops/s min 23103704 max 23103704` | not on Linux, Windows |
| `served_dict round3 shared S=1 read=95% uniform ops/s` | - | - | `23022460 p50 40 p99 120 p99.9 160 ns scheduler ops/s min 23022460 max 23022460` | not on Linux, Windows |
| `served_dict summary shared S=1 read=95% uniform ops/s median` | - | - | `23096946 min 23022460 max 23103704 p99.9 median 160 ns rounds 3` | not on Linux, Windows |
| `served_dict round1 served S=1 read=95% uniform ops/s` | - | - | `2885725 p50 288 p99 416 p99.9 576 ns scheduler ops/s min 2885725 max 2885725` | not on Linux, Windows |
| `served_dict round2 served S=1 read=95% uniform ops/s` | - | - | `2839150 p50 288 p99 448 p99.9 512 ns scheduler ops/s min 2839150 max 2839150` | not on Linux, Windows |
| `served_dict round3 served S=1 read=95% uniform ops/s` | - | - | `2801235 p50 320 p99 448 p99.9 576 ns scheduler ops/s min 2801235 max 2801235` | not on Linux, Windows |
| `served_dict summary served S=1 read=95% uniform ops/s median` | - | - | `2839150 min 2801235 max 2885725 p99.9 median 576 ns rounds 3` | not on Linux, Windows |
| `served_dict round1 shared S=1 read=5% uniform ops/s` | - | - | `6512219 p50 120 p99 160 p99.9 3072 ns scheduler ops/s min 6512219 max 6512219` | not on Linux, Windows |
| `served_dict round2 shared S=1 read=5% uniform ops/s` | - | - | `6485396 p50 120 p99 160 p99.9 3072 ns scheduler ops/s min 6485396 max 6485396` | not on Linux, Windows |
| `served_dict round3 shared S=1 read=5% uniform ops/s` | - | - | `6493569 p50 120 p99 160 p99.9 3072 ns scheduler ops/s min 6493569 max 6493569` | not on Linux, Windows |
| `served_dict summary shared S=1 read=5% uniform ops/s median` | - | - | `6493569 min 6485396 max 6512219 p99.9 median 3072 ns rounds 3` | not on Linux, Windows |
| `served_dict round1 served S=1 read=5% uniform ops/s` | - | - | `2844210 p50 320 p99 416 p99.9 512 ns scheduler ops/s min 2844210 max 2844210` | not on Linux, Windows |
| `served_dict round2 served S=1 read=5% uniform ops/s` | - | - | `2852681 p50 320 p99 416 p99.9 512 ns scheduler ops/s min 2852681 max 2852681` | not on Linux, Windows |
| `served_dict round3 served S=1 read=5% uniform ops/s` | - | - | `2839697 p50 320 p99 416 p99.9 512 ns scheduler ops/s min 2839697 max 2839697` | not on Linux, Windows |
| `served_dict summary served S=1 read=5% uniform ops/s median` | - | - | `2844210 min 2839697 max 2852681 p99.9 median 512 ns rounds 3` | not on Linux, Windows |
| `served_dict round1 shared S=2 read=95% uniform ops/s` | - | - | `34770655 p50 40 p99 240 p99.9 320 ns scheduler ops/s min 17347007 max 17423648` | not on Linux, Windows |
| `served_dict round2 shared S=2 read=95% uniform ops/s` | - | - | `34860117 p50 40 p99 240 p99.9 320 ns scheduler ops/s min 17383919 max 17476198` | not on Linux, Windows |
| `served_dict round3 shared S=2 read=95% uniform ops/s` | - | - | `34854446 p50 40 p99 240 p99.9 320 ns scheduler ops/s min 17378908 max 17475538` | not on Linux, Windows |
| `served_dict summary shared S=2 read=95% uniform ops/s median` | - | - | `34854446 min 34770655 max 34860117 p99.9 median 320 ns rounds 3` | not on Linux, Windows |
| `served_dict round1 served S=2 read=95% uniform ops/s` | - | - | `3513448 p50 480 p99 768 p99.9 1280 ns scheduler ops/s min 1748487 max 1764961` | not on Linux, Windows |
| `served_dict round2 served S=2 read=95% uniform ops/s` | - | - | `3514033 p50 480 p99 768 p99.9 1280 ns scheduler ops/s min 1741764 max 1772269` | not on Linux, Windows |
| `served_dict round3 served S=2 read=95% uniform ops/s` | - | - | `3515261 p50 480 p99 768 p99.9 1152 ns scheduler ops/s min 1714864 max 1800397` | not on Linux, Windows |
| `served_dict summary served S=2 read=95% uniform ops/s median` | - | - | `3514033 min 3513448 max 3515261 p99.9 median 1280 ns rounds 3` | not on Linux, Windows |
| `served_dict round1 shared S=2 read=5% uniform ops/s` | - | - | `6570610 p50 240 p99 448 p99.9 20480 ns scheduler ops/s min 3285177 max 3285433` | not on Linux, Windows |
| `served_dict round2 shared S=2 read=5% uniform ops/s` | - | - | `6558968 p50 240 p99 448 p99.9 20480 ns scheduler ops/s min 3279356 max 3279612` | not on Linux, Windows |
| `served_dict round3 shared S=2 read=5% uniform ops/s` | - | - | `6564216 p50 240 p99 448 p99.9 20480 ns scheduler ops/s min 3281980 max 3282236` | not on Linux, Windows |
| `served_dict summary shared S=2 read=5% uniform ops/s median` | - | - | `6564216 min 6558968 max 6570610 p99.9 median 20480 ns rounds 3` | not on Linux, Windows |
| `served_dict round1 served S=2 read=5% uniform ops/s` | - | - | `3508283 p50 480 p99 768 p99.9 1280 ns scheduler ops/s min 1720099 max 1788183` | not on Linux, Windows |
| `served_dict round2 served S=2 read=5% uniform ops/s` | - | - | `3508587 p50 480 p99 768 p99.9 1152 ns scheduler ops/s min 1742815 max 1765772` | not on Linux, Windows |
| `served_dict round3 served S=2 read=5% uniform ops/s` | - | - | `3505519 p50 480 p99 768 p99.9 1152 ns scheduler ops/s min 1723744 max 1781775` | not on Linux, Windows |
| `served_dict summary served S=2 read=5% uniform ops/s median` | - | - | `3508283 min 3505519 max 3508587 p99.9 median 1152 ns rounds 3` | not on Linux, Windows |
| `served_dict round1 shared S=4 read=95% uniform ops/s` | - | - | `56924940 p50 40 p99 320 p99.9 480 ns scheduler ops/s min 14017987 max 14471450` | not on Linux, Windows |
| `served_dict round2 shared S=4 read=95% uniform ops/s` | - | - | `56900667 p50 40 p99 320 p99.9 480 ns scheduler ops/s min 14097806 max 14311138` | not on Linux, Windows |
| `served_dict round3 shared S=4 read=95% uniform ops/s` | - | - | `56904962 p50 40 p99 320 p99.9 480 ns scheduler ops/s min 14148813 max 14331266` | not on Linux, Windows |
| `served_dict summary shared S=4 read=95% uniform ops/s median` | - | - | `56904962 min 56900667 max 56924940 p99.9 median 480 ns rounds 3` | not on Linux, Windows |
| `served_dict round1 served S=4 read=95% uniform ops/s` | - | - | `5700377 p50 576 p99 1024 p99.9 1408 ns scheduler ops/s min 1397398 max 1471044` | not on Linux, Windows |
| `served_dict round2 served S=4 read=95% uniform ops/s` | - | - | `5709883 p50 576 p99 1024 p99.9 1408 ns scheduler ops/s min 1390656 max 1454405` | not on Linux, Windows |
| `served_dict round3 served S=4 read=95% uniform ops/s` | - | - | `5674860 p50 576 p99 1024 p99.9 1792 ns scheduler ops/s min 1384367 max 1465104` | not on Linux, Windows |
| `served_dict summary served S=4 read=95% uniform ops/s median` | - | - | `5700377 min 5674860 max 5709883 p99.9 median 1408 ns rounds 3` | not on Linux, Windows |
| `served_dict round1 shared S=4 read=5% uniform ops/s` | - | - | `7554328 p50 448 p99 1152 p99.9 24576 ns scheduler ops/s min 1623727 max 2113986` | not on Linux, Windows |
| `served_dict round2 shared S=4 read=5% uniform ops/s` | - | - | `7553160 p50 448 p99 1152 p99.9 24576 ns scheduler ops/s min 1618534 max 2132988` | not on Linux, Windows |
| `served_dict round3 shared S=4 read=5% uniform ops/s` | - | - | `7561544 p50 448 p99 1152 p99.9 24576 ns scheduler ops/s min 1643259 max 2100869` | not on Linux, Windows |
| `served_dict summary shared S=4 read=5% uniform ops/s median` | - | - | `7554328 min 7553160 max 7561544 p99.9 median 24576 ns rounds 3` | not on Linux, Windows |
| `served_dict round1 served S=4 read=5% uniform ops/s` | - | - | `5695709 p50 576 p99 1024 p99.9 1408 ns scheduler ops/s min 1385316 max 1474332` | not on Linux, Windows |
| `served_dict round2 served S=4 read=5% uniform ops/s` | - | - | `5683625 p50 576 p99 1024 p99.9 1408 ns scheduler ops/s min 1387810 max 1474912` | not on Linux, Windows |
| `served_dict round3 served S=4 read=5% uniform ops/s` | - | - | `5672770 p50 576 p99 1024 p99.9 1536 ns scheduler ops/s min 1381662 max 1455193` | not on Linux, Windows |
| `served_dict summary served S=4 read=5% uniform ops/s median` | - | - | `5683625 min 5672770 max 5695709 p99.9 median 1408 ns rounds 3` | not on Linux, Windows |
| `served_dict round1 shared S=1 read=95% uniform ops/s` | `15223663 p50 40 p99 160 p99.9 192 ns scheduler ops/s min 15223663 max 15223663` | `9459864 p50 96 p99 288 p99.9 384 ns scheduler ops/s min 9459864 max 9459864` | - | not on macOS |
| `served_dict round2 shared S=1 read=95% uniform ops/s` | `15233505 p50 40 p99 160 p99.9 192 ns scheduler ops/s min 15233505 max 15233505` | `9443469 p50 96 p99 288 p99.9 384 ns scheduler ops/s min 9443469 max 9443469` | - | not on macOS |
| `served_dict round3 shared S=1 read=95% uniform ops/s` | `15213307 p50 40 p99 160 p99.9 192 ns scheduler ops/s min 15213307 max 15213307` | `9436359 p50 96 p99 288 p99.9 384 ns scheduler ops/s min 9436359 max 9436359` | - | not on macOS |
| `served_dict summary shared S=1 read=95% uniform ops/s median` | `15223663 min 15213307 max 15233505 p99.9 median 192 ns rounds 3` | `9443469 min 9436359 max 9459864 p99.9 median 384 ns rounds 3` | - | not on macOS |
| `served_dict round1 served S=1 read=95% uniform ops/s` | `2565614 p50 320 p99 352 p99.9 512 ns scheduler ops/s min 2565614 max 2565614` | `1761866 p50 480 p99 576 p99.9 640 ns scheduler ops/s min 1761866 max 1761866` | - | not on macOS |
| `served_dict round2 served S=1 read=95% uniform ops/s` | `2528622 p50 320 p99 352 p99.9 576 ns scheduler ops/s min 2528622 max 2528622` | `1771582 p50 480 p99 576 p99.9 640 ns scheduler ops/s min 1771582 max 1771582` | - | not on macOS |
| `served_dict round3 served S=1 read=95% uniform ops/s` | `2556158 p50 320 p99 448 p99.9 640 ns scheduler ops/s min 2556158 max 2556158` | `1766320 p50 480 p99 576 p99.9 640 ns scheduler ops/s min 1766320 max 1766320` | - | not on macOS |
| `served_dict summary served S=1 read=95% uniform ops/s median` | `2556158 min 2528622 max 2565614 p99.9 median 576 ns rounds 3` | `1766320 min 1761866 max 1771582 p99.9 median 640 ns rounds 3` | - | not on macOS |
| `served_dict round1 shared S=1 read=5% uniform ops/s` | `5065129 p50 160 p99 208 p99.9 2816 ns scheduler ops/s min 5065129 max 5065129` | `2759596 p50 288 p99 384 p99.9 6144 ns scheduler ops/s min 2759596 max 2759596` | - | not on macOS |
| `served_dict round2 shared S=1 read=5% uniform ops/s` | `5082860 p50 160 p99 192 p99.9 2560 ns scheduler ops/s min 5082860 max 5082860` | `2782170 p50 288 p99 384 p99.9 5120 ns scheduler ops/s min 2782170 max 2782170` | - | not on macOS |
| `served_dict round3 shared S=1 read=5% uniform ops/s` | `5069481 p50 160 p99 192 p99.9 2560 ns scheduler ops/s min 5069481 max 5069481` | `2778379 p50 288 p99 384 p99.9 5632 ns scheduler ops/s min 2778379 max 2778379` | - | not on macOS |
| `served_dict summary shared S=1 read=5% uniform ops/s median` | `5069481 min 5065129 max 5082860 p99.9 median 2560 ns rounds 3` | `2778379 min 2759596 max 2782170 p99.9 median 5632 ns rounds 3` | - | not on macOS |
| `served_dict round1 served S=1 read=5% uniform ops/s` | `2554647 p50 320 p99 384 p99.9 512 ns scheduler ops/s min 2554647 max 2554647` | `1747786 p50 480 p99 576 p99.9 640 ns scheduler ops/s min 1747786 max 1747786` | - | not on macOS |
| `served_dict round2 served S=1 read=5% uniform ops/s` | `2547213 p50 320 p99 352 p99.9 512 ns scheduler ops/s min 2547213 max 2547213` | `1751688 p50 480 p99 576 p99.9 640 ns scheduler ops/s min 1751688 max 1751688` | - | not on macOS |
| `served_dict round3 served S=1 read=5% uniform ops/s` | `2591033 p50 320 p99 352 p99.9 576 ns scheduler ops/s min 2591033 max 2591033` | `1754893 p50 480 p99 640 p99.9 640 ns scheduler ops/s min 1754893 max 1754893` | - | not on macOS |
| `served_dict summary served S=1 read=5% uniform ops/s median` | `2554647 min 2547213 max 2591033 p99.9 median 512 ns rounds 3` | `1751688 min 1747786 max 1754893 p99.9 median 640 ns rounds 3` | - | not on macOS |
| `served_dict round1 shared S=2 read=95% uniform ops/s` | `23343685 p50 48 p99 224 p99.9 320 ns scheduler ops/s min 11651875 max 11691810` | `15455261 p50 96 p99 480 p99.9 640 ns scheduler ops/s min 7713299 max 7741962` | - | not on macOS |
| `served_dict round2 shared S=2 read=95% uniform ops/s` | `23355737 p50 48 p99 224 p99.9 320 ns scheduler ops/s min 11662893 max 11692844` | `15453928 p50 96 p99 480 p99.9 640 ns scheduler ops/s min 7708284 max 7745644` | - | not on macOS |
| `served_dict round3 shared S=2 read=95% uniform ops/s` | `23319280 p50 48 p99 224 p99.9 320 ns scheduler ops/s min 11653624 max 11665656` | `15400933 p50 96 p99 480 p99.9 640 ns scheduler ops/s min 7696117 max 7704816` | - | not on macOS |
| `served_dict summary shared S=2 read=95% uniform ops/s median` | `23343685 min 23319280 max 23355737 p99.9 median 320 ns rounds 3` | `15453928 min 15400933 max 15455261 p99.9 median 640 ns rounds 3` | - | not on macOS |
| `served_dict round1 served S=2 read=95% uniform ops/s` | `4615620 p50 384 p99 480 p99.9 704 ns scheduler ops/s min 2234355 max 2381265` | `2797377 p50 576 p99 768 p99.9 1024 ns scheduler ops/s min 1395234 max 1402143` | - | not on macOS |
| `served_dict round2 served S=2 read=95% uniform ops/s` | `4678106 p50 384 p99 512 p99.9 1024 ns scheduler ops/s min 2301329 max 2376777` | `2864205 p50 576 p99 768 p99.9 960 ns scheduler ops/s min 1410593 max 1453612` | - | not on macOS |
| `served_dict round3 served S=2 read=95% uniform ops/s` | `4537681 p50 384 p99 480 p99.9 704 ns scheduler ops/s min 2261370 max 2276311` | `2809026 p50 576 p99 768 p99.9 960 ns scheduler ops/s min 1379888 max 1429138` | - | not on macOS |
| `served_dict summary served S=2 read=95% uniform ops/s median` | `4615620 min 4537681 max 4678106 p99.9 median 704 ns rounds 3` | `2809026 min 2797377 max 2864205 p99.9 median 960 ns rounds 3` | - | not on macOS |
| `served_dict round1 shared S=2 read=5% uniform ops/s` | `5464746 p50 320 p99 512 p99.9 18432 ns scheduler ops/s min 2732117 max 2732629` | `3136880 p50 576 p99 960 p99.9 36864 ns scheduler ops/s min 1547456 max 1589424` | - | not on macOS |
| `served_dict round2 shared S=2 read=5% uniform ops/s` | `5533650 p50 320 p99 512 p99.9 18432 ns scheduler ops/s min 2748522 max 2785128` | `3115603 p50 576 p99 960 p99.9 36864 ns scheduler ops/s min 1533623 max 1581980` | - | not on macOS |
| `served_dict round3 shared S=2 read=5% uniform ops/s` | `5573510 p50 320 p99 512 p99.9 18432 ns scheduler ops/s min 2751814 max 2821697` | `3121119 p50 576 p99 960 p99.9 36864 ns scheduler ops/s min 1532539 max 1588580` | - | not on macOS |
| `served_dict summary shared S=2 read=5% uniform ops/s median` | `5533650 min 5464746 max 5573510 p99.9 median 18432 ns rounds 3` | `3121119 min 3115603 max 3136880 p99.9 median 36864 ns rounds 3` | - | not on macOS |
| `served_dict round1 served S=2 read=5% uniform ops/s` | `4684005 p50 384 p99 480 p99.9 704 ns scheduler ops/s min 2272468 max 2411537` | `2839379 p50 576 p99 768 p99.9 960 ns scheduler ops/s min 1390385 max 1448993` | - | not on macOS |
| `served_dict round2 served S=2 read=5% uniform ops/s` | `4694371 p50 384 p99 480 p99.9 704 ns scheduler ops/s min 2286243 max 2408128` | `2850265 p50 576 p99 768 p99.9 960 ns scheduler ops/s min 1415314 max 1434951` | - | not on macOS |
| `served_dict round3 served S=2 read=5% uniform ops/s` | `4545907 p50 384 p99 480 p99.9 704 ns scheduler ops/s min 2257307 max 2288600` | `2766380 p50 576 p99 768 p99.9 960 ns scheduler ops/s min 1378491 max 1387889` | - | not on macOS |
| `served_dict summary served S=2 read=5% uniform ops/s median` | `4684005 min 4545907 max 4694371 p99.9 median 704 ns rounds 3` | `2839379 min 2766380 max 2850265 p99.9 median 960 ns rounds 3` | - | not on macOS |
| `served_dict round1 shared S=4 read=95% uniform ops/s` | `38540954 p50 64 p99 320 p99.9 448 ns scheduler ops/s min 9537387 max 9710691` | `27129437 p50 96 p99 576 p99.9 768 ns scheduler ops/s min 6760353 max 6819206` | - | not on macOS |
| `served_dict round2 shared S=4 read=95% uniform ops/s` | `38393818 p50 64 p99 320 p99.9 480 ns scheduler ops/s min 9508092 max 9658867` | `26316010 p50 96 p99 576 p99.9 896 ns scheduler ops/s min 6373822 max 6786869` | - | not on macOS |
| `served_dict round3 shared S=4 read=95% uniform ops/s` | `38588521 p50 64 p99 320 p99.9 448 ns scheduler ops/s min 9556447 max 9722582` | `26933643 p50 96 p99 576 p99.9 768 ns scheduler ops/s min 6708207 max 6758614` | - | not on macOS |
| `served_dict summary shared S=4 read=95% uniform ops/s median` | `38540954 min 38393818 max 38588521 p99.9 median 448 ns rounds 3` | `26933643 min 26316010 max 27129437 p99.9 median 768 ns rounds 3` | - | not on macOS |
| `served_dict round1 served S=4 read=95% uniform ops/s` | `7074516 p50 512 p99 768 p99.9 1280 ns scheduler ops/s min 1721706 max 1805927` | `4377969 p50 768 p99 1280 p99.9 2816 ns scheduler ops/s min 1027148 max 1181111` | - | not on macOS |
| `served_dict round2 served S=4 read=95% uniform ops/s` | `6966232 p50 512 p99 768 p99.9 1024 ns scheduler ops/s min 1672127 max 1785690` | `4326219 p50 768 p99 1280 p99.9 2816 ns scheduler ops/s min 1053020 max 1131738` | - | not on macOS |
| `served_dict round3 served S=4 read=95% uniform ops/s` | `7218431 p50 512 p99 768 p99.9 1280 ns scheduler ops/s min 1764140 max 1842315` | `4429723 p50 640 p99 1280 p99.9 2816 ns scheduler ops/s min 1065048 max 1149614` | - | not on macOS |
| `served_dict summary served S=4 read=95% uniform ops/s median` | `7074516 min 6966232 max 7218431 p99.9 median 1280 ns rounds 3` | `4377969 min 4326219 max 4429723 p99.9 median 2816 ns rounds 3` | - | not on macOS |
| `served_dict round1 shared S=4 read=5% uniform ops/s` | `7268479 p50 480 p99 896 p99.9 20480 ns scheduler ops/s min 1803680 max 1843870` | `4276747 p50 768 p99 1664 p99.9 40960 ns scheduler ops/s min 1057800 max 1076735` | - | not on macOS |
| `served_dict round2 shared S=4 read=5% uniform ops/s` | `7233918 p50 480 p99 896 p99.9 20480 ns scheduler ops/s min 1787809 max 1837726` | `4174191 p50 768 p99 1792 p99.9 40960 ns scheduler ops/s min 975599 max 1087951` | - | not on macOS |
| `served_dict round3 shared S=4 read=5% uniform ops/s` | `7274053 p50 480 p99 896 p99.9 20480 ns scheduler ops/s min 1799314 max 1851535` | `4040495 p50 896 p99 1792 p99.9 40960 ns scheduler ops/s min 974295 max 1051583` | - | not on macOS |
| `served_dict summary shared S=4 read=5% uniform ops/s median` | `7268479 min 7233918 max 7274053 p99.9 median 20480 ns rounds 3` | `4174191 min 4040495 max 4276747 p99.9 median 40960 ns rounds 3` | - | not on macOS |
| `served_dict round1 served S=4 read=5% uniform ops/s` | `7020318 p50 512 p99 768 p99.9 1408 ns scheduler ops/s min 1667420 max 1809366` | `4411527 p50 768 p99 1280 p99.9 2560 ns scheduler ops/s min 1029009 max 1212438` | - | not on macOS |
| `served_dict round2 served S=4 read=5% uniform ops/s` | `7262124 p50 480 p99 768 p99.9 960 ns scheduler ops/s min 1724799 max 1879694` | `4466118 p50 768 p99 1280 p99.9 2560 ns scheduler ops/s min 1037360 max 1210597` | - | not on macOS |
| `served_dict round3 served S=4 read=5% uniform ops/s` | `6974479 p50 512 p99 768 p99.9 1024 ns scheduler ops/s min 1652110 max 1778885` | `4428346 p50 768 p99 1280 p99.9 2816 ns scheduler ops/s min 1045041 max 1200094` | - | not on macOS |
| `served_dict summary served S=4 read=5% uniform ops/s median` | `7020318 min 6974479 max 7262124 p99.9 median 1024 ns rounds 3` | `4428346 min 4411527 max 4466118 p99.9 median 2560 ns rounds 3` | - | not on macOS |

## bench_shared_coll

Shared collections through the language.

Source: [Linux](linux/report.md) line 1029; Windows: not in its report; [macOS](macos/report.md) line 1022.

| Row | Linux | Windows | macOS | Notes |
|---|---|---|---|---|
| **`# Shared collections through the language (bench/shared_coll)`** | |  |  |  |
| `` Profile `report`, build `build-rel`. `` | `1-minute load at run start: min 2.48, max 12.08; at the end 12.08. A row measured above load 1 is not an idle-box number.` | - | `1-minute load at run start: min 2.22, max 15.17; at the end 11.12. A row measured above load 1 is not an idle-box number.` |  |
| **`## Speed (Mops/s, best of the trials ± spread)`** | |  |  |  |
| **`` W = S client tasks, one per scheduler. `served` is the served Dict (every op one message to its owner task, gitea #1189), `sv/sh` it over the shared Dict; `ratio` is the shared Dict over the best control (owner or batching owner) at the same S; `active` counts the schedulers whose slice time reached a tenth of the busiest one's in the shared Dict run (VELO_SCHEDSTATS). The floor rows are one task: a local `Dict` and a `shared Dict`. ``** | |  |  |  |
| **`### native, rand keys`** | |  |  |  |
| **`\| mix \| S \| shared Dict \| served \| sv/sh \| owner \| batch (B=64) \| ratio \| active \|`** | |  |  |  |
| (starts `99`, #1) | `99 \| Dict floor \| 54.05 \| \| \| \| \| \|` | - | `99 \| Dict floor \| 55.90 \| \| \| \| \| \|` |  |
| (starts `99`, #2) | `99 \| shared Dict floor \| 43.23 \| \| \| \| \| \|` | - | `99 \| shared Dict floor \| 51.90 \| \| \| \| \| \|` |  |
| (starts `99`, #3) | `99 \| 1 \| 43.56 \| 3.26 \| 0.07x \| 2.79 \| 25.66 \| 1.7x \| 1/1` | - | `99 \| 1 \| 51.75 \| 8.70 \| 0.17x \| 6.71 \| 46.66 \| 1.1x \| 1/1` |  |
| (starts `99`, #4) | `99 \| 8 \| 141.98 \| 3.24 \| 0.02x \| 1.25 \| 25.30 \| 5.6x \| 8/8` | - | `99 \| 8 \| 179.38 \| 3.15 \| 0.02x \| 1.02 \| 32.74 \| 5.5x \| 8/8` |  |
| (starts `99`, #5) | `99 \| 32 \| 152.69 \| 1.32 \| 0.01x \| 1.40 \| 19.48 \| 7.8x \| 32/32` | - | `99 \| 32 \| 187.35 \| 2.30 \| 0.01x \| 0.23 \| 9.25 \| 20.3x \| 32/32` |  |
| (starts `90`, #1) | `90 \| Dict floor \| 49.92 \| \| \| \| \| \|` | - | `90 \| Dict floor \| 59.88 \| \| \| \| \| \|` |  |
| (starts `90`, #2) | `90 \| shared Dict floor \| 30.23 \| \| \| \| \| \|` | - | `90 \| shared Dict floor \| 35.97 \| \| \| \| \| \|` |  |
| (starts `90`, #3) | `90 \| 1 \| 28.72 \| 3.28 \| 0.11x \| 2.89 \| 24.75 \| 1.2x \| 1/1` | - | `90 \| 1 \| 35.80 \| 8.68 \| 0.24x \| 6.62 \| 44.05 \| 0.8x \| 1/1` |  |
| (starts `90`, #4) | `90 \| 8 \| 35.14 \| 3.51 \| 0.10x \| 1.63 \| 18.70 \| 1.9x \| 8/8` | - | `90 \| 8 \| 49.36 \| 3.08 \| 0.06x \| 1.05 \| 17.18 \| 2.9x \| 8/8` |  |
| (starts `90`, #5) | `90 \| 32 \| 28.92 \| 1.21 \| 0.04x \| 1.75 \| 10.59 \| 2.7x \| 32/32` | - | `90 \| 32 \| 39.09 \| 1.86 \| 0.05x \| 0.26 \| 8.19 \| 4.8x \| 32/32` |  |
| (starts `50`, #1) | `50 \| Dict floor \| 38.49 \| \| \| \| \| \|` | - | `50 \| Dict floor \| 48.38 \| \| \| \| \| \|` |  |
| (starts `50`, #2) | `50 \| shared Dict floor \| 13.44 \| \| \| \| \| \|` | - | `50 \| shared Dict floor \| 14.92 \| \| \| \| \| \|` |  |
| (starts `50`, #3) | `50 \| 1 \| 13.34 \| 3.31 \| 0.25x \| 2.75 \| 21.84 \| 0.6x \| 1/1` | - | `50 \| 1 \| 14.99 \| 8.50 \| 0.57x \| 6.29 \| 35.18 \| 0.4x \| 1/1` |  |
| (starts `50`, #4) | `50 \| 8 \| 7.61 \| 3.66 \| 0.48x \| 1.81 \| 7.23 \| 1.1x \| 8/8` | - | `50 \| 8 \| 10.33 \| 3.14 \| 0.30x \| 0.96 \| 6.23 \| 1.7x \| 8/8` |  |
| (starts `50`, #5) | `50 \| 32 \| 8.07 \| 1.63 \| 0.20x \| 1.21 \| 3.46 \| 2.3x \| 32/32` | - | `50 \| 32 \| 7.07 \| 2.18 \| 0.31x \| 0.22 \| 3.21 \| 2.2x \| 32/32` |  |
| **`### native, dense keys`** | |  |  |  |
| **`\| mix \| S \| shared Dict \| served \| sv/sh \| owner \| batch (B=64) \| ratio \| active \|`** | |  |  |  |
| (starts `99`, #1) | `99 \| Dict floor \| 76.64 \| \| \| \| \| \|` | - | `99 \| Dict floor \| 151.35 \| \| \| \| \| \|` |  |
| (starts `99`, #2) | `99 \| shared Dict floor \| 68.50 \| \| \| \| \| \|` | - | `99 \| shared Dict floor \| 89.86 \| \| \| \| \| \|` |  |
| (starts `99`, #3) | `99 \| 1 \| 68.66 \| 3.33 \| 0.05x \| 2.75 \| 27.88 \| 2.5x \| 1/1` | - | `99 \| 1 \| 89.11 \| 8.78 \| 0.10x \| 6.75 \| 55.62 \| 1.6x \| 1/1` |  |
| (starts `99`, #4) | `99 \| 8 \| 187.92 \| 4.01 \| 0.02x \| 1.95 \| 27.58 \| 6.8x \| 8/8` | - | `99 \| 8 \| 267.16 \| 3.11 \| 0.01x \| 1.00 \| 37.03 \| 7.2x \| 8/8` |  |
| (starts `99`, #5) | `99 \| 32 \| 162.61 \| 2.25 \| 0.01x \| 1.06 \| 15.47 \| 10.5x \| 32/32` | - | `99 \| 32 \| 274.88 \| 2.36 \| 0.01x \| 0.32 \| 9.20 \| 29.9x \| 32/32` |  |
| (starts `90`, #1) | `90 \| Dict floor \| 70.44 \| \| \| \| \| \|` | - | `90 \| Dict floor \| 119.45 \| \| \| \| \| \|` |  |
| (starts `90`, #2) | `90 \| shared Dict floor \| 44.87 \| \| \| \| \| \|` | - | `90 \| shared Dict floor \| 55.25 \| \| \| \| \| \|` |  |
| (starts `90`, #3) | `90 \| 1 \| 44.88 \| 3.28 \| 0.07x \| 2.88 \| 28.07 \| 1.6x \| 1/1` | - | `90 \| 1 \| 55.16 \| 8.75 \| 0.16x \| 6.68 \| 53.16 \| 1.0x \| 1/1` |  |
| (starts `90`, #4) | `90 \| 8 \| 36.03 \| 3.55 \| 0.10x \| 1.49 \| 19.18 \| 1.9x \| 8/8` | - | `90 \| 8 \| 53.10 \| 3.11 \| 0.06x \| 1.03 \| 18.30 \| 2.9x \| 8/8` |  |
| (starts `90`, #5) | `90 \| 32 \| 22.43 \| 1.21 \| 0.05x \| 1.80 \| 9.58 \| 2.3x \| 32/32` | - | `90 \| 32 \| 23.75 \| 2.46 \| 0.10x \| 0.31 \| 8.23 \| 2.9x \| 32/32` |  |
| (starts `50`, #1) | `50 \| Dict floor \| 44.48 \| \| \| \| \| \|` | - | `50 \| Dict floor \| 63.80 \| \| \| \| \| \|` |  |
| (starts `50`, #2) | `50 \| shared Dict floor \| 16.93 \| \| \| \| \| \|` | - | `50 \| shared Dict floor \| 20.07 \| \| \| \| \| \|` |  |
| (starts `50`, #3) | `50 \| 1 \| 18.09 \| 3.33 \| 0.18x \| 2.82 \| 22.65 \| 0.8x \| 1/1` | - | `50 \| 1 \| 20.13 \| 8.54 \| 0.42x \| 6.30 \| 38.70 \| 0.5x \| 1/1` |  |
| (starts `50`, #4) | `50 \| 8 \| 7.95 \| 3.10 \| 0.39x \| 1.33 \| 7.72 \| 1.0x \| 8/8` | - | `50 \| 8 \| 10.48 \| 3.11 \| 0.30x \| 1.01 \| 6.45 \| 1.6x \| 8/8` |  |
| (starts `50`, #5) | `50 \| 32 \| 4.92 \| 1.59 \| 0.32x \| 0.82 \| 3.57 \| 1.4x \| 32/32` | - | `50 \| 32 \| 4.96 \| 1.68 \| 0.34x \| 0.18 \| 3.15 \| 1.6x \| 32/32` |  |
| **`### native, enum keys`** | |  |  |  |
| **`\| mix \| S \| shared Dict \| served \| sv/sh \| owner \| batch (B=64) \| ratio \| active \|`** | |  |  |  |
| (starts `99`, #1) | `99 \| Dict floor \| 78.35 \| \| \| \| \| \|` | - | `99 \| Dict floor \| 81.95 \| \| \| \| \| \|` |  |
| (starts `99`, #2) | `99 \| shared Dict floor \| 67.92 \| \| \| \| \| \|` | - | `99 \| shared Dict floor \| 95.01 \| \| \| \| \| \|` |  |
| (starts `99`, #3) | `99 \| 1 \| 68.93 \| - \| - \| 2.96 \| 28.36 \| 2.4x \| 1/1` | - | `99 \| 1 \| 94.68 \| - \| - \| 7.04 \| 57.02 \| 1.7x \| 1/1` |  |
| (starts `99`, #4) | `99 \| 8 \| 199.97 \| - \| - \| 1.80 \| 29.19 \| 6.9x \| 8/8` | - | `99 \| 8 \| 286.04 \| - \| - \| 1.02 \| 43.90 \| 6.5x \| 8/8` |  |
| (starts `99`, #5) | `99 \| 32 \| 159.47 \| - \| - \| 1.44 \| 24.95 \| 6.4x \| 32/32` | - | `99 \| 32 \| 297.91 \| - \| - \| 0.24 \| 10.60 \| 28.1x \| 32/32` |  |
| (starts `90`, #1) | `90 \| Dict floor \| 74.72 \| \| \| \| \| \|` | - | `90 \| Dict floor \| 117.65 \| \| \| \| \| \|` |  |
| (starts `90`, #2) | `90 \| shared Dict floor \| 49.87 \| \| \| \| \| \|` | - | `90 \| shared Dict floor \| 62.83 \| \| \| \| \| \|` |  |
| (starts `90`, #3) | `90 \| 1 \| 50.18 \| - \| - \| 2.92 \| 28.74 \| 1.7x \| 1/1` | - | `90 \| 1 \| 63.37 \| - \| - \| 7.04 \| 56.16 \| 1.1x \| 1/1` |  |
| (starts `90`, #4) | `90 \| 8 \| 32.36 \| - \| - \| 1.68 \| 27.62 \| 1.2x \| 8/8` | - | `90 \| 8 \| 46.77 \| - \| - \| 1.03 \| 42.58 \| 1.1x \| 8/8` |  |
| (starts `90`, #5) | `90 \| 32 \| 30.76 \| - \| - \| 1.07 \| 19.07 \| 1.6x \| 32/32` | - | `90 \| 32 \| 38.17 \| - \| - \| 0.21 \| 9.27 \| 4.1x \| 32/32` |  |
| (starts `50`, #1) | `50 \| Dict floor \| 80.00 \| \| \| \| \| \|` | - | `50 \| Dict floor \| 116.20 \| \| \| \| \| \|` |  |
| (starts `50`, #2) | `50 \| shared Dict floor \| 23.31 \| \| \| \| \| \|` | - | `50 \| shared Dict floor \| 26.24 \| \| \| \| \| \|` |  |
| (starts `50`, #3) | `50 \| 1 \| 23.53 \| - \| - \| 2.86 \| 28.76 \| 0.8x \| 1/1` | - | `50 \| 1 \| 26.18 \| - \| - \| 7.00 \| 58.85 \| 0.4x \| 1/1` |  |
| (starts `50`, #4) | `50 \| 8 \| 6.69 \| - \| - \| 1.54 \| 19.11 \| 0.4x \| 8/8` | - | `50 \| 8 \| 9.21 \| - \| - \| 1.04 \| 44.92 \| 0.2x \| 8/8` |  |
| (starts `50`, #5) | `50 \| 32 \| 7.27 \| - \| - \| 1.20 \| 25.38 \| 0.3x \| 32/32` | - | `50 \| 32 \| 5.52 \| - \| - \| 0.24 \| 9.91 \| 0.6x \| 32/32` |  |
| **`### native, str keys`** | |  |  |  |
| **`\| mix \| S \| shared Dict \| served \| sv/sh \| owner \| batch (B=64) \| ratio \| active \|`** | |  |  |  |
| (starts `99`, #1) | `99 \| Dict floor \| 28.66 \| \| \| \| \| \|` | - | `99 \| Dict floor \| 32.08 \| \| \| \| \| \|` |  |
| (starts `99`, #2) | `99 \| shared Dict floor \| 20.84 \| \| \| \| \| \|` | - | `99 \| shared Dict floor \| 22.87 \| \| \| \| \| \|` |  |
| (starts `99`, #3) | `99 \| 1 \| 20.80 \| - \| - \| 2.57 \| 17.49 \| 1.2x \| 1/1` | - | `99 \| 1 \| 22.93 \| - \| - \| 6.02 \| 28.13 \| 0.8x \| 1/1` |  |
| (starts `99`, #4) | `99 \| 8 \| 83.39 \| - \| - \| 1.90 \| 17.96 \| 4.6x \| 8/8` | - | `99 \| 8 \| 101.78 \| - \| - \| 0.97 \| 21.06 \| 4.8x \| 8/8` |  |
| (starts `99`, #5) | `99 \| 32 \| 126.03 \| - \| - \| 1.01 \| 16.08 \| 7.8x \| 32/32` | - | `99 \| 32 \| 118.83 \| - \| - \| 0.29 \| 8.84 \| 13.4x \| 32/32` |  |
| (starts `90`, #1) | `90 \| Dict floor \| 27.04 \| \| \| \| \| \|` | - | `90 \| Dict floor \| 32.85 \| \| \| \| \| \|` |  |
| (starts `90`, #2) | `90 \| shared Dict floor \| 16.90 \| \| \| \| \| \|` | - | `90 \| shared Dict floor \| 18.38 \| \| \| \| \| \|` |  |
| (starts `90`, #3) | `90 \| 1 \| 16.91 \| - \| - \| 2.68 \| 17.16 \| 1.0x \| 1/1` | - | `90 \| 1 \| 18.33 \| - \| - \| 5.92 \| 26.64 \| 0.7x \| 1/1` |  |
| (starts `90`, #4) | `90 \| 8 \| 36.23 \| - \| - \| 1.55 \| 13.80 \| 2.6x \| 8/8` | - | `90 \| 8 \| 42.94 \| - \| - \| 0.97 \| 15.08 \| 2.8x \| 8/8` |  |
| (starts `90`, #5) | `90 \| 32 \| 26.24 \| - \| - \| 1.06 \| 9.01 \| 2.9x \| 32/32` | - | `90 \| 32 \| 35.52 \| - \| - \| 0.22 \| 8.26 \| 4.3x \| 32/32` |  |
| (starts `50`, #1) | `50 \| Dict floor \| 21.53 \| \| \| \| \| \|` | - | `50 \| Dict floor \| 26.51 \| \| \| \| \| \|` |  |
| (starts `50`, #2) | `50 \| shared Dict floor \| 9.33 \| \| \| \| \| \|` | - | `50 \| shared Dict floor \| 10.15 \| \| \| \| \| \|` |  |
| (starts `50`, #3) | `50 \| 1 \| 9.40 \| - \| - \| 2.62 \| 14.11 \| 0.7x \| 1/1` | - | `50 \| 1 \| 10.12 \| - \| - \| 5.56 \| 22.01 \| 0.5x \| 1/1` |  |
| (starts `50`, #4) | `50 \| 8 \| 7.59 \| - \| - \| 1.75 \| 6.00 \| 1.3x \| 8/8` | - | `50 \| 8 \| 9.93 \| - \| - \| 1.02 \| 7.37 \| 1.3x \| 8/8` |  |
| (starts `50`, #5) | `50 \| 32 \| 5.95 \| - \| - \| 0.85 \| 3.15 \| 1.9x \| 32/32` | - | `50 \| 32 \| 4.69 \| - \| - \| 0.22 \| 4.37 \| 1.1x \| 32/32` |  |
| **`### vm, rand keys`** | |  |  |  |
| **`\| mix \| S \| shared Dict \| served \| sv/sh \| owner \| batch (B=64) \| ratio \| active \|`** | |  |  |  |
| (starts `99`, #1) | `99 \| Dict floor \| 3.20 \| \| \| \| \| \|` | - | `99 \| Dict floor \| 3.30 \| \| \| \| \| \|` |  |
| (starts `99`, #2) | `99 \| shared Dict floor \| 2.99 \| \| \| \| \| \|` | - | `99 \| shared Dict floor \| 3.11 \| \| \| \| \| \|` |  |
| (starts `99`, #3) | `99 \| 1 \| 3.01 \| 1.55 \| 0.51x \| 1.38 \| 1.96 \| 1.5x \| 1/1` | - | `99 \| 1 \| 3.18 \| 2.46 \| 0.77x \| 2.06 \| 2.45 \| 1.3x \| 1/1` |  |
| (starts `99`, #4) | `99 \| 8 \| 20.88 \| 1.59 \| 0.08x \| 1.63 \| 4.98 \| 4.2x \| 8/8` | - | `99 \| 8 \| 16.58 \| 2.78 \| 0.17x \| 1.05 \| 5.71 \| 2.9x \| 8/8` |  |
| (starts `99`, #5) | `99 \| 32 \| 29.52 \| 1.39 \| 0.05x \| 1.46 \| 5.53 \| 5.3x \| 32/32` | - | `99 \| 32 \| 21.22 \| 1.73 \| 0.08x \| 0.43 \| 5.73 \| 3.7x \| 32/32` |  |
| (starts `90`, #1) | `90 \| Dict floor \| 3.05 \| \| \| \| \| \|` | - | `90 \| Dict floor \| 3.20 \| \| \| \| \| \|` |  |
| (starts `90`, #2) | `90 \| shared Dict floor \| 2.69 \| \| \| \| \| \|` | - | `90 \| shared Dict floor \| 3.04 \| \| \| \| \| \|` |  |
| (starts `90`, #3) | `90 \| 1 \| 2.81 \| 1.63 \| 0.58x \| 1.34 \| 1.91 \| 1.5x \| 1/1` | - | `90 \| 1 \| 3.08 \| 2.52 \| 0.82x \| 1.97 \| 2.37 \| 1.3x \| 1/1` |  |
| (starts `90`, #4) | `90 \| 8 \| 17.02 \| 2.22 \| 0.13x \| 1.34 \| 4.31 \| 4.0x \| 8/8` | - | `90 \| 8 \| 14.56 \| 2.88 \| 0.20x \| 1.03 \| 4.83 \| 3.0x \| 8/8` |  |
| (starts `90`, #5) | `90 \| 32 \| 17.77 \| 1.27 \| 0.07x \| 0.99 \| 4.64 \| 3.8x \| 32/32` | - | `90 \| 32 \| 17.92 \| 1.46 \| 0.08x \| 0.36 \| 4.24 \| 4.2x \| 32/32` |  |
| (starts `50`, #1) | `50 \| Dict floor \| 2.92 \| \| \| \| \| \|` | - | `50 \| Dict floor \| 3.11 \| \| \| \| \| \|` |  |
| (starts `50`, #2) | `50 \| shared Dict floor \| 2.49 \| \| \| \| \| \|` | - | `50 \| shared Dict floor \| 2.66 \| \| \| \| \| \|` |  |
| (starts `50`, #3) | `50 \| 1 \| 2.51 \| 1.61 \| 0.64x \| 1.32 \| 1.87 \| 1.3x \| 1/1` | - | `50 \| 1 \| 2.71 \| 2.45 \| 0.90x \| 1.97 \| 2.27 \| 1.2x \| 1/1` |  |
| (starts `50`, #4) | `50 \| 8 \| 9.91 \| 2.27 \| 0.23x \| 1.48 \| 3.24 \| 3.1x \| 8/8` | - | `50 \| 8 \| 8.72 \| 2.85 \| 0.33x \| 0.90 \| 3.13 \| 2.8x \| 8/8` |  |
| (starts `50`, #5) | `50 \| 32 \| 6.31 \| 1.21 \| 0.19x \| 0.91 \| 2.45 \| 2.6x \| 32/32` | - | `50 \| 32 \| 8.18 \| 0.72 \| 0.09x \| 0.21 \| 1.88 \| 4.4x \| 32/32` |  |
| **`### vm, dense keys`** | |  |  |  |
| **`\| mix \| S \| shared Dict \| served \| sv/sh \| owner \| batch (B=64) \| ratio \| active \|`** | |  |  |  |
| (starts `99`, #1) | `99 \| Dict floor \| 3.52 \| \| \| \| \| \|` | - | `99 \| Dict floor \| 3.71 \| \| \| \| \| \|` |  |
| (starts `99`, #2) | `99 \| shared Dict floor \| 3.38 \| \| \| \| \| \|` | - | `99 \| shared Dict floor \| 3.76 \| \| \| \| \| \|` |  |
| (starts `99`, #3) | `99 \| 1 \| 3.35 \| 1.76 \| 0.52x \| 1.45 \| 2.07 \| 1.6x \| 1/1` | - | `99 \| 1 \| 3.67 \| 2.73 \| 0.74x \| 2.20 \| 2.58 \| 1.4x \| 1/1` |  |
| (starts `99`, #4) | `99 \| 8 \| 24.89 \| 2.01 \| 0.08x \| 1.83 \| 4.78 \| 5.2x \| 8/8` | - | `99 \| 8 \| 18.72 \| 2.88 \| 0.15x \| 1.04 \| 5.76 \| 3.3x \| 8/8` |  |
| (starts `99`, #5) | `99 \| 32 \| 35.98 \| 1.33 \| 0.04x \| 0.93 \| 5.55 \| 6.5x \| 32/32` | - | `99 \| 32 \| 24.69 \| 1.79 \| 0.07x \| 0.26 \| 5.89 \| 4.2x \| 32/32` |  |
| (starts `90`, #1) | `90 \| Dict floor \| 3.42 \| \| \| \| \| \|` | - | `90 \| Dict floor \| 3.64 \| \| \| \| \| \|` |  |
| (starts `90`, #2) | `90 \| shared Dict floor \| 3.23 \| \| \| \| \| \|` | - | `90 \| shared Dict floor \| 3.47 \| \| \| \| \| \|` |  |
| (starts `90`, #3) | `90 \| 1 \| 3.22 \| 1.67 \| 0.52x \| 1.43 \| 2.00 \| 1.6x \| 1/1` | - | `90 \| 1 \| 3.52 \| 2.65 \| 0.75x \| 2.12 \| 2.47 \| 1.4x \| 1/1` |  |
| (starts `90`, #4) | `90 \| 8 \| 16.57 \| 2.22 \| 0.13x \| 1.18 \| 4.56 \| 3.6x \| 8/8` | - | `90 \| 8 \| 16.77 \| 2.93 \| 0.17x \| 0.94 \| 5.06 \| 3.3x \| 8/8` |  |
| (starts `90`, #5) | `90 \| 32 \| 15.71 \| 1.20 \| 0.08x \| 1.24 \| 4.57 \| 3.4x \| 32/32` | - | `90 \| 32 \| 19.85 \| 1.84 \| 0.09x \| 0.36 \| 4.36 \| 4.5x \| 32/32` |  |
| (starts `50`, #1) | `50 \| Dict floor \| 3.16 \| \| \| \| \| \|` | - | `50 \| Dict floor \| 3.36 \| \| \| \| \| \|` |  |
| (starts `50`, #2) | `50 \| shared Dict floor \| 2.80 \| \| \| \| \| \|` | - | `50 \| shared Dict floor \| 3.04 \| \| \| \| \| \|` |  |
| (starts `50`, #3) | `50 \| 1 \| 2.86 \| 1.70 \| 0.60x \| 1.37 \| 1.95 \| 1.5x \| 1/1` | - | `50 \| 1 \| 3.03 \| 2.60 \| 0.86x \| 1.97 \| 2.36 \| 1.3x \| 1/1` |  |
| (starts `50`, #4) | `50 \| 8 \| 6.97 \| 2.22 \| 0.32x \| 0.82 \| 3.25 \| 2.1x \| 8/8` | - | `50 \| 8 \| 9.23 \| 2.88 \| 0.31x \| 0.90 \| 3.21 \| 2.9x \| 8/8` |  |
| (starts `50`, #5) | `50 \| 32 \| 4.19 \| 1.08 \| 0.26x \| 0.86 \| 2.29 \| 1.8x \| 32/32` | - | `50 \| 32 \| 4.43 \| 1.39 \| 0.31x \| 0.25 \| 1.94 \| 2.3x \| 32/32` |  |
| **`### vm, enum keys`** | |  |  |  |
| **`\| mix \| S \| shared Dict \| served \| sv/sh \| owner \| batch (B=64) \| ratio \| active \|`** | |  |  |  |
| (starts `99`, #1) | `99 \| Dict floor \| 3.39 \| \| \| \| \| \|` | - | `99 \| Dict floor \| 3.73 \| \| \| \| \| \|` |  |
| (starts `99`, #2) | `99 \| shared Dict floor \| 3.28 \| \| \| \| \| \|` | - | `99 \| shared Dict floor \| 3.54 \| \| \| \| \| \|` |  |
| (starts `99`, #3) | `99 \| 1 \| 3.27 \| - \| - \| 1.42 \| 2.06 \| 1.6x \| 1/1` | - | `99 \| 1 \| 3.54 \| - \| - \| 2.16 \| 2.56 \| 1.4x \| 1/1` |  |
| (starts `99`, #4) | `99 \| 8 \| 23.66 \| - \| - \| 1.75 \| 4.94 \| 4.8x \| 8/8` | - | `99 \| 8 \| 17.48 \| - \| - \| 0.88 \| 5.79 \| 3.0x \| 8/8` |  |
| (starts `99`, #5) | `99 \| 32 \| 32.63 \| - \| - \| 0.92 \| 5.60 \| 5.8x \| 32/32` | - | `99 \| 32 \| 23.63 \| - \| - \| 0.19 \| 6.00 \| 3.9x \| 32/32` |  |
| (starts `90`, #1) | `90 \| Dict floor \| 3.40 \| \| \| \| \| \|` | - | `90 \| Dict floor \| 3.84 \| \| \| \| \| \|` |  |
| (starts `90`, #2) | `90 \| shared Dict floor \| 3.14 \| \| \| \| \| \|` | - | `90 \| shared Dict floor \| 3.56 \| \| \| \| \| \|` |  |
| (starts `90`, #3) | `90 \| 1 \| 3.14 \| - \| - \| 1.42 \| 2.05 \| 1.5x \| 1/1` | - | `90 \| 1 \| 3.46 \| - \| - \| 2.17 \| 2.51 \| 1.4x \| 1/1` |  |
| (starts `90`, #4) | `90 \| 8 \| 16.75 \| - \| - \| 0.95 \| 4.94 \| 3.4x \| 8/8` | - | `90 \| 8 \| 16.25 \| - \| - \| 1.10 \| 5.73 \| 2.8x \| 8/8` |  |
| (starts `90`, #5) | `90 \| 32 \| 26.21 \| - \| - \| 1.34 \| 5.53 \| 4.7x \| 32/32` | - | `90 \| 32 \| 21.27 \| - \| - \| 0.44 \| 6.03 \| 3.5x \| 32/32` |  |
| (starts `50`, #1) | `50 \| Dict floor \| 3.24 \| \| \| \| \| \|` | - | `50 \| Dict floor \| 3.46 \| \| \| \| \| \|` |  |
| (starts `50`, #2) | `50 \| shared Dict floor \| 2.85 \| \| \| \| \| \|` | - | `50 \| shared Dict floor \| 3.23 \| \| \| \| \| \|` |  |
| (starts `50`, #3) | `50 \| 1 \| 2.91 \| - \| - \| 1.41 \| 1.97 \| 1.5x \| 1/1` | - | `50 \| 1 \| 3.26 \| - \| - \| 2.10 \| 2.49 \| 1.3x \| 1/1` |  |
| (starts `50`, #4) | `50 \| 8 \| 10.97 \| - \| - \| 0.98 \| 4.31 \| 2.5x \| 8/8` | - | `50 \| 8 \| 9.05 \| - \| - \| 0.90 \| 5.27 \| 1.7x \| 8/8` |  |
| (starts `50`, #5) | `50 \| 32 \| 7.40 \| - \| - \| 0.91 \| 4.96 \| 1.5x \| 32/32` | - | `50 \| 32 \| 8.16 \| - \| - \| 0.45 \| 5.70 \| 1.4x \| 32/32` |  |
| **`### vm, str keys`** | |  |  |  |
| **`\| mix \| S \| shared Dict \| served \| sv/sh \| owner \| batch (B=64) \| ratio \| active \|`** | |  |  |  |
| (starts `99`, #1) | `99 \| Dict floor \| 3.16 \| \| \| \| \| \|` | - | `99 \| Dict floor \| 3.46 \| \| \| \| \| \|` |  |
| (starts `99`, #2) | `99 \| shared Dict floor \| 2.99 \| \| \| \| \| \|` | - | `99 \| shared Dict floor \| 3.15 \| \| \| \| \| \|` |  |
| (starts `99`, #3) | `99 \| 1 \| 2.90 \| - \| - \| 1.35 \| 1.96 \| 1.5x \| 1/1` | - | `99 \| 1 \| 3.16 \| - \| - \| 2.12 \| 2.48 \| 1.3x \| 1/1` |  |
| (starts `99`, #4) | `99 \| 8 \| 19.82 \| - \| - \| 0.99 \| 4.45 \| 4.5x \| 8/8` | - | `99 \| 8 \| 14.66 \| - \| - \| 1.03 \| 5.10 \| 2.9x \| 8/8` |  |
| (starts `99`, #5) | `99 \| 32 \| 32.85 \| - \| - \| 0.87 \| 4.45 \| 7.4x \| 32/32` | - | `99 \| 32 \| 18.95 \| - \| - \| 0.47 \| 5.30 \| 3.6x \| 32/32` |  |
| (starts `90`, #1) | `90 \| Dict floor \| 3.08 \| \| \| \| \| \|` | - | `90 \| Dict floor \| 3.40 \| \| \| \| \| \|` |  |
| (starts `90`, #2) | `90 \| shared Dict floor \| 2.80 \| \| \| \| \| \|` | - | `90 \| shared Dict floor \| 3.01 \| \| \| \| \| \|` |  |
| (starts `90`, #3) | `90 \| 1 \| 2.80 \| - \| - \| 1.40 \| 1.87 \| 1.5x \| 1/1` | - | `90 \| 1 \| 3.06 \| - \| - \| 2.02 \| 2.38 \| 1.3x \| 1/1` |  |
| (starts `90`, #4) | `90 \| 8 \| 12.88 \| - \| - \| 1.54 \| 4.07 \| 3.2x \| 8/8` | - | `90 \| 8 \| 13.63 \| - \| - \| 1.07 \| 4.46 \| 3.1x \| 8/8` |  |
| (starts `90`, #5) | `90 \| 32 \| 16.25 \| - \| - \| 0.78 \| 3.92 \| 4.1x \| 32/32` | - | `90 \| 32 \| 16.31 \| - \| - \| 0.36 \| 3.89 \| 4.2x \| 32/32` |  |
| (starts `50`, #1) | `50 \| Dict floor \| 2.84 \| \| \| \| \| \|` | - | `50 \| Dict floor \| 3.13 \| \| \| \| \| \|` |  |
| (starts `50`, #2) | `50 \| shared Dict floor \| 2.38 \| \| \| \| \| \|` | - | `50 \| shared Dict floor \| 2.61 \| \| \| \| \| \|` |  |
| (starts `50`, #3) | `50 \| 1 \| 2.38 \| - \| - \| 1.32 \| 1.83 \| 1.3x \| 1/1` | - | `50 \| 1 \| 2.63 \| - \| - \| 1.91 \| 2.30 \| 1.1x \| 1/1` |  |
| (starts `50`, #4) | `50 \| 8 \| 6.82 \| - \| - \| 1.10 \| 3.02 \| 2.3x \| 8/8` | - | `50 \| 8 \| 8.96 \| - \| - \| 0.89 \| 2.85 \| 3.1x \| 8/8` |  |
| (starts `50`, #5) | `50 \| 32 \| 5.33 \| - \| - \| 0.87 \| 2.32 \| 2.3x \| 32/32` | - | `50 \| 32 \| 7.53 \| - \| - \| 0.20 \| 1.79 \| 4.2x \| 32/32` |  |
| **`## Latency (ns, p50 / p99, the lowest over the trials)`** | |  |  |  |
| `` Every op of the timed phase is bracketed by a `monotonic_ns()` pair, so each value includes one pair's cost (p50 of a bare pair: native `` | `` 22 ns, vm 50 ns). The histogram's buckets are 4 ns wide below 16 us. `batch` is one batching-owner round trip of 64 ops. del/ins exist only for the int and str key sets (an enum task owns no key to delete). `` | - | `` 2 ns, vm 42 ns). The histogram's buckets are 4 ns wide below 16 us. `batch` is one batching-owner round trip of 64 ops. del/ins exist only for the int and str key sets (an enum task owns no key to delete). `` |  |
| `### native, mix` | `99` | - | `99` |  |
| **`\| keys \| contender \| S \| get \| in_hit \| in_miss \| set \| add \| del \| ins \| batch \|`** | |  |  |  |
| `rand \| floor` | `1 \| 22 / 50 \| 22 / 50 \| 22 / 42 \| 22 / 50 \| 22 / 50 \| 122 / 142 \| 30 / 50 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 82 / 126 \| 2 / 42 \| -` |  |
| `rand \| floor_shared` | `1 \| 30 / 42 \| 30 / 42 \| 30 / 42 \| 122 / 170 \| 122 / 170 \| 110 / 162 \| 122 / 170 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 82 / 126 \| 126 / 126 \| 82 / 126 \| 82 / 126 \| -` |  |
| `rand \| shared` | `1 \| 30 / 42 \| 30 / 42 \| 30 / 42 \| 122 / 170 \| 122 / 170 \| 122 / 170 \| 122 / 162 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 82 / 126 \| 126 / 166 \| 82 / 126 \| 82 / 126 \| -` |  |
| `rand \| shared` | `8 \| 30 / 162 \| 30 / 162 \| 30 / 150 \| 210 / 630 \| 202 / 702 \| 202 / 702 \| 202 / 630 \| -` | - | `8 \| 42 / 210 \| 42 / 210 \| 42 / 166 \| 250 / 874 \| 290 / 918 \| 294 / 834 \| 290 / 834 \| -` |  |
| `rand \| shared` | `32 \| 70 / 710 \| 70 / 702 \| 70 / 630 \| 1090 / 4310 \| 1130 / 4030 \| 1102 / 4042 \| 1062 / 3142 \| -` | - | `32 \| 42 / 250 \| 42 / 250 \| 42 / 250 \| 374 / 1502 \| 418 / 1042 \| 418 / 1794 \| 374 / 1042 \| -` |  |
| `rand \| served` | `1 \| 302 / 322 \| 310 / 330 \| 310 / 330 \| 322 / 350 \| 310 / 330 \| 310 / 342 \| 322 / 350 \| -` | - | `1 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 210 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| -` |  |
| `rand \| served` | `8 \| 1202 / 2710 \| 1210 / 2702 \| 1210 / 2702 \| 1230 / 2870 \| 1230 / 2602 \| 1222 / 2722 \| 1262 / 2722 \| -` | - | `8 \| 2166 / 4874 \| 2166 / 4918 \| 2166 / 4918 \| 2210 / 4834 \| 2166 / 4794 \| 2166 / 4374 \| 2166 / 4834 \| -` |  |
| `rand \| served` | `32 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| -` | - | `32 \| 3582 / 73728 \| 3582 / 73728 \| 3582 / 73728 \| 3502 / 90112 \| 3542 / 73728 \| 3582 / 73728 \| 3750 / 90112 \| -` |  |
| `rand \| owner` | `1 \| 350 / 390 \| 350 / 390 \| 350 / 390 \| 362 / 450 \| 362 / 450 \| 442 / 622 \| 362 / 410 \| -` | - | `1 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 250 / 294 \| 166 / 210 \| -` |  |
| `rand \| owner` | `8 \| 5042 / 24576 \| 5082 / 24576 \| 5062 / 24576 \| 5242 / 24576 \| 5430 / 24576 \| 6050 / 24576 \| 5150 / 24576 \| -` | - | `8 \| 4458 / 24576 \| 4458 / 24576 \| 4458 / 24576 \| 4502 / 24576 \| 4750 / 24576 \| 6458 / 24576 \| 4374 / 24576 \| -` |  |
| `rand \| owner` | `32 \| 14470 / 40960 \| 14470 / 40960 \| 14482 / 40960 \| 14330 / 40960 \| 14470 / 40960 \| 24576 / 40960 \| 14542 / 40960 \| -` | - | `32 \| 57344 / 286720 \| 57344 / 286720 \| 57344 / 286720 \| 57344 / 303104 \| 57344 / 303104 \| 57344 / 319488 \| 57344 / 303104 \| -` |  |
| `rand \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 1370 / 1770` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 874 / 1166` |  |
| `rand \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 9922 / 14682` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 11210 / 57344` |  |
| `rand \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 73728 / 172032` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 188416 / 286720` |  |
| `dense \| floor` | `1 \| 22 / 42 \| 22 / 42 \| 22 / 42 \| 22 / 50 \| 22 / 50 \| 110 / 142 \| 30 / 50 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 86 / 126 \| 2 / 42 \| -` |  |
| `dense \| floor_shared` | `1 \| 22 / 30 \| 22 / 30 \| 22 / 30 \| 102 / 150 \| 102 / 170 \| 102 / 150 \| 102 / 150 \| -` | - | `1 \| 42 / 86 \| 42 / 86 \| 42 / 82 \| 86 / 126 \| 126 / 166 \| 86 / 126 \| 86 / 126 \| -` |  |
| `dense \| shared` | `1 \| 22 / 30 \| 22 / 30 \| 22 / 30 \| 90 / 142 \| 102 / 150 \| 102 / 150 \| 90 / 142 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 82 / 126 \| 86 / 126 \| 82 / 126 \| 82 / 126 \| -` |  |
| `dense \| shared` | `8 \| 30 / 142 \| 30 / 142 \| 22 / 122 \| 182 / 722 \| 182 / 610 \| 202 / 682 \| 182 / 670 \| -` | - | `8 \| 42 / 210 \| 2 / 210 \| 2 / 166 \| 250 / 958 \| 294 / 1002 \| 290 / 918 \| 250 / 958 \| -` |  |
| `dense \| shared` | `32 \| 42 / 682 \| 42 / 670 \| 30 / 510 \| 1090 / 5030 \| 1102 / 4850 \| 1230 / 5762 \| 1202 / 5470 \| -` | - | `32 \| 42 / 250 \| 42 / 250 \| 2 / 210 \| 418 / 1458 \| 418 / 1334 \| 418 / 1334 \| 418 / 1874 \| -` |  |
| `dense \| served` | `1 \| 302 / 330 \| 310 / 342 \| 310 / 342 \| 322 / 370 \| 310 / 350 \| 310 / 342 \| 322 / 390 \| -` | - | `1 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| -` |  |
| `dense \| served` | `8 \| 1230 / 3710 \| 1230 / 3722 \| 1230 / 3762 \| 1242 / 3810 \| 1242 / 3610 \| 1262 / 3402 \| 1262 / 3750 \| -` | - | `8 \| 2166 / 4958 \| 2166 / 4918 \| 2166 / 4918 \| 2210 / 5086 \| 2166 / 4794 \| 2166 / 4666 \| 2166 / 4834 \| -` |  |
| `dense \| served` | `32 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 24576 \| 24576 / 40960 \| 24576 / 40960 \| -` | - | `32 \| 2542 / 40960 \| 2542 / 40960 \| 2542 / 40960 \| 2542 / 57344 \| 2582 / 40960 \| 2626 / 57344 \| 2542 / 40960 \| -` |  |
| `dense \| owner` | `1 \| 342 / 390 \| 350 / 390 \| 350 / 390 \| 350 / 450 \| 350 / 450 \| 442 / 610 \| 362 / 410 \| -` | - | `1 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 250 / 294 \| 166 / 210 \| -` |  |
| `dense \| owner` | `8 \| 3770 / 10942 \| 3790 / 10962 \| 3782 / 10922 \| 3882 / 10810 \| 3930 / 10562 \| 5042 / 14102 \| 3830 / 10182 \| -` | - | `8 \| 4458 / 24576 \| 4458 / 24576 \| 4418 / 24576 \| 4710 / 24576 \| 4334 / 24576 \| 6374 / 24576 \| 4582 / 24576 \| -` |  |
| `dense \| owner` | `32 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 40960 / 57344 \| 24576 / 40960 \| -` | - | `32 \| 73728 / 319488 \| 73728 / 319488 \| 73728 / 319488 \| 57344 / 303104 \| 73728 / 303104 \| 73728 / 319488 \| 57344 / 319488 \| -` |  |
| `dense \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 1202 / 1662` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 666 / 874` |  |
| `dense \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 8730 / 13090` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 9250 / 57344` |  |
| `dense \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 57344 / 122880` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 204800 / 286720` |  |
| `enum \| floor` | `1 \| 22 / 30 \| 22 / 30 \| 22 / 30 \| 22 / 30 \| 22 / 30 \| - \| - \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| - \| - \| -` |  |
| `enum \| floor_shared` | `1 \| 22 / 30 \| 22 / 30 \| 22 / 30 \| 70 / 122 \| 70 / 122 \| - \| - \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 42 / 86 \| 82 / 126 \| - \| - \| -` |  |
| `enum \| shared` | `1 \| 22 / 30 \| 22 / 30 \| 22 / 30 \| 70 / 122 \| 70 / 122 \| - \| - \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 42 / 86 \| 82 / 126 \| - \| - \| -` |  |
| `enum \| shared` | `8 \| 30 / 130 \| 30 / 130 \| 30 / 122 \| 130 / 490 \| 142 / 462 \| - \| - \| -` | - | `8 \| 2 / 210 \| 2 / 210 \| 2 / 166 \| 210 / 958 \| 210 / 1042 \| - \| - \| -` |  |
| `enum \| shared` | `32 \| 42 / 642 \| 42 / 630 \| 30 / 510 \| 622 / 3050 \| 662 / 3322 \| - \| - \| -` | - | `32 \| 2 / 250 \| 2 / 250 \| 2 / 210 \| 210 / 1082 \| 250 / 958 \| - \| - \| -` |  |
| `enum \| owner` | `1 \| 342 / 370 \| 342 / 362 \| 350 / 382 \| 350 / 362 \| 342 / 362 \| - \| - \| -` | - | `1 \| 166 / 166 \| 126 / 166 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| - \| - \| -` |  |
| `enum \| owner` | `8 \| 3042 / 13082 \| 3050 / 12830 \| 3050 / 13162 \| 3130 / 13822 \| 3010 / 11970 \| - \| - \| -` | - | `8 \| 4626 / 24576 \| 4626 / 24576 \| 4626 / 24576 \| 4666 / 24576 \| 4418 / 24576 \| - \| - \| -` |  |
| `enum \| owner` | `32 \| 15390 / 40960 \| 15370 / 40960 \| 15382 / 40960 \| 15450 / 40960 \| 15322 / 40960 \| - \| - \| -` | - | `32 \| 57344 / 303104 \| 57344 / 303104 \| 57344 / 303104 \| 57344 / 303104 \| 57344 / 319488 \| - \| - \| -` |  |
| `enum \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 1290 / 1702` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 710 / 918` |  |
| `enum \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 8362 / 11870` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 6290 / 40960` |  |
| `enum \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 57344 / 73728` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 221184 / 319488` |  |
| `str \| floor` | `1 \| 42 / 70 \| 42 / 70 \| 50 / 70 \| 42 / 70 \| 42 / 70 \| 130 / 162 \| 70 / 870 \| -` | - | `1 \| 42 / 42 \| 42 / 42 \| 42 / 42 \| 42 / 42 \| 42 / 42 \| 126 / 166 \| 42 / 3250 \| -` |  |
| `str \| floor_shared` | `1 \| 50 / 70 \| 50 / 70 \| 50 / 70 \| 150 / 210 \| 150 / 202 \| 162 / 222 \| 170 / 230 \| -` | - | `1 \| 42 / 86 \| 42 / 86 \| 42 / 86 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| -` |  |
| `str \| shared` | `1 \| 50 / 70 \| 62 / 70 \| 50 / 70 \| 150 / 202 \| 150 / 202 \| 162 / 230 \| 162 / 230 \| -` | - | `1 \| 42 / 86 \| 42 / 86 \| 42 / 86 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| -` |  |
| `str \| shared` | `8 \| 62 / 182 \| 62 / 182 \| 70 / 190 \| 290 / 1150 \| 282 / 902 \| 302 / 942 \| 322 / 982 \| -` | - | `8 \| 82 / 210 \| 82 / 210 \| 82 / 210 \| 374 / 918 \| 334 / 958 \| 334 / 834 \| 374 / 918 \| -` |  |
| `str \| shared` | `32 \| 110 / 682 \| 110 / 682 \| 130 / 702 \| 1130 / 4130 \| 1070 / 3750 \| 1130 / 4002 \| 1110 / 3630 \| -` | - | `32 \| 82 / 210 \| 82 / 210 \| 82 / 210 \| 418 / 1210 \| 418 / 958 \| 418 / 1002 \| 418 / 1002 \| -` |  |
| `str \| owner` | `1 \| 370 / 410 \| 370 / 402 \| 370 / 402 \| 370 / 402 \| 370 / 402 \| 470 / 502 \| 402 / 682 \| -` | - | `1 \| 126 / 210 \| 126 / 210 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 250 / 294 \| 166 / 250 \| -` |  |
| `str \| owner` | `8 \| 3070 / 13710 \| 3082 / 13922 \| 3082 / 13802 \| 3082 / 13110 \| 3082 / 13650 \| 3962 / 24576 \| 3122 / 12542 \| -` | - | `8 \| 4250 / 24576 \| 4210 / 24576 \| 4250 / 24576 \| 4002 / 24576 \| 4418 / 24576 \| 6002 / 24576 \| 4334 / 24576 \| -` |  |
| `str \| owner` | `32 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 57344 \| 24576 / 40960 \| -` | - | `32 \| 57344 / 303104 \| 57344 / 303104 \| 57344 / 303104 \| 57344 / 319488 \| 57344 / 335872 \| 57344 / 335872 \| 57344 / 303104 \| -` |  |
| `str \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 2470 / 2950` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 1790 / 2166` |  |
| `str \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 24576 / 24576` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 24576 / 40960` |  |
| `str \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 90112 / 139264` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 221184 / 286720` |  |
| `### native, mix` | `90` | - | `90` |  |
| **`\| keys \| contender \| S \| get \| in_hit \| in_miss \| set \| add \| del \| ins \| batch \|`** | |  |  |  |
| `rand \| floor` | `1 \| 22 / 50 \| 22 / 50 \| 22 / 42 \| 22 / 50 \| 22 / 50 \| 102 / 122 \| 30 / 30 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 82 / 126 \| 2 / 42 \| -` |  |
| `rand \| floor_shared` | `1 \| 30 / 42 \| 30 / 42 \| 30 / 42 \| 122 / 162 \| 122 / 142 \| 110 / 150 \| 110 / 130 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 82 / 126 \| 86 / 126 \| 82 / 126 \| 82 / 126 \| -` |  |
| `rand \| shared` | `1 \| 30 / 42 \| 30 / 42 \| 30 / 42 \| 122 / 162 \| 122 / 130 \| 110 / 150 \| 110 / 130 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 82 / 126 \| 86 / 126 \| 82 / 126 \| 82 / 126 \| -` |  |
| `rand \| shared` | `8 \| 110 / 242 \| 102 / 242 \| 82 / 210 \| 470 / 2490 \| 482 / 2410 \| 470 / 2590 \| 430 / 1542 \| -` | - | `8 \| 42 / 334 \| 42 / 334 \| 42 / 334 \| 418 / 7542 \| 458 / 4874 \| 458 / 7250 \| 374 / 2582 \| -` |  |
| `rand \| shared` | `32 \| 270 / 810 \| 262 / 810 \| 210 / 690 \| 4450 / 57344 \| 4642 / 40960 \| 4390 / 57344 \| 4522 / 40960 \| -` | - | `32 \| 126 / 418 \| 86 / 418 \| 86 / 418 \| 834 / 14086 \| 834 / 13502 \| 834 / 13710 \| 710 / 11418 \| -` |  |
| `rand \| served` | `1 \| 302 / 322 \| 310 / 330 \| 310 / 330 \| 302 / 330 \| 310 / 342 \| 310 / 330 \| 322 / 350 \| -` | - | `1 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| -` |  |
| `rand \| served` | `8 \| 1142 / 2822 \| 1142 / 2830 \| 1142 / 2822 \| 1150 / 2810 \| 1150 / 2802 \| 1142 / 2842 \| 1170 / 2870 \| -` | - | `8 \| 2166 / 5042 \| 2166 / 5002 \| 2166 / 4958 \| 2166 / 5086 \| 2166 / 5126 \| 2166 / 4794 \| 2166 / 5166 \| -` |  |
| `rand \| served` | `32 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| -` | - | `32 \| 3582 / 253952 \| 3582 / 253952 \| 3582 / 253952 \| 3582 / 253952 \| 3582 / 253952 \| 3582 / 253952 \| 3586 / 253952 \| -` |  |
| `rand \| owner` | `1 \| 342 / 382 \| 350 / 382 \| 350 / 370 \| 350 / 390 \| 350 / 382 \| 422 / 450 \| 362 / 382 \| -` | - | `1 \| 126 / 210 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 210 / 294 \| 166 / 210 \| -` |  |
| `rand \| owner` | `8 \| 3970 / 12962 \| 3982 / 13082 \| 3982 / 13110 \| 4162 / 13402 \| 3990 / 13050 \| 5170 / 14542 \| 3150 / 13150 \| -` | - | `8 \| 4458 / 24576 \| 4502 / 24576 \| 4458 / 24576 \| 4542 / 24576 \| 4502 / 24576 \| 6166 / 24576 \| 4374 / 24576 \| -` |  |
| `rand \| owner` | `32 \| 15922 / 24576 \| 15930 / 24576 \| 15922 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 40960 \| 24576 / 24576 \| -` | - | `32 \| 122880 / 303104 \| 122880 / 303104 \| 122880 / 303104 \| 155648 / 303104 \| 139264 / 319488 \| 155648 / 319488 \| 139264 / 303104 \| -` |  |
| `rand \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 1450 / 1962` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 958 / 1250` |  |
| `rand \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 24576 / 24576` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 24576 / 40960` |  |
| `rand \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 172032 / 221184` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 237568 / 286720` |  |
| `dense \| floor` | `1 \| 22 / 42 \| 22 / 42 \| 22 / 42 \| 22 / 50 \| 22 / 42 \| 110 / 130 \| 30 / 30 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 82 / 126 \| 2 / 42 \| -` |  |
| `dense \| floor_shared` | `1 \| 22 / 30 \| 22 / 30 \| 22 / 30 \| 102 / 142 \| 102 / 122 \| 102 / 130 \| 90 / 110 \| -` | - | `1 \| 42 / 86 \| 42 / 86 \| 42 / 82 \| 126 / 126 \| 126 / 126 \| 86 / 126 \| 86 / 126 \| -` |  |
| `dense \| shared` | `1 \| 22 / 30 \| 22 / 30 \| 22 / 30 \| 102 / 142 \| 90 / 122 \| 102 / 130 \| 90 / 110 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 82 / 126 \| 82 / 126 \| 82 / 126 \| 82 / 126 \| -` |  |
| `dense \| shared` | `8 \| 90 / 250 \| 90 / 250 \| 70 / 182 \| 490 / 3402 \| 530 / 3262 \| 510 / 3430 \| 510 / 1882 \| -` | - | `8 \| 42 / 294 \| 42 / 334 \| 42 / 250 \| 502 / 10334 \| 502 / 11210 \| 502 / 12750 \| 458 / 10166 \| -` |  |
| `dense \| shared` | `32 \| 50 / 570 \| 42 / 562 \| 30 / 422 \| 10390 / 106496 \| 9290 / 73728 \| 10202 / 106496 \| 7730 / 73728 \| -` | - | `32 \| 42 / 294 \| 42 / 294 \| 2 / 250 \| 2586 / 90112 \| 1126 / 73728 \| 2002 / 90112 \| 794 / 73728 \| -` |  |
| `dense \| served` | `1 \| 302 / 322 \| 310 / 330 \| 310 / 330 \| 302 / 330 \| 310 / 342 \| 302 / 330 \| 310 / 350 \| -` | - | `1 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| -` |  |
| `dense \| served` | `8 \| 1290 / 3862 \| 1290 / 3870 \| 1290 / 3842 \| 1302 / 3942 \| 1290 / 3890 \| 1290 / 3862 \| 1310 / 3862 \| -` | - | `8 \| 2166 / 4958 \| 2166 / 5002 \| 2166 / 5002 \| 2166 / 5002 \| 2166 / 5002 \| 2166 / 5082 \| 2166 / 4918 \| -` |  |
| `dense \| served` | `32 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| -` | - | `32 \| 3502 / 155648 \| 3502 / 155648 \| 3502 / 155648 \| 3542 / 139264 \| 3502 / 139264 \| 3542 / 155648 \| 3502 / 139264 \| -` |  |
| `dense \| owner` | `1 \| 350 / 382 \| 350 / 390 \| 350 / 370 \| 350 / 390 \| 350 / 382 \| 430 / 470 \| 362 / 390 \| -` | - | `1 \| 126 / 210 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 210 / 294 \| 166 / 210 \| -` |  |
| `dense \| owner` | `8 \| 3862 / 11682 \| 3870 / 11722 \| 3870 / 11782 \| 4022 / 12002 \| 3802 / 12002 \| 5002 / 13382 \| 2982 / 11742 \| -` | - | `8 \| 4542 / 24576 \| 4542 / 24576 \| 4542 / 24576 \| 4582 / 24576 \| 4710 / 24576 \| 6294 / 24576 \| 4542 / 24576 \| -` |  |
| `dense \| owner` | `32 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| -` | - | `32 \| 90112 / 303104 \| 90112 / 303104 \| 90112 / 303104 \| 90112 / 319488 \| 90112 / 303104 \| 90112 / 303104 \| 90112 / 303104 \| -` |  |
| `dense \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 1330 / 1762` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 750 / 1002` |  |
| `dense \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 24576 / 24576` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 24576 / 40960` |  |
| `dense \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 172032 / 237568` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 237568 / 286720` |  |
| `enum \| floor` | `1 \| 22 / 30 \| 22 / 30 \| 22 / 30 \| 22 / 30 \| 22 / 30 \| - \| - \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| - \| - \| -` |  |
| `enum \| floor_shared` | `1 \| 22 / 30 \| 22 / 30 \| 22 / 30 \| 70 / 110 \| 70 / 90 \| - \| - \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 42 / 86 \| 42 / 86 \| - \| - \| -` |  |
| `enum \| shared` | `1 \| 22 / 30 \| 22 / 30 \| 22 / 30 \| 70 / 110 \| 70 / 90 \| - \| - \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 42 / 86 \| 42 / 86 \| - \| - \| -` |  |
| `enum \| shared` | `8 \| 102 / 250 \| 90 / 250 \| 82 / 170 \| 502 / 3922 \| 542 / 3322 \| - \| - \| -` | - | `8 \| 42 / 250 \| 42 / 250 \| 42 / 210 \| 458 / 9958 \| 502 / 10418 \| - \| - \| -` |  |
| `enum \| shared` | `32 \| 110 / 582 \| 110 / 582 \| 90 / 450 \| 2622 / 24576 \| 2730 / 24576 \| - \| - \| -` | - | `32 \| 42 / 458 \| 42 / 458 \| 42 / 418 \| 666 / 73728 \| 710 / 40960 \| - \| - \| -` |  |
| `enum \| owner` | `1 \| 342 / 370 \| 342 / 370 \| 350 / 370 \| 350 / 370 \| 342 / 370 \| - \| - \| -` | - | `1 \| 166 / 166 \| 166 / 166 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| - \| - \| -` |  |
| `enum \| owner` | `8 \| 4870 / 13350 \| 4830 / 13282 \| 4910 / 13330 \| 4882 / 13610 \| 4870 / 14010 \| - \| - \| -` | - | `8 \| 4666 / 24576 \| 4666 / 24576 \| 4666 / 24576 \| 4582 / 24576 \| 4626 / 24576 \| - \| - \| -` |  |
| `enum \| owner` | `32 \| 13802 / 24576 \| 13810 / 24576 \| 13810 / 24576 \| 13822 / 24576 \| 13822 / 24576 \| - \| - \| -` | - | `32 \| 57344 / 303104 \| 57344 / 303104 \| 57344 / 303104 \| 57344 / 303104 \| 57344 / 303104 \| - \| - \| -` |  |
| `enum \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 1310 / 1710` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 666 / 874` |  |
| `enum \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 7970 / 10190` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 6126 / 40960` |  |
| `enum \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 57344 / 73728` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 139264 / 286720` |  |
| `str \| floor` | `1 \| 50 / 70 \| 50 / 70 \| 50 / 70 \| 50 / 82 \| 50 / 82 \| 122 / 150 \| 62 / 950 \| -` | - | `1 \| 42 / 42 \| 42 / 42 \| 42 / 42 \| 42 / 42 \| 42 / 42 \| 86 / 126 \| 42 / 1126 \| -` |  |
| `str \| floor_shared` | `1 \| 62 / 70 \| 62 / 70 \| 50 / 70 \| 150 / 222 \| 142 / 182 \| 150 / 202 \| 142 / 190 \| -` | - | `1 \| 42 / 86 \| 42 / 86 \| 42 / 86 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| -` |  |
| `str \| shared` | `1 \| 62 / 70 \| 62 / 70 \| 50 / 70 \| 150 / 210 \| 142 / 182 \| 150 / 202 \| 150 / 190 \| -` | - | `1 \| 42 / 86 \| 42 / 86 \| 42 / 86 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| -` |  |
| `str \| shared` | `8 \| 130 / 262 \| 122 / 250 \| 130 / 270 \| 502 / 1990 \| 490 / 1942 \| 502 / 1962 \| 490 / 1722 \| -` | - | `8 \| 82 / 374 \| 82 / 374 \| 86 / 374 \| 418 / 6250 \| 418 / 4126 \| 418 / 6042 \| 374 / 2626 \| -` |  |
| `str \| shared` | `32 \| 262 / 810 \| 262 / 810 \| 270 / 830 \| 4490 / 90112 \| 4402 / 73728 \| 4470 / 73728 \| 4450 / 57344 \| -` | - | `32 \| 126 / 418 \| 126 / 418 \| 126 / 418 \| 666 / 6082 \| 666 / 4626 \| 710 / 5710 \| 626 / 4418 \| -` |  |
| `str \| owner` | `1 \| 370 / 410 \| 370 / 410 \| 370 / 402 \| 382 / 410 \| 370 / 402 \| 462 / 510 \| 382 / 502 \| -` | - | `1 \| 126 / 210 \| 126 / 210 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 250 / 294 \| 166 / 210 \| -` |  |
| `str \| owner` | `8 \| 3942 / 24576 \| 3930 / 24576 \| 3942 / 24576 \| 3982 / 24576 \| 3842 / 24576 \| 4902 / 24576 \| 3350 / 24576 \| -` | - | `8 \| 4418 / 24576 \| 4418 / 24576 \| 4458 / 24576 \| 4458 / 24576 \| 4334 / 24576 \| 5542 / 24576 \| 4374 / 24576 \| -` |  |
| `str \| owner` | `32 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 40960 / 40960 \| 24576 / 40960 \| -` | - | `32 \| 57344 / 303104 \| 57344 / 303104 \| 57344 / 303104 \| 57344 / 286720 \| 57344 / 286720 \| 57344 / 286720 \| 57344 / 286720 \| -` |  |
| `str \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 2662 / 3350` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 1918 / 2374` |  |
| `str \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 24576 / 40960` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 24576 / 57344` |  |
| `str \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 204800 / 270336` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 237568 / 286720` |  |
| `### native, mix` | `50` | - | `50` |  |
| **`\| keys \| contender \| S \| get \| in_hit \| in_miss \| set \| add \| del \| ins \| batch \|`** | |  |  |  |
| `rand \| floor` | `1 \| 22 / 50 \| 22 / 50 \| 22 / 42 \| 22 / 50 \| 22 / 50 \| 102 / 110 \| 30 / 30 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 42 / 86 \| 2 / 42 \| -` |  |
| `rand \| floor_shared` | `1 \| 30 / 42 \| 30 / 42 \| 30 / 42 \| 122 / 150 \| 122 / 142 \| 110 / 142 \| 110 / 142 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 82 / 126 \| 86 / 126 \| 82 / 126 \| 82 / 126 \| -` |  |
| `rand \| shared` | `1 \| 30 / 42 \| 30 / 42 \| 30 / 42 \| 122 / 150 \| 122 / 142 \| 110 / 142 \| 110 / 142 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 82 / 126 \| 86 / 126 \| 82 / 126 \| 82 / 126 \| -` |  |
| `rand \| shared` | `8 \| 190 / 542 \| 182 / 522 \| 142 / 450 \| 1150 / 12902 \| 1142 / 12922 \| 1150 / 13850 \| 942 / 4890 \| -` | - | `8 \| 86 / 374 \| 86 / 334 \| 82 / 334 \| 750 / 24576 \| 794 / 24576 \| 834 / 24576 \| 666 / 9586 \| -` |  |
| `rand \| shared` | `32 \| 282 / 782 \| 282 / 770 \| 222 / 690 \| 4522 / 40960 \| 4590 / 40960 \| 4510 / 73728 \| 4762 / 57344 \| -` | - | `32 \| 126 / 542 \| 126 / 542 \| 126 / 542 \| 958 / 139264 \| 1002 / 155648 \| 918 / 155648 \| 794 / 122880 \| -` |  |
| `rand \| served` | `1 \| 302 / 330 \| 310 / 330 \| 310 / 330 \| 302 / 330 \| 310 / 330 \| 302 / 330 \| 310 / 350 \| -` | - | `1 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| -` |  |
| `rand \| served` | `8 \| 1190 / 3342 \| 1190 / 3402 \| 1190 / 3322 \| 1190 / 3350 \| 1202 / 3342 \| 1190 / 3310 \| 1210 / 3330 \| -` | - | `8 \| 2166 / 4958 \| 2166 / 4874 \| 2166 / 4918 \| 2166 / 5002 \| 2166 / 4874 \| 2166 / 4918 \| 2166 / 4874 \| -` |  |
| `rand \| served` | `32 \| 14122 / 24576 \| 14130 / 24576 \| 14130 / 24576 \| 14110 / 24576 \| 14130 / 24576 \| 14130 / 24576 \| 14150 / 24576 \| -` | - | `32 \| 3586 / 253952 \| 3626 / 253952 \| 3626 / 253952 \| 3626 / 253952 \| 3626 / 253952 \| 3586 / 253952 \| 3626 / 253952 \| -` |  |
| `rand \| owner` | `1 \| 342 / 382 \| 350 / 382 \| 350 / 370 \| 350 / 390 \| 342 / 370 \| 410 / 450 \| 362 / 370 \| -` | - | `1 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 210 / 250 \| 166 / 210 \| -` |  |
| `rand \| owner` | `8 \| 3522 / 15022 \| 3522 / 14962 \| 3510 / 15330 \| 3410 / 15010 \| 3542 / 14962 \| 4442 / 24576 \| 3162 / 15150 \| -` | - | `8 \| 4750 / 24576 \| 4790 / 24576 \| 4750 / 24576 \| 4918 / 24576 \| 4834 / 24576 \| 6542 / 24576 \| 4750 / 24576 \| -` |  |
| `rand \| owner` | `32 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 57344 \| 24576 / 40960 \| -` | - | `32 \| 172032 / 303104 \| 172032 / 303104 \| 172032 / 303104 \| 188416 / 303104 \| 188416 / 303104 \| 188416 / 303104 \| 188416 / 303104 \| -` |  |
| `rand \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 1822 / 2390` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 1334 / 1750` |  |
| `rand \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 57344 / 90112` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 73728 / 106496` |  |
| `rand \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 548864 / 696320` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 647168 / 827392` |  |
| `dense \| floor` | `1 \| 22 / 42 \| 22 / 42 \| 22 / 42 \| 22 / 50 \| 22 / 42 \| 110 / 130 \| 30 / 30 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 82 / 126 \| 2 / 42 \| -` |  |
| `dense \| floor_shared` | `1 \| 30 / 42 \| 22 / 30 \| 22 / 30 \| 90 / 122 \| 102 / 122 \| 90 / 122 \| 90 / 122 \| -` | - | `1 \| 42 / 86 \| 42 / 86 \| 42 / 86 \| 126 / 126 \| 126 / 126 \| 126 / 126 \| 86 / 126 \| -` |  |
| `dense \| shared` | `1 \| 30 / 50 \| 22 / 50 \| 22 / 42 \| 102 / 210 \| 102 / 210 \| 102 / 210 \| 90 / 202 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 82 / 126 \| 82 / 126 \| 82 / 126 \| 82 / 86 \| -` |  |
| `dense \| shared` | `8 \| 142 / 502 \| 142 / 502 \| 102 / 382 \| 1002 / 13050 \| 1002 / 13010 \| 1002 / 13382 \| 882 / 5670 \| -` | - | `8 \| 42 / 334 \| 82 / 334 \| 42 / 250 \| 834 / 4666 \| 874 / 7374 \| 874 / 24576 \| 710 / 4790 \| -` |  |
| `dense \| shared` | `32 \| 50 / 510 \| 42 / 522 \| 42 / 362 \| 9730 / 90112 \| 7842 / 90112 \| 8970 / 90112 \| 5010 / 73728 \| -` | - | `32 \| 42 / 294 \| 42 / 294 \| 2 / 250 \| 2166 / 122880 \| 1210 / 106496 \| 2002 / 122880 \| 834 / 106496 \| -` |  |
| `dense \| served` | `1 \| 302 / 330 \| 310 / 330 \| 310 / 342 \| 302 / 330 \| 310 / 342 \| 310 / 330 \| 310 / 350 \| -` | - | `1 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| -` |  |
| `dense \| served` | `8 \| 1330 / 4122 \| 1342 / 4090 \| 1330 / 4070 \| 1330 / 4062 \| 1330 / 4082 \| 1330 / 4110 \| 1350 / 4082 \| -` | - | `8 \| 2166 / 4918 \| 2166 / 4918 \| 2166 / 4834 \| 2166 / 4918 \| 2166 / 4834 \| 2166 / 4874 \| 2166 / 4874 \| -` |  |
| `dense \| served` | `32 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| -` | - | `32 \| 3458 / 155648 \| 3458 / 155648 \| 3502 / 155648 \| 3502 / 155648 \| 3502 / 155648 \| 3502 / 155648 \| 3502 / 155648 \| -` |  |
| `dense \| owner` | `1 \| 350 / 390 \| 350 / 390 \| 350 / 390 \| 350 / 390 \| 350 / 390 \| 430 / 510 \| 362 / 402 \| -` | - | `1 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 126 / 210 \| 166 / 210 \| 210 / 294 \| 166 / 210 \| -` |  |
| `dense \| owner` | `8 \| 3630 / 15262 \| 3630 / 15302 \| 3630 / 15162 \| 3610 / 14990 \| 3650 / 15150 \| 4610 / 24576 \| 3230 / 15570 \| -` | - | `8 \| 4790 / 24576 \| 4710 / 24576 \| 4750 / 24576 \| 4958 / 24576 \| 4834 / 24576 \| 6582 / 24576 \| 4710 / 24576 \| -` |  |
| `dense \| owner` | `32 \| 40960 / 57344 \| 40960 / 57344 \| 40960 / 57344 \| 40960 / 57344 \| 40960 / 57344 \| 40960 / 57344 \| 40960 / 57344 \| -` | - | `32 \| 172032 / 303104 \| 172032 / 303104 \| 172032 / 303104 \| 188416 / 303104 \| 188416 / 303104 \| 188416 / 319488 \| 188416 / 303104 \| -` |  |
| `dense \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 1782 / 2470` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 1210 / 1794` |  |
| `dense \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 57344 / 73728` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 73728 / 106496` |  |
| `dense \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 516096 / 778240` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 663552 / 811008` |  |
| `enum \| floor` | `1 \| 22 / 30 \| 22 / 30 \| 22 / 30 \| 22 / 30 \| 22 / 30 \| - \| - \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| - \| - \| -` |  |
| `enum \| floor_shared` | `1 \| 22 / 30 \| 22 / 30 \| 22 / 30 \| 70 / 102 \| 70 / 90 \| - \| - \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 42 / 86 \| 42 / 86 \| - \| - \| -` |  |
| `enum \| shared` | `1 \| 22 / 30 \| 22 / 30 \| 22 / 30 \| 70 / 102 \| 70 / 90 \| - \| - \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 42 / 86 \| 42 / 86 \| - \| - \| -` |  |
| `enum \| shared` | `8 \| 170 / 622 \| 170 / 622 \| 130 / 470 \| 1890 / 13390 \| 1890 / 13110 \| - \| - \| -` | - | `8 \| 42 / 290 \| 42 / 294 \| 42 / 250 \| 710 / 8958 \| 834 / 24576 \| - \| - \| -` |  |
| `enum \| shared` | `32 \| 90 / 590 \| 90 / 590 \| 62 / 442 \| 6322 / 40960 \| 6542 / 40960 \| - \| - \| -` | - | `32 \| 42 / 418 \| 42 / 418 \| 42 / 418 \| 958 / 106496 \| 1042 / 106496 \| - \| - \| -` |  |
| `enum \| owner` | `1 \| 342 / 370 \| 342 / 382 \| 350 / 370 \| 342 / 370 \| 342 / 362 \| - \| - \| -` | - | `1 \| 166 / 166 \| 166 / 210 \| 166 / 210 \| 166 / 166 \| 166 / 166 \| - \| - \| -` |  |
| `enum \| owner` | `8 \| 3230 / 13182 \| 3230 / 12970 \| 3250 / 13030 \| 3242 / 12670 \| 3210 / 13002 \| - \| - \| -` | - | `8 \| 4374 / 24576 \| 4374 / 24576 \| 4334 / 24576 \| 4374 / 24576 \| 4374 / 24576 \| - \| - \| -` |  |
| `enum \| owner` | `32 \| 15350 / 40960 \| 15362 / 40960 \| 15350 / 40960 \| 15310 / 40960 \| 15310 / 40960 \| - \| - \| -` | - | `32 \| 57344 / 303104 \| 57344 / 303104 \| 57344 / 303104 \| 57344 / 303104 \| 57344 / 303104 \| - \| - \| -` |  |
| `enum \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 1242 / 1670` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 710 / 918` |  |
| `enum \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 11022 / 15742` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 5794 / 40960` |  |
| `enum \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 40960 / 57344` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 237568 / 303104` |  |
| `str \| floor` | `1 \| 50 / 82 \| 50 / 82 \| 50 / 70 \| 50 / 82 \| 50 / 82 \| 130 / 162 \| 62 / 910 \| -` | - | `1 \| 42 / 42 \| 42 / 42 \| 42 / 42 \| 42 / 42 \| 42 / 42 \| 86 / 126 \| 42 / 874 \| -` |  |
| `str \| floor_shared` | `1 \| 62 / 82 \| 62 / 82 \| 62 / 82 \| 162 / 210 \| 142 / 182 \| 150 / 182 \| 150 / 182 \| -` | - | `1 \| 42 / 86 \| 42 / 86 \| 42 / 86 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| -` |  |
| `str \| shared` | `1 \| 62 / 82 \| 62 / 82 \| 62 / 82 \| 150 / 222 \| 142 / 182 \| 150 / 182 \| 150 / 182 \| -` | - | `1 \| 42 / 86 \| 42 / 86 \| 42 / 86 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| -` |  |
| `str \| shared` | `8 \| 190 / 430 \| 190 / 430 \| 202 / 462 \| 1350 / 6610 \| 1322 / 6650 \| 1342 / 6930 \| 1102 / 5130 \| -` | - | `8 \| 126 / 374 \| 126 / 374 \| 126 / 374 \| 834 / 24576 \| 834 / 24576 \| 834 / 24576 \| 710 / 24576 \| -` |  |
| `str \| shared` | `32 \| 330 / 822 \| 330 / 822 \| 362 / 862 \| 7482 / 57344 \| 7350 / 57344 \| 7390 / 57344 \| 8042 / 57344 \| -` | - | `32 \| 166 / 542 \| 166 / 542 \| 166 / 542 \| 1126 / 106496 \| 1126 / 106496 \| 1126 / 106496 \| 918 / 57344 \| -` |  |
| `str \| owner` | `1 \| 370 / 410 \| 370 / 410 \| 370 / 390 \| 370 / 410 \| 370 / 402 \| 462 / 502 \| 382 / 890 \| -` | - | `1 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 250 / 294 \| 166 / 210 \| -` |  |
| `str \| owner` | `8 \| 3570 / 15602 \| 3570 / 15622 \| 3570 / 15302 \| 3602 / 15562 \| 3590 / 14950 \| 4230 / 24576 \| 3282 / 15710 \| -` | - | `8 \| 4542 / 24576 \| 4626 / 24576 \| 4542 / 24576 \| 4626 / 24576 \| 4626 / 24576 \| 5710 / 24576 \| 4418 / 24576 \| -` |  |
| `str \| owner` | `32 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 57344 \| 24576 / 57344 \| 40960 / 57344 \| 24576 / 57344 \| -` | - | `32 \| 90112 / 303104 \| 90112 / 303104 \| 90112 / 303104 \| 122880 / 303104 \| 122880 / 303104 \| 122880 / 303104 \| 122880 / 303104 \| -` |  |
| `str \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 3370 / 4570` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 2374 / 5918` |  |
| `str \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 57344 / 90112` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 57344 / 90112` |  |
| `str \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 598016 / 778240` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 466944 / 614400` |  |
| `### vm, mix` | `99` | - | `99` |  |
| **`\| keys \| contender \| S \| get \| in_hit \| in_miss \| set \| add \| del \| ins \| batch \|`** | |  |  |  |
| `rand \| floor` | `1 \| 122 / 150 \| 122 / 142 \| 122 / 142 \| 162 / 190 \| 170 / 242 \| 222 / 270 \| 170 / 190 \| -` | - | `1 \| 86 / 126 \| 126 / 126 \| 126 / 126 \| 166 / 250 \| 210 / 250 \| 210 / 250 \| 166 / 250 \| -` |  |
| `rand \| floor_shared` | `1 \| 142 / 162 \| 130 / 150 \| 142 / 150 \| 262 / 342 \| 270 / 330 \| 270 / 342 \| 282 / 330 \| -` | - | `1 \| 126 / 126 \| 126 / 166 \| 126 / 166 \| 210 / 374 \| 250 / 294 \| 210 / 290 \| 210 / 250 \| -` |  |
| `rand \| shared` | `1 \| 142 / 162 \| 130 / 150 \| 142 / 150 \| 250 / 310 \| 262 / 322 \| 262 / 322 \| 262 / 310 \| -` | - | `1 \| 126 / 126 \| 126 / 166 \| 126 / 166 \| 210 / 294 \| 250 / 294 \| 210 / 250 \| 210 / 290 \| -` |  |
| `rand \| shared` | `8 \| 150 / 282 \| 142 / 290 \| 150 / 302 \| 510 / 1130 \| 522 / 990 \| 502 / 1142 \| 522 / 990 \| -` | - | `8 \| 126 / 374 \| 166 / 374 \| 166 / 374 \| 458 / 3126 \| 502 / 3582 \| 502 / 3210 \| 502 / 3210 \| -` |  |
| `rand \| shared` | `32 \| 242 / 542 \| 250 / 542 \| 262 / 550 \| 890 / 2402 \| 870 / 1630 \| 830 / 1570 \| 850 / 1662 \| -` | - | `32 \| 166 / 374 \| 166 / 374 \| 166 / 374 \| 502 / 3086 \| 502 / 3042 \| 458 / 3126 \| 458 / 3042 \| -` |  |
| `rand \| served` | `1 \| 402 / 790 \| 402 / 790 \| 402 / 782 \| 470 / 1122 \| 470 / 1102 \| 450 / 602 \| 470 / 1182 \| -` | - | `1 \| 166 / 210 \| 166 / 250 \| 166 / 250 \| 210 / 294 \| 250 / 290 \| 210 / 250 \| 210 / 294 \| -` |  |
| `rand \| served` | `8 \| 3310 / 8662 \| 3322 / 8510 \| 3322 / 8622 \| 3190 / 8022 \| 3290 / 10010 \| 3110 / 9510 \| 3382 / 9542 \| -` | - | `8 \| 1958 / 4250 \| 1958 / 4294 \| 1958 / 4418 \| 1958 / 4082 \| 2002 / 4210 \| 1958 / 4166 \| 2002 / 4918 \| -` |  |
| `rand \| served` | `32 \| 14162 / 24576 \| 14182 / 24576 \| 14162 / 24576 \| 14222 / 24576 \| 14110 / 24576 \| 14190 / 24576 \| 14450 / 24576 \| -` | - | `32 \| 2666 / 73728 \| 2666 / 73728 \| 2666 / 90112 \| 2750 / 1810432 \| 2710 / 73728 \| 2582 / 122880 \| 2582 / 73728 \| -` |  |
| `rand \| owner` | `1 \| 522 / 562 \| 530 / 570 \| 530 / 570 \| 582 / 642 \| 590 / 682 \| 650 / 722 \| 590 / 630 \| -` | - | `1 \| 294 / 334 \| 294 / 334 \| 294 / 334 \| 374 / 418 \| 374 / 458 \| 418 / 458 \| 374 / 418 \| -` |  |
| `rand \| owner` | `8 \| 3062 / 11042 \| 3090 / 11342 \| 3082 / 11470 \| 2970 / 8210 \| 3290 / 10790 \| 4162 / 10922 \| 3182 / 11190 \| -` | - | `8 \| 4042 / 24576 \| 4042 / 24576 \| 3958 / 24576 \| 4502 / 24576 \| 4626 / 40960 \| 5250 / 24576 \| 4002 / 24576 \| -` |  |
| `rand \| owner` | `32 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 73728 \| 24576 / 24576 \| -` | - | `32 \| 73728 / 303104 \| 73728 / 303104 \| 73728 / 303104 \| 73728 / 286720 \| 90112 / 303104 \| 90112 / 335872 \| 90112 / 286720 \| -` |  |
| `rand \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 10302 / 11470` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 7710 / 8418` |  |
| `rand \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 40960 / 401408` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 40960 / 57344` |  |
| `rand \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 303104 / 450560` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 286720 / 2809856` |  |
| `dense \| floor` | `1 \| 122 / 150 \| 122 / 142 \| 122 / 142 \| 162 / 182 \| 170 / 222 \| 242 / 270 \| 170 / 202 \| -` | - | `1 \| 86 / 126 \| 86 / 126 \| 126 / 126 \| 166 / 250 \| 210 / 250 \| 210 / 250 \| 210 / 210 \| -` |  |
| `dense \| floor_shared` | `1 \| 130 / 142 \| 130 / 142 \| 122 / 142 \| 230 / 302 \| 242 / 302 \| 242 / 302 \| 242 / 290 \| -` | - | `1 \| 86 / 126 \| 126 / 126 \| 126 / 166 \| 210 / 250 \| 210 / 294 \| 210 / 250 \| 210 / 250 \| -` |  |
| `dense \| shared` | `1 \| 130 / 142 \| 130 / 142 \| 122 / 142 \| 242 / 390 \| 242 / 310 \| 242 / 322 \| 230 / 290 \| -` | - | `1 \| 86 / 126 \| 126 / 126 \| 126 / 126 \| 210 / 250 \| 210 / 294 \| 210 / 250 \| 210 / 250 \| -` |  |
| `dense \| shared` | `8 \| 130 / 382 \| 130 / 370 \| 130 / 370 \| 450 / 1182 \| 462 / 1030 \| 462 / 1370 \| 482 / 1170 \| -` | - | `8 \| 126 / 294 \| 126 / 294 \| 126 / 294 \| 418 / 3458 \| 418 / 3126 \| 418 / 3042 \| 374 / 3334 \| -` |  |
| `dense \| shared` | `32 \| 242 / 510 \| 250 / 510 \| 250 / 502 \| 802 / 2262 \| 762 / 1450 \| 750 / 1762 \| 770 / 1622 \| -` | - | `32 \| 126 / 334 \| 166 / 334 \| 166 / 294 \| 458 / 1502 \| 418 / 3042 \| 418 / 3086 \| 418 / 874 \| -` |  |
| `dense \| served` | `1 \| 410 / 450 \| 410 / 462 \| 410 / 462 \| 450 / 602 \| 442 / 510 \| 442 / 562 \| 462 / 582 \| -` | - | `1 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 210 / 250 \| 210 / 290 \| 210 / 250 \| 210 / 294 \| -` |  |
| `dense \| served` | `8 \| 3210 / 7962 \| 3202 / 8122 \| 3190 / 8090 \| 3242 / 10302 \| 3210 / 8342 \| 3170 / 7410 \| 3150 / 10482 \| -` | - | `8 \| 1958 / 4126 \| 1958 / 4126 \| 1958 / 4166 \| 1958 / 3834 \| 2002 / 4210 \| 2042 / 3834 \| 2002 / 4334 \| -` |  |
| `dense \| served` | `32 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| -` | - | `32 \| 3502 / 106496 \| 3502 / 106496 \| 3502 / 106496 \| 3626 / 57344 \| 3542 / 122880 \| 3582 / 1761280 \| 3666 / 73728 \| -` |  |
| `dense \| owner` | `1 \| 522 / 562 \| 522 / 562 \| 530 / 562 \| 582 / 622 \| 590 / 682 \| 662 / 750 \| 590 / 670 \| -` | - | `1 \| 290 / 334 \| 294 / 334 \| 294 / 334 \| 374 / 418 \| 374 / 458 \| 418 / 502 \| 374 / 418 \| -` |  |
| `dense \| owner` | `8 \| 3362 / 9210 \| 3362 / 9682 \| 3390 / 9262 \| 3570 / 10022 \| 3602 / 9610 \| 4590 / 24576 \| 3370 / 10442 \| -` | - | `8 \| 4042 / 24576 \| 4042 / 24576 \| 4042 / 24576 \| 4166 / 40960 \| 4666 / 24576 \| 5874 / 24576 \| 3834 / 40960 \| -` |  |
| `dense \| owner` | `32 \| 40960 / 40960 \| 40960 / 40960 \| 40960 / 40960 \| 40960 / 40960 \| 24576 / 40960 \| 40960 / 57344 \| 24576 / 40960 \| -` | - | `32 \| 40960 / 286720 \| 40960 / 286720 \| 40960 / 286720 \| 40960 / 303104 \| 40960 / 270336 \| 40960 / 237568 \| 40960 / 270336 \| -` |  |
| `dense \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 10502 / 11702` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 7834 / 8290` |  |
| `dense \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 40960 / 57344` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 40960 / 57344` |  |
| `dense \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 335872 / 614400` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 286720 / 2334720` |  |
| `enum \| floor` | `1 \| 122 / 142 \| 122 / 150 \| 130 / 150 \| 162 / 170 \| 182 / 202 \| - \| - \| -` | - | `1 \| 86 / 126 \| 86 / 126 \| 126 / 166 \| 166 / 210 \| 210 / 250 \| - \| - \| -` |  |
| `enum \| floor_shared` | `1 \| 130 / 142 \| 142 / 150 \| 130 / 142 \| 202 / 270 \| 210 / 282 \| - \| - \| -` | - | `1 \| 126 / 126 \| 126 / 126 \| 126 / 166 \| 166 / 250 \| 210 / 250 \| - \| - \| -` |  |
| `enum \| shared` | `1 \| 130 / 150 \| 142 / 162 \| 130 / 150 \| 210 / 350 \| 202 / 342 \| - \| - \| -` | - | `1 \| 126 / 126 \| 126 / 166 \| 126 / 126 \| 166 / 250 \| 210 / 250 \| - \| - \| -` |  |
| `enum \| shared` | `8 \| 142 / 362 \| 130 / 350 \| 142 / 362 \| 382 / 1070 \| 390 / 1110 \| - \| - \| -` | - | `8 \| 126 / 294 \| 126 / 334 \| 166 / 334 \| 334 / 3002 \| 334 / 3126 \| - \| - \| -` |  |
| `enum \| shared` | `32 \| 250 / 462 \| 250 / 462 \| 262 / 450 \| 550 / 1342 \| 562 / 1270 \| - \| - \| -` | - | `32 \| 126 / 334 \| 166 / 334 \| 166 / 334 \| 334 / 3002 \| 374 / 3002 \| - \| - \| -` |  |
| `enum \| owner` | `1 \| 530 / 570 \| 530 / 570 \| 542 / 582 \| 582 / 642 \| 602 / 650 \| - \| - \| -` | - | `1 \| 294 / 334 \| 294 / 334 \| 294 / 334 \| 334 / 418 \| 374 / 418 \| - \| - \| -` |  |
| `enum \| owner` | `8 \| 2930 / 10090 \| 2930 / 9890 \| 2970 / 9770 \| 3042 / 11742 \| 2942 / 10922 \| - \| - \| -` | - | `8 \| 4334 / 24576 \| 4334 / 24576 \| 4334 / 24576 \| 4374 / 24576 \| 4542 / 40960 \| - \| - \| -` |  |
| `enum \| owner` | `32 \| 40960 / 40960 \| 40960 / 40960 \| 40960 / 40960 \| 40960 / 40960 \| 40960 / 40960 \| - \| - \| -` | - | `32 \| 155648 / 303104 \| 155648 / 303104 \| 155648 / 303104 \| 139264 / 303104 \| 155648 / 303104 \| - \| - \| -` |  |
| `enum \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 10422 / 11282` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 8210 / 8710` |  |
| `enum \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 40960 / 57344` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 40960 / 57344` |  |
| `enum \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 319488 / 450560` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 286720 / 2564096` |  |
| `str \| floor` | `1 \| 150 / 190 \| 150 / 182 \| 150 / 182 \| 210 / 290 \| 222 / 290 \| 282 / 322 \| 230 / 302 \| -` | - | `1 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 210 / 294 \| 210 / 294 \| 250 / 294 \| 250 / 294 \| -` |  |
| `str \| floor_shared` | `1 \| 170 / 190 \| 162 / 182 \| 162 / 190 \| 302 / 442 \| 302 / 370 \| 322 / 390 \| 302 / 370 \| -` | - | `1 \| 126 / 166 \| 166 / 166 \| 166 / 210 \| 290 / 334 \| 290 / 334 \| 250 / 418 \| 290 / 374 \| -` |  |
| `str \| shared` | `1 \| 170 / 190 \| 170 / 190 \| 170 / 190 \| 302 / 390 \| 302 / 362 \| 322 / 402 \| 302 / 370 \| -` | - | `1 \| 126 / 166 \| 166 / 166 \| 166 / 166 \| 250 / 502 \| 290 / 374 \| 250 / 374 \| 250 / 374 \| -` |  |
| `str \| shared` | `8 \| 182 / 330 \| 182 / 342 \| 182 / 342 \| 602 / 1862 \| 582 / 1670 \| 610 / 1250 \| 590 / 1510 \| -` | - | `8 \| 166 / 418 \| 210 / 418 \| 210 / 418 \| 542 / 3166 \| 502 / 5666 \| 502 / 3166 \| 542 / 3502 \| -` |  |
| `str \| shared` | `32 \| 342 / 682 \| 350 / 682 \| 350 / 690 \| 1170 / 2762 \| 1102 / 1970 \| 1162 / 2250 \| 1182 / 2222 \| -` | - | `32 \| 210 / 458 \| 210 / 458 \| 210 / 458 \| 586 / 3002 \| 542 / 1250 \| 582 / 1334 \| 542 / 2958 \| -` |  |
| `str \| owner` | `1 \| 542 / 730 \| 542 / 730 \| 550 / 730 \| 622 / 982 \| 622 / 1582 \| 690 / 2150 \| 650 / 1222 \| -` | - | `1 \| 294 / 334 \| 294 / 334 \| 294 / 334 \| 374 / 458 \| 374 / 458 \| 458 / 542 \| 374 / 502 \| -` |  |
| `str \| owner` | `8 \| 4042 / 24576 \| 4022 / 24576 \| 4070 / 24576 \| 4050 / 24576 \| 4030 / 13770 \| 5402 / 24576 \| 3922 / 24576 \| -` | - | `8 \| 4126 / 24576 \| 4082 / 24576 \| 4082 / 24576 \| 4210 / 24576 \| 4294 / 24576 \| 5710 / 40960 \| 3710 / 24576 \| -` |  |
| `str \| owner` | `32 \| 24576 / 57344 \| 24576 / 57344 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 40960 / 73728 \| 24576 / 40960 \| -` | - | `32 \| 73728 / 319488 \| 73728 / 303104 \| 73728 / 319488 \| 57344 / 303104 \| 57344 / 303104 \| 57344 / 319488 \| 90112 / 319488 \| -` |  |
| `str \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 12002 / 13862` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 9126 / 9918` |  |
| `str \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 57344 / 57344` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 40960 / 73728` |  |
| `str \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 385024 / 532480` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 319488 / 2695168` |  |
| `### vm, mix` | `90` | - | `90` |  |
| **`\| keys \| contender \| S \| get \| in_hit \| in_miss \| set \| add \| del \| ins \| batch \|`** | |  |  |  |
| `rand \| floor` | `1 \| 122 / 150 \| 122 / 142 \| 130 / 142 \| 150 / 182 \| 162 / 210 \| 210 / 250 \| 162 / 182 \| -` | - | `1 \| 86 / 126 \| 126 / 126 \| 126 / 126 \| 126 / 210 \| 166 / 210 \| 210 / 250 \| 166 / 210 \| -` |  |
| `rand \| floor_shared` | `1 \| 162 / 170 \| 150 / 170 \| 150 / 170 \| 270 / 330 \| 270 / 302 \| 282 / 350 \| 262 / 290 \| -` | - | `1 \| 126 / 126 \| 126 / 126 \| 126 / 166 \| 210 / 250 \| 210 / 250 \| 210 / 250 \| 210 / 250 \| -` |  |
| `rand \| shared` | `1 \| 142 / 162 \| 130 / 150 \| 142 / 162 \| 250 / 310 \| 262 / 290 \| 262 / 310 \| 262 / 282 \| -` | - | `1 \| 126 / 126 \| 126 / 126 \| 126 / 166 \| 210 / 250 \| 210 / 250 \| 210 / 250 \| 210 / 250 \| -` |  |
| `rand \| shared` | `8 \| 182 / 330 \| 170 / 342 \| 182 / 330 \| 430 / 1142 \| 410 / 1110 \| 422 / 1242 \| 390 / 1082 \| -` | - | `8 \| 166 / 502 \| 166 / 502 \| 166 / 502 \| 418 / 2918 \| 418 / 1374 \| 418 / 2374 \| 418 / 1502 \| -` |  |
| `rand \| shared` | `32 \| 342 / 822 \| 350 / 822 \| 342 / 762 \| 1110 / 3742 \| 1102 / 4542 \| 1062 / 3730 \| 1042 / 3090 \| -` | - | `32 \| 210 / 502 \| 210 / 502 \| 210 / 502 \| 582 / 1874 \| 582 / 1418 \| 582 / 1502 \| 542 / 1334 \| -` |  |
| `rand \| served` | `1 \| 402 / 442 \| 410 / 442 \| 402 / 442 \| 430 / 470 \| 430 / 470 \| 430 / 482 \| 442 / 482 \| -` | - | `1 \| 166 / 210 \| 210 / 250 \| 166 / 210 \| 210 / 250 \| 210 / 250 \| 210 / 250 \| 210 / 250 \| -` |  |
| `rand \| served` | `8 \| 1262 / 5502 \| 1270 / 5530 \| 1262 / 5490 \| 1270 / 5682 \| 1262 / 5730 \| 1270 / 5742 \| 1282 / 5682 \| -` | - | `8 \| 1918 / 4002 \| 1958 / 4082 \| 1918 / 4086 \| 1958 / 4126 \| 1958 / 4126 \| 1958 / 4210 \| 1958 / 4210 \| -` |  |
| `rand \| served` | `32 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| -` | - | `32 \| 2666 / 73728 \| 2710 / 73728 \| 2666 / 73728 \| 2666 / 73728 \| 2666 / 73728 \| 2666 / 73728 \| 2666 / 73728 \| -` |  |
| `rand \| owner` | `1 \| 522 / 570 \| 522 / 570 \| 522 / 570 \| 562 / 622 \| 582 / 642 \| 622 / 682 \| 570 / 630 \| -` | - | `1 \| 294 / 334 \| 294 / 334 \| 294 / 334 \| 334 / 374 \| 334 / 374 \| 374 / 458 \| 334 / 374 \| -` |  |
| `rand \| owner` | `8 \| 3030 / 14122 \| 3030 / 13102 \| 3042 / 14422 \| 3010 / 15502 \| 2990 / 13682 \| 4010 / 15870 \| 2922 / 13490 \| -` | - | `8 \| 4042 / 24576 \| 4082 / 24576 \| 4082 / 24576 \| 4334 / 24576 \| 4374 / 24576 \| 5958 / 24576 \| 3874 / 24576 \| -` |  |
| `rand \| owner` | `32 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| -` | - | `32 \| 90112 / 303104 \| 90112 / 303104 \| 90112 / 303104 \| 106496 / 303104 \| 106496 / 303104 \| 122880 / 303104 \| 122880 / 303104 \| -` |  |
| `rand \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 10810 / 11722` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 8294 / 8918` |  |
| `rand \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 57344 / 73728` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 57344 / 73728` |  |
| `rand \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 450560 / 942080` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 417792 / 2711552` |  |
| `dense \| floor` | `1 \| 122 / 162 \| 130 / 150 \| 130 / 150 \| 150 / 182 \| 162 / 210 \| 222 / 262 \| 162 / 190 \| -` | - | `1 \| 86 / 126 \| 86 / 126 \| 126 / 126 \| 126 / 210 \| 126 / 166 \| 210 / 250 \| 126 / 210 \| -` |  |
| `dense \| floor_shared` | `1 \| 130 / 142 \| 142 / 150 \| 122 / 142 \| 210 / 290 \| 222 / 282 \| 230 / 290 \| 222 / 262 \| -` | - | `1 \| 86 / 126 \| 126 / 126 \| 126 / 126 \| 166 / 250 \| 210 / 250 \| 210 / 250 \| 210 / 210 \| -` |  |
| `dense \| shared` | `1 \| 130 / 142 \| 142 / 150 \| 122 / 142 \| 222 / 290 \| 222 / 250 \| 230 / 290 \| 222 / 242 \| -` | - | `1 \| 126 / 126 \| 126 / 166 \| 126 / 126 \| 210 / 250 \| 210 / 250 \| 210 / 250 \| 166 / 210 \| -` |  |
| `dense \| shared` | `8 \| 162 / 362 \| 150 / 342 \| 150 / 310 \| 502 / 1190 \| 502 / 1210 \| 490 / 1162 \| 510 / 1122 \| -` | - | `8 \| 126 / 418 \| 166 / 418 \| 166 / 418 \| 374 / 2918 \| 374 / 1250 \| 374 / 2002 \| 374 / 1250 \| -` |  |
| `dense \| shared` | `32 \| 322 / 770 \| 330 / 762 \| 302 / 622 \| 1202 / 8250 \| 1202 / 7002 \| 1182 / 6882 \| 1170 / 4642 \| -` | - | `32 \| 166 / 458 \| 166 / 458 \| 166 / 418 \| 542 / 1586 \| 542 / 1294 \| 542 / 1418 \| 502 / 1418 \| -` |  |
| `dense \| served` | `1 \| 402 / 830 \| 410 / 830 \| 410 / 830 \| 430 / 890 \| 430 / 902 \| 430 / 890 \| 442 / 930 \| -` | - | `1 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 210 / 250 \| 210 / 250 \| 210 / 250 \| 210 / 250 \| -` |  |
| `dense \| served` | `8 \| 1730 / 4810 \| 1742 / 4910 \| 1730 / 4902 \| 1762 / 4990 \| 1742 / 5142 \| 1730 / 4542 \| 1770 / 4842 \| -` | - | `8 \| 1918 / 4002 \| 1958 / 4126 \| 1918 / 4126 \| 1958 / 4166 \| 1958 / 4250 \| 1958 / 4710 \| 1958 / 4250 \| -` |  |
| `dense \| served` | `32 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| -` | - | `32 \| 2750 / 90112 \| 2750 / 90112 \| 2710 / 90112 \| 2710 / 90112 \| 2750 / 90112 \| 2794 / 90112 \| 2790 / 90112 \| -` |  |
| `dense \| owner` | `1 \| 522 / 570 \| 522 / 570 \| 530 / 570 \| 570 / 622 \| 582 / 642 \| 642 / 702 \| 582 / 642 \| -` | - | `1 \| 294 / 334 \| 294 / 334 \| 294 / 334 \| 334 / 374 \| 334 / 374 \| 374 / 458 \| 334 / 374 \| -` |  |
| `dense \| owner` | `8 \| 3102 / 15030 \| 3110 / 15482 \| 3110 / 14942 \| 3102 / 15562 \| 3130 / 24576 \| 3990 / 24576 \| 2990 / 12862 \| -` | - | `8 \| 4626 / 24576 \| 4666 / 24576 \| 4626 / 24576 \| 4710 / 24576 \| 4626 / 24576 \| 6418 / 24576 \| 4542 / 24576 \| -` |  |
| `dense \| owner` | `32 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 57344 \| 24576 / 40960 \| -` | - | `32 \| 73728 / 286720 \| 73728 / 286720 \| 73728 / 286720 \| 73728 / 286720 \| 73728 / 286720 \| 73728 / 303104 \| 90112 / 286720 \| -` |  |
| `dense \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 11342 / 12522` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 8374 / 8958` |  |
| `dense \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 57344 / 90112` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 57344 / 90112` |  |
| `dense \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 401408 / 466944` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 417792 / 2842624` |  |
| `enum \| floor` | `1 \| 122 / 142 \| 122 / 150 \| 130 / 150 \| 162 / 182 \| 162 / 190 \| - \| - \| -` | - | `1 \| 86 / 126 \| 126 / 126 \| 126 / 126 \| 126 / 210 \| 166 / 166 \| - \| - \| -` |  |
| `enum \| floor_shared` | `1 \| 142 / 142 \| 142 / 162 \| 130 / 150 \| 190 / 250 \| 202 / 222 \| - \| - \| -` | - | `1 \| 126 / 126 \| 126 / 166 \| 126 / 166 \| 166 / 210 \| 210 / 210 \| - \| - \| -` |  |
| `enum \| shared` | `1 \| 130 / 150 \| 142 / 162 \| 130 / 150 \| 190 / 262 \| 202 / 222 \| - \| - \| -` | - | `1 \| 126 / 126 \| 126 / 126 \| 126 / 166 \| 166 / 210 \| 210 / 210 \| - \| - \| -` |  |
| `enum \| shared` | `8 \| 170 / 302 \| 162 / 322 \| 162 / 302 \| 330 / 882 \| 342 / 950 \| - \| - \| -` | - | `8 \| 126 / 418 \| 166 / 418 \| 166 / 418 \| 334 / 1542 \| 334 / 958 \| - \| - \| -` |  |
| `enum \| shared` | `32 \| 350 / 682 \| 362 / 702 \| 342 / 670 \| 930 / 6630 \| 950 / 6550 \| - \| - \| -` | - | `32 \| 166 / 458 \| 166 / 458 \| 166 / 458 \| 334 / 1042 \| 374 / 958 \| - \| - \| -` |  |
| `enum \| owner` | `1 \| 522 / 562 \| 522 / 570 \| 522 / 570 \| 550 / 610 \| 562 / 622 \| - \| - \| -` | - | `1 \| 290 / 334 \| 294 / 334 \| 294 / 334 \| 334 / 374 \| 334 / 374 \| - \| - \| -` |  |
| `enum \| owner` | `8 \| 3910 / 13510 \| 3942 / 13842 \| 3962 / 13482 \| 3890 / 13622 \| 4062 / 13562 \| - \| - \| -` | - | `8 \| 3790 / 24576 \| 3834 / 24576 \| 3790 / 24576 \| 3874 / 24576 \| 3794 / 24576 \| - \| - \| -` |  |
| `enum \| owner` | `32 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| - \| - \| -` | - | `32 \| 57344 / 303104 \| 57344 / 303104 \| 57344 / 303104 \| 57344 / 303104 \| 57344 / 303104 \| - \| - \| -` |  |
| `enum \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 10590 / 24576` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 8502 / 9042` |  |
| `enum \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 40960 / 57344` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 40960 / 57344` |  |
| `enum \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 352256 / 516096` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 286720 / 2924544` |  |
| `str \| floor` | `1 \| 150 / 190 \| 142 / 190 \| 150 / 190 \| 202 / 262 \| 210 / 262 \| 250 / 310 \| 210 / 302 \| -` | - | `1 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 166 / 250 \| 166 / 210 \| 250 / 250 \| 166 / 250 \| -` |  |
| `str \| floor_shared` | `1 \| 170 / 190 \| 170 / 190 \| 170 / 190 \| 290 / 362 \| 282 / 330 \| 302 / 362 \| 290 / 330 \| -` | - | `1 \| 126 / 166 \| 166 / 166 \| 166 / 166 \| 250 / 294 \| 250 / 294 \| 250 / 294 \| 250 / 294 \| -` |  |
| `str \| shared` | `1 \| 170 / 190 \| 162 / 190 \| 162 / 190 \| 290 / 370 \| 282 / 330 \| 302 / 370 \| 282 / 342 \| -` | - | `1 \| 166 / 166 \| 166 / 166 \| 166 / 166 \| 250 / 294 \| 250 / 294 \| 250 / 294 \| 250 / 294 \| -` |  |
| `str \| shared` | `8 \| 222 / 462 \| 222 / 462 \| 222 / 470 \| 542 / 1402 \| 522 / 1270 \| 550 / 1322 \| 530 / 1250 \| -` | - | `8 \| 210 / 542 \| 210 / 542 \| 210 / 542 \| 502 / 3002 \| 502 / 1542 \| 502 / 3042 \| 458 / 1418 \| -` |  |
| `str \| shared` | `32 \| 442 / 970 \| 450 / 962 \| 462 / 982 \| 1422 / 6622 \| 1370 / 7530 \| 1450 / 6510 \| 1382 / 5770 \| -` | - | `32 \| 210 / 582 \| 250 / 582 \| 250 / 586 \| 626 / 1582 \| 586 / 1374 \| 626 / 1458 \| 582 / 1294 \| -` |  |
| `str \| owner` | `1 \| 542 / 590 \| 542 / 590 \| 542 / 590 \| 602 / 670 \| 602 / 670 \| 662 / 722 \| 610 / 702 \| -` | - | `1 \| 294 / 374 \| 294 / 334 \| 294 / 374 \| 334 / 418 \| 334 / 418 \| 418 / 458 \| 374 / 458 \| -` |  |
| `str \| owner` | `8 \| 3570 / 24576 \| 3602 / 24576 \| 3590 / 24576 \| 3510 / 24576 \| 3630 / 24576 \| 4662 / 24576 \| 3330 / 24576 \| -` | - | `8 \| 4002 / 24576 \| 4002 / 24576 \| 4042 / 24576 \| 4166 / 24576 \| 4002 / 24576 \| 5874 / 24576 \| 4042 / 24576 \| -` |  |
| `str \| owner` | `32 \| 24576 / 57344 \| 24576 / 57344 \| 24576 / 57344 \| 40960 / 73728 \| 40960 / 73728 \| 40960 / 73728 \| 40960 / 73728 \| -` | - | `32 \| 57344 / 286720 \| 57344 / 286720 \| 57344 / 270336 \| 57344 / 286720 \| 57344 / 270336 \| 73728 / 286720 \| 73728 / 270336 \| -` |  |
| `str \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 12650 / 15250` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 9834 / 11126` |  |
| `str \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 73728 / 90112` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 57344 / 90112` |  |
| `str \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 499712 / 598016` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 466944 / 2777088` |  |
| `### vm, mix` | `50` | - | `50` |  |
| **`\| keys \| contender \| S \| get \| in_hit \| in_miss \| set \| add \| del \| ins \| batch \|`** | |  |  |  |
| `rand \| floor` | `1 \| 122 / 162 \| 122 / 150 \| 130 / 150 \| 150 / 182 \| 162 / 210 \| 202 / 242 \| 162 / 182 \| -` | - | `1 \| 86 / 126 \| 86 / 126 \| 126 / 126 \| 126 / 166 \| 126 / 166 \| 166 / 210 \| 126 / 166 \| -` |  |
| `rand \| floor_shared` | `1 \| 142 / 162 \| 130 / 162 \| 142 / 162 \| 242 / 290 \| 250 / 290 \| 250 / 290 \| 242 / 282 \| -` | - | `1 \| 126 / 126 \| 126 / 126 \| 126 / 166 \| 210 / 250 \| 210 / 250 \| 210 / 250 \| 210 / 250 \| -` |  |
| `rand \| shared` | `1 \| 142 / 162 \| 130 / 162 \| 142 / 162 \| 242 / 282 \| 250 / 282 \| 262 / 290 \| 242 / 282 \| -` | - | `1 \| 126 / 126 \| 126 / 166 \| 126 / 166 \| 210 / 250 \| 210 / 250 \| 210 / 250 \| 210 / 250 \| -` |  |
| `rand \| shared` | `8 \| 242 / 330 \| 230 / 322 \| 230 / 310 \| 522 / 1222 \| 502 / 1202 \| 502 / 1250 \| 482 / 1190 \| -` | - | `8 \| 210 / 586 \| 210 / 586 \| 210 / 582 \| 542 / 3458 \| 582 / 3126 \| 542 / 3294 \| 542 / 2874 \| -` |  |
| `rand \| shared` | `32 \| 730 / 1430 \| 742 / 1450 \| 582 / 1230 \| 7642 / 106496 \| 7710 / 106496 \| 6910 / 106496 \| 3310 / 24576 \| -` | - | `32 \| 250 / 586 \| 250 / 586 \| 250 / 582 \| 750 / 2710 \| 750 / 2710 \| 750 / 2790 \| 710 / 2790 \| -` |  |
| `rand \| served` | `1 \| 402 / 442 \| 402 / 450 \| 402 / 442 \| 410 / 450 \| 410 / 450 \| 410 / 462 \| 422 / 462 \| -` | - | `1 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 210 / 250 \| 210 / 250 \| 166 / 210 \| 210 / 250 \| -` |  |
| `rand \| served` | `8 \| 2370 / 6530 \| 2370 / 6542 \| 2362 / 6490 \| 2370 / 6542 \| 2362 / 6530 \| 2370 / 6490 \| 2362 / 6550 \| -` | - | `8 \| 1918 / 4126 \| 1918 / 4166 \| 1918 / 4126 \| 1958 / 4294 \| 1958 / 4126 \| 1958 / 4126 \| 1958 / 4166 \| -` |  |
| `rand \| served` | `32 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| -` | - | `32 \| 2666 / 90112 \| 2710 / 90112 \| 2666 / 90112 \| 2626 / 90112 \| 2666 / 90112 \| 2666 / 90112 \| 2666 / 90112 \| -` |  |
| `rand \| owner` | `1 \| 530 / 582 \| 530 / 582 \| 530 / 570 \| 562 / 610 \| 570 / 622 \| 610 / 662 \| 570 / 610 \| -` | - | `1 \| 294 / 334 \| 290 / 334 \| 294 / 334 \| 294 / 374 \| 334 / 374 \| 374 / 418 \| 294 / 374 \| -` |  |
| `rand \| owner` | `8 \| 3450 / 13722 \| 3430 / 15550 \| 3442 / 13922 \| 3642 / 13550 \| 3550 / 11990 \| 4362 / 15342 \| 3522 / 13530 \| -` | - | `8 \| 5002 / 24576 \| 4958 / 24576 \| 5002 / 24576 \| 5166 / 24576 \| 5126 / 24576 \| 6918 / 40960 \| 5250 / 24576 \| -` |  |
| `rand \| owner` | `32 \| 24576 / 57344 \| 24576 / 57344 \| 24576 / 57344 \| 40960 / 57344 \| 40960 / 57344 \| 40960 / 57344 \| 40960 / 57344 \| -` | - | `32 \| 122880 / 303104 \| 122880 / 303104 \| 122880 / 303104 \| 221184 / 319488 \| 221184 / 319488 \| 221184 / 319488 \| 221184 / 303104 \| -` |  |
| `rand \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 11810 / 13182` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 9334 / 10458` |  |
| `rand \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 90112 / 106496` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 106496 / 139264` |  |
| `rand \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 778240 / 1171456` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 1040384 / 2957312` |  |
| `dense \| floor` | `1 \| 122 / 150 \| 122 / 150 \| 130 / 150 \| 150 / 182 \| 162 / 202 \| 222 / 250 \| 162 / 182 \| -` | - | `1 \| 86 / 126 \| 86 / 126 \| 126 / 126 \| 126 / 166 \| 126 / 166 \| 210 / 210 \| 126 / 166 \| -` |  |
| `dense \| floor_shared` | `1 \| 142 / 150 \| 142 / 162 \| 130 / 150 \| 222 / 250 \| 222 / 262 \| 230 / 262 \| 230 / 262 \| -` | - | `1 \| 86 / 126 \| 126 / 126 \| 126 / 126 \| 166 / 210 \| 210 / 250 \| 210 / 210 \| 210 / 210 \| -` |  |
| `dense \| shared` | `1 \| 130 / 190 \| 130 / 190 \| 130 / 182 \| 210 / 302 \| 210 / 330 \| 230 / 302 \| 222 / 302 \| -` | - | `1 \| 126 / 126 \| 126 / 126 \| 126 / 126 \| 166 / 210 \| 210 / 250 \| 210 / 210 \| 210 / 210 \| -` |  |
| `dense \| shared` | `8 \| 202 / 370 \| 202 / 370 \| 202 / 350 \| 470 / 1390 \| 462 / 1410 \| 470 / 1410 \| 462 / 1190 \| -` | - | `8 \| 166 / 502 \| 166 / 502 \| 166 / 418 \| 502 / 3418 \| 542 / 4126 \| 502 / 3918 \| 502 / 3582 \| -` |  |
| `dense \| shared` | `32 \| 370 / 790 \| 382 / 782 \| 330 / 622 \| 6042 / 73728 \| 5850 / 73728 \| 5902 / 73728 \| 4990 / 73728 \| -` | - | `32 \| 210 / 502 \| 210 / 502 \| 210 / 458 \| 874 / 3250 \| 874 / 3458 \| 834 / 3374 \| 874 / 3294 \| -` |  |
| `dense \| served` | `1 \| 402 / 442 \| 410 / 450 \| 410 / 450 \| 410 / 462 \| 422 / 462 \| 422 / 470 \| 430 / 470 \| -` | - | `1 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 166 / 250 \| 210 / 250 \| 166 / 250 \| 210 / 250 \| -` |  |
| `dense \| served` | `8 \| 2570 / 6402 \| 2602 / 6482 \| 2570 / 6262 \| 2562 / 6470 \| 2570 / 6542 \| 2570 / 6350 \| 2570 / 6730 \| -` | - | `8 \| 1918 / 4542 \| 1918 / 4626 \| 1918 / 4710 \| 1958 / 4418 \| 1958 / 4586 \| 1958 / 4502 \| 1958 / 4710 \| -` |  |
| `dense \| served` | `32 \| 24576 / 40960 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 24576 \| 24576 / 40960 \| -` | - | `32 \| 3502 / 221184 \| 3502 / 204800 \| 3458 / 204800 \| 3502 / 221184 \| 3502 / 221184 \| 3502 / 204800 \| 3542 / 221184 \| -` |  |
| `dense \| owner` | `1 \| 522 / 562 \| 522 / 550 \| 522 / 550 \| 550 / 590 \| 562 / 622 \| 622 / 662 \| 562 / 610 \| -` | - | `1 \| 294 / 334 \| 294 / 334 \| 294 / 334 \| 294 / 374 \| 334 / 374 \| 374 / 458 \| 334 / 374 \| -` |  |
| `dense \| owner` | `8 \| 7990 / 10682 \| 7922 / 10762 \| 8002 / 11022 \| 8350 / 11130 \| 8482 / 11102 \| 9210 / 12110 \| 8602 / 11270 \| -` | - | `8 \| 4834 / 24576 \| 4958 / 24576 \| 4874 / 24576 \| 5042 / 24576 \| 5002 / 24576 \| 6790 / 40960 \| 5002 / 24576 \| -` |  |
| `dense \| owner` | `32 \| 40960 / 57344 \| 40960 / 57344 \| 40960 / 57344 \| 40960 / 73728 \| 40960 / 73728 \| 40960 / 73728 \| 40960 / 73728 \| -` | - | `32 \| 155648 / 303104 \| 155648 / 303104 \| 155648 / 303104 \| 221184 / 319488 \| 221184 / 319488 \| 221184 / 319488 \| 221184 / 319488 \| -` |  |
| `dense \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 11982 / 13942` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 9502 / 10710` |  |
| `dense \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 90112 / 106496` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 106496 / 139264` |  |
| `dense \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 843776 / 1040384` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 1024000 / 2695168` |  |
| `enum \| floor` | `1 \| 122 / 142 \| 122 / 150 \| 130 / 150 \| 162 / 182 \| 162 / 182 \| - \| - \| -` | - | `1 \| 126 / 126 \| 126 / 126 \| 126 / 126 \| 126 / 166 \| 166 / 166 \| - \| - \| -` |  |
| `enum \| floor_shared` | `1 \| 130 / 142 \| 142 / 162 \| 130 / 142 \| 202 / 230 \| 190 / 222 \| - \| - \| -` | - | `1 \| 126 / 126 \| 126 / 166 \| 126 / 166 \| 166 / 210 \| 166 / 210 \| - \| - \| -` |  |
| `enum \| shared` | `1 \| 130 / 142 \| 142 / 162 \| 130 / 150 \| 190 / 222 \| 190 / 210 \| - \| - \| -` | - | `1 \| 126 / 126 \| 126 / 166 \| 126 / 166 \| 166 / 210 \| 166 / 210 \| - \| - \| -` |  |
| `enum \| shared` | `8 \| 190 / 242 \| 202 / 242 \| 202 / 242 \| 342 / 802 \| 350 / 790 \| - \| - \| -` | - | `8 \| 166 / 458 \| 210 / 458 \| 210 / 458 \| 458 / 4166 \| 502 / 4042 \| - \| - \| -` |  |
| `enum \| shared` | `32 \| 350 / 670 \| 362 / 662 \| 350 / 630 \| 1950 / 73728 \| 2022 / 73728 \| - \| - \| -` | - | `32 \| 210 / 458 \| 210 / 458 \| 210 / 458 \| 586 / 2290 \| 626 / 2374 \| - \| - \| -` |  |
| `enum \| owner` | `1 \| 542 / 582 \| 522 / 562 \| 522 / 562 \| 542 / 582 \| 562 / 610 \| - \| - \| -` | - | `1 \| 294 / 334 \| 294 / 334 \| 294 / 334 \| 294 / 374 \| 334 / 374 \| - \| - \| -` |  |
| `enum \| owner` | `8 \| 5502 / 24576 \| 5510 / 24576 \| 5610 / 24576 \| 5562 / 24576 \| 5562 / 24576 \| - \| - \| -` | - | `8 \| 4958 / 24576 \| 4958 / 24576 \| 4958 / 24576 \| 5002 / 24576 \| 5042 / 24576 \| - \| - \| -` |  |
| `enum \| owner` | `32 \| 40960 / 40960 \| 40960 / 40960 \| 40960 / 40960 \| 40960 / 40960 \| 40960 / 40960 \| - \| - \| -` | - | `32 \| 73728 / 286720 \| 73728 / 286720 \| 73728 / 286720 \| 73728 / 286720 \| 73728 / 286720 \| - \| - \| -` |  |
| `enum \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 11530 / 12970` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 9166 / 10126` |  |
| `enum \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 57344 / 57344` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 40960 / 73728` |  |
| `enum \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 352256 / 368640` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 319488 / 2416640` |  |
| `str \| floor` | `1 \| 150 / 182 \| 150 / 182 \| 150 / 170 \| 202 / 230 \| 202 / 242 \| 250 / 282 \| 210 / 742 \| -` | - | `1 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 166 / 210 \| 166 / 210 \| 210 / 250 \| 166 / 210 \| -` |  |
| `str \| floor_shared` | `1 \| 170 / 202 \| 170 / 202 \| 170 / 202 \| 302 / 370 \| 282 / 330 \| 290 / 342 \| 282 / 322 \| -` | - | `1 \| 126 / 166 \| 166 / 166 \| 166 / 210 \| 250 / 294 \| 250 / 294 \| 250 / 294 \| 250 / 294 \| -` |  |
| `str \| shared` | `1 \| 170 / 202 \| 170 / 202 \| 170 / 202 \| 310 / 382 \| 290 / 322 \| 302 / 350 \| 282 / 322 \| -` | - | `1 \| 166 / 166 \| 166 / 166 \| 166 / 166 \| 250 / 294 \| 250 / 294 \| 250 / 294 \| 250 / 294 \| -` |  |
| `str \| shared` | `8 \| 270 / 342 \| 262 / 342 \| 270 / 362 \| 582 / 1350 \| 550 / 1290 \| 582 / 1402 \| 550 / 1302 \| -` | - | `8 \| 250 / 626 \| 250 / 626 \| 250 / 626 \| 542 / 4294 \| 542 / 3790 \| 542 / 3874 \| 502 / 3042 \| -` |  |
| `str \| shared` | `32 \| 622 / 1082 \| 630 / 1082 \| 650 / 1130 \| 6830 / 40960 \| 6782 / 57344 \| 6842 / 57344 \| 6602 / 40960 \| -` | - | `32 \| 290 / 666 \| 294 / 666 \| 294 / 666 \| 834 / 2874 \| 834 / 2834 \| 834 / 2790 \| 750 / 2502 \| -` |  |
| `str \| owner` | `1 \| 550 / 602 \| 542 / 590 \| 542 / 590 \| 590 / 650 \| 602 / 650 \| 642 / 690 \| 610 / 1082 \| -` | - | `1 \| 294 / 374 \| 294 / 334 \| 294 / 334 \| 334 / 374 \| 334 / 418 \| 418 / 458 \| 334 / 418 \| -` |  |
| `str \| owner` | `8 \| 3362 / 7810 \| 3342 / 7990 \| 3410 / 8102 \| 3910 / 7862 \| 3870 / 7730 \| 4690 / 9270 \| 3930 / 7582 \| -` | - | `8 \| 5042 / 24576 \| 4958 / 24576 \| 5042 / 24576 \| 5126 / 24576 \| 5166 / 24576 \| 7042 / 24576 \| 5334 / 24576 \| -` |  |
| `str \| owner` | `32 \| 40960 / 57344 \| 40960 / 57344 \| 40960 / 57344 \| 40960 / 57344 \| 40960 / 57344 \| 40960 / 57344 \| 40960 / 57344 \| -` | - | `32 \| 204800 / 303104 \| 204800 / 303104 \| 204800 / 303104 \| 204800 / 303104 \| 204800 / 303104 \| 204800 / 319488 \| 204800 / 303104 \| -` |  |
| `str \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 14442 / 24576` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 11166 / 13210` |  |
| `str \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 106496 / 139264` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 122880 / 172032` |  |
| `str \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 892928 / 1138688` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 1105920 / 3104768` |  |
| **`## Memory (one task builds n keys, then deletes them; RSS)`** | |  |  |  |
| `` RSS in MiB from /proc/self/statm: `built` after the build, `drained` right after deleting every key, `settled` after a further `` | `` 50 ms park; `peak` is VmHWM. bytes/key is (built - base) / n. The lowest over the trials. `` | - | `` 50 ms park; `peak` is VmHWM. bytes/key is (built - base) / n. The lowest over the trials. `` |  |
| **`\| backend \| keys \| n \| collection \| bytes/key \| vs control \| base \| built \| drained \| settled \| peak \|`** | |  |  |  |
| `native \| seq` | `1000000 \| Dict \| 82 \| \| 3.2 \| 82.2 \| 82.2 \| 82.3 \| 82.3` | - | `1000000 \| Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `native \| seq` | `1000000 \| shared Dict \| 11 \| 0.13x \| 3.2 \| 14.0 \| 14.3 \| 14.3 \| 14.3` | - | `1000000 \| shared Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `native \| seq` | `1000000 \| Set \| 66 \| \| 3.2 \| 66.6 \| 66.6 \| 66.6 \| 66.6` | - | `1000000 \| Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| `native \| seq` | `1000000 \| shared Set \| 3 \| 0.05x \| 3.2 \| 6.5 \| 6.6 \| 6.7 \| 6.7` | - | `1000000 \| shared Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| `native \| seq` | `20000 \| Dict \| 91 \| \| 3.2 \| 5.0 \| 5.0 \| 5.0 \| 5.0` | - | `20000 \| Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `native \| seq` | `20000 \| shared Dict \| 95 \| 1.04x \| 3.2 \| 5.0 \| 5.1 \| 5.1 \| 5.1` | - | `20000 \| shared Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `native \| seq` | `20000 \| Set \| 70 \| \| 3.2 \| 4.6 \| 4.6 \| 4.6 \| 4.6` | - | `20000 \| Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| `native \| seq` | `20000 \| shared Set \| 77 \| 1.10x \| 3.1 \| 4.6 \| 4.6 \| 4.7 \| 4.7` | - | `20000 \| shared Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| `native \| rand` | `1000000 \| Dict \| 82 \| \| 3.2 \| 82.2 \| 82.2 \| 82.3 \| 82.3` | - | `1000000 \| Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `native \| rand` | `1000000 \| shared Dict \| 30 \| 0.37x \| 3.2 \| 32.2 \| 32.6 \| 32.7 \| 32.7` | - | `1000000 \| shared Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `native \| rand` | `1000000 \| Set \| 66 \| \| 3.2 \| 66.6 \| 66.6 \| 66.7 \| 66.7` | - | `1000000 \| Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| `native \| rand` | `1000000 \| shared Set \| 21 \| 0.32x \| 3.2 \| 23.5 \| 23.6 \| 23.7 \| 23.7` | - | `1000000 \| shared Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| `native \| rand` | `20000 \| Dict \| 91 \| \| 3.2 \| 5.0 \| 5.0 \| 5.0 \| 5.0` | - | `20000 \| Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `native \| rand` | `20000 \| shared Dict \| 125 \| 1.37x \| 3.1 \| 5.5 \| 5.6 \| 5.7 \| 5.7` | - | `20000 \| shared Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `native \| rand` | `20000 \| Set \| 70 \| \| 3.1 \| 4.5 \| 4.5 \| 4.5 \| 4.5` | - | `20000 \| Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| `native \| rand` | `20000 \| shared Set \| 102 \| 1.46x \| 3.1 \| 5.1 \| 5.1 \| 5.2 \| 5.2` | - | `20000 \| shared Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| seq` | `1000000 \| Dict \| 82 \| \| 18.2 \| 97.1 \| 97.1 \| 97.2 \| 97.2` | - | `1000000 \| Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| seq` | `1000000 \| shared Dict \| 11 \| 0.13x \| 18.3 \| 29.2 \| 29.4 \| 29.5 \| 29.5` | - | `1000000 \| shared Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| seq` | `1000000 \| Set \| 66 \| \| 18.3 \| 81.6 \| 81.6 \| 81.6 \| 81.6` | - | `1000000 \| Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| seq` | `1000000 \| shared Set \| 3 \| 0.05x \| 18.3 \| 21.6 \| 21.7 \| 21.8 \| 21.8` | - | `1000000 \| shared Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| seq` | `20000 \| Dict \| 88 \| \| 18.3 \| 19.9 \| 19.9 \| 20.0 \| 20.0` | - | `20000 \| Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| seq` | `20000 \| shared Dict \| 96 \| 1.09x \| 18.2 \| 20.0 \| 20.0 \| 20.1 \| 20.1` | - | `20000 \| shared Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| seq` | `20000 \| Set \| 66 \| \| 18.3 \| 19.6 \| 19.6 \| 19.7 \| 19.7` | - | `20000 \| Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| seq` | `20000 \| shared Set \| 75 \| 1.14x \| 18.3 \| 19.8 \| 19.8 \| 19.8 \| 19.8` | - | `20000 \| shared Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| rand` | `1000000 \| Dict \| 82 \| \| 18.4 \| 97.4 \| 97.4 \| 97.4 \| 97.4` | - | `1000000 \| Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| rand` | `1000000 \| shared Dict \| 30 \| 0.37x \| 18.2 \| 47.2 \| 47.7 \| 47.8 \| 47.8` | - | `1000000 \| shared Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| rand` | `1000000 \| Set \| 66 \| \| 18.2 \| 81.5 \| 81.5 \| 81.6 \| 81.6` | - | `1000000 \| Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| rand` | `1000000 \| shared Set \| 21 \| 0.32x \| 18.3 \| 38.7 \| 38.8 \| 38.8 \| 38.8` | - | `1000000 \| shared Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| rand` | `20000 \| Dict \| 88 \| \| 18.3 \| 20.0 \| 20.0 \| 20.0 \| 20.0` | - | `20000 \| Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| rand` | `20000 \| shared Dict \| 123 \| 1.40x \| 18.2 \| 20.6 \| 20.6 \| 20.7 \| 20.7` | - | `20000 \| shared Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| rand` | `20000 \| Set \| 66 \| \| 18.2 \| 19.5 \| 19.5 \| 19.5 \| 19.5` | - | `20000 \| Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| rand` | `20000 \| shared Set \| 100 \| 1.52x \| 18.4 \| 20.3 \| 20.4 \| 20.5 \| 20.5` | - | `20000 \| shared Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| **`## GC effect (shared Dict readers while churn tasks rewrite it)`** | |  |  |  |
| `Phases:` | `` 0 readers alone, 1 readers + churn, 2 readers alone, 3 churn again, 4 readers alone. Read latency is one `d[k]` (ns); `block p99` is the slowest 1% of 1024-read blocks (us), which holds the reader's yields and any reclaim its scheduler runs there. RSS (MiB) is the sampler's last reading in each phase: a limbo that is reclaimed and reused stays flat in phase 3; one that is not climbs again; `-` is a phase the sampler took no sample in (it was stranded behind a task that never yields). yield 0 runs the readers' and churners' loops without a `coop` yield, so their schedulers report no quiescent state while they run. The best trial (lowest RSS at the end). `` | - | `` 0 readers alone, 1 readers + churn, 2 readers alone, 3 churn again, 4 readers alone. Read latency is one `d[k]` (ns); `block p99` is the slowest 1% of 1024-read blocks (us), which holds the reader's yields and any reclaim its scheduler runs there. RSS (MiB) is the sampler's last reading in each phase: a limbo that is reclaimed and reused stays flat in phase 3; one that is not climbs again; `-` is a phase the sampler took no sample in (it was stranded behind a task that never yields). yield 0 runs the readers' and churners' loops without a `coop` yield, so their schedulers report no quiescent state while they run. The best trial (lowest RSS at the end). `` |  |
| **`\| backend \| churn \| yield \| churn Mops/s \| phase \| read Mops/s \| p50 \| p99 \| block p99 (us) \| RSS end (MiB) \|`** | |  |  |  |
| `native \| delins` | `0 \| 5.30 \| 0 \| 60.23 \| 50 \| 70 \| 73 \| 14.7` | - | `0 \| 6.33 \| 0 \| 78.37 \| 42 \| 86 \| 73 \| -` |  |
| `native \| delins` | `0 \| 5.30 \| 1 \| 30.38 \| 122 \| 190 \| 139 \| 18.2` | - | `0 \| 6.33 \| 1 \| 43.06 \| 82 \| 166 \| 139 \| -` |  |
| `native \| delins` | `0 \| 5.30 \| 2 \| 60.98 \| 50 \| 62 \| 73 \| 18.2` | - | `0 \| 6.33 \| 2 \| 79.84 \| 42 \| 86 \| 73 \| -` |  |
| `native \| delins` | `0 \| 5.30 \| 3 \| 30.29 \| 122 \| 190 \| 139 \| 18.3` | - | `0 \| 6.33 \| 3 \| 41.55 \| 82 \| 210 \| 139 \| -` |  |
| `native \| delins` | `0 \| 5.30 \| 4 \| 60.91 \| 50 \| 62 \| 73 \| 18.6` | - | `0 \| 6.33 \| 4 \| 80.57 \| 42 \| 86 \| 73 \| -` |  |
| `native \| delins` | `1 \| 5.27 \| 0 \| 58.82 \| 50 \| 70 \| 90 \| 14.8` | - | `1 \| 6.30 \| 0 \| 79.55 \| 42 \| 86 \| 57 \| -` |  |
| `native \| delins` | `1 \| 5.27 \| 1 \| 30.58 \| 110 \| 190 \| 155 \| 18.5` | - | `1 \| 6.30 \| 1 \| 43.31 \| 82 \| 166 \| 139 \| -` |  |
| `native \| delins` | `1 \| 5.27 \| 2 \| 59.73 \| 50 \| 62 \| 73 \| 18.5` | - | `1 \| 6.30 \| 2 \| 79.20 \| 42 \| 86 \| 57 \| -` |  |
| `native \| delins` | `1 \| 5.27 \| 3 \| 30.10 \| 122 \| 190 \| 155 \| 18.5` | - | `1 \| 6.30 \| 3 \| 45.08 \| 82 \| 166 \| 139 \| -` |  |
| `native \| delins` | `1 \| 5.27 \| 4 \| 59.89 \| 50 \| 62 \| 73 \| 18.5` | - | `1 \| 6.30 \| 4 \| 77.50 \| 42 \| 86 \| 57 \| -` |  |
| `native \| replace` | `0 \| 4.71 \| 0 \| 60.47 \| 50 \| 70 \| 90 \| 14.8` | - | `0 \| 5.66 \| 0 \| 79.84 \| 42 \| 86 \| 73 \| -` |  |
| `native \| replace` | `0 \| 4.71 \| 1 \| 26.88 \| 142 \| 202 \| 172 \| 18.1` | - | `0 \| 5.66 \| 1 \| 42.39 \| 82 \| 210 \| 139 \| -` |  |
| `native \| replace` | `0 \| 4.71 \| 2 \| 60.63 \| 50 \| 62 \| 73 \| 18.1` | - | `0 \| 5.66 \| 2 \| 77.60 \| 42 \| 86 \| 73 \| -` |  |
| `native \| replace` | `0 \| 4.71 \| 3 \| 26.78 \| 142 \| 202 \| 172 \| 18.3` | - | `0 \| 5.66 \| 3 \| 41.26 \| 82 \| 210 \| 139 \| -` |  |
| `native \| replace` | `0 \| 4.71 \| 4 \| 60.85 \| 50 \| 62 \| 73 \| 18.3` | - | `0 \| 5.66 \| 4 \| 79.10 \| 42 \| 86 \| 73 \| -` |  |
| `native \| replace` | `1 \| 4.71 \| 0 \| 59.04 \| 50 \| 70 \| 90 \| 14.7` | - | `1 \| 5.58 \| 0 \| 71.12 \| 42 \| 86 \| 106 \| -` |  |
| `native \| replace` | `1 \| 4.71 \| 1 \| 26.86 \| 130 \| 202 \| 172 \| 18.1` | - | `1 \| 5.58 \| 1 \| 42.08 \| 82 \| 210 \| 139 \| -` |  |
| `native \| replace` | `1 \| 4.71 \| 2 \| 59.92 \| 50 \| 62 \| 73 \| 18.1` | - | `1 \| 5.58 \| 2 \| 78.28 \| 42 \| 86 \| 57 \| -` |  |
| `native \| replace` | `1 \| 4.71 \| 3 \| 26.44 \| 142 \| 202 \| 172 \| 18.1` | - | `1 \| 5.58 \| 3 \| 42.73 \| 82 \| 166 \| 139 \| -` |  |
| `native \| replace` | `1 \| 4.71 \| 4 \| 60.04 \| 50 \| 62 \| 73 \| 18.1` | - | `1 \| 5.58 \| 4 \| 78.57 \| 42 \| 86 \| 57 \| -` |  |
| `vm \| delins` | `0 \| 4.72 \| 0 \| 12.48 \| 110 \| 190 \| 499 \| 29.3` | - | `0 \| 5.13 \| 0 \| 13.82 \| 86 \| 166 \| 368 \| -` |  |
| `vm \| delins` | `0 \| 4.72 \| 1 \| 10.34 \| 190 \| 262 \| 401 \| 32.7` | - | `0 \| 5.13 \| 1 \| 12.03 \| 166 \| 250 \| 385 \| -` |  |
| `vm \| delins` | `0 \| 4.72 \| 2 \| 13.12 \| 110 \| 130 \| 335 \| 32.7` | - | `0 \| 5.13 \| 2 \| 13.89 \| 126 \| 166 \| 352 \| -` |  |
| `vm \| delins` | `0 \| 4.72 \| 3 \| 10.30 \| 190 \| 262 \| 417 \| 32.9` | - | `0 \| 5.13 \| 3 \| 11.98 \| 166 \| 250 \| 385 \| -` |  |
| `vm \| delins` | `0 \| 4.72 \| 4 \| 13.04 \| 110 \| 130 \| 335 \| 33.2` | - | `0 \| 5.13 \| 4 \| 13.92 \| 126 \| 166 \| 352 \| -` |  |
| `vm \| delins` | `1 \| 4.66 \| 0 \| 12.73 \| 110 \| 190 \| 385 \| 29.4` | - | `1 \| 5.05 \| 0 \| 13.70 \| 86 \| 126 \| 352 \| -` |  |
| `vm \| delins` | `1 \| 4.66 \| 1 \| 10.23 \| 190 \| 270 \| 434 \| 45.7` | - | `1 \| 5.05 \| 1 \| 11.85 \| 166 \| 250 \| 385 \| -` |  |
| `vm \| delins` | `1 \| 4.66 \| 2 \| 13.03 \| 110 \| 130 \| 335 \| 45.7` | - | `1 \| 5.05 \| 2 \| 13.72 \| 126 \| 166 \| 352 \| -` |  |
| `vm \| delins` | `1 \| 4.66 \| 3 \| 10.18 \| 190 \| 270 \| 417 \| 45.7` | - | `1 \| 5.05 \| 3 \| 11.87 \| 166 \| 250 \| 385 \| -` |  |
| `vm \| delins` | `1 \| 4.66 \| 4 \| 12.96 \| 110 \| 130 \| 335 \| 45.7` | - | `1 \| 5.05 \| 4 \| 13.65 \| 126 \| 166 \| 352 \| -` |  |
| `vm \| replace` | `0 \| 3.24 \| 0 \| 12.74 \| 110 \| 190 \| 368 \| 29.4` | - | `0 \| 4.02 \| 0 \| 13.90 \| 86 \| 126 \| 335 \| -` |  |
| `vm \| replace` | `0 \| 3.24 \| 1 \| 8.93 \| 222 \| 630 \| 696 \| 33.1` | - | `0 \| 4.02 \| 1 \| 11.62 \| 166 \| 250 \| 385 \| -` |  |
| `vm \| replace` | `0 \| 3.24 \| 2 \| 13.16 \| 110 \| 130 \| 319 \| 33.1` | - | `0 \| 4.02 \| 2 \| 14.10 \| 86 \| 166 \| 335 \| -` |  |
| `vm \| replace` | `0 \| 3.24 \| 3 \| 9.78 \| 210 \| 270 \| 434 \| 33.1` | - | `0 \| 4.02 \| 3 \| 11.66 \| 166 \| 250 \| 385 \| -` |  |
| `vm \| replace` | `0 \| 3.24 \| 4 \| 13.06 \| 110 \| 130 \| 335 \| 33.1` | - | `0 \| 4.02 \| 4 \| 13.86 \| 126 \| 166 \| 352 \| -` |  |
| `vm \| replace` | `1 \| 3.53 \| 0 \| 12.54 \| 110 \| 202 \| 434 \| 29.4` | - | `1 \| 4.27 \| 0 \| 13.85 \| 86 \| 126 \| 319 \| -` |  |
| `vm \| replace` | `1 \| 3.53 \| 1 \| 9.36 \| 210 \| 682 \| 843 \| 32.7` | - | `1 \| 4.27 \| 1 \| 11.49 \| 166 \| 250 \| 385 \| -` |  |
| `vm \| replace` | `1 \| 3.53 \| 2 \| 13.09 \| 110 \| 130 \| 319 \| 32.7` | - | `1 \| 4.27 \| 2 \| 13.90 \| 86 \| 126 \| 335 \| -` |  |
| `vm \| replace` | `1 \| 3.53 \| 3 \| 9.81 \| 210 \| 270 \| 434 \| 32.7` | - | `1 \| 4.27 \| 3 \| 11.40 \| 166 \| 250 \| 401 \| -` |  |
| `vm \| replace` | `1 \| 3.53 \| 4 \| 13.07 \| 110 \| 130 \| 319 \| 32.7` | - | `1 \| 4.27 \| 4 \| 13.92 \| 86 \| 126 \| 335 \| -` |  |
| **`## Transaction blocks (bench_txn.velo)`** | |  |  |  |
| `` W = S tasks. `hot`: every block reads `` | `` 8 of 16 hot keys and increments the other 8; Mblocks/s for the blocks, the owner task running each block on its Dict (one round trip per block) and the batching owner (B=64 blocks per request). `fair` / `long`: one task runs 64-read or 10^4-read blocks among W-1 one-read-one-write ones; Mblocks/s for all of them and the wide task's own µs per block. `` | - | `` 8 of 16 hot keys and increments the other 8; Mblocks/s for the blocks, the owner task running each block on its Dict (one round trip per block) and the batching owner (B=64 blocks per request). `fair` / `long`: one task runs 64-read or 10^4-read blocks among W-1 one-read-one-write ones; Mblocks/s for all of them and the wide task's own µs per block. `` |  |
| **`\| backend \| S \| blocks \| owner \| batch (B=64) \|`** | |  |  |  |
| `native` | `2 \| 1.19 \| 2.78 \| 15.15` | - | `2 \| 1.27 \| 1.42 \| 18.66` |  |
| `native` | `8 \| 1.04 \| 1.76 \| 14.67` | - | `8 \| 0.73 \| 0.90 \| 17.92` |  |
| `native` | `32 \| 0.57 \| 1.51 \| 10.90` | - | `32 \| 0.83 \| 0.43 \| 8.89` |  |
| `vm` | `2 \| 0.65 \| 0.67 \| 1.00` | - | `2 \| 0.73 \| 0.43 \| 1.19` |  |
| `vm` | `8 \| 0.53 \| 0.70 \| 1.03` | - | `8 \| 0.43 \| 0.74 \| 1.22` |  |
| `vm` | `32 \| 0.33 \| 0.61 \| 1.06` | - | `32 \| 0.52 \| 0.16 \| 1.23` |  |
| **`\| backend \| shape \| S \| all blocks \| wide µs/block \|`** | |  |  |  |
| `native \| fair` | `2 \| 3.69 \| 3.1` | - | `2 \| 3.30 \| 3.0` |  |
| `native \| fair` | `8 \| 1.87 \| 9.3` | - | `8 \| 2.17 \| 10.4` |  |
| `native \| fair` | `32 \| 0.90 \| 12.2` | - | `32 \| 2.68 \| 138.1` |  |
| `native \| long` | `2 \| 0.24 \| 71.0` | - | `2 \| 0.28 \| 60.7` |  |
| `native \| long` | `8 \| 0.87 \| 129.8` | - | `8 \| 0.94 \| 119.5` |  |
| `native \| long` | `32 \| 0.73 \| 544.0` | - | `32 \| 1.63 \| 304.0` |  |
| `vm \| fair` | `2 \| 1.74 \| 7.9` | - | `2 \| 2.12 \| 6.3` |  |
| `vm \| fair` | `8 \| 1.23 \| 13.3` | - | `8 \| 1.82 \| 11.9` |  |
| `vm \| fair` | `32 \| 0.99 \| 102.8` | - | `32 \| 1.88 \| 212.7` |  |
| `vm \| long` | `2 \| 0.05 \| 315.5` | - | `2 \| 0.06 \| 290.7` |  |
| `vm \| long` | `8 \| 0.28 \| 395.8` | - | `8 \| 0.31 \| 361.2` |  |
| `vm \| long` | `32 \| 0.60 \| 815.8` | - | `32 \| 0.87 \| 565.0` |  |
| **`## SmallBank (bench_smallbank.velo)`** | |  |  |  |
| `T = S terminals running the OLTP-Bench mix (15% each, SendPayment` | `` 25%) on one `shared Dict[int, int]`, 1000 customers, 90% of the picks on the first 10. Committed transactions per second for each type (k/s, best of the trials) over the phase's wall time, so the columns follow the mix; `rolled back` (first trial) is the share of the issued transactions that rolled back (TransactSavings below zero, SendPayment short of funds). The program checks money conservation, the write-check rule and the balance snapshot exactly and exits 1 on a violation; how often a body re-ran is not visible to a velo program. `` | - | `` 25%) on one `shared Dict[int, int]`, 1000 customers, 90% of the picks on the first 10. Committed transactions per second for each type (k/s, best of the trials) over the phase's wall time, so the columns follow the mix; `rolled back` (first trial) is the share of the issued transactions that rolled back (TransactSavings below zero, SendPayment short of funds). The program checks money conservation, the write-check rule and the balance snapshot exactly and exits 1 on a violation; how often a body re-ran is not visible to a velo program. `` |  |
| **`\| backend \| T \| balance \| deposit checking \| transact savings \| amalgamate \| write check \| send payment \| total \| rolled back \|`** | |  |  |  |
| `native` | `1 \| 540 \| 541 \| 325 \| 541 \| 542 \| 372 \| 2864 \| 21%` | - | `1 \| 446 \| 447 \| 269 \| 447 \| 448 \| 307 \| 2367 \| 21%` |  |
| `native` | `8 \| 369 \| 368 \| 216 \| 367 \| 369 \| 214 \| 1905 \| 22%` | - | `8 \| 281 \| 281 \| 166 \| 280 \| 281 \| 162 \| 1454 \| 22%` |  |
| `native` | `16 \| 270 \| 269 \| 155 \| 268 \| 269 \| 133 \| 1366 \| 24%` | - | `16 \| 273 \| 272 \| 160 \| 272 \| 272 \| 160 \| 1411 \| 22%` |  |
| `vm` | `1 \| 70 \| 70 \| 44 \| 70 \| 71 \| 56 \| 384 \| 19%` | - | `1 \| 74 \| 74 \| 47 \| 74 \| 75 \| 59 \| 406 \| 19%` |  |
| `vm` | `8 \| 249 \| 247 \| 152 \| 250 \| 248 \| 175 \| 1324 \| 20%` | - | `8 \| 218 \| 217 \| 132 \| 220 \| 218 \| 161 \| 1168 \| 20%` |  |
| `vm` | `16 \| 203 \| 207 \| 122 \| 204 \| 207 \| 132 \| 1078 \| 21%` | - | `16 \| 139 \| 141 \| 84 \| 140 \| 141 \| 99 \| 748 \| 20%` |  |

## bench_ptrie_append_off

Source: [Linux](linux/report.md) line 515; [Windows](windows/report.md) line 483; [macOS](macos/report.md) line 507.

- Linux: not run (takes its sizes as arguments; its own gate runs it)
- Windows: not run (takes its sizes as arguments; its own gate runs it)
- macOS: not run (takes its sizes as arguments; its own gate runs it)

## bench_ptrie_append_on

Source: [Linux](linux/report.md) line 517; [Windows](windows/report.md) line 485; [macOS](macos/report.md) line 509.

- Linux: not run (takes its sizes as arguments; its own gate runs it)
- Windows: not run (takes its sizes as arguments; its own gate runs it)
- macOS: not run (takes its sizes as arguments; its own gate runs it)

## How to reproduce

```sh
tools/bench_summary.py docs/reports/0.1.4 --strict
```
