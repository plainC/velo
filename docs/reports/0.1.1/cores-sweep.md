<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.1 cores sweep (`tools/cores_sweep.sh`, gitea #336, #447)

| Field | Value |
|---|---|
| Timestamp (local) | 2026-10-14 00:36 +0300 |
| Velo version | 0.1.1 |
| Binary | build-rel (Release) at a923149d; code unchanged through 4a4f947a |
| CPU | AMD Ryzen 9 9950X (16 cores / 32 threads) |
| Load average at start | 0.33 0.90 1.97 (idle: no lanes, no builds) |
| Command | `tools/cores_sweep.sh --velo build-rel/src/velo` (default scale) |

Every run is checked (checksums, httpbench failures); timings are never gated.

```
== parallel for: 2000 slots x 3000-step LCG (VM and native)
  cores 1      0.2446 s  speedup  1.00x   native    0.0187 s  speedup  1.00x
  cores 2      0.1264 s  speedup  1.94x   native    0.0112 s  speedup  1.67x
  cores 4      0.0687 s  speedup  3.56x   native    0.0073 s  speedup  2.56x
  cores 8      0.0396 s  speedup  6.18x   native    0.0056 s  speedup  3.34x
  cores 16     0.0308 s  speedup  7.94x   native    0.0047 s  speedup  3.98x
== Domain fan-out: 500 children x 3000-step LCG (VM and native; senders placed since #447 S3)
  cores 1      0.0642 s  speedup  1.00x   native    0.0065 s  speedup  1.00x
  cores 2      0.0375 s  speedup  1.71x   native    0.0048 s  speedup  1.35x
  cores 4      0.0222 s  speedup  2.89x   native    0.0043 s  speedup  1.51x
  cores 8      0.0155 s  speedup  4.14x   native    0.0050 s  speedup  1.30x
  cores 16     0.0156 s  speedup  4.12x   native    0.0047 s  speedup  1.38x
== stdlib web server, 16 concurrent clients x 200 requests (apps-velo/httpbench.velo --self; VM and native)
  cores 1       20416 req/s  p99     1164 us  speedup  1.00x   native     44518 req/s  speedup  1.00x
  cores 2       27185 req/s  p99     2391 us  speedup  1.33x   native     60391 req/s  speedup  1.36x
  cores 4       40807 req/s  p99     1079 us  speedup  2.00x   native     68753 req/s  speedup  1.54x
  cores 8       42372 req/s  p99     1615 us  speedup  2.08x   native     78285 req/s  speedup  1.76x
  cores 16      37506 req/s  p99     1450 us  speedup  1.84x   native     42400 req/s  speedup  0.95x

```

## Reading it

- **Scale caveat.** At the default scale the native runs are 5-20 ms end to
  end, so process start-up and cluster boot are a large share of each
  timing: the native speedups understate scaling, and the native Domain row
  (6.5 ms at 1 core) is too short to scale at all. The VM rows, 10x longer,
  are the better read of the runtime's scaling; a larger `--scale` is the
  instrument for native.
- **parallel for:** VM 7.9x at 16 cores (6.2x at 8); native 4.0x at 16.
- **Domain fan-out** (children send, the owner receives on main's core):
  VM 4.1x from 8 cores on; the single receiver is the ceiling (multi-home
  receivers = #470).
- **Web server** (16 keep-alive clients x 200 requests, client and server in
  one process): VM 2.0x at 4-8 cores, native 1.8x at 8; both fall back at
  16 cores (native 0.95x) -- the keep-alive clients stay on core 0
  (their session loop receives, DEC-447-5) and no load balancing exists
  yet (S6, after #448).
