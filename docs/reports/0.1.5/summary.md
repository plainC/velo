<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.5 benchmark summary: Linux, Windows, macOS

Written by `tools/bench_summary.py` from [Linux](linux/report.md), [Windows](windows/report.md), [macOS](macos/report.md). A cell is its platform report's line from the first number on, as printed (whitespace runs collapsed), next to the line's words up to that number; `-` means the platform printed no such line. Nothing is computed, converted or rounded: read a number in its report for its context. Rows pair by text, so a line whose words differ between the platforms (a different sweep size, say) is a row of its own.

UNLIKE RUNS (the platforms differ in how the benches ran; read a small difference as the setup, not the code):

- Bench CPUs: Linux unpinned; Windows unpinned; macOS unpinned (macOS: foreground role, macos_qos)
- Build type: Linux Release; Windows Release (multi-config); macOS Release

## Environment

| Field | Linux | Windows | macOS |
|---|---|---|---|
| Timestamp (UTC) | `2026-12-18T19:57:37Z` | `2026-12-18T19:54:20Z` | `2026-12-19T05:22:57Z` |
| Timestamp (local) | `2026-12-18 21:57:37 +0200` | `2026-12-18 21:54:20 +0200` | `2026-12-19 07:22:57 +0200` |
| Velo version | `0.1.5` | `0.1.5` | `0.1.5` |
| CPU | `AMD Ryzen 9 9950X 16-Core Processor (16 cores / 32 threads)` | `11th Gen Intel(R) Core(TM) i7-11700 @ 2.50GHz (8 cores / 16 threads)` | `Apple M6 (12 cores / 12 threads)` |
| Cache | `L1d 768 KiB (16 instances) / L2 16 MiB (16 instances) / L3 64 MiB (2 instances)` | `L1d 384 KiB (8 instances) / L2 4096 KiB (8 instances) / L3 16384 KiB (1 instance)` | `L1d 128 KiB / L2 20480 KiB / L3 n/a (sysctl reports no L3 cache)` |
| Memory | `30.0 GB` | `31.6 GB` | `16.0 GB` |
| OS | `Ubuntu 26.04.1 LTS (kernel 7.0.0-48-generic)` | `Microsoft Windows 11 Home (build 26300, 10.0.26300)` | `macOS 27.0 (26A425) (kernel 27.0.0)` |
| Compiler | `cc (Ubuntu 15.2.0-16ubuntu1) 15.2.0` | `MSVC 19.52.37029.0` | `Apple clang version 21.0.0 (clang-2100.4.1.1)` |
| libc | `ldd (Ubuntu GLIBC 2.43-2ubuntu2.8) 2.43 (dynamic)` | `Universal CRT (MSVC runtime, dynamic)` | `libSystem (macOS 27.0) (dynamic)` |
| Git hash | `3f46a6901 (clean)` | `3f46a6901 (clean)` | `3f46a6901 (clean)` |
| Git hash (full) | `3f46a69016dc954c1295575ecc1c41a53043b056` | `3f46a69016dc954c1295575ecc1c41a53043b056` | `3f46a69016dc954c1295575ecc1c41a53043b056` |
| Build type | `Release` | `Release (multi-config)` | `Release` |
| VELO_TENSOR_ACCEL | `ON` | `ON` | `ON` |
| VELO_HAVE_CBLAS | `1` | `1` | `1` |
| VELO_EXTERN (FFI) | `ON` | `ON` | `ON` |
| VELO_HAVE_SQLITE3 | `1` | `1` | `1` |
| CPU affinity | `off` | `off` | `off` |
| Load average (1/5/15m) | `1.18 1.31 2.14` | `1.44 (Windows: busy share x 16 threads, one sample; no load average)` | `1.71 1.73 1.74` |
| Native C |  | `cl /O2 /std:c11 (C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` |  |
| Bench CPUs | `unpinned` | `unpinned` | `unpinned (macOS: foreground role, macos_qos)` |

## bench_lang_eval

The language: VM and native C per program, engine phases, process start, daemon mode, HTTP and HTTPS.

Source: [Linux](linux/report.md) line 135; [Windows](windows/report.md) line 73; [macOS](macos/report.md) line 135.

| Row | Linux | Windows | macOS | Notes |
|---|---|---|---|---|
| **`domain.velo backend benchmark: bytecode VM vs native C`** | |  |  |  |
| `bench method:` | `2 (docs/bench-method.md)` | `2 (docs/bench-method.md)` | `2 (docs/bench-method.md)` |  |
| `steady state: >=` | `200 ms per row and backend in 10 batches, 50 ms warm-up; median / min per run, cv = stddev/mean` | `200 ms per row and backend in 10 batches, 50 ms warm-up; median / min per run, cv = stddev/mean` | `200 ms per row and backend in 10 batches, 50 ms warm-up; median / min per run, cv = stddev/mean` |  |
| **`---- engine phases (single core, 64 engine lives after 22896 warm-up) ----`** | |  |  |  |
| (heading as printed) | `---- engine phases (single core, 64 engine lives after 22896 warm-up) ----` | `---- engine phases (single core, 64 engine lives after 277 warm-up) ----` | `---- engine phases (single core, 64 engine lives after 16875 warm-up) ----` |  |
| `boot: scheduler create median` | `0.47 us min 0.42 us` | `137.35 us min 136.20 us` | `1.12 us min 1.08 us` |  |
| `boot: cluster boot + worker attach median` | `0.09 us min 0.08 us` | `0.70 us min 0.60 us` | `0.04 us min 0.04 us` |  |
| `run: queue + run one trivial task median` | `0.14 us min 0.13 us` | `0.80 us min 0.80 us` | `0.04 us min 0.04 us` |  |
| `shutdown: settle + cluster join median` | `0.07 us min 0.06 us` | `0.30 us min 0.30 us` | `0.04 us min 0.00 us` |  |
| `shutdown: scheduler destroy median` | `0.51 us min 0.50 us` | `23.40 us min 19.40 us` | `0.42 us min 0.42 us` |  |
| `boot + shutdown (no run) median` | `1.14 us min 1.07 us` | `161.80 us min 158.30 us` | `1.63 us min 1.58 us` |  |
| **`---- daemon mode: n/a (no daemon on Windows) ----`** | |  |  | not on Linux, macOS |
| **`primitives (each on its own):`** | |  |  | not on Windows |
| `wakeup pipe create + close median` | `0.76 us min 0.75 us` | - | `1.46 us min 1.46 us` | not on Windows |
| `thread spawn + join median` | `13.01 us min 11.84 us` | - | `7.92 us min 4.75 us` | not on Windows |
| `map + first touch + unmap` | `256 KiB median 24.11 us min 23.72 us` | - | `256 KiB median 7.21 us min 6.96 us` | not on Windows |
| **`---- process start (this harness = the VM's process; 10 spawns) ----`** | |  |  | not on Windows |
| `start: exec to main median` | `1411.25 us min 1305.29 us` | - | `2755.04 us min 2690.42 us` | not on Windows |
| `exit: main to the parent's waitpid median` | `110.15 us min 96.17 us` | - | `200.29 us min 192.92 us` | not on Windows |
| **`---- daemon mode (velo --serve; whole requests, 20 each, after 3 discarded) ----`** | |  |  | not on Windows |
| `trivial: velo prog.velo (a process) median` | `1941.3 us min 1859.1 us` | - | `3217.0 us min 3194.3 us` | not on Windows |
| `trivial: velo --attach (a client process) median` | `2052.1 us min 1997.5 us` | - | `3468.8 us min 3433.3 us` | not on Windows |
| `trivial: veloattach (the small client) median` | `710.3 us min 697.3 us` | - | `1279.2 us min 1265.1 us` | not on Windows |
| `trivial: client half, cache warm median` | `494.4 us min 480.6 us` | - | `461.3 us min 449.3 us` | not on Windows |
| `trivial: client half, uncached median` | `772.5 us min 747.8 us` | - | `776.5 us min 638.8 us` | not on Windows |
| `stdlib imports: velo prog.velo (a process) median` | `143085.8 us min 140442.8 us` | - | `100255.6 us min 99904.7 us` | not on Windows |
| `stdlib imports: velo --attach (a client process) median` | `7969.5 us min 7310.7 us` | - | `5617.3 us min 5533.3 us` | not on Windows |
| `stdlib imports: veloattach (the small client) median` | `6766.7 us min 6045.5 us` | - | `3344.8 us min 3269.9 us` | not on Windows |
| `stdlib imports: client half, cache warm median` | `5725.3 us min 5569.8 us` | - | `2439.8 us min 2403.2 us` | not on Windows |
| `stdlib imports: client half, uncached median` | `141581.2 us min 140006.6 us` | - | `98175.1 us min 97448.9 us` | not on Windows |
| **`1. straight-line arithmetic (2000 statements/run, no loop/call)`** | |  |  |  |
| `bytecode VM : median` | `12.42 us/run min 12.40 us/run cv 0.1% (K=2046 x 10) 161076539 stmts/s` | `20.94 us/run min 20.84 us/run cv 2.8% (K=1033 x 10) 95509527 stmts/s` | `8.01 us/run min 7.94 us/run cv 0.5% (K=3141 x 10) 249790206 stmts/s` |  |
| `(first check` | `1956.4 us; best of 7: check 1650.0 us, bytecode compile 630.5 us)` | `4582.1 us; best of 7: check 3770.2 us, bytecode compile 1307.7 us)` | `1538.0 us; best of 7: check 966.9 us, bytecode compile 434.4 us)` |  |
| `native C : median` | `0.00 us/run min 0.00 us/run cv 0.2% (K=10000000 x 10) [K at its cap: the C compiler folded the work away]` | `0.00 us/run min 0.00 us/run cv 0.3% (K=10000000 x 10) [K at its cap: the C compiler folded the work away]` | `0.00 us/run min 0.00 us/run cv 0.1% (K=10000000 x 10) [K at its cap: the C compiler folded the work away]` |  |
| `(process: start` | `329.0 us, exit 63.6 us; compile+link 245 ms, -O2, /usr/bin/cc)` | `6881.5 us, exit 1222.6 us; compile+link 12165 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2557.0 us, exit 230.3 us; compile+link 175 ms, -O2, /usr/bin/cc)` |  |
| **`C speedup : n/a (work folded away)`** | |  |  |  |
| **`2. compute (nested loop L=100 => 10000 iters/run, sq() call each)`** | |  |  |  |
| `bytecode VM : median` | `456.91 us/run min 455.89 us/run cv 0.1% (K=51 x 10) 21886331 iters/s` | `956.83 us/run min 955.26 us/run cv 0.2% (K=34 x 10) 10451216 iters/s` | `366.12 us/run min 363.01 us/run cv 0.8% (K=63 x 10) 27313199 iters/s` |  |
| `(first check` | `231.8 us; best of 7: check 168.2 us, bytecode compile 77.9 us)` | `467.1 us; best of 7: check 340.1 us, bytecode compile 209.3 us)` | `147.1 us; best of 7: check 95.4 us, bytecode compile 62.9 us)` |  |
| `native C : median` | `8.91 us/run min 8.86 us/run cv 0.5% (K=2989 x 10) 1121789739 iters/s` | `16.68 us/run min 16.62 us/run cv 0.3% (K=1263 x 10) 599376415 iters/s` | `6.96 us/run min 6.95 us/run cv 0.4% (K=1519 x 10) 1436828471 iters/s` |  |
| `(process: start` | `249.3 us, exit 55.0 us; compile+link 195 ms, -O2, /usr/bin/cc)` | `7040.0 us, exit 1102.7 us; compile+link 464 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2541.4 us, exit 225.5 us; compile+link 119 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `51.26x vs VM (medians)` | `57.35x vs VM (medians)` | `52.61x vs VM (medians)` |  |
| **`3. run rate (trivial task: return 1) -- per-run floor, one engine life per run`** | |  |  |  |
| `VM floor : median` | `2.73 us/run min 2.71 us/run cv 1.1% (K=8463 x 10)` | `171.48 us/run min 170.66 us/run cv 0.3% (K=137 x 10)` | `3.26 us/run min 3.25 us/run cv 0.5% (K=7338 x 10)` |  |
| `(first check` | `84.2 us; best of 7: check 35.5 us, bytecode compile 33.7 us)` | `140.8 us; best of 7: check 104.2 us, bytecode compile 112.0 us)` | `38.8 us; best of 7: check 21.8 us, bytecode compile 20.6 us)` |  |
| `native floor: median` | `2.17 us/run min 2.16 us/run cv 1.2% (K=12740 x 10)` | `182.26 us/run min 179.52 us/run cv 1.0% (K=144 x 10)` | `2.83 us/run min 2.83 us/run cv 0.2% (K=3454 x 10)` |  |
| `(process: start` | `307.2 us, exit 53.6 us; compile+link 167 ms, -O2, /usr/bin/cc)` | `6781.4 us, exit 1111.2 us; compile+link 431 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2545.6 us, exit 226.4 us; compile+link 113 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `1.26x vs VM (medians)` | `0.94x vs VM (medians)` | `1.15x vs VM (medians)` |  |
| **`4. spawn/join (8 children/run; cooperative, single core)`** | |  |  |  |
| `bytecode VM : median` | `2.96 us/run min 2.95 us/run cv 0.2% (K=9858 x 10) 2703067 completions/s` | `15.85 us/run min 15.05 us/run cv 2.6% (K=700 x 10) 504727 completions/s` | `2.42 us/run min 2.41 us/run cv 0.3% (K=14180 x 10) 3300285 completions/s` |  |
| `(first check` | `121.8 us; best of 7: check 66.6 us, bytecode compile 36.8 us)` | `269.9 us; best of 7: check 172.0 us, bytecode compile 138.5 us)` | `73.8 us; best of 7: check 41.3 us, bytecode compile 27.4 us)` |  |
| `native C : median` | `1.77 us/run min 1.76 us/run cv 2.3% (K=12985 x 10) 4514085 completions/s` | `4.09 us/run min 3.96 us/run cv 4.7% (K=4729 x 10) 1958289 completions/s` | `0.82 us/run min 0.82 us/run cv 1.6% (K=27472 x 10) 9710859 completions/s` |  |
| `(process: start` | `357.2 us, exit 68.0 us; compile+link 266 ms, -O2, /usr/bin/cc)` | `7847.6 us, exit 1555.2 us; compile+link 532 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2501.9 us, exit 225.6 us; compile+link 143 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `1.67x vs VM (medians)` | `3.88x vs VM (medians)` | `2.94x vs VM (medians)` |  |
| **`5. ackermann ack(3,5) (recursion + if)`** | |  |  |  |
| `bytecode VM : median` | `948.85 us/run min 946.73 us/run cv 0.1% (K=25 x 10)` | `2154.97 us/run min 2147.51 us/run cv 0.4% (K=9 x 10)` | `809.97 us/run min 797.78 us/run cv 0.6% (K=28 x 10)` |  |
| `(first check` | `199.9 us; best of 7: check 75.3 us, bytecode compile 43.6 us)` | `288.4 us; best of 7: check 179.9 us, bytecode compile 133.4 us)` | `87.9 us; best of 7: check 38.4 us, bytecode compile 28.6 us)` |  |
| `native C : median` | `42.54 us/run min 42.50 us/run cv 0.4% (K=582 x 10)` | `85.11 us/run min 85.03 us/run cv 0.1% (K=310 x 10)` | `101.46 us/run min 99.67 us/run cv 0.7% (K=152 x 10)` |  |
| `(process: start` | `327.3 us, exit 60.9 us; compile+link 173 ms, -O2, /usr/bin/cc)` | `6439.4 us, exit 1123.4 us; compile+link 432 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2532.3 us, exit 228.5 us; compile+link 115 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `22.31x vs VM (medians)` | `25.32x vs VM (medians)` | `7.98x vs VM (medians)` |  |
| **`6. bubblesort (mutable list, n=120)`** | |  |  |  |
| `bytecode VM : median` | `497.55 us/run min 497.06 us/run cv 0.2% (K=48 x 10)` | `1303.44 us/run min 1293.36 us/run cv 0.5% (K=14 x 10)` | `386.25 us/run min 383.71 us/run cv 0.6% (K=58 x 10)` |  |
| `(first check` | `321.4 us; best of 7: check 67.0 us, bytecode compile 51.6 us)` | `370.5 us; best of 7: check 196.3 us, bytecode compile 170.3 us)` | `109.2 us; best of 7: check 36.5 us, bytecode compile 39.6 us)` |  |
| `native C : median` | `3.28 us/run min 3.22 us/run cv 3.2% (K=6600 x 10)` | `29.61 us/run min 29.53 us/run cv 0.6% (K=676 x 10)` | `8.98 us/run min 8.86 us/run cv 0.6% (K=1209 x 10)` |  |
| `(process: start` | `287.3 us, exit 57.7 us; compile+link 202 ms, -O2, /usr/bin/cc)` | `6786.1 us, exit 1196.0 us; compile+link 512 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2508.7 us, exit 228.8 us; compile+link 117 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `151.74x vs VM (medians)` | `44.02x vs VM (medians)` | `43.03x vs VM (medians)` |  |
| **`7. mandelbrot (float kernel, 48x32)`** | |  |  |  |
| `bytecode VM : median` | `1417.88 us/run min 1416.66 us/run cv 0.1% (K=17 x 10)` | `3126.41 us/run min 3111.66 us/run cv 0.2% (K=7 x 10)` | `1187.66 us/run min 1182.71 us/run cv 0.4% (K=20 x 10)` |  |
| `(first check` | `166.1 us; best of 7: check 69.7 us, bytecode compile 53.1 us)` | `346.6 us; best of 7: check 175.8 us, bytecode compile 174.0 us)` | `105.7 us; best of 7: check 38.5 us, bytecode compile 41.0 us)` |  |
| `native C : median` | `37.91 us/run min 37.65 us/run cv 0.5% (K=602 x 10)` | `71.77 us/run min 71.70 us/run cv 0.1% (K=420 x 10)` | `29.12 us/run min 29.10 us/run cv 0.1% (K=722 x 10)` |  |
| `(process: start` | `362.6 us, exit 73.7 us; compile+link 172 ms, -O2, /usr/bin/cc)` | `7347.6 us, exit 1264.0 us; compile+link 468 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2522.3 us, exit 231.4 us; compile+link 115 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `37.41x vs VM (medians)` | `43.56x vs VM (medians)` | `40.79x vs VM (medians)` |  |
| **`8. n-queens (recursion + list mutation, n=9)`** | |  |  |  |
| `bytecode VM : median` | `12137.47 us/run min 12105.77 us/run cv 0.1% (K=2 x 10)` | `26836.75 us/run min 26778.40 us/run cv 0.4% (K=1 x 10)` | `14552.07 us/run min 14110.58 us/run cv 1.8% (K=2 x 10)` |  |
| `(first check` | `233.2 us; best of 7: check 61.8 us, bytecode compile 50.0 us)` | `383.0 us; best of 7: check 214.9 us, bytecode compile 207.7 us)` | `130.3 us; best of 7: check 43.0 us, bytecode compile 45.7 us)` |  |
| `native C : median` | `563.55 us/run min 561.86 us/run cv 0.3% (K=48 x 10)` | `966.82 us/run min 961.66 us/run cv 0.6% (K=23 x 10)` | `304.10 us/run min 245.82 us/run cv 8.3% (K=50 x 10)` |  |
| `(process: start` | `315.3 us, exit 58.8 us; compile+link 198 ms, -O2, /usr/bin/cc)` | `6027.6 us, exit 1106.8 us; compile+link 464 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2523.2 us, exit 221.2 us; compile+link 119 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `21.54x vs VM (medians)` | `27.76x vs VM (medians)` | `47.85x vs VM (medians)` |  |
| **`9. binary trees (struct alloc, depth 13)`** | |  |  |  |
| `bytecode VM : median` | `1023.95 us/run min 1004.94 us/run cv 1.0% (K=22 x 10)` | `2096.12 us/run min 2075.82 us/run cv 1.6% (K=9 x 10)` | `818.62 us/run min 809.12 us/run cv 0.6% (K=28 x 10)` |  |
| `(first check` | `197.2 us; best of 7: check 68.2 us, bytecode compile 43.5 us)` | `728.8 us; best of 7: check 175.4 us, bytecode compile 149.9 us)` | `87.6 us; best of 7: check 36.0 us, bytecode compile 35.0 us)` |  |
| `native C : median` | `27.66 us/run min 27.57 us/run cv 0.4% (K=883 x 10)` | `89.57 us/run min 89.37 us/run cv 0.2% (K=234 x 10)` | `31.38 us/run min 30.55 us/run cv 3.3% (K=564 x 10)` |  |
| `(process: start` | `339.5 us, exit 57.8 us; compile+link 182 ms, -O2, /usr/bin/cc)` | `7231.1 us, exit 1296.4 us; compile+link 433 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2571.0 us, exit 219.9 us; compile+link 117 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `37.02x vs VM (medians)` | `23.40x vs VM (medians)` | `26.09x vs VM (medians)` |  |
| **`10. comprehensions (list/set/dict comp over range(300))`** | |  |  |  |
| `bytecode VM : median` | `33.40 us/run min 33.38 us/run cv 0.1% (K=765 x 10)` | `64.63 us/run min 64.51 us/run cv 0.7% (K=351 x 10)` | `22.98 us/run min 22.59 us/run cv 0.7% (K=1089 x 10)` |  |
| `(first check` | `135.5 us; best of 7: check 61.3 us, bytecode compile 44.5 us)` | `240.8 us; best of 7: check 163.8 us, bytecode compile 151.1 us)` | `86.0 us; best of 7: check 32.8 us, bytecode compile 33.9 us)` |  |
| `native C : median` | `3.73 us/run min 3.71 us/run cv 0.3% (K=5459 x 10)` | `7.54 us/run min 7.50 us/run cv 0.5% (K=4168 x 10)` | `3.35 us/run min 3.33 us/run cv 0.5% (K=3088 x 10)` |  |
| `(process: start` | `312.1 us, exit 65.7 us; compile+link 267 ms, -O2, /usr/bin/cc)` | `6081.4 us, exit 1140.1 us; compile+link 512 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2493.9 us, exit 222.0 us; compile+link 137 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `8.96x vs VM (medians)` | `8.57x vs VM (medians)` | `6.87x vs VM (medians)` |  |
| **`11. list ops (append/index read+write/len, n=3000)`** | |  |  |  |
| `bytecode VM : median` | `385.89 us/run min 382.40 us/run cv 0.9% (K=57 x 10)` | `833.80 us/run min 831.31 us/run cv 0.2% (K=38 x 10)` | `251.54 us/run min 247.68 us/run cv 0.8% (K=87 x 10)` |  |
| `(first check` | `244.9 us; best of 7: check 63.1 us, bytecode compile 48.1 us)` | `305.0 us; best of 7: check 154.4 us, bytecode compile 147.7 us)` | `97.9 us; best of 7: check 32.4 us, bytecode compile 37.1 us)` |  |
| `native C : median` | `3.28 us/run min 3.27 us/run cv 2.2% (K=6189 x 10)` | `14.76 us/run min 14.73 us/run cv 0.3% (K=2302 x 10)` | `4.64 us/run min 4.64 us/run cv 0.0% (K=2615 x 10)` |  |
| `(process: start` | `396.8 us, exit 75.2 us; compile+link 198 ms, -O2, /usr/bin/cc)` | `6328.4 us, exit 1110.2 us; compile+link 445 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2545.8 us, exit 233.9 us; compile+link 115 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `117.60x vs VM (medians)` | `56.51x vs VM (medians)` | `54.20x vs VM (medians)` |  |
| **`12. dict ops (insert + lookup, n=400, hashed)`** | |  |  |  |
| `bytecode VM : median` | `33.06 us/run min 32.63 us/run cv 0.8% (K=727 x 10)` | `76.66 us/run min 76.54 us/run cv 0.1% (K=302 x 10)` | `27.69 us/run min 27.51 us/run cv 0.6% (K=910 x 10)` |  |
| `(first check` | `235.8 us; best of 7: check 57.0 us, bytecode compile 42.9 us)` | `302.0 us; best of 7: check 143.7 us, bytecode compile 137.8 us)` | `89.7 us; best of 7: check 29.0 us, bytecode compile 29.1 us)` |  |
| `native C : median` | `3.48 us/run min 3.46 us/run cv 0.3% (K=10392 x 10)` | `9.35 us/run min 9.29 us/run cv 0.5% (K=3180 x 10)` | `3.14 us/run min 3.12 us/run cv 0.8% (K=3247 x 10)` |  |
| `(process: start` | `343.7 us, exit 65.1 us; compile+link 245 ms, -O2, /usr/bin/cc)` | `6042.2 us, exit 1101.5 us; compile+link 506 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2529.9 us, exit 232.0 us; compile+link 144 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `9.51x vs VM (medians)` | `8.20x vs VM (medians)` | `8.83x vs VM (medians)` |  |
| **`13. set ops (add + in, n=400, hashed)`** | |  |  |  |
| `bytecode VM : median` | `47.43 us/run min 47.30 us/run cv 0.3% (K=536 x 10)` | `96.41 us/run min 96.26 us/run cv 0.1% (K=242 x 10)` | `33.56 us/run min 33.33 us/run cv 0.6% (K=741 x 10)` |  |
| `(first check` | `167.1 us; best of 7: check 53.6 us, bytecode compile 44.3 us)` | `326.8 us; best of 7: check 151.9 us, bytecode compile 140.5 us)` | `101.9 us; best of 7: check 31.7 us, bytecode compile 34.0 us)` |  |
| `native C : median` | `3.66 us/run min 3.63 us/run cv 1.7% (K=6638 x 10)` | `8.95 us/run min 8.84 us/run cv 0.8% (K=2492 x 10)` | `3.42 us/run min 3.38 us/run cv 0.6% (K=2980 x 10)` |  |
| `(process: start` | `343.9 us, exit 59.7 us; compile+link 243 ms, -O2, /usr/bin/cc)` | `8317.1 us, exit 1184.3 us; compile+link 490 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2532.1 us, exit 223.4 us; compile+link 137 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `12.96x vs VM (medians)` | `10.78x vs VM (medians)` | `9.81x vs VM (medians)` |  |
| **`14. pattern matching (sum dispatch + literal/or/guard, 2000x)`** | |  |  |  |
| `bytecode VM : median` | `463.74 us/run min 452.49 us/run cv 2.8% (K=48 x 10)` | `1031.59 us/run min 984.34 us/run cv 1.6% (K=17 x 10)` | `335.32 us/run min 327.86 us/run cv 1.2% (K=66 x 10)` |  |
| `(first check` | `220.4 us; best of 7: check 74.8 us, bytecode compile 57.4 us)` | `327.3 us; best of 7: check 196.3 us, bytecode compile 188.7 us)` | `114.8 us; best of 7: check 40.1 us, bytecode compile 40.0 us)` |  |
| `native C : median` | `6.28 us/run min 6.27 us/run cv 0.5% (K=5638 x 10)` | `16.95 us/run min 16.46 us/run cv 1.4% (K=1167 x 10)` | `8.35 us/run min 8.07 us/run cv 1.7% (K=1660 x 10)` |  |
| `(process: start` | `354.4 us, exit 68.6 us; compile+link 185 ms, -O2, /usr/bin/cc)` | `7410.3 us, exit 1416.3 us; compile+link 433 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2564.6 us, exit 224.4 us; compile+link 119 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `73.85x vs VM (medians)` | `60.85x vs VM (medians)` | `40.15x vs VM (medians)` |  |
| **`15. channels (producer/consumer, 500 send/recv)`** | |  |  |  |
| `bytecode VM : median` | `35.03 us/run min 34.98 us/run cv 0.1% (K=686 x 10) 14272172 send/recv/s` | `80.50 us/run min 80.25 us/run cv 0.3% (K=291 x 10) 6211021 send/recv/s` | `26.19 us/run min 26.05 us/run cv 0.2% (K=956 x 10) 19094397 send/recv/s` |  |
| `(first check` | `190.6 us; best of 7: check 71.2 us, bytecode compile 53.5 us)` | `314.3 us; best of 7: check 195.9 us, bytecode compile 192.3 us)` | `114.4 us; best of 7: check 40.0 us, bytecode compile 41.5 us)` |  |
| `native C : median` | `7.36 us/run min 7.35 us/run cv 0.1% (K=3584 x 10) 67942431 send/recv/s` | `12.31 us/run min 12.20 us/run cv 1.5% (K=1818 x 10) 40618255 send/recv/s` | `4.16 us/run min 4.13 us/run cv 0.3% (K=3900 x 10) 120192929 send/recv/s` |  |
| `(process: start` | `291.6 us, exit 59.7 us; compile+link 285 ms, -O2, /usr/bin/cc)` | `7989.2 us, exit 1148.9 us; compile+link 495 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2558.7 us, exit 224.3 us; compile+link 144 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `4.76x vs VM (medians)` | `6.54x vs VM (medians)` | `6.29x vs VM (medians)` |  |
| **`16. strings (concat/str/len/startswith/upper, 500x)`** | |  |  |  |
| `bytecode VM : median` | `94.71 us/run min 93.34 us/run cv 0.5% (K=269 x 10)` | `224.43 us/run min 223.40 us/run cv 0.8% (K=106 x 10)` | `66.62 us/run min 65.67 us/run cv 0.7% (K=377 x 10)` |  |
| `(first check` | `183.9 us; best of 7: check 64.5 us, bytecode compile 60.6 us)` | `326.5 us; best of 7: check 154.8 us, bytecode compile 145.8 us)` | `107.1 us; best of 7: check 31.1 us, bytecode compile 35.2 us)` |  |
| `native C : median` | `13.92 us/run min 13.86 us/run cv 0.3% (K=1872 x 10)` | `33.67 us/run min 33.50 us/run cv 0.9% (K=608 x 10)` | `16.37 us/run min 16.16 us/run cv 0.7% (K=554 x 10)` |  |
| `(process: start` | `363.8 us, exit 73.0 us; compile+link 209 ms, -O2, /usr/bin/cc)` | `5923.4 us, exit 1151.8 us; compile+link 439 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2569.9 us, exit 223.8 us; compile+link 126 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `6.80x vs VM (medians)` | `6.67x vs VM (medians)` | `4.07x vs VM (medians)` |  |
| **`17. HTTP server throughput (50 sequential GET / requests)`** | |  |  | not on Windows |
| `bytecode VM : median` | `1465.74 us/run min 1460.65 us/run cv 0.3% (K=26 x 10) 34113 req/s` | - | `4191.43 us/run min 4142.54 us/run cv 1.0% (K=6 x 10) 11929 req/s` | not on Windows |
| `(first check` | `16190.4 us; best of 7: check 14358.1 us, bytecode compile 16445.0 us)` | - | `10543.8 us; best of 7: check 8739.9 us, bytecode compile 12700.2 us)` | not on Windows |
| `native C : median` | `894.45 us/run min 870.87 us/run cv 2.2% (K=32 x 10) 55900 req/s` | - | `3571.33 us/run min 3515.17 us/run cv 2.0% (K=8 x 10) 14000 req/s` | not on Windows |
| `(process: start` | `360.3 us, exit 57.6 us; compile+link 3387 ms, -O2, /usr/bin/cc)` | - | `2509.3 us, exit 229.2 us; compile+link 1659 ms, -O2, /usr/bin/cc)` | not on Windows |
| `C speedup :` | `1.64x vs VM (medians)` | - | `1.17x vs VM (medians)` | not on Windows |
| **`18. HTTPS/TLS round trip (30 fresh handshakes + echo)`** | |  |  | not on Windows |
| `bytecode VM : median` | `17894.50 us/run min 17857.91 us/run cv 0.5% (K=1 x 10) 1676 handshake+roundtrip/s` | - | `18304.08 us/run min 18170.21 us/run cv 0.7% (K=1 x 10) 1639 handshake+roundtrip/s` | not on Windows |
| `(first check` | `642.0 us; best of 7: check 354.7 us, bytecode compile 302.6 us)` | - | `416.5 us; best of 7: check 197.7 us, bytecode compile 195.8 us)` | not on Windows |
| `native C : median` | `17454.59 us/run min 17310.68 us/run cv 2.6% (K=1 x 10) 1719 handshake+roundtrip/s` | - | `21862.88 us/run min 21636.46 us/run cv 0.4% (K=1 x 10) 1372 handshake+roundtrip/s` | not on Windows |
| `(process: start` | `557.8 us, exit 71.2 us; compile+link 526 ms, -O2, /usr/bin/cc)` | - | `2565.5 us, exit 224.3 us; compile+link 239 ms, -O2, /usr/bin/cc)` | not on Windows |
| `C speedup :` | `1.03x vs VM (medians)` | - | `0.84x vs VM (medians)` | not on Windows |
| **`19. text classifier: train (logistic regression, 60 epochs)`** | |  |  |  |
| `bytecode VM : median` | `19155.65 us/run min 19085.67 us/run cv 0.2% (K=1 x 10) 3132 epoch/s` | `54976.70 us/run min 54694.50 us/run cv 0.4% (K=1 x 10) 1091 epoch/s` | `19561.17 us/run min 19374.96 us/run cv 0.7% (K=1 x 10) 3067 epoch/s` |  |
| `(first check` | `83790.7 us; best of 7: check 19618.1 us, bytecode compile 30716.1 us)` | `191707.5 us; best of 7: check 42331.1 us, bytecode compile 67159.0 us)` | `65605.6 us; best of 7: check 11165.2 us, bytecode compile 26493.2 us)` |  |
| `native C : median` | `11279.11 us/run min 11234.39 us/run cv 2.4% (K=2 x 10) 5320 epoch/s` | `20455.15 us/run min 20294.60 us/run cv 0.5% (K=1 x 10) 2933 epoch/s` | `9738.08 us/run min 9711.75 us/run cv 0.4% (K=1 x 10) 6161 epoch/s` |  |
| `(process: start` | `945.7 us, exit 79.5 us; compile+link 1014 ms, -O2, /usr/bin/cc)` | `7005.1 us, exit 1222.1 us; compile+link 1351 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2551.5 us, exit 228.5 us; compile+link 412 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `1.70x vs VM (medians)` | `2.69x vs VM (medians)` | `2.01x vs VM (medians)` |  |
| **`20. text classifier: predict (single-message batches, 500x)`** | |  |  |  |
| `bytecode VM : median` | `21607.91 us/run min 21521.34 us/run cv 0.2% (K=1 x 10) 23140 prediction/s` | `56789.60 us/run min 56526.30 us/run cv 0.5% (K=1 x 10) 8804 prediction/s` | `21382.62 us/run min 21278.33 us/run cv 0.4% (K=1 x 10) 23383 prediction/s` |  |
| `(first check` | `74975.4 us; best of 7: check 18058.0 us, bytecode compile 30285.6 us)` | `185888.2 us; best of 7: check 38605.1 us, bytecode compile 66483.6 us)` | `65301.4 us; best of 7: check 11167.8 us, bytecode compile 26522.5 us)` |  |
| `native C : median` | `12346.62 us/run min 11911.31 us/run cv 2.8% (K=2 x 10) 40497 prediction/s` | `22550.15 us/run min 22455.20 us/run cv 1.0% (K=1 x 10) 22173 prediction/s` | `10375.71 us/run min 10313.42 us/run cv 0.3% (K=1 x 10) 48189 prediction/s` |  |
| `(process: start` | `1472.9 us, exit 82.8 us; compile+link 1027 ms, -O2, /usr/bin/cc)` | `6416.5 us, exit 1223.8 us; compile+link 1362 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2530.7 us, exit 221.3 us; compile+link 416 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `1.75x vs VM (medians)` | `2.52x vs VM (medians)` | `2.06x vs VM (medians)` |  |
| **`21. JSON parse (fixed document, 400x)`** | |  |  |  |
| `bytecode VM : median` | `13789.28 us/run min 13580.07 us/run cv 0.7% (K=2 x 10) 29008 parse/s` | `34427.40 us/run min 34208.80 us/run cv 0.4% (K=1 x 10) 11619 parse/s` | `12261.26 us/run min 12216.96 us/run cv 0.3% (K=2 x 10) 32623 parse/s` |  |
| `(first check` | `4134.5 us; best of 7: check 3122.6 us, bytecode compile 3411.0 us)` | `10859.0 us; best of 7: check 6569.1 us, bytecode compile 7357.9 us)` | `2436.5 us; best of 7: check 1851.0 us, bytecode compile 2776.2 us)` |  |
| `native C : median` | `966.68 us/run min 962.73 us/run cv 0.4% (K=20 x 10) 413786 parse/s` | `1993.48 us/run min 1916.49 us/run cv 2.1% (K=10 x 10) 200654 parse/s` | `699.70 us/run min 693.17 us/run cv 0.8% (K=24 x 10) 571673 parse/s` |  |
| `(process: start` | `345.8 us, exit 63.7 us; compile+link 768 ms, -O2, /usr/bin/cc)` | `6398.4 us, exit 1117.5 us; compile+link 889 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2541.6 us, exit 223.6 us; compile+link 280 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `14.26x vs VM (medians)` | `17.27x vs VM (medians)` | `17.52x vs VM (medians)` |  |
| **`22. tensor matmul 64x64 F32 (pure-C kernel)`** | |  |  |  |
| `bytecode VM : median` | `653.54 us/run min 648.82 us/run cv 0.8% (K=35 x 10)` | `1411.26 us/run min 1398.53 us/run cv 15.3% (K=26 x 10)` | `685.18 us/run min 674.22 us/run cv 0.7% (K=34 x 10)` |  |
| `(first check` | `199.9 us; best of 7: check 71.4 us, bytecode compile 50.8 us)` | `654.1 us; best of 7: check 193.3 us, bytecode compile 168.5 us)` | `113.8 us; best of 7: check 39.9 us, bytecode compile 39.9 us)` |  |
| `native C : median` | `413.32 us/run min 412.60 us/run cv 1.4% (K=72 x 10)` | `391.04 us/run min 389.17 us/run cv 0.5% (K=88 x 10)` | `354.44 us/run min 354.24 us/run cv 0.0% (K=42 x 10)` |  |
| `(process: start` | `258.2 us, exit 53.9 us; compile+link 278 ms, -O2, /usr/bin/cc)` | `6124.6 us, exit 1188.6 us; compile+link 486 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2512.8 us, exit 224.9 us; compile+link 150 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `1.58x vs VM (medians)` | `3.61x vs VM (medians)` | `1.93x vs VM (medians)` |  |
| **`23. tensor matmul 64x64 F32 (CBLAS-accelerated kernel)`** | |  |  |  |
| `bytecode VM : median` | `512.02 us/run min 510.04 us/run cv 0.2% (K=43 x 10)` | `1079.12 us/run min 1076.49 us/run cv 0.5% (K=32 x 10)` | `345.53 us/run min 340.92 us/run cv 1.9% (K=57 x 10)` |  |
| `(first check` | `198.6 us; best of 7: check 72.8 us, bytecode compile 54.3 us)` | `372.9 us; best of 7: check 191.0 us, bytecode compile 172.6 us)` | `117.5 us; best of 7: check 36.0 us, bytecode compile 40.4 us)` |  |
| `native C : median` | `15.09 us/run min 15.08 us/run cv 0.1% (K=1169 x 10)` | `125.17 us/run min 123.21 us/run cv 1.1% (K=158 x 10)` | `13.52 us/run min 13.48 us/run cv 0.3% (K=717 x 10)` |  |
| `(process: start` | `1012.8 us, exit 82.3 us; compile+link 282 ms, -O2, /usr/bin/cc)` | `6650.6 us, exit 1223.2 us; compile+link 487 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2508.2 us, exit 224.1 us; compile+link 148 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `33.93x vs VM (medians)` | `8.62x vs VM (medians)` | `25.55x vs VM (medians)` |  |
| **`24. keyed: Set[K] hand-written __hash__/__eq__ (n=10k)`** | |  |  |  |
| `bytecode VM : median` | `4858.30 us/run min 4841.74 us/run cv 0.2% (K=5 x 10)` | `17695.22 us/run min 17604.80 us/run cv 0.3% (K=2 x 10)` | `5928.06 us/run min 5905.61 us/run cv 0.2% (K=4 x 10)` |  |
| `(first check` | `224.1 us; best of 7: check 75.1 us, bytecode compile 54.5 us)` | `387.8 us; best of 7: check 191.8 us, bytecode compile 184.5 us)` | `128.1 us; best of 7: check 40.0 us, bytecode compile 40.5 us)` |  |
| `native C : median` | `212.07 us/run min 209.29 us/run cv 0.7% (K=103 x 10)` | `533.46 us/run min 512.28 us/run cv 2.7% (K=66 x 10)` | `116.41 us/run min 113.82 us/run cv 5.3% (K=122 x 10)` |  |
| `(process: start` | `321.0 us, exit 65.2 us; compile+link 267 ms, -O2, /usr/bin/cc)` | `5893.6 us, exit 1130.0 us; compile+link 472 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2539.8 us, exit 239.7 us; compile+link 148 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `22.91x vs VM (medians)` | `33.17x vs VM (medians)` | `50.93x vs VM (medians)` |  |
| **`25. keyed: Set[K] @derive[eq, hash] (n=10k)`** | |  |  |  |
| `bytecode VM : median` | `1873.61 us/run min 1814.93 us/run cv 1.8% (K=12 x 10)` | `3350.09 us/run min 3342.15 us/run cv 0.4% (K=6 x 10)` | `1146.71 us/run min 1139.49 us/run cv 0.3% (K=21 x 10)` |  |
| `(first check` | `421.1 us; best of 7: check 90.3 us, bytecode compile 63.1 us)` | `748.4 us; best of 7: check 220.8 us, bytecode compile 214.4 us)` | `224.8 us; best of 7: check 43.0 us, bytecode compile 44.5 us)` |  |
| `native C : median` | `275.79 us/run min 275.33 us/run cv 0.2% (K=84 x 10)` | `661.90 us/run min 653.59 us/run cv 0.7% (K=58 x 10)` | `124.05 us/run min 121.99 us/run cv 2.3% (K=112 x 10)` |  |
| `(process: start` | `300.8 us, exit 60.3 us; compile+link 268 ms, -O2, /usr/bin/cc)` | `6663.1 us, exit 1163.3 us; compile+link 473 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2550.5 us, exit 223.9 us; compile+link 150 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `6.79x vs VM (medians)` | `5.06x vs VM (medians)` | `9.24x vs VM (medians)` |  |
| **`26. keyed: Set[int] baseline (n=10k)`** | |  |  |  |
| `bytecode VM : median` | `1052.21 us/run min 1051.33 us/run cv 0.1% (K=21 x 10)` | `2183.93 us/run min 2172.49 us/run cv 0.3% (K=16 x 10)` | `759.22 us/run min 754.39 us/run cv 0.8% (K=30 x 10)` |  |
| `(first check` | `185.4 us; best of 7: check 56.2 us, bytecode compile 45.0 us)` | `290.0 us; best of 7: check 145.8 us, bytecode compile 138.3 us)` | `101.5 us; best of 7: check 31.7 us, bytecode compile 35.0 us)` |  |
| `native C : median` | `148.30 us/run min 142.03 us/run cv 3.0% (K=136 x 10)` | `407.77 us/run min 406.87 us/run cv 0.1% (K=74 x 10)` | `87.55 us/run min 87.07 us/run cv 0.6% (K=202 x 10)` |  |
| `(process: start` | `324.7 us, exit 67.4 us; compile+link 240 ms, -O2, /usr/bin/cc)` | `6722.4 us, exit 1257.0 us; compile+link 482 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2545.4 us, exit 226.7 us; compile+link 136 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `7.09x vs VM (medians)` | `5.36x vs VM (medians)` | `8.67x vs VM (medians)` |  |
| **`27. keyed: Dict[K, int] hand-written dunders (n=10k)`** | |  |  |  |
| `bytecode VM : median` | `4881.29 us/run min 4875.62 us/run cv 0.1% (K=4 x 10)` | `17305.25 us/run min 17259.10 us/run cv 0.3% (K=2 x 10)` | `5935.92 us/run min 5928.19 us/run cv 0.2% (K=4 x 10)` |  |
| `(first check` | `204.2 us; best of 7: check 85.0 us, bytecode compile 66.7 us)` | `344.1 us; best of 7: check 192.3 us, bytecode compile 179.1 us)` | `118.5 us; best of 7: check 36.7 us, bytecode compile 38.5 us)` |  |
| `native C : median` | `272.80 us/run min 272.23 us/run cv 0.1% (K=86 x 10)` | `595.46 us/run min 587.52 us/run cv 0.7% (K=56 x 10)` | `199.85 us/run min 195.07 us/run cv 5.2% (K=92 x 10)` |  |
| `(process: start` | `305.5 us, exit 58.9 us; compile+link 274 ms, -O2, /usr/bin/cc)` | `6708.9 us, exit 1337.8 us; compile+link 519 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2562.3 us, exit 223.2 us; compile+link 155 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `17.89x vs VM (medians)` | `29.06x vs VM (medians)` | `29.70x vs VM (medians)` |  |
| **`28. keyed: control -- K(i) built, Set[int] keyed by k.x (n=10k)`** | |  |  |  |
| `bytecode VM : median` | `1694.70 us/run min 1685.74 us/run cv 0.5% (K=13 x 10)` | `3264.18 us/run min 3242.93 us/run cv 0.7% (K=6 x 10)` | `1137.06 us/run min 1129.50 us/run cv 0.4% (K=21 x 10)` |  |
| `(first check` | `253.3 us; best of 7: check 84.4 us, bytecode compile 60.1 us)` | `427.7 us; best of 7: check 201.6 us, bytecode compile 214.8 us)` | `129.5 us; best of 7: check 44.9 us, bytecode compile 49.5 us)` |  |
| `native C : median` | `224.78 us/run min 223.78 us/run cv 0.2% (K=110 x 10)` | `529.09 us/run min 524.08 us/run cv 0.8% (K=35 x 10)` | `153.31 us/run min 151.80 us/run cv 2.1% (K=126 x 10)` |  |
| `(process: start` | `337.2 us, exit 61.7 us; compile+link 265 ms, -O2, /usr/bin/cc)` | `7028.3 us, exit 1136.3 us; compile+link 526 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2439.1 us, exit 223.9 us; compile+link 145 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `7.54x vs VM (medians)` | `6.17x vs VM (medians)` | `7.42x vs VM (medians)` |  |
| **`29. parallel for (CPU-bound, 2000 slots x 300-step LCG; single scheduler)`** | |  |  |  |
| `bytecode VM : median` | `13536.44 us/run min 13447.97 us/run cv 1.6% (K=2 x 10) 147749 slots/s` | `28231.35 us/run min 27904.20 us/run cv 0.6% (K=1 x 10) 70843 slots/s` | `10079.90 us/run min 10003.23 us/run cv 0.5% (K=2 x 10) 198415 slots/s` |  |
| `(first check` | `212.4 us; best of 7: check 84.3 us, bytecode compile 70.2 us)` | `402.9 us; best of 7: check 225.7 us, bytecode compile 244.1 us)` | `140.8 us; best of 7: check 49.2 us, bytecode compile 57.8 us)` |  |
| `native C : median` | `1524.87 us/run min 1523.67 us/run cv 0.7% (K=24 x 10) 1311586 slots/s` | `2367.25 us/run min 2360.71 us/run cv 0.2% (K=9 x 10) 844862 slots/s` | `1867.53 us/run min 1867.10 us/run cv 0.1% (K=10 x 10) 1070931 slots/s` |  |
| `(process: start` | `294.5 us, exit 57.9 us; compile+link 305 ms, -O2, /usr/bin/cc)` | `6209.4 us, exit 1208.7 us; compile+link 578 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2569.9 us, exit 244.6 us; compile+link 150 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `8.88x vs VM (medians)` | `11.93x vs VM (medians)` | `5.40x vs VM (medians)` |  |
| **`30. spawn fan-out/join in a Domain (500 CPU-bound children; single scheduler)`** | |  |  |  |
| `bytecode VM : median` | `3741.28 us/run min 3726.20 us/run cv 0.7% (K=6 x 10) 133644 children/s` | `8648.95 us/run min 8208.33 us/run cv 1.8% (K=4 x 10) 57810 children/s` | `2679.46 us/run min 2662.12 us/run cv 0.3% (K=8 x 10) 186605 children/s` |  |
| `(first check` | `196.3 us; best of 7: check 70.8 us, bytecode compile 56.2 us)` | `329.6 us; best of 7: check 179.5 us, bytecode compile 189.6 us)` | `116.6 us; best of 7: check 40.3 us, bytecode compile 44.0 us)` |  |
| `native C : median` | `460.19 us/run min 459.45 us/run cv 1.4% (K=58 x 10) 1086499 children/s` | `761.10 us/run min 756.21 us/run cv 0.8% (K=44 x 10) 656944 children/s` | `508.51 us/run min 508.38 us/run cv 0.1% (K=19 x 10) 983265 children/s` |  |
| `(process: start` | `311.0 us, exit 53.1 us; compile+link 285 ms, -O2, /usr/bin/cc)` | `6441.4 us, exit 1154.8 us; compile+link 533 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2549.0 us, exit 222.6 us; compile+link 146 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `8.13x vs VM (medians)` | `11.36x vs VM (medians)` | `5.27x vs VM (medians)` |  |
| **`31. keyed: Dict[int, int] baseline (n=10k)`** | |  |  |  |
| `bytecode VM : median` | `854.74 us/run min 852.62 us/run cv 0.2% (K=27 x 10)` | `1937.11 us/run min 1929.29 us/run cv 0.3% (K=18 x 10)` | `727.84 us/run min 724.78 us/run cv 0.4% (K=31 x 10)` |  |
| `(first check` | `149.4 us; best of 7: check 55.0 us, bytecode compile 43.0 us)` | `572.3 us; best of 7: check 160.4 us, bytecode compile 173.4 us)` | `94.9 us; best of 7: check 31.0 us, bytecode compile 31.8 us)` |  |
| `native C : median` | `181.72 us/run min 178.54 us/run cv 1.6% (K=113 x 10)` | `439.94 us/run min 438.30 us/run cv 0.2% (K=70 x 10)` | `94.96 us/run min 94.62 us/run cv 0.4% (K=196 x 10)` |  |
| `(process: start` | `299.0 us, exit 58.2 us; compile+link 247 ms, -O2, /usr/bin/cc)` | `6721.5 us, exit 1176.7 us; compile+link 508 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2453.3 us, exit 224.0 us; compile+link 141 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `4.70x vs VM (medians)` | `4.40x vs VM (medians)` | `7.66x vs VM (medians)` |  |
| **`32. hot int loop (2M iterations: (s + i*3) % 1000003)`** | |  |  |  |
| `bytecode VM : median` | `42486.08 us/run min 42351.05 us/run cv 0.2% (K=1 x 10) 47074246 iters/s` | `89656.55 us/run min 89633.60 us/run cv 0.3% (K=1 x 10) 22307350 iters/s` | `33249.69 us/run min 32364.50 us/run cv 1.4% (K=1 x 10) 60150941 iters/s` |  |
| `(first check` | `148.2 us; best of 7: check 46.0 us, bytecode compile 39.3 us)` | `284.7 us; best of 7: check 152.4 us, bytecode compile 125.6 us)` | `76.8 us; best of 7: check 26.8 us, bytecode compile 26.2 us)` |  |
| `native C : median` | `4205.28 us/run min 4202.53 us/run cv 0.2% (K=5 x 10) 475592882 iters/s` | `6073.46 us/run min 6040.95 us/run cv 0.2% (K=4 x 10) 329301449 iters/s` | `5026.93 us/run min 5025.80 us/run cv 0.0% (K=4 x 10) 397856963 iters/s` |  |
| `(process: start` | `302.2 us, exit 52.6 us; compile+link 179 ms, -O2, /usr/bin/cc)` | `5975.5 us, exit 1096.5 us; compile+link 438 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2546.5 us, exit 224.5 us; compile+link 114 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `10.10x vs VM (medians)` | `14.76x vs VM (medians)` | `6.61x vs VM (medians)` |  |
| **`33. hot float loop (2M iterations: recurrence + compare + accumulate)`** | |  |  |  |
| `bytecode VM : median` | `52422.93 us/run min 52384.57 us/run cv 0.1% (K=1 x 10) 38151248 iters/s` | `118554.85 us/run min 118475.00 us/run cv 0.1% (K=1 x 10) 16869829 iters/s` | `44237.17 us/run min 44031.04 us/run cv 0.3% (K=1 x 10) 45210852 iters/s` |  |
| `(first check` | `153.3 us; best of 7: check 54.5 us, bytecode compile 41.6 us)` | `258.3 us; best of 7: check 149.3 us, bytecode compile 133.6 us)` | `93.9 us; best of 7: check 31.7 us, bytecode compile 30.0 us)` |  |
| `native C : median` | `2135.52 us/run min 2105.92 us/run cv 0.6% (K=11 x 10) 936540625 iters/s` | `4135.53 us/run min 4133.18 us/run cv 0.1% (K=5 x 10) 483613950 iters/s` | `4208.26 us/run min 4206.25 us/run cv 0.0% (K=4 x 10) 475256357 iters/s` |  |
| `(process: start` | `277.0 us, exit 51.6 us; compile+link 173 ms, -O2, /usr/bin/cc)` | `6578.7 us, exit 1183.2 us; compile+link 420 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2553.3 us, exit 221.5 us; compile+link 115 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `24.55x vs VM (medians)` | `28.67x vs VM (medians)` | `10.51x vs VM (medians)` |  |
| **`---- size scaling: collections, ns per op (flat = O(1), ~10x per decade = linear) ----`** | |  |  |  |
| **`S1. List[int]: append, index read, index write, iterate, slice`** | |  |  |  |
| `n=1000 VM` | `28.0 ns/op native 1.1 ns/op (25.13x)` | `77.6 ns/op native 23.4 ns/op (3.32x)` | `20.1 ns/op native 2.6 ns/op (7.75x)` |  |
| `n=10000 VM` | `27.8 ns/op native 0.9 ns/op (31.46x)` | `161.0 ns/op native 11.8 ns/op (13.61x)` | `40.6 ns/op native 1.8 ns/op (22.86x)` |  |
| `n=100000 VM` | `29.1 ns/op native 1.1 ns/op (25.91x)` | `79.6 ns/op native 9.1 ns/op (8.78x)` | `38.2 ns/op native 1.5 ns/op (26.04x)` |  |
| `n=1000000 VM` | `28.5 ns/op native 0.7 ns/op (39.07x)` | `67.2 ns/op native 2.5 ns/op (27.09x)` | `24.2 ns/op native 1.3 ns/op (19.32x)` |  |
| **`` S2. Set[int]: add, lookup (`in`) ``** | |  |  |  |
| `n=1000 VM` | `53.2 ns/op native 6.7 ns/op (7.91x)` | `435.1 ns/op native 95.3 ns/op (4.56x)` | `69.0 ns/op native 15.8 ns/op (4.38x)` |  |
| `n=10000 VM` | `57.4 ns/op native 13.5 ns/op (4.26x)` | `164.2 ns/op native 65.0 ns/op (2.53x)` | `80.2 ns/op native 23.8 ns/op (3.37x)` |  |
| `n=100000 VM` | `60.4 ns/op native 20.7 ns/op (2.91x)` | `162.9 ns/op native 42.1 ns/op (3.87x)` | `78.9 ns/op native 33.5 ns/op (2.35x)` |  |
| **`` S3. Dict[int, int]: set, get, `in` ``** | |  |  |  |
| `n=1000 VM` | `33.8 ns/op native 10.3 ns/op (3.26x)` | `304.5 ns/op native 69.4 ns/op (4.39x)` | `49.1 ns/op native 11.8 ns/op (4.16x)` |  |
| `n=10000 VM` | `34.1 ns/op native 10.2 ns/op (3.33x)` | `198.2 ns/op native 45.4 ns/op (4.36x)` | `59.8 ns/op native 15.2 ns/op (3.93x)` |  |
| `n=100000 VM` | `37.7 ns/op native 17.2 ns/op (2.19x)` | `137.0 ns/op native 40.3 ns/op (3.40x)` | `55.1 ns/op native 24.4 ns/op (2.26x)` |  |
| **`` S4. Dict[str, int]: set, get, `in` (key built by str(i)) ``** | |  |  |  |
| `n=1000 VM` | `94.5 ns/op native 26.1 ns/op (3.62x)` | `512.4 ns/op native 122.1 ns/op (4.20x)` | `113.9 ns/op native 69.2 ns/op (1.65x)` |  |
| `n=10000 VM` | `91.8 ns/op native 30.5 ns/op (3.02x)` | `343.1 ns/op native 93.1 ns/op (3.68x)` | `130.8 ns/op native 74.5 ns/op (1.76x)` |  |
| `n=100000 VM` | `94.8 ns/op native 41.2 ns/op (2.30x)` | `321.6 ns/op native 96.4 ns/op (3.34x)` | `109.9 ns/op native 73.5 ns/op (1.50x)` |  |
| **`S5. str: concat in a loop, split, join`** | |  |  |  |
| `n=1000 VM` | `29.7 ns/op native 5.8 ns/op (5.09x)` | `250.2 ns/op native 65.6 ns/op (3.81x)` | `28.9 ns/op native 13.2 ns/op (2.19x)` |  |
| `n=10000 VM` | `32.3 ns/op native 5.4 ns/op (6.00x)` | `79.3 ns/op native 37.3 ns/op (2.13x)` | `43.5 ns/op native 12.2 ns/op (3.57x)` |  |
| `n=100000 VM` | `31.5 ns/op native 7.1 ns/op (4.43x)` | `79.1 ns/op native 20.2 ns/op (3.91x)` | `39.5 ns/op native 12.6 ns/op (3.13x)` |  |
| **`34. JSON encode via to_json() + serialize (order, 400x)`** | |  |  |  |
| `bytecode VM : median` | `21130.99 us/run min 21080.26 us/run cv 0.8% (K=1 x 10) 18930 encode/s` | `54410.35 us/run min 54129.20 us/run cv 0.3% (K=1 x 10) 7352 encode/s` | `16936.28 us/run min 16851.21 us/run cv 0.4% (K=2 x 10) 23618 encode/s` |  |
| `(first check` | `5327.4 us; best of 7: check 3990.8 us, bytecode compile 3979.9 us)` | `11049.6 us; best of 7: check 8316.9 us, bytecode compile 8622.6 us)` | `6131.1 us; best of 7: check 2333.8 us, bytecode compile 3263.9 us)` |  |
| `native C : median` | `3842.34 us/run min 3816.95 us/run cv 0.5% (K=6 x 10) 104103 encode/s` | `9638.62 us/run min 9428.30 us/run cv 1.6% (K=2 x 10) 41500 encode/s` | `2623.87 us/run min 2582.33 us/run cv 1.0% (K=6 x 10) 152447 encode/s` |  |
| `(process: start` | `341.6 us, exit 67.4 us; compile+link 1283 ms, -O2, /usr/bin/cc)` | `5994.3 us, exit 1228.5 us; compile+link 1085 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2519.6 us, exit 229.3 us; compile+link 450 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `5.50x vs VM (medians)` | `5.65x vs VM (medians)` | `6.45x vs VM (medians)` |  |
| **`35. JSON encode via json.encode, the writer path (order, 400x)`** | |  |  |  |
| `bytecode VM : median` | `9256.87 us/run min 9024.28 us/run cv 1.5% (K=4 x 10) 43211 encode/s` | `22112.95 us/run min 21946.60 us/run cv 0.5% (K=1 x 10) 18089 encode/s` | `6591.96 us/run min 6570.15 us/run cv 0.2% (K=3 x 10) 60680 encode/s` |  |
| `(first check` | `5873.5 us; best of 7: check 4197.9 us, bytecode compile 4094.7 us)` | `11778.3 us; best of 7: check 8217.3 us, bytecode compile 8555.3 us)` | `3711.5 us; best of 7: check 2317.6 us, bytecode compile 3060.2 us)` |  |
| `native C : median` | `2275.74 us/run min 2267.46 us/run cv 0.2% (K=10 x 10) 175767 encode/s` | `5735.73 us/run min 5678.73 us/run cv 0.4% (K=4 x 10) 69738 encode/s` | `1594.59 us/run min 1569.96 us/run cv 1.0% (K=7 x 10) 250849 encode/s` |  |
| `(process: start` | `280.7 us, exit 54.3 us; compile+link 1079 ms, -O2, /usr/bin/cc)` | `6839.4 us, exit 1200.6 us; compile+link 1046 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2550.2 us, exit 228.2 us; compile+link 404 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `4.07x vs VM (medians)` | `3.86x vs VM (medians)` | `4.13x vs VM (medians)` |  |
| **`36. HTML build + render (10k-row table)`** | |  |  |  |
| `bytecode VM : median` | `108212.90 us/run min 107583.47 us/run cv 2.0% (K=1 x 10) 92410 rows/s` | `290204.85 us/run min 289339.00 us/run cv 0.3% (K=1 x 10) 34458 rows/s` | `92389.94 us/run min 91441.00 us/run cv 0.5% (K=1 x 10) 108237 rows/s` |  |
| `(first check` | `5348.3 us; best of 7: check 4395.2 us, bytecode compile 4932.8 us)` | `12970.9 us; best of 7: check 8980.3 us, bytecode compile 10155.7 us)` | `3441.1 us; best of 7: check 2540.7 us, bytecode compile 3763.9 us)` |  |
| `native C : median` | `12405.79 us/run min 12348.90 us/run cv 0.3% (K=2 x 10) 806076 rows/s` | `29984.05 us/run min 29423.30 us/run cv 1.2% (K=1 x 10) 333511 rows/s` | `10374.90 us/run min 10366.62 us/run cv 0.1% (K=1 x 10) 963865 rows/s` |  |
| `(process: start` | `282.1 us, exit 48.4 us; compile+link 886 ms, -O2, /usr/bin/cc)` | `6178.1 us, exit 1123.2 us; compile+link 955 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2556.9 us, exit 224.3 us; compile+link 323 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `8.72x vs VM (medians)` | `9.68x vs VM (medians)` | `8.91x vs VM (medians)` |  |
| **`37. HTML 2000 cards, builder chain`** | |  |  |  |
| `bytecode VM : median` | `44622.30 us/run min 44424.47 us/run cv 0.2% (K=1 x 10) 44821 cards/s` | `118866.45 us/run min 118302.30 us/run cv 0.4% (K=1 x 10) 16826 cards/s` | `37957.98 us/run min 37690.46 us/run cv 0.6% (K=1 x 10) 52690 cards/s` |  |
| `(first check` | `5413.8 us; best of 7: check 4636.2 us, bytecode compile 4957.8 us)` | `15037.8 us; best of 7: check 8975.6 us, bytecode compile 10332.4 us)` | `3477.6 us; best of 7: check 2655.1 us, bytecode compile 4108.8 us)` |  |
| `native C : median` | `4168.33 us/run min 4120.83 us/run cv 0.5% (K=5 x 10) 479809 cards/s` | `10659.55 us/run min 10338.70 us/run cv 1.3% (K=2 x 10) 187625 cards/s` | `3701.51 us/run min 3685.04 us/run cv 0.2% (K=4 x 10) 540320 cards/s` |  |
| `(process: start` | `381.8 us, exit 62.5 us; compile+link 880 ms, -O2, /usr/bin/cc)` | `6710.7 us, exit 1137.5 us; compile+link 926 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2536.7 us, exit 221.2 us; compile+link 321 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `10.71x vs VM (medians)` | `11.15x vs VM (medians)` | `10.25x vs VM (medians)` |  |
| **`38. HTML 2000 cards, @template`** | |  |  |  |
| `bytecode VM : median` | `47427.15 us/run min 47266.53 us/run cv 0.2% (K=1 x 10) 42170 cards/s` | `127368.45 us/run min 126496.60 us/run cv 0.8% (K=1 x 10) 15702 cards/s` | `40396.19 us/run min 40312.33 us/run cv 0.3% (K=1 x 10) 49510 cards/s` |  |
| `(first check` | `30334.2 us; best of 7: check 9704.1 us, bytecode compile 17197.5 us)` | `65774.8 us; best of 7: check 18041.5 us, bytecode compile 34154.2 us)` | `21264.4 us; best of 7: check 5625.8 us, bytecode compile 13828.4 us)` |  |
| `native C : median` | `4407.84 us/run min 4371.68 us/run cv 0.8% (K=8 x 10) 453737 cards/s` | `11334.08 us/run min 11154.10 us/run cv 1.3% (K=2 x 10) 176459 cards/s` | `3847.44 us/run min 3836.06 us/run cv 0.2% (K=4 x 10) 519827 cards/s` |  |
| `(process: start` | `359.9 us, exit 72.2 us; compile+link 886 ms, -O2, /usr/bin/cc)` | `6058.7 us, exit 1197.5 us; compile+link 942 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2524.1 us, exit 219.8 us; compile+link 326 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `10.76x vs VM (medians)` | `11.24x vs VM (medians)` | `10.50x vs VM (medians)` |  |
| **`39. hash fast: Dict[int, int] (row 31, n=10k)`** | |  |  |  |
| `bytecode VM : median` | `841.64 us/run min 837.13 us/run cv 1.9% (K=25 x 10)` | `1961.17 us/run min 1957.31 us/run cv 0.2% (K=9 x 10)` | `726.03 us/run min 721.45 us/run cv 0.6% (K=31 x 10)` |  |
| `(first check` | `173.6 us; best of 7: check 68.9 us, bytecode compile 55.3 us)` | `301.1 us; best of 7: check 156.9 us, bytecode compile 152.1 us)` | `95.1 us; best of 7: check 30.9 us, bytecode compile 35.0 us)` |  |
| `native C : median` | `171.93 us/run min 167.11 us/run cv 2.5% (K=121 x 10)` | `443.47 us/run min 439.09 us/run cv 20.1% (K=48 x 10)` | `94.06 us/run min 92.97 us/run cv 0.5% (K=206 x 10)` |  |
| `(process: start` | `302.5 us, exit 57.4 us; compile+link 235 ms, -O2, /usr/bin/cc)` | `5258.4 us, exit 1460.5 us; compile+link 528 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2567.2 us, exit 227.7 us; compile+link 140 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `4.90x vs VM (medians)` | `4.42x vs VM (medians)` | `7.72x vs VM (medians)` |  |
| **`39. hash fast: Dict[K, int] hand __hash__ (row 27, n=10k)`** | |  |  |  |
| `bytecode VM : median` | `4617.79 us/run min 4603.46 us/run cv 0.4% (K=5 x 10)` | `18856.15 us/run min 18808.80 us/run cv 0.4% (K=1 x 10)` | `5776.29 us/run min 5746.16 us/run cv 0.4% (K=4 x 10)` |  |
| `(first check` | `190.2 us; best of 7: check 72.4 us, bytecode compile 56.6 us)` | `647.5 us; best of 7: check 192.3 us, bytecode compile 184.0 us)` | `114.5 us; best of 7: check 36.5 us, bytecode compile 44.9 us)` |  |
| `native C : median` | `177.18 us/run min 175.31 us/run cv 1.2% (K=141 x 10)` | `319.90 us/run min 315.13 us/run cv 0.7% (K=108 x 10)` | `104.91 us/run min 103.49 us/run cv 0.6% (K=200 x 10)` |  |
| `(process: start` | `397.9 us, exit 77.5 us; compile+link 280 ms, -O2, /usr/bin/cc)` | `5114.9 us, exit 1313.8 us; compile+link 518 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2506.6 us, exit 227.9 us; compile+link 155 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `26.06x vs VM (medians)` | `58.94x vs VM (medians)` | `55.06x vs VM (medians)` |  |
| **`39. hash fast: Dict[str, int] (row S4, n=10k)`** | |  |  |  |
| `bytecode VM : median` | `2546.99 us/run min 2540.54 us/run cv 0.4% (K=9 x 10)` | `6623.95 us/run min 6578.95 us/run cv 0.8% (K=4 x 10)` | `2020.48 us/run min 1998.77 us/run cv 0.5% (K=12 x 10)` |  |
| `(first check` | `171.6 us; best of 7: check 67.6 us, bytecode compile 58.2 us)` | `339.9 us; best of 7: check 199.2 us, bytecode compile 178.7 us)` | `106.6 us; best of 7: check 36.8 us, bytecode compile 48.8 us)` |  |
| `native C : median` | `702.58 us/run min 697.30 us/run cv 0.3% (K=38 x 10)` | `1650.72 us/run min 1631.57 us/run cv 0.7% (K=11 x 10)` | `775.39 us/run min 763.16 us/run cv 0.7% (K=22 x 10)` |  |
| `(process: start` | `324.7 us, exit 63.2 us; compile+link 301 ms, -O2, /usr/bin/cc)` | `5611.5 us, exit 1730.1 us; compile+link 513 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2481.0 us, exit 223.6 us; compile+link 148 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `3.63x vs VM (medians)` | `4.01x vs VM (medians)` | `2.61x vs VM (medians)` |  |
| **`40. hash process: Dict[int, int] (row 31, n=10k)`** | |  |  |  |
| `bytecode VM : median` | `851.78 us/run min 849.80 us/run cv 0.2% (K=26 x 10)` | `1949.99 us/run min 1947.54 us/run cv 0.1% (K=9 x 10)` | `741.85 us/run min 736.04 us/run cv 0.5% (K=31 x 10)` |  |
| `(first check` | `169.5 us; best of 7: check 54.6 us, bytecode compile 46.3 us)` | `350.0 us; best of 7: check 152.8 us, bytecode compile 153.0 us)` | `91.0 us; best of 7: check 30.8 us, bytecode compile 32.6 us)` |  |
| `native C : median` | `177.38 us/run min 175.21 us/run cv 2.8% (K=119 x 10)` | `438.54 us/run min 436.63 us/run cv 0.3% (K=74 x 10)` | `94.73 us/run min 93.45 us/run cv 0.8% (K=210 x 10)` |  |
| `(process: start` | `341.8 us, exit 63.1 us; compile+link 239 ms, -O2, /usr/bin/cc)` | `5854.1 us, exit 1133.7 us; compile+link 504 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2466.9 us, exit 226.0 us; compile+link 141 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `4.80x vs VM (medians)` | `4.45x vs VM (medians)` | `7.83x vs VM (medians)` |  |
| **`40. hash process: Dict[K, int] hand __hash__ (row 27, n=10k)`** | |  |  |  |
| `bytecode VM : median` | `4861.67 us/run min 4846.81 us/run cv 0.7% (K=4 x 10)` | `17155.50 us/run min 17088.85 us/run cv 0.5% (K=2 x 10)` | `5924.14 us/run min 5908.84 us/run cv 0.4% (K=4 x 10)` |  |
| `(first check` | `212.2 us; best of 7: check 71.4 us, bytecode compile 54.5 us)` | `354.8 us; best of 7: check 180.2 us, bytecode compile 180.0 us)` | `115.6 us; best of 7: check 38.4 us, bytecode compile 38.8 us)` |  |
| `native C : median` | `278.76 us/run min 277.45 us/run cv 1.5% (K=82 x 10)` | `589.23 us/run min 585.67 us/run cv 0.4% (K=56 x 10)` | `201.88 us/run min 197.20 us/run cv 1.7% (K=104 x 10)` |  |
| `(process: start` | `312.6 us, exit 62.6 us; compile+link 283 ms, -O2, /usr/bin/cc)` | `6184.3 us, exit 1155.3 us; compile+link 493 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2535.7 us, exit 228.3 us; compile+link 154 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `17.44x vs VM (medians)` | `29.12x vs VM (medians)` | `29.34x vs VM (medians)` |  |
| **`40. hash process: Dict[str, int] (row S4, n=10k)`** | |  |  |  |
| `bytecode VM : median` | `2734.98 us/run min 2725.95 us/run cv 0.2% (K=8 x 10)` | `7043.66 us/run min 7010.52 us/run cv 0.6% (K=4 x 10)` | `2220.34 us/run min 2200.02 us/run cv 0.4% (K=10 x 10)` |  |
| `(first check` | `227.3 us; best of 7: check 69.7 us, bytecode compile 65.6 us)` | `344.7 us; best of 7: check 175.2 us, bytecode compile 187.4 us)` | `106.8 us; best of 7: check 36.7 us, bytecode compile 49.5 us)` |  |
| `native C : median` | `833.43 us/run min 831.42 us/run cv 0.1% (K=34 x 10)` | `1947.52 us/run min 1940.43 us/run cv 0.8% (K=10 x 10)` | `969.77 us/run min 964.50 us/run cv 0.4% (K=18 x 10)` |  |
| `(process: start` | `266.0 us, exit 51.6 us; compile+link 307 ms, -O2, /usr/bin/cc)` | `7094.2 us, exit 1343.6 us; compile+link 483 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2477.2 us, exit 222.7 us; compile+link 147 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `3.28x vs VM (medians)` | `3.62x vs VM (medians)` | `2.29x vs VM (medians)` |  |
| **`41. hash container: Dict[int, int] (row 31, n=10k)`** | |  |  |  |
| `bytecode VM : median` | `1070.99 us/run min 1066.47 us/run cv 2.6% (K=21 x 10)` | `2427.72 us/run min 2421.94 us/run cv 0.2% (K=14 x 10)` | `952.63 us/run min 943.91 us/run cv 0.6% (K=25 x 10)` |  |
| `(first check` | `232.0 us; best of 7: check 65.4 us, bytecode compile 58.0 us)` | `262.8 us; best of 7: check 145.1 us, bytecode compile 150.5 us)` | `91.7 us; best of 7: check 31.5 us, bytecode compile 32.9 us)` |  |
| `native C : median` | `499.64 us/run min 498.70 us/run cv 0.2% (K=48 x 10)` | `887.28 us/run min 869.36 us/run cv 1.6% (K=36 x 10)` | `486.61 us/run min 485.46 us/run cv 0.1% (K=34 x 10)` |  |
| `(process: start` | `304.8 us, exit 62.3 us; compile+link 244 ms, -O2, /usr/bin/cc)` | `5946.2 us, exit 1143.0 us; compile+link 482 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2561.4 us, exit 225.6 us; compile+link 142 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `2.14x vs VM (medians)` | `2.74x vs VM (medians)` | `1.96x vs VM (medians)` |  |
| **`41. hash container: Dict[K, int] hand __hash__ (row 27, n=10k)`** | |  |  |  |
| `bytecode VM : median` | `5146.32 us/run min 5141.11 us/run cv 0.1% (K=4 x 10)` | `18518.90 us/run min 18468.00 us/run cv 0.4% (K=2 x 10)` | `6156.71 us/run min 6130.26 us/run cv 1.5% (K=6 x 10)` |  |
| `(first check` | `255.9 us; best of 7: check 71.4 us, bytecode compile 54.1 us)` | `337.6 us; best of 7: check 199.7 us, bytecode compile 183.2 us)` | `115.1 us; best of 7: check 37.3 us, bytecode compile 38.8 us)` |  |
| `native C : median` | `552.95 us/run min 552.45 us/run cv 0.1% (K=43 x 10)` | `1037.60 us/run min 1024.69 us/run cv 1.0% (K=19 x 10)` | `553.03 us/run min 552.33 us/run cv 0.1% (K=28 x 10)` |  |
| `(process: start` | `361.6 us, exit 75.5 us; compile+link 290 ms, -O2, /usr/bin/cc)` | `6524.9 us, exit 1314.8 us; compile+link 511 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2540.6 us, exit 229.6 us; compile+link 154 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `9.31x vs VM (medians)` | `17.85x vs VM (medians)` | `11.13x vs VM (medians)` |  |
| **`41. hash container: Dict[str, int] (row S4, n=10k)`** | |  |  |  |
| `bytecode VM : median` | `2980.52 us/run min 2971.33 us/run cv 0.4% (K=7 x 10)` | `7608.84 us/run min 7587.05 us/run cv 0.4% (K=4 x 10)` | `2491.77 us/run min 2457.52 us/run cv 0.8% (K=9 x 10)` |  |
| `(first check` | `209.3 us; best of 7: check 65.6 us, bytecode compile 60.3 us)` | `437.9 us; best of 7: check 181.5 us, bytecode compile 186.2 us)` | `107.8 us; best of 7: check 37.2 us, bytecode compile 49.8 us)` |  |
| `native C : median` | `1068.13 us/run min 1066.91 us/run cv 0.4% (K=32 x 10)` | `2402.57 us/run min 2367.31 us/run cv 0.8% (K=16 x 10)` | `1196.25 us/run min 1189.10 us/run cv 0.4% (K=14 x 10)` |  |
| `(process: start` | `251.2 us, exit 50.5 us; compile+link 297 ms, -O2, /usr/bin/cc)` | `5847.9 us, exit 1153.7 us; compile+link 495 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2568.0 us, exit 234.8 us; compile+link 148 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `2.79x vs VM (medians)` | `3.17x vs VM (medians)` | `2.08x vs VM (medians)` |  |
| **`42. TOML parse (10 KB settings file, 20x)`** | |  |  |  |
| `bytecode VM : median` | `117815.88 us/run min 116802.52 us/run cv 1.2% (K=1 x 10) 170 parse/s` | `286731.20 us/run min 286025.60 us/run cv 0.1% (K=1 x 10) 70 parse/s` | `88013.54 us/run min 87890.79 us/run cv 0.1% (K=1 x 10) 227 parse/s` |  |
| `(first check` | `34680.2 us; best of 7: check 34207.0 us, bytecode compile 17018.7 us)` | `77490.0 us; best of 7: check 70654.7 us, bytecode compile 34489.7 us)` | `24278.8 us; best of 7: check 21572.2 us, bytecode compile 13204.5 us)` |  |
| `native C : median` | `5747.65 us/run min 5730.31 us/run cv 0.2% (K=4 x 10) 3480 parse/s` | `18342.00 us/run min 17736.30 us/run cv 1.8% (K=1 x 10) 1090 parse/s` | `4888.03 us/run min 4846.93 us/run cv 0.5% (K=4 x 10) 4092 parse/s` |  |
| `(process: start` | `404.6 us, exit 69.7 us; compile+link 1975 ms, -O2, /usr/bin/cc)` | `6105.9 us, exit 1110.5 us; compile+link 2909 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2542.0 us, exit 231.0 us; compile+link 680 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `20.50x vs VM (medians)` | `15.63x vs VM (medians)` | `18.01x vs VM (medians)` |  |
| **`43. SVG build + render (10k rects)`** | |  |  |  |
| `bytecode VM : median` | `272136.22 us/run min 269838.21 us/run cv 0.4% (K=1 x 10) 36746 rects/s` | `691853.15 us/run min 687418.80 us/run cv 0.3% (K=1 x 10) 14454 rects/s` | `214818.40 us/run min 214586.71 us/run cv 0.1% (K=1 x 10) 46551 rects/s` |  |
| `(first check` | `37776.2 us; best of 7: check 37032.5 us, bytecode compile 45512.6 us)` | `89193.1 us; best of 7: check 78488.8 us, bytecode compile 98510.9 us)` | `25532.3 us; best of 7: check 22770.5 us, bytecode compile 35720.7 us)` |  |
| `native C : median` | `23403.82 us/run min 23324.62 us/run cv 0.3% (K=1 x 10) 427281 rects/s` | `67080.15 us/run min 66550.70 us/run cv 0.9% (K=1 x 10) 149075 rects/s` | `20162.65 us/run min 20072.12 us/run cv 0.5% (K=1 x 10) 495967 rects/s` |  |
| `(process: start` | `430.3 us, exit 72.1 us; compile+link 2764 ms, -O2, /usr/bin/cc)` | `6379.2 us, exit 1133.7 us; compile+link 2444 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2499.6 us, exit 223.1 us; compile+link 883 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `11.63x vs VM (medians)` | `10.31x vs VM (medians)` | `10.65x vs VM (medians)` |  |
| **`44. zlib round trip (1 MB, levels 6 and 1, streamed inflate)`** | |  |  |  |
| `bytecode VM : median` | `18224.39 us/run min 18184.13 us/run cv 0.2% (K=2 x 10)` | `37131.80 us/run min 36911.50 us/run cv 0.3% (K=1 x 10)` | `14128.85 us/run min 14011.62 us/run cv 1.1% (K=2 x 10)` |  |
| `(first check` | `1029.3 us; best of 7: check 784.6 us, bytecode compile 614.9 us)` | `7348.2 us; best of 7: check 1607.8 us, bytecode compile 1476.7 us)` | `718.3 us; best of 7: check 394.7 us, bytecode compile 437.7 us)` |  |
| `native C : median` | `13105.02 us/run min 13049.40 us/run cv 0.6% (K=2 x 10)` | `26500.35 us/run min 26092.50 us/run cv 0.8% (K=1 x 10)` | `11056.44 us/run min 10886.04 us/run cv 0.9% (K=1 x 10)` |  |
| `(process: start` | `308.9 us, exit 60.9 us; compile+link 442 ms, -O2, /usr/bin/cc)` | `6528.8 us, exit 1123.5 us; compile+link 631 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2549.7 us, exit 239.2 us; compile+link 176 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `1.39x vs VM (medians)` | `1.40x vs VM (medians)` | `1.28x vs VM (medians)` |  |
| **`45. XML parse + walk, then reader events (510 KB)`** | |  |  |  |
| `bytecode VM : median` | `282736.88 us/run min 281579.40 us/run cv 1.1% (K=1 x 10)` | `724666.45 us/run min 723651.10 us/run cv 0.2% (K=1 x 10)` | `243755.67 us/run min 241294.46 us/run cv 0.6% (K=1 x 10)` |  |
| `(first check` | `20447.3 us; best of 7: check 18586.1 us, bytecode compile 20564.1 us)` | `45009.9 us; best of 7: check 37633.4 us, bytecode compile 41588.5 us)` | `12624.8 us; best of 7: check 10899.2 us, bytecode compile 16883.2 us)` |  |
| `native C : median` | `51826.23 us/run min 51298.89 us/run cv 0.5% (K=1 x 10)` | `106182.45 us/run min 105604.70 us/run cv 0.6% (K=1 x 10)` | `60484.65 us/run min 60403.42 us/run cv 0.9% (K=1 x 10)` |  |
| `(process: start` | `375.9 us, exit 81.8 us; compile+link 2036 ms, -O2, /usr/bin/cc)` | `5728.3 us, exit 1094.8 us; compile+link 2086 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2481.3 us, exit 227.8 us; compile+link 673 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `5.46x vs VM (medians)` | `6.82x vs VM (medians)` | `4.03x vs VM (medians)` |  |
| **`46. auto-parallel comprehension (square wave, 2000 x 100 harmonics; single scheduler)`** | |  |  |  |
| `bytecode VM : median` | `22965.60 us/run min 22944.59 us/run cv 0.1% (K=1 x 10) 87087 elements/s` | `38551.05 us/run min 38238.80 us/run cv 0.4% (K=1 x 10) 51879 elements/s` | `12897.70 us/run min 12805.00 us/run cv 0.5% (K=2 x 10) 155066 elements/s` |  |
| `(first check` | `577.5 us; best of 7: check 156.4 us, bytecode compile 112.8 us)` | `2268.4 us; best of 7: check 620.7 us, bytecode compile 782.8 us)` | `365.3 us; best of 7: check 86.4 us, bytecode compile 83.2 us)` |  |
| `native C : median` | `1451.96 us/run min 1451.39 us/run cv 0.4% (K=26 x 10) 1377450 elements/s` | `1637.61 us/run min 1635.05 us/run cv 0.1% (K=12 x 10) 1221290 elements/s` | `493.02 us/run min 490.20 us/run cv 0.5% (K=36 x 10) 4056628 elements/s` |  |
| `(process: start` | `335.9 us, exit 63.1 us; compile+link 226 ms, -O2, /usr/bin/cc)` | `6135.7 us, exit 1143.8 us; compile+link 457 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2577.4 us, exit 229.9 us; compile+link 134 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `15.82x vs VM (medians)` | `23.54x vs VM (medians)` | `26.16x vs VM (medians)` |  |
| **`47. markdown to_html (60 KB document)`** | |  |  |  |
| `bytecode VM : median` | `80580.99 us/run min 80312.04 us/run cv 0.3% (K=1 x 10)` | `199727.55 us/run min 199104.70 us/run cv 0.7% (K=1 x 10)` | `64024.96 us/run min 63837.21 us/run cv 0.3% (K=1 x 10)` |  |
| `(first check` | `60966.6 us; best of 7: check 60966.6 us, bytecode compile 44444.2 us)` | `151340.0 us; best of 7: check 129883.1 us, bytecode compile 94054.4 us)` | `39286.5 us; best of 7: check 38128.2 us, bytecode compile 34240.0 us)` |  |
| `native C : median` | `6759.71 us/run min 6718.57 us/run cv 0.7% (K=4 x 10)` | `18981.40 us/run min 18625.40 us/run cv 0.8% (K=1 x 10)` | `5517.86 us/run min 5464.61 us/run cv 0.5% (K=4 x 10)` |  |
| `(process: start` | `418.8 us, exit 78.1 us; compile+link 3764 ms, -O2, /usr/bin/cc)` | `6150.3 us, exit 1144.8 us; compile+link 4051 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2536.2 us, exit 235.2 us; compile+link 1238 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `11.92x vs VM (medians)` | `10.52x vs VM (medians)` | `11.60x vs VM (medians)` |  |
| **`---- floor-amortized (per-kernel compute, engine floor divided out) ----`** | |  |  |  |
| **`A1. integer hash (100-step LCG x repeat) (3000 kernels per run)`** | |  |  |  |
| `bytecode VM : median` | `2.257 us/kernel min 2.254 us/kernel cv 0.1% (K=3 x 10)` | `4.593 us/kernel min 4.587 us/kernel cv 0.2% (K=2 x 10)` | `1.688 us/kernel min 1.684 us/kernel cv 0.3% (K=5 x 10)` |  |
| `(first check` | `184.0 us; best of 7: check 57.0 us, bytecode compile 42.8 us)` | `627.4 us; best of 7: check 142.4 us, bytecode compile 138.7 us)` | `110.0 us; best of 7: check 31.8 us, bytecode compile 31.2 us)` |  |
| `native C : median` | `0.245 us/kernel min 0.245 us/kernel cv 0.1% (K=30 x 10)` | `0.372 us/kernel min 0.371 us/kernel cv 0.1% (K=21 x 10)` | `0.293 us/kernel min 0.293 us/kernel cv 0.1% (K=15 x 10)` |  |
| `(process: start` | `238.7 us, exit 49.0 us; compile+link 176 ms, -O2, /usr/bin/cc)` | `6077.0 us, exit 1143.0 us; compile+link 461 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2485.3 us, exit 222.1 us; compile+link 115 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `9.21x vs VM (medians)` | `12.35x vs VM (medians)` | `5.76x vs VM (medians)` |  |
| **`A2. recursion (fibonacci x repeat) (1000 kernels per run)`** | |  |  |  |
| `bytecode VM : median` | `110.346 us/kernel min 109.837 us/kernel cv 0.4% (K=1 x 10)` | `237.002 us/kernel min 235.342 us/kernel cv 0.5% (K=1 x 10)` | `96.319 us/kernel min 95.896 us/kernel cv 0.3% (K=1 x 10)` |  |
| `(first check` | `221.8 us; best of 7: check 57.4 us, bytecode compile 43.6 us)` | `268.0 us; best of 7: check 149.4 us, bytecode compile 144.5 us)` | `90.5 us; best of 7: check 31.5 us, bytecode compile 32.2 us)` |  |
| `native C : median` | `2.709 us/kernel min 2.681 us/kernel cv 0.6% (K=8 x 10)` | `12.029 us/kernel min 11.744 us/kernel cv 1.3% (K=2 x 10)` | `4.430 us/kernel min 4.370 us/kernel cv 5.0% (K=4 x 10)` |  |
| `(process: start` | `258.3 us, exit 48.6 us; compile+link 184 ms, -O2, /usr/bin/cc)` | `7138.9 us, exit 1155.9 us; compile+link 441 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2495.0 us, exit 230.9 us; compile+link 115 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `40.74x vs VM (medians)` | `19.70x vs VM (medians)` | `21.74x vs VM (medians)` |  |
| **`A3. float kernel (mandelbrot escape x repeat) (3000 kernels per run)`** | |  |  |  |
| `bytecode VM : median` | `3.647 us/kernel min 3.642 us/kernel cv 0.2% (K=2 x 10)` | `8.321 us/kernel min 8.312 us/kernel cv 0.1% (K=1 x 10)` | `3.297 us/kernel min 3.279 us/kernel cv 0.2% (K=4 x 10)` |  |
| `(first check` | `160.6 us; best of 7: check 66.7 us, bytecode compile 49.4 us)` | `322.1 us; best of 7: check 173.0 us, bytecode compile 158.3 us)` | `106.5 us; best of 7: check 34.8 us, bytecode compile 35.8 us)` |  |
| `native C : median` | `0.119 us/kernel min 0.119 us/kernel cv 0.1% (K=80 x 10)` | `0.227 us/kernel min 0.227 us/kernel cv 0.1% (K=52 x 10)` | `0.107 us/kernel min 0.107 us/kernel cv 0.0% (K=58 x 10)` |  |
| `(process: start` | `264.7 us, exit 51.0 us; compile+link 171 ms, -O2, /usr/bin/cc)` | `7441.9 us, exit 1145.7 us; compile+link 470 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2534.4 us, exit 226.6 us; compile+link 115 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `30.64x vs VM (medians)` | `36.71x vs VM (medians)` | `30.79x vs VM (medians)` |  |
| **`A4. list build+sum (50-element x repeat) (2000 kernels per run)`** | |  |  |  |
| `bytecode VM : median` | `4.323 us/kernel min 4.309 us/kernel cv 0.2% (K=4 x 10)` | `9.467 us/kernel min 9.443 us/kernel cv 0.1% (K=1 x 10)` | `3.122 us/kernel min 3.071 us/kernel cv 1.2% (K=4 x 10)` |  |
| `(first check` | `293.6 us; best of 7: check 61.4 us, bytecode compile 51.8 us)` | `558.0 us; best of 7: check 178.4 us, bytecode compile 176.0 us)` | `107.0 us; best of 7: check 33.0 us, bytecode compile 36.6 us)` |  |
| `native C : median` | `0.056 us/kernel min 0.055 us/kernel cv 0.4% (K=212 x 10)` | `0.177 us/kernel min 0.173 us/kernel cv 5.0% (K=64 x 10)` | `0.084 us/kernel min 0.084 us/kernel cv 0.8% (K=84 x 10)` |  |
| `(process: start` | `279.5 us, exit 56.0 us; compile+link 198 ms, -O2, /usr/bin/cc)` | `7452.8 us, exit 1203.0 us; compile+link 422 ms, /O2, C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64\cl.EXE)` | `2461.3 us, exit 225.0 us; compile+link 115 ms, -O2, /usr/bin/cc)` |  |
| `C speedup :` | `77.63x vs VM (medians)` | `53.54x vs VM (medians)` | `36.99x vs VM (medians)` |  |
| **`note: a steady figure is one call of the program's bench_main inside a running engine; the engine's boot and shutdown are the phases above, row 3 is one whole engine life per run.`** | |  |  |  |
| `first check is one sample of a fresh AST; the rest are the best of` | `7, later checks re-reading it. Loading is untimed.` | `7, later checks re-reading it. Loading is untimed.` | `7, later checks re-reading it. Loading is untimed.` |  |

## bench_task_park

Task park/wake cycle.

Source: [Linux](linux/report.md) line 2040; [Windows](windows/report.md) line 1246; [macOS](macos/report.md) line 2033.

| Row | Linux | Windows | macOS | Notes |
|---|---|---|---|---|
| `park/wake cycles :` | `200000` | `200000` | `200000` |  |
| `total :` | `0.0176 s` | `0.0307 s` | `0.0072 s` |  |
| `per cycle :` | `88.0 ns` | `153.5 ns` | `36.2 ns` |  |

## bench_multicore

Multicore scheduler: yield, spawn, ping-pong and work stealing over a scheduler sweep sized by the box.

Source: [Linux](linux/report.md) line 604; [Windows](windows/report.md) line 510; [macOS](macos/report.md) line 604.

| Row | Linux | Windows | macOS | Notes |
|---|---|---|---|---|
| `bench_multicore:` | `32 logical CPUs, sweep up to 16 schedulers, scale 100%, cpu affinity off` | `16 logical CPUs, sweep up to 16 schedulers, scale 100%, cpu affinity off` | `12 logical CPUs, sweep up to 12 schedulers, scale 100%, cpu affinity off` |  |
| **`---- paired: every scheduler shares the cluster sync pair ----`** | |  |  |  |
| `yield n=1` | `32768 tasks x 20 0.7320 s 0.895 Mops/s speedup 1.00x` | `32768 tasks x 20 0.9557 s 0.686 Mops/s speedup 1.00x` | `32768 tasks x 20 0.8137 s 0.805 Mops/s speedup 1.00x` |  |
| `yield n=2` | `32768 tasks x 20 0.3685 s 1.778 Mops/s speedup 1.99x` | `32768 tasks x 20 0.4822 s 1.359 Mops/s speedup 1.98x` | `32768 tasks x 20 0.4208 s 1.557 Mops/s speedup 1.93x` |  |
| `yield n=4` | `32768 tasks x 20 0.1857 s 3.529 Mops/s speedup 3.94x` | `32768 tasks x 20 0.2440 s 2.686 Mops/s speedup 3.92x` | `32768 tasks x 20 0.2207 s 2.969 Mops/s speedup 3.69x` |  |
| `yield n=8` | `32768 tasks x 20 0.0955 s 6.865 Mops/s speedup 7.67x` | `32768 tasks x 20 0.1232 s 5.319 Mops/s speedup 7.76x` | `32768 tasks x 20 0.1179 s 5.557 Mops/s speedup 6.90x` |  |
| `yield n=16` | `32768 tasks x 20 0.0494 s 13.273 Mops/s speedup 14.82x` | `32768 tasks x 20 0.0634 s 10.341 Mops/s speedup 15.08x` | - | not on macOS |
| `spawn n=1` | `1048575 nodes 0.3941 s 2.661 Mops/s speedup 1.00x` | `1048575 nodes 0.5043 s 2.079 Mops/s speedup 1.00x` | `1048575 nodes 0.3568 s 2.939 Mops/s speedup 1.00x` |  |
| `spawn n=2` | `1048575 nodes 0.2397 s 4.375 Mops/s speedup 1.64x` | `1048575 nodes 0.3415 s 3.070 Mops/s speedup 1.48x` | `1048575 nodes 0.2452 s 4.276 Mops/s speedup 1.46x` |  |
| `spawn n=4` | `1048575 nodes 0.1411 s 7.433 Mops/s speedup 2.79x` | `1048575 nodes 0.1893 s 5.539 Mops/s speedup 2.66x` | `1048575 nodes 0.1442 s 7.269 Mops/s speedup 2.47x` |  |
| `spawn n=8` | `1048575 nodes 0.1149 s 9.125 Mops/s speedup 3.43x` | `1048575 nodes 0.0998 s 10.503 Mops/s speedup 5.05x` | `1048575 nodes 0.0975 s 10.759 Mops/s speedup 3.66x` |  |
| `spawn n=16` | `1048575 nodes 0.0790 s 13.280 Mops/s speedup 4.99x` | `1048575 nodes 0.0613 s 17.113 Mops/s speedup 8.23x` | - | not on macOS |
| `pingpong n=1` | `1 pair x 50000 rt 0.0091 s 10.980 Mops/s speedup 1.00x rt latency 182 ns (local mailbox, no bus)` | `1 pair x 50000 rt 0.0162 s 6.172 Mops/s speedup 1.00x rt latency 324 ns (local mailbox, no bus)` | `1 pair x 50000 rt 0.0038 s 26.659 Mops/s speedup 1.00x rt latency 75 ns (local mailbox, no bus)` |  |
| `pingpong n=2` | `1 pair x 50000 rt 0.1451 s 0.689 Mops/s speedup 0.06x rt latency 2902 ns (via bus)` | `1 pair x 50000 rt 0.5520 s 0.181 Mops/s speedup 0.03x rt latency 11039 ns (via bus)` | `1 pair x 50000 rt 0.1681 s 0.595 Mops/s speedup 0.02x rt latency 3362 ns (via bus)` |  |
| `pingpong n=4` | `2 pairs x 50000 rt 0.4647 s 0.430 Mops/s speedup 0.04x rt latency 9293 ns (via bus)` | `2 pairs x 50000 rt 0.4405 s 0.454 Mops/s speedup 0.07x rt latency 8810 ns (via bus)` | `2 pairs x 50000 rt 0.6434 s 0.311 Mops/s speedup 0.01x rt latency 12868 ns (via bus)` |  |
| `pingpong n=8` | `4 pairs x 50000 rt 0.3033 s 1.319 Mops/s speedup 0.12x rt latency 6067 ns (via bus)` | `4 pairs x 50000 rt 0.3526 s 1.134 Mops/s speedup 0.18x rt latency 7052 ns (via bus)` | `4 pairs x 50000 rt 0.7556 s 0.529 Mops/s speedup 0.02x rt latency 15111 ns (via bus)` |  |
| `pingpong n=16` | `8 pairs x 50000 rt 0.3291 s 2.431 Mops/s speedup 0.22x rt latency 6582 ns (via bus)` | `8 pairs x 50000 rt 0.3539 s 2.261 Mops/s speedup 0.37x rt latency 7077 ns (via bus)` | - | not on macOS |
| `imbalance n=1` | `200000 tasks, steal on 0.4205 s 0.476 Mops/s speedup 1.00x` | `200000 tasks, steal on 0.5439 s 0.368 Mops/s speedup 1.00x` | `200000 tasks, steal on 0.4845 s 0.413 Mops/s speedup 1.00x` |  |
| `imbalance n=2` | `200000 tasks, steal on 0.2129 s 0.939 Mops/s speedup 1.98x steal off 0.4236 s (on/off 1.99x)` | `200000 tasks, steal on 0.2819 s 0.710 Mops/s speedup 1.93x steal off 0.5428 s (on/off 1.93x)` | `200000 tasks, steal on 0.2619 s 0.764 Mops/s speedup 1.85x steal off 0.4845 s (on/off 1.85x)` |  |
| `imbalance n=4` | `200000 tasks, steal on 0.1113 s 1.797 Mops/s speedup 3.78x steal off 0.4191 s (on/off 3.77x)` | `200000 tasks, steal on 0.1443 s 1.386 Mops/s speedup 3.77x steal off 0.5475 s (on/off 3.79x)` | `200000 tasks, steal on 0.1342 s 1.490 Mops/s speedup 3.61x steal off 0.4845 s (on/off 3.61x)` |  |
| `imbalance n=8` | `200000 tasks, steal on 0.0689 s 2.901 Mops/s speedup 6.10x steal off 0.4187 s (on/off 6.07x)` | `200000 tasks, steal on 0.0763 s 2.621 Mops/s speedup 7.13x steal off 0.5434 s (on/off 7.12x)` | `200000 tasks, steal on 0.0813 s 2.459 Mops/s speedup 5.96x steal off 0.4845 s (on/off 5.96x)` |  |
| `imbalance n=16` | `200000 tasks, steal on 0.0691 s 2.895 Mops/s speedup 6.09x steal off 0.4177 s (on/off 6.05x)` | `200000 tasks, steal on 0.0422 s 4.738 Mops/s speedup 12.89x steal off 0.5433 s (on/off 12.87x)` | - | not on macOS |
| **`---- unpaired (/u): no sync pair, the velo driver's ordinary cores; an idle core parks passive in a termination group ----`** | |  |  |  |
| `yield/u n=1` | `32768 tasks x 20 0.7308 s 0.897 Mops/s speedup 1.00x vs paired 1.00x idled-out 0/1` | `32768 tasks x 20 0.9531 s 0.688 Mops/s speedup 1.00x vs paired 1.00x idled-out 0/1` | `32768 tasks x 20 0.8142 s 0.805 Mops/s speedup 1.00x vs paired 1.00x idled-out 0/1` |  |
| `yield/u n=2` | `32768 tasks x 20 0.3656 s 1.793 Mops/s speedup 2.00x vs paired 1.01x idled-out 0/2` | `32768 tasks x 20 0.4776 s 1.372 Mops/s speedup 2.00x vs paired 1.01x idled-out 0/2` | `32768 tasks x 20 0.4210 s 1.557 Mops/s speedup 1.93x vs paired 1.00x idled-out 0/2` |  |
| `yield/u n=4` | `32768 tasks x 20 0.1848 s 3.547 Mops/s speedup 3.96x vs paired 1.01x idled-out 0/4` | `32768 tasks x 20 0.2390 s 2.742 Mops/s speedup 3.99x vs paired 1.02x idled-out 0/4` | `32768 tasks x 20 0.2203 s 2.975 Mops/s speedup 3.70x vs paired 1.00x idled-out 0/4` |  |
| `yield/u n=8` | `32768 tasks x 20 0.0937 s 6.994 Mops/s speedup 7.80x vs paired 1.02x idled-out 0/8` | `32768 tasks x 20 0.1221 s 5.367 Mops/s speedup 7.80x vs paired 1.01x idled-out 0/8` | `32768 tasks x 20 0.1178 s 5.562 Mops/s speedup 6.91x vs paired 1.00x idled-out 0/8` |  |
| `yield/u n=16` | `32768 tasks x 20 0.0489 s 13.414 Mops/s speedup 14.96x vs paired 1.01x idled-out 0/16` | `32768 tasks x 20 0.0627 s 10.458 Mops/s speedup 15.21x vs paired 1.01x idled-out 0/16` | - | not on macOS |
| `spawn/u n=1` | `1048575 nodes 0.3879 s 2.703 Mops/s speedup 1.00x vs paired 1.02x idled-out 0/1` | `1048575 nodes 0.4971 s 2.109 Mops/s speedup 1.00x vs paired 1.01x idled-out 0/1` | `1048575 nodes 0.3526 s 2.974 Mops/s speedup 1.00x vs paired 1.01x idled-out 0/1` |  |
| `spawn/u n=2` | `1048575 nodes 0.2314 s 4.531 Mops/s speedup 1.68x vs paired 1.04x idled-out 0/2` | `1048575 nodes 0.4958 s 2.115 Mops/s speedup 1.00x vs paired 0.69x idled-out 0/2` | `1048575 nodes 0.2069 s 5.068 Mops/s speedup 1.70x vs paired 1.19x idled-out 0/2` |  |
| `spawn/u n=4` | `1048575 nodes 0.1309 s 8.010 Mops/s speedup 2.96x vs paired 1.08x idled-out 0/4` | `1048575 nodes 0.1866 s 5.621 Mops/s speedup 2.66x vs paired 1.01x idled-out 0/4` | `1048575 nodes 0.1381 s 7.591 Mops/s speedup 2.55x vs paired 1.04x idled-out 0/4` |  |
| `spawn/u n=8` | `1048575 nodes 0.1115 s 9.404 Mops/s speedup 3.48x vs paired 1.03x idled-out 0/8` | `1048575 nodes 0.0990 s 10.596 Mops/s speedup 5.02x vs paired 1.01x idled-out 0/8` | `1048575 nodes 0.0935 s 11.213 Mops/s speedup 3.77x vs paired 1.04x idled-out 0/8` |  |
| `spawn/u n=16` | `1048575 nodes 0.0752 s 13.936 Mops/s speedup 5.15x vs paired 1.05x idled-out 0/16` | `1048575 nodes 0.0610 s 17.197 Mops/s speedup 8.15x vs paired 1.00x idled-out 0/16` | - | not on macOS |
| `pingpong/u n=1` | `1 pair x 50000 rt 0.0088 s 11.420 Mops/s speedup 1.00x vs paired 1.04x rt latency 175 ns (local mailbox, no bus)` | `1 pair x 50000 rt 0.0145 s 6.890 Mops/s speedup 1.00x vs paired 1.12x rt latency 290 ns (local mailbox, no bus)` | `1 pair x 50000 rt 0.0036 s 27.937 Mops/s speedup 1.00x vs paired 1.05x rt latency 72 ns (local mailbox, no bus)` |  |
| `pingpong/u n=2` | `1 pair x 50000 rt 0.0974 s 1.027 Mops/s speedup 0.09x vs paired 1.49x rt latency 1948 ns (via bus)` | `1 pair x 50000 rt 0.5356 s 0.187 Mops/s speedup 0.03x vs paired 1.03x rt latency 10712 ns (via bus)` | `1 pair x 50000 rt 0.0902 s 1.109 Mops/s speedup 0.04x vs paired 1.86x rt latency 1804 ns (via bus)` |  |
| `pingpong/u n=4` | `2 pairs x 50000 rt 0.0483 s 4.143 Mops/s speedup 0.36x vs paired 9.63x rt latency 965 ns (via bus)` | `2 pairs x 50000 rt 0.4154 s 0.481 Mops/s speedup 0.07x vs paired 1.06x rt latency 8308 ns (via bus)` | `2 pairs x 50000 rt 0.1581 s 1.265 Mops/s speedup 0.05x vs paired 4.07x rt latency 3163 ns (via bus)` |  |
| `pingpong/u n=8` | `4 pairs x 50000 rt 0.1189 s 3.365 Mops/s speedup 0.29x vs paired 2.55x rt latency 2378 ns (via bus)` | `4 pairs x 50000 rt 0.3142 s 1.273 Mops/s speedup 0.18x vs paired 1.12x rt latency 6285 ns (via bus)` | `4 pairs x 50000 rt 0.2292 s 1.745 Mops/s speedup 0.06x vs paired 3.30x rt latency 4584 ns (via bus)` |  |
| `pingpong/u n=16` | `8 pairs x 50000 rt 0.2136 s 3.745 Mops/s speedup 0.33x vs paired 1.54x rt latency 4273 ns (via bus)` | `8 pairs x 50000 rt 0.4093 s 1.955 Mops/s speedup 0.28x vs paired 0.86x rt latency 8186 ns (via bus)` | - | not on macOS |
| `imbalance/u n=1` | `200000 tasks, steal on 0.4197 s 0.477 Mops/s speedup 1.00x vs paired 1.00x` | `200000 tasks, steal on 0.5495 s 0.364 Mops/s speedup 1.00x vs paired 0.99x` | `200000 tasks, steal on 0.4845 s 0.413 Mops/s speedup 1.00x vs paired 1.00x` |  |
| `imbalance/u n=2` | `200000 tasks, steal on 0.2149 s 0.931 Mops/s speedup 1.95x vs paired 0.99x steal off 0.4186 s (on/off 1.95x) idled-out 0/2` | `200000 tasks, steal on 0.2814 s 0.711 Mops/s speedup 1.95x vs paired 1.00x steal off 0.5483 s (on/off 1.95x) idled-out 0/2` | `200000 tasks, steal on 0.2611 s 0.766 Mops/s speedup 1.86x vs paired 1.00x steal off 0.4845 s (on/off 1.86x) idled-out 0/2` |  |
| `imbalance/u n=4` | `200000 tasks, steal on 0.1117 s 1.791 Mops/s speedup 3.76x vs paired 1.00x steal off 0.4215 s (on/off 3.77x) idled-out 0/4` | `200000 tasks, steal on 0.1461 s 1.369 Mops/s speedup 3.76x vs paired 0.99x steal off 0.5509 s (on/off 3.77x) idled-out 0/4` | `200000 tasks, steal on 0.1342 s 1.490 Mops/s speedup 3.61x vs paired 1.00x steal off 0.4845 s (on/off 3.61x) idled-out 0/4` |  |
| `imbalance/u n=8` | `200000 tasks, steal on 0.0690 s 2.898 Mops/s speedup 6.08x vs paired 1.00x steal off 0.4219 s (on/off 6.11x) idled-out 0/8` | `200000 tasks, steal on 0.0759 s 2.636 Mops/s speedup 7.24x vs paired 1.01x steal off 0.5433 s (on/off 7.16x) idled-out 0/8` | `200000 tasks, steal on 0.0809 s 2.471 Mops/s speedup 5.99x vs paired 1.00x steal off 0.4846 s (on/off 5.99x) idled-out 0/8` |  |
| `imbalance/u n=16` | `200000 tasks, steal on 0.0540 s 3.702 Mops/s speedup 7.77x vs paired 1.28x steal off 0.4192 s (on/off 7.76x) idled-out 0/16` | `200000 tasks, steal on 0.0708 s 2.825 Mops/s speedup 7.76x vs paired 0.60x steal off 0.5434 s (on/off 7.68x) idled-out 0/16` | - | not on macOS |
| **`bench_multicore: all results verified`** | |  |  |  |

## bench_collections

Collections: hashmap, spsc queue, mailbox, region.

Source: [Linux](linux/report.md) line 58; [Windows](windows/report.md) line 58; [macOS](macos/report.md) line 58.

| Row | Linux | Windows | macOS | Notes |
|---|---|---|---|---|
| `hashmap n=1000 insert` | `18.4 hit 4.6 miss 3.7 iterate 0.6 ns/op` | `66.3 hit 7.7 miss 6.3 iterate 1.3 ns/op` | `14.1 hit 4.4 miss 3.5 iterate 0.8 ns/op` |  |
| `hashmap n=10000 insert` | `19.7 hit 5.7 miss 5.2 iterate 0.7 ns/op` | `78.6 hit 9.7 miss 9.1 iterate 3.9 ns/op` | `14.3 hit 5.4 miss 4.4 iterate 1.0 ns/op` |  |
| `hashmap n=100000 insert` | `34.6 hit 8.2 miss 6.7 iterate 6.2 ns/op` | `111.4 hit 11.8 miss 10.0 iterate 9.1 ns/op` | `26.5 hit 5.2 miss 4.3 iterate 3.8 ns/op` |  |
| `hashmap n=1000000 insert` | `77.8 hit 18.9 miss 18.5 iterate 14.3 ns/op` | `169.2 hit 40.9 miss 39.0 iterate 17.0 ns/op` | `37.0 hit 9.6 miss 8.4 iterate 7.1 ns/op` |  |
| `spsc single-thread push+pop` | `0.9 ns/pair` | `1.4 ns/pair` | `2.5 ns/pair` |  |
| `spsc cross-thread (2 OS) push+pop` | `10.5 ns/item` | `5.9 ns/item` | `36.2 ns/item` |  |
| `mailbox ring (capacity` | `1024 ) push+pop 1.0 ns/pair` | `1024 ) push+pop 2.0 ns/pair` | `1024 ) push+pop 0.6 ns/pair` |  |
| `region` | `1 chunk(s) of 512 B create+fill+destroy 29.2 ns/region` | `1 chunk(s) of 512 B create+fill+destroy 89.5 ns/region` | `1 chunk(s) of 512 B create+fill+destroy 34.1 ns/region` |  |
| `region` | `8 chunk(s) of 512 B create+fill+destroy 149.0 ns/region` | `8 chunk(s) of 512 B create+fill+destroy 455.0 ns/region` | `8 chunk(s) of 512 B create+fill+destroy 212.6 ns/region` |  |
| **`bench_collections: all results verified`** | |  |  |  |

## bench_bulk

Bulk insert into a ptrie map.

Source: [Linux](linux/report.md) line 28; [Windows](windows/report.md) line 28; [macOS](macos/report.md) line 28.

| Row | Linux | Windows | macOS | Notes |
|---|---|---|---|---|
| `into M=10000 N=1000 single` | `144.8 ns/key` | `311.6 ns/key` | `119.9 ns/key` |  |
| `into M=10000 N=1000 auto` | `116.5 ns/key` | `258.8 ns/key` | `97.3 ns/key` |  |
| `into M=10000 N=1000 attempt` | `101.3 ns/key` | `234.2 ns/key` | `89.2 ns/key` |  |
| `into M=10000 N=1000 merge_walk` | `141.9 ns/key` | `227.6 ns/key` | `95.1 ns/key` |  |
| `into M=10000 N=1000 rebuild` | `354.2 ns/key` | `665.0 ns/key` | `216.6 ns/key` |  |
| `into M=10000 N=20000 single` | `153.5 ns/key` | `283.6 ns/key` | `127.7 ns/key` |  |
| `into M=10000 N=20000 auto` | `113.7 ns/key` | `163.2 ns/key` | `63.6 ns/key` |  |
| `into M=10000 N=20000 attempt` | `97.9 ns/key` | `176.1 ns/key` | `79.6 ns/key` |  |
| `into M=10000 N=20000 merge_walk` | `104.5 ns/key` | `148.2 ns/key` | `60.8 ns/key` |  |
| `into M=10000 N=20000 rebuild` | `111.3 ns/key` | `171.8 ns/key` | `64.9 ns/key` |  |
| `sets M=20000 overlap=50% union single` | `1.84 ms` | `3.27 ms` | `1.44 ms` |  |
| `sets M=20000 overlap=50% union auto` | `0.75 ms` | `1.46 ms` | `0.53 ms` |  |
| `sets M=20000 overlap=50% union attempt` | `1.26 ms` | `2.48 ms` | `1.05 ms` |  |
| `sets M=20000 overlap=50% union merge_walk` | `0.72 ms` | `1.40 ms` | `0.50 ms` |  |
| `sets M=20000 overlap=50% union rebuild` | `1.06 ms` | `1.80 ms` | `0.57 ms` |  |
| `sets M=20000 overlap=50% intersect single` | `1.95 ms` | `3.54 ms` | `1.53 ms` |  |
| `sets M=20000 overlap=50% intersect auto` | `0.54 ms` | `1.29 ms` | `0.38 ms` |  |
| `sets M=20000 overlap=50% intersect attempt` | `1.25 ms` | `2.44 ms` | `1.13 ms` |  |
| `sets M=20000 overlap=50% intersect rebuild` | `0.48 ms` | `1.22 ms` | `0.36 ms` |  |
| `sets M=20000 overlap=50% difference single` | `1.69 ms` | `3.21 ms` | `1.38 ms` |  |
| `sets M=20000 overlap=50% difference auto` | `0.48 ms` | `1.22 ms` | `0.38 ms` |  |
| `sets M=20000 overlap=50% difference attempt` | `1.12 ms` | `2.29 ms` | `1.00 ms` |  |
| `sets M=20000 overlap=50% difference rebuild` | `0.48 ms` | `1.19 ms` | `0.37 ms` |  |
| `into M=10000 N=500 single` | `145.5 ns/key` | `290.6 ns/key` | `137.0 ns/key` |  |
| `into M=10000 N=500 auto` | `123.0 ns/key` | `237.8 ns/key` | `107.3 ns/key` |  |

## bench_ptrie

ptrie: insert, find, walk, replace, reclaim.

Source: [Linux](linux/report.md) line 653; [Windows](windows/report.md) line 559; [macOS](macos/report.md) line 645.

| Row | Linux | Windows | macOS | Notes |
|---|---|---|---|---|
| **`ptrie benchmark (WIDTH=6) N=500000 keys M=1000000 churn ops (bare thread)`** | |  |  |  |
| `insert :` | `190.9 ns/op 5.24 M/s (with GC) ~30 live bytes/key` | `362.9 ns/op 2.76 M/s (with GC) ~31 live bytes/key` | `150.2 ns/op 6.66 M/s (with GC) ~31910 live bytes/key` |  |
| `find hit :` | `36.6 ns/find 27.31 M/s` | `86.0 ns/find 11.63 M/s` | `20.7 ns/find 48.41 M/s` |  |
| `find miss:` | `21.4 ns/find 46.82 M/s` | `43.4 ns/find 23.02 M/s` | `15.0 ns/find 66.55 M/s` |  |
| `walk :` | `4.5 ns/entry 222.58 M/s` | `9.4 ns/entry 105.97 M/s` | `3.4 ns/entry 291.38 M/s` |  |
| `replace :` | `194.2 ns/op 5.15 M/s (with GC; reclaim is 41.7 ns/op of that)` | `456.8 ns/op 2.19 M/s (with GC; reclaim is 92.7 ns/op of that)` | `162.4 ns/op 6.16 M/s (with GC; reclaim is 29.2 ns/op of that)` |  |
| `reclaim :` | `10683.6 ns/call over 3907 calls, steady pending ~1328 nodes` | `23732.1 ns/call over 3907 calls, steady pending ~1328 nodes` | `7476.8 ns/call over 3907 calls, steady pending ~1328 nodes` |  |
| `insert :` | `334.5 ns/op 2.99 M/s (compute only, no GC)` | `647.1 ns/op 1.55 M/s (compute only, no GC)` | `203.9 ns/op 4.90 M/s (compute only, no GC)` |  |
| **`allocation traffic (malloc+free of 48-byte node blocks):`** | |  |  |  |
| (starts `2`, #1) | `2 pairs/op : 4.8 ns/op` | `2 pairs/op : 55.9 ns/op` | `2 pairs/op : 5.6 ns/op` |  |
| (starts `4`, #1) | `4 pairs/op : 9.2 ns/op` | `4 pairs/op : 112.8 ns/op` | `4 pairs/op : 5.8 ns/op` |  |
| (starts `6`, #1) | `6 pairs/op : 13.7 ns/op` | `6 pairs/op : 169.6 ns/op` | `6 pairs/op : 5.9 ns/op` |  |
| (starts `8`, #1) | `8 pairs/op : 18.1 ns/op` | `8 pairs/op : 226.0 ns/op` | `8 pairs/op : 5.6 ns/op` |  |
| **`(a build/replace path-copies ~4 nodes for N=500000; compare to replace ns/op above)`** | |  |  |  |
| **`interpretation (is Phase 4 warranted?):`** | |  |  |  |
| `- reclamation is` | `21% of write cost (freeing scattered nodes);` | `20% of write cost (freeing scattered nodes);` | `18% of write cost (freeing scattered nodes);` |  |
| `an arena with bulk reset is where Phase` | `4 would help writes.` | `4 would help writes.` | `4 would help writes.` |  |
| **`- live overhead ~31910 bytes/key -> memory is NOT a concern,`** | |  |  | not on Linux, Windows |
| **`- live overhead ~31 bytes/key -> memory is NOT a concern,`** | |  |  | not on Linux, macOS |
| **`- live overhead ~30 bytes/key -> memory is NOT a concern,`** | |  |  | not on Windows, macOS |
| **`so compaction for footprint is not justified.`** | |  |  |  |
| **`- reads allocate nothing; their cost is cache misses per level,`** | |  |  |  |
| **`addressed by a wider WIDTH (fewer levels), not the allocator.`** | |  |  |  |

## bench_ptrie_writers

ptrie: concurrent writers.

Source: [Linux](linux/report.md) line 1261; [Windows](windows/report.md) line 1167; [macOS](macos/report.md) line 1253.

| Row | Linux | Windows | macOS | Notes |
|---|---|---|---|---|
| `writers S=4 N=20000 M=20000 own build` | `9.993 Mops/s 8.0 ms` | `7.862 Mops/s 10.2 ms` | `13.367 Mops/s 6.0 ms` |  |
| `writers S=4 N=20000 M=20000 own replace` | `11.108 Mops/s 7.2 ms` | `9.050 Mops/s 8.8 ms` | `14.237 Mops/s 5.6 ms` |  |
| `writers S=4 N=20000 M=20000 own destroy` | `753.005 Mops/s 0.1 ms` | `328.003 Mops/s 0.2 ms` | `1052.630 Mops/s 0.1 ms` |  |
| `writers peak RSS` | `15988 KB, after 16032 KB` | `21284 KB, after 0 KB` | `24051712 KB, after 0 KB` |  |

## bench_ptrie_attempts

ptrie: commit attempts under contention.

Source: [Linux](linux/report.md) line 686; [Windows](windows/report.md) line 592; [macOS](macos/report.md) line 678.

| Row | Linux | Windows | macOS | Notes |
|---|---|---|---|---|
| `bench_ptrie_attempts: scale` | `100%, up to 8 writers` | `100%, up to 8 writers` | `100%, up to 8 writers` |  |
| **`bench_ptrie_attempts: load1 n/a at start`** | |  |  | not on Linux |
| `bench_ptrie_attempts: load1` | `1.18 at start` | - | - | not on Windows, macOS |
| **`` one attempt = `body` reads + one increment of a shared counter; a re-run takes the commit gate ``** | |  |  |  |
| **`body W commits holds hold-mean-ns hold-max-ns reruns/c limbo-pk commits/s`** | |  |  |  |
| (starts `1`, #1) | `1 1 20000 0 0 0 0.000 64 10250806` | `1 1 20000 0 0 0 0.000 64 2036950` | `1 1 20000 0 0 0 0.000 64 12310223` |  |
| (starts `1`, #2) | `1 2 40000 31969 353 3520 0.799 244 1879915` | `1 2 40000 35653 325 5900 0.891 406 2356434` | `1 2 40000 21341 152 1166 0.534 256 6616264` |  |
| (starts `1`, #3) | `1 4 80000 78050 420 146130 0.976 212 1808325` | `1 4 80000 79229 373 16600 0.990 260 2018214` | `1 4 80000 37244 163 1125 0.466 192 6040566` |  |
| (starts `1`, #4) | `1 8 160000 156884 470 19720 0.981 192 1512453` | `1 8 160000 157485 399 23500 0.984 1556 1981424` | `1 8 160000 42613 320 9208 0.266 206 4628837` |  |
| (starts `64`, #1) | `64 1 4000 0 0 0 0.000 64 898819` | `64 1 4000 0 0 0 0.000 64 370827` | `64 1 4000 0 0 0 0.000 64 1294254` |  |
| (starts `64`, #2) | `64 2 8000 7587 1250 5850 0.948 128 659235` | `64 2 8000 7953 2706 36000 0.994 120 297156` | `64 2 8000 7828 885 4542 0.979 128 947119` |  |
| (starts `64`, #3) | `64 4 16000 15970 1524 9570 0.998 124 599708` | `64 4 16000 15955 2681 56200 0.997 122 349609` | `64 4 16000 15918 1160 9833 0.995 124 744700` |  |
| (starts `64`, #4) | `64 8 32000 31901 1572 12680 0.997 128 561658` | `64 8 32000 31978 2736 21800 0.999 126 346053` | `64 8 32000 30831 1686 12208 0.963 116 475335` |  |
| (starts `10000`, #1) | `10000 1 100 0 0 0 0.000 64 9349` | `10000 1 100 0 0 0 0.000 64 4546` | `10000 1 100 0 0 0 0.000 64 14833` |  |
| (starts `10000`, #2) | `10000 2 200 191 104532 228680 0.955 124 8064` | `10000 2 200 199 211080 362100 0.995 128 4061` | `10000 2 200 199 66479 70250 0.995 128 12774` |  |
| (starts `10000`, #3) | `10000 4 400 398 106986 231830 0.995 128 9277` | `10000 4 400 398 222115 810700 0.995 126 4413` | `10000 4 400 399 92800 128250 0.998 126 10816` |  |
| (starts `10000`, #4) | `10000 8 800 799 105237 313341 0.999 126 9459` | `10000 8 800 799 273255 405900 0.999 126 3633` | `10000 8 800 799 127471 373708 0.999 126 7865` |  |
| **`bench_ptrie_attempts: load1 n/a at end`** | |  |  | not on Linux |
| `bench_ptrie_attempts: load1` | `1.73 at end` | - | - | not on Windows, macOS |

## bench_ptrie_census

ptrie: node layout census (counts, not times).

Source: [Linux](linux/report.md) line 708; [Windows](windows/report.md) line 614; [macOS](macos/report.md) line 700.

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
| **`== str keys, unseeded FNV (N=1000): 1 tries, 1000 keys, 291 nodes, 25.3 node B/key, 4.43 children/node`** | |  |  |  |
| (heading as printed) | `== str keys, unseeded FNV (N=1000): 1 tries, 1000 keys, 291 nodes, 25.3 node B/key, 4.43 children/node` | `== str keys, unseeded FNV (N=1000): 1 tries, 1000 keys, 269 nodes, 24.6 node B/key, 4.71 children/node` | `== str keys, unseeded FNV (N=1000): 1 tries, 1000 keys, 272 nodes, 24.7 node B/key, 4.67 children/node` |  |
| `sparse (1-2 children)` | `69.1% dense (missing <= 2) 0.3% leaf nodes 0.0%` | `65.4% dense (missing <= 2) 0.4% leaf nodes 0.0%` | `65.4% dense (missing <= 2) 0.4% leaf nodes 0.0%` |  |
| `children` | `1:0.0% 2:69.1% 3-4:25.1% 5-8:0.0% 9-16:0.3% 17-32:0.0% 33-64:5.5%` | `1:0.0% 2:65.4% 3-4:27.1% 5-8:1.1% 9-16:0.4% 17-32:0.0% 33-64:5.9%` | `1:0.0% 2:65.4% 3-4:27.6% 5-8:0.7% 9-16:0.4% 17-32:0.0% 33-64:5.9%` |  |
| `prefix len` | `0:99.0% 1:1.0%` | `0:98.1% 1:1.5% 3:0.4%` | `0:99.3% 1:0.7%` |  |
| `no prefix` | `99.0%, all-zero prefix 0.0% of nodes` | `98.1%, all-zero prefix 0.0% of nodes` | `99.3%, all-zero prefix 0.0% of nodes` |  |
| `full` | `1, missing-1 0, missing-2 0` | `1, missing-1 0, missing-2 0` | `1, missing-1 0, missing-2 0` |  |
| `(b) n/a at WIDTH=6: the bitmap alone is` | `64 bits` | `64 bits` | `64 bits` |  |
| `(c) bitmap-free one-word header:` | `1 dense + 201 list nodes, saves 6.4%` | `1 dense + 176 list nodes, saves 5.8%` | `1 dense + 178 list nodes, saves 5.8%` |  |
| `(a) L1 expanded child:` | `21 parents fold 266 children, saves 24.6% (largest parent 1344 B)` | `18 parents fold 242 children, saves 23.0% (largest parent 1424 B)` | `23 parents fold 244 children, saves 23.0% (largest parent 1432 B)` |  |
| `(a) L2 inline pair:` | `21 parents fold 198 children, saves 24.4% (largest parent 1032 B)` | `18 parents fold 175 children, saves 22.2% (largest parent 992 B)` | `23 parents fold 172 children, saves 21.5% (largest parent 1016 B)` |  |
| `inline:` | `1000 keys (100.0%) in 290 nodes` | `1000 keys (100.0%) in 268 nodes` | `1000 keys (100.0%) in 271 nodes` |  |
| `node bytes: headers` | `18.4% (4.66 B/key), datamap 9.2% (2.32), inline entries 63.3% (16.00), child pointers 9.2% (2.32),` | `17.5% (4.30 B/key), datamap 8.7% (2.14), inline entries 65.1% (16.00), child pointers 8.7% (2.14),` | `17.6% (4.35 B/key), datamap 8.8% (2.17), inline entries 64.8% (16.00), child pointers 8.8% (2.17),` |  |
| `deepest entries` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` |  |
| `(o) node bytes as malloc chunks` | `27.74 B/key (+9.7%: a header-free region saves 8.8% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 24.19 B/key (-4.4% vs node B/key); with a 12-byte header too 24.08 B/key (-4.8% vs node B/key, 0 of 291 nodes wide)` | `26.82 B/key (+9.0%: a header-free region saves 8.3% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 23.55 B/key (-4.2% vs node B/key); with a 12-byte header too 23.49 B/key (-4.5% vs node B/key, 0 of 269 nodes wide)` | `26.98 B/key (+9.3%: a header-free region saves 8.5% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 23.66 B/key (-4.2% vs node B/key); with a 12-byte header too 23.55 B/key (-4.6% vs node B/key, 0 of 272 nodes wide)` |  |
| `(d)` | `4-byte child words: 290 words, saves 4.6%` | `4-byte child words: 268 words, saves 4.4%` | `4-byte child words: 271 words, saves 4.4%` |  |
| `(e) variable-width child offsets:` | `22 nodes, saves 4.8% (no width tag counted)` | `19 nodes, saves 4.7% (no width tag counted)` | `24 nodes, saves 4.8% (no width tag counted)` |  |
| `width` | `3B:31.8% 4B:68.2%` | `3B:36.8% 4B:63.2%` | `3B:50.0% 4B:50.0%` |  |
| `(f) inline key suffix:` | `1000 entries in 290 nodes, saves 6.4% (no width tag counted)` | `1000 entries in 268 nodes, saves 6.5% (no width tag counted)` | `1000 entries in 271 nodes, saves 6.5% (no width tag counted)` |  |
| `key bytes` | `6B:94.5% 7B:5.5%` | `4B:0.4% 6B:93.7% 7B:6.0%` | `6B:94.1% 7B:5.9%` |  |
| `(f) padded: suffixes padded to a word: saves` | `1.6%` | `2.1%` | `1.9%` |  |
| `(f) dynamic: per-node suffix width, padded: saves` | `1.6%` | `2.1%` | `1.9%` |  |
| `width` | `5B:0.3% 6B:94.1% 7B:5.5%` | `4B:0.4% 5B:0.4% 6B:93.3% 7B:6.0%` | `5B:1.1% 6B:93.0% 7B:5.9%` |  |
| `(kb) buckets of` | `2..2 keys: 198 buckets hold 396 keys (39.6%), net saves 12.5% of node + bucket bytes (3.17 B/key; lost 0.0%)` | `2..2 keys: 175 buckets hold 350 keys (35.0%), net saves 11.4% of node + bucket bytes (2.80 B/key; lost 0.0%)` | `2..2 keys: 172 buckets hold 344 keys (34.4%), net saves 11.1% of node + bucket bytes (2.75 B/key; lost 0.0%)` |  |
| `tag bytes` | `6B:2.5% 7B:97.5%` | `6B:1.1% 7B:98.9%` | `6B:4.1% 7B:95.9%` |  |
| `(kb) buckets of` | `2..4 keys: 269 buckets hold 629 keys (62.9%), net saves 17.6% of node + bucket bytes (4.46 B/key; lost 0.0%)` | `2..4 keys: 247 buckets hold 585 keys (58.5%), net saves 16.2% of node + bucket bytes (3.98 B/key; lost 0.0%)` | `2..4 keys: 246 buckets hold 587 keys (58.7%), net saves 16.7% of node + bucket bytes (4.13 B/key; lost 0.0%)` |  |
| `tag bytes` | `7B:100.0%` | `6B:0.4% 7B:99.6%` | `6B:0.4% 7B:99.6%` |  |
| `(kb) buckets of` | `2..8 keys: 269 buckets hold 629 keys (62.9%), net saves 17.6% of node + bucket bytes (4.46 B/key; lost 0.0%)` | `2..8 keys: 250 buckets hold 603 keys (60.3%), net saves 16.5% of node + bucket bytes (4.06 B/key; lost 0.0%)` | `2..8 keys: 248 buckets hold 600 keys (60.0%), net saves 17.0% of node + bucket bytes (4.19 B/key; lost 0.0%)` |  |
| `tag bytes` | `7B:100.0%` | `7B:100.0%` | `7B:100.0%` |  |
| `(kb) buckets of` | `2..16 keys: 269 buckets hold 629 keys (62.9%), net saves 17.6% of node + bucket bytes (4.46 B/key; lost 0.0%)` | `2..16 keys: 250 buckets hold 603 keys (60.3%), net saves 16.5% of node + bucket bytes (4.06 B/key; lost 0.0%)` | `2..16 keys: 248 buckets hold 600 keys (60.0%), net saves 17.0% of node + bucket bytes (4.19 B/key; lost 0.0%)` |  |
| `tag bytes` | `7B:100.0%` | `7B:100.0%` | `7B:100.0%` |  |
| **`== str keys, unseeded FNV (N=1000000): 1 tries, 1000000 keys, 168204 nodes, 21.4 node B/key, 6.95 children/node`** | |  |  |  |
| (heading as printed) | `== str keys, unseeded FNV (N=1000000): 1 tries, 1000000 keys, 168204 nodes, 21.4 node B/key, 6.95 children/node` | `== str keys, unseeded FNV (N=1000000): 1 tries, 1000000 keys, 168799 nodes, 21.4 node B/key, 6.92 children/node` | `== str keys, unseeded FNV (N=1000000): 1 tries, 1000000 keys, 168542 nodes, 21.4 node B/key, 6.93 children/node` |  |
| `sparse (1-2 children)` | `55.9% dense (missing <= 2) 0.6% leaf nodes 0.0%` | `56.1% dense (missing <= 2) 0.6% leaf nodes 0.0%` | `56.0% dense (missing <= 2) 0.6% leaf nodes 0.0%` |  |
| `children` | `1:0.0% 2:55.9% 3-4:4.6% 5-8:2.1% 9-16:29.7% 17-32:7.2% 33-64:0.6%` | `1:0.0% 2:56.1% 3-4:4.5% 5-8:2.0% 9-16:29.6% 17-32:7.2% 33-64:0.6%` | `1:0.0% 2:56.0% 3-4:4.5% 5-8:2.1% 9-16:29.6% 17-32:7.2% 33-64:0.6%` |  |
| `prefix len` | `0:99.2% 1:0.8% 2:0.0%` | `0:99.2% 1:0.8% 2:0.0%` | `0:99.1% 1:0.8% 2:0.0% 3:0.0%` |  |
| `no prefix` | `99.2%, all-zero prefix 0.0% of nodes` | `99.2%, all-zero prefix 0.0% of nodes` | `99.1%, all-zero prefix 0.0% of nodes` |  |
| `full` | `1041, missing-1 0, missing-2 0` | `1041, missing-1 0, missing-2 0` | `1041, missing-1 0, missing-2 0` |  |
| `(b) n/a at WIDTH=6: the bitmap alone is` | `64 bits` | `64 bits` | `64 bits` |  |
| `(c) bitmap-free one-word header:` | `1041 dense + 93992 list nodes, saves 3.6%` | `1041 dense + 94716 list nodes, saves 3.6%` | `1041 dense + 94339 list nodes, saves 3.6%` |  |
| `(a) L1 expanded child:` | `51745 parents fold 99855 children, saves 9.3% (largest parent 664 B)` | `52043 parents fold 100432 children, saves 9.3% (largest parent 664 B)` | `51936 parents fold 100135 children, saves 9.3% (largest parent 664 B)` |  |
| `(a) L2 inline pair:` | `50311 parents fold 93660 children, saves 12.1% (largest parent 560 B)` | `50616 parents fold 94364 children, saves 12.2% (largest parent 560 B)` | `50516 parents fold 93983 children, saves 12.2% (largest parent 608 B)` |  |
| `inline:` | `1000000 keys (100.0%) in 167163 nodes` | `1000000 keys (100.0%) in 167758 nodes` | `1000000 keys (100.0%) in 167501 nodes` |  |
| `node bytes: headers` | `12.6% (2.69 B/key), datamap 6.3% (1.34), inline entries 74.9% (16.00), child pointers 6.3% (1.35),` | `12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),` | `12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),` |  |
| `deepest entries` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` |  |
| `(o) node bytes as malloc chunks` | `22.98 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.83 B/key (-2.6% vs node B/key); with a 12-byte header too 20.57 B/key (-3.7% vs node B/key, 0 of 168204 nodes wide)` | `23.01 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.85 B/key (-2.6% vs node B/key); with a 12-byte header too 20.59 B/key (-3.8% vs node B/key, 0 of 168799 nodes wide)` | `23.00 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.84 B/key (-2.6% vs node B/key); with a 12-byte header too 20.58 B/key (-3.7% vs node B/key, 0 of 168542 nodes wide)` |  |
| `(d)` | `4-byte child words: 168203 words, saves 3.1%` | `4-byte child words: 168798 words, saves 3.2%` | `4-byte child words: 168541 words, saves 3.2%` |  |
| `(e) variable-width child offsets:` | `53138 nodes, saves 3.3% (no width tag counted)` | `53433 nodes, saves 3.3% (no width tag counted)` | `53355 nodes, saves 3.3% (no width tag counted)` |  |
| `width` | `1B:0.0% 2B:0.1% 3B:31.7% 4B:68.2%` | `1B:0.0% 2B:0.1% 3B:32.2% 4B:67.7%` | `1B:0.0% 2B:0.1% 3B:31.8% 4B:68.1%` |  |
| `(f) inline key suffix:` | `1000000 entries in 167163 nodes, saves 10.4% (no width tag counted)` | `1000000 entries in 167758 nodes, saves 10.4% (no width tag counted)` | `1000000 entries in 167501 nodes, saves 10.4% (no width tag counted)` |  |
| `key bytes` | `3B:0.0% 4B:1.0% 5B:59.7% 6B:39.2%` | `3B:0.0% 4B:1.1% 5B:59.9% 6B:39.1%` | `3B:0.0% 4B:1.1% 5B:59.8% 6B:39.1%` |  |
| `(f) padded: suffixes padded to a word: saves` | `6.8%` | `6.8%` | `6.8%` |  |
| `(f) dynamic: per-node suffix width, padded: saves` | `6.8%` | `6.8%` | `6.8%` |  |
| `width` | `3B:0.0% 4B:1.3% 5B:59.5% 6B:39.2%` | `3B:0.0% 4B:1.3% 5B:59.6% 6B:39.1%` | `3B:0.0% 4B:1.3% 5B:59.5% 6B:39.1%` |  |
| `(kb) buckets of` | `2..2 keys: 93660 buckets hold 187320 keys (18.7%), net saves 7.0% of node + bucket bytes (1.50 B/key; lost 0.0%)` | `2..2 keys: 94364 buckets hold 188728 keys (18.9%), net saves 7.1% of node + bucket bytes (1.51 B/key; lost 0.0%)` | `2..2 keys: 93983 buckets hold 187966 keys (18.8%), net saves 7.0% of node + bucket bytes (1.50 B/key; lost 0.0%)` |  |
| `tag bytes` | `5B:6.7% 6B:93.3%` | `4B:0.0% 5B:6.6% 6B:93.4%` | `5B:6.7% 6B:93.3%` |  |
| `(kb) buckets of` | `2..4 keys: 101275 buckets hold 211049 keys (21.1%), net saves 7.7% of node + bucket bytes (1.64 B/key; lost 0.0%)` | `2..4 keys: 101861 buckets hold 212071 keys (21.2%), net saves 7.7% of node + bucket bytes (1.65 B/key; lost 0.0%)` | `2..4 keys: 101582 buckets hold 211607 keys (21.2%), net saves 7.7% of node + bucket bytes (1.64 B/key; lost 0.0%)` |  |
| `tag bytes` | `5B:5.9% 6B:94.1%` | `5B:5.9% 6B:94.1%` | `5B:5.9% 6B:94.1%` |  |
| `(kb) buckets of` | `2..8 keys: 102707 buckets hold 225175 keys (22.5%), net saves 8.0% of node + bucket bytes (1.71 B/key; lost 0.0%)` | `2..8 keys: 103208 buckets hold 225944 keys (22.6%), net saves 8.0% of node + bucket bytes (1.72 B/key; lost 0.0%)` | `2..8 keys: 102989 buckets hold 225567 keys (22.6%), net saves 8.0% of node + bucket bytes (1.71 B/key; lost 0.0%)` |  |
| `tag bytes` | `5B:5.8% 6B:94.2%` | `5B:5.7% 6B:94.3%` | `5B:5.8% 6B:94.2%` |  |
| `(kb) buckets of` | `2..16 keys: 97302 buckets hold 658152 keys (65.8%), net saves 18.7% of node + bucket bytes (4.00 B/key; lost 0.0%)` | `2..16 keys: 97335 buckets hold 655891 keys (65.6%), net saves 18.7% of node + bucket bytes (4.01 B/key; lost 0.0%)` | `2..16 keys: 97137 buckets hold 658441 keys (65.8%), net saves 18.8% of node + bucket bytes (4.01 B/key; lost 0.0%)` |  |
| `tag bytes` | `5B:3.3% 6B:96.7%` | `5B:3.4% 6B:96.6%` | `5B:3.3% 6B:96.7%` |  |
| **`== str keys, shared Dict path (N=1000000): 1 tries, 1000000 keys, 168673 nodes, 21.4 node B/key, 6.93 children/node`** | |  |  |  |
| (heading as printed) | `== str keys, shared Dict path (N=1000000): 1 tries, 1000000 keys, 168673 nodes, 21.4 node B/key, 6.93 children/node` | `== str keys, shared Dict path (N=1000000): 1 tries, 1000000 keys, 169030 nodes, 21.4 node B/key, 6.92 children/node` | `== str keys, shared Dict path (N=1000000): 1 tries, 1000000 keys, 168576 nodes, 21.4 node B/key, 6.93 children/node` |  |
| `sparse (1-2 children)` | `56.0% dense (missing <= 2) 0.6% leaf nodes 0.0%` | `56.1% dense (missing <= 2) 0.6% leaf nodes 0.0%` | `56.0% dense (missing <= 2) 0.6% leaf nodes 0.0%` |  |
| `children` | `1:0.0% 2:56.0% 3-4:4.5% 5-8:2.1% 9-16:29.5% 17-32:7.2% 33-64:0.6%` | `1:0.0% 2:56.1% 3-4:4.6% 5-8:2.0% 9-16:29.6% 17-32:7.1% 33-64:0.6%` | `1:0.0% 2:56.0% 3-4:4.5% 5-8:2.1% 9-16:29.6% 17-32:7.2% 33-64:0.6%` |  |
| `prefix len` | `0:99.1% 1:0.9% 2:0.0%` | `0:99.1% 1:0.8% 2:0.0% 3:0.0%` | `0:99.1% 1:0.9% 2:0.0%` |  |
| `no prefix` | `99.1%, all-zero prefix 0.0% of nodes` | `99.1%, all-zero prefix 0.0% of nodes` | `99.1%, all-zero prefix 0.0% of nodes` |  |
| `full` | `1041, missing-1 0, missing-2 0` | `1041, missing-1 0, missing-2 0` | `1041, missing-1 0, missing-2 0` |  |
| `(b) n/a at WIDTH=6: the bitmap alone is` | `64 bits` | `64 bits` | `64 bits` |  |
| `(c) bitmap-free one-word header:` | `1041 dense + 94501 list nodes, saves 3.6%` | `1041 dense + 94755 list nodes, saves 3.6%` | `1041 dense + 94455 list nodes, saves 3.6%` |  |
| `(a) L1 expanded child:` | `52065 parents fold 100224 children, saves 9.3% (largest parent 680 B)` | `52007 parents fold 100639 children, saves 9.3% (largest parent 648 B)` | `51884 parents fold 100163 children, saves 9.3% (largest parent 600 B)` |  |
| `(a) L2 inline pair:` | `50590 parents fold 94154 children, saves 12.2% (largest parent 592 B)` | `50554 parents fold 94415 children, saves 12.2% (largest parent 592 B)` | `50397 parents fold 94130 children, saves 12.2% (largest parent 544 B)` |  |
| `inline:` | `1000000 keys (100.0%) in 167632 nodes` | `1000000 keys (100.0%) in 167988 nodes` | `1000000 keys (100.0%) in 167536 nodes` |  |
| `node bytes: headers` | `12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),` | `12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),` | `12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),` |  |
| `deepest entries` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` |  |
| `(o) node bytes as malloc chunks` | `23.00 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.84 B/key (-2.6% vs node B/key); with a 12-byte header too 20.59 B/key (-3.7% vs node B/key, 0 of 168673 nodes wide)` | `23.01 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.85 B/key (-2.6% vs node B/key); with a 12-byte header too 20.60 B/key (-3.8% vs node B/key, 0 of 169030 nodes wide)` | `23.00 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.84 B/key (-2.6% vs node B/key); with a 12-byte header too 20.58 B/key (-3.7% vs node B/key, 0 of 168576 nodes wide)` |  |
| `(d)` | `4-byte child words: 168672 words, saves 3.2%` | `4-byte child words: 169029 words, saves 3.2%` | `4-byte child words: 168575 words, saves 3.2%` |  |
| `(e) variable-width child offsets:` | `53451 nodes, saves 3.3% (no width tag counted)` | `53410 nodes, saves 3.3% (no width tag counted)` | `53302 nodes, saves 3.3% (no width tag counted)` |  |
| `width` | `1B:0.0% 2B:0.1% 3B:33.2% 4B:66.7%` | `1B:0.0% 2B:0.1% 3B:32.7% 4B:67.2%` | `1B:0.0% 2B:0.1% 3B:32.8% 4B:67.1%` |  |
| `(f) inline key suffix:` | `1000000 entries in 167632 nodes, saves 10.4% (no width tag counted)` | `1000000 entries in 167988 nodes, saves 10.4% (no width tag counted)` | `1000000 entries in 167536 nodes, saves 10.4% (no width tag counted)` |  |
| `key bytes` | `3B:0.0% 4B:1.1% 5B:59.8% 6B:39.1%` | `3B:0.0% 4B:1.1% 5B:59.9% 6B:39.0%` | `3B:0.0% 4B:1.1% 5B:59.8% 6B:39.1%` |  |
| `(f) padded: suffixes padded to a word: saves` | `6.8%` | `6.8%` | `6.8%` |  |
| `(f) dynamic: per-node suffix width, padded: saves` | `6.8%` | `6.8%` | `6.8%` |  |
| `width` | `3B:0.0% 4B:1.3% 5B:59.5% 6B:39.1%` | `3B:0.0% 4B:1.3% 5B:59.7% 6B:39.0%` | `3B:0.0% 4B:1.3% 5B:59.6% 6B:39.1%` |  |
| `(kb) buckets of` | `2..2 keys: 94154 buckets hold 188308 keys (18.8%), net saves 7.0% of node + bucket bytes (1.51 B/key; lost 0.0%)` | `2..2 keys: 94415 buckets hold 188830 keys (18.9%), net saves 7.1% of node + bucket bytes (1.51 B/key; lost 0.0%)` | `2..2 keys: 94130 buckets hold 188260 keys (18.8%), net saves 7.0% of node + bucket bytes (1.51 B/key; lost 0.0%)` |  |
| `tag bytes` | `4B:0.0% 5B:6.8% 6B:93.2%` | `4B:0.0% 5B:6.6% 6B:93.4%` | `4B:0.0% 5B:6.7% 6B:93.3%` |  |
| `(kb) buckets of` | `2..4 keys: 101723 buckets hold 211943 keys (21.2%), net saves 7.7% of node + bucket bytes (1.65 B/key; lost 0.0%)` | `2..4 keys: 102095 buckets hold 212752 keys (21.3%), net saves 7.7% of node + bucket bytes (1.65 B/key; lost 0.0%)` | `2..4 keys: 101658 buckets hold 211672 keys (21.2%), net saves 7.7% of node + bucket bytes (1.64 B/key; lost 0.0%)` |  |
| `tag bytes` | `5B:6.0% 6B:94.0%` | `5B:5.8% 6B:94.2%` | `5B:6.0% 6B:94.0%` |  |
| `(kb) buckets of` | `2..8 keys: 103075 buckets hold 225875 keys (22.6%), net saves 8.0% of node + bucket bytes (1.72 B/key; lost 0.0%)` | `2..8 keys: 103488 buckets hold 226629 keys (22.7%), net saves 8.0% of node + bucket bytes (1.72 B/key; lost 0.0%)` | `2..8 keys: 103043 buckets hold 225489 keys (22.5%), net saves 8.0% of node + bucket bytes (1.71 B/key; lost 0.0%)` |  |
| `tag bytes` | `5B:5.9% 6B:94.1%` | `5B:5.7% 6B:94.3%` | `5B:5.8% 6B:94.2%` |  |
| `(kb) buckets of` | `2..16 keys: 97015 buckets hold 659054 keys (65.9%), net saves 18.8% of node + bucket bytes (4.03 B/key; lost 0.0%)` | `2..16 keys: 97308 buckets hold 658532 keys (65.9%), net saves 18.8% of node + bucket bytes (4.03 B/key; lost 0.0%)` | `2..16 keys: 97259 buckets hold 657963 keys (65.8%), net saves 18.8% of node + bucket bytes (4.01 B/key; lost 0.0%)` |  |
| `tag bytes` | `5B:3.3% 6B:96.7%` | `5B:3.3% 6B:96.7%` | `5B:3.3% 6B:96.7%` |  |
| **`== json dom (N=1000000): 250001 tries, 1094128 keys, 438494 nodes, 24.5 node B/key, 2.93 children/node`** | |  |  |  |
| (heading as printed) | `== json dom (N=1000000): 250001 tries, 1094128 keys, 438494 nodes, 24.5 node B/key, 2.93 children/node` | `== json dom (N=1000000): 250001 tries, 1094128 keys, 313494 nodes, 20.8 node B/key, 3.69 children/node` | `== json dom (N=1000000): 250001 tries, 1094128 keys, 313494 nodes, 20.8 node B/key, 3.69 children/node` |  |
| `sparse (1-2 children)` | `61.7% dense (missing <= 2) 0.2% leaf nodes 14.5%` | `46.4% dense (missing <= 2) 0.3% leaf nodes 20.2%` | `46.4% dense (missing <= 2) 0.3% leaf nodes 20.2%` |  |
| `children` | `1:2.4% 2:59.4% 3-4:19.1% 5-8:19.0% 9-16:0.0% 17-32:0.0% 33-64:0.2%` | `1:3.3% 2:43.2% 3-4:26.6% 5-8:26.6% 9-16:0.0% 17-32:0.0% 33-64:0.3%` | `1:3.3% 2:43.2% 3-4:26.6% 5-8:26.6% 9-16:0.0% 17-32:0.0% 33-64:0.3%` |  |
| `prefix len` | `0:85.7% 8:0.0% 10:14.3%` | `0:80.1% 8:0.0% 10:19.9%` | `0:80.1% 8:0.0% 10:19.9%` |  |
| `no prefix` | `85.7%, all-zero prefix 0.0% of nodes` | `80.1%, all-zero prefix 0.0% of nodes` | `80.1%, all-zero prefix 0.0% of nodes` |  |
| `full` | `991, missing-1 0, missing-2 0` | `991, missing-1 0, missing-2 0` | `991, missing-1 0, missing-2 0` |  |
| `(b) n/a at WIDTH=6: the bitmap alone is` | `64 bits` | `64 bits` | `64 bits` |  |
| `(c) bitmap-free one-word header:` | `991 dense + 250000 list nodes, saves 7.5%` | `991 dense + 125000 list nodes, saves 4.4%` | `991 dense + 125000 list nodes, saves 4.4%` |  |
| `(a) L1 expanded child:` | `125000 parents fold 187500 children, saves 13.1% (largest parent 160 B)` | `62500 parents fold 62500 children, saves 4.4% (largest parent 152 B)` | `62500 parents fold 62500 children, saves 4.4% (largest parent 152 B)` |  |
| `(a) L2 inline pair:` | `125000 parents fold 187500 children, saves 18.7% (largest parent 144 B)` | `62500 parents fold 62500 children, saves 6.6% (largest parent 144 B)` | `62500 parents fold 62500 children, saves 6.6% (largest parent 144 B)` |  |
| `inline:` | `812500 keys (74.3%) in 375000 nodes` | `812500 keys (74.3%) in 250000 nodes` | `812500 keys (74.3%) in 250000 nodes` |  |
| `node bytes: headers` | `26.2% (6.41 B/key), datamap 11.2% (2.74), inline entries 48.5% (11.88), child pointers 5.6% (1.38),` | `22.0% (4.58 B/key), datamap 8.8% (1.83), inline entries 57.1% (11.88), child pointers 2.2% (0.46),` | `22.0% (4.58 B/key), datamap 8.8% (1.83), inline entries 57.1% (11.88), child pointers 2.2% (0.46),` |  |
| `deepest entries` | `8.4% (2.06), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `9.9% (2.06), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `9.9% (2.06), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` |  |
| `(o) node bytes as malloc chunks` | `28.37 B/key (+15.9%: a header-free region saves 13.7% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 24.01 B/key (-1.9% vs node B/key); with a 12-byte header too 24.01 B/key (-1.9% vs node B/key, 62501 of 438494 nodes wide)` | `23.80 B/key (+14.3%: a header-free region saves 12.5% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.81 B/key (-0.0% vs node B/key); with a 12-byte header too 20.81 B/key (-0.0% vs node B/key, 62501 of 313494 nodes wide)` | `23.80 B/key (+14.3%: a header-free region saves 12.5% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.81 B/key (-0.0% vs node B/key); with a 12-byte header too 20.81 B/key (-0.0% vs node B/key, 62501 of 313494 nodes wide)` |  |
| `(d)` | `4-byte child words: 188493 words, saves 2.8%` | `4-byte child words: 63493 words, saves 1.1%` | `4-byte child words: 63493 words, saves 1.1%` |  |
| `(e) variable-width child offsets:` | `125017 nodes, saves 3.1% (no width tag counted)` | `62517 nodes, saves 1.3% (no width tag counted)` | `62517 nodes, saves 1.3% (no width tag counted)` |  |
| `width` | `1B:0.0% 2B:0.2% 3B:50.0% 4B:49.8%` | `1B:0.0% 2B:0.2% 3B:51.5% 4B:48.3%` | `1B:0.0% 2B:0.2% 3B:58.3% 4B:41.5%` |  |
| `(f) inline key suffix:` | `812500 entries in 375000 nodes, saves 1.4% (no width tag counted)` | `812500 entries in 250000 nodes, saves 0.5% (no width tag counted)` | `812500 entries in 250000 nodes, saves 0.5% (no width tag counted)` |  |
| `key bytes` | `7B:50.0% 8B:50.0%` | `7B:25.0% 8B:75.0%` | `7B:25.0% 8B:75.0%` |  |
| `(f) padded: suffixes padded to a word: saves` | `0.0%` | `0.0%` | `0.0%` |  |
| `(f) dynamic: per-node suffix width, padded: saves` | `0.0%` | `0.0%` | `0.0%` |  |
| `width` | `7B:50.0% 8B:50.0%` | `7B:25.0% 8B:75.0%` | `7B:25.0% 8B:75.0%` |  |
| `(kb) buckets of` | `2..2 keys: 260287 buckets hold 520574 keys (47.6%), net saves 14.6% of node + bucket bytes (3.58 B/key; lost 0.3%)` | `2..2 keys: 135287 buckets hold 270574 keys (24.7%), net saves 8.4% of node + bucket bytes (1.75 B/key; lost 0.4%)` | `2..2 keys: 135287 buckets hold 270574 keys (24.7%), net saves 8.4% of node + bucket bytes (1.75 B/key; lost 0.4%)` |  |
| `tag bytes` | `8B:100.0%` | `8B:100.0%` | `8B:100.0%` |  |
| `(kb) buckets of` | `2..4 keys: 281333 buckets hold 719230 keys (65.7%), net saves 20.5% of node + bucket bytes (5.02 B/key; lost 1.9%)` | `2..4 keys: 218833 buckets hold 594230 keys (54.3%), net saves 11.0% of node + bucket bytes (2.28 B/key; lost 2.2%)` | `2..4 keys: 218833 buckets hold 594230 keys (54.3%), net saves 11.0% of node + bucket bytes (2.28 B/key; lost 2.2%)` |  |
| `tag bytes` | `8B:100.0%` | `8B:100.0%` | `8B:100.0%` |  |
| `(kb) buckets of` | `2..8 keys: 239673 buckets hold 1021301 keys (93.3%), net saves 28.9% of node + bucket bytes (7.08 B/key; lost 4.7%)` | `2..8 keys: 239673 buckets hold 1021301 keys (93.3%), net saves 16.5% of node + bucket bytes (3.42 B/key; lost 5.5%)` | `2..8 keys: 239673 buckets hold 1021301 keys (93.3%), net saves 16.5% of node + bucket bytes (3.42 B/key; lost 5.5%)` |  |
| `tag bytes` | `8B:100.0%` | `8B:100.0%` | `8B:100.0%` |  |
| `(kb) buckets of` | `2..16 keys: 239673 buckets hold 1021301 keys (93.3%), net saves 28.9% of node + bucket bytes (7.08 B/key; lost 4.7%)` | `2..16 keys: 239673 buckets hold 1021301 keys (93.3%), net saves 16.5% of node + bucket bytes (3.42 B/key; lost 5.5%)` | `2..16 keys: 239673 buckets hold 1021301 keys (93.3%), net saves 16.5% of node + bucket bytes (3.42 B/key; lost 5.5%)` |  |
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
| `width` | `3B:1.0% 4B:99.0%` | `3B:0.7% 4B:99.3%` | `3B:3.4% 4B:96.6%` |  |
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
| `(e) variable-width child offsets:` | `46082 nodes, saves 4.5% (no width tag counted)` | `46082 nodes, saves 4.5% (no width tag counted)` | `46082 nodes, saves 4.5% (no width tag counted)` |  |
| `width` | `2B:0.1% 3B:34.0% 4B:65.9%` | `2B:0.2% 3B:25.5% 4B:74.4%` | `1B:0.0% 2B:0.0% 3B:26.8% 4B:73.2%` |  |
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
| `width` | `1B:0.1% 2B:0.4% 3B:5.7% 4B:93.9%` | `1B:0.1% 2B:0.3% 3B:5.6% 4B:93.9%` | `1B:0.1% 2B:0.4% 3B:5.6% 4B:94.0%` |  |
| `(f) inline key suffix: n/a for` | `593744 keyed nodes (the stored word is the key; its path, the hash, is not stored)` | `593744 keyed nodes (the stored word is the key; its path, the hash, is not stored)` | `593744 keyed nodes (the stored word is the key; its path, the hash, is not stored)` |  |
| `(kb) buckets of` | `2..2 keys: 500000 buckets hold 1000000 keys (100.0%), net saves 26.0% of node + bucket bytes (12.01 B/key; lost 0.0%)` | `2..2 keys: 500000 buckets hold 1000000 keys (100.0%), net saves 26.0% of node + bucket bytes (12.01 B/key; lost 0.0%)` | `2..2 keys: 500000 buckets hold 1000000 keys (100.0%), net saves 26.0% of node + bucket bytes (12.01 B/key; lost 0.0%)` |  |
| `tag bytes` | `3B:0.0% 4B:0.2% 5B:11.0% 6B:88.8%` | `3B:0.0% 4B:0.2% 5B:11.0% 6B:88.8%` | `3B:0.0% 4B:0.2% 5B:11.0% 6B:88.8%` |  |
| `(kb) buckets of` | `2..4 keys: 472713 buckets hold 1000000 keys (100.0%), net saves 28.8% of node + bucket bytes (13.31 B/key; lost 0.0%)` | `2..4 keys: 472713 buckets hold 1000000 keys (100.0%), net saves 28.8% of node + bucket bytes (13.31 B/key; lost 0.0%)` | `2..4 keys: 472713 buckets hold 1000000 keys (100.0%), net saves 28.8% of node + bucket bytes (13.31 B/key; lost 0.0%)` |  |
| `tag bytes` | `5B:0.7% 6B:99.3%` | `5B:0.7% 6B:99.3%` | `5B:0.7% 6B:99.3%` |  |
| `(kb) buckets of` | `2..8 keys: 452932 buckets hold 1000000 keys (100.0%), net saves 30.1% of node + bucket bytes (13.91 B/key; lost 0.0%)` | `2..8 keys: 452932 buckets hold 1000000 keys (100.0%), net saves 30.1% of node + bucket bytes (13.91 B/key; lost 0.0%)` | `2..8 keys: 452932 buckets hold 1000000 keys (100.0%), net saves 30.1% of node + bucket bytes (13.91 B/key; lost 0.0%)` |  |
| `tag bytes` | `5B:0.0% 6B:100.0%` | `5B:0.0% 6B:100.0%` | `5B:0.0% 6B:100.0%` |  |
| `(kb) buckets of` | `2..16 keys: 271245 buckets hold 1000000 keys (100.0%), net saves 39.8% of node + bucket bytes (18.40 B/key; lost 0.0%)` | `2..16 keys: 271245 buckets hold 1000000 keys (100.0%), net saves 39.8% of node + bucket bytes (18.40 B/key; lost 0.0%)` | `2..16 keys: 271245 buckets hold 1000000 keys (100.0%), net saves 39.8% of node + bucket bytes (18.40 B/key; lost 0.0%)` |  |
| `tag bytes` | `6B:100.0%` | `6B:100.0%` | `6B:100.0%` |  |
| **`== keyed str, shared Dict (N=1000): 1 tries, 1000 keys, 278 nodes, 24.9 node B/key, 4.59 children/node`** | |  |  |  |
| (heading as printed) | `== keyed str, shared Dict (N=1000): 1 tries, 1000 keys, 278 nodes, 24.9 node B/key, 4.59 children/node` | `== keyed str, shared Dict (N=1000): 1 tries, 1000 keys, 275 nodes, 24.8 node B/key, 4.63 children/node` | `== keyed str, shared Dict (N=1000): 1 tries, 1000 keys, 281 nodes, 25.0 node B/key, 4.56 children/node` |  |
| `sparse (1-2 children)` | `68.7% dense (missing <= 2) 0.4% leaf nodes 0.0%` | `64.4% dense (missing <= 2) 0.4% leaf nodes 0.0%` | `65.1% dense (missing <= 2) 0.4% leaf nodes 0.0%` |  |
| `children` | `1:0.0% 2:68.7% 3-4:23.7% 5-8:1.4% 9-16:0.4% 17-32:0.4% 33-64:5.4%` | `1:0.0% 2:64.4% 3-4:28.0% 5-8:1.5% 9-16:0.4% 17-32:0.0% 33-64:5.8%` | `1:0.0% 2:65.1% 3-4:28.1% 5-8:0.7% 9-16:0.4% 17-32:0.0% 33-64:5.7%` |  |
| `prefix len` | `0:98.6% 1:1.4%` | `0:98.9% 1:1.1%` | `0:100.0%` |  |
| `no prefix` | `98.6%, all-zero prefix 0.0% of nodes` | `98.9%, all-zero prefix 0.0% of nodes` | `100.0%, all-zero prefix 0.0% of nodes` |  |
| `full` | `1, missing-1 0, missing-2 0` | `1, missing-1 0, missing-2 0` | `1, missing-1 0, missing-2 0` |  |
| `(b) n/a at WIDTH=6: the bitmap alone is` | `64 bits` | `64 bits` | `64 bits` |  |
| `(c) bitmap-free one-word header:` | `1 dense + 191 list nodes, saves 6.2%` | `1 dense + 177 list nodes, saves 5.7%` | `1 dense + 183 list nodes, saves 5.9%` |  |
| `(a) L1 expanded child:` | `19 parents fold 250 children, saves 23.5% (largest parent 1392 B)` | `21 parents fold 247 children, saves 23.2% (largest parent 1312 B)` | `19 parents fold 259 children, saves 24.3% (largest parent 1392 B)` |  |
| `(a) L2 inline pair:` | `19 parents fold 190 children, saves 23.8% (largest parent 1032 B)` | `21 parents fold 173 children, saves 21.7% (largest parent 1000 B)` | `19 parents fold 180 children, saves 22.5% (largest parent 936 B)` |  |
| `inline:` | `1000 keys (100.0%) in 277 nodes` | `1000 keys (100.0%) in 274 nodes` | `1000 keys (100.0%) in 280 nodes` |  |
| `node bytes: headers` | `17.9% (4.45 B/key), datamap 8.9% (2.22), inline entries 64.3% (16.00), child pointers 8.9% (2.22),` | `17.8% (4.40 B/key), datamap 8.8% (2.19), inline entries 64.6% (16.00), child pointers 8.8% (2.19),` | `18.0% (4.50 B/key), datamap 9.0% (2.24), inline entries 64.1% (16.00), child pointers 9.0% (2.24),` |  |
| `deepest entries` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` |  |
| `(o) node bytes as malloc chunks` | `27.20 B/key (+9.3%: a header-free region saves 8.5% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 23.82 B/key (-4.3% vs node B/key); with a 12-byte header too 23.73 B/key (-4.6% vs node B/key, 0 of 278 nodes wide)` | `27.09 B/key (+9.3%: a header-free region saves 8.5% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 23.74 B/key (-4.2% vs node B/key); with a 12-byte header too 23.64 B/key (-4.6% vs node B/key, 0 of 275 nodes wide)` | `27.31 B/key (+9.4%: a header-free region saves 8.6% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 23.90 B/key (-4.3% vs node B/key); with a 12-byte header too 23.82 B/key (-4.6% vs node B/key, 0 of 281 nodes wide)` |  |
| `(d)` | `4-byte child words: 277 words, saves 4.5%` | `4-byte child words: 274 words, saves 4.4%` | `4-byte child words: 280 words, saves 4.5%` |  |
| `(e) variable-width child offsets:` | `20 nodes, saves 4.5% (no width tag counted)` | `22 nodes, saves 4.4% (no width tag counted)` | `20 nodes, saves 4.5% (no width tag counted)` |  |
| `width` | `3B:10.0% 4B:90.0%` | `4B:100.0%` | `3B:10.0% 4B:90.0%` |  |
| `(f) inline key suffix: n/a for` | `278 keyed nodes (the stored word is the key; its path, the hash, is not stored)` | `275 keyed nodes (the stored word is the key; its path, the hash, is not stored)` | `281 keyed nodes (the stored word is the key; its path, the hash, is not stored)` |  |
| `(kb) buckets of` | `2..2 keys: 190 buckets hold 380 keys (38.0%), net saves 6.1% of node + bucket bytes (1.52 B/key; lost 0.0%)` | `2..2 keys: 173 buckets hold 346 keys (34.6%), net saves 5.6% of node + bucket bytes (1.38 B/key; lost 0.0%)` | `2..2 keys: 180 buckets hold 360 keys (36.0%), net saves 5.8% of node + bucket bytes (1.44 B/key; lost 0.0%)` |  |
| `tag bytes` | `1B:98.9% 2B:1.1%` | `1B:99.4% 2B:0.6%` | `1B:100.0%` |  |
| `(kb) buckets of` | `2..4 keys: 254 buckets hold 584 keys (58.4%), net saves 8.4% of node + bucket bytes (2.10 B/key; lost 0.0%)` | `2..4 keys: 250 buckets hold 598 keys (59.8%), net saves 8.6% of node + bucket bytes (2.13 B/key; lost 0.0%)` | `2..4 keys: 259 buckets hold 615 keys (61.5%), net saves 8.7% of node + bucket bytes (2.17 B/key; lost 0.0%)` |  |
| `tag bytes` | `1B:99.2% 2B:0.8%` | `1B:98.8% 2B:1.2%` | `1B:100.0%` |  |
| `(kb) buckets of` | `2..8 keys: 258 buckets hold 609 keys (60.9%), net saves 8.6% of node + bucket bytes (2.15 B/key; lost 0.0%)` | `2..8 keys: 253 buckets hold 617 keys (61.7%), net saves 8.8% of node + bucket bytes (2.18 B/key; lost 0.0%)` | `2..8 keys: 261 buckets hold 625 keys (62.5%), net saves 8.7% of node + bucket bytes (2.18 B/key; lost 0.0%)` |  |
| `tag bytes` | `1B:98.8% 2B:1.2%` | `1B:98.4% 2B:1.6%` | `1B:100.0%` |  |
| `(kb) buckets of` | `2..16 keys: 258 buckets hold 609 keys (60.9%), net saves 8.6% of node + bucket bytes (2.15 B/key; lost 0.0%)` | `2..16 keys: 253 buckets hold 617 keys (61.7%), net saves 8.8% of node + bucket bytes (2.18 B/key; lost 0.0%)` | `2..16 keys: 261 buckets hold 625 keys (62.5%), net saves 8.7% of node + bucket bytes (2.18 B/key; lost 0.0%)` |  |
| `tag bytes` | `1B:98.8% 2B:1.2%` | `1B:98.4% 2B:1.6%` | `1B:100.0%` |  |
| **`== keyed str, shared Dict (N=1000000): 1 tries, 1000000 keys, 168673 nodes, 21.4 node B/key, 6.93 children/node`** | |  |  |  |
| (heading as printed) | `== keyed str, shared Dict (N=1000000): 1 tries, 1000000 keys, 168673 nodes, 21.4 node B/key, 6.93 children/node` | `== keyed str, shared Dict (N=1000000): 1 tries, 1000000 keys, 169030 nodes, 21.4 node B/key, 6.92 children/node` | `== keyed str, shared Dict (N=1000000): 1 tries, 1000000 keys, 168576 nodes, 21.4 node B/key, 6.93 children/node` |  |
| `sparse (1-2 children)` | `56.0% dense (missing <= 2) 0.6% leaf nodes 0.0%` | `56.1% dense (missing <= 2) 0.6% leaf nodes 0.0%` | `56.0% dense (missing <= 2) 0.6% leaf nodes 0.0%` |  |
| `children` | `1:0.0% 2:56.0% 3-4:4.5% 5-8:2.1% 9-16:29.5% 17-32:7.2% 33-64:0.6%` | `1:0.0% 2:56.1% 3-4:4.6% 5-8:2.0% 9-16:29.6% 17-32:7.1% 33-64:0.6%` | `1:0.0% 2:56.0% 3-4:4.5% 5-8:2.1% 9-16:29.6% 17-32:7.2% 33-64:0.6%` |  |
| `prefix len` | `0:99.1% 1:0.9% 2:0.0%` | `0:99.1% 1:0.8% 2:0.0% 3:0.0%` | `0:99.1% 1:0.9% 2:0.0%` |  |
| `no prefix` | `99.1%, all-zero prefix 0.0% of nodes` | `99.1%, all-zero prefix 0.0% of nodes` | `99.1%, all-zero prefix 0.0% of nodes` |  |
| `full` | `1041, missing-1 0, missing-2 0` | `1041, missing-1 0, missing-2 0` | `1041, missing-1 0, missing-2 0` |  |
| `(b) n/a at WIDTH=6: the bitmap alone is` | `64 bits` | `64 bits` | `64 bits` |  |
| `(c) bitmap-free one-word header:` | `1041 dense + 94501 list nodes, saves 3.6%` | `1041 dense + 94755 list nodes, saves 3.6%` | `1041 dense + 94455 list nodes, saves 3.6%` |  |
| `(a) L1 expanded child:` | `52065 parents fold 100224 children, saves 9.3% (largest parent 680 B)` | `52007 parents fold 100639 children, saves 9.3% (largest parent 648 B)` | `51884 parents fold 100163 children, saves 9.3% (largest parent 600 B)` |  |
| `(a) L2 inline pair:` | `50590 parents fold 94154 children, saves 12.2% (largest parent 592 B)` | `50554 parents fold 94415 children, saves 12.2% (largest parent 592 B)` | `50397 parents fold 94130 children, saves 12.2% (largest parent 544 B)` |  |
| `inline:` | `1000000 keys (100.0%) in 167632 nodes` | `1000000 keys (100.0%) in 167988 nodes` | `1000000 keys (100.0%) in 167536 nodes` |  |
| `node bytes: headers` | `12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),` | `12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),` | `12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),` |  |
| `deepest entries` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` |  |
| `(o) node bytes as malloc chunks` | `23.00 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.84 B/key (-2.6% vs node B/key); with a 12-byte header too 20.59 B/key (-3.7% vs node B/key, 0 of 168673 nodes wide)` | `23.01 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.85 B/key (-2.6% vs node B/key); with a 12-byte header too 20.60 B/key (-3.8% vs node B/key, 0 of 169030 nodes wide)` | `23.00 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.84 B/key (-2.6% vs node B/key); with a 12-byte header too 20.58 B/key (-3.7% vs node B/key, 0 of 168576 nodes wide)` |  |
| `(d)` | `4-byte child words: 168672 words, saves 3.2%` | `4-byte child words: 169029 words, saves 3.2%` | `4-byte child words: 168575 words, saves 3.2%` |  |
| `(e) variable-width child offsets:` | `53451 nodes, saves 3.2% (no width tag counted)` | `53410 nodes, saves 3.3% (no width tag counted)` | `53302 nodes, saves 3.2% (no width tag counted)` |  |
| `width` | `1B:0.0% 2B:0.1% 3B:25.4% 4B:74.5%` | `1B:0.0% 2B:0.1% 3B:25.2% 4B:74.7%` | `1B:0.0% 2B:0.1% 3B:25.1% 4B:74.8%` |  |
| `(f) inline key suffix: n/a for` | `168673 keyed nodes (the stored word is the key; its path, the hash, is not stored)` | `169030 keyed nodes (the stored word is the key; its path, the hash, is not stored)` | `168576 keyed nodes (the stored word is the key; its path, the hash, is not stored)` |  |
| `(kb) buckets of` | `2..2 keys: 94154 buckets hold 188308 keys (18.8%), net saves 3.5% of node + bucket bytes (0.75 B/key; lost 0.0%)` | `2..2 keys: 94415 buckets hold 188830 keys (18.9%), net saves 3.5% of node + bucket bytes (0.76 B/key; lost 0.0%)` | `2..2 keys: 94130 buckets hold 188260 keys (18.8%), net saves 3.5% of node + bucket bytes (0.75 B/key; lost 0.0%)` |  |
| `tag bytes` | `1B:99.6% 2B:0.4% 3B:0.0%` | `1B:99.6% 2B:0.4% 3B:0.0%` | `1B:99.6% 2B:0.4% 3B:0.0%` |  |
| `(kb) buckets of` | `2..4 keys: 101723 buckets hold 211943 keys (21.2%), net saves 3.9% of node + bucket bytes (0.83 B/key; lost 0.0%)` | `2..4 keys: 102095 buckets hold 212752 keys (21.3%), net saves 3.9% of node + bucket bytes (0.83 B/key; lost 0.0%)` | `2..4 keys: 101658 buckets hold 211672 keys (21.2%), net saves 3.9% of node + bucket bytes (0.82 B/key; lost 0.0%)` |  |
| `tag bytes` | `1B:99.6% 2B:0.4% 3B:0.0%` | `1B:99.5% 2B:0.5% 3B:0.0%` | `1B:99.6% 2B:0.4% 3B:0.0%` |  |
| `(kb) buckets of` | `2..8 keys: 103075 buckets hold 225875 keys (22.6%), net saves 4.0% of node + bucket bytes (0.86 B/key; lost 0.0%)` | `2..8 keys: 103488 buckets hold 226629 keys (22.7%), net saves 4.0% of node + bucket bytes (0.86 B/key; lost 0.0%)` | `2..8 keys: 103043 buckets hold 225489 keys (22.5%), net saves 4.0% of node + bucket bytes (0.86 B/key; lost 0.0%)` |  |
| `tag bytes` | `1B:99.4% 2B:0.6% 3B:0.0%` | `1B:99.4% 2B:0.6% 3B:0.0%` | `1B:99.4% 2B:0.6% 3B:0.0%` |  |
| `(kb) buckets of` | `2..16 keys: 97015 buckets hold 659054 keys (65.9%), net saves 8.4% of node + bucket bytes (1.80 B/key; lost 0.0%)` | `2..16 keys: 97308 buckets hold 658532 keys (65.9%), net saves 8.4% of node + bucket bytes (1.81 B/key; lost 0.0%)` | `2..16 keys: 97259 buckets hold 657963 keys (65.8%), net saves 8.4% of node + bucket bytes (1.80 B/key; lost 0.0%)` |  |
| `tag bytes` | `1B:88.0% 2B:12.0% 3B:0.1%` | `1B:88.1% 2B:11.8% 3B:0.1%` | `1B:88.2% 2B:11.7% 3B:0.1%` |  |
| **`== keyed points, shared Dict (N=1000000): 1 tries, 1000000 keys, 168994 nodes, 21.4 node B/key, 6.92 children/node`** | |  |  |  |
| (heading as printed) | `== keyed points, shared Dict (N=1000000): 1 tries, 1000000 keys, 168994 nodes, 21.4 node B/key, 6.92 children/node` | `== keyed points, shared Dict (N=1000000): 1 tries, 1000000 keys, 169162 nodes, 21.4 node B/key, 6.91 children/node` | `== keyed points, shared Dict (N=1000000): 1 tries, 1000000 keys, 168792 nodes, 21.4 node B/key, 6.92 children/node` |  |
| `sparse (1-2 children)` | `56.1% dense (missing <= 2) 0.6% leaf nodes 0.0%` | `56.2% dense (missing <= 2) 0.6% leaf nodes 0.0%` | `56.1% dense (missing <= 2) 0.6% leaf nodes 0.0%` |  |
| `children` | `1:0.0% 2:56.1% 3-4:4.6% 5-8:2.1% 9-16:29.5% 17-32:7.1% 33-64:0.6%` | `1:0.0% 2:56.2% 3-4:4.5% 5-8:2.1% 9-16:29.6% 17-32:7.1% 33-64:0.6%` | `1:0.0% 2:56.1% 3-4:4.5% 5-8:2.1% 9-16:29.6% 17-32:7.1% 33-64:0.6%` |  |
| `prefix len` | `0:99.1% 1:0.8% 2:0.0%` | `0:99.1% 1:0.9% 2:0.0%` | `0:99.1% 1:0.9% 2:0.0%` |  |
| `no prefix` | `99.1%, all-zero prefix 0.0% of nodes` | `99.1%, all-zero prefix 0.0% of nodes` | `99.1%, all-zero prefix 0.0% of nodes` |  |
| `full` | `1041, missing-1 0, missing-2 0` | `1041, missing-1 0, missing-2 0` | `1041, missing-1 0, missing-2 0` |  |
| `(b) n/a at WIDTH=6: the bitmap alone is` | `64 bits` | `64 bits` | `64 bits` |  |
| `(c) bitmap-free one-word header:` | `1041 dense + 94761 list nodes, saves 3.6%` | `1041 dense + 95063 list nodes, saves 3.6%` | `1041 dense + 94614 list nodes, saves 3.6%` |  |
| `(a) L1 expanded child:` | `52068 parents fold 100632 children, saves 9.3% (largest parent 648 B)` | `52030 parents fold 100732 children, saves 9.3% (largest parent 640 B)` | `51911 parents fold 100411 children, saves 9.3% (largest parent 680 B)` |  |
| `(a) L2 inline pair:` | `50637 parents fold 94427 children, saves 12.2% (largest parent 592 B)` | `50697 parents fold 94706 children, saves 12.3% (largest parent 560 B)` | `50499 parents fold 94287 children, saves 12.2% (largest parent 560 B)` |  |
| `inline:` | `1000000 keys (100.0%) in 167953 nodes` | `1000000 keys (100.0%) in 168121 nodes` | `1000000 keys (100.0%) in 167752 nodes` |  |
| `node bytes: headers` | `12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),` | `12.6% (2.71 B/key), datamap 6.3% (1.34), inline entries 74.7% (16.00), child pointers 6.3% (1.35),` | `12.6% (2.70 B/key), datamap 6.3% (1.34), inline entries 74.8% (16.00), child pointers 6.3% (1.35),` |  |
| `deepest entries` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` | `0.0% (0.00), bucket masks 0.0% (0.00); buckets (outside node B/key) 0 B` |  |
| `(o) node bytes as malloc chunks` | `23.02 B/key (+7.6%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.85 B/key (-2.6% vs node B/key); with a 12-byte header too 20.60 B/key (-3.8% vs node B/key, 0 of 168994 nodes wide)` | `23.02 B/key (+7.6%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.86 B/key (-2.6% vs node B/key); with a 12-byte header too 20.60 B/key (-3.8% vs node B/key, 0 of 169162 nodes wide)` | `23.00 B/key (+7.5%: a header-free region saves 7.0% of them); separately, raw node bytes with 4-byte child offsets ((d) padded per node) 20.84 B/key (-2.6% vs node B/key); with a 12-byte header too 20.59 B/key (-3.7% vs node B/key, 0 of 168792 nodes wide)` |  |
| `(d)` | `4-byte child words: 168993 words, saves 3.2%` | `4-byte child words: 169161 words, saves 3.2%` | `4-byte child words: 168791 words, saves 3.2%` |  |
| `(e) variable-width child offsets:` | `53484 nodes, saves 3.3% (no width tag counted)` | `53445 nodes, saves 3.3% (no width tag counted)` | `53296 nodes, saves 3.3% (no width tag counted)` |  |
| `width` | `1B:0.0% 2B:0.1% 3B:26.6% 4B:73.3%` | `1B:0.0% 2B:0.1% 3B:26.1% 4B:73.8%` | `1B:0.0% 2B:0.1% 3B:26.4% 4B:73.5%` |  |
| `(f) inline key suffix: n/a for` | `168994 keyed nodes (the stored word is the key; its path, the hash, is not stored)` | `169162 keyed nodes (the stored word is the key; its path, the hash, is not stored)` | `168792 keyed nodes (the stored word is the key; its path, the hash, is not stored)` |  |
| `(kb) buckets of` | `2..2 keys: 94427 buckets hold 188854 keys (18.9%), net saves 3.5% of node + bucket bytes (0.76 B/key; lost 0.0%)` | `2..2 keys: 94706 buckets hold 189412 keys (18.9%), net saves 3.5% of node + bucket bytes (0.76 B/key; lost 0.0%)` | `2..2 keys: 94287 buckets hold 188574 keys (18.9%), net saves 3.5% of node + bucket bytes (0.75 B/key; lost 0.0%)` |  |
| `tag bytes` | `1B:99.6% 2B:0.4% 3B:0.0%` | `1B:99.6% 2B:0.4% 3B:0.0%` | `1B:99.6% 2B:0.4% 3B:0.0%` |  |
| `(kb) buckets of` | `2..4 keys: 102070 buckets hold 212653 keys (21.3%), net saves 3.9% of node + bucket bytes (0.83 B/key; lost 0.0%)` | `2..4 keys: 102219 buckets hold 212786 keys (21.3%), net saves 3.9% of node + bucket bytes (0.83 B/key; lost 0.0%)` | `2..4 keys: 101870 buckets hold 212168 keys (21.2%), net saves 3.9% of node + bucket bytes (0.83 B/key; lost 0.0%)` |  |
| `tag bytes` | `1B:99.5% 2B:0.5% 3B:0.0%` | `1B:99.5% 2B:0.5% 3B:0.0%` | `1B:99.6% 2B:0.4% 3B:0.0%` |  |
| `(kb) buckets of` | `2..8 keys: 103441 buckets hold 226477 keys (22.6%), net saves 4.0% of node + bucket bytes (0.86 B/key; lost 0.0%)` | `2..8 keys: 103604 buckets hold 226610 keys (22.7%), net saves 4.0% of node + bucket bytes (0.86 B/key; lost 0.0%)` | `2..8 keys: 103214 buckets hold 226028 keys (22.6%), net saves 4.0% of node + bucket bytes (0.86 B/key; lost 0.0%)` |  |
| `tag bytes` | `1B:99.4% 2B:0.6% 3B:0.0%` | `1B:99.4% 2B:0.6% 3B:0.0%` | `1B:99.4% 2B:0.6% 3B:0.0%` |  |
| `(kb) buckets of` | `2..16 keys: 97615 buckets hold 658424 keys (65.8%), net saves 8.4% of node + bucket bytes (1.80 B/key; lost 0.0%)` | `2..16 keys: 97359 buckets hold 659339 keys (65.9%), net saves 8.5% of node + bucket bytes (1.81 B/key; lost 0.0%)` | `2..16 keys: 97701 buckets hold 658507 keys (65.9%), net saves 8.4% of node + bucket bytes (1.79 B/key; lost 0.0%)` |  |
| `tag bytes` | `1B:88.3% 2B:11.7% 3B:0.1% 4B:0.0%` | `1B:88.0% 2B:11.9% 3B:0.1%` | `1B:88.4% 2B:11.6% 3B:0.1%` |  |

## bench_regex

Regex scan speed.

Source: [Linux](linux/report.md) line 1270; [Windows](windows/report.md) line 1176; [macOS](macos/report.md) line 1262.

| Row | Linux | Windows | macOS | Notes |
|---|---|---|---|---|
| `bench_regex:` | `1000000-byte subjects, best of 5` | `1000000-byte subjects, best of 5` | `1000000-byte subjects, best of 5` |  |
| **`row ns/byte matched`** | |  |  |  |
| `literal-run, group` | `0 only 10.93 1000000` | `0 only 21.50 1000000` | `0 only 10.26 1000000` |  |
| `alternation*, group` | `0 only 9.80 1000000` | `0 only 20.61 1000000` | `0 only 12.08 1000000` |  |
| `class+digits, group` | `0 only 11.85 999999` | `0 only 22.28 999999` | `0 only 9.57 999999` |  |
| `non-quantified groups` | `27.78 1000000` | `48.16 1000000` | `22.17 1000000` |  |
| `quantified group (ab)+` | `13.15 1000000` | `20.96 1000000` | `10.55 1000000` |  |
| `quantified group (\d+)(,\d+)*` | `19.36 1000000` | `35.53 1000000` | `14.92 1000000` |  |
| `nested quantified ((a\|b)c)*` | `17.35 1000000` | `31.18 1000000` | `16.58 1000000` |  |
| `scanner (3 rules)` | `13.57 1000000` | `28.12 1000000` | `14.68 1000000` |  |

## bench_served_dict

Served vs shared Dict.

Source: [Linux](linux/report.md) line 1285; [Windows](windows/report.md) line 1191; [macOS](macos/report.md) line 1277.

| Row | Linux | Windows | macOS | Notes |
|---|---|---|---|---|
| `tasks per client scheduler:` | `1` | `1` | `1` |  |
| **`inbox: lanes`** | |  |  |  |
| **`qos: USER_INTERACTIVE on every engine thread (no pinning)`** | |  |  | not on Linux, Windows |
| `served_dict round1 shared S=1 read=95% uniform ops/s` | - | - | `23281321 p50 40 p99 120 p99.9 160 ns scheduler ops/s min 23281321 max 23281321` | not on Linux, Windows |
| `served_dict round2 shared S=1 read=95% uniform ops/s` | - | - | `23291839 p50 40 p99 120 p99.9 160 ns scheduler ops/s min 23291839 max 23291839` | not on Linux, Windows |
| `served_dict round3 shared S=1 read=95% uniform ops/s` | - | - | `23273611 p50 40 p99 120 p99.9 160 ns scheduler ops/s min 23273611 max 23273611` | not on Linux, Windows |
| `served_dict summary shared S=1 read=95% uniform ops/s median` | - | - | `23281321 min 23273611 max 23291839 p99.9 median 160 ns rounds 3` | not on Linux, Windows |
| `served_dict round1 served S=1 read=95% uniform ops/s` | - | - | `2688746 p50 320 p99 448 p99.9 576 ns scheduler ops/s min 2688746 max 2688746` | not on Linux, Windows |
| `served_dict round2 served S=1 read=95% uniform ops/s` | - | - | `2708765 p50 320 p99 448 p99.9 576 ns scheduler ops/s min 2708765 max 2708765` | not on Linux, Windows |
| `served_dict round3 served S=1 read=95% uniform ops/s` | - | - | `2851894 p50 320 p99 448 p99.9 576 ns scheduler ops/s min 2851894 max 2851894` | not on Linux, Windows |
| `served_dict summary served S=1 read=95% uniform ops/s median` | - | - | `2708765 min 2688746 max 2851894 p99.9 median 576 ns rounds 3` | not on Linux, Windows |
| `served_dict round1 shared S=1 read=5% uniform ops/s` | - | - | `6468897 p50 120 p99 160 p99.9 3072 ns scheduler ops/s min 6468897 max 6468897` | not on Linux, Windows |
| `served_dict round2 shared S=1 read=5% uniform ops/s` | - | - | `6465614 p50 120 p99 160 p99.9 3072 ns scheduler ops/s min 6465614 max 6465614` | not on Linux, Windows |
| `served_dict round3 shared S=1 read=5% uniform ops/s` | - | - | `6453693 p50 120 p99 160 p99.9 3072 ns scheduler ops/s min 6453693 max 6453693` | not on Linux, Windows |
| `served_dict summary shared S=1 read=5% uniform ops/s median` | - | - | `6465614 min 6453693 max 6468897 p99.9 median 3072 ns rounds 3` | not on Linux, Windows |
| `served_dict round1 served S=1 read=5% uniform ops/s` | - | - | `2827867 p50 320 p99 416 p99.9 576 ns scheduler ops/s min 2827867 max 2827867` | not on Linux, Windows |
| `served_dict round2 served S=1 read=5% uniform ops/s` | - | - | `2836329 p50 320 p99 416 p99.9 576 ns scheduler ops/s min 2836329 max 2836329` | not on Linux, Windows |
| `served_dict round3 served S=1 read=5% uniform ops/s` | - | - | `2840871 p50 320 p99 416 p99.9 576 ns scheduler ops/s min 2840871 max 2840871` | not on Linux, Windows |
| `served_dict summary served S=1 read=5% uniform ops/s median` | - | - | `2836329 min 2827867 max 2840871 p99.9 median 576 ns rounds 3` | not on Linux, Windows |
| `served_dict round1 shared S=2 read=95% uniform ops/s` | - | - | `35090492 p50 40 p99 240 p99.9 320 ns scheduler ops/s min 17498143 max 17592348` | not on Linux, Windows |
| `served_dict round2 shared S=2 read=95% uniform ops/s` | - | - | `35134270 p50 40 p99 240 p99.9 320 ns scheduler ops/s min 17494459 max 17639811` | not on Linux, Windows |
| `served_dict round3 shared S=2 read=95% uniform ops/s` | - | - | `35130310 p50 40 p99 240 p99.9 320 ns scheduler ops/s min 17486548 max 17643762` | not on Linux, Windows |
| `served_dict summary shared S=2 read=95% uniform ops/s median` | - | - | `35130310 min 35090492 max 35134270 p99.9 median 320 ns rounds 3` | not on Linux, Windows |
| `served_dict round1 served S=2 read=95% uniform ops/s` | - | - | `3496824 p50 512 p99 768 p99.9 1152 ns scheduler ops/s min 1742245 max 1754579` | not on Linux, Windows |
| `served_dict round2 served S=2 read=95% uniform ops/s` | - | - | `3486784 p50 512 p99 768 p99.9 1152 ns scheduler ops/s min 1734424 max 1752359` | not on Linux, Windows |
| `served_dict round3 served S=2 read=95% uniform ops/s` | - | - | `3482640 p50 512 p99 768 p99.9 1152 ns scheduler ops/s min 1713078 max 1769562` | not on Linux, Windows |
| `served_dict summary served S=2 read=95% uniform ops/s median` | - | - | `3486784 min 3482640 max 3496824 p99.9 median 1152 ns rounds 3` | not on Linux, Windows |
| `served_dict round1 shared S=2 read=5% uniform ops/s` | - | - | `6628290 p50 240 p99 448 p99.9 20480 ns scheduler ops/s min 3313251 max 3315039` | not on Linux, Windows |
| `served_dict round2 shared S=2 read=5% uniform ops/s` | - | - | `6659876 p50 240 p99 448 p99.9 20480 ns scheduler ops/s min 3329298 max 3330578` | not on Linux, Windows |
| `served_dict round3 shared S=2 read=5% uniform ops/s` | - | - | `6635219 p50 240 p99 448 p99.9 20480 ns scheduler ops/s min 3310449 max 3324770` | not on Linux, Windows |
| `served_dict summary shared S=2 read=5% uniform ops/s median` | - | - | `6635219 min 6628290 max 6659876 p99.9 median 20480 ns rounds 3` | not on Linux, Windows |
| `served_dict round1 served S=2 read=5% uniform ops/s` | - | - | `3487872 p50 512 p99 768 p99.9 1152 ns scheduler ops/s min 1725734 max 1762138` | not on Linux, Windows |
| `served_dict round2 served S=2 read=5% uniform ops/s` | - | - | `3483398 p50 512 p99 768 p99.9 1152 ns scheduler ops/s min 1723911 max 1759486` | not on Linux, Windows |
| `served_dict round3 served S=2 read=5% uniform ops/s` | - | - | `3485561 p50 512 p99 768 p99.9 1152 ns scheduler ops/s min 1692649 max 1792912` | not on Linux, Windows |
| `served_dict summary served S=2 read=5% uniform ops/s median` | - | - | `3485561 min 3483398 max 3487872 p99.9 median 1152 ns rounds 3` | not on Linux, Windows |
| `served_dict round1 shared S=4 read=95% uniform ops/s` | - | - | `57494124 p50 40 p99 288 p99.9 448 ns scheduler ops/s min 14306777 max 14424172` | not on Linux, Windows |
| `served_dict round2 shared S=4 read=95% uniform ops/s` | - | - | `57064791 p50 40 p99 320 p99.9 480 ns scheduler ops/s min 14135029 max 14421773` | not on Linux, Windows |
| `served_dict round3 shared S=4 read=95% uniform ops/s` | - | - | `57080547 p50 40 p99 320 p99.9 480 ns scheduler ops/s min 14056868 max 14511757` | not on Linux, Windows |
| `served_dict summary shared S=4 read=95% uniform ops/s median` | - | - | `57080547 min 57064791 max 57494124 p99.9 median 480 ns rounds 3` | not on Linux, Windows |
| `served_dict round1 served S=4 read=95% uniform ops/s` | - | - | `5691078 p50 576 p99 1024 p99.9 1536 ns scheduler ops/s min 1379981 max 1463584` | not on Linux, Windows |
| `served_dict round2 served S=4 read=95% uniform ops/s` | - | - | `5704966 p50 576 p99 1024 p99.9 1408 ns scheduler ops/s min 1385880 max 1470601` | not on Linux, Windows |
| `served_dict round3 served S=4 read=95% uniform ops/s` | - | - | `5683581 p50 576 p99 1152 p99.9 1536 ns scheduler ops/s min 1385629 max 1469946` | not on Linux, Windows |
| `served_dict summary served S=4 read=95% uniform ops/s median` | - | - | `5691078 min 5683581 max 5704966 p99.9 median 1536 ns rounds 3` | not on Linux, Windows |
| `served_dict round1 shared S=4 read=5% uniform ops/s` | - | - | `7615836 p50 416 p99 1024 p99.9 26624 ns scheduler ops/s min 1666492 max 2131196` | not on Linux, Windows |
| `served_dict round2 shared S=4 read=5% uniform ops/s` | - | - | `7310135 p50 416 p99 1664 p99.9 24576 ns scheduler ops/s min 1548254 max 2060245` | not on Linux, Windows |
| `served_dict round3 shared S=4 read=5% uniform ops/s` | - | - | `7310925 p50 416 p99 1664 p99.9 24576 ns scheduler ops/s min 1548554 max 2073011` | not on Linux, Windows |
| `served_dict summary shared S=4 read=5% uniform ops/s median` | - | - | `7310925 min 7310135 max 7615836 p99.9 median 24576 ns rounds 3` | not on Linux, Windows |
| `served_dict round1 served S=4 read=5% uniform ops/s` | - | - | `5688246 p50 576 p99 1024 p99.9 1536 ns scheduler ops/s min 1384941 max 1458114` | not on Linux, Windows |
| `served_dict round2 served S=4 read=5% uniform ops/s` | - | - | `5699040 p50 576 p99 1024 p99.9 1408 ns scheduler ops/s min 1384080 max 1481345` | not on Linux, Windows |
| `served_dict round3 served S=4 read=5% uniform ops/s` | - | - | `5680983 p50 576 p99 1024 p99.9 1536 ns scheduler ops/s min 1387517 max 1463352` | not on Linux, Windows |
| `served_dict summary served S=4 read=5% uniform ops/s median` | - | - | `5688246 min 5680983 max 5699040 p99.9 median 1536 ns rounds 3` | not on Linux, Windows |
| `served_dict round1 shared S=1 read=95% uniform ops/s` | `14753592 p50 40 p99 160 p99.9 320 ns scheduler ops/s min 14753592 max 14753592` | `9376707 p50 96 p99 288 p99.9 384 ns scheduler ops/s min 9376707 max 9376707` | - | not on macOS |
| `served_dict round2 shared S=1 read=95% uniform ops/s` | `15116053 p50 40 p99 160 p99.9 192 ns scheduler ops/s min 15116053 max 15116053` | `9386955 p50 96 p99 288 p99.9 384 ns scheduler ops/s min 9386955 max 9386955` | - | not on macOS |
| `served_dict round3 shared S=1 read=95% uniform ops/s` | `15083565 p50 40 p99 160 p99.9 208 ns scheduler ops/s min 15083565 max 15083565` | `9412557 p50 96 p99 288 p99.9 384 ns scheduler ops/s min 9412557 max 9412557` | - | not on macOS |
| `served_dict summary shared S=1 read=95% uniform ops/s median` | `15083565 min 14753592 max 15116053 p99.9 median 208 ns rounds 3` | `9386955 min 9376707 max 9412557 p99.9 median 384 ns rounds 3` | - | not on macOS |
| `served_dict round1 served S=1 read=95% uniform ops/s` | `2609924 p50 320 p99 384 p99.9 640 ns scheduler ops/s min 2609924 max 2609924` | `1742914 p50 480 p99 576 p99.9 640 ns scheduler ops/s min 1742914 max 1742914` | - | not on macOS |
| `served_dict round2 served S=1 read=95% uniform ops/s` | `2609100 p50 320 p99 416 p99.9 640 ns scheduler ops/s min 2609100 max 2609100` | `1766203 p50 480 p99 640 p99.9 640 ns scheduler ops/s min 1766203 max 1766203` | - | not on macOS |
| `served_dict round3 served S=1 read=95% uniform ops/s` | `2573177 p50 320 p99 352 p99.9 640 ns scheduler ops/s min 2573177 max 2573177` | `1766571 p50 480 p99 640 p99.9 768 ns scheduler ops/s min 1766571 max 1766571` | - | not on macOS |
| `served_dict summary served S=1 read=95% uniform ops/s median` | `2609100 min 2573177 max 2609924 p99.9 median 640 ns rounds 3` | `1766203 min 1742914 max 1766571 p99.9 median 640 ns rounds 3` | - | not on macOS |
| `served_dict round1 shared S=1 read=5% uniform ops/s` | `5058780 p50 160 p99 208 p99.9 2816 ns scheduler ops/s min 5058780 max 5058780` | `2809918 p50 288 p99 384 p99.9 5120 ns scheduler ops/s min 2809918 max 2809918` | - | not on macOS |
| `served_dict round2 shared S=1 read=5% uniform ops/s` | `5016045 p50 160 p99 208 p99.9 2816 ns scheduler ops/s min 5016045 max 5016045` | `2762857 p50 288 p99 384 p99.9 5632 ns scheduler ops/s min 2762857 max 2762857` | - | not on macOS |
| `served_dict round3 shared S=1 read=5% uniform ops/s` | `4958195 p50 160 p99 208 p99.9 4096 ns scheduler ops/s min 4958195 max 4958195` | `2784557 p50 288 p99 384 p99.9 5120 ns scheduler ops/s min 2784557 max 2784557` | - | not on macOS |
| `served_dict summary shared S=1 read=5% uniform ops/s median` | `5016045 min 4958195 max 5058780 p99.9 median 2816 ns rounds 3` | `2784557 min 2762857 max 2809918 p99.9 median 5120 ns rounds 3` | - | not on macOS |
| `served_dict round1 served S=1 read=5% uniform ops/s` | `2458841 p50 352 p99 384 p99.9 704 ns scheduler ops/s min 2458841 max 2458841` | `1683097 p50 480 p99 640 p99.9 640 ns scheduler ops/s min 1683097 max 1683097` | - | not on macOS |
| `served_dict round2 served S=1 read=5% uniform ops/s` | `2467123 p50 352 p99 416 p99.9 704 ns scheduler ops/s min 2467123 max 2467123` | `1687551 p50 480 p99 640 p99.9 640 ns scheduler ops/s min 1687551 max 1687551` | - | not on macOS |
| `served_dict round3 served S=1 read=5% uniform ops/s` | `2438054 p50 352 p99 384 p99.9 1664 ns scheduler ops/s min 2438054 max 2438054` | `1670786 p50 480 p99 640 p99.9 896 ns scheduler ops/s min 1670786 max 1670786` | - | not on macOS |
| `served_dict summary served S=1 read=5% uniform ops/s median` | `2458841 min 2438054 max 2467123 p99.9 median 704 ns rounds 3` | `1683097 min 1670786 max 1687551 p99.9 median 640 ns rounds 3` | - | not on macOS |
| `served_dict round1 shared S=2 read=95% uniform ops/s` | `23180537 p50 48 p99 224 p99.9 320 ns scheduler ops/s min 11563390 max 11617147` | `15378221 p50 96 p99 480 p99.9 640 ns scheduler ops/s min 7679258 max 7698963` | - | not on macOS |
| `served_dict round2 shared S=2 read=95% uniform ops/s` | `22981178 p50 48 p99 224 p99.9 320 ns scheduler ops/s min 11396258 max 11584920` | `15426533 p50 96 p99 480 p99.9 640 ns scheduler ops/s min 7708915 max 7717618` | - | not on macOS |
| `served_dict round3 shared S=2 read=95% uniform ops/s` | `23053643 p50 48 p99 240 p99.9 352 ns scheduler ops/s min 11499559 max 11554084` | `15426487 p50 96 p99 480 p99.9 640 ns scheduler ops/s min 7692005 max 7734481` | - | not on macOS |
| `served_dict summary shared S=2 read=95% uniform ops/s median` | `23053643 min 22981178 max 23180537 p99.9 median 320 ns rounds 3` | `15426487 min 15378221 max 15426533 p99.9 median 640 ns rounds 3` | - | not on macOS |
| `served_dict round1 served S=2 read=95% uniform ops/s` | `4467505 p50 384 p99 512 p99.9 2048 ns scheduler ops/s min 2176956 max 2290549` | `2823218 p50 576 p99 768 p99.9 960 ns scheduler ops/s min 1383975 max 1439243` | - | not on macOS |
| `served_dict round2 served S=2 read=95% uniform ops/s` | `4468178 p50 384 p99 576 p99.9 1408 ns scheduler ops/s min 2134476 max 2333702` | `2765069 p50 576 p99 768 p99.9 960 ns scheduler ops/s min 1357318 max 1407751` | - | not on macOS |
| `served_dict round3 served S=2 read=95% uniform ops/s` | `4385618 p50 384 p99 512 p99.9 1152 ns scheduler ops/s min 2165360 max 2220258` | `2776317 p50 576 p99 768 p99.9 960 ns scheduler ops/s min 1376704 max 1399613` | - | not on macOS |
| `served_dict summary served S=2 read=95% uniform ops/s median` | `4467505 min 4385618 max 4468178 p99.9 median 1408 ns rounds 3` | `2776317 min 2765069 max 2823218 p99.9 median 960 ns rounds 3` | - | not on macOS |
| `served_dict round1 shared S=2 read=5% uniform ops/s` | `5530578 p50 320 p99 512 p99.9 18432 ns scheduler ops/s min 2736747 max 2793832` | `3100475 p50 576 p99 960 p99.9 36864 ns scheduler ops/s min 1532966 max 1567509` | - | not on macOS |
| `served_dict round2 shared S=2 read=5% uniform ops/s` | `5520792 p50 320 p99 512 p99.9 18432 ns scheduler ops/s min 2741581 max 2779211` | `2906397 p50 576 p99 960 p99.9 36864 ns scheduler ops/s min 1412761 max 1493636` | - | not on macOS |
| `served_dict round3 shared S=2 read=5% uniform ops/s` | `5545929 p50 320 p99 512 p99.9 18432 ns scheduler ops/s min 2741350 max 2804579` | `3092294 p50 576 p99 960 p99.9 36864 ns scheduler ops/s min 1524266 max 1568028` | - | not on macOS |
| `served_dict summary shared S=2 read=5% uniform ops/s median` | `5530578 min 5520792 max 5545929 p99.9 median 18432 ns rounds 3` | `3092294 min 2906397 max 3100475 p99.9 median 36864 ns rounds 3` | - | not on macOS |
| `served_dict round1 served S=2 read=5% uniform ops/s` | `4197846 p50 416 p99 512 p99.9 768 ns scheduler ops/s min 2066639 max 2131207` | `2840634 p50 576 p99 768 p99.9 960 ns scheduler ops/s min 1407586 max 1433048` | - | not on macOS |
| `served_dict round2 served S=2 read=5% uniform ops/s` | `4227889 p50 416 p99 512 p99.9 832 ns scheduler ops/s min 2106887 max 2121003` | `2898453 p50 576 p99 768 p99.9 960 ns scheduler ops/s min 1441419 max 1457034` | - | not on macOS |
| `served_dict round3 served S=2 read=5% uniform ops/s` | `4091557 p50 416 p99 704 p99.9 1536 ns scheduler ops/s min 2029662 max 2061895` | `2786845 p50 576 p99 768 p99.9 960 ns scheduler ops/s min 1391292 max 1395553` | - | not on macOS |
| `served_dict summary served S=2 read=5% uniform ops/s median` | `4197846 min 4091557 max 4227889 p99.9 median 832 ns rounds 3` | `2840634 min 2786845 max 2898453 p99.9 median 960 ns rounds 3` | - | not on macOS |
| `served_dict round1 shared S=4 read=95% uniform ops/s` | `38538445 p50 64 p99 320 p99.9 448 ns scheduler ops/s min 9570743 max 9718446` | `26917928 p50 96 p99 576 p99.9 768 ns scheduler ops/s min 6718284 max 6742344` | - | not on macOS |
| `served_dict round2 shared S=4 read=95% uniform ops/s` | `38121056 p50 64 p99 320 p99.9 512 ns scheduler ops/s min 9417119 max 9610899` | `24941519 p50 96 p99 640 p99.9 1024 ns scheduler ops/s min 5443447 max 6933120` | - | not on macOS |
| `served_dict round3 shared S=4 read=95% uniform ops/s` | `36560387 p50 64 p99 384 p99.9 768 ns scheduler ops/s min 8654303 max 9401008` | `26406196 p50 96 p99 576 p99.9 896 ns scheduler ops/s min 6523053 max 6665331` | - | not on macOS |
| `served_dict summary shared S=4 read=95% uniform ops/s median` | `38121056 min 36560387 max 38538445 p99.9 median 512 ns rounds 3` | `26406196 min 24941519 max 26917928 p99.9 median 896 ns rounds 3` | - | not on macOS |
| `served_dict round1 served S=4 read=95% uniform ops/s` | `6824580 p50 512 p99 832 p99.9 11264 ns scheduler ops/s min 1603703 max 1795203` | `4366947 p50 768 p99 1280 p99.9 2816 ns scheduler ops/s min 1037515 max 1116351` | - | not on macOS |
| `served_dict round2 served S=4 read=95% uniform ops/s` | `7096956 p50 512 p99 768 p99.9 1664 ns scheduler ops/s min 1723036 max 1869055` | `4489118 p50 768 p99 1152 p99.9 2816 ns scheduler ops/s min 1071831 max 1160285` | - | not on macOS |
| `served_dict round3 served S=4 read=95% uniform ops/s` | `6974193 p50 512 p99 832 p99.9 1536 ns scheduler ops/s min 1684724 max 1807956` | `4412808 p50 768 p99 1280 p99.9 2816 ns scheduler ops/s min 1059085 max 1120880` | - | not on macOS |
| `served_dict summary served S=4 read=95% uniform ops/s median` | `6974193 min 6824580 max 7096956 p99.9 median 1664 ns rounds 3` | `4412808 min 4366947 max 4489118 p99.9 median 2816 ns rounds 3` | - | not on macOS |
| `served_dict round1 shared S=4 read=5% uniform ops/s` | `7239377 p50 480 p99 896 p99.9 20480 ns scheduler ops/s min 1779894 max 1838771` | `3807240 p50 896 p99 2048 p99.9 36864 ns scheduler ops/s min 924038 max 984957` | - | not on macOS |
| `served_dict round2 shared S=4 read=5% uniform ops/s` | `7247898 p50 480 p99 896 p99.9 20480 ns scheduler ops/s min 1791880 max 1828485` | `3744417 p50 896 p99 2048 p99.9 40960 ns scheduler ops/s min 890687 max 954911` | - | not on macOS |
| `served_dict round3 shared S=4 read=5% uniform ops/s` | `6949365 p50 480 p99 1408 p99.9 20480 ns scheduler ops/s min 1722046 max 1763004` | `3824457 p50 896 p99 1920 p99.9 40960 ns scheduler ops/s min 934236 max 976457` | - | not on macOS |
| `served_dict summary shared S=4 read=5% uniform ops/s median` | `7239377 min 6949365 max 7247898 p99.9 median 20480 ns rounds 3` | `3807240 min 3744417 max 3824457 p99.9 median 40960 ns rounds 3` | - | not on macOS |
| `served_dict round1 served S=4 read=5% uniform ops/s` | `7095123 p50 512 p99 768 p99.9 1408 ns scheduler ops/s min 1739579 max 1822181` | `4321281 p50 768 p99 1280 p99.9 3072 ns scheduler ops/s min 1018513 max 1167684` | - | not on macOS |
| `served_dict round2 served S=4 read=5% uniform ops/s` | `6686477 p50 512 p99 1280 p99.9 2304 ns scheduler ops/s min 1600362 max 1729347` | `4509614 p50 768 p99 1280 p99.9 2816 ns scheduler ops/s min 1057979 max 1242412` | - | not on macOS |
| `served_dict round3 served S=4 read=5% uniform ops/s` | `7059289 p50 512 p99 768 p99.9 1536 ns scheduler ops/s min 1665584 max 1855675` | `4412373 p50 768 p99 1280 p99.9 2816 ns scheduler ops/s min 1044007 max 1177310` | - | not on macOS |
| `served_dict summary served S=4 read=5% uniform ops/s median` | `7059289 min 6686477 max 7095123 p99.9 median 1536 ns rounds 3` | `4412373 min 4321281 max 4509614 p99.9 median 2816 ns rounds 3` | - | not on macOS |

## bench_shared_coll

Shared collections through the language.

Source: [Linux](linux/report.md) line 1340; Windows: not in its report; [macOS](macos/report.md) line 1333.

| Row | Linux | Windows | macOS | Notes |
|---|---|---|---|---|
| **`# Shared collections through the language (bench/shared_coll)`** | |  |  |  |
| `` Profile `report`, build `build-rel`. `` | `1-minute load at run start: min 1.97, max 7.25; at the end 6.55. A row measured above load 1 is not an idle-box number.` | - | `1-minute load at run start: min 2.51, max 13.67; at the end 9.61. A row measured above load 1 is not an idle-box number.` |  |
| **`## Speed (Mops/s, best of the trials ± spread)`** | |  |  |  |
| **`` W = S client tasks, one per scheduler. `served` is the served Dict (every op one message to its owner task, gitea #1189), `sv/sh` it over the shared Dict; `ratio` is the shared Dict over the best control (owner or batching owner) at the same S; `active` counts the schedulers whose slice time reached a tenth of the busiest one's in the shared Dict run (VELO_SCHEDSTATS). The floor rows are one task: a local `Dict` and a `shared Dict`. ``** | |  |  |  |
| **`### native, rand keys`** | |  |  |  |
| **`\| mix \| S \| shared Dict \| served \| sv/sh \| owner \| batch (B=64) \| ratio \| active \|`** | |  |  |  |
| (starts `99`, #1) | `99 \| Dict floor \| 53.55 \| \| \| \| \| \|` | - | `99 \| Dict floor \| 48.46 \| \| \| \| \| \|` |  |
| (starts `99`, #2) | `99 \| shared Dict floor \| 42.45 \| \| \| \| \| \|` | - | `99 \| shared Dict floor \| 51.33 \| \| \| \| \| \|` |  |
| (starts `99`, #3) | `99 \| 1 \| 42.67 \| 3.03 \| 0.07x \| 2.74 \| 25.51 \| 1.7x \| 1/1` | - | `99 \| 1 \| 51.96 \| 7.87 \| 0.15x \| 6.54 \| 44.17 \| 1.2x \| 1/1` |  |
| (starts `99`, #4) | `99 \| 8 \| 136.26 \| 4.36 \| 0.03x \| 1.90 \| 25.64 \| 5.3x \| 8/8` | - | `99 \| 8 \| 180.61 \| 3.63 \| 0.02x \| 0.89 \| 32.19 \| 5.6x \| 8/8` |  |
| (starts `99`, #5) | `99 \| 32 \| 152.54 \| 1.89 \| 0.01x \| 1.33 \| 17.52 \| 8.7x \| 32/32` | - | `99 \| 32 \| 195.93 \| 3.37 \| 0.02x \| 0.27 \| 9.15 \| 21.4x \| 32/32` |  |
| (starts `90`, #1) | `90 \| Dict floor \| 48.57 \| \| \| \| \| \|` | - | `90 \| Dict floor \| 54.75 \| \| \| \| \| \|` |  |
| (starts `90`, #2) | `90 \| shared Dict floor \| 29.75 \| \| \| \| \| \|` | - | `90 \| shared Dict floor \| 35.48 \| \| \| \| \| \|` |  |
| (starts `90`, #3) | `90 \| 1 \| 29.85 \| 3.05 \| 0.10x \| 2.63 \| 24.03 \| 1.2x \| 1/1` | - | `90 \| 1 \| 35.45 \| 7.84 \| 0.22x \| 6.41 \| 39.91 \| 0.9x \| 1/1` |  |
| (starts `90`, #4) | `90 \| 8 \| 39.02 \| 3.29 \| 0.08x \| 1.18 \| 18.09 \| 2.2x \| 8/8` | - | `90 \| 8 \| 49.86 \| 3.59 \| 0.07x \| 0.99 \| 16.86 \| 3.0x \| 8/8` |  |
| (starts `90`, #5) | `90 \| 32 \| 33.59 \| 1.18 \| 0.04x \| 1.39 \| 9.75 \| 3.4x \| 32/32` | - | `90 \| 32 \| 39.92 \| 2.95 \| 0.07x \| 0.23 \| 8.35 \| 4.8x \| 32/32` |  |
| (starts `50`, #1) | `50 \| Dict floor \| 36.79 \| \| \| \| \| \|` | - | `50 \| Dict floor \| 41.16 \| \| \| \| \| \|` |  |
| (starts `50`, #2) | `50 \| shared Dict floor \| 12.81 \| \| \| \| \| \|` | - | `50 \| shared Dict floor \| 14.97 \| \| \| \| \| \|` |  |
| (starts `50`, #3) | `50 \| 1 \| 13.31 \| 3.05 \| 0.23x \| 2.61 \| 20.16 \| 0.7x \| 1/1` | - | `50 \| 1 \| 14.74 \| 7.62 \| 0.52x \| 6.00 \| 31.07 \| 0.5x \| 1/1` |  |
| (starts `50`, #4) | `50 \| 8 \| 7.81 \| 3.33 \| 0.43x \| 1.53 \| 8.13 \| 1.0x \| 8/8` | - | `50 \| 8 \| 10.44 \| 3.59 \| 0.34x \| 0.95 \| 6.11 \| 1.7x \| 8/8` |  |
| (starts `50`, #5) | `50 \| 32 \| 8.53 \| 1.16 \| 0.14x \| 1.23 \| 3.43 \| 2.5x \| 32/32` | - | `50 \| 32 \| 6.25 \| 3.38 \| 0.54x \| 0.20 \| 3.16 \| 2.0x \| 32/32` |  |
| **`### native, dense keys`** | |  |  |  |
| **`\| mix \| S \| shared Dict \| served \| sv/sh \| owner \| batch (B=64) \| ratio \| active \|`** | |  |  |  |
| (starts `99`, #1) | `99 \| Dict floor \| 86.96 \| \| \| \| \| \|` | - | `99 \| Dict floor \| 135.23 \| \| \| \| \| \|` |  |
| (starts `99`, #2) | `99 \| shared Dict floor \| 65.92 \| \| \| \| \| \|` | - | `99 \| shared Dict floor \| 88.21 \| \| \| \| \| \|` |  |
| (starts `99`, #3) | `99 \| 1 \| 66.85 \| 2.95 \| 0.04x \| 2.74 \| 29.08 \| 2.3x \| 1/1` | - | `99 \| 1 \| 88.45 \| 7.79 \| 0.09x \| 6.54 \| 53.88 \| 1.6x \| 1/1` |  |
| (starts `99`, #4) | `99 \| 8 \| 184.51 \| 3.55 \| 0.02x \| 1.75 \| 28.58 \| 6.5x \| 8/8` | - | `99 \| 8 \| 265.29 \| 3.63 \| 0.01x \| 0.98 \| 35.09 \| 7.6x \| 8/8` |  |
| (starts `99`, #5) | `99 \| 32 \| 163.52 \| 1.17 \| 0.01x \| 2.01 \| 23.04 \| 7.1x \| 32/32` | - | `99 \| 32 \| 274.31 \| 3.30 \| 0.01x \| 0.40 \| 9.49 \| 28.9x \| 32/32` |  |
| (starts `90`, #1) | `90 \| Dict floor \| 71.98 \| \| \| \| \| \|` | - | `90 \| Dict floor \| 104.87 \| \| \| \| \| \|` |  |
| (starts `90`, #2) | `90 \| shared Dict floor \| 43.53 \| \| \| \| \| \|` | - | `90 \| shared Dict floor \| 54.56 \| \| \| \| \| \|` |  |
| (starts `90`, #3) | `90 \| 1 \| 44.27 \| 3.07 \| 0.07x \| 2.69 \| 27.53 \| 1.6x \| 1/1` | - | `90 \| 1 \| 54.46 \| 7.77 \| 0.14x \| 6.39 \| 50.61 \| 1.1x \| 1/1` |  |
| (starts `90`, #4) | `90 \| 8 \| 35.91 \| 3.86 \| 0.11x \| 1.90 \| 19.07 \| 1.9x \| 8/8` | - | `90 \| 8 \| 52.14 \| 3.59 \| 0.07x \| 0.96 \| 18.53 \| 2.8x \| 8/8` |  |
| (starts `90`, #5) | `90 \| 32 \| 21.87 \| 1.47 \| 0.07x \| 1.72 \| 10.03 \| 2.2x \| 32/32` | - | `90 \| 32 \| 23.97 \| 3.41 \| 0.14x \| 0.23 \| 8.42 \| 2.8x \| 32/32` |  |
| (starts `50`, #1) | `50 \| Dict floor \| 47.09 \| \| \| \| \| \|` | - | `50 \| Dict floor \| 58.81 \| \| \| \| \| \|` |  |
| (starts `50`, #2) | `50 \| shared Dict floor \| 17.66 \| \| \| \| \| \|` | - | `50 \| shared Dict floor \| 19.87 \| \| \| \| \| \|` |  |
| (starts `50`, #3) | `50 \| 1 \| 17.50 \| 3.02 \| 0.17x \| 2.57 \| 23.23 \| 0.8x \| 1/1` | - | `50 \| 1 \| 19.93 \| 7.66 \| 0.38x \| 5.94 \| 34.22 \| 0.6x \| 1/1` |  |
| (starts `50`, #4) | `50 \| 8 \| 7.91 \| 3.08 \| 0.39x \| 1.23 \| 7.14 \| 1.1x \| 8/8` | - | `50 \| 8 \| 10.64 \| 3.59 \| 0.34x \| 0.95 \| 6.20 \| 1.7x \| 8/8` |  |
| (starts `50`, #5) | `50 \| 32 \| 4.87 \| 1.13 \| 0.23x \| 1.20 \| 3.87 \| 1.3x \| 32/32` | - | `50 \| 32 \| 5.03 \| 3.15 \| 0.63x \| 0.19 \| 3.20 \| 1.6x \| 32/32` |  |
| **`### native, enum keys`** | |  |  |  |
| **`\| mix \| S \| shared Dict \| served \| sv/sh \| owner \| batch (B=64) \| ratio \| active \|`** | |  |  |  |
| (starts `99`, #1) | `99 \| Dict floor \| 79.74 \| \| \| \| \| \|` | - | `99 \| Dict floor \| 86.77 \| \| \| \| \| \|` |  |
| (starts `99`, #2) | `99 \| shared Dict floor \| 64.10 \| \| \| \| \| \|` | - | `99 \| shared Dict floor \| 93.70 \| \| \| \| \| \|` |  |
| (starts `99`, #3) | `99 \| 1 \| 66.31 \| - \| - \| 2.61 \| 26.27 \| 2.5x \| 1/1` | - | `99 \| 1 \| 92.91 \| - \| - \| 6.56 \| 51.11 \| 1.8x \| 1/1` |  |
| (starts `99`, #4) | `99 \| 8 \| 202.49 \| - \| - \| 1.68 \| 26.61 \| 7.6x \| 8/8` | - | `99 \| 8 \| 263.47 \| - \| - \| 0.88 \| 40.80 \| 6.5x \| 8/8` |  |
| (starts `99`, #5) | `99 \| 32 \| 157.85 \| - \| - \| 1.59 \| 24.99 \| 6.3x \| 32/32` | - | `99 \| 32 \| 303.65 \| - \| - \| 0.23 \| 9.87 \| 30.8x \| 32/32` |  |
| (starts `90`, #1) | `90 \| Dict floor \| 70.03 \| \| \| \| \| \|` | - | `90 \| Dict floor \| 106.18 \| \| \| \| \| \|` |  |
| (starts `90`, #2) | `90 \| shared Dict floor \| 49.27 \| \| \| \| \| \|` | - | `90 \| shared Dict floor \| 62.27 \| \| \| \| \| \|` |  |
| (starts `90`, #3) | `90 \| 1 \| 49.30 \| - \| - \| 2.67 \| 26.76 \| 1.8x \| 1/1` | - | `90 \| 1 \| 62.25 \| - \| - \| 6.55 \| 44.18 \| 1.4x \| 1/1` |  |
| (starts `90`, #4) | `90 \| 8 \| 30.72 \| - \| - \| 1.46 \| 23.07 \| 1.3x \| 8/8` | - | `90 \| 8 \| 47.15 \| - \| - \| 0.98 \| 39.30 \| 1.2x \| 8/8` |  |
| (starts `90`, #5) | `90 \| 32 \| 32.46 \| - \| - \| 1.07 \| 21.59 \| 1.5x \| 32/32` | - | `90 \| 32 \| 37.81 \| - \| - \| 0.44 \| 9.74 \| 3.9x \| 32/32` |  |
| (starts `50`, #1) | `50 \| Dict floor \| 69.03 \| \| \| \| \| \|` | - | `50 \| Dict floor \| 91.56 \| \| \| \| \| \|` |  |
| (starts `50`, #2) | `50 \| shared Dict floor \| 22.74 \| \| \| \| \| \|` | - | `50 \| shared Dict floor \| 25.98 \| \| \| \| \| \|` |  |
| (starts `50`, #3) | `50 \| 1 \| 23.38 \| - \| - \| 2.62 \| 26.13 \| 0.9x \| 1/1` | - | `50 \| 1 \| 25.86 \| - \| - \| 6.56 \| 41.39 \| 0.6x \| 1/1` |  |
| (starts `50`, #4) | `50 \| 8 \| 6.66 \| - \| - \| 1.58 \| 28.12 \| 0.2x \| 8/8` | - | `50 \| 8 \| 9.25 \| - \| - \| 0.96 \| 45.13 \| 0.2x \| 8/8` |  |
| (starts `50`, #5) | `50 \| 32 \| 6.15 \| - \| - \| 1.08 \| 18.48 \| 0.3x \| 32/32` | - | `50 \| 32 \| 5.68 \| - \| - \| 0.18 \| 9.45 \| 0.6x \| 32/32` |  |
| **`### native, str keys`** | |  |  |  |
| **`\| mix \| S \| shared Dict \| served \| sv/sh \| owner \| batch (B=64) \| ratio \| active \|`** | |  |  |  |
| (starts `99`, #1) | `99 \| Dict floor \| 31.10 \| \| \| \| \| \|` | - | `99 \| Dict floor \| 35.35 \| \| \| \| \| \|` |  |
| (starts `99`, #2) | `99 \| shared Dict floor \| 22.66 \| \| \| \| \| \|` | - | `99 \| shared Dict floor \| 25.45 \| \| \| \| \| \|` |  |
| (starts `99`, #3) | `99 \| 1 \| 22.61 \| - \| - \| 2.56 \| 18.87 \| 1.2x \| 1/1` | - | `99 \| 1 \| 25.23 \| - \| - \| 6.06 \| 30.80 \| 0.8x \| 1/1` |  |
| (starts `99`, #4) | `99 \| 8 \| 125.25 \| - \| - \| 1.92 \| 18.57 \| 6.7x \| 8/8` | - | `99 \| 8 \| 103.89 \| - \| - \| 1.00 \| 23.67 \| 4.4x \| 8/8` |  |
| (starts `99`, #5) | `99 \| 32 \| 121.50 \| - \| - \| 1.06 \| 12.46 \| 9.8x \| 32/32` | - | `99 \| 32 \| 123.31 \| - \| - \| 0.34 \| 8.89 \| 13.9x \| 32/32` |  |
| (starts `90`, #1) | `90 \| Dict floor \| 28.98 \| \| \| \| \| \|` | - | `90 \| Dict floor \| 35.24 \| \| \| \| \| \|` |  |
| (starts `90`, #2) | `90 \| shared Dict floor \| 18.01 \| \| \| \| \| \|` | - | `90 \| shared Dict floor \| 20.03 \| \| \| \| \| \|` |  |
| (starts `90`, #3) | `90 \| 1 \| 17.97 \| - \| - \| 2.57 \| 17.71 \| 1.0x \| 1/1` | - | `90 \| 1 \| 19.94 \| - \| - \| 5.96 \| 29.91 \| 0.7x \| 1/1` |  |
| (starts `90`, #4) | `90 \| 8 \| 35.05 \| - \| - \| 1.34 \| 13.82 \| 2.5x \| 8/8` | - | `90 \| 8 \| 42.98 \| - \| - \| 0.99 \| 16.65 \| 2.6x \| 8/8` |  |
| (starts `90`, #5) | `90 \| 32 \| 25.23 \| - \| - \| 1.48 \| 9.66 \| 2.6x \| 32/32` | - | `90 \| 32 \| 31.68 \| - \| - \| 0.28 \| 8.38 \| 3.8x \| 32/32` |  |
| (starts `50`, #1) | `50 \| Dict floor \| 23.97 \| \| \| \| \| \|` | - | `50 \| Dict floor \| 31.08 \| \| \| \| \| \|` |  |
| (starts `50`, #2) | `50 \| shared Dict floor \| 9.61 \| \| \| \| \| \|` | - | `50 \| shared Dict floor \| 10.75 \| \| \| \| \| \|` |  |
| (starts `50`, #3) | `50 \| 1 \| 9.51 \| - \| - \| 2.50 \| 15.30 \| 0.6x \| 1/1` | - | `50 \| 1 \| 10.79 \| - \| - \| 5.64 \| 24.17 \| 0.4x \| 1/1` |  |
| (starts `50`, #4) | `50 \| 8 \| 7.55 \| - \| - \| 1.51 \| 7.05 \| 1.1x \| 8/8` | - | `50 \| 8 \| 9.88 \| - \| - \| 0.98 \| 8.03 \| 1.2x \| 8/8` |  |
| (starts `50`, #5) | `50 \| 32 \| 6.04 \| - \| - \| 0.90 \| 3.20 \| 1.9x \| 32/32` | - | `50 \| 32 \| 4.96 \| - \| - \| 0.18 \| 4.42 \| 1.1x \| 32/32` |  |
| **`### vm, rand keys`** | |  |  |  |
| **`\| mix \| S \| shared Dict \| served \| sv/sh \| owner \| batch (B=64) \| ratio \| active \|`** | |  |  |  |
| (starts `99`, #1) | `99 \| Dict floor \| 3.22 \| \| \| \| \| \|` | - | `99 \| Dict floor \| 3.64 \| \| \| \| \| \|` |  |
| (starts `99`, #2) | `99 \| shared Dict floor \| 3.04 \| \| \| \| \| \|` | - | `99 \| shared Dict floor \| 3.40 \| \| \| \| \| \|` |  |
| (starts `99`, #3) | `99 \| 1 \| 3.03 \| 1.62 \| 0.54x \| 1.31 \| 1.95 \| 1.5x \| 1/1` | - | `99 \| 1 \| 3.39 \| 2.69 \| 0.79x \| 2.09 \| 2.61 \| 1.3x \| 1/1` |  |
| (starts `99`, #4) | `99 \| 8 \| 21.31 \| 2.04 \| 0.10x \| 0.91 \| 5.06 \| 4.2x \| 8/8` | - | `99 \| 8 \| 16.90 \| 3.21 \| 0.19x \| 0.95 \| 5.94 \| 2.8x \| 8/8` |  |
| (starts `99`, #5) | `99 \| 32 \| 32.67 \| 1.22 \| 0.04x \| 1.49 \| 5.51 \| 5.9x \| 32/32` | - | `99 \| 32 \| 22.46 \| 2.70 \| 0.12x \| 0.41 \| 5.88 \| 3.8x \| 32/32` |  |
| (starts `90`, #1) | `90 \| Dict floor \| 3.16 \| \| \| \| \| \|` | - | `90 \| Dict floor \| 3.58 \| \| \| \| \| \|` |  |
| (starts `90`, #2) | `90 \| shared Dict floor \| 2.94 \| \| \| \| \| \|` | - | `90 \| shared Dict floor \| 3.27 \| \| \| \| \| \|` |  |
| (starts `90`, #3) | `90 \| 1 \| 2.90 \| 1.65 \| 0.57x \| 1.36 \| 1.96 \| 1.5x \| 1/1` | - | `90 \| 1 \| 3.25 \| 2.67 \| 0.82x \| 2.06 \| 2.58 \| 1.3x \| 1/1` |  |
| (starts `90`, #4) | `90 \| 8 \| 17.67 \| 2.67 \| 0.15x \| 1.85 \| 4.34 \| 4.1x \| 8/8` | - | `90 \| 8 \| 14.63 \| 3.23 \| 0.22x \| 1.01 \| 5.15 \| 2.8x \| 8/8` |  |
| (starts `90`, #5) | `90 \| 32 \| 17.12 \| 1.95 \| 0.11x \| 1.14 \| 4.59 \| 3.7x \| 32/32` | - | `90 \| 32 \| 18.10 \| 2.89 \| 0.16x \| 0.33 \| 4.39 \| 4.1x \| 32/32` |  |
| (starts `50`, #1) | `50 \| Dict floor \| 2.96 \| \| \| \| \| \|` | - | `50 \| Dict floor \| 3.32 \| \| \| \| \| \|` |  |
| (starts `50`, #2) | `50 \| shared Dict floor \| 2.54 \| \| \| \| \| \|` | - | `50 \| shared Dict floor \| 2.82 \| \| \| \| \| \|` |  |
| (starts `50`, #3) | `50 \| 1 \| 2.53 \| 1.64 \| 0.65x \| 1.31 \| 1.82 \| 1.4x \| 1/1` | - | `50 \| 1 \| 2.81 \| 2.62 \| 0.93x \| 1.98 \| 2.45 \| 1.2x \| 1/1` |  |
| (starts `50`, #4) | `50 \| 8 \| 7.22 \| 1.96 \| 0.27x \| 1.43 \| 3.28 \| 2.2x \| 8/8` | - | `50 \| 8 \| 8.81 \| 3.21 \| 0.36x \| 0.86 \| 3.12 \| 2.8x \| 8/8` |  |
| (starts `50`, #5) | `50 \| 32 \| 5.91 \| 1.26 \| 0.21x \| 0.69 \| 2.44 \| 2.4x \| 32/32` | - | `50 \| 32 \| 7.55 \| 2.65 \| 0.35x \| 0.22 \| 1.86 \| 4.1x \| 32/32` |  |
| **`### vm, dense keys`** | |  |  |  |
| **`\| mix \| S \| shared Dict \| served \| sv/sh \| owner \| batch (B=64) \| ratio \| active \|`** | |  |  |  |
| (starts `99`, #1) | `99 \| Dict floor \| 3.56 \| \| \| \| \| \|` | - | `99 \| Dict floor \| 4.09 \| \| \| \| \| \|` |  |
| (starts `99`, #2) | `99 \| shared Dict floor \| 3.40 \| \| \| \| \| \|` | - | `99 \| shared Dict floor \| 3.95 \| \| \| \| \| \|` |  |
| (starts `99`, #3) | `99 \| 1 \| 3.42 \| 1.67 \| 0.49x \| 1.42 \| 2.11 \| 1.6x \| 1/1` | - | `99 \| 1 \| 3.95 \| 2.92 \| 0.74x \| 2.19 \| 2.77 \| 1.4x \| 1/1` |  |
| (starts `99`, #4) | `99 \| 8 \| 24.28 \| 3.51 \| 0.14x \| 1.58 \| 5.09 \| 4.8x \| 8/8` | - | `99 \| 8 \| 18.69 \| 3.27 \| 0.17x \| 0.85 \| 6.04 \| 3.1x \| 8/8` |  |
| (starts `99`, #5) | `99 \| 32 \| 36.67 \| 1.17 \| 0.03x \| 1.24 \| 5.00 \| 7.3x \| 32/32` | - | `99 \| 32 \| 26.28 \| 2.67 \| 0.10x \| 0.32 \| 5.97 \| 4.4x \| 32/32` |  |
| (starts `90`, #1) | `90 \| Dict floor \| 3.55 \| \| \| \| \| \|` | - | `90 \| Dict floor \| 3.97 \| \| \| \| \| \|` |  |
| (starts `90`, #2) | `90 \| shared Dict floor \| 3.28 \| \| \| \| \| \|` | - | `90 \| shared Dict floor \| 3.79 \| \| \| \| \| \|` |  |
| (starts `90`, #3) | `90 \| 1 \| 3.32 \| 1.68 \| 0.51x \| 1.40 \| 2.07 \| 1.6x \| 1/1` | - | `90 \| 1 \| 3.79 \| 2.89 \| 0.76x \| 2.20 \| 2.71 \| 1.4x \| 1/1` |  |
| (starts `90`, #4) | `90 \| 8 \| 16.72 \| 2.18 \| 0.13x \| 1.64 \| 4.37 \| 3.8x \| 8/8` | - | `90 \| 8 \| 17.29 \| 3.30 \| 0.19x \| 1.09 \| 5.33 \| 3.2x \| 8/8` |  |
| (starts `90`, #5) | `90 \| 32 \| 17.16 \| 1.31 \| 0.08x \| 0.82 \| 4.23 \| 4.1x \| 32/32` | - | `90 \| 32 \| 20.99 \| 2.61 \| 0.12x \| 0.20 \| 4.36 \| 4.8x \| 32/32` |  |
| (starts `50`, #1) | `50 \| Dict floor \| 3.17 \| \| \| \| \| \|` | - | `50 \| Dict floor \| 3.62 \| \| \| \| \| \|` |  |
| (starts `50`, #2) | `50 \| shared Dict floor \| 2.85 \| \| \| \| \| \|` | - | `50 \| shared Dict floor \| 3.28 \| \| \| \| \| \|` |  |
| (starts `50`, #3) | `50 \| 1 \| 2.85 \| 1.73 \| 0.60x \| 1.38 \| 1.96 \| 1.5x \| 1/1` | - | `50 \| 1 \| 3.24 \| 2.78 \| 0.86x \| 2.06 \| 2.56 \| 1.3x \| 1/1` |  |
| (starts `50`, #4) | `50 \| 8 \| 10.06 \| 2.80 \| 0.28x \| 1.65 \| 3.34 \| 3.0x \| 8/8` | - | `50 \| 8 \| 9.37 \| 3.26 \| 0.35x \| 0.92 \| 3.19 \| 2.9x \| 8/8` |  |
| (starts `50`, #5) | `50 \| 32 \| 4.13 \| 1.19 \| 0.29x \| 0.75 \| 2.37 \| 1.7x \| 32/32` | - | `50 \| 32 \| 4.38 \| 2.99 \| 0.68x \| 0.24 \| 1.92 \| 2.3x \| 32/32` |  |
| **`### vm, enum keys`** | |  |  |  |
| **`\| mix \| S \| shared Dict \| served \| sv/sh \| owner \| batch (B=64) \| ratio \| active \|`** | |  |  |  |
| (starts `99`, #1) | `99 \| Dict floor \| 3.45 \| \| \| \| \| \|` | - | `99 \| Dict floor \| 3.95 \| \| \| \| \| \|` |  |
| (starts `99`, #2) | `99 \| shared Dict floor \| 3.33 \| \| \| \| \| \|` | - | `99 \| shared Dict floor \| 3.94 \| \| \| \| \| \|` |  |
| (starts `99`, #3) | `99 \| 1 \| 3.38 \| - \| - \| 1.35 \| 2.08 \| 1.6x \| 1/1` | - | `99 \| 1 \| 3.92 \| - \| - \| 2.21 \| 2.80 \| 1.4x \| 1/1` |  |
| (starts `99`, #4) | `99 \| 8 \| 22.75 \| - \| - \| 1.00 \| 4.65 \| 4.9x \| 8/8` | - | `99 \| 8 \| 19.23 \| - \| - \| 0.96 \| 6.10 \| 3.2x \| 8/8` |  |
| (starts `99`, #5) | `99 \| 32 \| 36.91 \| - \| - \| 1.18 \| 5.41 \| 6.8x \| 32/32` | - | `99 \| 32 \| 25.97 \| - \| - \| 0.30 \| 6.14 \| 4.2x \| 32/32` |  |
| (starts `90`, #1) | `90 \| Dict floor \| 3.45 \| \| \| \| \| \|` | - | `90 \| Dict floor \| 3.89 \| \| \| \| \| \|` |  |
| (starts `90`, #2) | `90 \| shared Dict floor \| 3.25 \| \| \| \| \| \|` | - | `90 \| shared Dict floor \| 3.84 \| \| \| \| \| \|` |  |
| (starts `90`, #3) | `90 \| 1 \| 3.23 \| - \| - \| 1.35 \| 2.04 \| 1.6x \| 1/1` | - | `90 \| 1 \| 3.79 \| - \| - \| 2.19 \| 2.72 \| 1.4x \| 1/1` |  |
| (starts `90`, #4) | `90 \| 8 \| 17.68 \| - \| - \| 1.39 \| 4.67 \| 3.8x \| 8/8` | - | `90 \| 8 \| 17.27 \| - \| - \| 0.95 \| 5.96 \| 2.9x \| 8/8` |  |
| (starts `90`, #5) | `90 \| 32 \| 15.35 \| - \| - \| 0.92 \| 4.94 \| 3.1x \| 32/32` | - | `90 \| 32 \| 21.51 \| - \| - \| 0.26 \| 5.97 \| 3.6x \| 32/32` |  |
| (starts `50`, #1) | `50 \| Dict floor \| 3.31 \| \| \| \| \| \|` | - | `50 \| Dict floor \| 3.81 \| \| \| \| \| \|` |  |
| (starts `50`, #2) | `50 \| shared Dict floor \| 3.02 \| \| \| \| \| \|` | - | `50 \| shared Dict floor \| 3.44 \| \| \| \| \| \|` |  |
| (starts `50`, #3) | `50 \| 1 \| 2.95 \| - \| - \| 1.38 \| 2.02 \| 1.5x \| 1/1` | - | `50 \| 1 \| 3.51 \| - \| - \| 2.15 \| 2.69 \| 1.3x \| 1/1` |  |
| (starts `50`, #4) | `50 \| 8 \| 7.57 \| - \| - \| 1.18 \| 4.47 \| 1.7x \| 8/8` | - | `50 \| 8 \| 8.79 \| - \| - \| 1.16 \| 5.50 \| 1.6x \| 8/8` |  |
| (starts `50`, #5) | `50 \| 32 \| 6.61 \| - \| - \| 0.91 \| 5.34 \| 1.2x \| 32/32` | - | `50 \| 32 \| 8.10 \| - \| - \| 0.41 \| 5.85 \| 1.4x \| 32/32` |  |
| **`### vm, str keys`** | |  |  |  |
| **`\| mix \| S \| shared Dict \| served \| sv/sh \| owner \| batch (B=64) \| ratio \| active \|`** | |  |  |  |
| (starts `99`, #1) | `99 \| Dict floor \| 3.30 \| \| \| \| \| \|` | - | `99 \| Dict floor \| 3.81 \| \| \| \| \| \|` |  |
| (starts `99`, #2) | `99 \| shared Dict floor \| 3.03 \| \| \| \| \| \|` | - | `99 \| shared Dict floor \| 3.53 \| \| \| \| \| \|` |  |
| (starts `99`, #3) | `99 \| 1 \| 3.06 \| - \| - \| 1.38 \| 1.99 \| 1.5x \| 1/1` | - | `99 \| 1 \| 3.42 \| - \| - \| 2.11 \| 2.76 \| 1.2x \| 1/1` |  |
| (starts `99`, #4) | `99 \| 8 \| 18.32 \| - \| - \| 1.30 \| 4.50 \| 4.1x \| 8/8` | - | `99 \| 8 \| 16.58 \| - \| - \| 0.93 \| 5.51 \| 3.0x \| 8/8` |  |
| (starts `99`, #5) | `99 \| 32 \| 34.98 \| - \| - \| 1.02 \| 4.91 \| 7.1x \| 32/32` | - | `99 \| 32 \| 20.48 \| - \| - \| 0.33 \| 5.58 \| 3.7x \| 32/32` |  |
| (starts `90`, #1) | `90 \| Dict floor \| 3.24 \| \| \| \| \| \|` | - | `90 \| Dict floor \| 3.79 \| \| \| \| \| \|` |  |
| (starts `90`, #2) | `90 \| shared Dict floor \| 2.81 \| \| \| \| \| \|` | - | `90 \| shared Dict floor \| 3.37 \| \| \| \| \| \|` |  |
| (starts `90`, #3) | `90 \| 1 \| 2.86 \| - \| - \| 1.35 \| 1.97 \| 1.5x \| 1/1` | - | `90 \| 1 \| 3.38 \| - \| - \| 2.15 \| 2.64 \| 1.3x \| 1/1` |  |
| (starts `90`, #4) | `90 \| 8 \| 13.03 \| - \| - \| 1.62 \| 3.95 \| 3.3x \| 8/8` | - | `90 \| 8 \| 14.74 \| - \| - \| 0.92 \| 4.83 \| 3.1x \| 8/8` |  |
| (starts `90`, #5) | `90 \| 32 \| 15.81 \| - \| - \| 0.81 \| 3.87 \| 4.1x \| 32/32` | - | `90 \| 32 \| 16.27 \| - \| - \| 0.31 \| 4.11 \| 4.0x \| 32/32` |  |
| (starts `50`, #1) | `50 \| Dict floor \| 2.96 \| \| \| \| \| \|` | - | `50 \| Dict floor \| 3.37 \| \| \| \| \| \|` |  |
| (starts `50`, #2) | `50 \| shared Dict floor \| 2.43 \| \| \| \| \| \|` | - | `50 \| shared Dict floor \| 2.79 \| \| \| \| \| \|` |  |
| (starts `50`, #3) | `50 \| 1 \| 2.39 \| - \| - \| 1.29 \| 1.88 \| 1.3x \| 1/1` | - | `50 \| 1 \| 2.81 \| - \| - \| 1.95 \| 2.51 \| 1.1x \| 1/1` |  |
| (starts `50`, #4) | `50 \| 8 \| 9.28 \| - \| - \| 1.40 \| 3.05 \| 3.0x \| 8/8` | - | `50 \| 8 \| 8.61 \| - \| - \| 0.96 \| 3.04 \| 2.8x \| 8/8` |  |
| (starts `50`, #5) | `50 \| 32 \| 5.53 \| - \| - \| 0.64 \| 2.26 \| 2.4x \| 32/32` | - | `50 \| 32 \| 6.74 \| - \| - \| 0.23 \| 1.89 \| 3.6x \| 32/32` |  |
| **`## Latency (ns, p50 / p99, the lowest over the trials)`** | |  |  |  |
| `` Every op of the timed phase is bracketed by a `monotonic_ns()` pair, so each value includes one pair's cost (p50 of a bare pair: native `` | `` 22 ns, vm 50 ns). The histogram's buckets are 4 ns wide below 16 us. `batch` is one batching-owner round trip of 64 ops. del/ins exist only for the int and str key sets (an enum task owns no key to delete). `` | - | `` 2 ns, vm 42 ns). The histogram's buckets are 4 ns wide below 16 us. `batch` is one batching-owner round trip of 64 ops. del/ins exist only for the int and str key sets (an enum task owns no key to delete). `` |  |
| `### native, mix` | `99` | - | `99` |  |
| **`\| keys \| contender \| S \| get \| in_hit \| in_miss \| set \| add \| del \| ins \| batch \|`** | |  |  |  |
| `rand \| floor` | `1 \| 22 / 50 \| 22 / 50 \| 30 / 50 \| 22 / 50 \| 22 / 50 \| 110 / 182 \| 30 / 50 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 86 / 126 \| 2 / 42 \| -` |  |
| `rand \| floor_shared` | `1 \| 30 / 42 \| 30 / 42 \| 30 / 42 \| 122 / 182 \| 122 / 190 \| 110 / 170 \| 110 / 170 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 82 / 126 \| 126 / 126 \| 82 / 126 \| 82 / 126 \| -` |  |
| `rand \| shared` | `1 \| 30 / 42 \| 30 / 42 \| 30 / 42 \| 122 / 190 \| 122 / 182 \| 122 / 170 \| 110 / 170 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 82 / 126 \| 86 / 166 \| 82 / 126 \| 82 / 126 \| -` |  |
| `rand \| shared` | `8 \| 30 / 170 \| 30 / 162 \| 30 / 150 \| 210 / 750 \| 210 / 702 \| 230 / 662 \| 222 / 750 \| -` | - | `8 \| 42 / 166 \| 42 / 210 \| 42 / 166 \| 250 / 750 \| 294 / 834 \| 294 / 874 \| 294 / 834 \| -` |  |
| `rand \| shared` | `32 \| 50 / 610 \| 50 / 590 \| 50 / 542 \| 782 / 2610 \| 802 / 3010 \| 782 / 2582 \| 790 / 2590 \| -` | - | `32 \| 42 / 290 \| 42 / 290 \| 42 / 290 \| 374 / 1502 \| 374 / 1166 \| 374 / 1290 \| 374 / 1042 \| -` |  |
| `rand \| served` | `1 \| 310 / 342 \| 310 / 350 \| 322 / 350 \| 330 / 442 \| 322 / 422 \| 310 / 362 \| 330 / 390 \| -` | - | `1 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 166 / 166 \| 126 / 166 \| 126 / 166 \| -` |  |
| `rand \| served` | `8 \| 1250 / 2810 \| 1250 / 2810 \| 1250 / 2790 \| 1242 / 2990 \| 1282 / 3010 \| 1242 / 2722 \| 1270 / 2830 \| -` | - | `8 \| 2002 / 4042 \| 2002 / 4082 \| 2002 / 4002 \| 2042 / 4210 \| 2042 / 4042 \| 2002 / 3794 \| 2002 / 4126 \| -` |  |
| `rand \| served` | `32 \| 13670 / 24576 \| 13670 / 24576 \| 13670 / 24576 \| 13690 / 24576 \| 13730 / 24576 \| 13682 / 24576 \| 13662 / 24576 \| -` | - | `32 \| 2874 / 73728 \| 2874 / 73728 \| 2874 / 73728 \| 2874 / 73728 \| 2874 / 73728 \| 2918 / 73728 \| 2874 / 73728 \| -` |  |
| `rand \| owner` | `1 \| 350 / 410 \| 350 / 410 \| 362 / 422 \| 362 / 410 \| 362 / 430 \| 462 / 622 \| 382 / 450 \| -` | - | `1 \| 126 / 210 \| 126 / 210 \| 126 / 210 \| 126 / 210 \| 126 / 210 \| 250 / 334 \| 166 / 210 \| -` |  |
| `rand \| owner` | `8 \| 3470 / 9762 \| 3490 / 9790 \| 3490 / 9810 \| 3610 / 9502 \| 3502 / 9582 \| 4642 / 11842 \| 3490 / 9790 \| -` | - | `8 \| 4918 / 24576 \| 5002 / 24576 \| 4958 / 24576 \| 5250 / 24576 \| 4502 / 24576 \| 6710 / 24576 \| 4874 / 24576 \| -` |  |
| `rand \| owner` | `32 \| 14402 / 24576 \| 14410 / 24576 \| 14410 / 24576 \| 14390 / 24576 \| 14362 / 24576 \| 24576 / 40960 \| 14350 / 24576 \| -` | - | `32 \| 90112 / 303104 \| 90112 / 303104 \| 90112 / 303104 \| 73728 / 303104 \| 90112 / 303104 \| 106496 / 303104 \| 90112 / 335872 \| -` |  |
| `rand \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 1342 / 1870` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 918 / 1250` |  |
| `rand \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 9590 / 14682` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 11502 / 73728` |  |
| `rand \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 73728 / 139264` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 237568 / 319488` |  |
| `dense \| floor` | `1 \| 22 / 42 \| 22 / 42 \| 22 / 42 \| 22 / 50 \| 22 / 50 \| 102 / 130 \| 30 / 50 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 126 / 126 \| 2 / 42 \| -` |  |
| `dense \| floor_shared` | `1 \| 22 / 30 \| 22 / 42 \| 22 / 30 \| 102 / 150 \| 102 / 182 \| 102 / 162 \| 90 / 150 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 82 / 126 \| 86 / 126 \| 82 / 126 \| 82 / 86 \| -` |  |
| `dense \| shared` | `1 \| 22 / 30 \| 22 / 42 \| 22 / 30 \| 102 / 150 \| 102 / 150 \| 102 / 150 \| 90 / 142 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 82 / 126 \| 82 / 126 \| 82 / 126 \| 82 / 126 \| -` |  |
| `dense \| shared` | `8 \| 30 / 350 \| 30 / 342 \| 22 / 302 \| 430 / 1350 \| 442 / 1270 \| 450 / 1290 \| 462 / 1422 \| -` | - | `8 \| 42 / 210 \| 2 / 210 \| 2 / 166 \| 290 / 1002 \| 294 / 834 \| 290 / 958 \| 250 / 1166 \| -` |  |
| `dense \| shared` | `32 \| 42 / 610 \| 30 / 610 \| 30 / 470 \| 830 / 3770 \| 862 / 3942 \| 922 / 4410 \| 882 / 3542 \| -` | - | `32 \| 42 / 250 \| 42 / 250 \| 2 / 210 \| 418 / 1458 \| 418 / 1166 \| 418 / 1958 \| 418 / 73728 \| -` |  |
| `dense \| served` | `1 \| 310 / 342 \| 310 / 342 \| 310 / 350 \| 330 / 422 \| 310 / 342 \| 310 / 342 \| 330 / 402 \| -` | - | `1 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 166 / 166 \| 126 / 166 \| 126 / 166 \| -` |  |
| `dense \| served` | `8 \| 1250 / 4202 \| 1250 / 4122 \| 1250 / 4202 \| 1270 / 5070 \| 1242 / 4222 \| 1282 / 3742 \| 1290 / 3870 \| -` | - | `8 \| 2002 / 4042 \| 2002 / 4042 \| 2002 / 4042 \| 2002 / 3918 \| 2002 / 3666 \| 2002 / 3958 \| 2042 / 4250 \| -` |  |
| `dense \| served` | `32 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| -` | - | `32 \| 2834 / 90112 \| 2834 / 90112 \| 2834 / 90112 \| 2834 / 73728 \| 2874 / 90112 \| 2874 / 172032 \| 2874 / 73728 \| -` |  |
| `dense \| owner` | `1 \| 350 / 390 \| 350 / 390 \| 350 / 402 \| 362 / 382 \| 350 / 402 \| 470 / 570 \| 370 / 410 \| -` | - | `1 \| 126 / 210 \| 126 / 210 \| 126 / 210 \| 126 / 210 \| 126 / 210 \| 250 / 294 \| 166 / 210 \| -` |  |
| `dense \| owner` | `8 \| 3702 / 13282 \| 3722 / 13210 \| 3722 / 12982 \| 3690 / 13282 \| 3622 / 14670 \| 5030 / 14562 \| 3690 / 12750 \| -` | - | `8 \| 5002 / 24576 \| 5042 / 24576 \| 5002 / 24576 \| 5210 / 40960 \| 5002 / 24576 \| 6750 / 24576 \| 5082 / 24576 \| -` |  |
| `dense \| owner` | `32 \| 14910 / 40960 \| 14930 / 40960 \| 14930 / 40960 \| 14870 / 40960 \| 14722 / 40960 \| 24576 / 57344 \| 14902 / 40960 \| -` | - | `32 \| 122880 / 303104 \| 122880 / 303104 \| 122880 / 303104 \| 139264 / 286720 \| 122880 / 286720 \| 122880 / 319488 \| 122880 / 303104 \| -` |  |
| `dense \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 1190 / 1690` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 750 / 1210` |  |
| `dense \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 9090 / 24576` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 9626 / 57344` |  |
| `dense \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 57344 / 106496` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 221184 / 303104` |  |
| `enum \| floor` | `1 \| 22 / 42 \| 22 / 42 \| 22 / 22 \| 22 / 42 \| 22 / 30 \| - \| - \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| - \| - \| -` |  |
| `enum \| floor_shared` | `1 \| 22 / 30 \| 22 / 30 \| 22 / 30 \| 70 / 122 \| 70 / 122 \| - \| - \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 42 / 86 \| 82 / 126 \| - \| - \| -` |  |
| `enum \| shared` | `1 \| 22 / 30 \| 22 / 30 \| 22 / 30 \| 70 / 122 \| 70 / 122 \| - \| - \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 42 / 86 \| 82 / 126 \| - \| - \| -` |  |
| `enum \| shared` | `8 \| 30 / 342 \| 30 / 342 \| 22 / 322 \| 222 / 1082 \| 230 / 1002 \| - \| - \| -` | - | `8 \| 2 / 210 \| 2 / 210 \| 2 / 166 \| 210 / 834 \| 250 / 834 \| - \| - \| -` |  |
| `enum \| shared` | `32 \| 42 / 650 \| 42 / 642 \| 30 / 502 \| 570 / 3182 \| 622 / 3322 \| - \| - \| -` | - | `32 \| 2 / 250 \| 2 / 250 \| 2 / 210 \| 210 / 1042 \| 250 / 874 \| - \| - \| -` |  |
| `enum \| owner` | `1 \| 350 / 390 \| 362 / 390 \| 362 / 390 \| 362 / 390 \| 362 / 390 \| - \| - \| -` | - | `1 \| 126 / 166 \| 126 / 210 \| 126 / 210 \| 126 / 210 \| 126 / 210 \| - \| - \| -` |  |
| `enum \| owner` | `8 \| 3570 / 9010 \| 3582 / 9150 \| 3582 / 9022 \| 3602 / 8850 \| 3530 / 9062 \| - \| - \| -` | - | `8 \| 4834 / 24576 \| 4874 / 24576 \| 4834 / 24576 \| 4874 / 24576 \| 4666 / 24576 \| - \| - \| -` |  |
| `enum \| owner` | `32 \| 14230 / 24576 \| 14242 / 24576 \| 14230 / 24576 \| 14210 / 24576 \| 14282 / 24576 \| - \| - \| -` | - | `32 \| 90112 / 303104 \| 90112 / 303104 \| 90112 / 303104 \| 90112 / 303104 \| 73728 / 286720 \| - \| - \| -` |  |
| `enum \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 1302 / 1750` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 750 / 1210` |  |
| `enum \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 9770 / 24576` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 6710 / 40960` |  |
| `enum \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 40960 / 57344` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 188416 / 270336` |  |
| `str \| floor` | `1 \| 42 / 70 \| 42 / 70 \| 42 / 70 \| 42 / 70 \| 42 / 70 \| 130 / 202 \| 50 / 82 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 42 / 42 \| 2 / 42 \| 126 / 166 \| 42 / 82 \| -` |  |
| `str \| floor_shared` | `1 \| 50 / 70 \| 50 / 70 \| 50 / 70 \| 150 / 230 \| 150 / 230 \| 162 / 230 \| 162 / 222 \| -` | - | `1 \| 42 / 82 \| 42 / 86 \| 42 / 86 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| -` |  |
| `str \| shared` | `1 \| 50 / 70 \| 50 / 70 \| 50 / 70 \| 150 / 250 \| 150 / 230 \| 162 / 242 \| 162 / 250 \| -` | - | `1 \| 42 / 86 \| 42 / 86 \| 42 / 86 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| -` |  |
| `str \| shared` | `8 \| 62 / 262 \| 62 / 262 \| 62 / 290 \| 330 / 1370 \| 302 / 1142 \| 322 / 1250 \| 322 / 1122 \| -` | - | `8 \| 82 / 210 \| 82 / 210 \| 82 / 250 \| 374 / 874 \| 334 / 794 \| 334 / 1042 \| 374 / 918 \| -` |  |
| `str \| shared` | `32 \| 82 / 542 \| 82 / 542 \| 90 / 550 \| 862 / 2970 \| 802 / 2210 \| 870 / 2650 \| 830 / 2482 \| -` | - | `32 \| 82 / 210 \| 82 / 210 \| 82 / 210 \| 418 / 1626 \| 418 / 874 \| 418 / 1166 \| 458 / 1082 \| -` |  |
| `str \| owner` | `1 \| 370 / 410 \| 370 / 410 \| 370 / 410 \| 382 / 482 \| 382 / 490 \| 490 / 662 \| 402 / 1090 \| -` | - | `1 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 250 / 294 \| 166 / 210 \| -` |  |
| `str \| owner` | `8 \| 3542 / 12462 \| 3562 / 12210 \| 3570 / 12422 \| 3402 / 11362 \| 3502 / 10770 \| 5002 / 14170 \| 3650 / 11462 \| -` | - | `8 \| 4710 / 24576 \| 4710 / 24576 \| 4750 / 24576 \| 5042 / 24576 \| 4542 / 24576 \| 6210 / 24576 \| 4918 / 24576 \| -` |  |
| `str \| owner` | `32 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 40960 / 73728 \| 24576 / 40960 \| -` | - | `32 \| 106496 / 303104 \| 106496 / 303104 \| 106496 / 303104 \| 122880 / 303104 \| 106496 / 303104 \| 139264 / 319488 \| 122880 / 335872 \| -` |  |
| `str \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 2382 / 3090` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 1582 / 1874` |  |
| `str \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 16130 / 24576` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 24576 / 40960` |  |
| `str \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 90112 / 204800` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 221184 / 303104` |  |
| `### native, mix` | `90` | - | `90` |  |
| **`\| keys \| contender \| S \| get \| in_hit \| in_miss \| set \| add \| del \| ins \| batch \|`** | |  |  |  |
| `rand \| floor` | `1 \| 22 / 50 \| 22 / 50 \| 30 / 50 \| 22 / 50 \| 22 / 50 \| 110 / 130 \| 30 / 42 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 86 / 126 \| 2 / 42 \| -` |  |
| `rand \| floor_shared` | `1 \| 30 / 62 \| 30 / 62 \| 30 / 62 \| 122 / 250 \| 122 / 250 \| 122 / 250 \| 110 / 242 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 82 / 126 \| 86 / 126 \| 82 / 126 \| 82 / 126 \| -` |  |
| `rand \| shared` | `1 \| 30 / 42 \| 30 / 42 \| 30 / 42 \| 122 / 162 \| 122 / 142 \| 110 / 162 \| 110 / 130 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 82 / 126 \| 86 / 126 \| 82 / 126 \| 82 / 126 \| -` |  |
| `rand \| shared` | `8 \| 110 / 242 \| 110 / 230 \| 90 / 222 \| 462 / 2202 \| 482 / 2082 \| 462 / 2042 \| 450 / 1450 \| -` | - | `8 \| 42 / 334 \| 42 / 334 \| 42 / 334 \| 418 / 7710 \| 418 / 6002 \| 418 / 6542 \| 374 / 2210 \| -` |  |
| `rand \| shared` | `32 \| 230 / 782 \| 222 / 782 \| 170 / 682 \| 3950 / 73728 \| 4182 / 73728 \| 3162 / 57344 \| 2982 / 57344 \| -` | - | `32 \| 126 / 418 \| 126 / 418 \| 126 / 418 \| 874 / 12418 \| 874 / 12874 \| 874 / 12710 \| 750 / 11166 \| -` |  |
| `rand \| served` | `1 \| 310 / 342 \| 310 / 342 \| 322 / 350 \| 310 / 342 \| 322 / 362 \| 310 / 342 \| 330 / 362 \| -` | - | `1 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| -` |  |
| `rand \| served` | `8 \| 2030 / 4882 \| 2042 / 4802 \| 2042 / 4882 \| 2042 / 4750 \| 2030 / 4750 \| 2022 / 4810 \| 2062 / 4850 \| -` | - | `8 \| 2042 / 4042 \| 2042 / 4042 \| 2042 / 4042 \| 2042 / 4082 \| 2042 / 4082 \| 2042 / 4042 \| 2042 / 4042 \| -` |  |
| `rand \| served` | `32 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| -` | - | `32 \| 2834 / 73728 \| 2834 / 73728 \| 2834 / 73728 \| 2834 / 73728 \| 2834 / 73728 \| 2834 / 73728 \| 2834 / 73728 \| -` |  |
| `rand \| owner` | `1 \| 342 / 390 \| 350 / 390 \| 350 / 370 \| 350 / 390 \| 350 / 382 \| 442 / 490 \| 362 / 382 \| -` | - | `1 \| 126 / 210 \| 126 / 210 \| 126 / 210 \| 126 / 210 \| 126 / 210 \| 250 / 294 \| 166 / 210 \| -` |  |
| `rand \| owner` | `8 \| 3522 / 11822 \| 3522 / 11830 \| 3530 / 11862 \| 3602 / 12042 \| 3522 / 11482 \| 4662 / 13410 \| 2922 / 11530 \| -` | - | `8 \| 4958 / 24576 \| 4958 / 24576 \| 4918 / 24576 \| 5002 / 24576 \| 5002 / 24576 \| 6750 / 24576 \| 4834 / 24576 \| -` |  |
| `rand \| owner` | `32 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 57344 \| 24576 / 40960 \| -` | - | `32 \| 155648 / 303104 \| 155648 / 303104 \| 155648 / 303104 \| 172032 / 303104 \| 172032 / 303104 \| 172032 / 319488 \| 172032 / 303104 \| -` |  |
| `rand \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 1522 / 2150` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 1086 / 1458` |  |
| `rand \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 24576 / 24576` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 24576 / 40960` |  |
| `rand \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 172032 / 221184` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 237568 / 286720` |  |
| `dense \| floor` | `1 \| 22 / 42 \| 22 / 42 \| 22 / 42 \| 22 / 50 \| 22 / 50 \| 110 / 170 \| 30 / 42 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 126 / 166 \| 2 / 42 \| -` |  |
| `dense \| floor_shared` | `1 \| 30 / 30 \| 22 / 42 \| 22 / 30 \| 102 / 142 \| 102 / 122 \| 90 / 142 \| 90 / 110 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 82 / 126 \| 82 / 126 \| 82 / 126 \| 82 / 86 \| -` |  |
| `dense \| shared` | `1 \| 30 / 30 \| 22 / 42 \| 22 / 30 \| 102 / 142 \| 90 / 142 \| 90 / 142 \| 90 / 122 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 82 / 126 \| 82 / 126 \| 82 / 86 \| 82 / 86 \| -` |  |
| `dense \| shared` | `8 \| 102 / 250 \| 90 / 242 \| 70 / 170 \| 562 / 2130 \| 590 / 2270 \| 550 / 2102 \| 610 / 2042 \| -` | - | `8 \| 42 / 294 \| 42 / 294 \| 42 / 250 \| 502 / 11834 \| 502 / 10542 \| 502 / 11042 \| 458 / 11502 \| -` |  |
| `dense \| shared` | `32 \| 42 / 642 \| 42 / 642 \| 30 / 450 \| 9942 / 122880 \| 8190 / 106496 \| 9482 / 139264 \| 6390 / 106496 \| -` | - | `32 \| 42 / 294 \| 42 / 294 \| 2 / 250 \| 1918 / 122880 \| 918 / 106496 \| 1502 / 122880 \| 626 / 106496 \| -` |  |
| `dense \| served` | `1 \| 310 / 450 \| 310 / 430 \| 322 / 442 \| 310 / 422 \| 322 / 482 \| 322 / 622 \| 330 / 650 \| -` | - | `1 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| -` |  |
| `dense \| served` | `8 \| 1210 / 3150 \| 1222 / 3182 \| 1222 / 3150 \| 1210 / 3162 \| 1222 / 3050 \| 1210 / 3242 \| 1230 / 3310 \| -` | - | `8 \| 2042 / 4086 \| 2042 / 4082 \| 2042 / 4082 \| 2042 / 4086 \| 2042 / 3958 \| 2042 / 4086 \| 2042 / 4042 \| -` |  |
| `dense \| served` | `32 \| 14010 / 24576 \| 14022 / 24576 \| 14022 / 24576 \| 14042 / 24576 \| 14070 / 24576 \| 14042 / 24576 \| 14070 / 24576 \| -` | - | `32 \| 2834 / 73728 \| 2834 / 73728 \| 2834 / 73728 \| 2834 / 73728 \| 2834 / 73728 \| 2834 / 73728 \| 2834 / 73728 \| -` |  |
| `dense \| owner` | `1 \| 342 / 382 \| 350 / 390 \| 350 / 370 \| 350 / 390 \| 350 / 382 \| 442 / 502 \| 362 / 382 \| -` | - | `1 \| 126 / 210 \| 126 / 210 \| 126 / 210 \| 126 / 166 \| 126 / 210 \| 250 / 294 \| 166 / 210 \| -` |  |
| `dense \| owner` | `8 \| 3442 / 11222 \| 3450 / 11170 \| 3462 / 11242 \| 3462 / 11410 \| 3442 / 11290 \| 4682 / 13682 \| 2822 / 10942 \| -` | - | `8 \| 4958 / 24576 \| 5002 / 24576 \| 5002 / 24576 \| 5166 / 24576 \| 5002 / 24576 \| 6710 / 24576 \| 5126 / 24576 \| -` |  |
| `dense \| owner` | `32 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 57344 \| 24576 / 40960 \| -` | - | `32 \| 139264 / 303104 \| 139264 / 303104 \| 139264 / 303104 \| 172032 / 303104 \| 155648 / 303104 \| 172032 / 303104 \| 172032 / 286720 \| -` |  |
| `dense \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 1310 / 1850` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 794 / 1250` |  |
| `dense \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 24576 / 24576` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 24576 / 40960` |  |
| `dense \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 172032 / 204800` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 253952 / 335872` |  |
| `enum \| floor` | `1 \| 22 / 42 \| 22 / 42 \| 22 / 30 \| 22 / 42 \| 22 / 42 \| - \| - \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| - \| - \| -` |  |
| `enum \| floor_shared` | `1 \| 22 / 30 \| 22 / 30 \| 22 / 30 \| 70 / 110 \| 70 / 90 \| - \| - \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 42 / 86 \| 42 / 86 \| - \| - \| -` |  |
| `enum \| shared` | `1 \| 22 / 30 \| 22 / 30 \| 22 / 30 \| 70 / 122 \| 70 / 90 \| - \| - \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 42 / 86 \| 42 / 86 \| - \| - \| -` |  |
| `enum \| shared` | `8 \| 102 / 522 \| 102 / 522 \| 90 / 402 \| 662 / 7122 \| 730 / 7090 \| - \| - \| -` | - | `8 \| 42 / 250 \| 42 / 250 \| 42 / 210 \| 502 / 9210 \| 542 / 8834 \| - \| - \| -` |  |
| `enum \| shared` | `32 \| 42 / 590 \| 42 / 602 \| 42 / 450 \| 3042 / 57344 \| 3110 / 57344 \| - \| - \| -` | - | `32 \| 42 / 458 \| 42 / 458 \| 42 / 418 \| 750 / 122880 \| 794 / 90112 \| - \| - \| -` |  |
| `enum \| owner` | `1 \| 350 / 382 \| 350 / 390 \| 350 / 370 \| 350 / 382 \| 350 / 370 \| - \| - \| -` | - | `1 \| 126 / 166 \| 126 / 210 \| 126 / 210 \| 126 / 210 \| 126 / 210 \| - \| - \| -` |  |
| `enum \| owner` | `8 \| 3570 / 9902 \| 3590 / 9810 \| 3582 / 9962 \| 3610 / 9662 \| 3562 / 10302 \| - \| - \| -` | - | `8 \| 4834 / 24576 \| 4834 / 24576 \| 4834 / 24576 \| 4794 / 24576 \| 4834 / 24576 \| - \| - \| -` |  |
| `enum \| owner` | `32 \| 14810 / 40960 \| 14802 / 40960 \| 14810 / 40960 \| 14782 / 40960 \| 14762 / 40960 \| - \| - \| -` | - | `32 \| 106496 / 303104 \| 106496 / 303104 \| 106496 / 303104 \| 106496 / 303104 \| 106496 / 303104 \| - \| - \| -` |  |
| `enum \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 1362 / 1722` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 918 / 1290` |  |
| `enum \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 13542 / 24576` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 7710 / 57344` |  |
| `enum \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 57344 / 204800` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 172032 / 286720` |  |
| `str \| floor` | `1 \| 42 / 70 \| 42 / 62 \| 42 / 62 \| 42 / 70 \| 42 / 70 \| 110 / 142 \| 42 / 562 \| -` | - | `1 \| 42 / 42 \| 2 / 42 \| 42 / 42 \| 42 / 42 \| 2 / 42 \| 126 / 166 \| 2 / 42 \| -` |  |
| `str \| floor_shared` | `1 \| 50 / 70 \| 50 / 70 \| 50 / 70 \| 150 / 230 \| 142 / 182 \| 162 / 210 \| 150 / 190 \| -` | - | `1 \| 42 / 86 \| 42 / 86 \| 42 / 86 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| -` |  |
| `str \| shared` | `1 \| 50 / 70 \| 50 / 70 \| 50 / 70 \| 150 / 210 \| 142 / 170 \| 150 / 202 \| 150 / 170 \| -` | - | `1 \| 42 / 86 \| 42 / 86 \| 42 / 86 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| -` |  |
| `str \| shared` | `8 \| 130 / 270 \| 130 / 270 \| 142 / 282 \| 542 / 2110 \| 530 / 2022 \| 542 / 1982 \| 530 / 1722 \| -` | - | `8 \| 82 / 374 \| 82 / 374 \| 86 / 374 \| 418 / 5834 \| 418 / 4334 \| 418 / 6626 \| 374 / 2458 \| -` |  |
| `str \| shared` | `32 \| 282 / 822 \| 282 / 822 \| 290 / 850 \| 5822 / 73728 \| 5790 / 57344 \| 5810 / 57344 \| 6130 / 57344 \| -` | - | `32 \| 126 / 418 \| 126 / 418 \| 126 / 418 \| 710 / 8082 \| 710 / 6918 \| 710 / 7582 \| 626 / 4250 \| -` |  |
| `str \| owner` | `1 \| 362 / 422 \| 362 / 410 \| 362 / 410 \| 370 / 422 \| 370 / 410 \| 462 / 542 \| 370 / 822 \| -` | - | `1 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 250 / 294 \| 166 / 210 \| -` |  |
| `str \| owner` | `8 \| 3930 / 15030 \| 3922 / 14870 \| 3922 / 15082 \| 4030 / 14410 \| 3970 / 15082 \| 5142 / 24576 \| 3270 / 15342 \| -` | - | `8 \| 4750 / 24576 \| 4794 / 24576 \| 4794 / 24576 \| 4918 / 24576 \| 4874 / 24576 \| 5874 / 24576 \| 4626 / 24576 \| -` |  |
| `str \| owner` | `32 \| 15202 / 24576 \| 15210 / 24576 \| 15210 / 24576 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 57344 \| 24576 / 57344 \| -` | - | `32 \| 139264 / 303104 \| 139264 / 303104 \| 139264 / 303104 \| 155648 / 303104 \| 155648 / 303104 \| 155648 / 303104 \| 155648 / 303104 \| -` |  |
| `str \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 2422 / 3582` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 1626 / 1958` |  |
| `str \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 24576 / 73728` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 24576 / 40960` |  |
| `str \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 188416 / 270336` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 253952 / 319488` |  |
| `### native, mix` | `50` | - | `50` |  |
| **`\| keys \| contender \| S \| get \| in_hit \| in_miss \| set \| add \| del \| ins \| batch \|`** | |  |  |  |
| `rand \| floor` | `1 \| 22 / 50 \| 22 / 50 \| 30 / 50 \| 22 / 50 \| 22 / 50 \| 110 / 130 \| 30 / 30 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 82 / 126 \| 2 / 42 \| -` |  |
| `rand \| floor_shared` | `1 \| 30 / 42 \| 30 / 42 \| 30 / 42 \| 122 / 162 \| 122 / 150 \| 122 / 150 \| 122 / 142 \| -` | - | `1 \| 42 / 42 \| 2 / 42 \| 2 / 42 \| 82 / 126 \| 86 / 126 \| 82 / 126 \| 82 / 126 \| -` |  |
| `rand \| shared` | `1 \| 30 / 42 \| 30 / 42 \| 30 / 42 \| 122 / 170 \| 122 / 162 \| 122 / 170 \| 110 / 162 \| -` | - | `1 \| 42 / 42 \| 2 / 42 \| 2 / 42 \| 82 / 126 \| 86 / 126 \| 82 / 126 \| 82 / 126 \| -` |  |
| `rand \| shared` | `8 \| 170 / 622 \| 170 / 610 \| 130 / 530 \| 1030 / 10682 \| 1022 / 10762 \| 1042 / 11262 \| 882 / 6062 \| -` | - | `8 \| 86 / 334 \| 126 / 334 \| 86 / 334 \| 750 / 24576 \| 794 / 24576 \| 834 / 24576 \| 710 / 24576 \| -` |  |
| `rand \| shared` | `32 \| 270 / 782 \| 270 / 770 \| 222 / 682 \| 4342 / 40960 \| 4450 / 40960 \| 4302 / 122880 \| 4622 / 139264 \| -` | - | `32 \| 126 / 502 \| 126 / 458 \| 126 / 458 \| 1210 / 155648 \| 1250 / 172032 \| 1126 / 155648 \| 918 / 106496 \| -` |  |
| `rand \| served` | `1 \| 310 / 342 \| 310 / 342 \| 322 / 350 \| 310 / 342 \| 322 / 350 \| 310 / 330 \| 330 / 362 \| -` | - | `1 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| -` |  |
| `rand \| served` | `8 \| 1242 / 3882 \| 1242 / 3870 \| 1242 / 3870 \| 1242 / 3802 \| 1242 / 3842 \| 1242 / 3882 \| 1262 / 3842 \| -` | - | `8 \| 2002 / 4042 \| 2002 / 4042 \| 2002 / 4086 \| 2002 / 4042 \| 2002 / 4082 \| 2002 / 4082 \| 2002 / 4126 \| -` |  |
| `rand \| served` | `32 \| 14070 / 24576 \| 14082 / 24576 \| 14082 / 24576 \| 14102 / 24576 \| 14122 / 24576 \| 14122 / 24576 \| 14130 / 24576 \| -` | - | `32 \| 2166 / 24576 \| 2166 / 24576 \| 2166 / 24576 \| 2166 / 24576 \| 2166 / 24576 \| 2166 / 24576 \| 2166 / 24576 \| -` |  |
| `rand \| owner` | `1 \| 350 / 390 \| 362 / 402 \| 362 / 382 \| 362 / 402 \| 350 / 390 \| 430 / 482 \| 362 / 390 \| -` | - | `1 \| 126 / 210 \| 126 / 210 \| 126 / 210 \| 126 / 210 \| 126 / 210 \| 250 / 294 \| 166 / 210 \| -` |  |
| `rand \| owner` | `8 \| 3362 / 13990 \| 3370 / 14350 \| 3390 / 14202 \| 3210 / 14242 \| 3402 / 14222 \| 4542 / 24576 \| 3182 / 14350 \| -` | - | `8 \| 5210 / 24576 \| 5210 / 24576 \| 5210 / 24576 \| 5418 / 24576 \| 5294 / 24576 \| 7002 / 24576 \| 5294 / 24576 \| -` |  |
| `rand \| owner` | `32 \| 15822 / 40960 \| 15822 / 40960 \| 15810 / 40960 \| 24576 / 57344 \| 24576 / 40960 \| 40960 / 57344 \| 24576 / 57344 \| -` | - | `32 \| 172032 / 303104 \| 172032 / 303104 \| 172032 / 303104 \| 188416 / 303104 \| 188416 / 303104 \| 188416 / 303104 \| 188416 / 303104 \| -` |  |
| `rand \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 2050 / 2770` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 1542 / 2082` |  |
| `rand \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 57344 / 73728` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 73728 / 106496` |  |
| `rand \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 614400 / 811008` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 647168 / 892928` |  |
| `dense \| floor` | `1 \| 22 / 42 \| 22 / 42 \| 30 / 42 \| 22 / 50 \| 22 / 50 \| 110 / 122 \| 30 / 30 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 82 / 126 \| 2 / 42 \| -` |  |
| `dense \| floor_shared` | `1 \| 30 / 42 \| 22 / 42 \| 22 / 30 \| 90 / 130 \| 90 / 142 \| 90 / 142 \| 90 / 122 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 82 / 126 \| 82 / 126 \| 82 / 86 \| 82 / 86 \| -` |  |
| `dense \| shared` | `1 \| 30 / 42 \| 22 / 42 \| 22 / 30 \| 90 / 122 \| 90 / 122 \| 102 / 122 \| 90 / 110 \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 82 / 126 \| 82 / 126 \| 82 / 86 \| 82 / 86 \| -` |  |
| `dense \| shared` | `8 \| 142 / 390 \| 130 / 382 \| 102 / 270 \| 1062 / 13290 \| 1062 / 11262 \| 1050 / 10442 \| 922 / 4650 \| -` | - | `8 \| 42 / 334 \| 82 / 334 \| 42 / 250 \| 874 / 6750 \| 874 / 24576 \| 874 / 24576 \| 750 / 24576 \| -` |  |
| `dense \| shared` | `32 \| 50 / 542 \| 42 / 542 \| 30 / 370 \| 7890 / 106496 \| 5342 / 90112 \| 7042 / 106496 \| 3270 / 90112 \| -` | - | `32 \| 42 / 294 \| 42 / 294 \| 2 / 250 \| 2210 / 106496 \| 1210 / 106496 \| 2082 / 106496 \| 874 / 106496 \| -` |  |
| `dense \| served` | `1 \| 310 / 342 \| 310 / 350 \| 322 / 362 \| 310 / 342 \| 322 / 350 \| 322 / 342 \| 330 / 362 \| -` | - | `1 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| -` |  |
| `dense \| served` | `8 \| 1710 / 4870 \| 1710 / 4750 \| 1710 / 4862 \| 1710 / 4790 \| 1710 / 4762 \| 1722 / 4802 \| 1722 / 4790 \| -` | - | `8 \| 2002 / 4042 \| 2042 / 4002 \| 2002 / 4042 \| 2002 / 4126 \| 2002 / 4042 \| 2002 / 4042 \| 2042 / 4166 \| -` |  |
| `dense \| served` | `32 \| 14442 / 40960 \| 14442 / 40960 \| 14442 / 40960 \| 14430 / 40960 \| 14442 / 40960 \| 14450 / 40960 \| 14462 / 40960 \| -` | - | `32 \| 2794 / 73728 \| 2794 / 73728 \| 2794 / 73728 \| 2794 / 73728 \| 2794 / 73728 \| 2794 / 73728 \| 2794 / 73728 \| -` |  |
| `dense \| owner` | `1 \| 350 / 390 \| 350 / 390 \| 362 / 382 \| 350 / 402 \| 350 / 382 \| 442 / 482 \| 362 / 390 \| -` | - | `1 \| 126 / 210 \| 126 / 210 \| 126 / 210 \| 126 / 210 \| 126 / 210 \| 250 / 294 \| 166 / 210 \| -` |  |
| `dense \| owner` | `8 \| 3742 / 24576 \| 3750 / 24576 \| 3770 / 24576 \| 3710 / 24576 \| 3770 / 24576 \| 4842 / 24576 \| 3422 / 24576 \| -` | - | `8 \| 5250 / 24576 \| 5250 / 24576 \| 5250 / 24576 \| 5374 / 24576 \| 5294 / 24576 \| 7002 / 24576 \| 5250 / 24576 \| -` |  |
| `dense \| owner` | `32 \| 24576 / 57344 \| 24576 / 57344 \| 24576 / 57344 \| 24576 / 57344 \| 24576 / 57344 \| 40960 / 57344 \| 24576 / 57344 \| -` | - | `32 \| 188416 / 303104 \| 188416 / 303104 \| 188416 / 303104 \| 204800 / 303104 \| 204800 / 303104 \| 204800 / 303104 \| 188416 / 303104 \| -` |  |
| `dense \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 1742 / 2502` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 1374 / 2086` |  |
| `dense \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 57344 / 90112` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 73728 / 106496` |  |
| `dense \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 548864 / 778240` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 647168 / 811008` |  |
| `enum \| floor` | `1 \| 22 / 42 \| 22 / 42 \| 22 / 30 \| 22 / 42 \| 22 / 42 \| - \| - \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| - \| - \| -` |  |
| `enum \| floor_shared` | `1 \| 22 / 30 \| 22 / 30 \| 22 / 30 \| 70 / 102 \| 70 / 90 \| - \| - \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 42 / 86 \| 42 / 86 \| - \| - \| -` |  |
| `enum \| shared` | `1 \| 22 / 30 \| 22 / 30 \| 22 / 30 \| 70 / 102 \| 70 / 90 \| - \| - \| -` | - | `1 \| 2 / 42 \| 2 / 42 \| 2 / 42 \| 42 / 86 \| 42 / 86 \| - \| - \| -` |  |
| `enum \| shared` | `8 \| 110 / 282 \| 110 / 270 \| 102 / 182 \| 942 / 12070 \| 982 / 12710 \| - \| - \| -` | - | `8 \| 42 / 290 \| 42 / 290 \| 42 / 250 \| 666 / 8126 \| 834 / 13374 \| - \| - \| -` |  |
| `enum \| shared` | `32 \| 70 / 610 \| 70 / 610 \| 50 / 450 \| 4702 / 57344 \| 4950 / 57344 \| - \| - \| -` | - | `32 \| 42 / 334 \| 42 / 334 \| 42 / 294 \| 834 / 57344 \| 958 / 57344 \| - \| - \| -` |  |
| `enum \| owner` | `1 \| 350 / 382 \| 350 / 390 \| 350 / 370 \| 350 / 382 \| 350 / 370 \| - \| - \| -` | - | `1 \| 126 / 210 \| 126 / 210 \| 126 / 210 \| 126 / 210 \| 126 / 210 \| - \| - \| -` |  |
| `enum \| owner` | `8 \| 3670 / 10610 \| 3670 / 10630 \| 3662 / 10602 \| 3670 / 10662 \| 3662 / 10710 \| - \| - \| -` | - | `8 \| 4834 / 24576 \| 4874 / 24576 \| 4834 / 24576 \| 4874 / 24576 \| 4834 / 24576 \| - \| - \| -` |  |
| `enum \| owner` | `32 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| - \| - \| -` | - | `32 \| 90112 / 303104 \| 90112 / 303104 \| 90112 / 303104 \| 106496 / 303104 \| 106496 / 303104 \| - \| - \| -` |  |
| `enum \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 1330 / 1802` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 1086 / 1418` |  |
| `enum \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 9362 / 14070` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 5666 / 40960` |  |
| `enum \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 40960 / 237568` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 237568 / 303104` |  |
| `str \| floor` | `1 \| 42 / 70 \| 42 / 62 \| 42 / 62 \| 42 / 70 \| 42 / 70 \| 110 / 130 \| 42 / 542 \| -` | - | `1 \| 42 / 42 \| 2 / 42 \| 42 / 42 \| 42 / 42 \| 2 / 42 \| 82 / 126 \| 2 / 42 \| -` |  |
| `str \| floor_shared` | `1 \| 50 / 70 \| 50 / 70 \| 50 / 82 \| 162 / 242 \| 142 / 210 \| 142 / 222 \| 142 / 210 \| -` | - | `1 \| 42 / 86 \| 42 / 86 \| 42 / 86 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| -` |  |
| `str \| shared` | `1 \| 50 / 70 \| 50 / 70 \| 50 / 70 \| 162 / 222 \| 142 / 170 \| 150 / 182 \| 150 / 182 \| -` | - | `1 \| 42 / 86 \| 42 / 86 \| 42 / 86 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| -` |  |
| `str \| shared` | `8 \| 190 / 622 \| 190 / 622 \| 202 / 642 \| 1050 / 10582 \| 1022 / 10042 \| 1030 / 10250 \| 890 / 8210 \| -` | - | `8 \| 126 / 374 \| 126 / 374 \| 126 / 374 \| 794 / 24576 \| 834 / 24576 \| 834 / 24576 \| 710 / 7126 \| -` |  |
| `str \| shared` | `32 \| 342 / 850 \| 342 / 850 \| 370 / 882 \| 7282 / 73728 \| 7162 / 73728 \| 7222 / 73728 \| 7602 / 57344 \| -` | - | `32 \| 166 / 542 \| 166 / 542 \| 166 / 542 \| 1210 / 139264 \| 1210 / 139264 \| 1210 / 139264 \| 958 / 73728 \| -` |  |
| `str \| owner` | `1 \| 362 / 402 \| 362 / 402 \| 362 / 390 \| 362 / 402 \| 362 / 390 \| 462 / 502 \| 370 / 890 \| -` | - | `1 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 250 / 294 \| 166 / 210 \| -` |  |
| `str \| owner` | `8 \| 3522 / 16350 \| 3522 / 15510 \| 3522 / 16330 \| 3390 / 16370 \| 3550 / 16150 \| 4502 / 24576 \| 3310 / 24576 \| -` | - | `8 \| 4794 / 24576 \| 4794 / 24576 \| 4794 / 24576 \| 4874 / 24576 \| 4874 / 24576 \| 5918 / 24576 \| 4794 / 24576 \| -` |  |
| `str \| owner` | `32 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 57344 \| 24576 / 57344 \| 40960 / 57344 \| 24576 / 57344 \| -` | - | `32 \| 188416 / 303104 \| 188416 / 303104 \| 188416 / 303104 \| 188416 / 303104 \| 188416 / 303104 \| 188416 / 303104 \| 188416 / 303104 \| -` |  |
| `str \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 2950 / 4150` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 2126 / 2666` |  |
| `str \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 57344 / 90112` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 57344 / 73728` |  |
| `str \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 565248 / 843776` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 466944 / 565248` |  |
| `### vm, mix` | `99` | - | `99` |  |
| **`\| keys \| contender \| S \| get \| in_hit \| in_miss \| set \| add \| del \| ins \| batch \|`** | |  |  |  |
| `rand \| floor` | `1 \| 122 / 162 \| 122 / 150 \| 122 / 142 \| 170 / 230 \| 182 / 250 \| 250 / 402 \| 182 / 210 \| -` | - | `1 \| 82 / 126 \| 126 / 126 \| 126 / 126 \| 166 / 210 \| 210 / 250 \| 250 / 250 \| 166 / 210 \| -` |  |
| `rand \| floor_shared` | `1 \| 142 / 162 \| 130 / 150 \| 142 / 162 \| 262 / 402 \| 282 / 410 \| 270 / 470 \| 270 / 350 \| -` | - | `1 \| 86 / 126 \| 126 / 126 \| 126 / 166 \| 210 / 250 \| 210 / 294 \| 210 / 250 \| 210 / 294 \| -` |  |
| `rand \| shared` | `1 \| 142 / 162 \| 130 / 150 \| 142 / 162 \| 262 / 322 \| 270 / 330 \| 270 / 342 \| 270 / 430 \| -` | - | `1 \| 86 / 126 \| 126 / 126 \| 126 / 166 \| 210 / 250 \| 210 / 294 \| 210 / 250 \| 210 / 250 \| -` |  |
| `rand \| shared` | `8 \| 142 / 390 \| 142 / 382 \| 150 / 390 \| 490 / 1382 \| 510 / 930 \| 602 / 1162 \| 590 / 1222 \| -` | - | `8 \| 126 / 374 \| 166 / 374 \| 166 / 334 \| 458 / 3166 \| 458 / 3002 \| 458 / 3126 \| 458 / 3126 \| -` |  |
| `rand \| shared` | `32 \| 302 / 642 \| 310 / 622 \| 310 / 610 \| 942 / 2550 \| 950 / 1950 \| 942 / 1882 \| 950 / 1910 \| -` | - | `32 \| 166 / 374 \| 166 / 374 \| 166 / 374 \| 458 / 3126 \| 458 / 3042 \| 458 / 3086 \| 458 / 3082 \| -` |  |
| `rand \| served` | `1 \| 390 / 430 \| 402 / 442 \| 402 / 442 \| 430 / 670 \| 442 / 630 \| 430 / 482 \| 442 / 582 \| -` | - | `1 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 210 / 290 \| 210 / 250 \| 210 / 250 \| 210 / 294 \| -` |  |
| `rand \| served` | `8 \| 2070 / 5650 \| 2082 / 5690 \| 2050 / 5670 \| 2130 / 5622 \| 2202 / 6502 \| 2090 / 5190 \| 2190 / 4602 \| -` | - | `8 \| 1834 / 3542 \| 1874 / 3626 \| 1874 / 3502 \| 1874 / 4750 \| 1918 / 3790 \| 1834 / 3710 \| 1958 / 3458 \| -` |  |
| `rand \| served` | `32 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| -` | - | `32 \| 2834 / 90112 \| 2834 / 90112 \| 2834 / 90112 \| 2918 / 106496 \| 2834 / 90112 \| 2874 / 73728 \| 2958 / 73728 \| -` |  |
| `rand \| owner` | `1 \| 550 / 602 \| 550 / 590 \| 542 / 602 \| 582 / 842 \| 610 / 902 \| 670 / 1050 \| 610 / 750 \| -` | - | `1 \| 290 / 334 \| 294 / 334 \| 294 / 334 \| 374 / 418 \| 374 / 458 \| 418 / 542 \| 374 / 418 \| -` |  |
| `rand \| owner` | `8 \| 6022 / 24576 \| 6110 / 24576 \| 6070 / 24576 \| 6082 / 90112 \| 5882 / 24576 \| 7270 / 40960 \| 6042 / 24576 \| -` | - | `8 \| 4294 / 24576 \| 4334 / 24576 \| 4294 / 24576 \| 4042 / 24576 \| 4542 / 24576 \| 6874 / 24576 \| 4834 / 24576 \| -` |  |
| `rand \| owner` | `32 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 24576 \| 24576 / 40960 \| 24576 / 24576 \| -` | - | `32 \| 40960 / 942080 \| 40960 / 729088 \| 40960 / 1122304 \| 40960 / 188416 \| 40960 / 1302528 \| 40960 / 253952 \| 40960 / 565248 \| -` |  |
| `rand \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 10422 / 13630` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 7418 / 8210` |  |
| `rand \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 40960 / 57344` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 40960 / 73728` |  |
| `rand \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 335872 / 368640` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 270336 / 2203648` |  |
| `dense \| floor` | `1 \| 122 / 162 \| 122 / 150 \| 130 / 150 \| 170 / 202 \| 182 / 230 \| 250 / 282 \| 190 / 222 \| -` | - | `1 \| 86 / 126 \| 126 / 126 \| 126 / 126 \| 166 / 210 \| 166 / 250 \| 210 / 250 \| 166 / 210 \| -` |  |
| `dense \| floor_shared` | `1 \| 130 / 150 \| 142 / 150 \| 130 / 142 \| 250 / 310 \| 250 / 350 \| 262 / 322 \| 250 / 310 \| -` | - | `1 \| 82 / 126 \| 126 / 126 \| 126 / 126 \| 166 / 294 \| 210 / 250 \| 210 / 250 \| 210 / 250 \| -` |  |
| `dense \| shared` | `1 \| 130 / 190 \| 130 / 190 \| 122 / 182 \| 242 / 450 \| 250 / 430 \| 250 / 322 \| 242 / 370 \| -` | - | `1 \| 82 / 126 \| 126 / 126 \| 86 / 126 \| 166 / 290 \| 210 / 250 \| 210 / 250 \| 210 / 250 \| -` |  |
| `dense \| shared` | `8 \| 142 / 210 \| 130 / 210 \| 142 / 202 \| 322 / 1150 \| 342 / 722 \| 330 / 1042 \| 342 / 802 \| -` | - | `8 \| 126 / 294 \| 126 / 294 \| 126 / 294 \| 374 / 3126 \| 374 / 3086 \| 374 / 3126 \| 374 / 3374 \| -` |  |
| `dense \| shared` | `32 \| 262 / 582 \| 262 / 582 \| 262 / 550 \| 870 / 2262 \| 842 / 1642 \| 870 / 1550 \| 870 / 1722 \| -` | - | `32 \| 126 / 334 \| 166 / 334 \| 166 / 334 \| 418 / 3002 \| 418 / 3002 \| 418 / 1002 \| 418 / 1166 \| -` |  |
| `dense \| served` | `1 \| 390 / 470 \| 402 / 462 \| 402 / 450 \| 490 / 610 \| 450 / 722 \| 442 / 642 \| 450 / 682 \| -` | - | `1 \| 166 / 250 \| 166 / 250 \| 166 / 250 \| 210 / 294 \| 210 / 290 \| 210 / 250 \| 250 / 294 \| -` |  |
| `dense \| served` | `8 \| 1122 / 3450 \| 1130 / 3430 \| 1130 / 3410 \| 1122 / 5290 \| 1110 / 4602 \| 1170 / 4982 \| 1222 / 4370 \| -` | - | `8 \| 1874 / 3666 \| 1874 / 3626 \| 1874 / 3542 \| 1918 / 3918 \| 1958 / 3582 \| 1958 / 3542 \| 1874 / 4542 \| -` |  |
| `dense \| served` | `32 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 24576 \| -` | - | `32 \| 2958 / 40960 \| 2958 / 57344 \| 2958 / 40960 \| 3042 / 40960 \| 2958 / 40960 \| 3002 / 1548288 \| 3042 / 57344 \| -` |  |
| `dense \| owner` | `1 \| 530 / 582 \| 542 / 582 \| 542 / 582 \| 582 / 642 \| 602 / 702 \| 682 / 762 \| 610 / 642 \| -` | - | `1 \| 294 / 334 \| 290 / 334 \| 294 / 334 \| 374 / 418 \| 374 / 418 \| 418 / 542 \| 374 / 418 \| -` |  |
| `dense \| owner` | `8 \| 3370 / 15950 \| 3370 / 16142 \| 3382 / 16042 \| 3150 / 13090 \| 3330 / 14522 \| 4442 / 14610 \| 3682 / 24576 \| -` | - | `8 \| 4918 / 24576 \| 4958 / 24576 \| 4874 / 24576 \| 5042 / 24576 \| 4250 / 24576 \| 6750 / 24576 \| 4918 / 40960 \| -` |  |
| `dense \| owner` | `32 \| 24576 / 57344 \| 24576 / 57344 \| 24576 / 40960 \| 40960 / 40960 \| 24576 / 40960 \| 40960 / 73728 \| 24576 / 40960 \| -` | - | `32 \| 40960 / 303104 \| 40960 / 303104 \| 40960 / 303104 \| 40960 / 303104 \| 40960 / 1875968 \| 57344 / 303104 \| 40960 / 303104 \| -` |  |
| `dense \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 10370 / 24576` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 7542 / 8294` |  |
| `dense \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 40960 / 57344` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 40960 / 73728` |  |
| `dense \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 319488 / 466944` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 286720 / 2744320` |  |
| `enum \| floor` | `1 \| 130 / 150 \| 130 / 150 \| 130 / 142 \| 170 / 202 \| 182 / 222 \| - \| - \| -` | - | `1 \| 86 / 126 \| 126 / 126 \| 126 / 166 \| 166 / 210 \| 210 / 250 \| - \| - \| -` |  |
| `enum \| floor_shared` | `1 \| 142 / 202 \| 142 / 210 \| 130 / 202 \| 210 / 342 \| 230 / 362 \| - \| - \| -` | - | `1 \| 86 / 126 \| 86 / 126 \| 86 / 126 \| 166 / 210 \| 210 / 250 \| - \| - \| -` |  |
| `enum \| shared` | `1 \| 130 / 142 \| 142 / 150 \| 130 / 142 \| 210 / 270 \| 230 / 290 \| - \| - \| -` | - | `1 \| 86 / 126 \| 126 / 126 \| 126 / 126 \| 166 / 210 \| 166 / 210 \| - \| - \| -` |  |
| `enum \| shared` | `8 \| 142 / 310 \| 142 / 330 \| 142 / 330 \| 350 / 930 \| 350 / 1050 \| - \| - \| -` | - | `8 \| 126 / 334 \| 166 / 334 \| 126 / 334 \| 334 / 3042 \| 334 / 3082 \| - \| - \| -` |  |
| `enum \| shared` | `32 \| 282 / 530 \| 290 / 550 \| 290 / 542 \| 610 / 1462 \| 650 / 1490 \| - \| - \| -` | - | `32 \| 166 / 334 \| 166 / 334 \| 166 / 334 \| 334 / 1334 \| 334 / 2958 \| - \| - \| -` |  |
| `enum \| owner` | `1 \| 542 / 710 \| 550 / 742 \| 542 / 730 \| 610 / 830 \| 630 / 930 \| - \| - \| -` | - | `1 \| 294 / 334 \| 294 / 334 \| 294 / 334 \| 374 / 418 \| 374 / 418 \| - \| - \| -` |  |
| `enum \| owner` | `8 \| 5482 / 24576 \| 5490 / 24576 \| 5522 / 24576 \| 5390 / 24576 \| 5522 / 40960 \| - \| - \| -` | - | `8 \| 4458 / 24576 \| 4458 / 24576 \| 4458 / 24576 \| 4210 / 24576 \| 4418 / 40960 \| - \| - \| -` |  |
| `enum \| owner` | `32 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 57344 \| - \| - \| -` | - | `32 \| 57344 / 286720 \| 57344 / 286720 \| 57344 / 286720 \| 57344 / 286720 \| 57344 / 286720 \| - \| - \| -` |  |
| `enum \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 10670 / 14322` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 8042 / 8666` |  |
| `enum \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 57344 / 73728` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 40960 / 73728` |  |
| `enum \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 319488 / 450560` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 286720 / 2678784` |  |
| `str \| floor` | `1 \| 150 / 182 \| 142 / 182 \| 142 / 182 \| 202 / 262 \| 210 / 282 \| 282 / 350 \| 230 / 322 \| -` | - | `1 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 210 / 250 \| 210 / 250 \| 250 / 294 \| 210 / 294 \| -` |  |
| `str \| floor_shared` | `1 \| 162 / 190 \| 162 / 182 \| 162 / 190 \| 310 / 430 \| 310 / 390 \| 322 / 422 \| 310 / 382 \| -` | - | `1 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 250 / 294 \| 250 / 294 \| 250 / 334 \| 250 / 294 \| -` |  |
| `str \| shared` | `1 \| 162 / 250 \| 162 / 242 \| 162 / 242 \| 322 / 522 \| 322 / 470 \| 342 / 610 \| 322 / 502 \| -` | - | `1 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 250 / 374 \| 250 / 294 \| 250 / 294 \| 250 / 334 \| -` |  |
| `str \| shared` | `8 \| 182 / 422 \| 182 / 422 \| 182 / 450 \| 610 / 1490 \| 602 / 1262 \| 610 / 1502 \| 602 / 1542 \| -` | - | `8 \| 210 / 418 \| 210 / 418 \| 210 / 418 \| 542 / 4542 \| 458 / 3166 \| 502 / 3294 \| 542 / 3334 \| -` |  |
| `str \| shared` | `32 \| 322 / 670 \| 322 / 662 \| 330 / 670 \| 1110 / 2522 \| 1042 / 1982 \| 1070 / 1790 \| 1062 / 1790 \| -` | - | `32 \| 210 / 418 \| 210 / 458 \| 210 / 458 \| 582 / 1710 \| 502 / 1042 \| 542 / 1166 \| 586 / 1126 \| -` |  |
| `str \| owner` | `1 \| 562 / 762 \| 562 / 770 \| 562 / 770 \| 630 / 930 \| 662 / 970 \| 730 / 922 \| 642 / 850 \| -` | - | `1 \| 294 / 374 \| 294 / 374 \| 294 / 374 \| 374 / 418 \| 374 / 458 \| 458 / 502 \| 374 / 418 \| -` |  |
| `str \| owner` | `8 \| 3390 / 11270 \| 3402 / 11150 \| 3422 / 11150 \| 3662 / 10482 \| 3690 / 11602 \| 4510 / 15030 \| 3702 / 13070 \| -` | - | `8 \| 4374 / 24576 \| 4418 / 24576 \| 4374 / 24576 \| 3874 / 24576 \| 4750 / 40960 \| 5958 / 24576 \| 4918 / 24576 \| -` |  |
| `str \| owner` | `32 \| 40960 / 57344 \| 40960 / 57344 \| 40960 / 57344 \| 40960 / 40960 \| 40960 / 40960 \| 40960 / 90112 \| 40960 / 57344 \| -` | - | `32 \| 57344 / 286720 \| 57344 / 286720 \| 57344 / 286720 \| 40960 / 286720 \| 57344 / 303104 \| 57344 / 270336 \| 57344 / 286720 \| -` |  |
| `str \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 11722 / 15270` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 8418 / 9210` |  |
| `str \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 57344 / 73728` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 40960 / 73728` |  |
| `str \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 401408 / 499712` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 303104 / 2269184` |  |
| `### vm, mix` | `90` | - | `90` |  |
| **`\| keys \| contender \| S \| get \| in_hit \| in_miss \| set \| add \| del \| ins \| batch \|`** | |  |  |  |
| `rand \| floor` | `1 \| 122 / 162 \| 122 / 150 \| 130 / 150 \| 162 / 190 \| 170 / 222 \| 230 / 262 \| 162 / 190 \| -` | - | `1 \| 86 / 126 \| 86 / 126 \| 86 / 126 \| 126 / 210 \| 126 / 166 \| 210 / 250 \| 126 / 210 \| -` |  |
| `rand \| floor_shared` | `1 \| 142 / 162 \| 130 / 150 \| 142 / 162 \| 242 / 310 \| 262 / 290 \| 262 / 322 \| 250 / 282 \| -` | - | `1 \| 86 / 126 \| 126 / 126 \| 126 / 166 \| 210 / 250 \| 210 / 250 \| 210 / 250 \| 210 / 250 \| -` |  |
| `rand \| shared` | `1 \| 130 / 162 \| 130 / 150 \| 142 / 162 \| 242 / 310 \| 250 / 290 \| 250 / 310 \| 250 / 282 \| -` | - | `1 \| 126 / 126 \| 126 / 126 \| 126 / 166 \| 166 / 250 \| 210 / 250 \| 210 / 250 \| 210 / 250 \| -` |  |
| `rand \| shared` | `8 \| 190 / 330 \| 190 / 342 \| 190 / 342 \| 482 / 1050 \| 482 / 1002 \| 470 / 1050 \| 450 / 1070 \| -` | - | `8 \| 166 / 502 \| 166 / 502 \| 166 / 502 \| 418 / 2918 \| 418 / 1374 \| 374 / 2918 \| 374 / 1458 \| -` |  |
| `rand \| shared` | `32 \| 450 / 930 \| 450 / 922 \| 410 / 850 \| 1530 / 7110 \| 1510 / 6250 \| 1462 / 6682 \| 1390 / 4630 \| -` | - | `32 \| 210 / 542 \| 210 / 542 \| 210 / 542 \| 542 / 1582 \| 542 / 1374 \| 542 / 1502 \| 502 / 1374 \| -` |  |
| `rand \| served` | `1 \| 390 / 490 \| 390 / 502 \| 402 / 502 \| 422 / 502 \| 422 / 522 \| 422 / 510 \| 430 / 542 \| -` | - | `1 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 210 / 250 \| 210 / 250 \| 210 / 250 \| 210 / 250 \| -` |  |
| `rand \| served` | `8 \| 1282 / 2922 \| 1282 / 2862 \| 1270 / 2942 \| 1270 / 3022 \| 1262 / 2990 \| 1310 / 2782 \| 1322 / 2782 \| -` | - | `8 \| 1874 / 3586 \| 1874 / 3542 \| 1874 / 3586 \| 1874 / 3458 \| 1874 / 3542 \| 1918 / 3666 \| 1918 / 3790 \| -` |  |
| `rand \| served` | `32 \| 14102 / 40960 \| 14102 / 40960 \| 14102 / 40960 \| 14070 / 40960 \| 14162 / 40960 \| 14110 / 40960 \| 14162 / 40960 \| -` | - | `32 \| 2334 / 40960 \| 2334 / 40960 \| 2334 / 40960 \| 2334 / 40960 \| 2334 / 40960 \| 2334 / 40960 \| 2374 / 40960 \| -` |  |
| `rand \| owner` | `1 \| 542 / 722 \| 542 / 730 \| 542 / 730 \| 570 / 802 \| 602 / 830 \| 662 / 890 \| 582 / 810 \| -` | - | `1 \| 294 / 334 \| 294 / 334 \| 294 / 334 \| 334 / 374 \| 334 / 374 \| 418 / 458 \| 334 / 374 \| -` |  |
| `rand \| owner` | `8 \| 3090 / 12742 \| 3122 / 13542 \| 3090 / 13102 \| 3242 / 13222 \| 3002 / 14450 \| 4170 / 24576 \| 2922 / 15702 \| -` | - | `8 \| 4334 / 24576 \| 4334 / 24576 \| 4294 / 24576 \| 4666 / 24576 \| 4418 / 24576 \| 6166 / 24576 \| 4666 / 24576 \| -` |  |
| `rand \| owner` | `32 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| -` | - | `32 \| 172032 / 303104 \| 172032 / 303104 \| 172032 / 303104 \| 188416 / 303104 \| 188416 / 303104 \| 204800 / 319488 \| 188416 / 303104 \| -` |  |
| `rand \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 10882 / 12562` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 7834 / 8542` |  |
| `rand \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 73728 / 172032` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 40960 / 73728` |  |
| `rand \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 401408 / 483328` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 401408 / 2203648` |  |
| `dense \| floor` | `1 \| 122 / 162 \| 130 / 150 \| 130 / 150 \| 150 / 190 \| 170 / 210 \| 222 / 262 \| 162 / 190 \| -` | - | `1 \| 86 / 126 \| 86 / 126 \| 126 / 126 \| 126 / 210 \| 126 / 166 \| 210 / 250 \| 126 / 210 \| -` |  |
| `dense \| floor_shared` | `1 \| 130 / 190 \| 130 / 202 \| 122 / 182 \| 230 / 370 \| 230 / 390 \| 242 / 382 \| 222 / 350 \| -` | - | `1 \| 86 / 126 \| 86 / 126 \| 86 / 126 \| 166 / 210 \| 210 / 210 \| 166 / 210 \| 166 / 210 \| -` |  |
| `dense \| shared` | `1 \| 130 / 150 \| 130 / 150 \| 122 / 142 \| 230 / 290 \| 230 / 270 \| 242 / 302 \| 222 / 250 \| -` | - | `1 \| 86 / 126 \| 86 / 126 \| 86 / 126 \| 166 / 210 \| 210 / 210 \| 166 / 210 \| 166 / 210 \| -` |  |
| `dense \| shared` | `8 \| 190 / 322 \| 182 / 330 \| 182 / 310 \| 442 / 1022 \| 450 / 942 \| 450 / 942 \| 450 / 1002 \| -` | - | `8 \| 126 / 418 \| 166 / 418 \| 166 / 418 \| 374 / 2874 \| 374 / 1210 \| 374 / 1626 \| 374 / 1166 \| -` |  |
| `dense \| shared` | `32 \| 330 / 790 \| 342 / 802 \| 310 / 642 \| 1222 / 6102 \| 1210 / 6722 \| 1242 / 6242 \| 1190 / 4390 \| -` | - | `32 \| 166 / 458 \| 166 / 458 \| 166 / 418 \| 502 / 1502 \| 502 / 1294 \| 502 / 1458 \| 502 / 1334 \| -` |  |
| `dense \| served` | `1 \| 402 / 482 \| 402 / 462 \| 402 / 462 \| 422 / 490 \| 430 / 510 \| 430 / 510 \| 430 / 522 \| -` | - | `1 \| 166 / 210 \| 166 / 250 \| 166 / 250 \| 210 / 250 \| 210 / 250 \| 210 / 250 \| 210 / 250 \| -` |  |
| `dense \| served` | `8 \| 2070 / 5982 \| 2082 / 6050 \| 2090 / 5902 \| 2062 / 5770 \| 2090 / 5942 \| 2090 / 6110 \| 2122 / 6382 \| -` | - | `8 \| 1794 / 3290 \| 1834 / 3290 \| 1834 / 3294 \| 1834 / 3374 \| 1834 / 3250 \| 1834 / 3458 \| 1834 / 3294 \| -` |  |
| `dense \| served` | `32 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| -` | - | `32 \| 2834 / 73728 \| 2834 / 73728 \| 2834 / 73728 \| 2874 / 73728 \| 2874 / 90112 \| 2874 / 90112 \| 2874 / 90112 \| -` |  |
| `dense \| owner` | `1 \| 530 / 582 \| 530 / 562 \| 530 / 590 \| 570 / 610 \| 590 / 650 \| 650 / 702 \| 582 / 650 \| -` | - | `1 \| 294 / 334 \| 294 / 334 \| 294 / 334 \| 334 / 374 \| 334 / 374 \| 374 / 458 \| 334 / 374 \| -` |  |
| `dense \| owner` | `8 \| 3022 / 14222 \| 3042 / 14902 \| 3042 / 13450 \| 3082 / 24576 \| 3030 / 15150 \| 4002 / 24576 \| 2942 / 14350 \| -` | - | `8 \| 4086 / 24576 \| 4086 / 24576 \| 4042 / 24576 \| 4082 / 24576 \| 4294 / 24576 \| 5874 / 24576 \| 4166 / 24576 \| -` |  |
| `dense \| owner` | `32 \| 40960 / 57344 \| 40960 / 57344 \| 40960 / 57344 \| 40960 / 57344 \| 40960 / 57344 \| 40960 / 57344 \| 40960 / 57344 \| -` | - | `32 \| 73728 / 286720 \| 73728 / 286720 \| 73728 / 286720 \| 73728 / 286720 \| 73728 / 303104 \| 73728 / 303104 \| 90112 / 303104 \| -` |  |
| `dense \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 10882 / 12362` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 7958 / 8582` |  |
| `dense \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 57344 / 73728` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 40960 / 73728` |  |
| `dense \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 434176 / 581632` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 417792 / 2121728` |  |
| `enum \| floor` | `1 \| 130 / 150 \| 142 / 150 \| 130 / 150 \| 162 / 190 \| 170 / 202 \| - \| - \| -` | - | `1 \| 126 / 126 \| 126 / 126 \| 126 / 126 \| 126 / 210 \| 126 / 166 \| - \| - \| -` |  |
| `enum \| floor_shared` | `1 \| 142 / 210 \| 142 / 222 \| 130 / 202 \| 210 / 330 \| 210 / 330 \| - \| - \| -` | - | `1 \| 86 / 126 \| 126 / 126 \| 126 / 126 \| 166 / 210 \| 166 / 210 \| - \| - \| -` |  |
| `enum \| shared` | `1 \| 142 / 162 \| 150 / 170 \| 130 / 162 \| 210 / 282 \| 210 / 250 \| - \| - \| -` | - | `1 \| 86 / 126 \| 126 / 126 \| 126 / 126 \| 166 / 210 \| 166 / 210 \| - \| - \| -` |  |
| `enum \| shared` | `8 \| 182 / 310 \| 182 / 322 \| 190 / 322 \| 302 / 742 \| 310 / 742 \| - \| - \| -` | - | `8 \| 126 / 418 \| 166 / 418 \| 166 / 418 \| 334 / 2874 \| 334 / 1166 \| - \| - \| -` |  |
| `enum \| shared` | `32 \| 330 / 730 \| 342 / 730 \| 310 / 630 \| 822 / 4042 \| 822 / 4642 \| - \| - \| -` | - | `32 \| 166 / 418 \| 166 / 418 \| 166 / 418 \| 334 / 1082 \| 334 / 1042 \| - \| - \| -` |  |
| `enum \| owner` | `1 \| 562 / 610 \| 562 / 622 \| 562 / 630 \| 602 / 662 \| 622 / 702 \| - \| - \| -` | - | `1 \| 294 / 334 \| 294 / 334 \| 294 / 334 \| 294 / 374 \| 334 / 374 \| - \| - \| -` |  |
| `enum \| owner` | `8 \| 3002 / 14942 \| 3002 / 15042 \| 2982 / 14250 \| 3010 / 12942 \| 3042 / 13962 \| - \| - \| -` | - | `8 \| 4418 / 24576 \| 4418 / 24576 \| 4458 / 24576 \| 4502 / 24576 \| 4374 / 24576 \| - \| - \| -` |  |
| `enum \| owner` | `32 \| 40960 / 40960 \| 40960 / 40960 \| 40960 / 40960 \| 40960 / 40960 \| 40960 / 40960 \| - \| - \| -` | - | `32 \| 57344 / 286720 \| 57344 / 286720 \| 57344 / 286720 \| 57344 / 286720 \| 57344 / 286720 \| - \| - \| -` |  |
| `enum \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 10862 / 15522` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 8334 / 9126` |  |
| `enum \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 40960 / 73728` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 40960 / 73728` |  |
| `enum \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 352256 / 1171456` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 286720 / 2318336` |  |
| `str \| floor` | `1 \| 142 / 182 \| 142 / 170 \| 142 / 170 \| 202 / 242 \| 202 / 250 \| 262 / 310 \| 210 / 250 \| -` | - | `1 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 166 / 210 \| 166 / 210 \| 210 / 250 \| 166 / 210 \| -` |  |
| `str \| floor_shared` | `1 \| 170 / 242 \| 162 / 242 \| 162 / 242 \| 290 / 430 \| 290 / 470 \| 302 / 462 \| 290 / 450 \| -` | - | `1 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 250 / 294 \| 250 / 294 \| 250 / 294 \| 210 / 290 \| -` |  |
| `str \| shared` | `1 \| 162 / 242 \| 162 / 242 \| 162 / 250 \| 290 / 482 \| 290 / 450 \| 310 / 450 \| 290 / 442 \| -` | - | `1 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 250 / 294 \| 250 / 294 \| 250 / 294 \| 210 / 250 \| -` |  |
| `str \| shared` | `8 \| 230 / 390 \| 230 / 390 \| 242 / 402 \| 590 / 1190 \| 562 / 1170 \| 582 / 1130 \| 570 / 1182 \| -` | - | `8 \| 210 / 582 \| 210 / 582 \| 210 / 582 \| 458 / 3002 \| 418 / 1334 \| 458 / 3042 \| 418 / 1294 \| -` |  |
| `str \| shared` | `32 \| 510 / 1042 \| 510 / 1022 \| 522 / 1050 \| 1610 / 6750 \| 1602 / 6962 \| 1682 / 7290 \| 1590 / 5362 \| -` | - | `32 \| 210 / 582 \| 210 / 586 \| 210 / 626 \| 582 / 1502 \| 542 / 1418 \| 586 / 1542 \| 542 / 1334 \| -` |  |
| `str \| owner` | `1 \| 562 / 610 \| 550 / 602 \| 562 / 622 \| 602 / 642 \| 622 / 702 \| 670 / 730 \| 602 / 682 \| -` | - | `1 \| 294 / 334 \| 294 / 334 \| 294 / 334 \| 334 / 418 \| 334 / 418 \| 418 / 458 \| 334 / 374 \| -` |  |
| `str \| owner` | `8 \| 3142 / 14690 \| 3150 / 15022 \| 3150 / 14402 \| 3150 / 12982 \| 3182 / 16322 \| 4110 / 24576 \| 3102 / 15062 \| -` | - | `8 \| 4710 / 24576 \| 4790 / 24576 \| 4710 / 24576 \| 4874 / 24576 \| 4918 / 24576 \| 6250 / 24576 \| 4334 / 24576 \| -` |  |
| `str \| owner` | `32 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 57344 \| 24576 / 57344 \| 40960 / 90112 \| 24576 / 73728 \| -` | - | `32 \| 139264 / 286720 \| 139264 / 303104 \| 139264 / 286720 \| 139264 / 286720 \| 139264 / 286720 \| 155648 / 319488 \| 139264 / 303104 \| -` |  |
| `str \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 12262 / 24576` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 9002 / 9794` |  |
| `str \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 57344 / 73728` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 57344 / 90112` |  |
| `str \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 450560 / 565248` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 450560 / 1925120` |  |
| `### vm, mix` | `50` | - | `50` |  |
| **`\| keys \| contender \| S \| get \| in_hit \| in_miss \| set \| add \| del \| ins \| batch \|`** | |  |  |  |
| `rand \| floor` | `1 \| 122 / 162 \| 122 / 150 \| 130 / 150 \| 150 / 182 \| 170 / 210 \| 242 / 270 \| 162 / 182 \| -` | - | `1 \| 86 / 126 \| 86 / 126 \| 126 / 126 \| 126 / 166 \| 126 / 166 \| 210 / 250 \| 126 / 166 \| -` |  |
| `rand \| floor_shared` | `1 \| 142 / 162 \| 130 / 162 \| 142 / 162 \| 242 / 282 \| 250 / 282 \| 250 / 290 \| 250 / 282 \| -` | - | `1 \| 126 / 126 \| 126 / 126 \| 126 / 166 \| 166 / 210 \| 210 / 250 \| 210 / 250 \| 210 / 210 \| -` |  |
| `rand \| shared` | `1 \| 142 / 162 \| 130 / 162 \| 142 / 162 \| 242 / 290 \| 250 / 290 \| 250 / 302 \| 250 / 282 \| -` | - | `1 \| 126 / 126 \| 126 / 126 \| 126 / 166 \| 210 / 210 \| 210 / 250 \| 210 / 250 \| 210 / 210 \| -` |  |
| `rand \| shared` | `8 \| 242 / 382 \| 230 / 390 \| 230 / 382 \| 530 / 1430 \| 522 / 1470 \| 510 / 1510 \| 490 / 1390 \| -` | - | `8 \| 210 / 582 \| 210 / 582 \| 210 / 582 \| 542 / 3710 \| 542 / 3666 \| 542 / 4294 \| 542 / 3290 \| -` |  |
| `rand \| shared` | `32 \| 550 / 1082 \| 550 / 1082 \| 482 / 962 \| 2842 / 57344 \| 2922 / 57344 \| 2630 / 40960 \| 2050 / 12002 \| -` | - | `32 \| 250 / 626 \| 250 / 626 \| 250 / 626 \| 750 / 3210 \| 750 / 3082 \| 710 / 3126 \| 710 / 2750 \| -` |  |
| `rand \| served` | `1 \| 390 / 450 \| 402 / 442 \| 402 / 462 \| 410 / 442 \| 410 / 462 \| 410 / 462 \| 422 / 482 \| -` | - | `1 \| 166 / 210 \| 166 / 250 \| 210 / 250 \| 210 / 250 \| 210 / 250 \| 210 / 250 \| 210 / 250 \| -` |  |
| `rand \| served` | `8 \| 1802 / 6522 \| 1790 / 6062 \| 1810 / 6050 \| 1810 / 6222 \| 1802 / 7682 \| 1810 / 6470 \| 1842 / 6142 \| -` | - | `8 \| 1834 / 3626 \| 1834 / 3626 \| 1834 / 3626 \| 1874 / 3582 \| 1874 / 3582 \| 1874 / 3626 \| 1874 / 3542 \| -` |  |
| `rand \| served` | `32 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| -` | - | `32 \| 2294 / 40960 \| 2294 / 40960 \| 2290 / 40960 \| 2294 / 40960 \| 2294 / 40960 \| 2294 / 40960 \| 2294 / 40960 \| -` |  |
| `rand \| owner` | `1 \| 542 / 602 \| 530 / 582 \| 542 / 602 \| 570 / 610 \| 590 / 662 \| 642 / 690 \| 582 / 650 \| -` | - | `1 \| 294 / 334 \| 290 / 334 \| 294 / 334 \| 294 / 374 \| 334 / 374 \| 374 / 458 \| 294 / 374 \| -` |  |
| `rand \| owner` | `8 \| 4222 / 11590 \| 4222 / 12142 \| 4190 / 11802 \| 4210 / 11230 \| 4242 / 11790 \| 5330 / 12850 \| 4070 / 11642 \| -` | - | `8 \| 4794 / 24576 \| 4834 / 24576 \| 4790 / 24576 \| 5002 / 24576 \| 4874 / 24576 \| 6626 / 40960 \| 4834 / 24576 \| -` |  |
| `rand \| owner` | `32 \| 40960 / 57344 \| 40960 / 57344 \| 40960 / 57344 \| 40960 / 73728 \| 40960 / 73728 \| 57344 / 90112 \| 40960 / 73728 \| -` | - | `32 \| 172032 / 303104 \| 172032 / 303104 \| 172032 / 303104 \| 221184 / 303104 \| 204800 / 303104 \| 221184 / 319488 \| 204800 / 303104 \| -` |  |
| `rand \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 12282 / 14310` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 8918 / 10126` |  |
| `rand \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 90112 / 122880` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 106496 / 155648` |  |
| `rand \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 843776 / 1122304` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 1040384 / 1400832` |  |
| `dense \| floor` | `1 \| 122 / 162 \| 130 / 150 \| 130 / 162 \| 150 / 182 \| 170 / 210 \| 230 / 262 \| 162 / 190 \| -` | - | `1 \| 86 / 126 \| 126 / 126 \| 126 / 126 \| 126 / 166 \| 126 / 166 \| 210 / 210 \| 126 / 166 \| -` |  |
| `dense \| floor_shared` | `1 \| 130 / 202 \| 130 / 202 \| 130 / 190 \| 222 / 350 \| 222 / 382 \| 230 / 370 \| 222 / 350 \| -` | - | `1 \| 82 / 126 \| 86 / 126 \| 86 / 126 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| -` |  |
| `dense \| shared` | `1 \| 130 / 190 \| 130 / 202 \| 130 / 190 \| 222 / 350 \| 222 / 370 \| 230 / 362 \| 222 / 342 \| -` | - | `1 \| 86 / 126 \| 86 / 126 \| 86 / 126 \| 166 / 210 \| 210 / 210 \| 166 / 210 \| 166 / 210 \| -` |  |
| `dense \| shared` | `8 \| 210 / 302 \| 210 / 290 \| 190 / 250 \| 482 / 1470 \| 470 / 1562 \| 482 / 1442 \| 470 / 1410 \| -` | - | `8 \| 166 / 458 \| 166 / 458 \| 166 / 418 \| 502 / 3710 \| 502 / 3750 \| 502 / 4710 \| 502 / 4002 \| -` |  |
| `dense \| shared` | `32 \| 322 / 710 \| 322 / 702 \| 290 / 570 \| 2162 / 73728 \| 2110 / 57344 \| 2150 / 73728 \| 1850 / 40960 \| -` | - | `32 \| 250 / 502 \| 250 / 502 \| 210 / 458 \| 874 / 3834 \| 918 / 4002 \| 874 / 3834 \| 874 / 3418 \| -` |  |
| `dense \| served` | `1 \| 390 / 430 \| 390 / 430 \| 402 / 442 \| 402 / 442 \| 422 / 450 \| 422 / 450 \| 422 / 462 \| -` | - | `1 \| 166 / 210 \| 166 / 210 \| 166 / 210 \| 166 / 250 \| 210 / 250 \| 210 / 210 \| 210 / 250 \| -` |  |
| `dense \| served` | `8 \| 1950 / 6070 \| 1942 / 6242 \| 1930 / 6190 \| 1930 / 6050 \| 1942 / 6022 \| 1942 / 5982 \| 1950 / 5902 \| -` | - | `8 \| 1834 / 3502 \| 1834 / 3502 \| 1834 / 3582 \| 1874 / 3582 \| 1874 / 3542 \| 1874 / 3542 \| 1874 / 3542 \| -` |  |
| `dense \| served` | `32 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| -` | - | `32 \| 3002 / 40960 \| 3002 / 40960 \| 2958 / 40960 \| 3002 / 40960 \| 3002 / 40960 \| 3002 / 40960 \| 3002 / 40960 \| -` |  |
| `dense \| owner` | `1 \| 542 / 582 \| 542 / 582 \| 542 / 590 \| 570 / 610 \| 590 / 650 \| 642 / 682 \| 582 / 642 \| -` | - | `1 \| 294 / 334 \| 290 / 334 \| 294 / 334 \| 294 / 374 \| 334 / 374 \| 374 / 418 \| 294 / 374 \| -` |  |
| `dense \| owner` | `8 \| 3422 / 12622 \| 3350 / 12082 \| 3382 / 11610 \| 3382 / 10830 \| 3390 / 12722 \| 4170 / 12502 \| 3350 / 11270 \| -` | - | `8 \| 5002 / 24576 \| 5002 / 24576 \| 4958 / 24576 \| 5210 / 24576 \| 5002 / 24576 \| 6918 / 24576 \| 5210 / 24576 \| -` |  |
| `dense \| owner` | `32 \| 40960 / 57344 \| 40960 / 57344 \| 40960 / 57344 \| 40960 / 57344 \| 40960 / 57344 \| 40960 / 57344 \| 40960 / 57344 \| -` | - | `32 \| 172032 / 286720 \| 172032 / 286720 \| 172032 / 286720 \| 172032 / 303104 \| 172032 / 303104 \| 172032 / 303104 \| 172032 / 286720 \| -` |  |
| `dense \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 12270 / 15882` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 9082 / 10294` |  |
| `dense \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 90112 / 122880` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 106496 / 139264` |  |
| `dense \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 794624 / 1105920` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 1024000 / 2039808` |  |
| `enum \| floor` | `1 \| 122 / 142 \| 122 / 150 \| 130 / 150 \| 150 / 182 \| 162 / 182 \| - \| - \| -` | - | `1 \| 126 / 126 \| 126 / 126 \| 126 / 126 \| 126 / 166 \| 166 / 166 \| - \| - \| -` |  |
| `enum \| floor_shared` | `1 \| 130 / 142 \| 142 / 162 \| 130 / 150 \| 202 / 230 \| 190 / 222 \| - \| - \| -` | - | `1 \| 126 / 126 \| 126 / 126 \| 126 / 126 \| 166 / 210 \| 166 / 210 \| - \| - \| -` |  |
| `enum \| shared` | `1 \| 142 / 270 \| 150 / 262 \| 130 / 250 \| 222 / 410 \| 210 / 402 \| - \| - \| -` | - | `1 \| 86 / 126 \| 126 / 126 \| 86 / 126 \| 166 / 210 \| 166 / 210 \| - \| - \| -` |  |
| `enum \| shared` | `8 \| 202 / 342 \| 202 / 350 \| 202 / 330 \| 362 / 1942 \| 370 / 2302 \| - \| - \| -` | - | `8 \| 166 / 458 \| 166 / 458 \| 166 / 458 \| 458 / 6834 \| 502 / 6834 \| - \| - \| -` |  |
| `enum \| shared` | `32 \| 342 / 770 \| 350 / 790 \| 322 / 630 \| 2262 / 24576 \| 2370 / 24576 \| - \| - \| -` | - | `32 \| 210 / 458 \| 250 / 458 \| 210 / 458 \| 666 / 2418 \| 666 / 2626 \| - \| - \| -` |  |
| `enum \| owner` | `1 \| 542 / 570 \| 530 / 562 \| 530 / 570 \| 562 / 602 \| 582 / 630 \| - \| - \| -` | - | `1 \| 294 / 334 \| 294 / 334 \| 294 / 334 \| 294 / 374 \| 334 / 374 \| - \| - \| -` |  |
| `enum \| owner` | `8 \| 3302 / 12582 \| 3310 / 12970 \| 3390 / 12602 \| 3322 / 12350 \| 3330 / 12302 \| - \| - \| -` | - | `8 \| 4082 / 24576 \| 3958 / 24576 \| 4002 / 24576 \| 3958 / 24576 \| 3958 / 24576 \| - \| - \| -` |  |
| `enum \| owner` | `32 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| 24576 / 40960 \| - \| - \| -` | - | `32 \| 172032 / 286720 \| 172032 / 286720 \| 172032 / 286720 \| 172032 / 286720 \| 172032 / 286720 \| - \| - \| -` |  |
| `enum \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 11690 / 13270` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 8918 / 9918` |  |
| `enum \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 57344 / 73728` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 40960 / 73728` |  |
| `enum \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 368640 / 2170880` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 303104 / 2203648` |  |
| `str \| floor` | `1 \| 150 / 190 \| 142 / 190 \| 150 / 190 \| 202 / 250 \| 210 / 262 \| 250 / 290 \| 210 / 702 \| -` | - | `1 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 166 / 210 \| 166 / 210 \| 210 / 250 \| 166 / 210 \| -` |  |
| `str \| floor_shared` | `1 \| 170 / 202 \| 162 / 202 \| 162 / 202 \| 302 / 382 \| 290 / 342 \| 302 / 362 \| 282 / 330 \| -` | - | `1 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 250 / 294 \| 250 / 294 \| 250 / 294 \| 210 / 250 \| -` |  |
| `str \| shared` | `1 \| 170 / 202 \| 170 / 202 \| 170 / 210 \| 310 / 390 \| 290 / 350 \| 302 / 362 \| 282 / 330 \| -` | - | `1 \| 126 / 166 \| 126 / 166 \| 126 / 166 \| 250 / 294 \| 250 / 294 \| 250 / 294 \| 210 / 250 \| -` |  |
| `str \| shared` | `8 \| 270 / 442 \| 262 / 442 \| 270 / 450 \| 582 / 1950 \| 562 / 2002 \| 590 / 2110 \| 542 / 1730 \| -` | - | `8 \| 250 / 626 \| 250 / 626 \| 250 / 666 \| 542 / 3502 \| 542 / 3418 \| 582 / 3210 \| 542 / 2542 \| -` |  |
| `str \| shared` | `32 \| 490 / 1042 \| 490 / 1030 \| 510 / 1062 \| 3862 / 73728 \| 3862 / 73728 \| 3890 / 73728 \| 3530 / 40960 \| -` | - | `32 \| 294 / 666 \| 294 / 666 \| 294 / 710 \| 834 / 3334 \| 834 / 3126 \| 834 / 3210 \| 750 / 2874 \| -` |  |
| `str \| owner` | `1 \| 562 / 862 \| 550 / 830 \| 562 / 862 \| 590 / 902 \| 622 / 990 \| 670 / 1010 \| 602 / 922 \| -` | - | `1 \| 334 / 374 \| 294 / 374 \| 334 / 374 \| 334 / 374 \| 334 / 418 \| 418 / 502 \| 334 / 374 \| -` |  |
| `str \| owner` | `8 \| 3930 / 13722 \| 3902 / 14710 \| 3910 / 14770 \| 4002 / 14530 \| 4010 / 16382 \| 4850 / 24576 \| 3910 / 15130 \| -` | - | `8 \| 4626 / 24576 \| 4666 / 24576 \| 4586 / 24576 \| 4874 / 24576 \| 4790 / 24576 \| 6586 / 24576 \| 4666 / 24576 \| -` |  |
| `str \| owner` | `32 \| 40960 / 73728 \| 40960 / 73728 \| 40960 / 57344 \| 40960 / 73728 \| 40960 / 73728 \| 40960 / 73728 \| 40960 / 73728 \| -` | - | `32 \| 122880 / 286720 \| 122880 / 286720 \| 122880 / 286720 \| 122880 / 286720 \| 122880 / 286720 \| 122880 / 303104 \| 122880 / 286720 \| -` |  |
| `str \| batch` | `1 \| - \| - \| - \| - \| - \| - \| - \| 13682 / 24576` | - | `1 \| - \| - \| - \| - \| - \| - \| - \| 10250 / 11582` |  |
| `str \| batch` | `8 \| - \| - \| - \| - \| - \| - \| - \| 122880 / 155648` | - | `8 \| - \| - \| - \| - \| - \| - \| - \| 122880 / 155648` |  |
| `str \| batch` | `32 \| - \| - \| - \| - \| - \| - \| - \| 876544 / 1089536` | - | `32 \| - \| - \| - \| - \| - \| - \| - \| 1040384 / 2203648` |  |
| **`## Memory (one task builds n keys, then deletes them; RSS)`** | |  |  |  |
| `` RSS in MiB from /proc/self/statm: `built` after the build, `drained` right after deleting every key, `settled` after a further `` | `` 50 ms park; `peak` is VmHWM. bytes/key is (built - base) / n. The lowest over the trials. `` | - | `` 50 ms park; `peak` is VmHWM. bytes/key is (built - base) / n. The lowest over the trials. `` |  |
| **`\| backend \| keys \| n \| collection \| bytes/key \| vs control \| base \| built \| drained \| settled \| peak \|`** | |  |  |  |
| `native \| seq` | `1000000 \| Dict \| 82 \| \| 3.3 \| 82.3 \| 82.3 \| 82.4 \| 82.4` | - | `1000000 \| Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `native \| seq` | `1000000 \| shared Dict \| 11 \| 0.13x \| 3.2 \| 14.0 \| 14.3 \| 14.3 \| 14.3` | - | `1000000 \| shared Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `native \| seq` | `1000000 \| Set \| 66 \| \| 3.3 \| 66.6 \| 66.6 \| 66.7 \| 66.7` | - | `1000000 \| Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| `native \| seq` | `1000000 \| shared Set \| 3 \| 0.05x \| 3.2 \| 6.6 \| 6.7 \| 6.8 \| 6.8` | - | `1000000 \| shared Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| `native \| seq` | `20000 \| Dict \| 92 \| \| 3.2 \| 5.0 \| 5.0 \| 5.1 \| 5.1` | - | `20000 \| Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `native \| seq` | `20000 \| shared Dict \| 95 \| 1.03x \| 3.2 \| 5.1 \| 5.1 \| 5.1 \| 5.1` | - | `20000 \| shared Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `native \| seq` | `20000 \| Set \| 70 \| \| 3.3 \| 4.6 \| 4.6 \| 4.7 \| 4.7` | - | `20000 \| Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| `native \| seq` | `20000 \| shared Set \| 74 \| 1.06x \| 3.3 \| 4.7 \| 4.7 \| 4.8 \| 4.8` | - | `20000 \| shared Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| `native \| rand` | `1000000 \| Dict \| 82 \| \| 3.2 \| 82.3 \| 82.3 \| 82.3 \| 82.3` | - | `1000000 \| Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `native \| rand` | `1000000 \| shared Dict \| 30 \| 0.37x \| 3.2 \| 32.2 \| 32.7 \| 32.7 \| 32.7` | - | `1000000 \| shared Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `native \| rand` | `1000000 \| Set \| 66 \| \| 3.2 \| 66.6 \| 66.6 \| 66.7 \| 66.7` | - | `1000000 \| Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| `native \| rand` | `1000000 \| shared Set \| 21 \| 0.32x \| 3.2 \| 23.6 \| 23.7 \| 23.7 \| 23.7` | - | `1000000 \| shared Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| `native \| rand` | `20000 \| Dict \| 92 \| \| 3.3 \| 5.0 \| 5.0 \| 5.1 \| 5.1` | - | `20000 \| Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `native \| rand` | `20000 \| shared Dict \| 122 \| 1.33x \| 3.3 \| 5.6 \| 5.7 \| 5.8 \| 5.8` | - | `20000 \| shared Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `native \| rand` | `20000 \| Set \| 70 \| \| 3.3 \| 4.6 \| 4.6 \| 4.7 \| 4.7` | - | `20000 \| Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| `native \| rand` | `20000 \| shared Set \| 102 \| 1.46x \| 3.2 \| 5.2 \| 5.2 \| 5.3 \| 5.3` | - | `20000 \| shared Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| seq` | `1000000 \| Dict \| 82 \| \| 19.1 \| 98.1 \| 98.1 \| 98.2 \| 98.2` | - | `1000000 \| Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| seq` | `1000000 \| shared Dict \| 11 \| 0.13x \| 18.9 \| 29.8 \| 30.1 \| 30.1 \| 30.1` | - | `1000000 \| shared Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| seq` | `1000000 \| Set \| 66 \| \| 18.9 \| 82.2 \| 82.2 \| 82.3 \| 82.3` | - | `1000000 \| Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| seq` | `1000000 \| shared Set \| 3 \| 0.05x \| 19.0 \| 22.3 \| 22.4 \| 22.5 \| 22.5` | - | `1000000 \| shared Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| seq` | `20000 \| Dict \| 88 \| \| 19.0 \| 20.7 \| 20.7 \| 20.8 \| 20.8` | - | `20000 \| Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| seq` | `20000 \| shared Dict \| 96 \| 1.09x \| 18.9 \| 20.8 \| 20.8 \| 20.9 \| 20.9` | - | `20000 \| shared Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| seq` | `20000 \| Set \| 66 \| \| 18.9 \| 20.2 \| 20.2 \| 20.3 \| 20.3` | - | `20000 \| Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| seq` | `20000 \| shared Set \| 78 \| 1.18x \| 18.7 \| 20.2 \| 20.2 \| 20.3 \| 20.3` | - | `20000 \| shared Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| rand` | `1000000 \| Dict \| 82 \| \| 18.9 \| 97.9 \| 97.9 \| 97.9 \| 97.9` | - | `1000000 \| Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| rand` | `1000000 \| shared Dict \| 30 \| 0.37x \| 18.8 \| 47.8 \| 48.2 \| 48.3 \| 48.3` | - | `1000000 \| shared Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| rand` | `1000000 \| Set \| 66 \| \| 18.9 \| 82.2 \| 82.2 \| 82.2 \| 82.2` | - | `1000000 \| Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| rand` | `1000000 \| shared Set \| 21 \| 0.32x \| 19.0 \| 39.4 \| 39.4 \| 39.5 \| 39.5` | - | `1000000 \| shared Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| rand` | `20000 \| Dict \| 88 \| \| 18.9 \| 20.6 \| 20.6 \| 20.6 \| 20.6` | - | `20000 \| Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| rand` | `20000 \| shared Dict \| 123 \| 1.40x \| 18.9 \| 21.3 \| 21.4 \| 21.4 \| 21.4` | - | `20000 \| shared Dict \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| rand` | `20000 \| Set \| 66 \| \| 18.9 \| 20.2 \| 20.2 \| 20.2 \| 20.2` | - | `20000 \| Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| `vm \| rand` | `20000 \| shared Set \| 100 \| 1.52x \| 19.0 \| 20.9 \| 21.0 \| 21.1 \| 21.1` | - | `20000 \| shared Set \| 0 \| \| - \| - \| - \| - \| -` |  |
| **`## GC effect (shared Dict readers while churn tasks rewrite it)`** | |  |  |  |
| `Phases:` | `` 0 readers alone, 1 readers + churn, 2 readers alone, 3 churn again, 4 readers alone. Read latency is one `d[k]` (ns); `block p99` is the slowest 1% of 1024-read blocks (us), which holds the reader's yields and any reclaim its scheduler runs there. RSS (MiB) is the sampler's last reading in each phase: a limbo that is reclaimed and reused stays flat in phase 3; one that is not climbs again; `-` is a phase the sampler took no sample in (it was stranded behind a task that never yields). yield 0 runs the readers' and churners' loops without a `coop` yield, so their schedulers report no quiescent state while they run. The best trial (lowest RSS at the end). `` | - | `` 0 readers alone, 1 readers + churn, 2 readers alone, 3 churn again, 4 readers alone. Read latency is one `d[k]` (ns); `block p99` is the slowest 1% of 1024-read blocks (us), which holds the reader's yields and any reclaim its scheduler runs there. RSS (MiB) is the sampler's last reading in each phase: a limbo that is reclaimed and reused stays flat in phase 3; one that is not climbs again; `-` is a phase the sampler took no sample in (it was stranded behind a task that never yields). yield 0 runs the readers' and churners' loops without a `coop` yield, so their schedulers report no quiescent state while they run. The best trial (lowest RSS at the end). `` |  |
| **`\| backend \| churn \| yield \| churn Mops/s \| phase \| read Mops/s \| p50 \| p99 \| block p99 (us) \| RSS end (MiB) \|`** | |  |  |  |
| `native \| delins` | `0 \| 4.50 \| 0 \| 60.75 \| 50 \| 62 \| 73 \| 14.8` | - | `0 \| 6.38 \| 0 \| 78.90 \| 42 \| 86 \| 73 \| -` |  |
| `native \| delins` | `0 \| 4.50 \| 1 \| 30.67 \| 110 \| 210 \| 155 \| 18.4` | - | `0 \| 6.38 \| 1 \| 40.04 \| 82 \| 210 \| 139 \| -` |  |
| `native \| delins` | `0 \| 4.50 \| 2 \| 60.64 \| 50 \| 62 \| 73 \| 18.4` | - | `0 \| 6.38 \| 2 \| 79.86 \| 42 \| 86 \| 73 \| -` |  |
| `native \| delins` | `0 \| 4.50 \| 3 \| 30.52 \| 110 \| 210 \| 155 \| 18.5` | - | `0 \| 6.38 \| 3 \| 40.73 \| 82 \| 210 \| 139 \| -` |  |
| `native \| delins` | `0 \| 4.50 \| 4 \| 60.79 \| 50 \| 62 \| 73 \| 18.5` | - | `0 \| 6.38 \| 4 \| 79.50 \| 42 \| 86 \| 73 \| -` |  |
| `native \| delins` | `1 \| 4.49 \| 0 \| 58.98 \| 50 \| 70 \| 90 \| 14.8` | - | `1 \| 6.40 \| 0 \| 74.20 \| 42 \| 86 \| 57 \| -` |  |
| `native \| delins` | `1 \| 4.49 \| 1 \| 28.46 \| 110 \| 310 \| 188 \| 18.3` | - | `1 \| 6.40 \| 1 \| 41.75 \| 82 \| 166 \| 139 \| -` |  |
| `native \| delins` | `1 \| 4.49 \| 2 \| 59.19 \| 50 \| 62 \| 73 \| 18.3` | - | `1 \| 6.40 \| 2 \| 74.25 \| 42 \| 86 \| 73 \| -` |  |
| `native \| delins` | `1 \| 4.49 \| 3 \| 29.03 \| 110 \| 210 \| 155 \| 18.4` | - | `1 \| 6.40 \| 3 \| 39.80 \| 82 \| 210 \| 139 \| -` |  |
| `native \| delins` | `1 \| 4.49 \| 4 \| 59.49 \| 50 \| 62 \| 73 \| 18.4` | - | `1 \| 6.40 \| 4 \| 74.70 \| 42 \| 86 \| 73 \| -` |  |
| `native \| replace` | `0 \| 4.05 \| 0 \| 58.96 \| 50 \| 70 \| 90 \| 14.8` | - | `0 \| 5.70 \| 0 \| 79.09 \| 42 \| 86 \| 73 \| -` |  |
| `native \| replace` | `0 \| 4.05 \| 1 \| 25.72 \| 130 \| 310 \| 204 \| 18.2` | - | `0 \| 5.70 \| 1 \| 41.35 \| 82 \| 210 \| 139 \| -` |  |
| `native \| replace` | `0 \| 4.05 \| 2 \| 60.55 \| 50 \| 62 \| 73 \| 18.2` | - | `0 \| 5.70 \| 2 \| 81.36 \| 42 \| 86 \| 73 \| -` |  |
| `native \| replace` | `0 \| 4.05 \| 3 \| 26.77 \| 130 \| 222 \| 172 \| 18.4` | - | `0 \| 5.70 \| 3 \| 40.87 \| 82 \| 210 \| 139 \| -` |  |
| `native \| replace` | `0 \| 4.05 \| 4 \| 60.72 \| 50 \| 62 \| 73 \| 18.4` | - | `0 \| 5.70 \| 4 \| 81.52 \| 42 \| 86 \| 73 \| -` |  |
| `native \| replace` | `1 \| 4.12 \| 0 \| 58.17 \| 50 \| 70 \| 90 \| 14.8` | - | `1 \| 5.64 \| 0 \| 70.20 \| 42 \| 86 \| 90 \| -` |  |
| `native \| replace` | `1 \| 4.12 \| 1 \| 26.46 \| 130 \| 222 \| 172 \| 18.2` | - | `1 \| 5.64 \| 1 \| 41.50 \| 82 \| 210 \| 139 \| -` |  |
| `native \| replace` | `1 \| 4.12 \| 2 \| 59.42 \| 50 \| 62 \| 73 \| 18.2` | - | `1 \| 5.64 \| 2 \| 73.65 \| 42 \| 86 \| 73 \| -` |  |
| `native \| replace` | `1 \| 4.12 \| 3 \| 26.29 \| 130 \| 222 \| 172 \| 18.3` | - | `1 \| 5.64 \| 3 \| 40.88 \| 82 \| 210 \| 139 \| -` |  |
| `native \| replace` | `1 \| 4.12 \| 4 \| 59.39 \| 50 \| 62 \| 73 \| 18.3` | - | `1 \| 5.64 \| 4 \| 74.10 \| 42 \| 86 \| 73 \| -` |  |
| `vm \| delins` | `0 \| 4.69 \| 0 \| 12.74 \| 110 \| 182 \| 352 \| 30.1` | - | `0 \| 5.58 \| 0 \| 14.30 \| 86 \| 166 \| 335 \| -` |  |
| `vm \| delins` | `0 \| 4.69 \| 1 \| 10.29 \| 190 \| 270 \| 417 \| 33.6` | - | `0 \| 5.58 \| 1 \| 12.28 \| 166 \| 250 \| 385 \| -` |  |
| `vm \| delins` | `0 \| 4.69 \| 2 \| 12.96 \| 110 \| 182 \| 368 \| 33.6` | - | `0 \| 5.58 \| 2 \| 14.38 \| 86 \| 166 \| 352 \| -` |  |
| `vm \| delins` | `0 \| 4.69 \| 3 \| 10.32 \| 190 \| 270 \| 417 \| 33.7` | - | `0 \| 5.58 \| 3 \| 12.28 \| 166 \| 250 \| 385 \| -` |  |
| `vm \| delins` | `0 \| 4.69 \| 4 \| 13.04 \| 110 \| 142 \| 335 \| 33.7` | - | `0 \| 5.58 \| 4 \| 14.18 \| 86 \| 166 \| 352 \| -` |  |
| `vm \| delins` | `1 \| 4.67 \| 0 \| 12.81 \| 110 \| 182 \| 368 \| 30.2` | - | `1 \| 5.54 \| 0 \| 13.81 \| 126 \| 166 \| 352 \| -` |  |
| `vm \| delins` | `1 \| 4.67 \| 1 \| 10.29 \| 190 \| 270 \| 417 \| 33.6` | - | `1 \| 5.54 \| 1 \| 12.29 \| 166 \| 250 \| 368 \| -` |  |
| `vm \| delins` | `1 \| 4.67 \| 2 \| 12.98 \| 110 \| 150 \| 352 \| 33.6` | - | `1 \| 5.54 \| 2 \| 14.26 \| 86 \| 166 \| 352 \| -` |  |
| `vm \| delins` | `1 \| 4.67 \| 3 \| 10.27 \| 190 \| 270 \| 417 \| 33.7` | - | `1 \| 5.54 \| 3 \| 12.23 \| 166 \| 250 \| 385 \| -` |  |
| `vm \| delins` | `1 \| 4.67 \| 4 \| 12.93 \| 110 \| 142 \| 352 \| 33.7` | - | `1 \| 5.54 \| 4 \| 14.22 \| 86 \| 166 \| 352 \| -` |  |
| `vm \| replace` | `0 \| 3.72 \| 0 \| 12.76 \| 110 \| 182 \| 368 \| 30.2` | - | `0 \| 4.40 \| 0 \| 14.32 \| 86 \| 166 \| 352 \| -` |  |
| `vm \| replace` | `0 \| 3.72 \| 1 \| 9.76 \| 222 \| 282 \| 450 \| 33.5` | - | `0 \| 4.40 \| 1 \| 12.00 \| 166 \| 250 \| 401 \| -` |  |
| `vm \| replace` | `0 \| 3.72 \| 2 \| 13.10 \| 110 \| 142 \| 335 \| 33.5` | - | `0 \| 4.40 \| 2 \| 14.18 \| 126 \| 166 \| 352 \| -` |  |
| `vm \| replace` | `0 \| 3.72 \| 3 \| 9.77 \| 222 \| 282 \| 434 \| 33.6` | - | `0 \| 4.40 \| 3 \| 11.96 \| 166 \| 250 \| 385 \| -` |  |
| `vm \| replace` | `0 \| 3.72 \| 4 \| 13.08 \| 110 \| 142 \| 319 \| 33.6` | - | `0 \| 4.40 \| 4 \| 14.40 \| 86 \| 166 \| 352 \| -` |  |
| `vm \| replace` | `1 \| 3.63 \| 0 \| 12.94 \| 110 \| 142 \| 335 \| 30.3` | - | `1 \| 4.23 \| 0 \| 14.35 \| 86 \| 126 \| 335 \| -` |  |
| `vm \| replace` | `1 \| 3.63 \| 1 \| 9.85 \| 210 \| 282 \| 434 \| 33.5` | - | `1 \| 4.23 \| 1 \| 11.91 \| 166 \| 250 \| 401 \| -` |  |
| `vm \| replace` | `1 \| 3.63 \| 2 \| 13.11 \| 110 \| 142 \| 335 \| 33.5` | - | `1 \| 4.23 \| 2 \| 14.41 \| 86 \| 166 \| 352 \| -` |  |
| `vm \| replace` | `1 \| 3.63 \| 3 \| 9.77 \| 222 \| 282 \| 434 \| 33.6` | - | `1 \| 4.23 \| 3 \| 11.57 \| 166 \| 458 \| 630 \| -` |  |
| `vm \| replace` | `1 \| 3.63 \| 4 \| 13.07 \| 110 \| 142 \| 335 \| 33.6` | - | `1 \| 4.23 \| 4 \| 14.35 \| 86 \| 166 \| 352 \| -` |  |
| **`## Transaction blocks (bench_txn.velo)`** | |  |  |  |
| `` W = S tasks. `hot`: every block reads `` | `` 8 of 16 hot keys and increments the other 8; Mblocks/s for the blocks, the owner task running each block on its Dict (one round trip per block) and the batching owner (B=64 blocks per request). `fair` / `long`: one task runs 64-read or 10^4-read blocks among W-1 one-read-one-write ones; Mblocks/s for all of them and the wide task's own µs per block. `` | - | `` 8 of 16 hot keys and increments the other 8; Mblocks/s for the blocks, the owner task running each block on its Dict (one round trip per block) and the batching owner (B=64 blocks per request). `fair` / `long`: one task runs 64-read or 10^4-read blocks among W-1 one-read-one-write ones; Mblocks/s for all of them and the wide task's own µs per block. `` |  |
| **`\| backend \| S \| blocks \| owner \| batch (B=64) \|`** | |  |  |  |
| `native` | `2 \| 1.20 \| 2.40 \| 12.17` | - | `2 \| 1.29 \| 2.14 \| 14.22` |  |
| `native` | `8 \| 0.91 \| 2.00 \| 13.58` | - | `8 \| 0.72 \| 0.93 \| 12.91` |  |
| `native` | `32 \| 0.47 \| 1.01 \| 12.36` | - | `32 \| 0.81 \| 0.20 \| 8.43` |  |
| `vm` | `2 \| 0.62 \| 0.71 \| 0.98` | - | `2 \| 0.69 \| 0.45 \| 1.20` |  |
| `vm` | `8 \| 0.51 \| 0.61 \| 0.99` | - | `8 \| 0.42 \| 0.74 \| 1.21` |  |
| `vm` | `32 \| 0.32 \| 0.57 \| 1.00` | - | `32 \| 0.42 \| 0.16 \| 1.21` |  |
| **`\| backend \| shape \| S \| all blocks \| wide µs/block \|`** | |  |  |  |
| `native \| fair` | `2 \| 3.57 \| 3.2` | - | `2 \| 3.29 \| 3.1` |  |
| `native \| fair` | `8 \| 2.37 \| 9.0` | - | `8 \| 2.15 \| 10.8` |  |
| `native \| fair` | `32 \| 0.98 \| 67.7` | - | `32 \| 2.90 \| 135.5` |  |
| `native \| long` | `2 \| 0.24 \| 71.7` | - | `2 \| 0.28 \| 60.9` |  |
| `native \| long` | `8 \| 0.91 \| 123.7` | - | `8 \| 0.92 \| 122.3` |  |
| `native \| long` | `32 \| 0.71 \| 518.0` | - | `32 \| 1.99 \| 249.0` |  |
| `vm \| fair` | `2 \| 2.23 \| 6.8` | - | `2 \| 2.01 \| 7.0` |  |
| `vm \| fair` | `8 \| 1.21 \| 14.7` | - | `8 \| 1.88 \| 11.0` |  |
| `vm \| fair` | `32 \| 1.24 \| 109.9` | - | `32 \| 1.85 \| 212.9` |  |
| `vm \| long` | `2 \| 0.05 \| 330.3` | - | `2 \| 0.06 \| 263.1` |  |
| `vm \| long` | `8 \| 0.27 \| 422.8` | - | `8 \| 0.33 \| 338.3` |  |
| `vm \| long` | `32 \| 0.55 \| 896.8` | - | `32 \| 0.96 \| 512.6` |  |
| **`## SmallBank (bench_smallbank.velo)`** | |  |  |  |
| `T = S terminals running the OLTP-Bench mix (15% each, SendPayment` | `` 25%) on one `shared Dict[int, int]`, 1000 customers, 90% of the picks on the first 10. Committed transactions per second for each type (k/s, best of the trials) over the phase's wall time, so the columns follow the mix; `rolled back` (first trial) is the share of the issued transactions that rolled back (TransactSavings below zero, SendPayment short of funds). The program checks money conservation, the write-check rule and the balance snapshot exactly and exits 1 on a violation; how often a body re-ran is not visible to a velo program. `` | - | `` 25%) on one `shared Dict[int, int]`, 1000 customers, 90% of the picks on the first 10. Committed transactions per second for each type (k/s, best of the trials) over the phase's wall time, so the columns follow the mix; `rolled back` (first trial) is the share of the issued transactions that rolled back (TransactSavings below zero, SendPayment short of funds). The program checks money conservation, the write-check rule and the balance snapshot exactly and exits 1 on a violation; how often a body re-ran is not visible to a velo program. `` |  |
| **`\| backend \| T \| balance \| deposit checking \| transact savings \| amalgamate \| write check \| send payment \| total \| rolled back \|`** | |  |  |  |
| `native` | `1 \| 523 \| 523 \| 315 \| 524 \| 525 \| 360 \| 2772 \| 21%` | - | `1 \| 460 \| 461 \| 277 \| 461 \| 462 \| 317 \| 2441 \| 21%` |  |
| `native` | `8 \| 324 \| 324 \| 191 \| 323 \| 325 \| 185 \| 1674 \| 23%` | - | `8 \| 285 \| 285 \| 168 \| 284 \| 285 \| 165 \| 1475 \| 22%` |  |
| `native` | `16 \| 211 \| 211 \| 121 \| 210 \| 211 \| 105 \| 1072 \| 24%` | - | `16 \| 267 \| 266 \| 156 \| 265 \| 266 \| 155 \| 1378 \| 22%` |  |
| `vm` | `1 \| 72 \| 71 \| 45 \| 72 \| 73 \| 57 \| 392 \| 19%` | - | `1 \| 82 \| 81 \| 51 \| 82 \| 83 \| 65 \| 447 \| 19%` |  |
| `vm` | `8 \| 215 \| 214 \| 131 \| 217 \| 215 \| 157 \| 1151 \| 20%` | - | `8 \| 219 \| 217 \| 132 \| 220 \| 218 \| 160 \| 1170 \| 20%` |  |
| `vm` | `16 \| 169 \| 172 \| 101 \| 170 \| 172 \| 106 \| 893 \| 22%` | - | `16 \| 138 \| 141 \| 84 \| 139 \| 140 \| 100 \| 745 \| 20%` |  |

## bench_csv

Source: [Linux](linux/report.md) line 73; Windows: not in its report; [macOS](macos/report.md) line 73.

| Row | Linux | Windows | macOS | Notes |
|---|---|---|---|---|
| **`# csv benchmark (report)`** | |  |  |  |
| **`Each row is one run's read of one file: wall time of the read`** | |  |  |  |
| **`alone (process start excluded), MB/s over the file's bytes, and`** | |  |  |  |
| **`the process's peak resident size.`** | |  |  |  |
| **`\| Contender \| Shape \| Mode \| MB \| Trial \| s \| MB/s \| rows/s \| Peak MB \|`** | |  |  |  |
| `velo-native \| narrow \| rows` | `64.0 \| 1 \| 0.412 \| 155.3 \| 4636964 \| 3.8` | - | `64.0 \| 1 \| 0.337 \| 189.9 \| 5668929 \| -` |  |
| `velo-vm \| narrow \| rows` | `8.0 \| 1 \| 0.669 \| 12.0 \| 366112 \| 34.7` | - | `8.0 \| 1 \| 0.460 \| 17.4 \| 532454 \| -` |  |
| `py-reader \| narrow \| rows` | `64.0 \| 1 \| 0.544 \| 117.6 \| 3511818 \| 10.0` | - | `64.0 \| 1 \| 0.528 \| 121.2 \| 3618237 \| 13.8` |  |
| `py-reader \| narrow \| rows` | `8.0 \| 1 \| 0.068 \| 117.6 \| 3601897 \| 10.0` | - | `8.0 \| 1 \| 0.066 \| 121.2 \| 3711045 \| 13.8` |  |
| `velo-native \| narrow \| typed` | `64.0 \| 1 \| 0.761 \| 84.1 \| 2510418 \| 4.1` | - | `64.0 \| 1 \| 0.445 \| 143.8 \| 4293097 \| -` |  |
| `velo-vm \| narrow \| typed` | `8.0 \| 1 \| 0.897 \| 8.9 \| 273052 \| 34.6` | - | `8.0 \| 1 \| 0.637 \| 12.6 \| 384502 \| -` |  |
| `py-typed \| narrow \| typed` | `64.0 \| 1 \| 0.565 \| 113.3 \| 3381288 \| 10.6` | - | `64.0 \| 1 \| 0.556 \| 115.1 \| 3436022 \| 13.8` |  |
| `py-typed \| narrow \| typed` | `8.0 \| 1 \| 0.073 \| 109.6 \| 3355178 \| 10.4` | - | `8.0 \| 1 \| 0.070 \| 114.3 \| 3498971 \| 13.8` |  |
| `py-dictreader \| narrow \| typed` | `64.0 \| 1 \| 1.386 \| 46.2 \| 1378375 \| 10.6` | - | `64.0 \| 1 \| 1.069 \| 59.9 \| 1787117 \| 13.8` |  |
| `py-dictreader \| narrow \| typed` | `8.0 \| 1 \| 0.177 \| 45.2 \| 1383774 \| 10.1` | - | `8.0 \| 1 \| 0.136 \| 58.8 \| 1800941 \| 13.9` |  |
| **`\| py-pandas \| narrow \| typed \| \| \| skipped \| \| \| \|`** | |  |  | not on Linux |
| **`\| py-pandas \| narrow \| typed \| \| \| skipped \| \| \| \|`** | |  |  | not on Linux |
| `py-pandas \| narrow \| typed` | `64.0 \| 1 \| 0.432 \| 148.1 \| 4422287 \| 309.3` | - | - | not on macOS |
| `py-pandas \| narrow \| typed` | `8.0 \| 1 \| 0.060 \| 133.3 \| 4082133 \| 107.3` | - | - | not on macOS |
| `velo-native \| quoted \| rows` | `64.0 \| 1 \| 0.387 \| 165.4 \| 4145625 \| 4.0` | - | `64.0 \| 1 \| 0.296 \| 216.2 \| 5420125 \| -` |  |
| `velo-vm \| quoted \| rows` | `8.0 \| 1 \| 0.575 \| 13.9 \| 355976 \| 34.3` | - | `8.0 \| 1 \| 0.395 \| 20.3 \| 518192 \| -` |  |
| `py-reader \| quoted \| rows` | `64.0 \| 1 \| 0.559 \| 114.5 \| 2870048 \| 10.1` | - | `64.0 \| 1 \| 0.511 \| 125.2 \| 3139642 \| 13.8` |  |
| `py-reader \| quoted \| rows` | `8.0 \| 1 \| 0.072 \| 111.1 \| 2842861 \| 10.3` | - | `8.0 \| 1 \| 0.064 \| 125.0 \| 3198219 \| 13.7` |  |
| `velo-native \| quoted \| typed` | `64.0 \| 1 \| 0.675 \| 94.8 \| 2376824 \| 4.0` | - | `64.0 \| 1 \| 0.397 \| 161.2 \| 4041199 \| -` |  |
| `velo-vm \| quoted \| typed` | `8.0 \| 1 \| 0.754 \| 10.6 \| 271466 \| 34.6` | - | `8.0 \| 1 \| 0.545 \| 14.7 \| 375569 \| -` |  |
| `py-typed \| quoted \| typed` | `64.0 \| 1 \| 0.580 \| 110.3 \| 2766131 \| 10.3` | - | `64.0 \| 1 \| 0.530 \| 120.8 \| 3027087 \| 13.8` |  |
| `py-typed \| quoted \| typed` | `8.0 \| 1 \| 0.073 \| 109.6 \| 2803904 \| 10.3` | - | `8.0 \| 1 \| 0.067 \| 119.4 \| 3055000 \| 13.8` |  |
| `py-dictreader \| quoted \| typed` | `64.0 \| 1 \| 1.260 \| 50.8 \| 1273298 \| 10.6` | - | `64.0 \| 1 \| 0.980 \| 65.3 \| 1637098 \| 13.8` |  |
| `py-dictreader \| quoted \| typed` | `8.0 \| 1 \| 0.154 \| 51.9 \| 1329123 \| 10.1` | - | `8.0 \| 1 \| 0.123 \| 65.0 \| 1664106 \| 13.8` |  |
| **`\| py-pandas \| quoted \| typed \| \| \| skipped \| \| \| \|`** | |  |  | not on Linux |
| **`\| py-pandas \| quoted \| typed \| \| \| skipped \| \| \| \|`** | |  |  | not on Linux |
| `py-pandas \| quoted \| typed` | `64.0 \| 1 \| 0.434 \| 147.5 \| 3696673 \| 297.3` | - | - | not on macOS |
| `py-pandas \| quoted \| typed` | `8.0 \| 1 \| 0.060 \| 133.3 \| 3411417 \| 105.0` | - | - | not on macOS |
| `velo-native \| wide \| rows` | `64.0 \| 1 \| 0.251 \| 255.0 \| 453247 \| 3.9` | - | `64.0 \| 1 \| 0.215 \| 297.7 \| 529140 \| -` |  |
| `velo-vm \| wide \| rows` | `8.0 \| 1 \| 0.367 \| 21.8 \| 38749 \| 34.5` | - | `8.0 \| 1 \| 0.216 \| 37.0 \| 65838 \| -` |  |
| `py-reader \| wide \| rows` | `64.0 \| 1 \| 0.457 \| 140.0 \| 248939 \| 10.3` | - | `64.0 \| 1 \| 0.483 \| 132.5 \| 235538 \| 13.8` |  |
| `py-reader \| wide \| rows` | `8.0 \| 1 \| 0.057 \| 140.4 \| 249491 \| 10.3` | - | `8.0 \| 1 \| 0.059 \| 135.6 \| 241034 \| 13.8` |  |

## bench_ptrie_append_off

Source: [Linux](linux/report.md) line 682; [Windows](windows/report.md) line 588; [macOS](macos/report.md) line 674.

- Linux: not run (takes its sizes as arguments; its own gate runs it)
- Windows: not run (takes its sizes as arguments; its own gate runs it)
- macOS: not run (takes its sizes as arguments; its own gate runs it)

## bench_ptrie_append_on

Source: [Linux](linux/report.md) line 684; [Windows](windows/report.md) line 590; [macOS](macos/report.md) line 676.

- Linux: not run (takes its sizes as arguments; its own gate runs it)
- Windows: not run (takes its sizes as arguments; its own gate runs it)
- macOS: not run (takes its sizes as arguments; its own gate runs it)

## bench_ptrie_shapes

Source: [Linux](linux/report.md) line 1117; [Windows](windows/report.md) line 1023; [macOS](macos/report.md) line 1109.

| Row | Linux | Windows | macOS | Notes |
|---|---|---|---|---|
| `bench_ptrie_shapes (ptrie WIDTH=6) seed` | `5220 queries 1000 min clock 50 ms query budget 300 ms` | `5220 queries 1000 min clock 50 ms query budget 300 ms` | `5220 queries 1000 min clock 50 ms query budget 300 ms` |  |
| **`bytes: the structure's own requested bytes per key, key text excluded (B+text adds the str a key word points at); hash+sort's includes its sorted index (4 B/key)`** | |  |  |  |
| `== words n=1000 avg len` | `9.7 max len 22 avg shared prefix with the previous key 2.7 (keys built in 1 ms)` | `9.7 max len 22 avg shared prefix with the previous key 2.7 (keys built in 2 ms)` | `9.7 max len 22 avg shared prefix with the previous key 2.7 (keys built in 1 ms)` |  |
| **`shape ins-rnd ins-sort hit miss iter prefix pfx-keys range B/key B+text bulk`** | |  |  |  |
| **`ns/key ns/key ns/op ns/op ns/key us/q keys/q us/q ns/key`** | |  |  |  |
| `ptrie-hashed` | `112.1 115.0 31.3 30.3 41.6 5.49 4.1 17.96 25.1 35.7 87.9` | `236.5 286.7 62.8 54.5 149.3 11.08 4.1 29.57 25.1 35.7 191.5` | `89.6 89.0 43.1 32.7 27.9 3.50 4.1 11.21 24.7 35.3 64.4` |  |
| `radix` | `47.8 36.3 28.3 29.0 4.1 0.06 4.1 1.16 49.3 49.3 -` | `174.7 147.8 79.2 65.3 16.3 0.12 4.1 2.35 49.3 49.3 -` | `32.1 30.4 45.5 34.9 5.5 0.05 4.1 0.94 49.3 49.3 -` |  |
| `sorted-array` | `33.4 7.1 66.2 73.4 0.7 0.11 4.1 0.30 16.4 27.1 35.8` | `159.2 11.8 104.7 87.9 0.9 0.14 4.1 0.49 16.4 27.1 136.7` | `69.7 4.9 57.2 49.8 0.8 0.07 4.1 0.26 16.4 27.1 24.5` |  |
| `btree` | `21.0 22.4 65.1 67.1 0.7 0.12 4.1 0.34 25.0 35.7 -` | `114.6 67.6 108.1 91.7 0.9 0.14 4.1 0.56 25.0 35.7 -` | `34.7 26.1 63.2 55.2 0.8 0.07 4.1 0.29 25.0 35.7 -` |  |
| `hash+sort` | `12.6 12.6 21.5 25.1 0.7 0.13 4.1 0.36 53.2 63.9 20.8` | `25.7 25.6 46.7 42.6 0.9 0.16 4.1 0.54 53.2 63.9 140.6` | `11.3 11.3 30.6 28.2 0.8 0.08 4.1 0.29 53.2 63.9 26.6` |  |
| `== urls n=1000 avg len` | `53.2 max len 103 avg shared prefix with the previous key 28.0 (keys built in 1 ms)` | `53.2 max len 103 avg shared prefix with the previous key 28.0 (keys built in 4 ms)` | `53.2 max len 103 avg shared prefix with the previous key 28.0 (keys built in 2 ms)` |  |
| **`shape ins-rnd ins-sort hit miss iter prefix pfx-keys range B/key B+text bulk`** | |  |  |  |
| **`ns/key ns/key ns/op ns/op ns/key us/q keys/q us/q ns/key`** | |  |  |  |
| `ptrie-hashed` | `127.1 128.0 45.5 41.6 40.3 12.19 134.4 18.88 25.3 79.6 99.1` | `267.8 268.9 93.6 79.6 258.7 46.06 134.4 48.13 25.0 79.3 224.7` | `94.4 94.3 54.9 40.2 52.1 12.55 134.4 22.83 25.6 79.8 71.9` |  |
| `radix` | `65.1 56.4 47.0 44.0 4.2 0.61 134.4 1.09 67.1 67.1 -` | `213.5 165.4 105.1 84.4 10.9 1.27 134.4 2.01 67.1 67.1 -` | `51.5 46.5 60.1 52.4 6.3 0.88 134.4 1.04 67.1 67.1 -` |  |
| `sorted-array` | `35.9 6.8 68.8 67.9 0.7 0.40 134.4 0.33 16.4 70.7 35.1` | `253.1 14.9 161.1 144.8 0.9 1.18 134.4 1.10 16.4 70.7 234.3` | `118.9 7.4 106.9 104.1 0.8 0.71 134.4 0.62 16.4 70.7 51.6` |  |
| `btree` | `23.2 23.3 65.4 63.1 0.7 0.39 134.4 0.38 26.1 80.4 -` | `193.9 117.8 170.3 151.5 0.9 1.19 134.4 1.19 26.1 80.4 -` | `86.4 68.9 115.2 111.4 0.8 0.75 134.4 0.67 26.1 80.4 -` |  |
| `hash+sort` | `20.8 20.9 35.0 35.5 0.7 0.46 134.4 0.39 53.2 107.4 22.1` | `54.0 54.6 75.8 66.3 0.9 1.31 134.4 1.20 53.2 107.4 246.1` | `15.8 15.9 38.4 31.9 0.8 0.78 134.4 0.68 53.2 107.4 58.8` |  |
| `== symbols n=1000 avg len` | `41.6 max len 78 avg shared prefix with the previous key 21.4 (keys built in 1 ms)` | `41.6 max len 78 avg shared prefix with the previous key 21.4 (keys built in 3 ms)` | `41.6 max len 78 avg shared prefix with the previous key 21.4 (keys built in 2 ms)` |  |
| **`shape ins-rnd ins-sort hit miss iter prefix pfx-keys range B/key B+text bulk`** | |  |  |  |
| **`ns/key ns/key ns/op ns/op ns/key us/q keys/q us/q ns/key`** | |  |  |  |
| `ptrie-hashed` | `123.7 124.1 43.5 40.3 41.5 10.58 117.4 18.80 25.7 68.4 98.0` | `260.4 260.0 87.6 71.6 204.9 31.34 117.4 36.25 25.2 67.8 212.0` | `91.1 91.9 52.3 35.5 41.0 8.31 117.4 15.00 25.1 67.7 68.7` |  |
| `radix` | `55.3 46.1 40.1 39.5 4.0 0.54 117.4 1.15 61.4 61.4 -` | `207.1 165.0 89.3 73.2 11.6 1.14 117.4 2.26 61.4 61.4 -` | `42.1 36.2 50.3 44.2 6.0 0.74 117.4 0.94 61.4 61.4 -` |  |
| `sorted-array` | `34.8 7.0 67.3 72.1 0.7 0.35 117.4 0.32 16.4 59.1 36.2` | `205.5 14.1 153.9 128.1 0.9 0.90 117.4 0.70 16.4 59.1 193.1` | `97.0 7.2 89.8 85.5 0.8 0.48 117.4 0.43 16.4 59.1 37.7` |  |
| `btree` | `22.5 23.4 65.1 65.3 0.7 0.35 117.4 0.37 26.7 69.3 -` | `163.9 100.4 161.5 134.3 0.9 0.83 117.4 0.81 26.7 69.3 -` | `64.9 49.1 95.3 89.9 0.8 0.52 117.4 0.46 26.7 69.3 -` |  |
| `hash+sort` | `18.9 18.8 33.5 34.6 0.7 0.40 117.4 0.38 53.2 95.8 22.2` | `39.4 39.9 71.0 60.9 1.0 0.90 117.4 0.79 53.2 95.8 193.3` | `14.6 14.7 36.7 30.6 0.8 0.48 117.4 0.46 53.2 95.8 37.7` |  |
| `== ipv4 n=1000 avg len` | `12.8 max len 14 avg shared prefix with the previous key 9.0 (keys built in 1 ms)` | `12.8 max len 14 avg shared prefix with the previous key 9.0 (keys built in 2 ms)` | `12.8 max len 14 avg shared prefix with the previous key 9.0 (keys built in 1 ms)` |  |
| **`shape ins-rnd ins-sort hit miss iter prefix pfx-keys range B/key B+text bulk`** | |  |  |  |
| **`ns/key ns/key ns/op ns/op ns/key us/q keys/q us/q ns/key`** | |  |  |  |
| `ptrie-hashed` | `112.5 112.8 29.2 28.1 41.5 5.69 1.8 18.22 25.3 39.1 88.8` | `234.3 236.1 61.2 54.5 209.0 17.06 1.8 38.73 25.1 38.9 187.2` | `92.7 92.1 44.5 32.8 38.8 3.97 1.8 15.12 25.0 38.8 67.4` |  |
| `radix` | `60.5 39.1 34.4 33.5 4.5 0.06 1.8 1.13 47.0 47.0 -` | `163.7 135.3 76.1 65.8 12.7 0.10 1.8 1.87 47.0 47.0 -` | `38.0 29.9 47.1 38.9 4.4 0.04 1.8 0.70 47.0 47.0 -` |  |
| `sorted-array` | `35.2 7.6 67.9 71.8 0.7 0.11 1.8 0.32 16.4 30.3 37.6` | `201.1 12.8 123.5 114.3 0.9 0.18 1.8 0.82 16.4 30.3 191.2` | `91.8 6.2 82.2 76.1 0.8 0.11 1.8 0.40 16.4 30.3 35.7` |  |
| `btree` | `22.3 23.6 64.4 65.4 0.7 0.11 1.8 0.36 26.7 40.5 -` | `144.8 91.1 127.3 117.5 0.9 0.18 1.8 0.91 26.7 40.5 -` | `59.1 46.2 85.6 79.9 0.8 0.12 1.8 0.45 26.7 40.5 -` |  |
| `hash+sort` | `14.4 14.5 19.5 23.3 0.7 0.13 1.8 0.38 53.2 67.0 22.0` | `28.2 28.3 44.9 42.0 0.9 0.20 1.8 0.88 53.2 67.0 196.5` | `12.0 11.9 30.4 26.3 0.8 0.12 1.8 0.43 53.2 67.0 35.1` |  |
| `== u64 n=1000 avg len` | `8.0 max len 8 avg shared prefix with the previous key 0.0 (keys built in 0 ms)` | `8.0 max len 8 avg shared prefix with the previous key 0.0 (keys built in 0 ms)` | `8.0 max len 8 avg shared prefix with the previous key 0.0 (keys built in 0 ms)` |  |
| **`shape ins-rnd ins-sort hit miss iter prefix pfx-keys range B/key B+text bulk`** | |  |  |  |
| **`ns/key ns/key ns/op ns/op ns/key us/q keys/q us/q ns/key`** | |  |  |  |
| `ptrie-plain` | `95.6 90.1 13.7 14.2 3.2 - - 2.17 25.3 25.3 44.0` | `195.4 180.8 24.7 22.2 6.6 - - 4.04 25.3 25.3 82.2` | `68.7 64.0 11.4 11.9 2.3 - - 1.12 25.3 25.3 24.7` |  |
| `radix` | `33.3 26.3 9.8 8.0 5.2 - - 0.96 42.1 42.1 -` | `88.5 70.7 27.0 18.5 7.0 - - 1.14 42.1 42.1 -` | `19.5 19.3 8.1 5.9 4.7 - - 0.61 42.1 42.1 -` |  |
| `sorted-array` | `25.4 5.0 39.1 33.3 0.7 - - 0.12 16.4 16.4 36.5` | `91.2 7.0 25.4 25.3 0.9 - - 0.25 16.4 16.4 53.6` | `51.4 3.3 7.0 6.6 0.8 - - 0.20 16.4 16.4 13.4` |  |
| `btree` | `13.3 14.4 39.6 34.6 0.7 - - 0.13 26.1 26.1 -` | `45.5 32.2 40.4 40.7 1.0 - - 0.27 26.1 26.1 -` | `16.3 11.5 18.6 19.3 0.8 - - 0.21 26.1 26.1 -` |  |
| `hash+sort` | `4.9 5.0 6.8 12.4 0.7 - - 0.14 53.2 53.2 15.4` | `12.2 11.8 10.5 15.4 0.9 - - 0.26 53.2 53.2 43.7` | `5.3 5.2 6.6 11.7 0.8 - - 0.21 53.2 53.2 15.3` |  |
| `== words n=100000 avg len` | `10.8 max len 26 avg shared prefix with the previous key 4.7 (keys built in 56 ms)` | `10.8 max len 26 avg shared prefix with the previous key 4.7 (keys built in 100 ms)` | `10.8 max len 26 avg shared prefix with the previous key 4.7 (keys built in 48 ms)` |  |
| **`shape ins-rnd ins-sort hit miss iter prefix pfx-keys range B/key B+text bulk`** | |  |  |  |
| **`ns/key ns/key ns/op ns/op ns/key us/q keys/q us/q ns/key`** | |  |  |  |
| `ptrie-hashed` | `193.7 190.6 53.9 48.2 170.0 1120.07 358.5 1642.26 26.1 37.9 138.4` | `385.0 382.2 115.4 88.5 315.6 1870.94 376.2 3058.01 26.1 37.9 293.2` | `174.7 174.9 61.4 42.0 132.2 856.40 358.1 1260.63 26.1 37.9 119.3` |  |
| `radix` | `99.5 71.2 78.6 77.5 18.1 5.87 345.7 2.23 47.2 47.2 -` | `265.7 180.1 200.4 168.0 26.8 9.27 345.7 3.89 47.2 47.2 -` | `101.2 75.7 88.5 74.8 16.5 4.92 345.7 2.11 47.2 47.2 -` |  |
| `sorted-array -` | `8.7 177.7 180.4 0.7 1.38 345.7 0.54 21.0 32.8 161.7` | `33.8 364.4 355.6 0.9 3.15 345.7 1.40 21.0 32.8 296.9` | `9.8 184.2 179.8 0.8 1.07 345.7 0.56 21.0 32.8 126.1` |  |
| `btree` | `180.5 59.1 181.8 188.0 0.8 1.50 345.7 0.64 25.5 37.3 -` | `352.4 158.8 371.3 365.3 1.1 3.42 345.7 1.51 25.5 37.3 -` | `174.4 94.7 186.5 176.9 0.8 1.35 345.7 0.65 25.5 37.3 -` |  |
| `hash+sort` | `42.7 44.9 35.3 37.1 0.7 1.98 345.7 0.77 66.9 78.7 166.2` | `101.6 102.7 66.2 66.4 1.3 5.28 345.7 2.18 66.9 78.7 337.6` | `41.9 41.3 39.2 31.5 0.8 1.58 345.7 0.82 66.9 78.7 158.1` |  |
| `== urls n=100000 avg len` | `54.8 max len 123 avg shared prefix with the previous key 30.0 (keys built in 88 ms)` | `54.8 max len 123 avg shared prefix with the previous key 30.0 (keys built in 207 ms)` | `54.8 max len 123 avg shared prefix with the previous key 30.0 (keys built in 89 ms)` |  |
| **`shape ins-rnd ins-sort hit miss iter prefix pfx-keys range B/key B+text bulk`** | |  |  |  |
| **`ns/key ns/key ns/op ns/op ns/key us/q keys/q us/q ns/key`** | |  |  |  |
| `ptrie-hashed` | `229.1 228.7 84.7 81.9 191.0 1428.99 1547.8 1710.45 26.1 81.9 184.2` | `518.5 498.2 235.8 175.4 525.7 6615.84 1857.8 9035.15 26.1 81.9 411.9` | `187.7 189.4 82.0 60.2 212.9 1855.47 1647.2 2014.40 26.0 81.8 133.8` |  |
| `radix` | `172.2 105.4 133.9 133.5 20.4 20.01 1226.7 2.65 67.5 67.5 -` | `408.0 277.4 341.2 290.8 29.3 33.71 1226.7 4.40 67.5 67.5 -` | `146.6 99.2 120.3 116.7 21.4 14.17 1226.7 2.76 67.5 67.5 -` |  |
| `sorted-array -` | `10.6 204.8 215.7 0.7 4.87 1226.7 0.69 21.0 76.8 173.8` | `70.8 686.8 707.1 0.9 24.37 1226.7 4.41 21.0 76.8 516.4` | `11.9 289.6 288.7 0.8 7.35 1226.7 1.27 21.0 76.8 208.8` |  |
| `btree` | `200.8 64.3 212.8 230.6 0.8 5.58 1226.7 0.82 25.6 81.4 -` | `625.0 267.2 709.6 753.8 1.1 26.08 1226.7 4.65 25.6 81.4 -` | `275.1 190.9 296.6 298.3 0.8 8.04 1226.7 1.40 25.6 81.4 -` |  |
| `hash+sort` | `74.5 77.6 64.7 71.3 0.7 7.35 1226.7 1.07 66.9 122.7 185.8` | `180.9 181.0 201.7 154.5 1.3 40.04 1226.7 7.23 66.9 122.7 626.9` | `50.3 50.7 55.7 49.2 0.8 10.43 1226.7 1.88 66.9 122.7 251.3` |  |
| `== symbols n=100000 avg len` | `41.9 max len 105 avg shared prefix with the previous key 22.3 (keys built in 83 ms)` | `41.9 max len 105 avg shared prefix with the previous key 22.3 (keys built in 167 ms)` | `41.9 max len 105 avg shared prefix with the previous key 22.3 (keys built in 76 ms)` |  |
| **`shape ins-rnd ins-sort hit miss iter prefix pfx-keys range B/key B+text bulk`** | |  |  |  |
| **`ns/key ns/key ns/op ns/op ns/key us/q keys/q us/q ns/key`** | |  |  |  |
| `ptrie-hashed` | `222.2 219.6 74.9 71.1 182.1 1343.54 1098.6 1718.54 26.1 69.0 200.0` | `472.3 474.0 216.8 147.0 410.2 2851.22 1128.5 4584.23 26.1 69.0 380.9` | `183.1 186.3 80.0 50.2 166.8 982.91 1118.4 1220.96 26.1 69.0 128.3` |  |
| `radix` | `133.1 93.4 110.0 115.5 20.0 12.37 860.7 2.61 61.2 61.2 -` | `373.9 247.6 298.5 250.1 28.7 23.46 860.7 4.32 61.2 61.2 -` | `127.8 92.2 107.7 96.7 20.9 8.59 860.7 2.65 61.2 61.2 -` |  |
| `sorted-array -` | `9.9 198.4 204.0 0.7 3.22 860.7 0.65 21.0 63.9 167.8` | `63.7 599.3 596.0 0.9 14.77 860.7 3.02 21.0 63.9 380.9` | `12.1 243.2 238.6 0.8 4.51 860.7 0.88 21.0 63.9 160.9` |  |
| `btree` | `193.8 61.9 204.7 212.1 0.8 3.58 860.7 0.74 25.6 68.6 -` | `538.4 226.3 637.8 650.5 1.1 16.00 860.7 3.23 25.6 68.6 -` | `227.1 132.9 249.3 244.4 0.8 4.86 860.7 0.99 25.6 68.6 -` |  |
| `hash+sort` | `65.7 70.8 56.5 61.8 0.7 4.89 860.7 0.98 66.9 109.9 179.0` | `160.9 162.7 177.2 131.3 1.3 23.78 860.7 5.18 66.9 109.9 445.3` | `47.2 47.6 52.1 41.3 0.8 6.28 860.7 1.26 66.9 109.9 201.1` |  |
| `== ipv4 n=100000 avg len` | `13.3 max len 15 avg shared prefix with the previous key 10.6 (keys built in 48 ms)` | `13.3 max len 15 avg shared prefix with the previous key 10.6 (keys built in 99 ms)` | `13.3 max len 15 avg shared prefix with the previous key 10.6 (keys built in 44 ms)` |  |
| **`shape ins-rnd ins-sort hit miss iter prefix pfx-keys range B/key B+text bulk`** | |  |  |  |
| **`ns/key ns/key ns/op ns/op ns/key us/q keys/q us/q ns/key`** | |  |  |  |
| `ptrie-hashed` | `193.9 197.0 52.7 47.0 169.1 1107.59 4.6 1679.34 26.1 40.3 137.4` | `384.5 381.4 121.7 90.0 383.7 2331.36 4.7 3337.47 26.1 40.4 297.4` | `174.7 173.5 65.5 40.9 160.0 1221.57 4.6 1482.40 26.1 40.4 115.8` |  |
| `radix` | `117.6 69.9 99.1 93.2 13.6 0.16 4.8 1.81 48.5 48.5 -` | `282.7 171.3 197.1 172.4 21.0 0.23 4.8 3.06 48.5 48.5 -` | `115.2 71.9 87.8 81.0 10.1 0.12 4.8 1.52 48.5 48.5 -` |  |
| `sorted-array -` | `9.1 180.0 183.2 0.7 0.23 4.8 0.54 21.0 35.2 161.6` | `36.0 403.9 406.2 0.9 0.55 4.8 2.21 21.0 35.2 365.1` | `10.1 211.2 210.7 0.8 0.26 4.8 0.88 21.0 35.2 154.4` |  |
| `btree` | `182.8 57.9 184.8 189.1 0.8 0.25 4.8 0.66 25.5 39.8 -` | `395.9 190.0 417.4 456.5 1.1 0.92 4.8 2.60 25.5 39.8 -` | `204.1 123.5 218.3 217.4 0.8 0.27 4.8 0.96 25.5 39.8 -` |  |
| `hash+sort` | `42.0 41.9 33.9 35.6 0.7 0.30 4.8 0.79 66.9 81.2 167.2` | `102.4 102.2 75.1 67.7 1.3 1.08 4.8 3.70 66.9 81.2 422.7` | `38.5 38.2 38.8 28.2 0.8 0.36 4.8 1.28 66.9 81.2 194.9` |  |
| `== u64 n=100000 avg len` | `8.0 max len 8 avg shared prefix with the previous key 0.0 (keys built in 16 ms)` | `8.0 max len 8 avg shared prefix with the previous key 0.0 (keys built in 28 ms)` | `8.0 max len 8 avg shared prefix with the previous key 0.0 (keys built in 11 ms)` |  |
| **`shape ins-rnd ins-sort hit miss iter prefix pfx-keys range B/key B+text bulk`** | |  |  |  |
| **`ns/key ns/key ns/op ns/op ns/key us/q keys/q us/q ns/key`** | |  |  |  |
| `ptrie-plain` | `160.1 140.8 25.5 23.3 6.8 - - 354.09 26.1 26.1 106.5` | `313.8 285.7 47.6 40.6 10.9 - - 616.62 26.1 26.1 163.2` | `139.9 123.2 17.0 17.3 4.7 - - 173.87 26.1 26.1 65.3` |  |
| `radix` | `39.4 26.8 26.5 22.6 10.0 - - 1.34 43.7 43.7 -` | `119.3 85.9 54.0 34.8 15.3 - - 1.95 43.7 43.7 -` | `33.2 22.2 16.3 15.0 8.1 - - 1.03 43.7 43.7 -` |  |
| `sorted-array -` | `4.6 77.9 76.2 0.7 - - 0.16 21.0 21.0 86.5` | `13.9 87.0 98.9 0.9 - - 0.32 21.0 21.0 107.4` | `3.2 24.8 23.9 0.8 - - 0.23 21.0 21.0 48.9` |  |
| `btree` | `82.9 21.9 79.4 77.9 0.8 - - 0.20 25.4 25.4 -` | `120.0 67.3 98.1 96.1 1.1 - - 0.36 25.4 25.4 -` | `59.3 21.7 39.0 39.5 0.8 - - 0.25 25.4 25.4 -` |  |
| `hash+sort` | `22.8 24.1 8.6 12.5 0.7 - - 0.29 66.9 66.9 91.2` | `60.0 60.9 15.7 19.4 1.3 - - 0.63 66.9 66.9 121.7` | `20.4 19.9 6.4 10.4 0.8 - - 0.31 66.9 66.9 69.2` |  |
| `== words n=1000000 avg len` | `11.1 max len 27 avg shared prefix with the previous key 6.0 (keys built in 804 ms)` | `11.1 max len 27 avg shared prefix with the previous key 6.0 (keys built in 1521 ms)` | `11.1 max len 27 avg shared prefix with the previous key 6.0 (keys built in 620 ms)` |  |
| **`shape ins-rnd ins-sort hit miss iter prefix pfx-keys range B/key B+text bulk`** | |  |  |  |
| **`ns/key ns/key ns/op ns/op ns/key us/q keys/q us/q ns/key`** | |  |  |  |
| `ptrie-hashed` | `321.3 321.9 166.1 144.6 274.4 37396.50 2442.1 43184.66 21.4 33.5 265.9` | `599.3 609.6 349.5 255.3 528.9 48639.20 3003.0 123281.87 21.4 33.5 474.9` | `261.5 259.2 149.8 88.3 193.9 16120.20 3131.4 20939.12 21.4 33.5 167.0` |  |
| `radix` | `269.7 143.4 347.1 304.2 54.6 137.92 3202.6 6.01 47.7 47.7 -` | `552.6 282.1 590.8 485.6 70.3 218.37 3202.6 9.89 47.7 47.7 -` | `230.3 131.0 277.0 218.3 36.4 101.18 3202.6 4.60 47.7 47.7 -` |  |
| `sorted-array -` | `28.8 413.0 416.8 0.7 31.05 3202.6 1.64 16.8 28.9 273.6` | `65.8 1348.7 1436.4 0.9 72.99 3202.6 4.93 16.8 28.9 503.2` | `22.5 552.6 562.8 0.8 21.88 3202.6 1.67 16.8 28.9 184.3` |  |
| `btree` | `389.2 115.7 457.5 460.6 1.2 36.11 3202.6 1.88 25.5 37.6 -` | `1152.7 272.8 1296.9 1377.1 3.7 89.46 3202.6 5.45 25.5 37.6 -` | `406.9 154.1 540.4 546.8 1.2 30.85 3202.6 1.95 25.5 37.6 -` |  |
| `hash+sort` | `130.2 132.6 136.8 155.1 2.7 57.38 3202.6 3.02 54.3 66.5 291.2` | `185.4 186.7 243.0 244.5 10.1 153.76 3202.6 9.51 54.3 66.5 657.1` | `81.5 81.8 127.9 99.8 1.9 48.96 3202.6 3.89 54.3 66.5 263.1` |  |
| `== urls n=1000000 avg len` | `53.9 max len 125 avg shared prefix with the previous key 29.2 (keys built in 1105 ms)` | `53.9 max len 125 avg shared prefix with the previous key 29.2 (keys built in 2458 ms)` | `53.9 max len 125 avg shared prefix with the previous key 29.2 (keys built in 1066 ms)` |  |
| **`shape ins-rnd ins-sort hit miss iter prefix pfx-keys range B/key B+text bulk`** | |  |  |  |
| **`ns/key ns/key ns/op ns/op ns/key us/q keys/q us/q ns/key`** | |  |  |  |
| `ptrie-hashed` | `386.1 367.5 227.1 200.3 344.7 39435.47 349.5 45088.58 21.4 76.3 317.2` | `650.6 690.8 478.2 316.5 888.9 87157.15 391.5 152239.03 21.4 76.3 547.8` | `300.1 299.5 181.4 149.1 315.9 31896.16 325.5 40762.17 21.4 76.3 217.4` |  |
| `radix` | `341.5 193.3 431.6 360.0 75.0 120.57 2622.7 8.79 67.3 67.3 -` | `647.4 329.3 706.2 576.9 80.5 159.76 2622.7 11.18 67.3 67.3 -` | `292.4 188.0 318.0 262.3 44.6 63.15 2622.7 5.12 67.3 67.3 -` |  |
| `sorted-array -` | `34.4 511.8 511.9 0.7 15.62 2622.7 2.07 16.8 71.7 308.0` | `94.7 1861.6 1959.9 0.9 121.70 2622.7 8.76 16.8 71.7 878.9` | `32.6 806.9 856.8 0.8 29.21 2622.7 3.33 16.8 71.7 308.7` |  |
| `btree` | `480.1 156.7 571.9 569.7 1.3 18.18 2622.7 2.32 25.5 80.4 -` | `1548.9 357.5 1811.2 1933.7 3.7 134.16 2622.7 8.94 25.5 80.4 -` | `643.3 292.1 808.2 861.2 1.1 31.44 2622.7 3.75 25.5 80.4 -` |  |
| `hash+sort` | `155.2 159.3 173.1 178.9 2.7 25.79 2622.7 3.40 54.3 109.3 325.4` | `226.4 228.5 388.9 289.0 10.1 262.85 2622.7 15.98 54.3 109.3 1205.7` | `115.6 115.6 158.3 147.2 1.8 55.66 2622.7 7.23 54.3 109.3 424.6` |  |
| `== symbols n=1000000 avg len` | `41.6 max len 108 avg shared prefix with the previous key 22.0 (keys built in 1041 ms)` | `41.6 max len 108 avg shared prefix with the previous key 22.0 (keys built in 2008 ms)` | `41.6 max len 108 avg shared prefix with the previous key 22.0 (keys built in 896 ms)` |  |
| **`shape ins-rnd ins-sort hit miss iter prefix pfx-keys range B/key B+text bulk`** | |  |  |  |
| **`ns/key ns/key ns/op ns/op ns/key us/q keys/q us/q ns/key`** | |  |  |  |
| `ptrie-hashed` | `365.8 371.5 208.2 183.2 322.0 39019.86 406.9 45342.04 21.4 64.0 295.3` | `636.7 637.0 464.3 296.0 639.6 51362.43 533.8 139569.97 21.4 64.0 530.0` | `295.1 293.1 185.4 143.0 238.1 16961.28 640.4 22319.02 21.4 64.0 195.7` |  |
| `radix` | `302.3 181.9 393.2 329.5 73.0 53.70 1841.5 8.02 61.0 61.0 -` | `600.2 316.0 654.5 521.6 76.8 103.86 1841.5 10.99 61.0 61.0 -` | `261.9 173.6 335.5 232.2 41.1 42.52 1841.5 4.96 61.0 61.0 -` |  |
| `sorted-array -` | `35.5 496.1 502.0 0.7 10.51 1841.5 2.00 16.8 59.3 309.7` | `93.5 1910.7 1862.0 0.9 69.69 1841.5 7.19 16.8 59.3 615.6` | `31.9 719.5 751.6 0.8 15.58 1841.5 2.62 16.8 59.3 237.3` |  |
| `btree` | `469.9 152.9 556.3 564.7 1.3 12.10 1841.5 2.25 25.4 68.0 -` | `1459.0 320.7 1728.6 1826.4 3.7 80.22 1841.5 7.57 25.4 68.0 -` | `576.3 218.9 719.7 773.0 1.1 18.40 1841.5 3.09 25.4 68.0 -` |  |
| `hash+sort` | `155.9 154.5 171.7 178.0 2.8 18.33 1841.5 3.81 54.3 96.9 319.7` | `217.5 217.7 366.1 282.1 10.1 151.35 1841.5 12.70 54.3 96.9 774.7` | `101.5 100.7 157.4 125.5 1.8 29.61 1841.5 5.45 54.3 96.9 313.3` |  |
| `== ipv4 n=1000000 avg len` | `13.2 max len 15 avg shared prefix with the previous key 10.6 (keys built in 686 ms)` | `13.2 max len 15 avg shared prefix with the previous key 10.6 (keys built in 1354 ms)` | `13.2 max len 15 avg shared prefix with the previous key 10.6 (keys built in 585 ms)` |  |
| **`shape ins-rnd ins-sort hit miss iter prefix pfx-keys range B/key B+text bulk`** | |  |  |  |
| **`ns/key ns/key ns/op ns/op ns/key us/q keys/q us/q ns/key`** | |  |  |  |
| `ptrie-hashed` | `329.2 333.5 169.9 149.5 283.4 37401.05 3.2 43341.11 21.4 35.6 263.9` | `603.6 594.3 347.8 259.0 619.2 56136.15 3.2 126837.43 21.4 35.6 478.8` | `268.2 265.6 153.8 87.9 223.4 20212.04 4.2 23750.34 21.4 35.6 166.5` |  |
| `radix` | `292.0 142.0 391.9 312.4 49.0 0.63 5.4 5.61 48.0 48.0 -` | `558.1 257.8 576.0 482.7 69.8 0.84 5.4 9.47 48.0 48.0 -` | `236.7 122.1 238.3 199.7 27.5 0.37 5.4 3.28 48.0 48.0 -` |  |
| `sorted-array -` | `28.8 438.2 440.4 0.7 0.65 5.4 1.85 16.8 31.0 281.4` | `72.3 1413.4 1524.1 0.9 2.11 5.4 6.20 16.8 31.0 603.3` | `25.3 594.5 617.4 0.8 0.75 5.4 2.20 16.8 31.0 216.2` |  |
| `btree` | `421.9 131.8 510.1 494.5 1.3 0.80 5.4 1.92 25.5 39.7 -` | `1237.4 297.3 1355.8 1471.8 3.7 2.17 5.4 6.45 25.5 39.7 -` | `455.1 188.1 581.5 626.1 1.2 1.07 5.4 2.72 25.5 39.7 -` |  |
| `hash+sort` | `124.2 123.4 141.0 153.8 2.8 1.21 5.4 3.24 54.3 68.5 294.7` | `184.3 182.9 239.6 242.7 10.3 3.79 5.4 11.59 54.3 68.5 777.3` | `79.2 79.9 130.2 101.6 1.9 1.86 5.4 4.62 54.3 68.5 301.4` |  |
| `== u64 n=1000000 avg len` | `8.0 max len 8 avg shared prefix with the previous key 0.0 (keys built in 242 ms)` | `8.0 max len 8 avg shared prefix with the previous key 0.0 (keys built in 360 ms)` | `8.0 max len 8 avg shared prefix with the previous key 0.0 (keys built in 146 ms)` |  |
| **`shape ins-rnd ins-sort hit miss iter prefix pfx-keys range B/key B+text bulk`** | |  |  |  |
| **`ns/key ns/key ns/op ns/op ns/key us/q keys/q us/q ns/key`** | |  |  |  |
| `ptrie-plain` | `195.4 165.9 62.6 35.7 6.5 - - 2623.10 21.4 21.4 124.8` | `410.3 336.9 150.3 96.0 14.9 - - 7063.24 21.4 21.4 173.4` | `161.7 141.0 26.0 18.4 3.6 - - 1453.27 21.4 21.4 72.9` |  |
| `radix` | `65.4 23.8 103.7 36.6 26.6 - - 2.85 39.0 39.0 -` | `152.4 76.9 224.1 135.3 34.8 - - 4.82 39.0 39.0 -` | `44.4 19.3 52.7 20.3 14.5 - - 1.79 39.0 39.0 -` |  |
| `sorted-array -` | `4.3 132.9 114.0 0.7 - - 0.33 16.8 16.8 110.6` | `10.8 247.8 206.3 0.9 - - 0.70 16.8 16.8 128.4` | `3.2 38.9 32.0 0.8 - - 0.28 16.8 16.8 59.2` |  |
| `btree` | `112.1 26.0 140.1 127.9 1.2 - - 0.33 25.4 25.4 -` | `187.6 82.4 241.3 227.9 3.6 - - 0.90 25.4 25.4 -` | `82.2 29.4 66.1 64.5 1.0 - - 0.34 25.4 25.4 -` |  |
| `hash+sort` | `32.9 34.7 26.6 39.2 2.7 - - 1.03 54.3 54.3 124.7` | `66.7 68.6 57.7 68.1 10.1 - - 2.87 54.3 54.3 192.9` | `24.4 24.5 15.6 29.1 1.8 - - 1.06 54.3 54.3 92.7` |  |
| **`all answers match the oracle`** | |  |  |  |

## bench_sodium

Source: [Linux](linux/report.md) line 1995; Windows: not in its report; [macOS](macos/report.md) line 1988.

| Row | Linux | Windows | macOS | Notes |
|---|---|---|---|---|
| **`# sodium benchmark (report)`** | |  |  |  |
| **`Each row is one run of one operation's loop: its wall time alone`** | |  |  |  |
| **`(process start excluded), the rate, and the process's peak`** | |  |  |  |
| **`resident size. x25519: client sessions (one X25519 and one`** | |  |  |  |
| `BLAKE2b each); argon2: Argon2id derivations,` | `2 passes over 64 MiB;` | - | `2 passes over 64 MiB;` |  |
| `aead: XChaCha20-Poly1305 over` | `64 KiB chunks, as MB/s.` | - | `64 KiB chunks, as MB/s.` |  |
| **`\| Contender \| Operation \| n \| Trial \| s \| Rate \| Peak MB \|`** | |  |  |  |
| `velo-native \| x25519` | `4000 \| 1 \| 0.124 \| 32258.1 /s \| 2.8` | - | `4000 \| 1 \| 0.109 \| 36697.2 /s \| -` |  |
| `velo-vm \| x25519` | `4000 \| 1 \| 0.124 \| 32258.1 /s \| 20.4` | - | `4000 \| 1 \| 0.087 \| 45977.0 /s \| -` |  |
| **`\| py-pynacl \| x25519 \| \| \| skipped \| \| \|`** | |  |  | not on Linux |
| `py-pynacl \| x25519` | `4000 \| 1 \| 0.087 \| 45977.0 /s \| 13.1` | - | - | not on macOS |
| `velo-native \| argon2` | `10 \| 1 \| 0.266 \| 37.6 /s \| 66.8` | - | `10 \| 1 \| 0.350 \| 28.6 /s \| -` |  |
| `velo-vm \| argon2` | `10 \| 1 \| 0.256 \| 39.1 /s \| 83.1` | - | `10 \| 1 \| 0.349 \| 28.7 /s \| -` |  |
| **`\| py-pynacl \| argon2 \| \| \| skipped \| \| \|`** | |  |  | not on Linux |
| `py-pynacl \| argon2` | `10 \| 1 \| 0.262 \| 38.2 /s \| 77.0` | - | - | not on macOS |
| `velo-native \| aead` | `4096 \| 1 \| 0.134 \| 1910.4 MB/s \| 3.5` | - | `4096 \| 1 \| 0.315 \| 812.7 MB/s \| -` |  |
| `velo-vm \| aead` | `4096 \| 1 \| 0.134 \| 1910.4 MB/s \| 21.2` | - | `4096 \| 1 \| 0.309 \| 828.5 MB/s \| -` |  |
| **`\| py-pynacl \| aead \| \| \| skipped \| \| \|`** | |  |  | not on Linux |
| `py-pynacl \| aead` | `4096 \| 1 \| 0.139 \| 1841.7 MB/s \| 13.1` | - | - | not on macOS |

## Against 0.1.4 (by hand, not by `bench_summary.py`)

Re-add this section after regenerating the file: the tool rewrites it
whole.

The tables above put the three platforms side by side for this release
only. The change since 0.1.4 is in [vs-0.1.4.md](vs-0.1.4.md): an
interleaved A/B of `bench_lang_eval` on each box, 0.1.4 (1ce017285 plus
the steady-state wrapper) against 0.1.5 (3f46a6901), with every row over
10% slower labelled. The rulings, by label:

- **Accepted: the `process` hash level is the default** (NEWS,
  docs/security-hashing.md): keyed rows 24, 25, 26 and 27, native, on all
  three platforms (row 24: +191% Linux, +157% Windows, +43% macOS).
- **Accepted (gitea #2233)**: daemon mode's stdlib imports, +12% to +55%
  (Linux, macOS).
- **Accepted**: JSON parse, row 21 native (+14% Linux, +18% Windows); HTTP,
  row 17 (VM +13% and native +10% on Linux).
- **Accepted (gitea #2242: the `fast` hash level's gap, 0.1.6)**: row 13
  set ops, native (+14% Linux, +18% Windows).
- **Accepted, cause not investigated**: row 31 native (+17% Windows, +15%
  macOS) and row 36 VM (+26% Windows, +19% macOS).
- **Windows only, layout suspected (gitea #2245)**: rows 12 and 10 native
  on Windows (+23%, +15%).
- **The Windows VM interpreter**: the Windows VM is 13-20% slower than
  0.1.4 on interpreter-bound rows (30 +20%, 2 +15%, 5 +13%; row 32's +19%
  is within its noise). About 7% is code
  layout, and about 8-12% is a gradual creep in MSVC's code for the switch
  interpreter; native code is not affected. Profile-guided optimisation
  recovers most of it (row 2 is 13% faster than 0.1.4) and is planned for
  0.1.6 (gitea #2238). Measured on the i7-11700 with MSVC 14.52, idle box,
  3 interleaved runs.
- **macOS: FMA off for VM parity** (NEWS, gitea #2232): rows 7 and 33
  native (+28%, +26%).
- **macOS: tier-sensitive, see gitea #2236**: row 2 native (+17%) and row
  38 VM (+11%).

The cores sweep (the automatic parallel comprehension's speedup) is
[cores-sweep.md](cores-sweep.md).

## How to reproduce

```sh
tools/bench_summary.py docs/reports/0.1.5 --strict
```
