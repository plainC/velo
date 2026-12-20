<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Hardening Velo: denial-of-service defences, their exceptions, and settings

This guide is for people who deploy Velo programs. It covers four things:

- what the runtime and the standard library bound by default, so that a hostile
  peer cannot exhaust a program's time, descriptors or memory;
- the few places that stay unbounded on purpose, and what to use there;
- the settings that harden an internet-facing deployment;
- the settings that make a program as fast and small as possible in a
  closed or embedded environment, where every input is trusted.

Every default below holds on both backends: the bytecode VM (`velo prog.velo`)
and native code (`velo --emit-exe`). The full audit, one row per input with its
probe and its pin, is [dos-census.md](dos-census.md). The row ids in this guide
(S1, H2, F14...) are that table's.

## 1. What is bounded by default

The tables are grouped by what an attacker controls. Each row gives the default,
the knob that changes it, and what the program sees when the bound fires.
Timeouts are in milliseconds (an `int`), or a duration literal where the
reference says so (`timeout=5s`), or `None` for no deadline. Section 3 gives the
one rule they all follow.

Error values used below:

- `IoError(path, code)` is the socket and file error. Its codes are in
  `include/velo/types.h`: 1413 too large (`fs.ErrorKind.TOO_LARGE`), 1500
  connect failed, 1502 read failed, 1503 write failed (peer closed or reset),
  1504 read timeout, 1505 write timeout, 1506 accept timeout, 1507 another
  write failure, 1508 connect timeout, 1509 accept failed (out of descriptors
  or buffers), 1510 the name resolver's queue is full.
- `http.HttpError(msg, status, pos)` is a request that cannot be served;
  `status` is the HTTP status the server answers with.
- `httpclient.ClientError(msg, code)`, where `code` is one of the `err_*`
  constants: `err_connect` 2, `err_tls` 3, `err_timeout` 4, `err_protocol` 5,
  `err_io` 6, `err_too_large` 7.
- `websocket.WsError(msg, close_code, io_code)`: `close_code` is the RFC 6455
  Close status the library already sent (1002, 1007, 1008, 1009) or 0, and
  `io_code` is the socket code (1504, 1505...) or 0.
- A FAULT is not a value: it ends the task that raised it (and propagates like
  any fault). Faults below always mean a programming error (a bad argument),
  never something a peer can cause.

### 1.1 A slow or silent peer

A peer that connects and then sends nothing, or one byte at a time, or stops
reading what you send. No socket wait holds a scheduler thread: every socket
and TLS call parks its task on the descriptor, so the cost of a slow peer is
one task and one descriptor, never a thread.

