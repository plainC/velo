<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.2 HTTPS benchmark (`apps-velo/httpbench.velo --self-tls`, gitea #160)

| Field | Value |
|---|---|
| Timestamp (local) | 2026-10-30 20:25 +0200 |
| Binary | build-rel (Release) at d02a8c2b |
| CPU | AMD Ryzen 9 9950X (16 cores / 32 threads); load 0.72 at start |
| Command | `velo --quiet --cores N apps-velo/httpbench.velo [--ka] --self-tls tests/fixtures/tls/localhost.{cert,key}.pem 16 200` (VM) |
| Server | httpbench's own minimal TLS server: the numbers measure the client's TLS cost more than a server's (see httpbench's header) |

| Cores | Mode | req/s | p50 | p99 | wall | ok | failed |
|---|---|---|---|---|---|---|---|
| 1 | keep-alive | 26309 | 310 us | 1033 us | 121 ms | 3200 | 0 |
| 1 | handshake per request | 334 | 47715 us | 52906 us | 9572 ms | 3200 | 0 |
| 4 | keep-alive | 31441 | 230 us | 573 us | 101 ms | 3200 | 0 |
| 4 | handshake per request | 378 | 42004 us | 44544 us | 8457 ms | 3200 | 0 |
| 8 | keep-alive | 30325 | 254 us | 580 us | 105 ms | 3200 | 0 |
| 8 | handshake per request | 378 | 42004 us | 43810 us | 8452 ms | 3200 | 0 |
| 1 | plain HTTP `--self` (reference) | 24716 | 587 us | 813 us | 129 ms | 3200 | 0 |

## Reading it

- Compare with `docs/reports/0.1.1/https-bench.md`. Keep-alive is up (23-27k
  to 26-31k req/s).
- Handshake per request is unchanged at about 3 ms per request, effectively
  serialized (318-377 to 334-378 req/s).
