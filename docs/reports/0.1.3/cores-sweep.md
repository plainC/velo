<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.3 cores sweep (`tools/cores_sweep.sh`, gitea #336, #447)

| Field | Value |
|---|---|
| Timestamp (local) | 2026-11-15 17:45 +0200 |
| Velo version | 0.1.3 |
| Binary | build-rel (Release) at f4fb4eea9 |
| CPU | AMD Ryzen 9 9950X (16 cores / 32 threads) |
| Load average at start | 0.55 1.04 2.64 (no lanes, no builds; after the release report and the bench A/B) |
| Command | `tools/cores_sweep.sh --velo build-rel/src/velo` (default scale) |
| Affinity | none: a multi-core sweep is not pinned (`--cpus` applies to the single-thread benches only) |

Every run is checked (checksums, httpbench failures); timings are never gated.

```
== parallel for: 2000 slots x 3000-step LCG (VM and native)
  cores 1      0.1473 s  speedup  1.00x   native    0.0186 s  speedup  1.00x
  cores 2      0.0762 s  speedup  1.93x   native    0.0115 s  speedup  1.62x
  cores 4      0.0438 s  speedup  3.36x   native    0.0074 s  speedup  2.51x
  cores 8      0.0279 s  speedup  5.28x   native    0.0052 s  speedup  3.58x
  cores 16     0.0240 s  speedup  6.14x   native    0.0043 s  speedup  4.33x
== Domain fan-out: 500 children x 3000-step LCG (VM and native; senders placed since #447 S3)
  cores 1      0.0397 s  speedup  1.00x   native    0.0066 s  speedup  1.00x
  cores 2      0.0247 s  speedup  1.61x   native    0.0044 s  speedup  1.50x
  cores 4      0.0154 s  speedup  2.58x   native    0.0034 s  speedup  1.94x
  cores 8      0.0116 s  speedup  3.42x   native    0.0032 s  speedup  2.06x
  cores 16     0.0104 s  speedup  3.82x   native    0.0031 s  speedup  2.13x
== stdlib web server, 16 concurrent clients x 200 requests (apps-velo/httpbench.velo --self; VM and native)
  cores 1       23922 req/s  p99     1083 us  speedup  1.00x   native     42122 req/s  speedup  1.00x   timed     24539 req/s
  cores 2       38767 req/s  p99      945 us  speedup  1.62x   native     75466 req/s  speedup  1.79x   timed     42714 req/s
  cores 4       61059 req/s  p99      600 us  speedup  2.55x   native    120513 req/s  speedup  2.86x   timed     71587 req/s
  cores 8      102923 req/s  p99      338 us  speedup  4.30x   native    154926 req/s  speedup  3.68x   timed     98264 req/s
  cores 16     125979 req/s  p99      234 us  speedup  5.27x   native    173582 req/s  speedup  4.12x   timed    118459 req/s
```

## Reading it

- A single run of each row; native rows are 3-20 ms end to end, so start-up
  is a large share and their speedups understate scaling. Compare seconds,
  not ratios.
- **The VM is faster than 0.1.2 at every core count:** `parallel for`
  0.1780 -> 0.1473 s at 1 core (-17%), -19% at 2, -18% at 4 and 0.0311 ->
  0.0240 s at 16; Domain fan-out 0.0479 -> 0.0397 s at 1 (-17%), -13% at 2,
  -12.5% at 4. Native `parallel for` and fan-out at 1 core read +6% (0.0175 ->
  0.0186 s, 0.0062 -> 0.0066 s), a single run of a 6-19 ms program.
- **Web server scales much further:** VM 61.6k -> 102.9k req/s at 8 cores and
  36.8k -> 126.0k at 16, where 0.1.2 fell back; native 72.0k -> 154.9k at 8
  and 41.1k -> 173.6k at 16 (4.1x). At 1-2 cores it is lower: VM -8% at 1
  (25977 -> 23922 req/s) and -11% at 2 (43365 -> 38767), native -7% at 1
  (45309 -> 42122). The `timed` column (`httpbench --duration`, #914) agrees
  within 10% at 1, 8 and 16 cores; it reads 10.2% higher at 2 and 17% at 4
  (61059 against 71587).
