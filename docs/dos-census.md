<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Denial-of-service census (gitea #1943)

## Current state (2026-12-12): census 1 done, 72 rows (F25-F27: sodium); 67 OK, 5 WEAK, 0 OPEN; S1, S2, S5, S5b, S6, S7, H2, H3, H9, H12, C1, C2, C4, T2, F3, F4, F7, F11, F14, F23, L8, W2-W5 fixed (F1 has its cap, off by default)

The map of every place UNTRUSTED input (a socket, an HTTP request or reply,
a WebSocket frame, a parsed file, a subprocess's output) reaches the runtime
or the standard library: the resource it can exhaust and the bound that
stops it. Section 2 is the census, section 3 the safe-by-default socket
policy (one DEC per knob, awaiting rulings), section 4 the fix order.
The user's guide to what this census bought (each default, its knob and
its error, the deliberate exceptions, and the deployment settings) is
[hardening.md](hardening.md).

**Result of census 1.** The PARSERS are in good shape: every request and
document parser has a byte and a depth bound with a safe default (http
head 8 KiB, body 1 MiB, json and html depth, xml depth and token size,
safetensors header, websocket frame size). The holes are in the CONNECTION
layer, where time and concurrency are the resources:

- a connection flood past the fd limit KILLED `http.serve` (accept failure
  was a fault, row S1, fixed for the timed accept `serve` uses);
- a WebSocket peer sending 1-byte or empty continuation frames OOMed the
  server process in under a second (W2, W3, fixed);
- a hostile HTTP server streaming `100 Continue` OOMed the client (C2,
  fixed: at most 16 interim replies);
- nothing bounded the number of concurrent connections (S2, fixed:
  `max_open`) or a server request's total time (H2, H3, fixed:
  `request_timeout`, `idle_timeout`), a client request's (C1, fixed:
  `total_timeout`) or a WebSocket message's, close wait and client
  handshake (W4, W5, fixed: `message_timeout`, `close_timeout`,
  `max_control_frames`);
- an untimed write blocked a whole scheduler thread (S5, S5b, fixed: every
  `sock_write` and `sock_send` parks, 30 s by default, and so does every
  `write_tls`).

