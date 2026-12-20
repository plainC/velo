<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# WebSockets on the HTTP server — design round (gitea #206)

## Current state (2026-10-13): S1a + S1b + S2 LANDED; S3 next; DEC-206-1..13 RULED

Status: DEC-206-1..13 all RULED by the user 2026-10-13 (every §14
recommendation accepted). S1a: `hashlib` (`sha1`, `sha1_hex`) + `base64`
(`b64encode`, strict `b64decode` -> `Base64Error(msg, pos)` since #1133). S1b:
`websocket.velo` (codec + `ws_recv`/`ws_send_text`/`ws_send_binary`/
`ws_ping`/`ws_close`/`ws_connect`), `http`'s `WsHandler`/`NoUpgrade`/
`is_upgrade`/`accept_key`/`pass_through`/raw 101 + the defaulted `ws=`
threading, `examples/ws_echo.velo`; all native, parity- and ASan-clean.
AS LANDED, deviating from the text below (naming.md R83 records names):
- `ws_connect` is §4.5's shape (`-> Socket ! WsError`); it relies on
  gitea #238 (a Socket result crossing a parking call), which landed while
  S1b was in flight.
- `pass_through` lives in `http` (it builds the `Response` NoUpgrade
  returns; `websocket` imports `http`, not the reverse).
- `accept` runs BEFORE the 426/400 checks (they gate only a 101), so a
  server without `ws=` stays byte-identical; the 101 head carries no
  `accept` headers yet (S3). `reason_phrase` gained 101/403/426.
- Codec pins are loopback (the `_`-private codec is not importable).
  §12's eight names landed as six cases: `native_ws_accept_key_rfc6455`,
  `native_ws_echo_loopback` (+ the round-trip lengths),
  `native_ws_handshake_refusals` (pass-through, 403, 426, 400s),
  `native_ws_codec_rejects` (+ the 1009-from-header row),
  `native_ws_codec_fuzz` (200 seeded messages, no forced splits) and
  `native_ws_close_no_double_echo` (`ws_recv(closing=True)`) and
  `native_ws_connect_failures` (review additions); placement pin
  `place_ws_handle_conn_placed`.
- An ended or refused ws connection closes through `_handle_conn`'s #255
  shutdown + drain (a 1009 leaves the payload in flight).
- gitea #476 CLOSED: a `Handler`/`WsHandler` implementer holding a `Chan`
  field lowers natively through `serve`/`serve_ready` (#207 S2a's Chan-field
  cell + S2's forwarding; #476 admitted a park on a FIELD channel operand,
  `recv(self.progress)` / a bounded `send(self.log, ..)`). Pins
  `native_ws_push_handler_chan_field`, `native_http_handler_chan_field`.
S2: `ws_recv_tls`/`ws_send_text_tls`/`ws_send_binary_tls`/`ws_ping_tls`/
`ws_close_tls`/`ws_connect_tls`, one shared per-frame `_step` under both
readers, TLS short writes looped; pins `native_wss_echo_loopback` and the
`classifier_serve_*_stream` system row (`/stream`: a text frame in, its
JSON prediction out, over wss). AS LANDED: `ws_connect_tls(ctx, s, host,
path)` takes the caller's connected socket (the session borrows its fd, so
the socket must outlive it; a struct of both cannot cross a park); a
non-timeout TLS failure is `io_code` 0 with the detail in `msg`; the
`/stream` loop is inline in `handle` (a parking helper may only READ the
model, and `classify` does more). `ws_connect_tls`'s `io_timeout` bounds the TLS
handshake too since gitea #481 (`handshake_tls(c, timeout=...)`; expiry is
`WsError(_, 0, 1504)`), and an `errdefer` closes the session on a cancel. NEXT: S3 (§13).
gitea #461 LANDED: `select` has a `case readable(<Socket|TlsConn>):` arm, so
§6.3's push recipe is ONE select over the socket and the next pushed line
(no timed-read tick); DEC-461-1..6 are in §6.3, pin `native_ws_push_select`.