| What | Default | Knob | What the program sees |
|---|---|---|---|
| `connect(host, port)` | 30 s | `timeout=` | `IoError` 1508; `timeout=None` leaves it to the kernel (about 130 s on Linux) |
| `sock_write` / `sock_write_bytes` to a peer that stops reading | 30 s for the whole call | `timeout=` | `IoError` 1505. A write that times out may already have sent part of the data: close the connection, do not retry the write |
| `sock_send` (framed) | 30 s | `timeout=` | a fault, like every `sock_send` failure |
| `write_tls` / `write_tls_bytes` | 30 s | `timeout=` | `TlsError`, `tls.last_error_is_timeout()` is True |
| `sock_read`, `read_tls`, `handshake_tls`, `accept` without `timeout=` | no deadline | `timeout=` | see section 2.1 |
| `http.serve` / `serve_ready`: each read of a request | 30 s (`http.default_read_timeout_ms`) | `read_timeout=` | the server answers `408` and closes |
| `http.serve`: a whole request (slowloris) | 30 s from its first byte; for the first request from the accept, the TLS handshake included | `request_timeout=` | `408`, or a close after the first request |
| `http.serve` / `serve_ready`: an idle keep-alive connection (`serve_tls` closes after each request and takes no `idle_timeout`) | 20 s (and at most `read_timeout`) | `idle_timeout=` | the connection is closed |
| `http.serve`: a client that never reads its response | 30 s per write (`http.default_write_timeout_ms`) | `write_timeout=` | the connection is closed |
| `serve_tls` / `serve_ready_tls`: the TLS handshake | bounded by `read_timeout` as a whole | `read_timeout=` | the connection is closed |
| `http.serve`: draining a refused request before closing | 64 KiB and 2 s in all | fixed | the connection is closed |
| `httpclient` request: each connect, handshake, read and write | 30 s (`httpclient.default_timeout_ms`) | `io_timeout=` | `ClientError`, `err_timeout` |
| `httpclient` request: the whole request, connect to last byte | 300 s (`httpclient.default_total_timeout_ms`) | `total_timeout=` | `ClientError`, `err_timeout` |
| `websocket.ws_recv`: each read | 30 s | `io_timeout=` | `WsError(_, 0, 1504)` between messages, which is NOT fatal (the stream is still usable: ping and read again); mid-message it is fatal (1002 sent) |
| `ws_recv`: a whole message, from its first byte | 60 s; pings in between do not re-arm it | `message_timeout=` | Close 1008 sent, `io_code` 1504 |
| `ws_recv(closing=True)`: the wait for the peer's Close | 5 s in all; data that arrives meanwhile is dropped | `close_timeout=` | `WsError(_, 0, 1504)` |
| `ws_connect` / `ws_connect_tls`: the whole 101 handshake reply | its `io_timeout`, 30 s | `io_timeout=` | `WsError` |
| `ws_send_*`, `ws_ping`, `ws_close` | 30 s | `io_timeout=` | `WsError`, `io_code` 1505 |
| `subprocess.run` / `subprocess.call` | no deadline: a command runs as long as it runs (the command is the program's own) | `run_timeout=` | the command is stopped (SIGTERM, then SIGKILL after a grace period) and its status is `TimedOut()` |

| `pq.connect` / `pq.connect_raw` to a server that does not answer | 30 s, sent to libpq as whole seconds rounded up (at least 2 s), per host and per address | `connect_timeout=`, `None` for none | a null `Conn`, as for any failed connect |
| A PostgreSQL statement that runs long | the server's own setting | `statement_timeout=` on `pq.connect` | the server cancels the statement, and the query fails |

A `pq` result has no size bound: see section 2.4.

### 1.2 Floods: many connections, many requests, chosen keys

| What | Default | Knob | What the program sees |
|---|---|---|---|
| Open connections to `http.serve` (and `serve_ready`, `serve_tls`) | half of `os.fd_limit()` (the soft `RLIMIT_NOFILE`), at least 16 and at most 10000; on Windows 10000 | `max_open=`, `0` for no cap | at the cap the server stops accepting and the kernel's backlog holds new clients; a handler that faults gives its slot back |
| Accepts over a server's life | no limit | `max_conns=` (0 = forever) | the server returns after that many accepts |
| `listen` backlog | `SOMAXCONN` (4096 on current Linux, clamped by `net.core.somaxconn`); 4096 for `listen_shared` | the kernel's `net.core.somaxconn` | the kernel refuses or drops connections past it |
| The process running out of descriptors while `http.serve` accepts | the accept fails with `IoError` 1509 and the loop backs off 100 ms, doubling to 1 s while it repeats | fixed | the server keeps running and serves again once descriptors are free |
| Calls waiting for a resource behind `http.mount` | 1024 | `mount(..., max_queue=)`, `0` for no cap | the next call is answered `503` with `Retry-After: 1` at once |
| A call to a resource behind `http.mount` that is not answered | 30 s, its time in the queue included | `mount(..., ask_timeout=)`, `None` for none | `504`; the call stays queued (and counts toward `max_queue`), the resource still runs it and its answer is dropped |
| Name lookups for `connect(host, port)` | 8 resolver threads, at most 256 lookups waiting | fixed | with the queue full, `IoError` 1510 at once (a local overload, not a network failure) |
| Ping flood on a WebSocket | 64 pings and pongs per `ws_recv` call | `max_control_frames=`, `0` for no cap | Close 1008 |
| Interim `1xx` replies to `httpclient` | 16 | fixed | `ClientError`, `err_protocol` |
| TLS renegotiation | refused on every context, server and client; TLS 1.2 is the minimum | fixed | the handshake or the session fails |
| Spawned tasks | 65536 live tasks at once (`VELO_CONFIG_MAX_TASKS`, a build constant); a nursery grows to 2^20 children | build constant | the spawn faults |

**Hash flooding.** An attacker who chooses the keys a program stores (the
fields of a JSON object, a query string) could make every key land on one slot
of a `Dict` or `Set`, so that each insert walks all the earlier ones. Velo
hashes str and bytes keys with SipHash-1-3 and int-like keys with a keyed mix,
under a key drawn at random from the operating system when the process starts.
A probe-length guard backs this up at every level: an insert that steps over
far more occupied slots than ordinary keys produce makes the container re-key
itself. Iteration is always insertion order, so no hash reaches a program's
output. The level is set by `velo --hash=fast|process|container` or the
`VELO_HASH` environment variable; the default is `process`. The full story,
including the costs and the limits, is [security-hashing.md](security-hashing.md).

### 1.3 Sizes

| What | Default | Knob | What the program sees |
|---|---|---|---|
| HTTP request head (`http.serve`, `read_request`) | 8 KiB (`http.max_header_bytes`); request target 2 KiB (`http.max_request_target_bytes`) | fixed | `431` / `414` |
| HTTP request body | 1 MiB (`http.max_body_bytes`), checked against `Content-Length` before reading | fixed | `413` |
| Chunked request body | wire bytes and decoded bytes both capped at `max_body_bytes`; a chunk-size line at 256 bytes; trailers at 8 KiB | fixed | `400` / `413` |
| `httpclient` reply body | 16 MiB (`httpclient.max_response_bytes`), checked before reading a declared length and while reading | fixed | `ClientError`, `err_too_large` |
| `httpclient` chunked reply | wire bytes at twice `max_response_bytes`; at most 262144 data chunks; a trailer at 64 KiB | fixed | `ClientError`, `err_too_large` (the trailer: `err_protocol`) |
| `httpclient` reply head | 64 KiB | fixed | `ClientError`, `err_protocol` |
| WebSocket message | 1 MiB (`websocket.default_max_message_bytes`), checked from the frame header before reading | `ws_recv(..., max_message_bytes=)` | Close 1009 |
| WebSocket control frame (ping, pong, close) | 125 bytes, as RFC 6455 requires | fixed | Close 1002 |
| WebSocket fragments | 1024 frames per message | fixed | Close 1009 |
| `subprocess.run` captured output | 64 MiB per stream (`subprocess.default_max_output_bytes`) | `max_output=`, `0` for no cap | the stream is closed and `run` fails with `IoError` 1413 once the command has ended. The peak is about twice the cap per stream while the capture is joined |
| `fs.read_file` | NO cap by default (section 2.2) | `max_bytes=` | `IoError` 1413, after reading at most `max_bytes` + 1 bytes |
| A `logging` record's message | 16 KiB, before any `basic_config` too | `basic_config(max_message_bytes=)`, `0` for no cap | the message is cut at a character boundary and ends `... (N bytes cut)`. There is no rate limit: a program that logs every request lets a peer write as fast as it sends requests, so log at a level a peer cannot drive per request, or rotate and cap the log outside the program (journald, logrotate) |
| `json.parse` / `json.serialize` nesting | 512 levels | `max_depth=` | `JsonError` (a fault from `serialize`) |
| The C streaming JSON parser (`velo/formats/json.h`) | 1024 open containers (`VELO_CONFIG_JSON_DEPTH_LIMIT`, a build constant) | build constant | the parse fails, "Nesting too deep" |
| `xml.parse` / `xml.reader` | depth 256, a token 16 MiB; no entities, no DTD | `max_depth=` | an `XmlError` ([xml-design.md](xml-design.md) section 5) |
| `csv` readers | a record 16 MiB (`csv.default_max_record_bytes`), 65536 fields (`csv.default_max_fields`); a whole-text `parse` is about 70x the text at worst; a long record fed in small chunks is quadratic | `max_record_bytes=`, `max_fields=` | a `CsvError` ([csv-design.md](csv-design.md) section 5) |
| `zlib.decompress` | 64 MiB of output (`zlib.default_max_output`) | `max_output=`, `0` for no cap | a `ZlibError`, `err_too_large` ([zlib-design.md](zlib-design.md) section 7) |
| `zlib.Inflater` | 64 KiB per `next()` (`zlib.slice_bytes`), always; NO total cap by default | `inflater(max_output=, max_ratio=)` | a final `ZlibError`, `err_too_large` / `err_ratio` |
| `gzip.file_reader` / `socket_reader` | 64 KiB per `next()`, always; a line 1 MiB (`gzip.default_max_line_bytes`, longer ones in pieces; reading one costs up to about 20 times its bytes natively); NO total cap and no socket deadline by default | `max_output=`, `max_ratio=`, `io_timeout=`, `readline(max_bytes=)` | a final `ZlibError` / `IoError` |
| `gzip.decompress` | 64 MiB of output (`zlib.default_max_output`) | `max_output=`, `0` for no cap | a `ZlibError`, `err_too_large` |
| `image.decode_png` / `decode_png8` / `png_info` | 128 Mpx (`image.default_max_pixels`) and a tensor's 2^28 samples, from IHDR before decoding; an axis at most 2^24; the decoder's memory at `3 * max(filtered, decoded) + 1 MiB` (4x for Adam7); at most 256 text chunks, 1 MiB per value, 8 MiB in all | `max_pixels=`, `0` for no pixel cap (the axis fence and the memory budget stay) | an `ImageError`: `err_too_large`, `err_memory`, `err_metadata` ([image-design.md](image-design.md) section 7) |
| `image.load_png` / `load_png8` | the file at 256 MiB (`image.default_max_bytes`); the peak about twice the file while it decodes | `max_bytes=`, `0` for no cap | an `ImageError`, `err_input_too_large` |
| `image.decode_bundle` / `decode_layer` / `bundle_info` / `load_bundle` | each image as `decode_png`; 256 Mpx in all (`image.default_max_total_pixels`); 64 layers (`image.default_max_layers`); one text budget per bundle (256 chunks, 8 MiB); a layer holds no layer; `load_bundle`'s file at 256 MiB as `load_png` | `max_pixels=`, `max_total_pixels=`, `max_layers=`, `max_bytes=` (`0` for no cap); the text budget is fixed | an `ImageError`: `err_too_large`, `err_memory`, `err_metadata`, `err_corrupt`, `err_truncated`, `err_input_too_large` ([ai-container-design.md](ai-container-design.md) section 5) |
| `Image.resize` (and `Image16`, `ImageF32`) | 128 Mpx (`image.default_max_pixels`) and a tensor's 2^28 samples; the work buffer at most the larger image | `max_pixels=`, `0` for no pixel cap (the tensor cap stays) | a FAULT: the size is the program's, not a file's |
| `http.request_body_decoded` | 1 MiB decoded (`http.max_body_bytes`) | fixed | an `HttpError`, 413 (400 corrupt, 415 an unknown coding) |
| An `httpclient` reply's gzip or deflate coding | decoded under 16 MiB (`httpclient.max_response_bytes`), the coded body under it too | fixed; `decompress=False` leaves the body coded | a `ClientError`, `err_too_large` (`err_protocol` corrupt) |
| `html.parse` | depth 256 | `max_depth=` | an `HtmlError` |
| `safetensors` header | 100 MB (`safetensors.max_header_bytes`) and at most the file size, checked before allocating | fixed | a `SafetensorsError` |
| `s * n`, `xs * n`, `ljust` / `rjust` / `center` / `zfill` | a result of at most 2^31-1 bytes or elements, checked before allocating | fixed | a fault, `out of memory` |
| A format width or precision (`format(x, spec)` with a computed `spec`) | 4096 (`VELO_LANG_FORMAT_MAX`); a literal over it is a compile error | fixed | a fault at run time, `format(): width is too large` (or precision) |
| `read` / `read_at` on a file | 1 MiB per call | fixed | the call returns at most that |
| `sodium.verify_password`: the cost a stored hash names | 1 GiB of memory, 8 passes, 1 lane, read from the string before Argon2 runs (libsodium alone takes up to 4 TiB and 2^32 passes); the string at 127 bytes | `max_memory=`, `max_ops=`, `max_lanes=` | a `CryptoError`, `err_too_costly` (`err_bad_hash` for a malformed string) ([sodium-design.md](sodium-design.md) section 8) |
| Argon2 runs in flight (`hash_password`, `verify_password`, `derive_key_from_password`) | the offload pool's helpers at park sites, one per scheduler elsewhere: peak memory (helpers + schedulers) x `max_memory`, which must stay under the process's limit (Argon2 touches every page it maps: past a cgroup limit the process is killed, not faulted); the queue has no limit and is shared with `fs` | `VELO_FILE_HELPERS` | the call waits for a helper, its task parked; a cancelled call's job not yet started does no work |
| `sodium.derive_key_from_password` | no default cost: `ops=` and `memory=` are required (8 KiB..4 TiB) | the call's own | a FAULT outside libsodium's range |
| `sodium` opens (`decrypt`, `secretbox_open`, `box_open`, `seal_open`, `open_signed`, `verify`) of hostile bytes | one pass over the input; the MAC or signature is checked before any plaintext is written; the output is at most the input | none (the input is the caller's) | a `CryptoError` (`err_forged`, `err_too_short`, `err_bad_signature`), never a fault ([sodium-design.md](sodium-design.md) section 8) |
| `sodium` secretstream (`Decryptor.pull`) | a chunk costs its own bytes (the caller frames chunks, so a length-prefixed or fixed-size read bounds one); NO total cap: a stream of any length is legitimate, so a reader that must bound one counts what it pulled | none | a `CryptoError`; a truncated stream is caught only by `finish()` (`err_truncated`) |
| `hashlib` / `sodium.generichash` and their streaming hashers | constant state (a BLAKE2b or SHA-2 state); the input is read once | none | nothing to bound; a digest size, key, salt or person out of range is a FAULT |

## 2. The deliberate exceptions

These are unbounded on purpose. Each is a case where a bound by default would
break legitimate programs, or where the bound belongs to the protocol layer
above. Each says what to use when the input is not yours.

### 2.1 Raw reads, accepts and TLS handshakes have no default deadline (S4, T1)

`sock_read`, `sock_read_bytes`, `read_tls`, `read_tls_bytes`, `handshake_tls`
and an `accept` without `timeout=` wait as long as it takes. A long-lived
connection waiting for its peer is legitimate (a chat client, a pub-sub
subscriber), and the wait holds a task and a descriptor, never a thread. The
protocol layers carry their own bounds: `http`, `httpclient` and `websocket`
all pass a deadline to every read they make.

**Use instead:** when you read from a peer you do not trust with the raw
calls, pass `timeout=` on every read and handshake. Bound the whole
exchange too, since a peer can keep a per-read deadline alive by dripping one
byte at a time: take a deadline once (`monotonic_ns()` plus the budget) and
pass each read only the milliseconds left before it, as `http.serve` does
for `request_timeout`. A `with Domain(30s) as d:` block is not enough on its
own: its deadline bounds waits on the block's children (`await`, `recv`, a
call of a task that parks), not a read the block's own code makes. A read
run in a task the block calls is cancelled at the deadline, and the caller
then faults with `the Domain's deadline expired`, not a value.

Both forms of `accept` return `Socket ! IoError`: when the process or the
system is out of descriptors or buffers, the call returns `IoError` 1509
rather than ending the task. A server loop of your own should back off on
1509, as `http.serve` does (100 ms, doubling to 1 s), so that it serves
again once descriptors are free.

### 2.2 `fs.read_file` has no size cap by default (F1)

A program's own files (its configuration, its data) are not untrusted, and a
cap there would only break large files.

**Use instead:** when the path comes from a client, pass `max_bytes=`:
`fs.read_file(path, max_bytes=1048576)`. Past it the call fails with
`IoError` 1413 having read at most `max_bytes` + 1 bytes, so `/dev/zero` or
an endless pipe costs nothing. Also confine such paths with `--file-root`
(section 4).

### 2.3 `Chan()` is unbounded (L1)

`send` on a `Chan()` never parks, so a fast sender and a slow receiver grow
the channel's buffer without limit. A bounded default would change where every
program's `send` parks, a semantic change across all code.

**Use instead:** `Chan(N)` (or `Chan(cap=N)`) wherever untrusted input drives
the sender, such as a channel that carries a client's requests. A full
bounded channel parks the sender, which pushes back on the client.

### 2.4 PostgreSQL (`pq`) results (F14)

`pq.exec` and `pq.exec_params` return the whole result: libpq buffers every
row before the call returns, so a query that returns a huge result costs that
much memory. The connect is bounded by default and a statement can be
(section 1.1); the size of a result is not.

**Use instead:** bound the result in SQL (`LIMIT`), and pass
`statement_timeout=` to `pq.connect` so that the server cancels a long
statement. A streaming read that lets a caller stop after N rows is planned
(gitea #2027).

### 2.5 The residue of the hash-flooding defence

- `--hash=fast` is not protected: its hash functions are public and take no
  key. Use it only where every key is yours (section 5).
- A program built with the CMake helper (`velo_add_executable`,
  `cmake/VeloEmitExe.cmake`) cannot bake a hash level in, as
  `velo --emit-exe --hash=` can; set `VELO_HASH` where it runs (gitea #2015).
- The runs one cached daemon process serves (`velo --attach` of a plain
  program) share that process's key. They are one process to this defence.
- Early in boot, before the kernel's random pool is seeded, the key read from
  `/dev/urandom` may be weak (CPython makes the same trade).

## 3. The one timeout rule

Every socket and TLS `timeout=` (`sock_read` / `sock_read_bytes`, `sock_write`
/ `sock_write_bytes`, `sock_send`, `accept`, `connect`, `read_tls` /
`read_tls_bytes`, `write_tls` / `write_tls_bytes`, `handshake_tls`) and every
`http`, `httpclient` and `websocket` timeout keyword reads its value the same
way:

- **a duration or an `int` of milliseconds**, 0 to 2^32-1, is the deadline;
- **`0` polls**: the call does what it can now (a read returns what is there,
  an accept takes a waiting peer) and otherwise returns its timeout error at
  once, never waiting;
- **`None`**, or an `int | None` holding None, is no deadline;
- **no keyword** is the family's default: none for a read, an accept or a
  handshake; 30 s for a connect and a write; the defaults in section 1 for
  the stdlib knobs;
- **a negative value faults.**

A `us` or `ns` duration literal rounds UP to whole milliseconds (`500us` is
`1ms`), so a positive duration is never 0 and never turns into a poll.

**The exceptions.** Some knobs fault on `0`, because a poll has no use there
and a 0 would only make every operation fail:

- `http.serve`'s `request_timeout` (positive or None; every request would
  be late);
- `httpclient`'s `io_timeout` and `total_timeout` (positive or None: a polled
  connect fails);
- `websocket`'s `ws_connect` / `ws_connect_tls` `io_timeout` and
  `ws_recv`'s `message_timeout` (positive or None);
- `subprocess`'s `run_timeout` (positive or None; 0 would stop every command
  at once);
