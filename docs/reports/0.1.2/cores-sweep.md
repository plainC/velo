<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.2 cores sweep (`tools/cores_sweep.sh`, gitea #336, #447)

| Field | Value |
|---|---|
| Timestamp (local) | 2026-10-30 20:25 +0200 |
| Velo version | 0.1.2 |
| Binary | build-rel (Release) at d02a8c2b |
| CPU | AMD Ryzen 9 9950X (16 cores / 32 threads) |
| Load average at start | 0.76 1.78 2.87 (no lanes, no builds; the release report had just finished) |
| Command | `tools/cores_sweep.sh --velo build-rel/src/velo` (default scale) |

Every run is checked (checksums, httpbench failures); timings are never gated.

```
== parallel for: 2000 slots x 3000-step LCG (VM and native)
  cores 1      0.1780 s  speedup  1.00x   native    0.0175 s  speedup  1.00x
  cores 2      0.0942 s  speedup  1.89x   native    0.0114 s  speedup  1.54x
  cores 4      0.0531 s  speedup  3.35x   native    0.0073 s  speedup  2.40x
  cores 8      0.0325 s  speedup  5.48x   native    0.0055 s  speedup  3.18x
  cores 16     0.0311 s  speedup  5.72x   native    0.0054 s  speedup  3.24x
== Domain fan-out: 500 children x 3000-step LCG (VM and native; senders placed since #447 S3)
  cores 1      0.0479 s  speedup  1.00x   native    0.0062 s  speedup  1.00x
  cores 2      0.0285 s  speedup  1.68x   native    0.0048 s  speedup  1.29x
  cores 4      0.0176 s  speedup  2.72x   native    0.0038 s  speedup  1.63x
  cores 8      0.0124 s  speedup  3.86x   native    0.0034 s  speedup  1.82x
  cores 16     0.0122 s  speedup  3.93x   native    0.0032 s  speedup  1.94x
== stdlib web server, 16 concurrent clients x 200 requests (apps-velo/httpbench.velo --self; VM and native)
  cores 1       25977 req/s  p99      890 us  speedup  1.00x   native     45309 req/s  speedup  1.00x
  cores 2       43365 req/s  p99      825 us  speedup  1.67x   native     54002 req/s  speedup  1.19x
  cores 4       58523 req/s  p99      616 us  speedup  2.25x   native     69966 req/s  speedup  1.54x
  cores 8       61604 req/s  p99      547 us  speedup  2.37x   native     72034 req/s  speedup  1.59x
  cores 16      36779 req/s  p99      624 us  speedup  1.42x   native     41076 req/s  speedup  0.91x
```

## Reading it

- The scale caveat from 0.1.1 stands: native runs are 3-20 ms end to end, so
  start-up is a large share and the native speedups understate scaling. A
  single run of each row; read small differences as noise.
- **Faster at one core, so the speedup ratio fell.** VM `parallel for` at 1
  core went from 0.2446 s to 0.1780 s, and at 16 cores stayed at 0.031 s:
  7.9x became 5.7x with the same absolute time. Domain fan-out likewise: 0.0642
  to 0.0479 s at 1 core, 0.0156 to 0.0122 s at 16. Compare seconds, not ratios.
- **Web server:** VM up about 45 % at 8 cores (42372 to 61604 req/s) and 27 %
  at 1 core. Both backends still fall back at 16 cores (native 0.91x).
