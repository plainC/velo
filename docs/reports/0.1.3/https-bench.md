<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.3 HTTPS benchmark (`apps-velo/httpbench.velo --self-tls`, gitea #160)

| Field | Value |
|---|---|
| Timestamp (local) | 2026-11-15 09:07 +0200 |
| Binary | build-rel (Release) at 6b64d8a03 |
| CPU | AMD Ryzen 9 9950X (16 cores / 32 threads); load 0.51 at start |
| Command | `velo --quiet --cores N apps-velo/httpbench.velo [--ka] --self-tls tests/fixtures/tls/localhost.{cert,key}.pem 16 200` (VM) |
| Server | httpbench's own minimal TLS server: the numbers measure the client's TLS cost more than a server's (see httpbench's header) |
| Affinity | none (multi-core) |

| Cores | Mode | req/s | p50 | p99 | wall | ok | failed |
|---|---|---|---|---|---|---|---|
| 1 | keep-alive | 27162 | 311 us | 378 us | 117 ms | 3200 | 0 |
| 1 | handshake per request | 356 | 44957 us | 48529 us | 8973 ms | 3200 | 0 |
| 4 | keep-alive | 35038 | 221 us | 402 us | 91 ms | 3200 | 0 |
| 4 | handshake per request | 373 | 42906 us | 45113 us | 8566 ms | 3200 | 0 |
| 8 | keep-alive | 30893 | 287 us | 455 us | 103 ms | 3200 | 0 |
| 8 | handshake per request | 376 | 42411 us | 44451 us | 8500 ms | 3200 | 0 |
| 1 | plain HTTP `--self` (reference) | 21328 | 719 us | 1103 us | 150 ms | 3200 | 0 |

## Reading it

- Compare with `docs/reports/0.1.2/https-bench.md`. Keep-alive is up at 1-4
  cores (26.3k -> 27.2k at 1, 31.4k -> 35.0k at 4) and level at 8 (30.3k ->
  30.9k).
- Handshake per request is unchanged at about 2.7 ms per request, effectively
  serialized (334-378 to 356-376 req/s).
- The plain-HTTP reference row at 1 core is 14% lower (24716 -> 21328 req/s,
  one run, at 6b64d8a03); the cores sweep's 1-core web row (at f4fb4eea9) is
  8% lower too, while 8-16 cores are much faster (`cores-sweep.md`). Listed
  under Known costs in `docs/release-0.1.3.md`.