- `with Domain(0ms)` (a deadline that expires at once). `Domain()` and
  `Domain(None)` are unbounded.

And two read 0 their own way:

- `http.serve`'s `drain_timeout` (the graceful-stop wait, 5 s by default) is
  a plain `int`: 0 stops at once, and there is no None;
- a `select`'s `timeout 0:` arm polls: every case is tried once, then the
  timeout body runs.

`idle_timeout=0` and `close_timeout=0` are polls, like the general rule: no
wait for a next request, and only a Close that is already there.

## 4. Hardening a deployment

Most of the work is already done by the defaults. What is left is the
environment around the program and the few places where only you know the
right bound.

**Hash flooding.** Keep the default `process` level; never run `fast` on
input you do not control. `--hash=container` hashes ints by SipHash too and
gives every dict and set its own key, at about twice the cost on int-keyed
native code. For an emitted program, `velo --emit-exe --hash=container`
bakes the level in, and `VELO_HASH` overrides it when the program runs.
Never set `--hash-seed` or `VELO_HASH_SEED` on a server: a fixed seed makes
every hash predictable (it is for tests).

**Confine the file surface.** `velo --file-root=<dir> prog.velo` confines
the program's file calls (`open`, reads and writes, `with <file>`, the
`path` queries) to `<dir>`: a relative path resolves against it and an
absolute path is refused. An emitted program takes the same root from the
`VELO_FILE_ROOT` environment variable. On Linux the kernel enforces it
(`openat2` with `RESOLVE_BENEATH`, symlinks contained); elsewhere it is a
path check. Details: [file-root.md](file-root.md).