The design round: gitea #206 is the S7 deferred item of the HTTP server
epic (#55, `docs/http-server-design.md`) and the first consumer the `bytes`
epic named (`docs/bytes-design.md`, #356). The user wants a first slice in
0.1.1 (release 2026-10-19), so the plan below is cut for an S1 that lands in
1-2 days and leaves the rest as named, independent slices.

What the round MEASURED on master `0029e592` (lane clone, Debug build, every
probe run on the VM, through `--emit-c --why-not-native`, and through
`tools/parity.sh`; §2 has the table):
- A protocol method `def session(self, s: Socket, ...)` that PARKS on the
  socket lowers natively, parity-identical, and the per-connection
  `spawn conn_task(c, h)` carrying it is REMOTE-SAFE under `--cores N`.
- A struct that HOLDS a `Socket` (a `WebSocket` object with `recv`/`send`
  methods) does NOT lower natively today: `sync-call-to-async: method
  receiver does not cross the spawn boundary` (codegen.c:4412) and `the
  callee uses this struct argument beyond field reads` (codegen.c:3795).
- A SUM-typed ok-half (`WsEvent ! WsError`) does not cross the hidden await
  (codegen.c:3988); a STRUCT ok-half with `str` + `bytes` fields does.
- A `!`-propagated sync-call-to-async inside an `if`/loop body declines
  (codegen_gate.c:6195); the pure-parser + one inline read loop shape
  (http.velo's `_parse_prefix` pattern) lowers.
- `bytes` already gives everything a frame codec needs: `b[i] -> int`, bit
  ops, slicing, `+`, `bytes(List[int])`, `.hex()`, `.encode()/.decode()`,
  `sock_read_bytes`/`sock_write_bytes` with `timeout=`.
- SHA-1 and base64 exist NOWHERE in the tree; OpenSSL is an OPTIONAL
  dependency (src/CMakeLists.txt:116) so neither may come from it. A pure
  velo SHA-1 + base64 (~110 lines) reproduces FIPS 180's `abc` digest and
  RFC 6455 §1.3's `s3pPLMBiTxaQ9kYGzzhZRbK+xOo=` on BOTH backends.
- A `Handler` that reads request headers (`header_get`) lowers natively —
  the `Handler` docstring's "reading `req.headers` keeps the program on the
  VM" residue is STALE (S1 fixes the comment).
- `select:` has arms for futures + `timeout` only — no socket-readable or
  `Chan` arm, so server push into a session is a timed-read tick in 0.1.1.
  (The socket-readable arm since landed, gitea #461; §6.3.)

Recommendation in one line: free functions over the BORROWED `Socket`
(`ws_recv`/`ws_send_text`/`ws_send_binary`/`ws_ping`/`ws_close`, R11's
`sock_` precedent) in a new stdlib `websocket` module; the handshake and a
two-method `WsHandler` protocol (`accept(req) -> Response`, `session(s,
req) -> int`) in `http.velo`, threaded as a defaulted `ws=` parameter of
`serve`/`serve_ready` so every existing handler is untouched; SHA-1 +
base64 as pure-velo stdlib modules `hashlib` + `base64`; TLS twins in S2.

**Next slice reads:** §3 (handler opt-in), §4 (the surface), §7 (both
backends: the three measured fences and the shape that avoids them), §12
(pins), §13 (slice plan), §14 (DEC list). §1-§2 are the census and the
probe table — read them only to re-verify a claim.

---

> gitea #206: *"the `Upgrade: websocket` handshake (RFC 6455 —
> Sec-WebSocket-Key/Accept via SHA-1 + base64, both new stdlib needs), then
> a frame codec (masking, fragmentation, ping/pong/close) over the raw
> sock_read/sock_write pair, exposed as a velo `WebSocket` with send/recv
> that park. Needs `bytes` (#123) for binary frames and the timed read (S1b)
> for ping timeouts. A natural consumer: streaming classifier predictions /
> training progress to a browser. Design round first."*

Cross-references: `docs/http-server-design.md` (Handler/serve shape, the
Socket-move rule, G16-G18 TLS twins), `docs/bytes-design.md` (DEC-B-1
shared representation, DEC-B-7 I/O names), `docs/multicore-runtime-design.md`
(DEC-447-4 placement predicate), `docs/loopback-tests.md` (`listen(0)` +
`Chan` ready signal), `src/velo/lang/stdlib/http.velo` (`_handle_conn`),
`src/velo/lang/stdlib/httpclient.velo` (`_read_some`/`_write_all`, the
"everything that parks takes only handles and values" comment).

## 0. The crux answer, up front

**Nothing in #206 needs a new runtime primitive.** Every byte-level
operation a WebSocket needs is on master, lowers natively, and has a
measured parity pin: timed `sock_read_bytes`/`sock_write_bytes` (#356 S4),
`read_tls_bytes`/`write_tls_bytes`, `bytes` indexing/bit ops/`decode()`,
`secrets.randbits` for a client's mask key. The two "new stdlib needs" the
issue names (SHA-1, base64) are ~110 lines of velo and need no C.

**The one real design constraint is the SHAPE of the API, dictated by three
measured codegen fences (§7)**, not by the protocol: a `WebSocket` struct
with parking methods — the issue's own wording — cannot lower natively
today, while free functions over the borrowed `Socket` can, and are the
house style anyway (naming.md R11: "the I/O + concurrency family stays
FREE-FUNCTION style"). The feature gate (CLAUDE.md: new surface must lower
natively, never VM-only) therefore picks the shape for us; the
method-style `ws.recv()` is a compiler widening (S4) that can land later
WITHOUT changing the wire code, because the free functions stay as the
methods' bodies.

Effort read: S1 is a SMALL-MEDIUM slice — three stdlib modules of velo, one
threaded parameter in `http.velo`, no C, no checker change — exactly the
"dogfood" shape #55's parser took.

## 1. Census — what exists (file:line, master 0029e592)

### 1.1 The server shape a WebSocket must plug into

- `protocol Handler: def handle(self, req: Request) -> Response`
  (`http.velo:2537`). ONE method; a structural protocol, so adding a method
  to it would break every implementer (`classifier_serve.velo`, every
  codegen case). The handler never sees the socket.
- `_handle_conn(c: Socket, h: Handler, read_timeout, write_timeout) -> int`
  (`http.velo:2650`): the per-connection task; owns `c` (moved in at the
  `spawn`), runs the accumulate → `_parse_prefix` → `h.handle(req)` →
  `_write_response_conn` loop, `close(c)` at the end. Already writes RAW
  bytes outside `serialize_response` (`HTTP/1.1 100 Continue\r\n\r\n`),
  which is the precedent for writing a `101` head (§3.3).
- `_serve_loop(listener, h, max_conns, read_timeout, write_timeout, stop,
  drain_timeout)` (`http.velo:2930`): `with Domain(isolate=True)`, `accept(…,
  timeout=)`, `spawn _handle_conn(c, h, read_timeout, write_timeout) inside
  d`. Every `_handle_conn` parameter is threaded EXPLICITLY at the spawn
  site (#241: a spawn's native lowering needs every callee parameter named).
- `serve`/`serve_ready` (`http.velo:3112`, `:3160`) take defaulted
  parameters incl. `stop: Chan[int] = Chan()` — the precedent for a
  defaulted protocol-typed `ws=` parameter.
- `Response{status, reason, headers, body}` (`http.velo:946`);
  `serialize_response` ALWAYS appends `Content-Length` and a `Connection:
  close|keep-alive` header — so a `101 Switching Protocols` head cannot go
  through it (it needs `Connection: Upgrade`, no body framing).
- `header_get(req, name)` (`http.velo:1218`) — lowercase-name lookup; the
  handshake reads `upgrade`, `connection`, `sec-websocket-key`,
  `sec-websocket-version`, `sec-websocket-protocol`.
- No `serve_tls` in `http.velo`: TLS servers hand-write the accept loop
  (`examples/classifier_serve.velo:71-131`: `accept_tls` → `read_request_tls`
  → `write_response_tls`), which is where the `wss` twins plug in (§5).

### 1.2 The byte layer

- `sock_read_bytes(s, max, timeout=) -> bytes ! IoError`,
  `sock_write_bytes(s, data, timeout=) -> int ! IoError` (native.c:3513,
  compiler.c:3813, codegen_internal.h:1629); the TLS pair `read_tls_bytes`/
  `write_tls_bytes` (tls.velo:355-366). `sock_read*` returns the AVAILABLE
  bytes up to `max` — a reader asking for exactly `need` bytes never
  over-reads, which is what makes a STATELESS frame reader possible (§4.2).
- Timeout codes: `1504` read timeout, `1505` write timeout (bare literals in
  http.velo by its own documented decision).
- `bytes` ops (probe p3, §2): `b[i] -> int`, `for x in b` yields ints, `&
  | ^ << >>` on ints, `b[lo:hi]`, `+`, `len`, `bytes(List[int])` (faults on
  an out-of-range element, DEC-B-12), `.hex()`, `str.encode()`,
  `bytes.decode() -> str ! ValueError` (the UTF-8 validator a text frame
  needs, DEC-B-6). No mutable buffer and no XOR-with-key helper (both are
  #123 part-2 items) — unmasking is `bytes(List[int])` over a loop (§11).
- `secrets.randbits(k)` (secrets.velo:31): the client's 4-byte mask key and
  16-byte `Sec-WebSocket-Key` nonce.

### 1.3 SHA-1 / base64 — absent

`grep -ri "sha1\|base64"` over `src include tests examples tools`: nothing
but `CryptStringToBinaryA(..., CRYPT_STRING_BASE64HEADER, ...)` in
`tests/unit/test_tls_shim.c:857` (a Windows PEM reader). OpenSSL carries
both (`SHA1`, `EVP_EncodeBlock`) but `src/CMakeLists.txt:116` makes "a
machine without OpenSSL a supported configuration" — the handshake must not
depend on it. Probe p10 (§2) is a complete pure-velo SHA-1 + base64 that
passes both vectors on both backends; §11/DEC-206-3 weigh it against a C
`@native` row.

A C `@native` row would ALSO need checker work: `typecheck_decl.c:1960-2010`
admits only `INT/FLOAT/BOOL/STR/NONE` return kinds and no `bytes` argument
kind for a synchronous row (`read_tls_bytes` escapes this only because PARK
rows are typed from the stub) — a `VELO_NAT_ARG_BYTES`/`VELO_NAT_RET_BYTES`
pair is the cost of option (b).

### 1.4 Multicore placement (DEC-447-4 (b), landed S2)

`spawn _handle_conn(c, h, …)` is REMOTE-SAFE when every parameter crosses
(moved Socket, a protocol fanning out to every satisfying struct whose
fields cross) and the reachable body holds no `Chan` expression. A
`WsHandler` implementer whose fields are words/`str`/`bytes` keeps the
connection placeable; one holding a `Chan[T]` (the "training progress"
consumer, §6.3) PINS that connection to the accept loop's core until #447 S3
(cross-core `Chan`, 0.1.2). `--why-pinned` names it (`arg-chan`).

### 1.5 Windows

Sockets park through WSAPoll on Windows (`io.c:185`, DEC-129-3); TLS runs
through the same OpenSSL shim; `sock_read_bytes`'s timeout maps the same
way. Nothing in a WebSocket is path-shaped, so no POSIX-only arm is needed;
the loopback pins run under `win_unit_tests` (wine) unchanged.

## 2. Probes (measured, this round)

Scratch programs under the session scratchpad (`p1`-`p10`), each run on the
VM caged, through `--emit-c --why-not-native`, and (where native) through
`tools/parity.sh`. All loopback probes: `listen(0)` + `Chan[int]` ready
signal + `Domain`, server returns bytes echoed + a tag, client returns
bytes read; expected total `110` (`5 + 100 + 5`), `112` where the
per-connection task adds `7`.

| # | Shape | VM | `--why-not-native` | parity | `--why-pinned` |
|---|---|---|---|---|---|
| p1 | protocol method `on_open(self, s: Socket)` parks on `s`; called SYNC from the accepting task | 110 | clean | — | — |
| p4 | p1 + per-connection `spawn conn_task(c, h: WsHandler)` (the `_handle_conn` shape) | 110 | clean | ok | `server@34: remote-safe` |
| p2 | `struct Ws{sock: Socket}` passed BY-REF to a parking `read_one(ws)` | 110 | `sync-call-to-async: the callee uses this struct argument beyond field reads, or passes it to a callee that does (codegen.c:3795)` | DECLINED | — |
| p5 | `struct Ws{sock: Socket}` with PARKING METHODS `recv_text`/`send_text` (the issue's `WebSocket` object) | 110 | `sync-call-to-async: method receiver does not cross the spawn boundary (codegen.c:4412)` | DECLINED | — |
| p6 | an `http.Handler` reading `header_get(req, "upgrade")`, served by `serve_ready` | 1 | clean | ok | — |
| p7 | `ws_recv(s) -> WsEvent ! WsError` with `type WsEvent = WsText \| WsClose` (SUM ok-half) | 110 | `this fallible result's ok half does not cross the await (codegen.c:3988)` | DECLINED | — |
| p8 | mini codec: `_read_exact(s, n) !` helper called inside an `if` | 112 | `a TRYPROP-wrapped sync-call-to-async root does not lower inside a loop body or an async branch (codegen_gate.c:6195)` | DECLINED | — |
| p9a | p8 with `match _read_exact(...)` in the branch instead of `!` | 112 | clean | ok | — |
| p9b | p8 as PURE `_frame_needed(buf) -> int` + `_decode_frame(buf) -> _Frame ! WsError` + ONE inline `sock_read_bytes` loop (the `_parse_prefix` pattern) | 112 | clean | ok | `remote-safe` |
| p3 | bytes ops: `b[0]`, `b[1] & 0x7f`, slice, `decode()`, XOR via `List[int]` + `bytes()`, `.hex()`, `encode() + b"d"`, `(b[0] << 8) \| b[1]` | ok | clean | ok | — |
| p10 | pure-velo SHA-1 (`abc` → `a9993e36…d89d`) + base64; RFC 6455 §1.3 key → `s3pPLMBiTxaQ9kYGzzhZRbK+xOo=` | ok | clean | ok | — |

Read-across: p4 + p9b + p10 together ARE the S1 shape; p2/p5/p7/p8 are the
four fences that shape it (§7). p6 retires the `Handler` docstring residue.

## 3. Handler opt-in — API shape (DEC-206-1, -5)

### 3.1 The protocol

```velo
protocol WsHandler:
    def accept(self, req: Request) -> Response
    def session(self, s: Socket, req: Request) -> int
```

- `accept` runs when `_handle_conn` has parsed a request that IS a
  well-formed upgrade request (§3.2). It returns a `Response` whose STATUS
  is the decision: `101` → upgrade (any `headers` it carries are copied into
  the 101 head — this is how a subprotocol is chosen, S3); status `0`
  (`websocket.pass_through()`, a hand-built `Response`) → not mine, run the
  ordinary `h.handle(req)` exactly as today; any other status → written as
  the refusal (`403`, `404`, …) through the ordinary writer.
- `session` runs after the 101 is on the wire, in the SAME `_handle_conn`
  task, with the socket BORROWED (#284's admitted shape, probe p1/p4). It
  drives the connection with the §4 functions until it returns; its return
  value is informational (the close code it ended with, `0` for an I/O
  end). When it returns, `_handle_conn` sets `conn_open = False` and
  `close(c)`s — the server closes TCP first, which RFC 6455 §7.1.1 says the
  server SHOULD do.
- A FAULT inside `session` has #134's blast radius (one connection,
  contained by `_serve_loop`'s isolated Domain); the moved socket is closed
  by the task's pool teardown, as for `handle`.

### 3.2 What counts as an upgrade request (`http.is_upgrade`)

`method == "GET"`, `version == "HTTP/1.1"`, `connection` token list
contains `upgrade` (case-insensitive, comma-split — `Connection: keep-alive,
Upgrade` is what browsers send), `upgrade` equals `websocket`
(case-insensitive), `sec-websocket-key` present. A request that passes
this but has `sec-websocket-version != 13` is answered `426 Upgrade
Required` + `Sec-WebSocket-Version: 13` BEFORE `accept` runs (RFC 6455
§4.2.2 step 4); a key that is not 24 chars of base64 is `400`. Origin
checking is the handler's (`accept` reads `header_get(req, "origin")`).

### 3.3 The 101 head

Written RAW with `sock_write` (the `100 Continue` precedent), never through
`serialize_response`:

```
HTTP/1.1 101 Switching Protocols\r\n
Upgrade: websocket\r\n
Connection: Upgrade\r\n
Sec-WebSocket-Accept: <base64(sha1(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"))>\r\n
[<each header the accept Response carried, same-name safety check as response_set_header>]\r\n
\r\n
```

Pipelined bytes already in `buf` after the request (a client that sends its
first frame together with the handshake) would belong to the WebSocket, but
the stateless reader (§4.2) cannot take a prefix. S1 rule: `session` begins
with an EMPTY stream, and `_handle_conn` answers a non-empty `buf` after the
upgrade request with `400` instead of upgrading (RFC 6455 §4.1: the client
MUST NOT send data before the handshake completes; browsers and the
Autobahn suite never do). Recorded as DEC-206-7's one sharp edge; S3 may
add a `prefix: bytes` parameter to `session`.

### 3.4 Threading it into `serve`

`serve(port, h, max_conns=0, read_timeout=…, write_timeout=…, stop=Chan(),
drain_timeout=…, ws: WsHandler = NoUpgrade())` and the same on
`serve_ready`; `_serve_loop` and `_handle_conn` gain `ws` as an explicit
parameter (named at the spawn site, #241). `NoUpgrade` is a stdlib struct
whose `accept` returns `pass_through()` and whose `session` returns `0`
(unreachable). BEHAVIOUR WITHOUT `ws=` IS BYTE-IDENTICAL to today: an
`Upgrade: websocket` request still reaches `h.handle` (probe p6 pins that
this is what a handler sees now). Every existing caller compiles unchanged.

Why not a separate `serve_ws`: it would duplicate the accept loop and the
keep-alive/drain/graceful-stop machinery (#195/#255/#307) that an upgraded
connection must still live inside — `stop` + `drain_timeout` must cancel
WebSocket sessions too, and they do for free when `session` runs inside
`_handle_conn`'s Domain.

### 3.5 Router

`Router` implements `Handler`, not `WsHandler`. A `route_ws(mut r, path,
wh: WsHandler)` is S3 (a `WsRouter` struct implementing `WsHandler` that
dispatches `accept`/`session` on `req.path`, returning `pass_through()` for
an unknown path). S1 handlers switch on `req.path` inside `accept`.

## 4. The `websocket` module surface (DEC-206-2, -6, -7, -8, -9)

Module `src/velo/lang/stdlib/websocket.velo`, `import websocket`; names
follow R3 snake_case and R11's free-function + `ws_` prefix (the `sock_`
precedent: the handle has no method surface, and a method surface cannot
lower today — §7).

### 4.1 Types

```velo
error struct WsError:
    """A failed WebSocket operation. `close_code` is the RFC 6455 status
    the library already SENT (1002 protocol error, 1007 bad UTF-8, 1009
    too big) or 0 when no close frame applies; `io_code` is the socket
    error (1504 read timeout, 1505 write timeout, other IoError codes, 0
    for a clean peer EOF)."""
    msg: str
    close_code: int
    io_code: int

struct WsMessage:
    """One complete message. `kind` is TEXT (1), BINARY (2) or CLOSE (8);
    `text` is set for TEXT, `data` for BINARY, `close_code`/`close_reason`
    for CLOSE (1005 when the peer sent no code)."""
    kind: int
    text: str
    data: bytes
    close_code: int
    close_reason: str

TEXT: int = 1
BINARY: int = 2
CLOSE: int = 8
```

A struct, not a sum, because a sum ok-half does not cross the sync-call-to-
async await (p7) while this struct does (p8/p9: `str` + `bytes` fields); an
`enum` kind is DEC-206-6's alternative (not probed across the await; ints
are the measured path and match `http`'s status ints).

### 4.2 Receiving

```velo
task ws_recv(s: Socket, io_timeout: int = default_recv_timeout_ms,
             max_message_bytes: int = default_max_message_bytes,
             expect_masked: bool = True) -> WsMessage ! WsError
```

Reads ONE COMPLETE MESSAGE: assembles continuation frames, answers every
`ping` with a `pong` carrying the same payload inline, swallows unsolicited
`pong`s, and returns TEXT/BINARY, or CLOSE after ECHOING the close frame
(RFC 6455 §5.5.1: an endpoint MUST send a Close in response). Protocol
violations SEND the matching close frame and then `fail WsError` with
`close_code` set — one place for "fail the WebSocket connection" (§7.1.7),
so a handler cannot forget it:
- `1002`: RSV bits set (no extensions are negotiated), unknown opcode,
  control frame with payload > 125 or fragmented, continuation with no
  message in progress, a new data opcode while one is in progress,
  unmasked frame when `expect_masked` (server side), masked frame when not
  (client side), close payload of length 1 or with an invalid code.
- `1007`: a TEXT message whose assembled payload fails `decode()`
  (whole-message validation in S1; incremental fail-fast is S3 — Autobahn
  6.x cases 6.4.x expect fail-fast, every other case passes either way).
- `1009`: declared length over `max_message_bytes` (frame or running
  total) — decided from the HEADER, before a payload byte is read, so an
  attacker's 2^63 length costs 10 bytes.
- `io_code = 1504`, `close_code = 0`: `io_timeout` passed BETWEEN frames
  (not one header byte read) — NOT fatal, no close is sent, the stream is
  still aligned; the handler decides: send a ping and read again, or give
  up. A timeout MID-frame leaves the stream unaligned, so it is fatal:
  `close_code = 1002` with `io_code = 1504`, and the close frame is sent.
- `io_code = 0`, `close_code = 0`: peer closed TCP with no Close frame
  (RFC 1006 "abnormal closure" — the handler sees it as an error, not a
  CLOSE message).

Implementation shape (p9b, the only one of the three probed that lowers):
a PURE `_frame_needed(buf: bytes) -> int` (how many more bytes complete the
frame at the head of `buf`, 0 = complete; decides 1009 from the header
alone) and a PURE `_decode_frame(buf) -> _Frame ! WsError` (fin, opcode,
unmasked payload, consumed), driven by ONE inline `sock_read_bytes(s, need,
timeout=)` loop inside `ws_recv`. STATELESS across calls: the reader asks
for exactly `need` bytes and `sock_read_bytes` never returns more than
asked, so no leftover crosses calls and the handler holds no codec state —
which is what lets the handler be a plain protocol method with a borrowed
socket and nothing else (§7). Cost: 2-4 reads per frame (header, extended
length, mask, payload); a buffered reader is an S3 optimisation measured
first, never assumed.

### 4.3 Sending

```velo
task ws_send_text(s: Socket, text: str, io_timeout: int = default_send_timeout_ms,
                  mask: bool = False) -> int ! WsError
task ws_send_binary(s: Socket, data: bytes, io_timeout: int = …, mask: bool = False) -> int ! WsError
task ws_ping(s: Socket, data: bytes = b"", io_timeout: int = …, mask: bool = False) -> int ! WsError
task ws_close(s: Socket, code: int = 1000, reason: str = "", io_timeout: int = …,
              mask: bool = False) -> int ! WsError
```

One frame per message (no outgoing fragmentation in S1 — RFC allows a
single frame of any length; `ws_send_fragments(s, List[bytes])` is S3 if a
streaming producer wants it). `mask` is the ROLE: a server never masks
(RFC §5.1: a server MUST NOT mask), a client ALWAYS does (key from
`secrets.randbits(32)`), so the defaults serve a handler and the client
helpers pass `True`. Encoding is a pure `_encode_frame(fin, opcode, payload,
mask) -> bytes`, written with one `sock_write_bytes(s, frame,
timeout=io_timeout)` (`1505` → `WsError.io_code`). `ws_close` sends the
Close and RETURNS; a handler that wants the peer's echo reads with
`ws_recv` until CLOSE or a timeout (recipe in the docstring); when the
handler simply returns, `_handle_conn` closes TCP, which is the RFC's
server posture.

### 4.4 Limits (DEC-206-8)

`default_max_message_bytes = 1 MiB` (mirrors `http.max_body_bytes`), the
cap is applied per frame AND to the running total of a fragmented message;
control payloads ≤ 125 (RFC); 16-bit and 64-bit length forms are accepted
(a 64-bit length with the top bit set is `1002`); `default_recv_timeout_ms =
30000` (idle between frames; browsers do not ping on their own, so a
handler that wants liveness sends `ws_ping` on each timeout — §6.1);
`default_send_timeout_ms = http.default_write_timeout_ms`.

### 4.5 Client (DEC-206-10, S1 for tests; §8)

```velo
task ws_connect(host: str, port: int, path: str = "/", host_header: str = "",
                io_timeout: int = …) -> Socket ! WsError
```

`connect` + a raw `GET path HTTP/1.1` upgrade request (random 16-byte key,
base64) + reads the 101 head (reuses `http._parse_headers`'s posture:
accumulate until `\r\n\r\n`, cap at `max_header_bytes`) + verifies
`Sec-WebSocket-Accept` against `accept_key(key)`; any other status is
`WsError{io_code = 0, msg = "<status line>"}`. Returns the plain `Socket`
the caller then uses with `ws_recv(s, expect_masked=False)` and `ws_send_*(…,
mask=True)`. A TLS client (`ws_connect_tls`) is S2 with the twins.

## 5. TLS — `wss` twins (DEC-206-10; S2)

The codec is pure over `bytes`; only the I/O loop touches a handle. S2 adds
`ws_recv_tls(c: TlsConn, …)`, `ws_send_text_tls`, `ws_send_binary_tls`,
`ws_ping_tls`, `ws_close_tls`, `ws_connect_tls(ctx, host, port, path)` —
the R44/R45 `_tls` suffix precedent, each a 10-line wrapper swapping
`sock_read_bytes`/`sock_write_bytes` for `read_tls_bytes`/`write_tls_bytes`
and `1504/1505` for `last_error_is_timeout()`. Server-side `wss` lives in
a hand-written TLS accept loop (`classifier_serve.velo`'s shape: `accept_tls`
→ `read_request_tls` → `is_upgrade`/`accept_key` → raw `write_tls` of the
101 → `ws_recv_tls` loop) because `http.velo` has no `serve_tls` — that gap
is #55's, not #206's, and is filed separately. The `WsHandler.session(s:
Socket, …)` signature is plain-socket only; a `session_tls(c: TlsConn,
…)` method would be a second protocol (`WsTlsHandler`) when `serve_tls`
exists. The cert fixtures already used by `codegen.velo`'s TLS cases
(`server_context(cert, key)` at :52925, guarded by `tls.available()`) are
reused for the `wss` loopback pin.

## 6. Timeouts, keep-alive, server push

### 6.1 Liveness

`ws_recv`'s `io_timeout` is the idle bound between frames (the S1b timed
read the issue names). The S1 recipe — in the `session` docstring and the
example — is:

```velo
match ws_recv(s, io_timeout=30000):
    case WsError(m, cc, io):
        if io == 1504 and cc == 0 and not pinged:
            ws_ping(s); pinged = True        # one ping per idle period
        else:
            running = False                  # a second idle period: give up
    case msg: pinged = False; ...
```

An automatic `ping_interval_ms` inside a `ws_serve_loop` helper is S3.

### 6.2 Graceful stop

`serve(stop=, drain_timeout=)` (#307) cancels `_serve_loop`'s Domain after
the drain; a `session` parked in `ws_recv` is cancelled like any `_handle_conn`
park — the socket closes via pool teardown, no Close frame is sent (RFC
1006 on the client). Sending `1001 Going Away` to every live session on stop
is S3 (needs a registry of live sessions or a per-session `stop` check on
each tick).

### 6.3 Server push ("streaming predictions / training progress")

SUPERSEDED by gitea #461 (the timed-read tick below was the 0.1.1 recipe,
DEC-206-11 (a)). `select:` now has a socket-readable arm, `case
readable(<Socket or TlsConn>):`, which fires when a read would not block
(data, EOF, or an error; for a `TlsConn` also bytes already decrypted inside
the session). A session waits on the client AND on the next pushed line in
ONE select, with no tick and no added latency. The pushed line arrives as a
FUTURE: a `pump` child parked on the `Chan` (`m: str = recv(progress);
return m`). Each push opens a fresh Domain (a rebound spawn-future name lowers
natively too since #492). The shape is pinned on
both backends as `native_ws_push_select` (tests/lang_cases/codegen/):

```python
task pump(progress: Chan[str]) -> str:
    """The next line to push (parks on the channel)."""
    m: str = recv(progress)
    return m

task push_once(s: Socket, progress: Chan[str]) -> int:
    """0 = pushed one line, else the code the session ended on."""
    mut code: int = 0
    with Domain() as d:
        nxt = spawn pump(progress) inside d
        mut waiting: bool = True
        while waiting:
            select:
                case readable(s):
                    m = ws_recv(s)
                    match m:
                        case WsError(em, cc, io):
                            code = 1006
                            if cc != 0:
                                code = cc
                            waiting = False
                        case msg:
                            if msg.kind == CLOSE:
                                code = msg.close_code
                                waiting = False
                            elif msg.kind == TEXT:
                                a = ws_send_text(s, "ack:" + msg.text)
                case line = await nxt:
                    p = ws_send_text(s, line)
                    waiting = False
        d.cancel()
    return code

task push_session(s: Socket, progress: Chan[str]) -> int:
    """Push every line AND answer the client until it closes."""
    mut code: int = 0
    while code == 0:
        code = push_once(s, progress)
    return code
```

`d.cancel()` ends the pump that is still parked on the channel when the
client closes; after a push the pump has finished, so the cancel is a no-op.
The `ws=` form, a `WsHandler` that HOLDS the `Chan` as a field and passes
`self.progress` to `push_once` (or parks on `recv(self.progress)` itself),
is native too since gitea #476 (pinned: `native_ws_push_handler_chan_field`),
as is the hand-written accept loop above.

The #461 rulings, all taken as recommended (no user ruling was needed:
none changes what a program written to the recommended surface means):
- **DEC-461-1, the spelling.** (a) `case readable(s):`, a CONTEXTUAL word
  (`priority`'s precedent; `case readable = await f:` still binds a variable
  named `readable`) that binds nothing, so the body does its own read;
  (b) `case data = read(s):`, an arm that performs the read. (a): a read
  needs a max, a timeout and a codec (`ws_recv`, `read_tls`, `sock_read_bytes`),
  and an arm that owned the read would grow a variant per reader. Readiness
  composes with every reader as it is. naming.md R85.
- **DEC-461-2, the arity.** (a) at most ONE readable arm per select, a parse
  error otherwise; (b) N arms. (a): the runtime parks a task on one fd
  (`velo__io_wait_receive`'s registry entry is per task), and a multi-fd
  park is runtime work no current consumer needs. FILE the widening.
- **DEC-461-3, the operand.** (a) a plain variable NAME of type `Socket` or
  `TlsConn`, checked; (b) any expression. (a): the select re-polls the
  handle on every wake, and a name is what both backends re-read with no
  re-evaluation to agree on (the gitea #328 class).
- **DEC-461-4, readiness.** The arm fires on readable data, EOF, an error or
  a dead handle (closed Socket, a TlsConn with no fd), so the read in the
  body reports the end; a select parked on a dead handle would never wake.
  For a `TlsConn` it also fires on `SSL_pending`/`SSL_has_pending` bytes.
  "Readable" is a HINT: a TLS record can arrive in pieces, so the body's
  `read_tls` may still park briefly for the rest of a record.
- **DEC-461-5, deadlines and cancellation.** The select's own `timeout` arm
  fires as before. A bounded block's deadline cancels the block's CHILDREN
  and the select keeps waiting on the socket, the owner's own wait being
  `sock_read`'s rule (pinned: `native_select_readable_block_deadline`). A
  task parked on the arm is cancelled like any park: the fd waiter, the timer
  and the mailbox park are all in the existing cancel set and teardown
  finalizers (`native_select_readable_cancel_parked`).
- **DEC-461-6, where it stands.** (a) A select with NO future arm (a
  readable arm, perhaps a `timeout`) may stand OUTSIDE a Domain, in any task,
  natively too (except inside a `with open(...)` block outside a Domain,
  where no park lowers natively today, a pre-existing decline: FILE); (b)
  Domain bodies only, like a future select. (a): such a select waits on nothing a nursery owns, and a session or reader task with
  no children is the common case (`native_select_readable_futureless_timeout`).

## 7. Both backends + no boxing — the measured fences and the shape

Everything is statically typed: `WsMessage`, `WsError`, `_Frame` are plain
structs of words/`str`/`bytes`; no `any`, no tagged value, no VM-only arm.
The three fences that SHAPE the API (each `--why-not-native` verbatim, §2):

1. **Receiver/struct with a handle field does not cross the hidden await**
   (codegen.c:4412 / :3795; p5/p2). Hence free functions over a BORROWED
   `Socket` (#284's admitted shape, p1/p4 clean). The issue's `WebSocket`
   object with `send`/`recv` methods is S4: widen the sync-call-to-async
   ruling to borrow a struct RECEIVER whose handle fields are only read,
   exactly as #284 borrowed a bare Socket ARG — then `struct WebSocket{sock:
   Socket}` with methods that CALL the free functions is a 20-line stdlib
   addition and the wire code never moves.
2. **A sum ok-half does not cross** (codegen.c:3988; p7). Hence `WsMessage`
   is a struct with a `kind` int (p8/p9 cross). The widening (`eu_cname_buf`
   OK-half whitelist, #107's list) is a separate codegen slice, not needed
   here.
3. **A `!`-propagated sync-call-to-async root only at a task's top level**
   (codegen_gate.c:6195; p8). Hence pure parser + inline read loop (p9b),
   the shape `_handle_conn` already uses for the same reason. (p9a shows
   `match` in a branch is admitted — the pure-parser shape is still
   preferred: it is what makes the codec unit-testable without a socket.)

Parity proof per slice: every codec case compiles and RUNS the generated C
against the VM (`assert_codegen`); `tools/parity-asan.sh` on the loopback
shapes (the gate-widening rule applies to a NEW stdlib module's shapes too:
parity cannot see a leak in the unmask loop).

## 8. Client side (tests, bench, future `httpclient` integration)

S1's `ws_connect` + `mask=True` sends is the test/bench client; it lives in
`websocket.velo`, not `httpclient.velo` — the client session there is a
pooled request/reply task that closes or pools the socket after a reply,
the opposite of a long-lived upgraded stream, and its `_Conn` struct holds
handles that cannot cross a park (its own module comment). A later
`httpclient.upgrade(...)` that reuses `_dial`/`_tls_ctx` for `wss` is S2's
`ws_connect_tls`. `examples/wsbench.velo` (S3): N clients × M messages
echo, the `httpbench.velo` shape, so `--cores N` placement of sessions is
measured, not assumed.

## 9. Windows

Same sockets (WSAPoll), same TLS shim, timeouts map the same; no file paths.
The loopback codegen cases run under wine via `win_unit_tests`; a new
SYSTEM row (if S3 adds one) runs under wine in the weekly set only (the wine
gates are weekly); run it by hand before landing. One Windows-specific pin: the RFC vector
case is pure and runs everywhere; the echo case uses `127.0.0.1` like the
http cases.

## 10. Multicore

`spawn _handle_conn(c, h, read_timeout, write_timeout, ws)` stays
REMOTE-SAFE when `ws`'s implementers' fields cross (probe p4: a protocol
whose method takes a `Socket` is placeable). Pin: `why_pinned_traces_each_
spawn`-style assertion that the stdlib spawn with a `ws=` argument reports
`remote-safe` for a Chan-free handler and `arg-chan` for a pushing one; a
`cores_native_ws_echo` row under `--cores 4` (S3, with the bench).

## 11. Codec placement — C or velo? (DEC-206-3, -4)

**Recommend velo for both the handshake helpers and the codec.** Measured
grounds: (1) the pure-velo SHA-1/base64 passes both vectors on both
backends (p10) and the handshake hashes 60 bytes once per connection —
speed is irrelevant there; (2) the codec's hot path is the unmask loop
(`for x in raw: out.append(x ^ key[i % 4])` + `bytes(out)`), O(n) with a
List[int] round trip; for a 1 MiB message that is ~1M appends — fine
natively (tens of ms at worst), slow-ish on the VM, and the SERVER never
masks its own frames, so a browser-facing server pays it only on uploads;
(3) a C codec needs `VELO_NAT_ARG_BYTES`/`RET_BYTES` checker kinds first
(§1.3) and then every frame still crosses the native boundary as a copied
`bytes` — the honest C speedup is the XOR alone. So: velo S1, and ONE
`@native` row `xor_mask(data: bytes, key: bytes) -> bytes` (with the two
checker kinds) as S3 IF `wsbench` shows the unmask loop in the profile —
or, better, as #123's mutable-buffer work, where it belongs. A general
`hashlib` in C (SHA-256 for TLS pinning, HMAC) is a separate issue; the
velo `hashlib.sha1` stays the handshake's and gains a C twin only with a
measured need.

Where it lives: `websocket.velo` (codec, `ws_*`, `ws_connect`,
`pass_through`, constants); `hashlib.velo` (`sha1(data: bytes) -> bytes`,
`sha1_hex`); `base64.velo` (`b64encode(data: bytes) -> str`,
`b64decode(text: str) -> bytes ! Base64Error`); `http.velo` gains
`WsHandler`, `NoUpgrade`, `is_upgrade(req) -> bool`, `accept_key(key: str)
-> str`, the 101 writer and the `ws=` threading. Dependency direction:
`http` imports `hashlib` + `base64` (no cycle: `websocket` imports nothing
from `http`; `WsHandler` references `Request`, so it must live in `http`).
Module names per R9 (lowercase single words; `hashlib`/`base64` borrow
Python's, R3's "borrowed names keep" clause).

## 12. Testing

All as `@case`s in `tests/lang_cases/codegen/`, each named by an
`assert_codegen*` in `tests/unit/test_lang_codegen_*.c` (`cases_registered`
gate), compiled AND run natively against the VM:

1. `native_sha1_fips_vectors` — `""`, `abc`, the 56-byte (448-bit) and the
   112-byte (896-bit) FIPS 180 vectors (`.hex()` compared) plus a padding
   sweep (every length 0..130, digests hashed once more, vs Python's
   hashlib); AS LANDED the million-`a` vector is dropped (a million-element
   loop on the VM oracle for no shape the sweep misses);
   `native_base64_rfc4648` — the seven RFC 4648 §10 vectors both ways, all
   256 byte values round-tripped, + `b64decode` rejecting bad
   length/characters/whitespace/misplaced padding.
2. `native_ws_accept_key_rfc6455` — `dGhlIHNhbXBsZSBub25jZQ==` →
   `s3pPLMBiTxaQ9kYGzzhZRbK+xOo=` (§1.3 vector); `is_upgrade` on the §1.2
   request, on `Connection: keep-alive, Upgrade`, and on five near-misses.
3. `native_ws_codec_round_trip` — pure: `_encode_frame` → `_frame_needed`
   (byte-by-byte feed asserts the exact `needed` ladder) → `_decode_frame`
   for lengths 0/125/126/65535/65536, masked and not, each opcode; and
   `native_ws_codec_rejects` — RSV bits, opcode 3, control > 125, bad close
   payload, 64-bit length with the top bit, over-cap length (decided at
   header time: assert `_frame_needed` fails BEFORE asking for payload).
4. `native_ws_codec_fuzz` — a seeded `random` walk: 2000 random
   (opcode, length ≤ 70000, mask, payload) frames encode → split at random
   boundaries → decode; assert identity. Deterministic seed, so parity
   holds; the name says "fuzz" because the shapes are not enumerated.
5. `native_ws_echo_loopback` — `serve_ready(0, h, ready, ..., ws=Echo())`
   + `ws_connect` client: text, binary, a ping (pong payload asserted), a
   fragmented 3-frame text, then `ws_close(1000)` and the echoed CLOSE;
   absolute expectations (byte counts, `1000`), `listen(0)` + ready `Chan`
   per `docs/loopback-tests.md`. `native_ws_upgrade_passes_through_without_ws`
   — the SAME request against `serve_ready` without `ws=` reaches
   `h.handle` (today's behaviour, byte-identical). `native_ws_refused_403`
   — `accept` returns `response(403, …)`. `native_ws_oversize_closes_1009` —
   a client frame declaring 2 MiB gets a `1009` Close without the server
   reading the payload (the client asserts its write was NOT drained:
   `sock_write` of the payload fails or times out). `native_ws_version_426`.
6. S2: `native_wss_echo_loopback` under `tls.available()` with the existing
   cert fixtures.
7. `--why-pinned` pin (§10) in `test_lang_placement` or the `cores` group.
8. ASan: `tools/parity-asan.sh` on cases 5 (the gate-widening rule).
9. Autobahn|Testsuite: BY HAND after S1 (python/docker, not a gate); its
   failures become S3 fixes. Expected S1 standing: all of 1-5, 7, 9-10,
   most of 6 (6.4.x fail-fast needs incremental UTF-8), 12/13 skipped (no
   permessage-deflate).

Teeth: every pin is an absolute value (a count, a code, a hex digest);
`tools/teeth_run.sh` with the unmask XOR or the Accept constant neutered.

## 13. Slice plan

| Slice | Content | Size / model | When |
|---|---|---|---|
| **S1a** | `hashlib.velo` (`sha1`, `sha1_hex`), `base64.velo` (`b64encode`, `b64decode`); README section; naming R-entry; pins 12.1 | ~250 lines velo + cases; 0.5 day; **Sonnet** | 0.1.1 |
| **S1b** | `websocket.velo` codec + `ws_recv`/`ws_send_text`/`ws_send_binary`/`ws_ping`/`ws_close`/`ws_connect`/`pass_through`; `http.velo` `WsHandler`/`NoUpgrade`/`is_upgrade`/`accept_key`/101 writer/`ws=` threading; `examples/ws_echo.velo`; pins 12.2-12.5, 12.7-12.8; fix the stale `Handler` docstring residue; NEWS | ~700 lines velo + cases; 1-1.5 days; **Opus** (the `_handle_conn` edit touches keep-alive/drain state) | 0.1.1 — the Friday target; S1a may run on a parallel lane, S1b imports it |
| **S2** | `_tls` twins + `ws_connect_tls`; `wss` loopback pin; `classifier_serve.velo` `/stream` endpoint (predictions pushed as JSON text frames) as the natural consumer | ~300 lines; 1 day; **Sonnet** | 0.1.1 if S1 lands by Wednesday, else 0.1.2 |
| **S3** | hardening: subprotocol headers from the `accept` Response, `WsRouter`/`route_ws`, `ws_serve_loop(ping_interval_ms=)`, `1001` on graceful stop, incremental UTF-8, prefix bytes after the handshake, buffered reader if measured, `examples/wsbench.velo` + `cores_native_ws_echo`; Autobahn by hand → fixes | 2 days; **Sonnet** | 0.1.2 |
| **S4** | compiler: borrow a struct RECEIVER with read-only handle fields across the sync-call-to-async await (the p5/p2 fences) → `struct WebSocket` with methods wrapping the free functions; optionally the sum ok-half crossing (p7) | 2-3 days; **Opus** (codegen ruling + pins + teeth) | 0.1.2 |
| filed, not sliced | ~~a socket-readable `select` arm (§6.3)~~ LANDED (gitea #461); `serve_tls` in `http.velo` (§5); `xor_mask` native row / #123 mutable buffer (§11) | — | gitea |

## 14. DEC list (ALL RULED by the user 2026-10-13: every recommendation accepted)

- **DEC-206-1 — Handler opt-in.** (a) a SECOND protocol `WsHandler{accept(req)
  -> Response, session(s: Socket, req) -> int}` threaded as a defaulted
  `ws=` parameter of `serve`/`serve_ready` (`NoUpgrade()` default: behaviour
  byte-identical without it); (b) a separate `serve_ws` with its own loop;
  (c) add methods to `Handler` (breaks every implementer — no).
  **RULED as recommended (a)**: one accept loop, stop/drain/keep-alive for free,
  existing handlers untouched (probe p6 pins today's behaviour).
- **DEC-206-2 — Surface style.** (a) free functions over the BORROWED
  `Socket`, `ws_` prefix (R11); (b) `struct WebSocket` with parking methods
  (the issue's wording) — DECLINES natively today (p5), needs S4 first;
  (c) a new builtin handle kind in C (a #128-sized epic). **RULED as recommended (a)**
  for S1, with (b) as S4 sugar OVER (a) — the wire code never moves.
- **DEC-206-3 — SHA-1 / base64 placement.** (a) pure velo stdlib `hashlib` +
  `base64` (measured: both vectors, both backends, zero C); (b) C static-
  inline header + `@native` rows (needs `VELO_NAT_ARG_BYTES`/`RET_BYTES`
  checker kinds); (c) OpenSSL — rejected (optional dependency).
  **RULED as recommended (a)**; (b) only with a measured need.
- **DEC-206-4 — Frame codec placement.** (a) pure velo codec + inline read
  loop (p9b); (b) C codec via `@native`; (c) velo codec + one `@native`
  `xor_mask` row later. **RULED as recommended (a) now, (c) only if `wsbench` shows the
  unmask loop** — ideally as #123's mutable buffer rather than a one-off.
- **DEC-206-5 — `accept`'s decision encoding.** (a) returns a `Response`:
  `101` upgrade (its headers ride the 101 — subprotocol later), status `0`
  (`pass_through()`) = ordinary handler, else the refusal; (b) `-> bool`
  plus a separate subprotocol method; (c) `-> str` subprotocol with `""` =
  refuse. **RULED as recommended (a)**: no new type, refusal status is the handler's,
  subprotocol needs no signature change in S3.
- **DEC-206-6 — Message type.** (a) `struct WsMessage{kind: int, text, data,
  close_code, close_reason}` + int constants `TEXT/BINARY/CLOSE`; (b) an
  `enum` kind (not probed across the await); (c) a sum type `WsText |
  WsBinary | WsClose` — DECLINES natively (p7). **RULED as recommended (a)**; (c)
  after the sum ok-half widening.
- **DEC-206-7 — What the library automates inside `ws_recv`.** (a) auto-
  pong, auto-echo of Close, SENDS the close frame itself on a protocol
  error (one place for "fail the connection"), assembles fragments; (b)
  frames exposed raw, the handler does all of it. **RULED as recommended (a)**; raw
  frames are not a 0.1.1 need. Sharp edge: data pipelined behind the
  handshake request is a `400` in S1 (§3.3).
- **DEC-206-8 — Limits and defaults.** `default_max_message_bytes = 1 MiB`
  (per frame AND per assembled message; `1009` decided from the header);
  control ≤ 125; `default_recv_timeout_ms = 30000`; send timeout =
  `http.default_write_timeout_ms`. **RULED as stated**, all overridable
  per call.
- **DEC-206-9 — Masking role.** (a) `mask: bool = False` keyword on every
  send + `expect_masked: bool = True` on `ws_recv` (server defaults; the
  client passes the other value); (b) separate `ws_client_*` functions.
  **RULED as recommended (a)**: one codec, one set of names; a wrong flag is a `1002`
  the loopback pin catches on both roles.
- **DEC-206-10 — TLS twins timing and client.** (a) `_tls` twins +
  `ws_connect_tls` in S2 (plain-socket S1 first); (b) twins in S1.
  **RULED as recommended (a)**: S1 must land in 1-2 days; the twins are mechanical
  wrappers and `wss` servers are hand-written loops anyway (no `serve_tls`).
- **DEC-206-11 — Server push in 0.1.1.** (a) the timed-read TICK + `len(chan)`
  drain recipe, documented; file a socket-readable `select` arm as the
  runtime fix; (b) block #206 on that arm. **RULED as recommended (a)**; the pushing
  handler is pinned to one core until #447 S3 (documented).
- **DEC-206-12 — Scope for Friday.** (a) S1a + S1b in 0.1.1, S2 if S1 is on
  master by Wednesday; S3/S4 0.1.2; (b) S1 only. **RULED as recommended (a)**.
- **DEC-206-13 — Names.** Modules `websocket`, `hashlib`, `base64`; tasks
  `ws_recv`, `ws_send_text`, `ws_send_binary`, `ws_ping`, `ws_close`,
  `ws_connect`, `pass_through`, `is_upgrade`, `accept_key`, `sha1`,
  `sha1_hex`, `b64encode`, `b64decode`; types `WsHandler`, `WsMessage`,
  `WsError`, `NoUpgrade`; constants `TEXT`/`BINARY`/`CLOSE`. All R3/R9/R11
  conformant (Python-borrowed names kept per R3); one naming.md R-entry
  lands with S1a. **RULED as listed**; the one open question is
  `TEXT/BINARY/CLOSE` ALL_CAPS module constants (R4 is for enum members;
  `http`'s constants are lowercase) — ALL_CAPS reads as the opcode table it
  is (the ruling keeps ALL_CAPS; naming.md R83).