**Known and in flight elsewhere (not re-audited):** regex compile blowup
and match budget (#1929, #1939), hash flooding of `Dict`/`Set` keys
(#1942), recursion-depth divergence between the backends (#1726), the
html `style`-in-`svg` escape (#1921, landed), xml's own security table
(docs/xml-design.md section 5).

**Next census reads:** section 4 for the slice order, then the OPEN rows.

## 1. Method

- A probe is a small program or a hostile peer against one row. Every run
  is caged (`systemd-run --user --scope -p MemoryMax=1G..2G -p
  MemorySwapMax=0`, the clock outside), on loopback with `listen(0)` ports.
- Server rows run the stdlib server built natively (`velo --emit-exe`) AND
  on the VM, attacked by a Python client that reads the server's CPU time,
  descriptor count and RSS from `/proc`; client rows run a velo client
  against a hostile Python server.
- A row the probe could not reach cheaply is classified from the code and
  says "code" in the Probe column.
- Classes: **OK** (bounded, with a default safe for a public server),
  **WEAK** (bounded, but the default is unbounded, large, or rests on
  something outside velo), **OPEN** (unbounded, or the bound fails).
- Sizes: **S** (a constant, a check, one call site), **M** (a new knob
  threaded through serve and both backends), **L** (a new mechanism).

The probe programs live outside the tree (the orchestrator's
`notes/dosaudit-probes/`); a fixing slice turns its row's probe into a
pinned case.

## 2. The census

### 2.1 Sockets and the runtime

| Row | Input | Resource | Bound (default) | Probe | Class | Size |
|---|---|---|---|---|---|---|
| S1 | `accept(s, timeout=)` when the process is out of descriptors (EMFILE/ENFILE) | the whole server | an `IoError` 1509, and `serve`'s loops back off 100 ms doubling to 1 s; a peer gone before it was taken waits again (#1946; it was a FAULT that ended `serve`) | `ulimit -n 64`, 120 idle clients: `serve_ready` died before the fix; pinned by the `http_accept_loops` group (`ulimit -n 48`, 80 clients, both backends) | OK | - |
| S1b | the UNTIMED `accept(s)` out of descriptors | the program | an `IoError` 1509: `accept(s)` is `Socket ! IoError` with or without `timeout=`, no deadline when absent (#2028; DEC-DOS-0/1 (a); it was a FAULT) | `ulimit -n 24`, one queued peer, every descriptor taken | OK | - |
| S2 | concurrent connections to `http.serve` | fds, tasks, memory | `max_open`: half `os.fd_limit()`, 16..10000 (`0` unbounded); at the cap the loop stops accepting and the backlog holds clients; a faulting handler gives its slot back (gitea #1957; `max_conns` still counts accepts) | 3000 idle clients all held (3008 fds) before the fix; pinned by `http_max_open` | OK | - |
| S3 | `listen` backlog | kernel queue | 4096 (`SOMAXCONN`) | `ss` | OK | - |
| S4 | raw `sock_read` without `timeout=` | a task + fd | parks with no deadline (no thread is held) | code | WEAK | S |
| S5 | raw `sock_write` / `sock_write_bytes` without `timeout=` to a peer that stops reading | a task | every write parks on writability: 30 s by default (an `IoError`), `timeout=None` none, `timeout=0` a poll (DEC-TIMEOUT-1 (a)); a generator or dunder cannot hold one (gitea #1972) | 32 MiB writes, one core: a ticker never ran before the fix; pinned by `sock_write_parks` (untimed, `timeout=None`, expiring) and `sock_write_poll`. Residue: a write that times out may already have sent a prefix (the error does not say how much; close the connection). The descriptor's mode never changes across the park: each chunk is `send(MSG_DONTWAIT)` on a Linux socket, a switch within the one call on a pipe, a Windows socket or a socket off Linux (macOS blocks in `send(2)` on a full buffer whatever `MSG_DONTWAIT` says, #2038), so off Linux a process sharing the descriptor can see `O_NONBLOCK` for the length of one write; a write cancelled while parked never leaves it set (#1986), pinned by `test_ipc` (`test_ipc_write_nowait_keeps_the_mode`). On Windows a socket whose send buffer is not yet full takes a whole non-blocking send, whatever its size: a fresh socket's first write never parks and its bytes are held by the kernel, not velo (the next write parks; the two pins write at most twice there, #2109) | OK | - |
| S5b | framed `sock_send` to a peer that stops reading | a task | every send parks on writability (the write park in its framed mode): 30 s by default, `timeout=None` none, `timeout=0` a poll; expiry FAULTS with a text naming `timeout=`, like any send failure; a generator or dunder cannot hold one (gitea #1972) | 8000-byte frames, one core: pinned by `sock_send_parks` (untimed, `timeout=None`, expiring; a ticker keeps running), `sock_send_timeout_fault` (the text on both backends) and `sock_send_poll_fault`. Residue: a fallible `sock_send` (`None ! IoError`) is a later issue | OK | - |
| S6 | `connect` without `timeout=` | a task | 30 s (`VELO_LANG_CONNECT_DEFAULT_TIMEOUT_MS`, then `IoError` 1508; `timeout=None` is the kernel's own SYN retries, about 130 s on Linux) (#1975) | code; pinned by `connect_untimed_default` (the default in both backends' compiled connect) | OK | - |
| S7 | DNS (`getaddrinfo`) | every `connect` | 8 helper threads (`VELO_CONNECT_HELPERS`), at most 256 lookups waiting for one (`VELO_CONNECT_QUEUE_MAX`); with the queue full a connect fails at once with `IoError` 1510 (`VELO_ERROR_SOCKET_RESOLVER_BUSY`, local overload, not 1500) (#1975); an abandoned lookup still keeps its helper until the resolver returns | pinned by `test_connect` (`test_full_lookup_queue_is_busy`) and `test_lang_codegen_dos` (`test_resolver_busy_code`) | OK | - |
| S8 | half-open connection (peer vanished) | a task + fd | each read's `read_timeout` (http 30 s) | idle probe | OK | - |

### 2.2 HTTP server (`http.serve`, `serve_ready`, `serve_tls`)

| Row | Input | Resource | Bound (default) | Probe | Class | Size |
|---|---|---|---|---|---|---|
| H1 | request head size | memory | `max_header_bytes` 8 KiB -> 431; target 2 KiB -> 414 | 10 KiB head: 431 | OK | - |
| H2 | slowloris: a request dripped one byte per read | a connection, a task | `request_timeout` 30 s from the request's first byte (the first request's from accept; over TLS the handshake included), past it `408` (or a close after the first request); `read_timeout` still bounds each read (#1958) | 1 byte/s: still open after 40 s before the fix; pinned by `http_request_idle_timeout`, `http_request_timeout_tls` | OK | - |
| H3 | idle keep-alive connection | a connection | `idle_timeout` 20 s (at most `read_timeout`), above the client pool's 15 s `idle_ms` (#1958) | closed at 30.0 s (`read_timeout`) before the fix; pinned by `http_request_idle_timeout` | OK | - |
| H4 | header COUNT | CPU | bounded by the 8 KiB head (at most about 2700 lines); lookups linear | 2000 headers: 1 ms | OK | - |
| H5 | request body | memory | `max_body_bytes` 1 MiB -> 413, checked from Content-Length before reading | code | OK | - |
| H6 | chunked request framing | memory, CPU | wire bytes and decoded bytes both capped at `max_body_bytes`; chunk-size line 256 B; trailers 8 KiB | code | OK | - |
| H7 | pipelining depth | memory | one request parsed at a time; the buffer holds one request plus a read | code | OK | - |
| H8 | a client that never reads its response | a connection | `write_timeout` 30 s, TOTAL per write (does not re-arm) | ping-flood probe (W4) | OK | - |
| H9 | `Expect: 100-continue` over TLS | a task | the interim reply's `write_tls` takes `write_timeout` (the server's, or `default_write_timeout_ms` from `read_request_tls`); the plaintext server's interim `sock_write` takes it too (gitea #1972) | code | OK | - |
| H10 | TLS handshake on the server | a connection | `read_timeout` bounds the handshake as a whole | code | OK | - |
| H11 | error-then-close drain | a connection | 64 KiB, and 2 s for the drain as a whole (#1958; it was 2 s per read, so a peer dripping a byte every 1.9 s held it for about 35 h) | pinned by `http_deadline_resets_and_drain` | OK | - |
| H12 | `serve_resource` proxy queue | memory | a `mount`'s `max_queue`, 1024 waiting calls by default (then `503` + `Retry-After: 1`; 0 = no cap; #2020, DEC-DOS-13 (a)) | pinned by `mount_max_queue_default` | OK | - |
| H13 | the loop board / any app on `serve_ready` defaults | the app | inherits S1, S2, H2, H3 | code | (as S1, S2, H2) | - |

### 2.3 HTTP client (`httpclient`)

| Row | Input | Resource | Bound (default) | Probe | Class | Size |
|---|---|---|---|---|---|---|
| C1 | a server that drips its reply | the caller's time | `total_timeout`, 300 s by default, bounds the whole request from connect to the reply's last byte (each step gets `io_timeout` cut to what is left; None for no total bound, 0 faults, DEC-TIMEOUT-5) (gitea #1973) | `io_timeout=2000`, 1 byte/s: held 12 s, until the server chose to stop, before the fix; pinned by `httpclient_total_timeout` | OK | - |
| C2 | endless interim `1xx` replies | client memory | at most 16 interim replies, then `err_protocol`; the head's reads are joined only when a blank line may have arrived (#1948; it was skipped without limit, the head re-concatenated per read) | `100 Continue` flood: client killed at 2 GB in 2.8 s before the fix; pinned by `httpclient_interim_flood` | OK | - |
| C3 | reply size | memory | `max_response_bytes` 16 MiB, checked before reading (length) and while reading (chunked, until-close) | code | OK | - |
| C4 | chunked wire overhead | CPU, memory | the chunked body's WIRE bytes are capped at twice `max_response_bytes` (`err_too_large`), besides the decoded cap (gitea #1973); at most 262144 data chunks a reply (`max_response_bytes` / 64), then `err_too_large` (gitea #2010) | 77 wire bytes per decoded byte (a 70-byte chunk extension): pinned by `httpclient_chunked_wire_cap`. The cheapest shape, `1\r\na\r\n` (6 wire bytes a byte), built about 5.6M one-byte pieces before the wire cap fired (126 s / 423 MB on the VM); the count cap ends it at 1.5 MB of wire, 4.6 s / 52 MB on the VM: pinned by `httpclient_chunk_count_cap`. A trailer is skipped in time linear in its bytes (3 bytes carried between reads) and capped at 64 KiB through its blank line (gitea #2023): pinned by `httpclient_trailer_split` | OK | - |
| C5 | reply head size / header count | memory | `_max_head_bytes` 64 KiB; count only through it | code | OK | - |
| C6 | redirects | loops | never followed | code | OK | - |
| C7 | connect | time | `connect(..., timeout=io_timeout)` | code | OK | - |
| C8 | session pool | fds | `max_idle` 8, `idle_ms` 15 s | code | OK | - |
| C9 | a coded reply (`gzip`, `x-gzip`, `deflate`) | memory, CPU | the decoded body under `max_response_bytes` (16 MiB), `err_too_large` past it, after the coded body itself under C3/C4; one `zlib.decompress` over the whole body, about 4 times `max_response_bytes` at its peak per request in flight and about 30 ms of one scheduler for 16 MiB (docs/zlib-design.md section 6); on the VM a loop of the free calls keeps each reply until its task ends (older than Z3b, filed) | a gzip, zlib and raw deflate bomb (32 MiB of zeros) by Content-Length and chunked: `httpclient_gzip_codings`; ten 1 GiB gzip bombs grow the client's peak by under 64 MiB on both backends (20 MB natively, 39 MB on the VM measured): `httpclient_gzip_bomb_rss` | OK | - |

### 2.4 WebSocket (`websocket`, the server's `ws=` path and `ws_connect`)

| Row | Input | Resource | Bound (default) | Probe | Class | Size |
|---|---|---|---|---|---|---|
| W1 | frame size | memory | 1 MiB (`default_max_message_bytes`), checked from the header before reading; control frames 125 B | code | OK | - |
| W2 | a message in many small fragments, a frame in many small reads | server memory, CPU | reads and fragments are kept as pieces merged in halving runs and joined once, O(n log n); the 1 MiB message cap holds (#1947; each fragment and read re-copied the whole) | 1-byte CONT frames killed the server at 2 GB before the fix; pinned by the `ws_flood` group (1 MiB in 1024 fragments under 256 MiB peak RSS, both backends) | OK | - |
| W3 | EMPTY continuation frames | server memory or a scheduler | at most 1024 frames per message, then a Close 1009 (#1947; there was no count) | native killed at 2 GB, VM wedged, before the fix; pinned by `ws_flood` (1100 empty frames get 1009) | OK | - |
| W4 | ping flood | CPU, egress | at most 64 pings and pongs per `ws_recv` / `ws_recv_tls` call (`max_control_frames`, 0 = none), then a Close 1008 (#1974; every ping was answered, with no cap, and `ws_recv` never returned to its caller) | unread flood: server stayed at 44 MB before the fix; pinned by `ws_control_frame_cap` (65 pings get 1008, 64 do not, 0 takes 500) and `ws_tls_bounds`, both backends | OK | - |
| W5 | total time of a message, the close wait, the client handshake | a connection | a message within 60 s of its first byte (`message_timeout`, then 1008 / 1504; pings in between do not re-arm it); `ws_recv(closing=True)` drops data and waits at most 5 s in all for the peer's Close (`close_timeout`); the client's whole 101 head within its `io_timeout` (#1974; each was bounded per read only) | pinned by `ws_message_and_close_timeout` (`close_timeout=0` included), `ws_handshake_head_deadline` (the plain client's head; `ws_connect_tls`'s loop has the same shape and no pin of its own) and `ws_tls_bounds` (the TLS reader's three bounds), both backends | OK | - |
| W6 | masking | correctness | enforced both ways (1002) | code | OK | - |

### 2.5 TLS (`tls`)

| Row | Input | Resource | Bound (default) | Probe | Class | Size |
|---|---|---|---|---|---|---|
| T1 | `handshake_tls` / `read_tls` / `write_tls` without `timeout=` | a task | `write_tls` / `write_tls_bytes`: 30 s by default, `timeout=None` none, `timeout=0` a poll (gitea #1972, pinned by `write_tls_timeout_none`); `handshake_tls` / `read_tls`: no deadline (reads stay unbounded, DEC-DOS-6 (a); the stdlib's own callers all pass one), and since gitea #2004 their `timeout=0` polls and `timeout=None` or an `int \| None` is accepted like the writes' (pinned by `tls_read_timeout_rule`, `read_tls_poll`) | code | WEAK | S |
| T2 | renegotiation | CPU | `SSL_OP_NO_RENEGOTIATION` on every context, server and client (#1975): a client's request is refused and a velo client refuses a server's HelloRequest; minimum TLS 1.2 | pinned by `test_tls_shim` (`test_tls_client_refuses_renegotiation`: a raw TLS 1.2 server's renegotiation fails; OpenSSL's own client default follows it) | OK | - |
| T3 | record buffering | memory | the caller's `max` per read; unread data drained at free capped at 64 KiB | code | OK | - |

### 2.6 Files, processes, data formats

| Row | Input | Resource | Bound (default) | Probe | Class | Size |
|---|---|---|---|---|---|---|
| F1 | `fs.read_file` of a huge or endless file | memory | `max_bytes=` (0, the default, is none: a program's own file; a server reading a client-named path passes one), past it IoError 1413 `TOO_LARGE` after at most `max_bytes` + 1 bytes read, a read error the same IoError as uncapped (#1976) | `/dev/zero`: killed at 1 GB in 0.5 s before the fix; pinned by `fs_read_file_max_bytes`, both backends | WEAK | - |
| F2 | `read` / `read_at` | memory | 1 MiB per call | code | OK | - |
| F3 | a FIFO read | a task | no timeout (DEC-DOS-6 (a)), but `fs.read_file` of a FIFO (or a pipe reached by a path) parks its task on the descriptor until it is readable and holds no file helper meanwhile (gitea #2019); where the read is no park site it waits in place and reads to the end | pinned by `fifo_read_parks` (nine reads of a silent FIFO, more than the pool's helpers, leave a ticker's `fs.stat` calls running) and `fifo_read_in_place`, both backends, POSIX only (Windows has no FIFO in the file system) | OK | - |
| F4 | `subprocess.run` output capture | memory | 64 MiB per stream (`max_output`, 0 = none; the peak is about twice that per stream while the capture is joined): past it the stream is closed and `run` fails IoError 1413 once the command ended; `run_timeout` None = none, 0 or negative faults (#1976) | `run(["yes"])`: killed at 1 GB in 0.7 s before the fix; pinned by `subprocess_run_max_output` (an endless writer stopped at the cap), both backends | OK | - |
| F5 | `safetensors` header | memory | 100 MB and at most the file size, checked before allocating; depth 3; shape overflow guarded | code | OK | - |
| F6 | `json.parse` | stack, memory | `max_depth` 512 | 200000 `[`: refused | OK | - |
| F7 | the C streaming JSON parser (`lib/json.c`) | memory | at most `VELO_CONFIG_JSON_DEPTH_LIMIT` (1024) open containers; one more fails the parse at its bracket ("Nesting too deep") (gitea #2018) | pinned by `test_json_parser` (`test_nesting_at_the_depth_limit`: 1024 parse, 1025 fail at offset 1024) | OK | - |
| F8 | `xml` | memory, CPU | depth 256, token 16 MiB, no entities or DTD (docs/xml-design.md section 5) | code | OK | - |
| F9 | `html` | stack | depth 256 | code | OK | - |
| F10 | `css` | - | a builder; its selector scan moves forward | code | OK | - |
| F11 | `sqlparse` | correctness | a `$<digits>` placeholder past int64 is a SqlParseError ("placeholder number too large") instead of wrapping (gitea #2017) | pinned by `sqlparse_placeholder_overflow` | OK | - |
| F12 | `argparse`, `datetime` | - | argv is the user's own; `datetime` parses no text | code | OK | - |
| F13 | `base64.b64decode` | memory | linear in the input (about 9x transient through a `List[int]`) | code | OK | - |
| F14 | `pq` connect and result | memory, time | `connect` / `connect_raw` take `connect_timeout` (30 s by default, sent as libpq's whole seconds, at least 2) and `statement_timeout` (none by default; the server cancels a longer statement); `exec` has no result cap: libpq buffers it whole, documented (#2022, DEC-DOS-15 (a)); a caller that must bound a result dispatches with `send_query`, calls `set_single_row_mode` and reads one row per `get_result`, stopping at N (#2027) | pinned by `lang_pq_timeouts`, `system_pq_wire` (fake server) | OK | - |
| F15 | `sqlite3` column | memory | SQLite's own `SQLITE_MAX_LENGTH` (1e9) | code | OK | - |
| F16 | `toml.parse` | stack, memory, CPU | `max_depth` 128 across tables, arrays, inline tables and key segments; a key's table found through a Dict (no scan); `toml.load` (T2) reads at most `max_file_bytes`, 1 MiB (docs/settings-design.md 4.2) | 10^5 keys in one table, 10^5 `[[a]]` elements, 10^5 `\u` escapes, one table re-opened 10^5 times by a dotted key, 10^5 line-ending backslashes, one-line array and inline table of 10^5: linear (0.01-0.3 s each natively, Debug); a 129-deep key and array refused; no per-key copy of a table's path (a full key is built only for an error), so a long header name costs nothing per key; pinned by `toml_parse_errors` (depth), `toml_layout` (128 accepted) and `toml_hostile` (3*10^4 of each under a clock, a key lookup by scan fails it; a 50 KB header over 3*10^4 keys, a kept path per key passes the harness's 2 GiB cap). `toml.parse_doc` / `load_doc` (T5) parse with the same bounds; an edit of a key no earlier edit claimed costs a walk and a Dict lookup, never a parse (one sort at `render`); only an edit of a claimed key or one inside it parses the text again; pinned by `toml_doc_hostile` (3*10^3 keys set, removed and inserted under a clock) | OK | - |
| F17 | `csv` reader | memory, CPU | `max_record_bytes` 16 MiB and `max_fields` 65536 per record (`csv.default_max_record_bytes`, `csv.default_max_fields`; docs/csv-design.md section 5): a record past either is a `CsvError` once that much is buffered, so an endless quoted field costs 16 MiB; a long record is scanned on from where the last piece stopped and the File read grows with it (linear, never a rescan); a FED reader joins each chunk to the unread tail, so a record fed in small chunks is quadratic in time (4 MiB in 1 KiB chunks: 0.6 s natively) and, in a caller's loop that does not rewind, in memory (a 1 MiB record peaked at 1 GB): feed large chunks (docs/csv-design.md section 5); the pull loop over `next` rewinds each row (81 MB in 8 MB natively); a whole-text `parse` is linear but about 70x the text natively at worst (4 MiB of `a\n`: 2 M one-field rows, 273 MB), so a server bounds the body | 32-byte and 4-field bounds over a text and fed in 8-byte chunks, an unterminated quote: pinned by `csv_bounds`; the rewind by `csv_next_rss_bounded` (a struct stored into the reader in its loop kept every row: 800 MB) | OK | - |
| F18 | `zlib` decompression | memory | an `Inflater.next` answers at most `zlib.slice_bytes` (64 KiB) whatever the input expands to; the total by `max_output` (none by default on a stream) and the ratio by `max_ratio` (off by default; checked once the output passes 1 MiB), each a final `ZlibError` (`err_too_large`, `err_ratio`); the one-shot `decompress` is capped at `zlib.default_max_output` (64 MiB) unless `max_output=0`; an `Inflater` keeps the fed input not yet taken, joined to each new chunk, so the caller's chunks bound it (docs/zlib-design.md section 7) | 10 MiB of zeros (10 KB compressed) through `next`: never over 64 KiB a slice; `max_output` 1 MB, `max_ratio` 200 and the one-shot's cap each end it: pinned by `zlib_slices`; seeded truncations, bit flips and header floods through the one-shot and streamed `Inflater` decoders end in an error code or the right bytes, equal on both backends (ASan and UBSan clean by hand): `zlib_fuzz_smoke` | OK | - |
| F19 | `gzip` readers | memory, time | a `GzipReader` reads 64 KiB of input a time into its `zlib.Inflater`, so `next` / `next_bytes` answer at most 64 KiB each (F18's bounds, `max_output=`, `max_ratio=` on `file_reader` / `socket_reader`); `readline` at most `max_bytes`, 1 MiB by default (`gzip.default_max_line_bytes`), a longer line in pieces, so a stream without newlines costs one line (held at about 20 times its bytes natively while read: 16 MiB peaked at 299 MB, hence the 1 MiB default); input that makes no output (empty members, zero padding, a 100 MB header) is read in a loop that stores nothing per piece, so it rewinds; a socket reader's silent peer is bounded by `io_timeout` (none by default, as every raw socket read), its close inside a member is `err_truncated`; the caller's pull loop rewinds each slice (docs/zlib-design.md section 5) | a 1 GiB `.csv.gz` read through `file_reader` and csv's fed reader grows the peak by under 64 MiB natively (about 4 MB measured): `gzip_big_file`; 64 MiB of empty members and of padding under 16 MiB on both backends (400 MB of empty members peaked at 853 MB before): `gzip_no_output_rss`; `readline(max_bytes=30)` over a 100-byte line: `gzip_readline_pieces`; a stalled peer and one that closes mid-member: `gzip_socket`, `gzip_socket_stall`; `max_output`: `gzip_errors` | OK | - |
| F20 | `image.decode_png` / `decode_png8` / `png_info` | memory, CPU | `max_pixels` (128 Mpx, `image.default_max_pixels`; 0 = none) and a tensor's 2^28 samples checked from IHDR before a byte is inflated, `err_too_large`; an axis past 2^24 refused by the chunk walker; stb_image's allocations held to `3 * max(filtered, decoded) + 1 MiB` (4x for Adam7) by a per-decode budget, so an IDAT stream inflating past what IHDR implies ends in `err_memory`; text: at most 256 chunks, 1 MiB per decoded value, 8 MiB in all, each zTXt/iTXt inflated under a 1 MiB cap (`err_metadata`), the text read in one walk of the chunks; every chunk's length and CRC checked (docs/image-design.md section 7) | a 64 x 64 header over 64 MiB of zeros: `err_memory` with stb's peak under its 1.03 MiB budget; 257 text chunks, a 2 MiB zTXt, a 65535 x 65535 header: each refused; pinned by `test_imagepng`, `png_errors`; hostile PNGs (truncations, bit flips with the CRC fixed, IHDR extremes, the IDAT bomb, a text flood, a zTXt bomb) through both backends under ASan and UBSan: `image_fuzz_smoke` | OK | - |
| F21 | `image.load_png` / `load_png8` | memory | the file read capped at `max_bytes` (256 MiB, `image.default_max_bytes`; 0 = none), `err_input_too_large`; then F20 | a 100-byte cap on a 178-byte file: refused, pinned by `png_errors` | OK | - |
| F22 | `http` Content-Encoding (server) | memory, CPU | `request_body_decoded` decodes a gzip or deflate request body under `max_body_bytes` (1 MiB) of output, a 413 past it, after a raw body itself under `max_body_bytes`; `compress_response` / `serve(compress=True)` gzip a body computed ahead in one call at the size the handler built it, and a pulled body piece by piece through a deflater of its own (window_bits 12, mem_level 5: about 36 KiB, given back with the connection loop's pass since gitea #2156; one per open connection at most, so `max_open` bounds them, a slow reader holding one up to `write_timeout` per write; the connection loop yields once per pulled piece, so a client that never reads a compressible stream cannot hold the scheduler) (docs/zlib-design.md section 6) | a 4 MiB gzip bomb body answers 413: `http_gzip_body_decoded`, and a bomb over a socket from curl: `http_gzip_serve`; a gzip of 1 GiB of zeros as a request body peaked at +0.6 MB on both backends (adversarial review); 600 keep-alive gzipped streamed responses peak at 3.6 MB natively, 29 MB on the VM: tests/rss/http_gzip_stream_keepalive.velo | OK | - |
| F23 | `Image.resize` / `crop` / `convert` (and the twins) | memory, CPU | the size is the program's: `resize` faults below 1 x 1, past `max_pixels` (128 Mpx, `image.default_max_pixels`; 0 = none) and past a tensor's 2^28 samples before a row allocates; the work is the two images, one intermediate no larger than the larger of them and a fixed span cache, no table per output coordinate (docs/image-design.md section 4) | 1 x 1 to 2^27 x 1 BILINEAR: 7 GB of tap tables before the fix, 150 MB after (the result is 128 MB); pinned by `image_ops_fault_resize_bound`, `image_ops_fault_resize_tensor` | OK | - |
| F24 | `image.decode_bundle` / `decode_layer` / `bundle_info` / `load_bundle` (AI bundles) | memory, CPU | every image's header read before a pixel is inflated: each held to `max_pixels`, all of them to `max_total_pixels` (256 Mpx, `image.default_max_total_pixels`) and the layers to `max_layers` (64, `image.default_max_layers`; 0 = none for each); each nested decode under stb's own budget; ONE text budget for the bundle (256 chunks summed from the headers, 8 MiB charged with every value decoded, a replaced key's included); a layer holding a layer or a store, a duplicate name or a bad layer header refused; `encode_bundle` refuses text past that budget, so velo never writes a bundle it refuses (docs/ai-container-design.md section 5) | a nested IDAT bomb ends in `err_memory`, 65 layers in `err_too_large`, text spread over the main image and a layer (each within its own 8 MiB) and a 15 KB file repeating one key 7 times in the main image and a layer (a 232 KB probe of that shape decoded 217 MiB of text before the fix, AIC1's adversarial review) in `err_metadata`; pinned by `test_lang_codegen_image_png` (`bundle_errors`), `test_imagepng`; hostile bundles (truncations, CRC-fixed flips, layer floods, nested bombs, duplicate and nested layers) through both backends under ASan and UBSan: `image_fuzz_smoke` | OK | - |
| F25 | `sodium.verify_password` / `needs_rehash`: a stored hash an attacker can write | memory, CPU | `verify_password` reads the cost from the string and refuses one over `max_memory` (1 GiB), `max_ops` (8) or `max_lanes` (1) with `err_too_costly` before Argon2 runs, a malformed one `err_bad_hash`, the string at 127 bytes; `needs_rehash` only reads the string; Argon2 runs on the offload pool at park sites, one run per helper (docs/sodium-design.md sections 5.6, 8) | a stored hash asking 4 TiB and 2^32 passes answers `err_too_costly` at once on both backends: 194_sodium_password.velo | OK | - |
| F26 | `sodium` opens (`decrypt`, `secretbox_open`, `box_open`, `seal_open`, `open_signed`, `verify`, `Decryptor.pull`) of hostile bytes | CPU, memory | one pass over the input, the MAC or signature checked before any plaintext is written; every refusal is a `CryptoError` (`err_forged`, `err_too_short`, `err_bad_signature`), never a fault; the output is at most the input; a public key of small order is refused at import (`err_bad_key`) | truncations, bit flips, short inputs, wrong keys, reordered and post-final stream chunks on both backends (191-196 sodium cases), PyNaCl's bytes both ways: `sodium_pynacl` | OK | - |
| F27 | `sodium` secretstream: a hostile stream | memory | a chunk costs its own bytes (the caller frames chunks: a length-prefixed or fixed-size read bounds it); NO total cap on a stream (a stream of any length is legitimate), so a reader that must bound one counts what it pulled; a truncated stream is caught only by `finish()` (`err_truncated`) | 196_sodium_stream.velo | OK | - |
| F28 | `markdown.parse` / `to_html` | stack, CPU, memory | block nesting (block quotes, list items) and inline nesting (emphasis, links, images) each at most `max_depth` levels (32, `markdown.default_max_depth`), a `MarkdownError` at the line past it; a container re-reads its lines as views (line, offset, column), so the block phase is linear in the text times the depth; emphasis by CommonMark's delimiter algorithm over a linked list with its openers-bottom table; a code span finds its closing run through a per-paragraph table; a link destination's parentheses nest at most 32 deep; a title whose closing quote is missing is searched for once per paragraph (docs/lang/markdown.md) | 3000 repetitions each of `[`...`]`, `*a **a `, `_a `, `[a](b`, `[a](b "`, `[a](((`, `` `a ``, `&#`, `- a` lines and lazy quote lines render, and 33 nested quotes, 40 nested list items, 40 nested emphases and images fail at their line: pinned by `markdown_bounds`; the cmark suite's quadratic shapes (`*a_ `, `a**b` + `c* `, `[ a_`, `[ (](`, `[a](<b`) and escaped backtick runs render at 50000 repetitions, where a quadratic version runs past the test's clock: pinned by `markdown_bounds`; at 50000 repetitions natively (Debug) every depth-1 shape takes under 0.3 s, lazy lines under 31 nested quotes about 14 s per MB. Memory is linear but not bounded by the module: a few hundred bytes per input byte at depth 1 (about 190 MB for 1 MB of words, 400 MB for 400 KB of `a` lines), about 4.4 KB per byte at depth 31, and a task's calls accumulate; `max_depth` is at most 256, so the native call depth stays bounded. A caller rendering untrusted text caps its size (docs/lang/markdown.md) | OK | - |

### 2.7 Language runtime

| Row | Input | Resource | Bound (default) | Probe | Class | Size |
|---|---|---|---|---|---|---|
| L1 | `Chan()` with a slow receiver | memory | unbounded by default (`Chan(N)` bounds and parks the sender), documented in ref-13 beside `Chan(N)` (#2016) | 200M sends: 530 MB at 60 s and growing | WEAK | - (DEC) |
| L2 | task mailbox | memory | 1024 slots, a full send parks | code | OK | - |
| L3 | spawns | tasks | `VELO_CONFIG_MAX_TASKS` 65536; a nursery grows to 2^20 | code | OK | - |
| L4 | `s * n`, `xs * n`, `join` | memory | overflow checked before allocating; the size is the program's | code | OK | - |
| L5 | format width / precision | memory | 4096 (`VELO_LANG_FORMAT_MAX`); a literal over it is a compile error | `f"{x:>100000}"`: refused | OK | - |
| L6 | `int(s)`, `str(n)` | CPU | int64, linear parse | code | OK | - |
| L7 | sort | CPU | merge sort, O(n log n) every case | code | OK | - |
| L8 | `logging` flood | disk, CPU | a record's message is cut past `max_message_bytes`, 16 KiB by default (0 = none; the logger name is the program's own, not bounded); no rate limit, documented: the program bounds its own rate (#2021, DEC-DOS-14 (a)) | pinned by `logging_message_cap`, `test_message_cap` | OK | - |

Counts: 67 OK, 5 WEAK, 0 OPEN (H13 is the inherited row and not
counted; the known rows of the header are not re-counted).

## 3. Safe sockets by default: the policy (DECs)

**The rule every DEC below follows (DEC-DOS-0):** every knob has a default
that is safe for a public server; every knob is overridable per call; the
UNSAFE value (no bound) is an explicit `0`, the spelling `max_conns=0`
already uses. A program that relies on today's unbounded behaviour states
it. Options: (a) as written (recommended); (b) a separate `unsafe=True`
keyword per call; (c) keep unbounded defaults and document them.

**DEC-DOS-1, accept errors (S1).** EMFILE, ENFILE, ENOBUFS, ENOMEM and
ECONNABORTED become an `IoError` from `accept` (a closed or non-listening
socket stays a fault), and every serve loop answers one by sleeping
before the next accept. Options: (a) IoError + a 100 ms back-off,
doubling to 1 s while the error repeats (recommended); (b) (a) plus a
spare descriptor the loop closes to accept-and-close the pending client
(the nginx trick: the peer gets a FIN, not a hang); (c) keep the fault.
This is a bug fix whatever the ruling on the back-off figure.

**DEC-DOS-2, concurrent connections (S2). RULED (a), DONE (#1957):
`max_open` and `os.fd_limit()`, naming row R200; on Windows, which has no
per-process descriptor cap to read, `fd_limit` answers the largest `int`, so
the default is the 10000 ceiling.** A new `serve` keyword
bounding OPEN connections (`max_open`) distinct from `max_conns` (accepts over the server's life). At
the cap the loop stops accepting and the kernel backlog holds new
clients. Default options: (a) half the process's soft `RLIMIT_NOFILE`,
at least 16 and at most 10000 (recommended: the rest is left for the
program's own files and outgoing sockets); (b) a fixed 1024; (c) 0. The
fd-limit read is a new runtime call (`os` module or a `sys` value; naming
pending).

**DEC-DOS-3, total request deadline (H2). RULED (a), DONE (#1958, naming
row R201).** A new `serve` keyword
(working name `request_timeout`) bounding the time from a request's first
byte (for the first request: from accept) to its complete head and body.
Options: (a) 30 s (recommended: 1 MiB body at 35 KB/s still fits); (b) a
head-only deadline of 10 s plus a body rate floor; (c) none. `read_timeout`
keeps its per-read meaning.

**DEC-DOS-4, keep-alive idle (H3). RULED (a), DONE (#1958, R201): the
wait is the smaller of `idle_timeout` and `read_timeout`.** A separate keyword (working name
`idle_timeout`) for the wait for a NEXT request on a kept-alive
connection. Options: (a) 20 s, above the client pool's 15 s `idle_ms` so
the client always closes first (recommended); (b) 5 s (Apache); (c) keep
it tied to `read_timeout` (30 s).

**DEC-DOS-5, untimed writes (S5, T1, H9).** An untimed `sock_write`,
`sock_write_bytes`, `sock_send` and `write_tls` never block a thread:
they park on writability like the timed form. Options: (a) park with a
default deadline of 30 s (`http.default_write_timeout_ms`), `timeout=0`
meaning none (recommended); (b) park with no deadline (thread safety only);
(c) keep. H9's call gets `write_timeout` under any option. Zero's meaning
was then ruled for every `timeout=` by DEC-TIMEOUT-1 (a): `timeout=None` is
no deadline and `timeout=0` polls.

**DEC-TIMEOUT-1 .. -5, one timeout rule (gitea #1972, #2004).** Every
socket and TLS `timeout=` and every `http` / `httpclient` / `websocket`
timeout knob takes ms or None: None is no deadline, 0 polls, a negative
value faults, and an absent one is the family default (DEC-TIMEOUT-1 (a);
a timed-out write keeps its error, DEC-TIMEOUT-2 (b)). Three knobs differ
where a poll has no use, each ruled (a): `http`'s `request_timeout` faults
on 0 (DEC-TIMEOUT-3); `drain_timeout` stays an int, 0 stops at once, no
None (DEC-TIMEOUT-4); `httpclient`'s `io_timeout` and `ws_connect` /
`ws_connect_tls`'s fault on 0, since a polled connect fails
(DEC-TIMEOUT-5). Pinned by `read_timeout_rule`, `connect_timeout_rule`,
`tls_read_timeout_rule`, `http_knob_rule` and `timeout_zero_faults`.

**DEC-DOS-6, untimed reads (S4, T1, F3). RULED (a) (#2019: a FIFO read parks on readability).** Options: (a) keep raw
`sock_read`, `read_tls` and FIFO reads unbounded by default (a long-lived
connection waiting for its peer is legitimate and holds no thread; the
protocol layers carry their own bounds) (recommended); (b) a 30 s default
with `timeout=0` for none.

**DEC-DOS-7, connect and DNS (S6, S7). RULED (a), DONE (#1975: a full queue is its own code, 1510, by main's ruling).** Options: (a) an untimed
`connect` gets a 30 s deadline (the kernel's own is about 130 s), and the
DNS job queue is bounded (a full queue is an `IoError` at once)
(recommended); (b) only the queue bound; (c) keep.

**DEC-DOS-8, WebSocket (W2-W5). RULED (a), DONE (#1947, #1974, naming row
R209: `message_timeout`, `max_control_frames`, `close_timeout`; a
`message_timeout` of 0 faults like `request_timeout`'s, and the close wait
drops data so data cannot re-arm it).** W2 and W3 are bug fixes (pieces joined
once, a fragment-count cap). The knobs: (a) at most 1024 fragments per
message (1009), at most 64 control frames answered per `ws_recv` before it
fails the connection with 1008, a 60 s deadline per message once its first
frame arrived, a 5 s wait for the peer's Close after ours, and a total
deadline on the client's 101 head equal to its `io_timeout`
(recommended); (b) the same with the fragment cap only; (c) keep.

**DEC-DOS-9, TLS renegotiation (T2). RULED (a), DONE (#1975).** Options: (a) set
`SSL_OP_NO_RENEGOTIATION` on every context, client and server
(recommended: the policy no longer rests on the OpenSSL build's default;
velo's clients then refuse a server's renegotiation too, which tls.velo
documents as supported and which must change with it); (b) the server
side only; (c) keep.

**DEC-DOS-10, httpclient (C1, C2, C4).** C2 is a bug fix (at most 16
interim replies, then `err_protocol`). The knobs: (a) a total deadline
per request (working name `total_timeout`) defaulting to 300 s, and the
chunked wire overhead capped at twice `max_response_bytes`
(recommended); (b) the overhead cap only; (c) keep.

**DEC-DOS-11, files and processes (F1, F4). RULED (a), DONE (#1976, R210: one new code 1413 `VELO_ERROR_FILE_TOO_LARGE`, `fs.ErrorKind.TOO_LARGE`; `run_timeout` joins the timeout rule: None = none, 0 and negative fault).** Options: (a)
`subprocess.run` gains a capture cap (working name `max_output`, default
64 MiB per stream, an `IoError` past it) and `fs.read_file` a
`max_bytes` keyword defaulting to 0 (none: a program's own file is not
untrusted by default; a server reading a client-named path passes one)
(recommended); (b) both capped by default; (c) keep.

**DEC-DOS-12, `Chan()` (L1). RULED (a), DONE (#2016: documented beside `Chan(N)`).** Options: (a) keep `Chan()` unbounded and
say so in the reference next to `Chan(N)` (recommended: a bounded default
changes when a `send` parks, a semantic change across every program); (b)
a large default bound.

**Not DECs:** H12 (`serve_resource`'s `max_queue` default joins DEC-DOS-0's
rule if the ruling is (a); it became DEC-DOS-13, RULED (a), DONE (#2020):
1024 by default); F7, F11, L8 (DEC-DOS-14, RULED (a), DONE (#2021): a
16 KiB message cap) and F14 (DEC-DOS-15, RULED (a), DONE (#2022): pq
connect and statement timeouts; #2027 DONE: single-row mode, a result
bound) are small follow-ups filed on their own.

## 4. Fix order

Severity first (a crash or a wedge before an unbounded hold):

1. S1 accept errors (bug fix + DEC-DOS-1 back-off). DONE (#1946); S1b,
   the untimed accept, DONE (#2028).
2. W2 + W3 WebSocket reassembly and fragment count (bug fix). DONE (#1947).
3. C2 httpclient interim replies (bug fix). DONE (#1948).
4. S2 concurrent connection cap (DEC-DOS-2). DONE (#1957).
5. H2 total request deadline (DEC-DOS-3), with H3 (DEC-DOS-4). DONE (#1958).
6. S5 untimed writes (DEC-DOS-5). DONE (#1972: S5, S5b, H9, T1's writes).
7. C1 + C4 client total deadline and wire cap (DEC-DOS-10). DONE (#1973).
8. W4 + W5 WebSocket time bounds (DEC-DOS-8). DONE (#1974).
9. S6 + S7 connect and DNS (DEC-DOS-7); T2 (DEC-DOS-9). DONE (#1975).
10. F4 + F1 (DEC-DOS-11), DONE (#1976); the WEAK follow-ups.