**Descriptors.** `http.serve`'s default `max_open` is half the soft
descriptor limit, so raising the limit (`ulimit -n 65536`, or
`LimitNOFILE=` in a systemd unit) raises the connection cap with it, up to
10000. Pass `max_open=` yourself when the program also holds many files or
outgoing connections, or when each connection is expensive.

**Memory.** No library bound is a substitute for a memory limit on the
process. Run a server under a cgroup limit (systemd's `MemoryMax=`, or a
container's memory limit), so the kernel stops the one process, not the
machine. Inside a program, `with Domain(memory=64MB):` gives one piece of
work its own budget: past it, that work faults with "the Domain's memory
budget ... is spent" while the rest of the program runs on
([ref-14](lang/ref-14-the-standard-library-cancel-d-cooperatively.md)).

**TLS.** Every context speaks TLS 1.2 or later and refuses renegotiation.
`httpclient` always verifies the server: it takes the `ca=` file if given,
else `$SSL_CERT_FILE` when set (it replaces the defaults, as in OpenSSL; set
but unreadable is an error, never a fall-through), else the operating
system's root store where there is one (Windows), else the first readable
PEM bundle of the distribution's usual paths. It never makes an unverified
session. Keep server keys out of the program: `tls.server_context` takes
their paths at run time.

**Defaults to tighten for an internet-facing server.** The defaults are
safe, but they are sized for any server. For a small API:

- `request_timeout=10000` and `idle_timeout=5000` on `serve` if no client
  needs longer;
- a `max_open=` sized for the work each connection does;
- `mount(..., max_queue=)` sized to what the resource can serve within a
  client's patience, and `ask_timeout=` no longer than that patience;
- `max_message_bytes=` on `ws_recv` sized to the largest message your
  protocol has, and `Chan(N)` for every channel a client feeds;
- `max_bytes=` on every `fs.read_file` of a path a client names.

**Checklist.**

- [ ] `--hash` is `process` (the default) or `container`; no hash seed is set.
- [ ] `--file-root` (or `VELO_FILE_ROOT`) confines the files the program opens.
- [ ] The descriptor limit is raised, and `max_open` is set or left at half of it.
- [ ] The process runs under a memory limit (cgroup `MemoryMax`).
- [ ] Every raw `sock_read`, `read_tls`, `handshake_tls` and `accept` on an
      untrusted peer passes `timeout=`, the exchange as a whole has a deadline
      of its own, and a server loop of your own backs off on `IoError` 1509
      from `accept`.
- [ ] Every `fs.read_file` of a client-named path passes `max_bytes=`.
- [ ] Every channel a client's input drives is `Chan(N)`.
- [ ] Every `pq.connect` passes `statement_timeout=` (and keeps the
      default `connect_timeout`), and queries are bounded with `LIMIT`.
- [ ] Logging is not driven per request, or the log is capped outside.

## 5. Closed or embedded environments: running as fast as possible

When every input is trusted (a batch job, a device with no network peer, a
benchmark), the defences have little to defend. Most of them cost almost
nothing: a deadline is a clock read when a call parks, and a cap is a counter
compare. Turning them off is about allowing what they refuse (a long-lived
connection, a big output), not about speed. The hash level and the build are
where the speed is.

**The hash level.** `--hash=fast` (or `VELO_HASH=fast`, or
`velo --emit-exe --hash=fast` to bake it in) hashes with FNV-1a and splitmix64
and no key: the same hashes in every run. On int keys the default `process`
level's keyed mix measured no cost over `fast`; str and bytes keys pay
SipHash-1-3 instead of FNV-1a. Bench rows 39-41 of `bench/bench_lang_eval.c`
measure the three levels on your machine. `fast` is unprotected against
chosen keys (section 2.5).

**Caps and deadlines off.** Each knob of section 1 that has one takes its
"no bound" value: `None` for the timeouts (`timeout=None`,
`request_timeout=None`, `idle_timeout=None`, `total_timeout=None`,
`message_timeout=None`, `ask_timeout=None`...) and `0` for the counts (`max_open=0`,
`max_queue=0`, `max_output=0`, `max_control_frames=0`). The cost of each is
what it stops refusing: an unbounded wait on a peer that never answers, or an
unbounded buffer. The fixed size caps of the `http` server and client and
the parsers' depth limits are not knobs.

**Builds.**

- Build velo as Release (`cmake -B build -DCMAKE_BUILD_TYPE=Release`):
  `velo --emit-exe` links the runtime libraries of the velo build it runs
  from, so a Debug velo gives a Debug runtime. The emitted program itself
  is compiled at `-O2` with `$CFLAGS` added; an emitted program's link keeps
  only the code it reaches ([build-options.md](dev/build-options.md)).
- `-DVELO_ARCH_POPCNT=ON` lets the compiler assume the POPCNT instruction,
  so a bit count is one inlined instruction instead of a run-time dispatch.
  It is a compatibility promise: the binary then needs a 2008 or later x86
  CPU (the x86-64-v2 baseline). Leave it off for anything that must run on
  older hardware. The same holds for any `-march=` you add to `$CFLAGS`.
- `VELO_CONFIG_TINY=1` (a C define: `-DVELO_CONFIG_TINY=1` in the runtime's
  build flags) drops the message text of the runtime's C-level task
  exceptions, keeping the code and the source line. It saves storage in a
  small C embedding; it does not make programs faster, and the standard
  build and test suite run with it off.
- `-DVELO_TENSOR_ACCEL` is ON when a CBLAS library is found at configure time
  and speeds up tensor code; `-DVELO_TENSOR_ACCEL=OFF` drops the dependency.

**Checklist.**

- [ ] velo is built Release, and so is the runtime an emitted program links.
- [ ] `--hash=fast` only if every key the program stores is trusted.
- [ ] Deadlines `None` and caps `0` only where a bound would refuse real work.
- [ ] `-DVELO_ARCH_POPCNT=ON` and `-march=` only for hardware you know.
- [ ] `VELO_CONFIG_TINY=1` only for a C embedding short of storage.

## 6. Where to read more

- [dos-census.md](dos-census.md): every input, its bound, its probe and its
  pin, and the rulings (DEC-DOS-*, DEC-TIMEOUT-*) behind the defaults.
- [security-hashing.md](security-hashing.md): hash flooding, the levels and
  their limits.
- [file-root.md](file-root.md): the file-system sandbox.
- The language reference: sockets and their deadlines in
  [ref-15](lang/ref-15-symbolic-dimensions.md), the `http`, `tls` and
  `websocket` modules in [ref-16](lang/ref-16-symbolic-dimensions-sock-fd-is-gone.md),
  channels in [ref-13](lang/ref-13-the-standard-library-str-the-stringificatio.md),
  `Domain` deadlines and memory budgets in
  [ref-14](lang/ref-14-the-standard-library-cancel-d-cooperatively.md);
  each module's API page under [api/stdlib](api/stdlib).
- [NEWS.md](../NEWS.md): when each default arrived, and which were breaking.
