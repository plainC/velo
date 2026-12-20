<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.1 HTTPS benchmark (`apps-velo/httpbench.velo --self-tls`, gitea #160)

| Field | Value |
|---|---|
| Timestamp (local) | 2026-10-14 00:45 +0300 |
| Binary | build-rel (Release) at a923149d (code unchanged through a858f817) |
| CPU | AMD Ryzen 9 9950X (16 cores / 32 threads); load 0.50 at start, idle |
| Command | `velo --quiet --cores N apps-velo/httpbench.velo [--ka] --self-tls tests/fixtures/tls/localhost.{cert,key}.pem 16 200` (VM) |
| Server | httpbench's own minimal TLS server (accept, handshake, answer `hello` on a keep-alive connection): the numbers measure the client's TLS cost more than a server's (see httpbench's header) |

Every run: 3200 / 3200 requests ok, 0 failed.

| Cores | Mode | req/s | p50 | p99 | wall |
|---|---|---|---|---|---|
| 1 | keep-alive (3184 reused) | 23362 | 335 us | 924 us | 136 ms |
| 4 | keep-alive | 26772 | 271 us | 2253 us | 119 ms |
| 8 | keep-alive | 27504 | 254 us | 2918 us | 116 ms |
| 1 | handshake per request | 318 | 51.3 ms | 53.0 ms | 10.05 s |
| 4 | handshake per request | 377 | 42.0 ms | 44.9 ms | 8.48 s |
| 8 | handshake per request | 377 | 42.0 ms | 43.9 ms | 8.47 s |
| 1 | plain HTTP `--self`, connection per request (reference) | 19800 | 717 us | 974 us | 161 ms |

## Reading it

- Keep-alive HTTPS is as fast as plain HTTP here (23-27k req/s): once the
  session exists, TLS record cost is small.
- **Handshake-per-request is the cost centre: ~3 ms per request,
  effectively serialized** (p50 ~ 16 clients x 3 ms) and barely scaling
  with cores. Two known contributors: the client builds a fresh TLS
  context per request (`httpclient._tls_ctx`; gitea #516 -- on Windows
  the same build overran a 50 ms slice), and TLS-handle-holding clients
  stay on their spawner's core (`arg-chan-handle`, #490). Measuring the
  STDLIB server's TLS path under external clients is the next instrument.

## Raw output

```
== --cores 1 --ka 16 clients x 200
url       https://localhost:20749/
mode      keep-alive
clients   16 x 200 requests
ok        3200
failed    0
reused    3184
wall      136 ms
req/s     23362
p50       335 us
p99       924 us
max       54016 us
rc=0
== --cores 1 (handshake per request) 16 clients x 200
url       https://localhost:25331/
mode      one connection per request
clients   16 x 200 requests
ok        3200
failed    0
wall      10049 ms
req/s     318
p50       51260 us
p99       52988 us
max       58367 us
rc=0
== --cores 4 --ka 16 clients x 200
url       https://localhost:17987/
mode      keep-alive
clients   16 x 200 requests
ok        3200
failed    0
reused    3184
wall      119 ms
req/s     26772
p50       271 us
p99       2253 us
max       47935 us
rc=0
== --cores 4 (handshake per request) 16 clients x 200
url       https://localhost:13937/
mode      one connection per request
clients   16 x 200 requests
ok        3200
failed    0
wall      8482 ms
req/s     377
p50       42009 us
p99       44896 us
max       46789 us
rc=0
== --cores 8 --ka 16 clients x 200
url       https://localhost:35027/
mode      keep-alive
clients   16 x 200 requests
ok        3200
failed    0
reused    3184
wall      116 ms
req/s     27504
p50       254 us
p99       2918 us
max       47378 us
rc=0
== --cores 8 (handshake per request) 16 clients x 200
url       https://localhost:27825/
mode      one connection per request
clients   16 x 200 requests
ok        3200
failed    0
wall      8466 ms
req/s     377
p50       42007 us
p99       43895 us
max       44549 us
rc=0
== plain --self, --cores 1, 16x200 (reference)
url       http://127.0.0.1:15341/
mode      one connection per request
clients   16 x 200 requests
ok        3200
failed    0
wall      161 ms
req/s     19800
p50       717 us
p99       974 us
max       10846 us
rc=0
```
