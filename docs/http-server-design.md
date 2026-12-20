<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# HTTP Server — Design Round (gitea #55)

## Current state (2026-10-13): PARTLY LANDED -- S1..S6 + hardening shipped; rest deferred

Status: gitea #55 core epic done (curl-able, keep-alive server, router,
chunked, graceful stop). The doc header still says "IMPLEMENTATION IN
PROGRESS"; what remains is the S7 deferred backlog, "not scheduled".

Landed slices (short hashes from git log):
- S1 raw sock_read/sock_write:            23e70e16
- S2 str.split / splitlines (DEC-HTTP-8): 40792eb7
- S3 request parser:                      eb8265af
- S4 response writer:                     29a99cf6
- S5 server driver (serve, Handler):      236a878b
- S6 routing, gitea #194 (Router):        0db34909
- #195 keep-alive 95a2e30d; #196 chunked 443ca449 (review 999641d5)
- #240 ephemeral ports (listen(0), sock_port): 233d3b15
- #256 HEAD/OPTIONS 7db15cbc; #255 error-then-close FIN not RST 2e835ca1
- #305 Host/Expect/Date 00fbb628; #308 431/414/505 status codes d131b5e0
- #306 timed sock_write c2a0b243 (fixes 16f952b2)
- #307 graceful stop, accept(timeout=) f3000bda
- #253/#330 read_tls/write_tls deadlines + http timeout mapping fcfd1f9c
- Compiler gaps closed for it: #133 (protocol dispatch into async method),
  #90 parts 1/2 (struct result/arg across sync-call-to-async), #155, #178
  (d07de108), #248 (492d1606), #292 (f42d645f), #284 (e7cb67ad), #467
  (a plain `serve(port, h)` call: the Handler argument is admitted, §11)
- #913 several accept loops (`accept_loops=`, `listen_shared`): section 13.
- `max_conn_requests=` (default 100): a kept-alive connection closes after
  that many responses (http-module-notes.md's KEEP-ALIVE section).
- #241 serve_ready: b1e961d4 (review fix 1e6a5068). #193 timed sock_read:
  doc says SHIPPED 2026-09-19; no commit found by issue number (hash
  unverified).

Open / residue (as stated in doc):
- S7 deferred: HTTP-verb-signal resources, Windows IO backend. Each is its
  own epic. (TLS deployment notes: §11, gitea #364.)
- gitea #363 `bytes` bodies (G4): section 10. Design b0d31e9c; S1 (every
  DEC-363-1..7 recommendation, server + TLS twin + httpclient) landed;
  the user CONFIRMED the recommendations 2026-10-13.
- The resource model has its design round: `docs/http-resources-design.md`
  (gitea #207, 2026-10-13; DEC-207-1..9 RULED: all recommendations).
- gitea #460: `http.serve_tls`/`serve_ready_tls` SHIPPED (close-per-request,
  no `ws=` yet), and since DEC-460-1 (b) their handlers are PLACED under
  `--cores N`: the TlsContext MOVES into the server loop, which frees it
  after joining every handler; the handlers BORROW it (§11,
  `typecheck_tlsctx.c`). gitea #489: a FAULTING TLS handler no longer leaks
  its session (owned by its Socket; §11).
- gitea #257 incremental streaming through Handler/serve(): section 12
  SHIPPED (a PULL `ChunkSource` in the `Response`, `response_source`;
  DEC-257-1..9 await the user; -8 revised by measurement).
- gitea #1133, DEC-1133-9 (a), ruled 2026-12-01, supersedes the shapes
  sections 10 and 12 and DEC-HTTP-3's `status == 0` describe: `Response`'s
  mode bools and six body fields are one `body: Body` (`Text | Bytes |
  Chunks | ChunksBytes | Pulled | PulledBytes`), `delimited` is the
  connection tasks' own flag, `HttpError` gains `pos` (a byte offset) and
  "not complete yet" is the error `Incomplete`
  (`parse_request -> Request ! HttpError | Incomplete`). Constructors keep
  their signatures; `EmptySource` is gone.
- DEC-HTTP-1..11 were all taken as the doc's recommendation (user go-ahead);
  DEC-363-1..7 (section 10) were confirmed 2026-10-13 (above).

**Next slice reads:** "0. The crux answer", "5. DEC list" (DEC-HTTP-2
str vs bytes, -4 handler surface, -5 connection semantics), "6. Slice
ladder" items 7 (S7 backlog) and the item matching the area touched
(8 keep-alive, 9 chunked, 10 routing, 14 Host/Expect/Date, 15 status
codes, 16 TLS deadlines), "7. Pin / teeth plan", "10. gitea #363"
for anything touching a body's type, "12. gitea #257" for a
streamed (sourced) response, and the sections
"9. gitea #307: HTTP graceful stop" and the trailing gitea #133/#90/#178
sections only for sync-call-to-async crossing questions. Skip 1-4 unless
changing the socket layer.


**Status: IMPLEMENTATION IN PROGRESS. S1/S2/S3/S4/S5 SHIPPED (2026-09-11/12);
gitea #193 (timed `sock_read`) SHIPPED (2026-09-19); gitea #195 (S7's
keep-alive item) SHIPPED (2026-09-19, §7 item 8); gitea #256 (`HEAD`/
`OPTIONS`) and gitea #255 (error-then-close RST) SHIPPED (2026-09-26, §6
items 12/13); gitea #305 (RFC 9110/9112 `Host`/`Expect`/`Date`) SHIPPED
(2026-09-27, §6 item 14); gitea #306 (timed `sock_write`, the write half
of G6/G9) SHIPPED (2026-09-27, §6's S1b entry below); gitea #308 (precise
status codes 431/414/505) SHIPPED (2026-10-01, §6 item 15); gitea #307
(HTTP graceful stop, `stop`/`drain_timeout_ms` + timed `accept`) SHIPPED
(2026-10-02, §9 below).**
The user has given the go; every `DEC-HTTP-*` item below is taken as the
doc's own RECOMMENDATION. A curl-able, keep-alive server exists as of
gitea #195; S6 and the rest of S7 remain unbuilt (optional/deferred).

> gitea #55: *"We need a web server in Velo. A simple HTTP server is enough at
> this point. Something that could be coupled with Nginx, for instance, in the
> front."*

Cross-references: `docs/io-multiplexing.md` (the fd-readiness park model),
`docs/modules.md` (stdlib module shape), `src/velo/shell/shell_server.c` /
`shell_client.c` (the existing accept-a-connection-and-respond topology),
`src/velo/lib/json.c` (the streaming-coroutine-parser model an HTTP parser
follows), and the socket examples `examples/tcp_echo.velo` /
`examples/echo_server.velo`.

---

## 0. The crux answer, up front

**A usable TCP `listen`/`accept`-park surface EXISTS today, fully wired through
both live backends and exposed to the language.** This epic does **not** hinge
on a big missing TCP primitive. That is the headline, and it changes the whole
shape of the estimate: contrast the #72 plan, which hinged on a genuinely
absent primitive — this one does not.

What already works (see the census in §1):

- `velo_ipc_listen_tcp(port)` / `velo_ipc_connect_tcp(host, port)` /
  `velo_ipc_accept(fd)` — real `AF_INET6`-dual-stack (IPv4-mapped) TCP with
  `SO_REUSEADDR`, IPv4 fallback (`src/velo/core/ipc.c:142`, `:190`, `:222`).
- The language surface `listen(port)`, `connect(host, port)`, `accept(s)`,
  `sock_send(s, msg)`, `sock_recv(s)`, `close(s)` — in **both** backends: the VM
  (`src/velo/lang/native.c` + opcodes `VELO_OP_SOCK_*` in `src/velo/lang/vm.c`)
  and the C generator (`include/velo/lang/cgsock.h`).
- **`accept` and `sock_recv` park cooperatively on `velo_io_wait`.** The VM ops
  `VELO_OP_SOCK_ACCEPT` / `VELO_OP_SOCK_RECV` poll the fd, and on
  not-ready return `VM_OUTCOME_IO_WAIT` which the dispatch loop turns into
  `VELO_TASK_IO_WAIT(self, io_fd, io_events)` (`vm.c:3800`–`3813`, `:6653`). A
  server and its clients already run concurrently on one engine —
  `examples/tcp_echo.velo` spawns both under a `Domain` and awaits them.

**So the real "first slice" is NOT building TCP — it is one narrow gap: the
socket read/write speaks Velo's own length-prefixed FRAMING protocol, not a raw
TCP byte stream.** `sock_recv` reads exactly one frame (a 4-byte little-endian
length prefix + payload, `velo_ipc_recv_frame`), and `sock_send` writes one
frame. An HTTP client (curl, or Nginx upstream) sends raw bytes
`GET / HTTP/1.1\r\n…` with no length prefix — the first four bytes `"GET "`
would be misread as a ~542-megabyte length and the read would hang or fail.
**HTTP needs a raw-stream `sock_read`/`sock_write` beside the existing framed
`sock_recv`/`sock_send`.** That is the one genuine core/engine slice, and it is
*moderate* — it mirrors code that already exists, reusing the identical
accept/recv park machinery.

**Honest effort read: this is a clean MEDIUM epic.** The heavy, risky part
(non-blocking TCP accept parked on the cooperative scheduler) is done and
battle-tested. The remaining work is one small core addition (raw-stream I/O)
plus a body of `domain.velo` code (the HTTP parser, response writer, and accept
loop) — which is exactly the dogfood the issue invites. Nothing here is blocked
on a hard primitive.

---

## 1. Census of the existing socket / IO surface (file:line)

### 1.1 The cooperative IO layer (readiness model) — `include/velo/io.h`, `src/velo/core/io.c`

- `velo__io_wait(self, fd, events)` (`io.h:64`) parks a task until `fd` is ready
  (`VELO_IO_READ` / `VELO_IO_WRITE`); the engine `poll()`s the registry when a
  scheduler would go idle and re-queues the task. **Readiness, not completion** —
  the woken task does the actual read/write itself.
- `VELO_TASK_IO_WAIT(self, fd, events)` (`io.h:122`) is the checked macro that
  enforces the task's declared I/O manifest.
- Timeout variant `velo__io_wait_timeout` (`io.h:85`).
- Scheduler-side lifecycle: `velo_scheduler_io_poll` (`io.h:202`),
  `velo_scheduler_io_cancel` (`io.h:146`), `_init`/`_fini`/`_wakeup_signal`.
- **POSIX only.** On Windows these are stubs (`io.h:23`): `velo__io_wait` fails
  `VELO_ERROR_NOT_IMPLEMENTED`; a WSAPoll/IOCP backend is future work. **An HTTP
  server is therefore POSIX-only in v1**, exactly as the shell server is.

### 1.2 TCP transport (EXISTS) — `include/velo/ipc.h`, `src/velo/core/ipc.c`

| Symbol | Location | Notes |
|---|---|---|
| `velo_ipc_listen_tcp(port)` | `ipc.h:132`, `ipc.c:142` | dual-stack IPv6 + IPv4 fallback, `SO_REUSEADDR`, `listen(fd, 16)` backlog |
| `velo_ipc_connect_tcp(host, port)` | `ipc.h:141`, `ipc.c:190` | `getaddrinfo` `AF_UNSPEC`, tries each address |
| `velo_ipc_accept(listen_fd)` | `ipc.h:148`, `ipc.c:222` | `EINTR`-retrying `accept()`; **blocking** — the caller polls+parks first |
| `velo_ipc_poll_in(fd, timeout_ms)` | `ipc.h:162`, `ipc.c:231` | `POLLIN`/`POLLHUP`/`POLLERR` readiness |
| `velo_ipc_listen(path)` / `_connect(path)` | `ipc.h:69`, `:76` | AF_UNIX siblings |
| `velo_ipc_listen_rooted` / `_connect_unix_try` | `ipc.h:103`, `:118` | `--file-root` sandbox (AF_UNIX paths only; TCP is network, unrestricted) |
| `velo_ipc_send_frame(fd, payload, len)` | `ipc.h:171` | **FRAMED**: 4-byte LE length prefix + payload, `len ≤ VELO_IPC_FRAME_MAX` (8192) |
| `velo_ipc_recv_frame(fd, buf, cap, *out_len)` | `ipc.h:182` | **FRAMED**: reads one whole frame; 0 = clean EOF |
| `velo_ipc_close(fd)` | `ipc.h:188` | NULL/`-1`-safe |

The framing helpers (`ipc.h:41`) are pure/host-independent. The transport is
POSIX; Windows compiles to `-1`/not-supported stubs (`ipc.c:341`+).
`VELO_IPC_FRAME_MAX` is `8192` (`ipc.h:31`) — the frame ceiling; a raw-stream
read must not inherit it as a hard cap (see §3, gap G2).

### 1.3 The language socket value — `include/velo/lang/socket.h`, `src/velo/lang/native.c`, `include/velo/lang/cgsock.h`

- `struct velo_lang_socket { owner; fd; is_listener; closed; }` (`socket.h`),
  minted from a per-run pool (`velo_lang_socket_pool_t`) that closes every fd at
  teardown — the same ownership model as Files.
- VM natives: `nat_connect` (`native.c:1632`), `nat_listen` (`native.c:1698`),
  `nat_sock_send` (`native.c:1746`), and (table `native.c:3121`+) `accept` /
  `sock_recv` marked as **parking** ops (`native.c:3128`:
  *"accept/sock_recv park"*). `listen`/`connect`/`sock_send` are synchronous.
- VM opcodes `VELO_OP_SOCK_ACCEPT` / `VELO_OP_SOCK_RECV` (`vm.c:3800`): poll the
  fd (`velo_ipc_poll_in(fd, 0)`), park via `VM_OUTCOME_IO_WAIT` when not ready
  (`vm.c:3808`–`3813`), otherwise `velo_ipc_accept` / `velo_ipc_recv_frame`.
- C backend runtime glue (`cgsock.h`): `velo_cg_listen_tcp` (`:91`),
  `velo_cg_connect_tcp` (`:129`), `velo_cg_sock_accept` (`:168`),
  `velo_cg_sock_send` (`:152`), `velo_cg_sock_recv` (`:178`),
  `velo_cg_sock_close` (`:213`). *"accept/recv assume the fd is already readable
  (the emitted state machine polled + parked first)"* (`cgsock.h:14`) — so the C
  backend **also** lowers sockets and parks in its emitted state machine.
- The `socket.h` header comment still says *"bytecode-VM-only (like channels)"* —
  that is stale; `cgsock.h`'s existence proves the live C backend supports
  sockets too. Both backends must stay in parity (see the gate/emitter
  checklist in `CLAUDE.md`).

**`Socket` errors are modelled as `Socket ! IoError`** — an absent/refusing peer
or unusable bind is the *expected* half of the union (`native.c:1594`); an
oversized path or a bad port is a *fault*. This is the error contract an HTTP
layer inherits.

### 1.4 String surface for a parser (rich; parser can be written in velo)

`domain.velo` has (README §strings, `native.c` table `:3497`+): indexing `s[i]`
(1-char string, negative index), slicing `s[a:b]` (byte-offset, Python-clamped),
`s.find(sub)` → byte index or `-1`, `s.replace`, `s.startswith`/`.endswith`,
`s.strip`, `sep.join(List[str])`, `sub in s` substring test, `+` concat,
`for c in s` iteration, `len`, `ord`, `chr`, comparison, and `int(str) -> int !
ValueError` (`native.h:95`). **Notably absent: `split`** (the table has
find/join/replace/upper/lower/strip/startswith/endswith, no split). A header
parser can be written with `find` + slicing, but `split` would be an ergonomic
win — a candidate small dogfood addition (§3, gap G3), fixed at the root, not
worked around.

### 1.5 Concurrency primitives (all present)

Nurseries / `Domain` / structured spawn-and-await (`examples/tcp_echo.velo`
already spawns concurrent socket tasks under a `Domain`), futures, timers, the
work-stealing multi-core engine, `spawn … inside d`, cancellation and a
`Domain()` deadline (memory: cancel/deadline bound the work). A nursery **spawn
cap** exists (memory: "Nursery spawn cap SHIPPED, cap GROWS") — relevant to an
unbounded accept loop (§3, gap G5).

### 1.6 Reusable topology — the shell server

`src/velo/shell/shell_server.c` / `shell_client.c` is the existing "fork a
multi-core server, accept over a socket, run a command, respond over a frame"
pattern. It uses the **framed** protocol (one command = one frame), so its wire
format is *not* reusable for HTTP, but its **shape** is the template: a control
task accepts connections and dispatches. The HTTP accept loop is a close cousin
that (a) reads raw bytes not frames, and (b) spawns a task per connection
instead of serving one trusted local peer.

---

## 2. Layer split — C vs `domain.velo` vs `@extern`

Recommended split (the dogfood ethos: build in velo, drop to C only for the one
primitive the language cannot express — a raw parked socket read).

| Layer | What | Rationale |
|---|---|---|
| **C — core/lang (one slice)** | Raw-stream `sock_read(s, max) -> str ! IoError` and `sock_write(s, data) -> int ! IoError` beside the framed `sock_recv`/`sock_send`. New `velo_ipc_read`/`velo_ipc_write` (unframed, partial-return) in `ipc.c`; VM ops `VELO_OP_SOCK_READ`/`_WRITE` reusing the exact `VM_OUTCOME_IO_WAIT` park; `cgsock.h` `velo_cg_sock_read`/`_write`; `native.c` table rows. | A parked, partial-return raw read is the one thing that cannot be expressed in the language (no way to park mid-expression in velo source). Everything above it can be. |
| **`domain.velo` — stdlib module `http.velo`** | The HTTP request parser (`Request` struct: method/path/version/headers/body), the response writer (`Response` → serialized bytes), status codes, header handling (Content-Length), and the **server accept loop + per-connection handler task**. | The dogfood target. Mirrors `json` v2 (parser in velo). Every gap the parser hits (a missing `split`, a str-slice edge) is fixed at the root, per fix-don't-go-around. |
| **`@extern`** | **None.** No TLS (Nginx terminates it), no external HTTP library. | Everything sits on the existing socket surface + the one raw-I/O addition. Keeps v1 dependency-free. |

**How much is actually in velo?** The large majority — the entire parser,
writer, router and server driver. C gets one narrow, well-scoped slice
(raw-stream read/write). That ratio is the point of the exercise.

---

## 3. Foreseeable gaps (fix-don't-go-around)

Each becomes a slice or sub-slice; none is worked around in a consumer.

- **G1 — Raw-stream socket read/write (THE enabling gap).** The existing
  `sock_recv`/`sock_send` are length-prefixed frames; HTTP is a raw byte stream.
  Fix: add unframed `sock_read`/`sock_write` at the socket layer, parking on IO
  exactly as `sock_recv` does. *This is slice S1 and the whole reason the epic
  has a core component.*
- **G2 — Read buffer / size bounds.** `VELO_IPC_FRAME_MAX` (8192) is the frame
  ceiling; a raw read must return *available* bytes up to a caller-chosen `max`,
  and the HTTP layer must accumulate across reads until it sees `\r\n\r\n` and
  the full Content-Length body. Fix: `sock_read(s, max)` returns a partial
  string; `http.velo` owns the accumulation loop and a **max-request-size**
  policy (reject oversize → 413). Do not silently inherit 8192 as a request cap.
- **G3 — `str.split`.** Absent from the native table. A header parser works with
  `find` + slicing, but `split(sep)` / `splitlines()` would make it clean. Fix:
  add `split` as a small language slice (root fix), or write a velo helper in
  `http.velo` — **recommend the language addition** (broadly useful, and the
  dogfood surfaced it). Sub-slice of S2.
- **G4 — `bytes` type.** velo has no `bytes`; `str` is a length-counted byte
  buffer (`velo_cgstr` is `len` + `bytes`, binary-tolerant), so text handlers
  behind Nginx are fine for v1. A real binary-safe `bytes` type (for uploads,
  images) is **deferred**; note it as future work, not a v1 blocker.
- **G5 — Unbounded accept loop under a nursery.** A server `accept`s forever and
  spawns a handler per connection; handlers complete and free as they finish.
  Confirm the nursery spawn cap accommodates a long-lived loop where children
  churn (cap counts *live* children, which stays bounded if handlers are
  short). If the cap counts *cumulative* spawns, that is a gap to fix. Verify in
  S5; do not work around by disabling the cap.
- **G6 — Partial / slow-client reads.** A raw read returns whatever arrived; a
  request may span several reads (and a slow client may stall). The park model
  supports incremental reads; `http.velo` must loop until the request is
  complete, and should use the **timeout** read variant
  (`VELO_TASK_IO_WAIT_TIMEOUT`) so a slow-loris client cannot pin a task
  forever. Slice S1 should expose a timeout on `sock_read`.
- **G7 — Listener lifecycle on shutdown.** The accept loop must be cancellable
  (engine shutdown / `Domain` deadline). Existing cancel machinery covers a
  task parked on `accept`; confirm the listener fd is closed at teardown (the
  socket pool already closes open fds).
- **G10 — A faulting handler's blast radius (found in S5 review, gitea #134)
  — AS LANDED (#134 CF-S3, `0941c01c` / this commit).** Not a bug — the ruled
  `docs/fault-propagation-design.md` semantics (DEC-FP-1/3/4) — but for the
  one component whose job is AVAILABILITY, "one handler FAULTING cancels
  every OTHER in-flight connection" was the wrong posture: a genuine bug in
  ONE handler (an index out of range, a division by zero — never a checked
  `! IoError`, which `Handler.handle`'s signature cannot even carry, so "a
  handler that FAILS" is impossible by construction) used to cancel every
  OTHER in-flight connection under `serve`'s own Domain (DEC-FP-3) and then
  propagate as an uncatchable runtime fault all the way to whatever spawned
  `serve` (DEC-FP-1/4), ending the whole program. **Fixed by making
  `serve`'s Domain a CONTAINED one** (`docs/contained-fault-design.md`,
  DEC-CF-5): `with Domain(isolate=True) as d:`, unconditional, no opt-out.
  A handler's fault is now logged once by the runtime's terminal line, its
  own task's teardown reclaims its resources (the moved socket closed
  once), every OTHER connection is untouched, and the accept loop keeps
  running to `max_conns`. The faulting connection's own peer sees the
  connection CLOSE with no response — a fault is still uncatchable, so no
  500 can be written; the same thing a crashed worker behind nginx looks
  like, a 502 at the proxy. A handler that wants to answer a 500 uses
  fallible calls and `response_error`, the ordinary checked-error path.
  Pinned as the new behaviour: `native_http_serve_handler_fault_is_
  contained` (`tests/lang_cases/codegen/`, flipped from this gap's old
  `..._cancels_all` pin) so a future change to fault propagation or to
  `serve` cannot silently regress this without that pin telling on it.
  **REVIEW BLOCKER on `0941c01c`, FIXED in this commit**: containment
  exposed a pre-existing VM-only gap one layer down — the VM's
  `VELO_OP_SPAWN` never moved a Socket spawn ARGUMENT into the child's
  own pool the way native's `emit_native_spawn_arg` always has
  (`velo_lang_socket_pool_move`, gitea #110), so the fd stayed in the
  PARENT's (`serve`'s) pool and closed only once `serve` itself
  eventually returned. Under the OLD abort-all posture this was
  invisible (the parent died soon after any fault anyway); under
  containment, `serve` with its true default `max_conns=0` never
  returns, so a crashed connection's peer would hang in `sock_read` for
  the server's entire remaining lifetime — VM only, never native. Fixed
  by giving `VELO_OP_SPAWN` (`src/velo/lang/vm.c`) the same
  `velo_lang_socket_pool_move` call native already makes. See
  `docs/contained-fault-design.md`'s own AS LANDED addendum for the full
  argument, the two new pins, and the measured teeth.

None of these is a hard blocker; G1 is the only one that requires C.

---

## 4. Minimal viable v1 scope ("simple, behind Nginx")

Nginx in front means: **no TLS** (Nginx terminates), no HTTP/2, no compression,
no need to be robust against hostile raw clients (Nginx normalises). v1 is a
correct, small HTTP/1.1 origin server.

**v1 INCLUDES:**
- Parse a request: request line (`METHOD path HTTP/1.1`), headers until the
  blank line, optional body bounded by `Content-Length`.
- A handler surface: the accept loop calls a user `handle(req) -> Response`.
- Build a response: status line + headers (`Content-Length`, `Content-Type`) +
  body; a small set of status codes (200, 400, 404, 413, 500).
- One request per connection, respond with `Connection: close` (§DEC-5).
- One task per connection under a server `Domain`, parked on the raw read.
- POSIX only (the IO layer is POSIX; Windows deferred to a future WSAPoll
  backend, exactly like the shell server).

**v1 DEFERS (all explicitly out):** HTTP/2, TLS, `Transfer-Encoding: chunked`
(request or response), keep-alive / pipelining, WebSockets, a real `bytes`
type, content compression, and the HTTP-verb-as-task-signal "resource" model
(the old-cloud vision in `docs/backlog.md:44,595,624` — noted as the north
star, out of v1).

---

## 5. DEC list (user rules each; recommendation given)

- **DEC-HTTP-1 — Raw-stream socket I/O placement.** Add unframed
  `sock_read(s, max) -> str ! IoError` (+ a timeout form) and
  `sock_write(s, data) -> int ! IoError` at the socket layer (`ipc.c` raw
  helpers + `VELO_OP_SOCK_READ`/`_WRITE` in `vm.c` + `cgsock.h` +
  `native.c`), reusing the accept/recv park path.
  **Recommend: YES.** This is the enabling primitive; without it nothing else
  is reachable, and it is a small mirror of existing code.

- **DEC-HTTP-2 — `str` vs `bytes` for bodies.** Use `str` for v1
  (byte-counted, binary-tolerant, text handlers behind Nginx); defer a real
  `bytes` type. **Recommend: `str` for v1, `bytes` deferred.**
  (The `bytes` type landed in gitea #356; bodies over it are section 10,
  gitea #363.)

- **DEC-HTTP-3 — HTTP parser location.** Write the request parser + response
  writer in `domain.velo` (`http.velo`), not a C streaming parser like
  `json.c`. **Recommend: velo (dogfood).** The `json` v2 precedent and the
  issue's "in Velo" framing both point here; gaps get fixed at the root.

- **DEC-HTTP-4 — Handler / routing surface.** v1 = a single
  `handle(req: Request) -> Response` the accept loop calls; a
  method+path routing table is a thin velo layer, optional/deferred. The
  backlog's HTTP-verb-signal "resource" model is the north star, out of v1.
  **Recommend: single handler in v1; routing as an optional S6.**
  **S6 SHIPPED (gitea #194, §6 item 10 below).**

- **DEC-HTTP-5 — HTTP version + connection semantics.** Parse HTTP/1.1, respond
  `Connection: close`, one request per connection. Keep-alive/pipelining
  deferred. **Recommend: close-per-request in v1.** **SUPERSEDED (gitea
  #195, §7 item 8 above):** keep-alive/pipelining shipped —
  `parse_request` now also accepts `HTTP/1.0`, and the CONNECTION-SEMANTICS
  half of this DEC is replaced outright by DEC-195-1 through DEC-195-4 in
  `docs/http-module-notes.md`'s KEEP-ALIVE section. The
  PARSER half (HTTP/1.1 request-line grammar, headers, `Content-Length`
  body) is untouched by this supersession.

- **DEC-HTTP-6 — Concurrency model.** One task per connection, spawned
  `inside` a server `Domain`; accept loop → spawn handler → park on read →
  respond → close. **Recommend: YES** (the runtime's flagship shape; already
  demonstrated by `tcp_echo.velo`). Verify the spawn cap counts live children
  (G5).

- **DEC-HTTP-7 — Both backends or VM-only.** `http.velo` must lower natively
  (C backend) as well as run on the VM, since the socket surface already lowers
  via `cgsock.h`. **Recommend: both backends**, with the gate/emitter parity
  checklist and a codegen-parity pin. (If native lowering of the accept-loop
  proves heavy, VM-first with native as a fast-follow is an acceptable
  fallback — but the socket ops already lower, so this should be reachable.)

- **DEC-HTTP-8 — `str.split`.** Add `split(sep)` (and maybe `splitlines`) to the
  language as a small slice, rather than a velo-local helper.
  **Recommend: add to the language** (broadly useful; the dogfood surfaced it).

- **DEC-HTTP-9 — Request-size / slow-client bounds.** Enforce a max header size
  and max Content-Length (reject → 413), and use a timeout read so a slow
  client cannot pin a task. **Recommend: YES**, backstop values even behind
  Nginx.

- **DEC-HTTP-10 — Module home + shipping.** Ship as
  `src/velo/lang/stdlib/http.velo`, imported `import http`, public API
  docstring'd (the `api_documented` gate). **Recommend: stdlib module.**

- **DEC-HTTP-11 — Pin/teeth strategy.** A system-test row that starts a velo
  HTTP server (an `examples/*.velo`), connects a client, and asserts the
  response; plus codegen-parity for the parser and a unit for raw
  `sock_read`/`sock_write`. **Recommend: as in §7.**

---

## 6. Slice ladder

Ordered; the first slice is the one TCP-adjacent gap that must close first (G1),
not "build TCP" (which is done).

1. **S1 — Raw-stream socket read/write (C + both backends). SHIPPED
   2026-09-11.** `sock_read(s, max) -> str ! IoError` and `sock_write(s,
   data) -> int ! IoError`; unframed `velo_ipc_read`/`_write` in `ipc.c`
   beside the framed helpers (Windows stubs mirrored); `VELO_OP_SOCK_READ`
   parks via `VM_OUTCOME_IO_WAIT` exactly like `SOCK_RECV`/`SOCK_ACCEPT`
   (`sock_write` was then synchronous; since gitea #1972 every write parks
   through `VELO_OP_SOCK_WRITE`); `cgsock.h`'s
   `velo_cg_sock_read_raw`/`_write_raw` + the per-program
   `velo_cgsock_read_eu`/`_write_eu` wrappers (codegen.c, alongside the
   `open`/`connect`/`listen`/`int`/`float` builtin error-union family —
   two new members, `EU_FAM_SOCK_READ`/`_WRITE`); the emitted C backend's
   `emit_async_socket_read_park` (codegen_async_park.c) — a new function
   alongside `emit_async_socket_park`, since sock_read is the FIRST
   construct in the language that both parks and returns a checked `!`
   union in one op. **Departs from `accept`/`sock_recv`/`sock_send`'s
   fault-only contract on purpose**: a genuine read/write failure is the
   EXPECTED half of the union (matched like `connect`/`listen`'s), because
   these two exist to talk to an untrusted raw peer (docs/lang/
   error-model.md's new section has the full argument); a bad `max` (<= 0)
   and a Socket you closed yourself still FAULT, matching `sock_send`'s own
   argument-validity posture. **Pin:** five `tests/lang_cases/codegen/`
   cases (`raw_socket_get_prefix_round_trip`,
   `raw_socket_partial_read_loop`, `raw_socket_clean_eof`,
   `raw_socket_write_after_peer_close_ioerror`,
   `raw_socket_closed_arg_faults_native`) + `examples/raw_socket.velo`
   (wired into the codegen-parity list); native==VM parity and an ASan
   parity run over all of them. Teeth (via `tools/teeth_run.sh`, caged):
   (1) routing `sock_read` back through the framed `velo_ipc_recv_frame`
   makes the `raw_socket_get_prefix_round_trip` case fail (the `"GET "`
   prefix is misread as a huge frame length) — RED as predicted; (2)
   neutering the park (reporting not-ready as an immediate fault instead
   of `VM_OUTCOME_IO_WAIT`) makes every round-trip case fail — RED as
   predicted. **A REAL, pre-existing compiler gap found and fixed on the
   way** (fix-don't-go-around): a `match` catch-all capture (`case v:`) of
   the same bare name at two DIFFERENT real types, reused across separate
   `match` statements in one ASYNC task, compiled to ONE mistyped C local
   (`codegen_types.c`'s `rebind_probe_visit`/`local_decl_represents` — a match
   capture went UNTYPED into the rebind-collision check and two captures
   always "represented" each other regardless of real type, a known,
   documented, deliberately-deferred gap). Unreachable before the socket
   family carried more than one builtin error-union OK type in one task;
   `sock_read` (`str ! IoError`) beside `sock_write` (`int ! IoError`) is
   exactly that shape and hit it immediately. Fixed at the root: a capture
   is now typed from the checker's own stamp on it (the same source
   `native_local_type`'s existing fallback path already read), so a real
   collision correctly DECLINES (safe) instead of silently mis-lowering.
   **S1b — a timeout variant on `sock_read` — NOT built, and not merely
   deferred as a knob**: `VELO_TASK_IO_WAIT_TIMEOUT`/`velo_io_wait_timeout`
   exist at the RUNTIME layer (`io.h`/`io.c`) but have ZERO wiring in
   EITHER language backend today — no VM opcode and no C-backend emitter
   arm parks on an fd WITH a deadline anywhere in the tree (the only
   existing timed park, `velo_task_receive_timeout`, is a MAILBOX
   primitive, a different wait entirely). A timeout `sock_read` would
   therefore need a genuinely new opcode/emitter pair on both sides, not a
   mirror of anything that exists — exactly the "needs new emitter
   machinery" case S1's own scope note carves out. Left for a follow-up
   slice; G6/G9's slow-client bound is still open until it lands.
   *Weight: moderate, as estimated — a mirror of the accept/sock_recv park
   shape for the read half, a mirror of the connect/listen eu-wrapper
   shape for the checked-error half, and one real pre-existing bug found
   and fixed along the way.*

   **S1b AS LANDED (gitea #193, 2026-09-19) — closes G6/G9.** Surface:
   `sock_read(s, max, timeout=<duration>) -> str ! IoError`, a KEYWORD
   argument (naming.md R52) — `timeout` was already a hard reserved word
   (the `select … timeout <dur>:` arm), so `sock_read(s, n, timeout=200)`
   needed `parse_call_arg` widened to accept that one token immediately
   followed by `=` as a kwarg name, rather than the R14/R50 "never reserve
   it" pattern (`timeout` predates this slice). `sock_write` never takes
   it — it is synchronous (S1's own posture, unchanged) and has nothing to
   park a deadline on. On expiry: the SAME `IoError{path: "", code}` shape
   a peer/fd failure returns, with a NEW reserved code,
   `VELO_ERROR_SOCKET_READ_TIMEOUT` (types.h, Sockets category, 1504) —
   the EXPECTED half of the union, never a fault (DEC-193-2: a slow client
   is an ordinary event a server handles). Both backends store an
   ABSOLUTE deadline (armed once, re-checked by wall clock on every
   re-entry — the VM's `vm_state_t.io_deadline_ns`, the C backend's
   `velo__t->velo__read_deadline`, gated on a NEW per-task predicate
   `task_has_timed_sock_read` since — unlike `select`'s own timeout field
   — this park needs neither a nursery nor a mailbox and is exactly as
   legal in a plain CHILD as in an owner), the same idiom
   `VELO_OP_SELECT_ARM`/`_WAIT` and `with Domain(<ms>)` already use for
   their own deadlines — never a read of `velo_task_timed_out` (the VM has
   no task-header access at that point in its dispatch loop; the runtime
   primitive itself, `velo__io_wait_timeout`, needed ZERO changes — it
   already existed, fully wired, with nothing calling it). RUNTIME: no
   changes were needed at all — `velo_task_apply_signal`'s TERMINATE path
   already cancels both the io waiter and the timer unconditionally
   (CLAUDE.md's Termination Cleanup Invariant), so `d.cancel()` on a task
   parked in a timed `sock_read` was already correct by construction, and
   a pin proves it (below). `http.read_request`/`_handle_conn` gained a
   `read_timeout` parameter (default `default_read_timeout_ms`, 30s) built
   directly on this, answering a slow client with a `408`; `http.serve`/
   `serve_ready` gained the SAME parameter (a real, ordinary default) —
   but a FENCE-LIFT measurement found the identical arity wall #241's own
   `Chan[int]` finding named, for a PLAIN SCALAR default this time: a
   spawn's native lowering needs every parameter of its callee present in
   the call's own AST regardless of any default, so every existing
   `spawn serve(...)`/`spawn serve_ready(...)`/`spawn read_request(...)`
   site in this tree needed the extra argument named explicitly (11 call
   sites; `read_request`'s one caller makes 12) — the SAME finding, just
   one #241 had not yet generalised past a constructor-valued default.
   `read_request_tls` did NOT gain a timeout in this slice: `read_tls`'s
   park (`VELO_NAT_PARK_TLS_READ`) waits on a DIRECTION the record layer
   itself decides at each step (WANT_READ/WANT_WRITE), not on fd
   readability, so a deadline there needed this slice's whole shape built a
   second time over a materially different wait primitive — real, scoped
   follow-up work, not a gap in this one (`docs/http-module-notes.md`
   carries the argument). **gitea #253/#330 (below, §7 item 11)
   closed this follow-up**: `read_tls`/`write_tls` now carry their own
   `timeout=` deadline (ONE absolute deadline bounding whichever direction a
   given re-entry's step actually waits on), and `read_request_tls`/
   `write_response_tls` gained `read_timeout`/`write_timeout` on top of it,
   the identical parameters `read_request`/`write_response` already carry.
   Pins (gitea #193's own, still accurate for the PLAIN-SOCKET path this
   paragraph was written about): `tests/lang_cases/codegen/`'s
   `native_sock_read_timeout_completes_before_deadline` (before the
   deadline: the data), `_fires_bounded` (after: the timeout value,
   bounded by ORDER — a `select` race against a 50ms marker, not a clock
   read: `debug.uptime_ns()` turned out to need `velo_init`, which
   native's generated `main` never calls, a pre-existing, unrelated gap
   this slice found and reports rather than fixes),
   `_isolate_siblings_unaffected` (a timed read inside `isolate=True`
   returns normally; an unrelated sibling connection is untouched),
   `_cancel_not_timeout` (`d.cancel()` well before the read's own long
   deadline: cancelled, not timed out, no leaked timer/io waiter — the
   ASan tier runs this one too), and `native_http_serve_slow_client_408_
   then_healthy` (the consumer, end to end: a slow client gets its 408,
   a second healthy connection still gets served, `max_conns` ends the
   loop). `error_sock_read_timeout_requires_duration`/`error_sock_write_
   rejects_timeout_keyword` (typecheck.velo) pin the checker refusal.
   G6/G9's READ half is CLOSED; the WRITE half remained open until #306
   below.

   **S1b's WRITE HALF, gitea #306, SHIPPED 2026-09-27 -- closes G6/G9's
   remaining direction.** `read_timeout` bounded a slow client that never
   SENDS; nothing bounded a client that stops READING its response, and
   `sock_write`'s plain 2-argument form had never parked at all (S1's own
   "write-readiness parking is not needed for v1"), so a full receive
   window on the peer's end filled the kernel send buffer and the
   underlying blocking `write(2)` blocked the calling OS THREAD, not just
   the task. Surface: `sock_write(s, data, timeout=<duration>) -> int !
   IoError` (naming.md R58), the SAME keyword on the SAME parse_call_arg/
   checker mechanism S1b's read half already built -- only the plain
   2-argument form is unaffected (unchanged CALL_NATIVE row); the timed,
   3-argument form is a NEW dedicated opcode on both backends (VM
   `VELO_OP_SOCK_WRITE`; C backend `emit_async_socket_write_park_into`),
   since write must send EVERY byte before reporting success (unlike a
   single partial-return `sock_read` attempt), so it polls writability
   and writes one chunk at a time across however many re-entries it
   takes, bounded by ONE deadline for the whole call
   (`vm_state_t.io_write_deadline_ns` / `io_write_off`; the C backend's
   `velo__write_deadline` / `velo__write_off` struct members, gated on a
   new `task_has_timed_sock_write` predicate). New runtime primitives:
   `velo_ipc_poll_out` (the `POLLOUT` twin of `velo_ipc_poll_in`) and
   `velo_ipc_write_once` (a SINGLE, partial-return write, the write twin
   of `velo_ipc_read` -- contrast the existing `velo_ipc_write`, which
   loops internally and cannot be interrupted to re-check a deadline
   mid-loop). On expiry: the SAME `IoError{path: "", code}` shape a
   peer/fd failure returns, with the new reserved code
   `VELO_ERROR_SOCKET_WRITE_TIMEOUT` (types.h, 1505) -- the EXPECTED half
   of the union, never a fault, mirroring `VELO_ERROR_SOCKET_READ_
   TIMEOUT`'s posture exactly. HTTP CONSUMERS: `write_response`/
   `_write_response_conn`/`write_chunk`/`write_chunk_end`/`write_
   response_chunked` each gain a `write_timeout` parameter (default
   `default_write_timeout_ms`, 30s) and re-raise a real failure/timeout
   unchanged (same `IoError` type, so no HttpError conversion is needed
   the way `read_request` needs for `HttpError`); `_handle_conn`/`_serve_
   loop`/`serve`/`serve_ready` thread it through exactly as `read_
   timeout` already does. NO arity-wall fence-lift this time: gitea #251
   (landed between #193 and this slice) fixed a spawn's native lowering
   to fill an omitted trailing default the same way a plain call already
   does, so `write_timeout` is a SECOND new trailing defaulted parameter
   on `_handle_conn`/`_serve_loop`/`serve`/`serve_ready` that needed ZERO
   existing `spawn`/sync-call site in this tree updated -- every one that
   already omits `read_timeout` also omits `write_timeout` with no
   change. TLS: `write_tls` does NOT gain a timeout in this slice, for
   the identical reason `read_tls` did not in S1b's read half -- its park
   waits on a direction the record layer decides at each step, not on fd
   writability, so a deadline there needs this whole shape built again
   over a materially different primitive; real, scoped follow-up work.
   Pins: `tests/lang_cases/codegen/`'s `native_sock_write_timeout_
   completes_before_deadline`/`_fires_bounded`/`_isolate_siblings_
   unaffected`/`_cancel_not_timeout` (the write twins of S1b's own read
   pins) and `native_http_serve_slow_write_client_closed_then_healthy`
   (the consumer, end to end: a raw client that requests an oversized
   response and never reads it gets its connection closed after
   `write_timeout`, a second healthy connection is served meanwhile).
   `error_sock_write_timeout_requires_duration` (typecheck.velo) pins the
   checker refusal, sharing the arm `error_sock_read_timeout_requires_
   duration` already exercises. G6/G9 are now CLOSED in both directions.

2. **S2 — `str.split` (+ `splitlines`) [DEC-HTTP-8]. SHIPPED 2026-09-11.**
   `s.split(sep) -> List[str]` (Python semantics: consecutive/leading/
   trailing separators yield empty elements, `"".split(",")` is `[""]`)
   and `s.splitlines() -> List[str]` (splits on `\n`/`\r\n`/a lone `\r`,
   no trailing empty element after a final newline). Neither has a
   native-table row — like `chars()`/`join()`, the RET kinds cannot spell
   `List[str]`, so both are dedicated opcodes (`VELO_OP_SPLIT`/
   `VELO_OP_SPLITLINES`) with a checker-side free-form rewrite, mirroring
   `chars()`'s method-splice pattern exactly. **The `sep == ""` edge,
   decided:** unlike `find`'s empty-substring edge (which Python — and
   this native — treat as a defined position, 0), an empty split
   separator has no sensible defined answer, so it is a **bad-argument-
   VALUE fault**, the same posture `sock_read`'s bad `max` takes (DEC-
   HTTP-1/S1) — never a checked `! ValueError` union. A **literal** `""`
   is caught at compile time (the checker can see it, the same
   literal-vs-dynamic split the tensor slice step's zero-literal check
   already uses); a **dynamic** (non-literal) one that turns out empty at
   runtime faults identically on both backends (`velo_lang_build_split_n`'s
   `bad_sep` output in the VM, `velo_cg_split`'s `velo__err` latch in the
   C backend — one shared byte-for-byte algorithm, two call sites).
   `splitlines` takes no argument and is never fallible. **Pin:** five
   `tests/lang_cases/codegen/` `assert_codegen` cases
   (`native_split_basic`, `native_split_dynamic_empty_sep_faults`,
   `native_splitlines_basic`, `native_split_in_struct_method`,
   `native_split_in_domain` — the last two cover the block-context
   checklist: a struct method body and a `with Domain()` body) plus five
   `tests/lang_cases/typecheck.velo` cases pinning the checker-only
   edges (`split_ok`, `error_split_free`, `error_splitlines_free`,
   `error_split_empty_literal_sep`, `error_split_sep_wrong_type`).
   `tools/parity.sh`/`tools/parity-asan.sh` both clean over the same
   edges. Teeth (`tools/teeth_run.sh -d`, a hand-prepared copy since
   split has no HEAD state to revert to): dropping the trailing
   `velo_cglist_i64_append` in `velo_cg_split` (an off-by-one that drops
   the split's last piece) turned exactly the three cases that exercise
   `split()`'s content red (`native_split_basic`,
   `native_split_in_struct_method`, `native_split_in_domain`) and left
   `native_splitlines_basic` (a separate function) and the fault case
   green — RED as predicted, and precisely scoped to the neutered
   function. Naming: `docs/lang/naming.md` R32. *Weight: small, as
   estimated.*

3. **S3 — `http.velo` request parser. SHIPPED 2026-09-12.**
   `src/velo/lang/stdlib/http.velo`: `Header{name, value}` (name
   lowercased), `Request{method, path, version, headers: List[Header],
   body}`, `error struct HttpError{msg, status}`, `parse_request(raw: str)
   -> Request ! HttpError`, `read_request(s: Socket) -> Request !
   HttpError` (the accumulation loop over `sock_read`), and
   `header_get(req, name) -> str` (case-insensitive, `""` if absent).
   **Representation decided (DEC-HTTP-2/3/10 as given):** `List[Header]`,
   not `Dict[str, str]` — the same call `json.velo`'s `JObj.entries` made,
   for the same reason: HTTP allows repeated header names a `Dict` would
   collapse, and a `List` preserves wire order. Both the checker and the
   native lowering handle `List[Header]` exactly as well as
   `Dict[str, str]` (an ordinary struct element, none of `json`'s sum/
   protocol boundary machinery needed), so the tie goes to the
   representation that cannot lose data.
   **The `HttpError.status == 0` sentinel** doubles as a real HTTP status
   (400/413) and, only at that reserved value, "not a complete request
   yet" — the one signal `read_request`'s loop needs to tell "keep
   reading" apart from "give up and propagate", costing nothing to
   reserve since `0` is not a valid HTTP status (see naming.md R33 and the
   module's own docstring for the full argument). `max_header_bytes`
   (8192) / `max_body_bytes` (1MiB) are policy constants, checked inside
   `parse_request` itself (the one source of truth) rather than
   duplicated in the accumulation loop.
   **Pin:** eight `tests/lang_cases/codegen/` cases over hand-written
   raw request strings (well-formed GET with two headers; POST with a
   Content-Length body — content-checked, not just length-checked, per
   the teeth finding below; missing version; wrong version; header
   without `:`; bad/negative Content-Length; incomplete body (both "no
   blank line yet" and "body short") and oversize header block), each
   BOTH `assert_codegen_loaded_pure` (native==VM parity, since http is a
   pure-velo module needing the real loader, unlike `assert_codegen`'s
   direct-parse harness which resolves no import at all) AND
   `assert_case_vm_int` against an absolute, hand-computed value — the
   parity check alone cannot catch a bug in the SHARED velo source both
   backends compile from the same AST, only the absolute pin can (see the
   teeth finding). A ninth case, the loopback round trip (a client task
   `sock_write`s a raw request in two chunks split mid-header, a server
   task `read_request`s it over a real TCP loopback socket under a nested
   `Domain`), is **VM-only** (`assert_case_vm_int`, no `assert_codegen_*`)
   — see the boundary-crossing finding below (gitea #107 closed the
   RESULT half of that finding; this case stays VM-only because it
   spawns `read_request` with the Socket as a spawn ARGUMENT, the
   separate, still-open restriction the finding's "what stays open" note
   describes). `examples/http_parse.velo`
   emits native C and is wired into the codegen-parity + system-test
   sweep; it uses `parse_request` only (not `read_request`), for the same
   reason. `tools/parity.sh`/`tools/parity-asan.sh` both clean over probe
   programs covering every edge above, including the loopback shape.
   **Two compiler findings, both filed rather than fixed at the root, and
   both now recorded in `docs/lang/naming.md` R33 and `http.velo`'s own
   module docstring:**
   1. **A native park-loop cannot `return` from inside it**
      (`native_park_loop_ok`'s `!node_has_return(body)`, codegen_gate_park.c) —
      hit immediately by `read_request`'s "loop until a parked read
      completes, then answer" shape. Not a blocker: rewritten as a
      mutable-accumulator loop (`done`/`result`, `return` AFTER the loop)
      — a free, equally idiomatic rewrite (`fail` is unaffected, so every
      error path is untouched), not a workaround with a cost.

      **AS LANDED (gitea #108):** the blanket refusal is gone.
      `native_park_loop_ok`'s body gate (`domain_branch_ok`/
      `async_branch_ok`) and the async walker (`emit_async_branch`)
      already admitted and correctly lowered a statement-level `return`
      inside an async body everywhere else — including, for a
      Domain-owned loop, joining every open Domain before the exit jump,
      the same escape edge a `break`/`continue` crossing a Domain
      boundary already takes. The gate's own `node_has_return` check was
      the only thing left declining the shape; removing it needed no
      emitter change (confirmed by lifting the fence in a throwaway copy
      and emitting, per CLAUDE.md's gate-widening discipline, before
      writing any code). `read_request`/`read_request_tls` are now
      written in the natural early-return form this finding used to rule
      out; the mutable-accumulator rewrite is history. A `coop` loop's
      own, different, tick-budget goto machine has no exit edge for a
      `return` yet and still declines, now by a named rule
      (`--why-not-native` prints `` `return` inside a `coop` loop is not
      yet supported natively (gitea #108) ``) instead of falling into the
      generic funnel.
   2. **CLOSED (gitea #107).** A fallible task whose OK half is a plain
      struct (not a scalar/str) could not cross a spawn/await OR
      sync-call-to-async boundary to a caller at all, confirmed by a
      throwaway-copy gate-lift probe (CLAUDE.md's gate-widening discipline:
      lifting finding 1's gate alone surfaced this SECOND, deeper one right
      behind it) — `eu_cname_buf`'s crossing ok-half whitelist (codegen.c)
      was int/float/bool/str only, both at the spawn site
      (`native_spawn_ok`, codegen_gate_spawn.c) and the sync-call-to-async site
      (`call_to_async_ok`, codegen_classify.c). Widened to admit a boundary-copyable
      struct too, keyed on the SAME predicate (`struct_decl_crosses_
      boundary_ok`) a plain (non-fallible) struct spawn result already
      used — one shared struct-dup path, not a second copy of it. The
      fence-lift also found and fixed two genuinely pre-existing gaps this
      widening was the first thing to reach, neither struct-specific: a
      `return f() !` inside a non-main ASYNC task literally `return`ed the
      union instead of storing it + `goto velo__terminate` (the RETURN/
      TRYPROP arm never checked `in_native_main_task`, unlike every sibling
      arm), and a sync-call-to-async root wrapped in a TRYPROP (`r: T = f()
      !`) was invisible to the task-top statement walk's implicit-owner
      classification (both call sites inlined `call_to_async_ok(cg, mod,
      st->b)` directly, which requires a bare CALL and so never saw a
      TRYPROP-wrapped one) — closed by one shared predicate
      (`stmt_is_async_call_root`) and new emitter machinery (a hidden
      persisted union temp, since the await straddles a park the sync
      TRYPROP hoist's plain stack temp cannot survive). See the
      `native_fallible_struct_*` codegen-parity cases (`tests/lang_cases/
      codegen.velo`) for the positive pin over both crossing mechanisms,
      both ok/err halves, a struct with a `List` field AND a nested struct
      field (mutated on the receiving side to prove the crossing is a
      COPY), a non-parking child, and a `select` capture.
      `json.velo`'s own module docstring records a DIFFERENT, still-open
      instance of this class for `parse -> Json ! JsonError` — a bare SUM
      ok-half, an axis (CT_SUM/CT_PROTOCOL) this widening did not touch.
      **What stays open, and is NOT what #107 was about**: `read_request`'s
      `s: Socket` PARAMETER still cannot cross a spawn (or a
      sync-call-to-async) at all, regardless of return type —
      `native_spawn_ok`/`call_to_async_ok`'s ARG fence excludes every
      Socket/File handle unconditionally (a double-close hazard, not a
      divergence one), untouched by this widening. **Practical effect on
      S5** (the future accept-loop server driver): a connection-handler
      task still must call `read_request` from WITHIN its own body (never
      spawn it elsewhere and hand it the socket) — but, since #107, MAY
      freely return the `Request` out of that task, or cross it through a
      spawn/sync-call-to-async boundary from a task that already holds it
      some other way.
      **CLOSED, gitea #110** (this "what stays open" note is kept for the
      historical record of what #107 did and did not cover): a Socket/File
      spawn argument now crosses by being MOVED into the child (the shared
      checker's move rule + the C backend's pool-slot transfer,
      `velo_lang_socket_pool_move`/`velo_lang_file_pool_move`), so a
      connection-handler task MAY now be spawned directly with the accepted
      socket (`spawn handle(conn) inside d`) — the G5/S5 prerequisite this
      whole paragraph was naming. `native_http_read_request_loopback` is
      PROMOTED off its VM-only pin as a direct consequence (both the #107
      result-crossing gap and this #110 argument-crossing gap are closed for
      that exact case). `call_to_async_ok`'s argument fence is unchanged by
      #110 — see docs/lang/README.md's "moving a handle into a spawned task"
      section for why that form stays excluded.
   **Teeth** (`tools/teeth_run.sh -d` against a hand-prepared scratch
   copy, a new-file slice routed through `-d` exactly as S2's was):
   planting an off-by-one in the body slice (`body_start: int = sep_idx +
   3` instead of `+ 4`) turned exactly two cases red —
   `native_http_parse_post_content_length_body` (`Expected 111114 Was
   111104`, the body-content sub-score alone missing) and the loopback
   case (`Expected 1 Was 0`) — while every other case (including
   `native_http_parse_get_two_headers`, which never reads a body) stayed
   green. **A genuine test-design finding on the way**: this case's FIRST
   checksum draft was LENGTH-only (`len(req.body) * 10 + ...`), which the
   very same off-by-one plant did NOT catch — a same-length,
   content-shifted body slice (`"\nhell"` instead of `"hello"`, still 5
   bytes) is invisible to a length check. Rewritten to check exact
   header/body CONTENT before the teeth-check was considered done; the
   length-only version would have shipped with a case that looked like
   coverage and caught nothing. RED as predicted, precisely scoped to the
   neutered slice. *Weight: medium, as estimated — the dogfood core, with
   two real compiler-gap findings on the way, mirroring S1's own "a real
   pre-existing gap found and fixed/filed along the way" shape.*

4. **S4 — `http.velo` response writer + status codes. SHIPPED 2026-09-12.**
   `Response{status, reason, headers: List[Header], body}` (`Header` reused
   verbatim from S3, same lowercased-name convention); `reason_phrase(status)`
   for the v1 set (200/201/204/400/404/405/413/500/501, generic
   "Unknown Status" for any other in-range value, never a fault);
   `response(status, body)` (`Content-Type: text/plain; charset=utf-8`),
   `response_json(status, body)` (`application/json`), `response_error
   (status)` (a short plain-text body naming the status);
   `response_set_header(mut r, name, value)` (replace-by-lowercased-name-
   or-append, order preserved); `serialize_response(r) -> str` (the exact
   wire bytes, ALWAYS appending its own `Content-Length`/`Connection: close`
   after dropping any caller-set entry of either — DEC-HTTP-5, replaced
   never duplicated); `write_response(s: Socket, r: Response) -> int !
   IoError` (the `sock_write` pairing of `read_request`).
   **A free-task API, not struct methods** — mirrors this module's own
   existing `header_get`/`parse_request` shape (`json.velo`'s `JsonWriter`
   already proves a `mut self` method lowers natively in this exact shape,
   so the choice is consistency with http.velo's OWN surface, not a
   lowering limitation; see naming.md R34).
   **Status-range bound (DEC-HTTP-9):** a status outside 100-599 is a
   programming error and FAULTS (json.velo's `_fault_wrong_kind` posture),
   checked at both `reason_phrase` and `serialize_response` so a hand-built
   `Response` cannot skip it.
   **Pin:** eight `tests/lang_cases/codegen/` cases, each
   `assert_codegen_loaded_pure` (native==VM parity) + `assert_case_vm_int`
   (the absolute pin http's shared-AST class of bug needs — same reasoning
   as S3's) — a 200 with a body and a custom header, a 204 with an empty
   body, `response_error(404)`, a caller-set Content-Length REPLACED not
   duplicated, `response_set_header` replace-vs-append (order preserved,
   no duplicate), an unknown-but-in-range status's generic reason phrase,
   an out-of-range status's FAULT (built by hand with a non-empty `reason`
   so the fault proves `serialize_response`'s OWN check, not merely the one
   `reason_phrase` already inherits), and a real loopback-socket round trip
   (`native_http_response_write_loopback`) — **no VM-only carve-out
   needed**: `write_response`'s OK half is a plain `int`, so unlike S3's
   `read_request` loopback this crosses the spawn/await boundary with NO
   restriction at all, the first http.velo shape in this epic to do so.
   Every exact-bytes case compares `serialize_response`'s output against a
   hand-written `want` string INSIDE the .velo case itself (`got == want`,
   returning 1/0) — the strongest available form of an exact-bytes pin,
   needing no new C-side string helper. `examples/http_response.velo`
   emits native C and is wired into the system-test sweep.
   **Teeth** (`tools/teeth_run.sh -d` against a hand-prepared scratch copy,
   the same new-file routing S2/S3 used): planting an off-by-one in
   `serialize_response`'s own `Content-Length` (`len(r.body) + 1`) turned
   exactly 7 of the 8 new cases red (`Expected 1 Was 0`) — every one that
   reaches the Content-Length line — while
   `native_http_response_status_out_of_range_faults` (which faults before
   ever reaching it) stayed green, precisely scoped to the neutered line.
   **No compiler gap was hit or filed by this slice** — a deliberate
   contrast with S3's two findings, recorded because it answers the
   question S3's own filed gap raises about this module's other half.
   *Weight: small, as estimated.*

   **Review pass, resolved in the same commit (velo-reviewer, two
   Should-fixes + a nit):** (1) `serialize_response`'s Content-Length/
   Connection drop check compared a header's stored `name` against
   lowercase literals WITHOUT lowercasing `name` first, so a HAND-BUILT
   `Response` with a mixed-case `Content-Length`/`Connection` header
   emitted a DUPLICATE alongside the one the function adds itself —
   contradicting the module's own "a `Response` built by hand still
   serializes correctly" claim. Fixed by lowercasing once into a local
   before comparing, in both the drop check AND `response_set_header`'s
   own replace scan (the same bug, one level up: a hand-built mixed-case
   entry already IN `r.headers` would not have been found and replaced
   either). Pinned by `native_http_response_mixed_case_headers_replaced`.
   (2) NO CRLF/header-injection guard: `response_set_header(r, "X-Evil",
   "abc\r\nX-Injected: yes")` rendered as two header lines — response
   splitting. Fixed in the module's own DEC-HTTP-9 posture (a programming
   error faults, never a silent pass-through): `_check_header_safe`
   (called from BOTH `response_set_header` and `serialize_response`, so a
   hand-built `Header` is covered too) FAULTS on a `\r`/`\n` in either the
   name or the value, or a `:`/whitespace in the name — printing a message
   naming the header first, since the language's runtime fault itself
   carries no message. Pinned by
   `native_http_response_header_value_crlf_faults` and
   `native_http_response_header_name_crlf_faults` (same posture as the
   status-range fault case, no `assert_case_vm_int`). Teeth: neutering
   `_check_header_safe` to a no-op turned both new fault cases red (both
   ran to completion and returned 0 instead of faulting) while every
   other S4 case stayed green. (3) Nit: `reason_phrase(413)` now answers
   RFC 9110's "Content Too Large" (the phrase RFC 9110 renamed from RFC
   7231's "Payload Too Large") rather than mixing an RFC 9110 claim with
   an RFC 7231 phrase.

5. **S5 — `http.velo` server driver. SHIPPED 2026-09-12.** `serve(port: int,
   h: Handler, max_conns: int = 0) -> int ! IoError`: one long-lived `Domain`
   wrapping a `while` accept loop (`native_socket_move_accept_loop`'s pinned
   shape, gitea #110), spawning one private `_handle_conn(c, h) inside d`
   per connection; `_handle_conn` accumulates + parses a request off `c`
   inline (never delegating to `read_request`, which would hand `c` away
   for good either way it could cross — see `_handle_conn`'s own docstring),
   calls `h.handle(req)` on a real parse, answers `response_error(status)`
   on a real parse failure, `write_response`s, and always `close`s `c`.
   `max_conns == 0` (the default) runs forever; `max_conns > 0` stops after
   that many, at which point the listener is `close`d (G7) and `serve`
   returns the count — and does not return AT ALL until every spawned
   handler has joined (the `Domain`'s own rule), so a slow-loris client
   (G6/G9, no timeout yet — S1b's own carried-over gap) delays `serve`'s
   OWN return, never just the accept loop.
   **THE HANDLER-SHAPE DECISION (DEC-HTTP-4 as given, but not literally a
   function value):** `Handler` is a `protocol` with one method,
   `handle(self, req: Request) -> Response` — DEC-HTTP-4's own spelling,
   dispatched through a struct rather than held in a bare function slot.
   A raw `(Request) -> Response` VALUE cannot cross the per-connection
   `spawn` natively at all: `native_expr_ok`'s func-call arm admits calling
   a func value with only ONE `int` argument (backlog #76 residue, exactly
   the gap this doc's own task description named up front), and
   `native_spawn_ok`'s argument fence has no `CT_FUNC` disjunct. A protocol
   value already has a proven native crossing
   (`velo_cgproto_copy`/`cgproto_type_crosses_boundary_ok`, pinned by
   `protocol_spawn_arg_deep_copy`), so `Handler` is admitted with NO new
   emitter machinery — the whole reason this shape was chosen over
   inventing a `CT_FUNC` crossing. It also answers
   `docs/classifier-app-design.md`'s "what #55's S5 must look like" ask for
   handler state: state lives in the fields of whichever struct implements
   `Handler`, riding along as an ordinary part of the boundary-copyable
   protocol value each connection's spawn already copies.
   **DOES NOT MATCH the classifier dream's own spelling, and that is
   intentional, not a gap**: `examples/classifier_serve.velo`'s listing
   does not call this module's `serve` at all — it defines its OWN
   `task serve(m: Classifier, port, cert, key) -> int ! TlsError` and
   `task handle(ctx: TlsContext, s: Socket, m: Classifier) -> int` directly,
   against this module's primitives (`listen`/`accept`/the eventual TLS
   read/write pair/`response_json`/`response_error`), because (1) it needs
   TLS, which is S7/G16-G18, unbuilt, and (2) a single typed state
   parameter (`m: Classifier`) is simpler to bind directly as ITS OWN
   spawn argument than to wrap in a `Handler`-implementing struct. Both
   patterns are meant to coexist: `serve`/`Handler` for a fixed handler
   with no bespoke transport needs, a hand-written accept loop (this
   module's own primitives, `native_socket_move_accept_loop`'s shape) for
   everything else — see `docs/http-module-notes.md` for the
   argument recorded once, and naming.md's R41 for the naming-policy
   framing of the same decision.
   **G5, CONFIRMED NOT A GAP**: `velo_nursery_forget_child`
   (`src/velo/core/nursery.c`) swap-removes a completed child's slot and
   decrements `child_count` the moment it reports done, so the nursery's
   live-child bookkeeping stays bounded by PEAK CONCURRENCY, not
   cumulative connections served — verified directly with 200 sequential
   connections against `serve(port, h, 200)` on both backends (no
   growth-related failure; the backing array's allocated capacity is a
   one-way high-water mark, a memory-sizing property rather than a
   correctness cap).
   **Pin:** five `tests/lang_cases/codegen/` cases
   (`native_http_serve_dispatch_200_404`, `_malformed_400`, `_oversize_413`,
   `_incomplete_no_hang`, `_max_conns_closes_listener`), each a REAL TCP
   loopback round trip (not a hand-fed string), `assert_codegen_loaded_pure`
   (native == VM) + `assert_case_vm_int` (the absolute pin, S3/S4's own
   reasoning about http's shared-AST class of bug); `examples/http_hello.velo`
   (a self-contained `serve`/`Handler` demo, wired into
   `examples_lower_natively`/codegen-parity) plus
   `tests/system/run_tests.py`'s `lang_example_http_hello` row and a
   SEPARATE `run_http_hello_client_test` (an external Python `socket`
   client against a server-only fixture, plus a `curl`-based check when
   `curl` is on PATH — the issue's own "curl-able" acceptance). Teeth
   (`tools/teeth_run.sh -d` against hand-prepared scratch copies): skipping
   `_handle_conn`'s success-path `write_response` turned exactly the two
   cases that reach it red (`_dispatch_200_404`, `_max_conns_closes_
   listener`), while the three error-path cases (which never reach that
   line) stayed green; separately, breaking the 404 branch in the dispatch
   case's own `DispatchHandler` turned exactly that one case red.

   **Review pass, resolved in the same commit (velo-reviewer, one Blocker +
   one Should-fix):** (1) **BLOCKER, a pre-existing gate/emitter drift,
   exposed by `Handler` — gitea #133.** A protocol-dispatched call whose
   implementing method PARKS passed `native_expr_ok`'s protocol-call arm
   (codegen_gate.c) with NO `--why-not-native` line at all: the arm's
   existing async check (`callee_method_decl` + `task_emits_plain_fn`, the
   SAME fence the concrete/enum method-call arm right above it uses) is
   ALWAYS `NULL` for a protocol receiver — `callee_method_decl` says so in
   its own doc — so it silently never fired for one.
   `emit_native_dispatch_helpers` then called every satisfying struct's
   PLAIN method symbol unconditionally, which a parking method never
   emits (only a `_run` state-machine) — uncompilable C
   (`implicit declaration of 'velo_user_SlowGreeter___S___greet'`;
   `tools/parity.sh` exit 4, the never-safe class). Fixed at the gate: a
   new predicate, `protocol_dispatch_ok` (codegen_native.c), walks every struct
   satisfying the protocol and declines the call if ANY of them implements
   this one method asynchronously (`task_emits_plain_fn`) — mirroring the
   concrete-method arm's own check, just aimed at the OPEN set of
   satisfiers a protocol receiver dispatches over rather than one static
   owner. `CG_DECLINE`d by name: "a protocol method that parks does not
   dispatch natively yet (gitea #133)". **Root fix deferred, by design, to
   its own filed slice** (gitea #133): dispatching THROUGH the thunk into
   the `_run` state machine is a sync-call-to-async THROUGH a protocol,
   genuinely new machinery, not a mirror of anything this slice already
   touches. **Pin:** two cases,
   `native_protocol_method_parks_declines` (the minimal repro — a
   `Greeter` protocol, no http at all) and
   `native_http_serve_handler_parks_declines` (the SAME shape through this
   module's own `Handler`/`serve`), both via a new helper
   (`assert_codegen_declines`, test_lang_codegen.c): the VM runs correctly
   while native codegen DECLINES rather than emitting uncompilable C.
   **Teeth:** reverting the gate's new check turns `tools/parity.sh`'s
   verdict on the `Greeter` repro from a clean decline (exit 3) into a
   compile failure (exit 4) — confirmed directly in a scratch copy.
   **CLOSED — see the §"gitea #133: protocol dispatch into an async
   method" section at the end of this document** for the root fix, what it
   does and does not unblock here, and the named residue that keeps
   `serve` with a parking handler VM-only.
   (2) **SHOULD-FIX, gitea #134 (see G10 above) — CLOSED, #134 CF-S3.**
   Documented as G10, then fixed by making `serve`'s Domain contained
   (`Domain(isolate=True)`, `docs/contained-fault-design.md` DEC-CF-5), with
   the pin flipped from a CURRENT-behaviour case to a POSITIVE one
   (`native_http_serve_handler_fault_is_contained`) and a docstring line
   that a fallible `handle` cannot conform to `Handler` at all (checked),
   so "a handler that fails" — as opposed to one that FAULTS, a genuine
   bug — is impossible by construction.

   No OTHER compiler gap was hit or filed by this slice — S1/S3's shape
   (the socket move rule, the domain-body park arm) is what made the rest
   of it reachable at all. *Weight: medium, as estimated.*

6. **S6 — Routing layer [DEC-HTTP-4], optional.** Method+path table in velo on
   top of S5's handler. **Pin:** parity over a routed example. *Weight: small.*
   **SHIPPED, gitea #194 — item 10 below.**

7. **S7 — Deferred backlog (not scheduled):** ~~keep-alive~~ (SHIPPED, gitea
   #195, below), ~~chunked encoding~~ (SHIPPED, gitea #196, below), `bytes`
   bodies, HTTP-verb-signal resources, Windows IO backend, ~~TLS
   documentation (Nginx-terminated)~~ (WRITTEN, gitea #364, §11 at the end of
   this doc). Each its own future epic.

8. **Gitea #195 — HTTP/1.1 keep-alive, AS LANDED.** Persistent connections
   over `http.serve`/`_handle_conn`, superseding DEC-HTTP-5's
   "one request per connection, respond `Connection: close`" — see
   `docs/http-module-notes.md`'s KEEP-ALIVE
   section for the full contract (DEC-195-1 through DEC-195-4) and
   `docs/lang/README.md`'s http section for the summarised version.
   Depended on gitea #193's timed `sock_read` for the idle-connection
   bound — an idle keep-alive connection pins its handler task forever
   without it, exactly the dependency this backlog item named up front.
   **The connection-buffer shape, decided and MEASURED, not merely
   picked:** the per-connection accumulation buffer (`buf`, carrying
   leftover pipelined bytes across requests) lives ENTIRELY inside
   `_handle_conn`'s own local variables — the SAME Socket-liveness
   argument that already forced `_handle_conn` to inline `read_request`'s
   accumulation loop (gitea #110's Socket-move rule: an async task's
   Socket argument is MOVED into it, closed at ITS terminate, so no
   caller can invoke one repeatedly on a connection it still holds) forced
   this too, for the identical reason applied to a REPEATED call instead
   of a single one — there is no `read_request_conn` public sibling as a
   result (DEC-195-3). `read_request`'s own public signature is
   UNCHANGED. Pipelining's "how many bytes did that request consume"
   question is answered by a NEW private STRUCT, `_ParsedPrefix{req,
   consumed}` (`_parse_prefix`, `parse_request`'s own former body,
   `parse_request` now a 3-line wrapper) — NOT a `Tuple[Request, int]`,
   on measured grounds: `--why-not-native` on the tuple shape named
   `the return type is not a native ctype (codegen.c:9163)` for a plain
   SYNC fallible task, independent of any spawn/await crossing (the
   `eu_cname_buf` OK-half whitelist admits `int`/`float`/`bool`/`str`/
   `struct`, gitea #107, but no `Tuple` at all) — the struct shape,
   nesting `Request` one level deeper the same way #107 already proved,
   compiles and matches the VM bit-for-bit. **A real fence-lift finding
   along the way:** widening `serialize_response`'s signature (a new
   `keep_alive: bool` parameter, DEC-195-2) broke TWO pre-existing,
   unrelated native pins (`tls_http_round_trip`,
   `classifier_serve_round_trip`) that reach it through a gitea
   #170/#155 SYNC-FORWARDING chain (`write_response_tls` forwards `resp`
   to `serialize_response(resp)`) — an omitted default on a
   sync-forwarded argument declines that carve-out BY NAME
   (`node_uses_binding_beyond_reads`'s own doc comment, codegen.c: "an
   omitted default... declined BY NAME rather than guessed"), so both of
   this module's internal `serialize_response(r)` calls (`write_response`,
   `write_response_tls`) were made explicit (`serialize_response(r,
   False)`) to fix it — a compiler BEHAVIOUR the fence-lift found, not a
   gate widened. **Pins:** seven `tests/lang_cases/codegen/` cases
   (`native_http_keepalive_two_requests_one_conn`, `_close_ends_
   connection`, `_http10_closes`, `_pipelined_both_answered`,
   `_idle_closes_silently`, `_max_conns_counts_connections`,
   `_handler_close_ends_connection`), each a REAL TCP loopback round trip,
   `assert_codegen_loaded_pure` + `assert_case_vm_int`, ASan-clean; the
   slow-FIRST-request-408 half of the idle/first-request split is already
   covered by gitea #193's own `native_http_serve_slow_client_408_then_
   healthy` (unaffected — `served == 0` there takes the identical branch
   it always did), not re-pinned. `native_http_parse_bad_http_version`
   (S3) now uses `HTTP/2.0`, since `HTTP/1.0` itself is accepted as of
   this slice (DEC-195-4) — its own connection-default (close unless it
   explicitly asks for `keep-alive`) moved to
   `native_http_keepalive_http10_closes`. **`run_tests.py`'s two external
   HTTP clients both needed a `Connection: close` addition** (the
   PRE-#195 default connection semantics they were silently relying on):
   `_http_get_raw`'s raw request gained the header explicitly, and the
   curl-based check in `run_http_hello_client_test` gained
   `-H "Connection: close"` — both to keep their existing timing rather
   than depend on exactly when a keep-alive-unaware client's own process
   exit happens to close its socket. **The TLS server path is
   deliberately unaffected** — `read_request_tls`/`write_response_tls`
   stay close-per-request until gitea #253 lands a timed `read_tls` (the
   TLS record layer's WANT_READ/WANT_WRITE-direction park needs the
   identical deadline shape gitea #193 built for `sock_read`, a second
   time, over a materially different wait primitive); wiring keep-alive
   in before that would leave an idle TLS connection's handler parked
   forever with no bound at all. See `src/velo/lang/stdlib/http.velo`'s
   `read_request_tls` docstring for the asymmetry note.

   **TLS IS NO LONGER ONLY "documentation (Nginx-terminated)".** The
   classifier epic built the transport underneath it: gitea #126 (C15,
   SHIPPED) added a `velo_tls_*` C shim (`include/velo/tls.h`, a `velo_lib`
   sibling of `csprng.c`), the `tls` standard module over it, and the two
   `@extern` boundary capabilities it needed — `sock_fd(s)`, which hands the
   shim the descriptor behind an accepted `Socket`, and a writable
   `Array[U8]` parameter, which is what lets `SSL_read` fill a velo buffer.
   `examples/tls_echo.velo` completes a real handshake and echoes through it
   on BOTH backends. What is still missing for an HTTPS server here is the
   COOPERATIVE half: every TLS step in v1 is non-parking, so a caller waits
   by yielding rather than parking on the fd. gitea #127 (C16) is that park —
   an exact mirror of S1's `sock_read`, with one addition S1 did not need,
   namely that the park must honour the DIRECTION the step named
   (`WANT_READ` vs `WANT_WRITE`; `velo_io_wait`'s mask already expresses
   both). gitea #128 (C17, SHIPPED) added `http.read_request_tls`/
   `write_response_tls` here, twins of `read_request`/`write_response` over a
   `tls.TlsConn` sharing the same `Request`/`Response`/`parse_request`/
   `serialize_response` wire format, so one handler serves either transport.
   Both twins drive the handshake internally, idempotently, before their own
   first read/write (DEC-C17-1), since `tls.accept_tls` is begin-only. Pinned
   by `tls_http_round_trip`, `tls_http_plaintext_client_gets_value` (which
   asserts the 400 STATUS -- the one thing the handshake drive changes) and
   `tls_http_peer_close_is_400` (`tests/lang_cases/codegen/`), all three
   `assert_codegen_tls_args_value` over the checked-in fixture pair. A peer
   that hangs up mid-request maps to `read_request`'s own 400 through
   `tls.last_error_is_peer_close()` (velo/tls.h's structured bit, added by
   the C17 review), and `write_response_tls` loops on the remainder because
   `tls.write_tls` may write less than it is given. Importing `http` links
   OpenSSL where the build has it, even for a plaintext program -- gitea
   #166. `http.serve`/`Handler` itself is
   UNCHANGED by this slice — it has no TLS arm, and gains none here; a
   program that wants TLS still writes its own accept loop against
   `listen`/`accept`/`tls.accept_tls`/the two twins, exactly as
   `docs/classifier-app-design.md`'s `classifier_serve.velo` listing does
   (see that document's "C17 AS LANDED" section for what does and does not
   lower natively about that listing's own `handle`/`serve` shape).
   Nginx-termination stays a perfectly good answer and the recommended one
   for v1; it is no longer the only one on the map.

9. **Gitea #196 — HTTP chunked transfer encoding, AS LANDED.** Decodes
   `Transfer-Encoding: chunked` REQUEST bodies and adds a streamed
   (chunked) response writer, closing S7's own chunked-encoding item — see
   `docs/http-module-notes.md`'s CHUNKED
   TRANSFER ENCODING / STREAMED RESPONSES sections for the full contract
   and `docs/lang/README.md`'s http section for the summarised version.
   **Decoding widens the EXISTING `_parse_prefix`, never duplicates it:**
   the request line, header block and status==0/413/400 machinery are
   unchanged; only the BODY step branches on `Transfer-Encoding` being
   present, so a chunked body works across `sock_read` boundaries —
   `_parse_chunked_body` (a new private task + `_ChunkedBody{body,
   consumed}` struct, `_ParsedPrefix`'s own sibling) is a function of
   whatever prefix of the wire bytes has arrived so far, exactly the
   property `_parse_prefix` itself already had for a `Content-Length`
   body, with one addition the review forced: it is RESUMABLE. Each read
   loop owns a `_ChunkDecode{pos, pieces, decoded}` state, advanced only
   at a complete chunk boundary and reset per request, so a request
   costs O(chunks) rather than O(reads × chunks) — re-decoding from the
   body's start on every 4096-byte read took an in-policy request of
   2^17 one-byte chunks (786 KB encoded, under `max_body_bytes`) past an
   8 GB cage in 34 s, because the runtime keeps a task's garbage until
   the task ends (MEASURED, review B1); the same request now decodes in
   the same memory class as a 1 MiB `Content-Length` body. **Two REFUSING postures, both user-ruled (DEC-196-1/2):**
   `Transfer-Encoding` together with `Content-Length` is a `400` — RFC
   9112 §6.3 permits the LENIENT reading (`Transfer-Encoding` wins,
   `Content-Length` silently ignored), but this module takes the
   STRICTER one instead, since a server behind a reverse proxy (this
   module's own stated deployment shape) is exactly the request-
   smuggling-prone position that section warns about; any coding other
   than exactly `chunked` (a codings list, `gzip`, `identity`, an EMPTY
   value) is a `501`, never silently passed through undecoded. Both
   postures key on the header's PRESENCE (`_headers_count`), never on its
   value — the review of #196 found a bare `Transfer-Encoding:` line
   (empty value) bypassing both and its body served as a smuggled second
   request — and a `Transfer-Encoding` or `Content-Length` line that
   appears twice is a `400` (only the first is ever read, so a duplicate
   made the verdict depend on line order; for `Content-Length` the second
   review reproduced the classic CL.CL desync — `0` then `45` — served
   as a smuggled second request).

   **SIZE POLICY, EXTENDED (DEC-HTTP-9's existing `max_header_bytes`/
   `max_body_bytes`, no new body-size constants):**

   | Bound | Content-Length body | Chunked body |
   |---|---|---|
   | Header block | `max_header_bytes` (431, gitea #308; was 413) | `max_header_bytes` (431, gitea #308; was 413), unchanged |
   | Declared/decoded body size | `Content-Length > max_body_bytes` (413) | running DE-CHUNKED total `> max_body_bytes` (413) — checked off the size line alone, before that chunk's data is read |
   | Wire/encoded overhead | n/a (body length IS the wire length) | running ENCODED byte count (`pos - start`, framing included) `> max_body_bytes` (413) — independent of the decoded total, so many tiny chunks cannot hide unbounded overhead under the decoded cap |
   | Malformed framing | n/a | a chunk-size line past `_max_chunk_line_bytes` (256B) with no CRLF in sight, or a trailer section past `max_header_bytes` with no closing blank line: `400`, not `0` (incomplete) — a legitimate one of either is always short |

   The two chunked-only bounds are BOTH needed together: bounding only the
   decoded total lets many `"1\r\nX\r\n"`-shaped tiny chunks (six encoded
   bytes per one decoded byte) hold the decoded total under the cap while
   the encoded framing itself grows without bound.

   **The WRITER, a census before a shape was picked:** `Handler.handle(self,
   req) -> Response` never gets the connection's `Socket` (only
   `_handle_conn` does), so a `Handler`/`serve()`-reached handler cannot
   itself drive an incremental write loop. Two alternatives were probed
   with `--why-not-native` and rejected before `response_stream(status,
   chunks: List[str]) -> Response` (a `Response` holding a PRE-COMPUTED
   list, new `chunked`/`chunks` fields, rendered by `serialize_response`
   in one pass — still one `sock_write`) was picked: a `Chan[str]` field on
   `Response` DECLINES the `await` boundary verbatim (`this \`await\`
   result type does not cross the task boundary (codegen_gate.c:3333)` —
   the struct-result OK-half whitelist, gitea #107, has no path for a
   struct containing a `Chan`, even though a bare `Chan[T]` ARGUMENT
   already crosses a spawn fine, gitea #242), and a generator field
   (`chunks: Generator[str]`) is not even a SYNTACTIC possibility — `-> yields
   T` is a task return-type annotation, not a reusable field type. The
   shape actually shipped was confirmed clean (zero declines) with a
   throwaway probe before any real implementation was written, then
   re-confirmed with `tools/parity.sh` (native/VM bit-identical) on the
   same probe. For a caller with DIRECT `Socket` access (mirroring
   `docs/classifier-app-design.md`'s hand-written accept loop) that wants
   REAL incremental writes, `write_response_chunked`/`write_chunk`/
   `write_chunk_end` are the genuinely incremental sibling — three free
   tasks (this module's own "A FREE-TASK API, NOT STRUCT METHODS"
   convention), called in a fixed sequence against the same `Socket`.
   **The residue, named and filed:** TRUE incremental streaming THROUGH
   `Handler`/`serve()` (a handler producing its next chunk lazily) stays
   unbuilt — it needs BOTH the `Chan[T]`-field crossing above AND a
   `Domain` for a producer task to run in that `Handler.handle`'s
   signature does not provide. Filed as gitea #257.

   **Pins:** eight `tests/lang_cases/codegen/` cases
   (`native_http_chunked_request_round_trip`, `_request_split_across_
   reads`, `_malformed_size_400`, `_te_and_cl_400`,
   `_unsupported_coding_501`, `_oversize_413`, `_response_client_decodes`,
   `_pipelined_with_second_request`), each a REAL TCP loopback round trip
   (the `Chan[int]` ready-signal shape, `docs/loopback-tests.md`),
   `assert_codegen_loaded_pure` + `assert_case_vm_int`, ASan-clean (both a
   direct `tools/parity-asan.sh` probe and the full ASan-instrumented unit
   suite). `_response_client_decodes` writes its OWN chunked-body decoder
   in the test client, deliberately independent of `http._parse_chunked_
   body`, so a bug shared by both sides of this module could not cancel
   itself out; `_request_split_across_reads` writes the chunked request in
   six pieces with a deliberate mid-protocol sleep between each
   (`docs/loopback-tests.md`'s carve-out for a case pinning real
   fragmentation, not a connect-guessing one), forcing the decode across
   MULTIPLE `sock_read`s; `_pipelined_with_second_request` is the
   `consumed`-exactness pin, `native_http_keepalive_pipelined_both_
   answered`'s own shape with a chunked first request.

**Critical path to a working server: S1 → S3 → S4 → S5, SHIPPED** (S2
optional-but-nice, also shipped; S6/S7 later). Four core slices delivered a
curl-able HTTP server — confirmed directly, `run_http_hello_client_test`'s
`curl`-based check in `tests/system/run_tests.py`.

10. **Gitea #194 — S6 routing layer, AS LANDED.** `Router{routes:
    List[Route]}` with `handle(self, req)`, `Route{method, path, h:
    Handler}`, `router()` and `route(mut r, method, path, h)` — a thin
    velo layer in `stdlib/http.velo`, no new C, `Router` itself a
    `Handler` so it drops into `serve`/`serve_ready`'s handler slot
    unchanged. The target's `?query` is stripped before matching (kept in
    `req.path`); otherwise exact case-sensitive matching on method and
    path; a path hit with no method hit is `405` + `Allow` (RFC 9110
    §15.5.6; a set, each method once, §10.2.1), no path hit is `404`; no
    patterns/prefixes/path parameters, no implicit `HEAD`-for-`GET`, no
    automatic `OPTIONS` (residue, with the verb-signal resource north
    star). Pins: `native_http_router_dispatch`
    (loopback, five connections, an ephemeral port), the routed example
    `examples/http_routes.velo` in the system suite. **The one thing it
    cost:** `Router` is the tree's first COMPOSITE — a struct implementing
    a protocol AND dispatching through that same protocol inside its
    implementing method — and the C emitter STACK-OVERFLOWED on it
    (SIGSEGV in `tls_park_kind` at the bottom of a
    `node_has_async_call` / `node_is_proto_async_dispatch` /
    `task_is_async_eff` cycle): the dispatch arm reset the call-graph depth
    budget to `VELO_CG_ASYNC_CALL_DEPTH` on every hop instead of spending
    it, so `Router.handle` re-entered itself forever. Fixed at the root
    (`proto_async_dispatch_depth` threads `depth - 1`, the direct-call
    arm's own rule; a cyclic dispatch is judged at depth 0 by the syntactic
    term alone — and the review MEASURED what exhaustion costs: not a
    decline but uncompilable C, an asymmetry that predates the fix and is
    filed as gitea #260) and pinned socket-free by
    `native_protocol_composite_self_dispatch` (nested `Group`s of `Shape`s,
    14), whose teeth are the crash itself under a reverted `codegen.c`.
    **#260 LANDED**: the depth-budget family (`task_is_async_eff`,
    `node_has_async_call`, `proto_async_dispatch_depth`) is now a whole-
    program reachability closure built once (`cg_async_eff_build`), so
    there is no budget left to thread or exhaust — the entry-vs-nested
    asymmetry this note describes cannot recur, and an acyclic sync-call
    chain of any length lowers instead of silently declining.

11. **Gitea #240 — ephemeral ports, AS LANDED (parts 1+2).** `listen(0)`
    is admitted by BOTH validators together (`nat_listen` and
    `velo_cg_listen_tcp` both say 0..65535; `velo_ipc_listen_tcp` admits
    0; `connect` keeps 1..65535), and `sock_port(s: Socket) -> int`
    (naming.md R56) reads the bound port back through ONE shared
    `velo_ipc_local_port` (`getsockname`; POSIX arm, Windows stub -1 like
    the rest of the TCP surface until #129). `serve_ready` now sends
    `sock_port(listener)` — the BOUND port — so `serve_ready(0, h, ready)`
    is the collision-free spelling for a test. Pins:
    `native_sock_port_ephemeral` (no fixed port anywhere; 11),
    `native_http_router_dispatch` (the router pin, on port 0 since part 3;
    55), `test_ipc`'s ephemeral read-back and bad-fd cases. Part 3 (its own
    commit) converted the corpus: the 45 `port = <literal>` cases with a
    ready signal bind port 0 and hand the bound port over the channel
    (which made the port-0 twin of the router pin byte-identical to the
    router pin itself, so that twin was dropped and the router pin's
    docstring carries the ephemeral claim); the 6 plain-`serve(`
    retry-shaped cases, five oddly-spelled ready-signal cases, `vm.velo`'s
    echo and the example/system rows keep literals, which is all
    `check_loopback_ports.sh` gates now (and it now actually sees the
    plain-`serve(` cases) — see `docs/loopback-tests.md`.

12. **Gitea #256 — `HEAD`/`OPTIONS`, found by the #195 review, AS LANDED.**
    `serialize_response` gained a `head: bool = False` parameter (every
    header, including the real `Content-Length`/`Transfer-Encoding`, still
    renders; only the body bytes — and, for a chunked response, the chunk
    frames and terminator — are skipped), threaded through a new
    `_write_response_conn(s, r, keep_alive, head)` parameter
    `_handle_conn` fills from `req.method == "HEAD"`, read right before
    `h.handle(req)` runs — the HANDLER still sees and may answer a `HEAD`
    exactly like a `GET` (may return a body; the writer strips it), so
    this is a writer-side fix, not a handler-shape change.
    `write_response`/`write_response_tls` both pass `False, False`
    explicitly at their own call, the same arity-wall posture `keep_alive`
    already needed there (`write_response`'s own docstring). `Router`
    (item 10 above) now tries an exact (method, path) match first (so an
    explicit `route(r, "HEAD", ...)` row still overrides), and only when
    that misses AND the request is a `HEAD` falls back to that path's
    `GET` row — item 10's own "no implicit `HEAD`-for-`GET`" claim is
    superseded by this slice; a `405` now lists `HEAD` in `Allow`
    whenever `GET` is. `OPTIONS` needed no code at all: `parse_request`
    has no method allow-list, so it was already an ordinary method
    reaching a handler or the router's plain `404`/`405` — ALREADY a
    "defined answer", never an implicit body, since `is_head` keys on the
    literal `"HEAD"` only. Pins: `native_http_keepalive_head_then_get`
    (a raw `HEAD /` then `GET /` on ONE keep-alive connection — the HEAD
    response carries the real `Content-Length` with ZERO trailing body
    bytes, and the following `GET` still parses clean) and
    `native_http_router_head_dispatches_get` (a `Router` with only a `GET`
    row serves `HEAD` on that path automatically; an explicit `HEAD` row
    elsewhere still overrides; a method with no `GET` route at all is an
    ordinary `405`; a method on a `GET`-only path gets `Allow: GET, HEAD`).
    Both `tools/parity.sh`/`tools/parity-asan.sh` clean.

13. **Gitea #255 — error-then-close RST, found by the #195 review, AS
    LANDED.** A new native, `sock_shutdown_write(s: Socket) -> int`
    (naming.md R57; `velo_ipc_shutdown_write` in `ipc.c`, a bare
    `shutdown(fd, SHUT_WR)`; `velo_cg_sock_shutdown_write` in `cgsock.h`;
    `nat_sock_shutdown_write` in `native.c`; checker + gate rows mirroring
    `sock_port`'s own five-site footprint verbatim) shuts down the WRITE
    half of a connected socket — a FIN, reads left open. `_handle_conn`'s
    `had_error` branch calls it immediately after writing the error
    response, then an INLINE drain loop (its own body, not a separate
    task — a `Socket` argument cannot cross a bare sync-call-to-async at
    all, `call_to_async_ok`'s ARG fence, the exact restriction
    `read_request(c)` already documents; tried as a separate
    `_drain_before_close(c)` task first, which declined natively with
    that exact message) reads and discards whatever the peer sends next
    via ordinary `sock_read`, bounded on BOTH axes (`_drain_max_bytes`,
    64 KiB total; each read capped at `_drain_read_timeout_ms`, 2s) so a
    peer that keeps streaming forever cannot pin the connection's handler
    task open — the cap wins and `close(c)` runs regardless. Unlike
    `sock_port`'s closed-Socket-only fault posture, a failed `shutdown()`
    syscall on an OPEN socket is deliberately NOT a fault here (only a
    closed/NULL `Socket` is): this call's one caller reaches it precisely
    when the peer may already have misbehaved, so an `ENOTCONN` there is
    the ordinary shape, not a bug.
    Pins: `native_http_error_close_no_rst` (a raw client sends an oversize
    request with no header boundary anywhere, in one burst; the drain
    consumes only the first few reads before the 413 fires, leaving
    genuine unread bytes; the client SLEEPS before reading anything, so a
    buggy immediate close has every chance to turn into an RST before the
    client drains its own kernel buffer — reads the complete `413` intact
    THEN a clean EOF either way) and `native_sock_shutdown_write_half_close`
    (the new native's own unit-level shape: shuts down only the write
    side — reads either direction still work, a further write on the
    shut-down side fails as an ordinary `IoError`, never a fault). The
    byte-CAP half of the drain (a peer that keeps sending past
    `_drain_max_bytes` is cut off regardless) is verified by code review
    and a by-hand `tools/teeth_run.sh` check rather than a permanent timed
    ctest case — distinguishing "the cap ended it" from "the fixed 2s
    per-read timeout eventually would have anyway" needs a tight wall-clock
    margin this suite's own contention (`-j16` ctest beside
    `test_lang_codegen`) makes an unreliable thing to gate on permanently;
    the loop's own `total < _drain_max_bytes` condition is what a review
    should re-check structurally. Both `tools/parity.sh`/
    `tools/parity-asan.sh` clean.

14. **Gitea #305 — RFC 9110/9112 `Host`/`Expect`/`Date`, AS LANDED
    (2026-09-27).** Three small origin-server conformance items, found
    missing by a census of `src/velo/lang/stdlib/http.velo` (no `Host`,
    `Expect` or `Date` handling anywhere):
    - **`Host` (RFC 9112 §3.2).** An HTTP/1.1 request with no `Host`
      header, or more than one, is a 400; HTTP/1.0 (which predates `Host`
      being mandatory) is unaffected either way. Checked in
      `_parse_headers` (below) by PRESENCE (`_headers_count`), the same
      posture DEC-196-1/DEC-196-2 already take for a duplicated
      `Transfer-Encoding`/`Content-Length`.
    - **`Expect: 100-continue` (RFC 9110 §10.1.1).** When a request is
      otherwise acceptable, the server writes `HTTP/1.1 100
      Continue\r\n\r\n` BEFORE reading the body; any other `Expect` value
      is a 417. MEASURED user-visible effect (a Release build, `curl -H
      "Expect: 100-continue" --data-binary @<270 KB file>` over a fixed
      loopback port; curl's own automatic 100-continue threshold did not
      trigger on this curl build, so the header was set explicitly, which
      is the identical wire behaviour): **before, `time_total` 1.0038s
      (curl's own `--expect100-timeout` default) three runs in a row;
      after, `time_total` 0.0024–0.0030s** across three runs — the ~1s
      stall the issue reports is gone, and curl's verbose log shows `<
      HTTP/1.1 100 Continue` immediately followed by `< HTTP/1.1 200 OK`.
    - **`Date` (RFC 9110 §5.6.7).** Every response `serialize_response`
      (and the incremental `write_response_chunked`) renders now carries
      `Date: <IMF-fixdate>` — `Sun, 06 Nov 1994 08:49:37 GMT` — dropped
      and re-added exactly like `Content-Length`/`Connection`/
      `Transfer-Encoding`, so a caller-set or hand-built `Date` header is
      still replaced, never duplicated.

    **The `_parse_prefix` SPLIT that made the `Expect` timing possible.**
    `Expect` must be answered as soon as the HEADERS are known, before the
    body has necessarily arrived — but the existing `_parse_prefix` only
    returned success once headers AND body were both complete. Rather
    than have the socket-owning callers duplicate header parsing, the
    header-only half was factored out into a new `_parse_headers(raw) ->
    _ParsedHead ! HttpError` (host validation, the `Transfer-Encoding`/
    `Content-Length` consistency checks, and the `Expect` check all live
    here now — `_parse_prefix` is a thin wrapper that calls it then does
    the body-specific work). `_ParsedHead` carries `expect_continue: bool`
    so `read_request`/`read_request_tls`/`_handle_conn`'s own inlined
    accumulation loop (all three, DEC-195-3's "one policy, three
    inlined copies" still applies) can each independently re-check
    `_parse_headers(buf)` on every retry and write the interim reply
    EXACTLY ONCE (`sent_continue`), the moment it first succeeds, without
    waiting for the body `_parse_prefix` itself still needs. The `Expect`
    check inside `_parse_headers` fires LAST, after every other 400/413/
    501 check, so an otherwise-doomed request never earns a `100
    Continue` it has no business getting ("only when the request is
    otherwise acceptable", the issue's own wording).

    **The one primitive gap FIX-DON'T-GO-AROUND found: no IMF-fixdate
    renderer anywhere in the stdlib.** `datetime.velo` had `isoformat()`
    (ISO 8601) but nothing for RFC 9110's format, so `DateTime.http_date()`
    was added there (not duplicated inside `http.velo`) — pure velo (an
    if-elif weekday/month name table over the `weekday()`/Y-M-D fields
    already in hand, the same idiom `http.reason_phrase`'s status-name
    table uses), so it needed no C-level primitive on either backend and
    is parity-tested value-for-value like the rest of that module's
    calendar arithmetic. Checked by FORMAT (a `regex.fullmatch` over the
    IMF-fixdate shape), never by exact value, since the value is the
    current time.

    **A found-and-fixed bug on the way (fix-don't-go-around's own
    checklist item, "walk every block context"):** the first draft wrote
    the interim reply in `read_request_tls` as a bare `write_tls(c,
    ...)` statement, mirroring `read_request`'s bare `sock_write`. But
    `write_tls` PARKS (unlike `sock_write`, S1's own note) — a parking
    call with no bound/matched result has no plain C symbol
    (`codegen_gate.c`), so this silently declined FOUR whole programs
    (`tls_http_round_trip`, `classifier_serve_round_trip`,
    `tls_http_plaintext_client_gets_value`, `tls_http_peer_close_is_400`)
    that used to lower fine. Found immediately by the full unit-test run
    (not a throwaway probe — the existing TLS/HTTP corpus was the
    detector), fixed by binding the result through an ordinary `match`
    exactly as every other `write_tls` call site in this module already
    does, discarding both outcomes (the same "nowhere left to report a
    write failure to" posture `_write_response_conn` documents).

    **Existing-corpus fallout from widening `_parse_headers`'s Host
    check, all fixed in the corpus rather than in the check:** two
    hand-written raw-request fixtures that were testing an UNRELATED
    reject class (`native_http_parse_incomplete_body`'s Content-Length-
    short probe, `native_http_parse_bad_content_length`'s two malformed-
    value probes) happened to omit `Host`, which would have made the
    NEW check fire first and mask the OLD one it was actually written to
    exercise — both gained `Host: x` so each still tests what its own
    name says. One genuine regression this widening caught live:
    `native_http_chunked_two_chunked_pipelined`'s THIRD (plain, non-
    chunked) request on the pipelined connection had never carried
    `Host` either, and unlike the two probes above this one is a REAL
    HTTP/1.1 request over a live socket a real client would also have to
    supply one for — fixed the same way. `Date`'s fixed-width 37 bytes
    (`Date: ` + the always-29-byte IMF-fixdate value + `\r\n`) also moved
    every exact-byte `serialize_response` pin in the S4 corpus (eight
    `got == want` cases plus the loopback one) to strip the `Date` line
    before comparing (its VALUE is the current time, so no fixed `want`
    string can include it) and moved the one exact BYTE-COUNT pin
    (`tls_http_write_backpressure_loop`, `write_response_tls`'s 4 MiB
    body) from 4194408 to 4194445 — a length-only change, since
    IMF-fixdate is fixed-width regardless of the moment it is rendered.

    **Pins** (all `tests/lang_cases/codegen/`, `assert_codegen_
    loaded_pure` + `assert_case_vm_int`, both backends): `native_http_
    parse_missing_host_400`, `native_http_parse_duplicate_host_400`,
    `native_http_parse_http10_no_host_ok` (the pure `parse_request`
    entry point, no socket); `native_http_serve_missing_host_400` (the
    live `_handle_conn` socket path enforces the identical check);
    `native_http_serve_expect_continue_then_response` (a real loopback
    round trip: the client writes only the request HEADERS, reads the
    interim `100 Continue` as its own separate message, THEN writes the
    body, THEN reads the final response — proving ORDERING, not merely
    presence); `native_http_serve_expect_unknown_417` (checks ` 100 ` is
    ABSENT as well as ` 417 ` present); `native_http_response_date_
    header_format` (three response shapes, each `Date` value regex-
    checked). Teeth: `tools/teeth_run.sh -t test_lang_codegen -r
    './build/tests/unit/test_lang_codegen -v' src/velo/lang/stdlib/
    http.velo src/velo/lang/stdlib/datetime.velo` — 15 of 1555 cases went
    RED (exactly the new/modified Host/Expect/Date cases and the eight
    Date-stripped S4 cases plus the TLS byte-count pin; zero unrelated
    collateral), 0 stayed green wrongly. `tools/parity.sh`/`tools/
    parity-asan.sh` both clean over every new case plus the four already-
    wired `examples/http_*.velo` programs.

15. **Gitea #308 — precise status codes (431/414/505), AS LANDED
    (2026-10-01).** A census of `http.velo`'s reject classes found two
    status codes doing a neighbour's job: an oversize HEADER BLOCK
    answered `413` (RFC 9110 reserves that for an oversize CONTENT/body,
    which this never was), and ANY unsupported/missing HTTP version
    answered a flat `400`, collapsing "the client didn't speak HTTP at
    all" and "this IS an HTTP request, just at a version this server
    doesn't speak" into one code. The HTTP spec family has dedicated codes
    for both (431 is RFC 6585, the other two RFC 9110), plus a third gap
    this module had never closed at all (no bound on the request-target's
    own length, independent of the header block as a whole):
    - **431 "Request Header Fields Too Large"** (RFC 6585 section 5 — NOT
      an RFC 9110 code) now answers a header block over `max_header_bytes`
      (`_parse_headers`'s two `413`→`431` sites) — the exact pre-#308
      shape, just the right code.
    - **414 "URI Too Long"** (RFC 9110 section 15.5.15) answers a request-target
      over the new `max_request_target_bytes` (2048 bytes — the long-
      standing "~2000-byte URL" safety convention, NOT the same figure as
      `max_header_bytes` on purpose: see the constant's own doc comment
      in `http.velo` for why a bound anywhere near `max_header_bytes`
      could never independently fire a 414 at all, since the whole
      header-block-size check runs first by construction and would
      already have failed with 431 first).
    - **505 "HTTP Version Not Supported"** (RFC 9110 section 15.6.6)
      answers a version token that is well-formed (`HTTP/<digits>.
      <digits>`, RFC 9112 section 2.3's `HTTP-version` grammar —
      `HTTP/2.0`, `HTTP/1.2`, …) but names neither
      `HTTP/1.1` nor `HTTP/1.0`; a token that is not even well-formed
      (`HTTP/1` with no minor, `HTTPX/1.1`, `HTTP/1.x`) stays `400` — the
      new private task `_http_version_well_formed` is the one predicate
      both branches key on, so the 400/505 split cannot drift into two
      inline copies. `reason_phrase` gained the three new reason phrases
      (`"Request Header Fields Too Large"`, `"URI Too Long"`, `"HTTP
      Version Not Supported"`) the same way 417's own entry was added by
      gitea #305.

    **No `@extern`, no new native primitive** (the #305 review's own
    FFI-free-hot-path lesson, gitea #305's own writeup references it
    too): all three checks are ordinary `str` length/character-class work
    already available to `http.velo` (`startswith`, `.find`, slicing,
    `isdigit`) — `_http_version_well_formed` is a plain pure-velo helper,
    not a new C primitive, so both backends share one implementation and
    the VM needs no libffi for it.

    **Existing pins updated, not merely re-asserted:**
    `native_http_parse_bad_http_version` (`HTTP/2.0`) now expects `505`,
    not `400` — its own docstring explains the well-formed/unsupported
    distinction the status now encodes; `native_http_parse_oversize_
    header_block` now expects `431`; the two live-socket cases whose
    client checked the wire text ` 413 ` (`native_http_serve_oversize_
    413`, renamed `native_http_serve_oversize_431`, and `native_http_
    error_close_no_rst`, gitea #255's own RST-avoidance pin, which
    happens to trigger the identical oversize-header-block path) now
    check ` 431 `. `docs/loopback-tests.md`'s own prose naming `_oversize_
    413` was updated for the rename.

    **New pins, both backends** (`tests/lang_cases/codegen/` +
    `assert_codegen_loaded_pure` + `assert_case_vm_int`,
    `tests/unit/test_lang_codegen_*.c`): `native_http_parse_malformed_
    http_version` (the 400 side of the well-formed/unsupported split —
    three shapes folded into one checksum: no minor, a wrong scheme name,
    a non-digit minor); `native_http_parse_request_target_at_limit` (a
    2048-byte request-target is ACCEPTED, returns `len(req.path)` so a
    regression returning any other int is caught, not just a pass/fail
    collapse) and `native_http_parse_request_target_too_long` (2049
    bytes, one over, is `414`) — the exact boundary the issue asked for.

    **Teeth** (`tools/teeth_run.sh -t test_lang_codegen -r './build/
    tests/unit/test_lang_codegen -v' src/velo/lang/stdlib/http.velo`,
    uncommitted/HEAD-relative): 5 of 1571 cases went RED with `http.velo`
    reverted alone (`native_http_parse_bad_http_version` 400 vs the
    expected 505, `native_http_parse_oversize_header_block` 413 vs 431,
    `native_http_parse_request_target_too_long` -1 — i.e. silently
    ACCEPTED — vs 414, and the two loopback cases `native_http_serve_
    oversize_431`/`native_http_error_close_no_rst` seeing the pre-fix `
    413 ` text instead of ` 431 `), 0 stayed green wrongly, zero
    unrelated collateral. `native_http_parse_malformed_http_version` and
    `native_http_parse_request_target_at_limit` do NOT go red under this
    revert — correctly: both pin behaviour that is UNCHANGED by the fix
    (a malformed token was already 400 pre-#308; an at-or-under-bound
    path already succeeded pre-#308, since there was no bound at all) —
    they are regression pins for the future, not teeth for this slice,
    and the five cases that DO flip are sufficient proof the fix is
    load-bearing. `tools/parity.sh` over a throwaway probe exercising all
    three new codes (plus the unchanged 400 for a malformed version)
    plus the four wired `examples/http_*.velo` programs: clean
    (`examples/http_response.velo`'s own parity run reports "BOTH
    SIDES DIED ABNORMALLY" under the script's `rc>128`-on-both-sides
    heuristic — a PRE-EXISTING false positive unrelated to this slice:
    that program's own `main` legitimately returns 417, whose low byte
    happens to exceed 128, and both backends agree on it exactly; nothing
    in this slice touches that example's codepath).

16. **Gitea #253/#330 — `read_tls`/`write_tls` deadlines, AS LANDED.**
    Closes the follow-up item 14 above named: a TIMED `read_tls`/`write_tls`,
    the TLS twins of gitea #193's/#306's `sock_read`/`sock_write` deadlines,
    and `http.read_request_tls`/`write_response_tls` built on top of them.

    **WHY A TLS DEADLINE NEEDS ITS OWN MECHANISM, NOT A REUSE OF `sock_read`'s.**
    `sock_read`'s deadline bounds a single fixed fd DIRECTION
    (`VELO_IO_READ`): it polls, and on "not yet ready" either returns the
    `IoError` timeout value or re-parks with the remaining budget. A TLS step
    cannot do that — the record layer itself decides WHICH direction to wait
    on at each re-entry (`SSL_ERROR_WANT_READ`/`WANT_WRITE`; a read may have
    to wait on writability mid-renegotiation, and vice versa), so the
    deadline has to bound the WHOLE call regardless of which direction any
    one re-entry's step actually names. This is gitea #127/C16's own
    `velo_tlslang_step_events` direction rule, re-used rather than
    reinvented: the deadline sits ALONGSIDE it rather than replacing it.

    **ONE deadline mechanism, carried across both directions.** Both
    backends arm an ABSOLUTE deadline on the call's first entry (`armed`
    flag true) and re-check it by wall clock on every re-entry, exactly the
    `sock_read`/`sock_write` idiom — the only difference is where the field
    lives: the VM's `vm_state_t` gains ONE `io_tls_deadline_ns` shared by
    `read_tls` AND `write_tls` (safe because a single task/child executes one
    opcode at a time, so it can never be parked mid-read AND mid-write
    simultaneously — `io_active_deadline_ns`, already reading `io_deadline_ns`/
    `io_write_deadline_ns`, grew a third parameter for it), while the C
    backend keeps `velo__tlsr_deadline`/`velo__tlsw_deadline` as TWO separate
    per-task struct fields, matching its own existing `velo__read_deadline`/
    `velo__write_deadline` convention (a task may hold both a timed
    `read_tls` and a timed `write_tls` call site, each independently armed).
    `VELO_OP_TLS_STEP`'s `arg` (previously a bare `velo_nat_park_t`) now packs
    a has-timeout bit above the kind (`VELO_TLS_STEP_ARG`, `bytecode.h`) —
    the SAME idiom `VELO_SOCK_READ_ARG`/`VELO_SOCK_ACCEPT_ARG` use, in a new
    macro family because this opcode's `arg` already carried a payload those
    two did not.

    **`timeout=` ON AN ORDINARY DECLARED TASK NEEDS A DIFFERENT RECOGNITION
    PATH THAN ON A COMPILER BUILTIN.** `sock_read`/`sock_write`/`accept` are
    AMBIENT compiler builtins with no declaration of their own, so their
    bespoke typecheck.c arms simply special-case the call by NAME. `read_tls`/
    `write_tls` are ORDINARY DECLARED `@native` tasks (`tls.velo`), resolved
    through the generic declared-call machinery — and `timeout` is a
    hard-reserved token (gitea #193's own reason), so it cannot be a REAL
    parameter name for either declaration to grow. So typecheck.c (and,
    separately, compiler.c's VM-bytecode emission) each carry one additional
    bespoke arm: a 3-item call to `read_tls`/`write_tls` is intercepted
    BEFORE the generic path, but only once it resolves — through `sig_lookup`
    plus the native registry's park kind, the checker's own twin of codegen's
    `tls_park_kind_of` — to the GENUINE native row, never merely a
    3-argument call of the right bare name (which a user's own differently-
    shaped shadow could produce; that case falls straight through to the
    ordinary path and gets ITS OWN arity error). The untimed 2-argument form
    is completely unaffected on both backends — neither bespoke arm even
    looks at a 2-item call.

    **Expiry's `TlsError` carries a FIXED detail, and a NEW structured bit
    tells it apart from every other failure.** `detail` on timeout is the
    fixed string `"operation timed out"` (`velo_tlslang_timeout_detail()`,
    `velo/lang/tlslang.h` — ONE spelling for both backends, the timeout twin
    of `velo_tlslang_op_name`), never `velo_tls_error_string()`: nothing
    failed inside OpenSSL when a deadline merely passes, so that thread-local
    would read a stale or empty message. Mirroring `last_error_is_peer_close`'s
    own "a message is not an interface" posture (velo/tls.h), a caller gets a
    STRUCTURED bit instead of a reason to string-match `detail`:
    `tls.last_error_is_timeout()`, backed by a new thread-local
    `tl_tls_timeout` (`src/velo/lib/tls.c`) that ONLY the two backends'
    timeout-decision code ever sets (`velo_tls_mark_timeout()` — nothing
    inside the shim can observe a deadline passing on its own) and that is
    cleared automatically at the top of every `read`/`write`/`handshake`
    step, the same "reset before touching the wire" place `conn->last_n`
    already uses, so a stale `true` can never outlive the call it describes.

    **`http.read_request_tls`/`write_response_tls` gained the identical
    `read_timeout`/`write_timeout` parameters `read_request`/`write_response`
    already carry** (same defaults, `default_read_timeout_ms`/
    `default_write_timeout_ms`), closing the "STILL NO TIMEOUT" gap item 8's
    own write-up left open for the TLS server path. `read_request_tls` maps
    `last_error_is_timeout()` to a `408` exactly like `read_request`'s own
    `code == 1504` check; `write_response_tls` has no `HttpError` half to map
    into (its signature stays `! TlsError`, same as before), so a timeout
    there simply propagates as the ordinary `TlsError` it is. ONE SCOPED
    DEVIATION from `write_response`'s own bound, spelled out in
    `write_response_tls`'s own docstring: `write_timeout` is passed to EVERY
    `write_tls` call in its remainder loop. Since gitea #172 sets
    partial-write mode each call moves at most one 16 KiB record, so a
    per-call deadline would restart per record; the loop therefore takes ONE
    deadline from the real-time clock up front and hands each call
    `max(1, remaining_ms)`, failing with the same `TlsError("write",
    "operation timed out")` when the budget is spent — a CUMULATIVE bound,
    like `sock_write(..., timeout=)`'s. Pinned by
    `tls_write_response_cumulative_deadline`. The TLS server path still stays
    close-per-request
    (item 8's keep-alive note) — `read_timeout` bounds each of `read_request_
    tls`'s OWN reads, not a connection kept open across requests, which needs
    the TLS server driver's own accept-loop shape built onto it separately.

    **Pins** (`tests/lang_cases/codegen/`, `assert_codegen_tls_args_value`
    / `assert_codegen_value`, `tests/unit/test_lang_codegen_*.c`; OpenSSL-gated
    exactly like every other `tls` case, so they SKIP rather than fail or
    silently pass on a build with no TLS backend):
    - `tls_read_timeout_fires_bounded` — a `read_tls(tc, N, timeout=200)`
      against a handshaken peer that sends nothing, raced against a 50ms
      marker (the `native_sock_read_timeout_fires_bounded` shape: ORDER, not
      a wall-clock read, proves the deadline fires neither too early nor
      never), wrapped in an outer bounded `Domain` net so a neutered fix
      (deadline never armed) is a fast, named fault rather than a hung ctest
      worker. Checks `last_error_is_timeout()` on the resulting `TlsError`.
    - `tls_write_timeout_fires_bounded` — the `tls_write_direction_park`/
      `tls_http_write_backpressure_loop` shape (a multi-MiB push against a
      peer that never reads at all, forcing the FIRST `write_tls` call to
      park on `WANT_WRITE`), with `timeout=200` instead of the generous
      defaults those cases use — same marker-race bounding, same
      `last_error_is_timeout()` check.
    - `tls_http_read_timeout_is_408` — the full `read_request_tls` ->
      `write_response_tls` HTTP round trip, client connects and sends
      nothing: the observable is a derived INT, not a status-line string
      comparison (`Response`/status-line rendering is already exercised
      elsewhere) -- the server maps the timeout to `status == 408` and
      contributes 1, the client contributes 1 for running to completion,
      and `assert_codegen_tls_args_value`'s absolute expectation is their
      sum, 2 -- proving the `last_error_is_timeout()` → `408` mapping end
      to end, not merely at the bare `tls` level.

    **Cancel-not-timeout needed NO new pin and NO new wiring**, the identical
    finding gitea #193 itself made for `sock_read`: `velo_task_apply_signal`'s
    TERMINATE path already cancels any parked IO/timer unconditionally
    (CLAUDE.md's Termination Cleanup Invariant) regardless of which opcode
    armed it, so `d.cancel()` on a task parked inside a timed `read_tls`/
    `write_tls` was already correct by construction the moment the deadline
    existed — there is no TLS-specific termination path to regress.

    **ASan**: `tools/parity-asan.sh` over all three new/changed programs —
    no leak/UAF from the new struct fields (`velo__tlsr_deadline`/
    `velo__tlsw_deadline`) or the VM's new `io_tls_deadline_ns` field.

---

## 7. Pin / teeth plan — how do you test an HTTP server?

- **Unit (S1):** a raw loopback TCP round trip in velo — `listen`/`connect`/
  `sock_write`/`sock_read`, asserting byte-exact transfer with **no framing**.
  This is the teeth for G1: with the raw path neutered (or routed back through
  the framed helper) the first four bytes are misread and the assert fails.
  Native==VM via `tools/parity.sh`, plus `tools/parity-asan.sh` (a widened
  socket path is exactly the "new shape a gate admits" the ASan sweep is for).
- **Parser (S3/S4):** `tests/lang_cases/*.velo` `@case`s feeding hand-written
  raw request strings to the parser and asserting the extracted
  method/path/headers/body, and feeding `Response` values to the writer and
  asserting exact serialized bytes. `assert_codegen` so it compiles *and runs*
  on both backends. Registered (the `cases_registered` gate).
- **End-to-end (S5):** a system-test row in `tests/system/run_tests.py` that
  launches an `examples/http_hello.velo` server on an ephemeral-but-fixed port,
  connects a client (a second velo program, or a `subprocess` HTTP client), and
  asserts the status line + body. Model it on the existing socket examples'
  spawn-under-Domain shape. Originally planned POSIX-only (`NEEDS_POSIX_SOCKETS`, since deleted:
  it runs under wine since #129 S2).
- **Example as living pin:** `examples/http_hello.velo` must **emit native C**
  (`examples_lower_natively` / `count_native.sh`) and pass codegen-parity
  (`apps_velo_codegen_parity`) — the standard "every example lowers" gates catch
  a regression for free.
- **Teeth discipline:** use `tools/teeth_run.sh` (caged) for S1's park neuter;
  the socket path spawns generated code, so the memory cage applies.

---

## 8. Summary for the queue

- **Crux:** TCP `listen`/`accept`-park **already exists** and is exposed to the
  language in both backends; `tcp_echo.velo` proves it. The one real gap is
  **raw-stream vs framed** socket I/O — the existing `sock_recv`/`sock_send`
  speak Velo's length-prefixed protocol, and HTTP needs raw bytes. That gap
  (S1) is the only C/engine slice, and it is moderate, not a big missing
  primitive.
- **Layer split:** one narrow C slice (raw `sock_read`/`sock_write`); everything
  else — parser, writer, router, server driver — in `domain.velo`
  (`http.velo`). No `@extern`, no TLS (Nginx terminates).
- **v1 scope:** HTTP/1.1 request parse, single handler, small status set,
  `Connection: close`, one task per connection under a `Domain`, POSIX-only.
  Deferred: keep-alive, chunked, HTTP/2, TLS, WebSockets, `bytes`.
- **Foreseeable gaps:** raw I/O (G1, closed), read bounds/accumulation (G2,
  closed), `str.split` (G3, closed), `bytes` deferred (G4, still deferred),
  accept-loop spawn cap (G5, CONFIRMED not a gap — live-child bookkeeping,
  verified with 200 sequential connections), slow-client timeout (G6, still
  open — no timed `sock_read`, S1b), listener teardown (G7, closed —
  `serve` closes it whenever the accept loop exits).
- **Readiness (gitea #241) AS LANDED:** `serve` had no hook between its own
  `listen()` and the first `accept()` a caller could observe, so every
  `native_http_serve_*` codegen-parity case and `examples/http_hello.velo`
  carried a bounded 10×20ms connect-retry instead of the `Chan[int]`
  ready-signal shape every OTHER loopback case in the tree uses (see
  `docs/loopback-tests.md`). Shipped as a SIBLING entry point,
  `serve_ready(port, h, ready: Chan[int], max_conns=0)`, rather than an
  optional `ready` parameter on `serve` itself: a `Chan[int]` default IS
  spellable (`ready: Chan[int] = Chan()`, evaluated fresh per call, no
  boxing) and type-checks fine, but native codegen's `spawn`/sync-call
  gates require EVERY parameter of an async callee supplied explicitly —
  a call that omits a defaulted argument declines with no crossing form
  at all, which would have broken every EXISTING `spawn serve(port, h,
  max_conns) inside d` call site's native lowering the moment `serve`
  grew a fourth parameter. `serve_ready` sends the bound port on `ready`
  the instant `listen()` returns, exactly once, before the first
  `accept()`; `serve` stays byte-for-byte the same signature, a one-line
  wrapper around the same shared accept loop (`_serve_loop`, module-
  private, `spawn`ed by both — never sync-called: forwarding the
  `Handler`-typed `h` through a plain sync call declines natively today,
  a real, narrower gap than gitea #242's `Chan[T]` one, filed as gitea
  #248 rather than widened inside this slice). Converted: the 4
  `native_http_serve_*` cases whose server is `serve` (dispatch/
  malformed/oversize/max-conns) plus `examples/http_hello.velo`, all now
  `recv`-gated with no retry loop; the six PRE-EXISTING retry-loop
  siblings (`native_http_serve_incomplete_no_hang` and friends) are
  untouched, same as `docs/loopback-tests.md` always intended. New pin:
  `native_http_serve_ready_signal` — spawns `serve_ready` in a Domain
  with a channel, the client `recv`s the port and connects once, and a
  `len(ready) == 0` check (INSIDE the Domain — a channel's pool cell is
  freed at its owner's drain-join, so any use after declines natively)
  proves the signal fired EXACTLY once. No TLS twin: `http.velo` has no
  `serve_tls` at all (the classifier's own hand-written accept loop is
  a different, TLS-terminating pattern entirely — see this doc's own
  DEC-HTTP-4 discussion), so there was nothing to give the same signal.
- **Ladder:** S1 raw I/O → S2 split → S3 parser → S4 writer → S5 server
  driver, ALL SHIPPED → (S6 routing) → (S7 deferred). Four core slices
  delivered a curl-able server — a `Handler` protocol stands in for
  DEC-HTTP-4's "single `handle(req) -> Response`" wording (a bare function
  value cannot cross the per-connection spawn natively, #76 residue; a
  protocol value already can, with no new machinery) — see S5's own row
  for the full decision and its recorded delta from the classifier dream's
  hand-written accept loop.
- **Effort:** a **clean medium epic**. Unlike the #72 plan, it does **not**
  hinge on a big missing TCP primitive — the primitive is present and proven.

---

## 9. gitea #307: HTTP graceful stop (SHIPPED)

**The ask (issue text):** `serve`/`serve_ready` loop on `accept` until the
process dies. Add a graceful-stop mechanism that stops accepting new
connections, lets in-flight requests finish within a bound (a drain
deadline), closes idle keep-alive connections, and returns. Five pins named
explicitly: a request in flight completes after stop; a new connection after
stop is refused; stop with a stuck handler returns after the drain deadline;
both backends; no fd leaks (#246 discipline).

**API chosen: two trailing defaulted parameters, not a new entry point.**
`serve`/`serve_ready` both gain `stop: Chan[int] = Chan()` and
`drain_timeout: int = default_drain_timeout_ms`, appended after
`write_timeout` on the SAME shelf `read_timeout`/`write_timeout` already
occupy (R52/R58/now R60; the PARAMETER stays unsuffixed like its two
siblings, only the DEFAULT CONST carries `_ms`, review Should-fix — a first
draft spelled the parameter `drain_timeout_ms` too, naming.md R60's own
text records the correction). Considered and rejected:

- **A new `serve_stoppable`/`serve_until` entry point**, mirroring how
  `serve_ready` itself is a sibling rather than an added parameter on
  `serve`. Rejected because the REASON `serve_ready` is a sibling (gitea
  #241: at the time, no arity-preserving way existed to add `serve` a new
  parameter without breaking every existing `spawn serve(...) inside d`)
  no longer holds for a SCALAR default (gitea #251 fixed the root cause)
  — and, newly PROVEN by this slice, not for a CONSTRUCTOR-valued one
  either (`Chan()`): a throwaway probe program with an existing `spawn
  consumer() inside d` omitting a trailing `stop: Chan[int] = Chan()`
  parameter emits and runs identically on both backends, with no change
  needed at the existing spawn site. `serve_ready` stays a sibling for a
  DIFFERENT, still-valid reason (a readiness signal is a one-shot startup
  event with its own dedicated entry point already; conflating it with a
  capability every caller plausibly wants, like graceful stop, would make
  a stop-only caller also reason about a channel it never reads) — but
  that is an API-shape choice now, not a lowering limitation, and
  `serve`'s own docstring says so explicitly rather than repeating the
  now-stale #241 claim verbatim.

**Mechanism: a timed `accept` + a non-blocking `len(stop)` peek, in ONE
`Domain`.** The obvious shape for checking a channel without blocking the
accept loop — spawn the blocking accept as its own task, `select` it
against a `stop`-watcher future — hits a real wall: an explicit `spawn`
always MOVES a `Socket` argument into the child's own pool (gitea #110), so
a NEW `_do_accept(listener)` spawned every loop iteration would move
`listener` away on its first call, leaving nothing to accept on the next
(the hidden sync-call-to-async crossing's own BORROWED-socket admission,
gitea #284, is specific to that ONE crossing — not to an ordinary `spawn`).
So the accept itself must stay INLINE in `_serve_loop`'s own body, which
means it needs its own notion of "come back soon even with nobody
connecting" — hence `accept(s, timeout=<duration>)`, below, unaffected by
everything that follows in this section.

**REVISION (review round, before this landed): the FIRST shipped version of
the stop-check itself was wrong, and was replaced before merge.** That
version raced a one-shot `_wait_stop(stop) -> int: return recv(stop)`
watcher, spawned once, against a 1ms `select` timeout arm every loop
iteration — reasoned at the time to "resolve near-instantly either way".
**MEASURED instead to cost real park time**: a `select` timeout arm
genuinely parks for its duration rather than returning immediately, so 300
sequential connections against `serve_ready(..., 300)` went from 5.6ms to
394ms native (~70x) and 22.6ms to 412ms on the VM (~18x) — capping the
accept loop at roughly 750 connections/second regardless of `max_conns` or
whether `stop` was ever used at all. The fix, caught in review before this
ever shipped: `len(stop) > 0` — a non-blocking peek at how many values are
queued on a channel (docs/lang/README.md's `len()` section), the SAME
primitive `native_http_serve_ready_signal` already pins via `len(ready) ==
0` — checked once per loop iteration, consuming nothing, costing nothing.
This deletes `_wait_stop` and the whole watcher entirely: there is no
future to race, so no `select`, no second task, and (see below) no
self-unblock step either. The now-shipped mechanism:

- **Every iteration:** `if len(stop) > 0: stopping = True`, then (if not
  stopping) `accept(listener, timeout=_accept_poll_interval_ms)` — a quiet
  listener still returns control periodically, which is what makes the
  `stop` check periodic rather than one-shot.
- **The moment the loop exits, for EITHER reason** (`stop` fired, or
  `max_conns` was reached): `close(listener)`, immediately — review Should-
  fix: the FIRST version closed the listener only after the join, which let
  the kernel keep completing handshakes into the listen backlog for the
  entire `drain_timeout` window; moving the close to loop-exit time refuses
  a new connection from the instant the loop stops accepting, DURING the
  drain, not only once the whole call has returned.
- **On `stop`:** `time.sleep(drain_timeout)` (every in-flight handler runs
  completely untouched during the sleep — no cancellation pressure at all,
  so a request already being answered finishes exactly as it would without
  `stop`), then `d.cancel()` cooperatively ends whatever is STILL outstanding
  (a stuck handler; an idle keep-alive connection). The sleep is
  UNCONDITIONAL — a graceful stop always costs the full `drain_timeout`,
  even with nothing in flight to wait for; a scope choice (the mechanism
  bounds the wait, it does not minimise it), now said explicitly in
  `_serve_loop`'s own docstring rather than left implicit.
- **On `max_conns` reached WITHOUT `stop` ever firing:** nothing special at
  all — `stopping` is still `False`, so the drain branch above never runs,
  and the join is the pre-#307 UNBOUNDED one every existing `max_conns`
  caller already relies on. The superseded `_wait_stop` design needed a
  self-send-on-`stop` here specifically to unblock its own watcher (which
  would otherwise park on `recv(stop)` forever and hang the join); `len()`
  never parks, so there is nothing to unblock and the special case is gone
  along with the watcher.

Since there is no watcher task, the question of whether it needs its own
NESTED `Domain` (to be cancelled independently of the connection handlers)
never arises — one domain, no second task, no per-child cancellation
question at all.

**A connection must be ACCEPTED, not merely TCP-connected, to count as
"in flight."** A connection sitting in the kernel's listen backlog when
`stop` fires (not yet `accept()`-ed at the application layer) is fair game
to drop — the SAME posture an ordinary `close(listener)` always had. This
surfaced as a real flake while validating the pins: a probe that signalled
`stop` the instant a client's `connect()` succeeded at the socket layer (no
margin at all) raced the server's own `accept()` and sometimes won, dropping
a connection the test meant to prove was "in flight." Every pin below
signals over a CHANNEL once the state that matters has genuinely been
reached (the client has WRITTEN its request, or read its full response) and
only then triggers `stop`, with a fixed margin comfortably larger than
`_accept_poll_interval_ms` (200ms) for `accept()`/`close(listener)` itself
to have run — the same posture `native_http_serve_slow_client_408_then_
healthy` already takes (an explicit, deterministic bound rather than a bare
wall-clock race).

**`stop` must be SENT ON, never CLOSED.** `len()` reports only values
currently QUEUED; a closed-and-drained channel reads `0` forever, so a
caller that closes `stop` instead of sending on it will silently never
trigger graceful stop — no fault either (unlike the `_wait_stop` design's
own `recv(stop)`, which would have faulted on a closed channel, review-
caught as a second defect the `len()` redesign also happens to remove).
Documented in `_serve_loop`'s own docstring.

### `accept(s, timeout=<duration>)` — the one new backend surface

Mirrors `sock_read`/`sock_write`'s timed-park addition (gitea #193/#306,
naming.md R52/R58) as closely as the shape allows, extended rather than
duplicated a third time (R60): the parser needed no change (the `timeout`
keyword's `parse_call_arg` widening was never specific to which builtin
follows); typecheck.c's accept arm grew the identical optional-kwarg/
duration-type check. The one deliberate divergence from sock_read/write:
`accept`'s PLAIN, 1-argument form is byte-for-byte UNCHANGED — still
infallible, a genuine `accept(2)` failure still FAULTS, exactly as it always
has (unlike sock_read, which was ALWAYS fallible from its own introduction,
`accept` predates this slice with many existing non-fallible callers across
the tree, examples and stdlib alike; making it unconditionally fallible
would break every one of them for no benefit this issue asks for). Only the
NEW 2-argument form parks with a deadline and returns `Socket ! IoError`,
where the deadline expiring (`VELO_ERROR_SOCKET_ACCEPT_TIMEOUT`, types.h) is
the ONLY catchable value — a real `accept(2)` failure stays a fault even in
the timed form.

VM: reuses `vm_state_t`'s existing `io_deadline_ns` field (armed/read/
cleared by `VELO_OP_SOCK_READ`'s own timed arm already) rather than adding a
second one — a task can only be parked on ONE timed IO_WAIT at a time, so
there is nothing for the two opcodes to disagree about sharing it. A new
`VELO_SOCK_ACCEPT_ARG` macro (the bit-0 idiom
`VELO_SOCK_READ_ARG` uses) says whether the timeout may be None.

Native: a dedicated `emit_async_socket_accept_timeout_park_into`, gated by a
new `task_has_timed_accept`/`velo__acc_deadline` struct member — SEPARATE
from `velo__read_deadline` (a task could in principle hold both a timed read
and a timed accept) but REUSING the existing `velo__acc_sock`/`velo__acc_
armed` capture pair the untimed accept/`sock_recv` already share (`node_is_
socket_park` matches "accept" by NAME regardless of arity, so the capture
mechanism is already shape-agnostic; only the deadline is new). On success
the SAME `velo_cg_sock_accept` helper runs unchanged, its result wrapped
into the union's `.velo__ok` slot inline — no new per-program EU wrapper
function was needed (unlike `sock_read`'s `velo_cgsock_read_eu`), since the
genuine-failure path never needs to build an `IoError` here at all.

### Pins

Five `native_http_stop_*` cases (`tests/lang_cases/codegen/`), each
isolating one clause: `_inflight_completes`, `_refuses_new_connection`
(review-widened to check REFUSAL both DURING the drain window and after
`serve_ready` returns, not only the latter — a second client waits past
`_accept_poll_interval_ms` before attempting its own connect while the
first connection's handler is still draining), `_stuck_handler_drain_
deadline` (review Should-fix: its client scores a clean close and an
`IoError` SEPARATELY, `1` vs `2` — folding them into one code let the pin
pass even with `d.cancel()` entirely removed, since the client's own 5s read
timeout also raises an `IoError`; planting that removal is this pin's own
teeth-check), `_closes_idle_keepalive`, `_no_fd_leak` (the `/proc/self/fd`
before/after-equality pattern `native_file_spawn_move_closes_at_child_
exit`, gitea #246, already established). Plus `error_accept_timeout_
requires_duration` (typecheck.velo), the accept twin of the existing
sock_read/sock_write duration-type pins. All five HTTP cases were
validated end to end — both backends, and under `tools/parity-asan.sh` —
before being written into the suite, and again after the review round's
redesign; see each case's own docstring for its exact synchronization
(channel-based, never a bare racing `sleep`, for the reason above).

**Residue, reported rather than fixed in this slice:** an independent
design iteration (abandoned before the `len()` mechanism was even reached)
tried giving a `Handler` struct `Chan[int]` FIELDS so a test could
synchronise against the handler's own method body directly, rather than a
sibling free task. It declined natively — a struct METHOD's own `send`/
`recv` appear to sit behind a narrower native-lowering gate than a free
task's identical call, an orthogonal, unfiled gap this issue did not
create and is not scoped to fix (the FIX-don't-go-around rule applies to
gaps blocking the issue at hand; this one did not block #307, since the
free-task-signal design above works and ships). Worth its own gitea issue
with the shape that declined (a struct method calling `send(self.field,
...)`/`recv(self.field)` where the field is a `Chan[T]`) so a future
attempt at the same idiom does not have to rediscover it.

## 10. gitea #363: binary (`bytes`) request and response bodies

**Status: S1 LANDED (2026-10-13) -- every recommendation below is
IMPLEMENTED, and the user CONFIRMED all DEC-363-1..7 recommendations
(2026-10-13). Each `DEC-363-n` keeps its options for the record.**

**What is already true (measured, master 0029e592).** `str` is a
length-counted, binary-tolerant byte buffer on both backends
(docs/bytes-design.md section 1), and every byte of the HTTP read path is
byte-exact: `read_request`/`read_request_tls` accumulate `sock_read`/
`read_tls` output (a NUL or `\xff` survives), `Content-Length` is compared
against `len()` (a BYTE count), the chunked decoder slices by byte offset,
and the keep-alive/pipelining leftover is a byte slice. So a binary UPLOAD
already arrives intact in `Request.body` -- what is missing is the TYPE: a
handler that wants `bytes` has no spelling for it beyond knowing that
`req.body.encode()` is the identity. The WRITE side is a real gap:
`Response.body` is `str`, and the only `bytes` -> `str` bridge is
`decode()`, which validates UTF-8 (`\xff` is an error), so a handler holding
a `bytes` image/model/gzip body cannot return it at all. `httpclient`
(gitea #160) has the same two halves: `ClientResponse.body` is a lossless
`str`, and `request`'s `body` (and the whole request wire) is `str`.

**Non-goals.** No new `bytes` -> `str` bridge (a lossless "reinterpret"
conversion would punch a hole through `decode()`'s validation, the line
DEC-B-* drew on purpose); no change to any existing `str` surface or its
wire output; no boxing (the new fields are ordinary static `bytes` /
`List[bytes]`, the same `CT_STRING` representation `str` already lowers
through).

- **DEC-363-1 -- how a handler receives a binary body.**
  (a) A new `Request.body_bytes: bytes` field filled on every parse -- a
  second copy of every body (up to `max_body_bytes`, 1 MiB) for the common
  text handler that never reads it. (b) `Request.body: bytes`, with
  `.decode()` for text -- breaks every existing handler (`req.body ==
  "..."`, `req.body.split(...)`) and makes the text case fallible.
  (c) Keep `Request.body: str` and add a free task
  `request_body_bytes(req: Request) -> bytes` (`req.body.encode()`, the
  identity: the same bytes, never fails).
  **Recommend (c):** zero storage cost, source-compatible, and it states
  in the API what is already true on the wire. A free task, not a method:
  the module's own "A FREE-TASK API, NOT STRUCT METHODS" convention
  (`header_get(req, name)`).

- **DEC-363-2 -- how a handler returns a binary body.**
  (a) `Response.body: bytes` -- breaks every handler and `response(...)`
  call. (b) A lossless `bytes` -> `str` bridge -- refused above.
  (c) Three trailing, DEFAULTED fields on `Response`: `body_bytes: bytes =
  b""`, `chunks_bytes: List[bytes] = []`, `binary: bool = False`, plus two
  constructors: `response_bytes(status, body: bytes)` (`Content-Type:
  application/octet-stream`, override with `response_set_header`) and
  `response_stream_bytes(status, chunks: List[bytes])` (chunked, same
  content type). When `binary`, `body_bytes`/`chunks_bytes` replace
  `body`/`chunks` exactly as `chunked` already picks `chunks` over `body`.
  **Recommend (c):** the defaults keep the 6-argument positional
  `Response(...)` spelling (and every existing constructor) compiling
  unchanged; the explicit flag is needed because an EMPTY binary body is a
  legal response distinct from "not binary".

- **DEC-363-3 -- serialization and the write path.**
  (a) A new `serialize_response_bytes(r, keep_alive, head) -> bytes`
  renders EITHER kind of `Response` (the head is the same text
  `serialize_response` renders, `.encode()`d; a text body is `.encode()`d
  too), and EVERY writer this module owns (`write_response`,
  `_write_response_conn`, `write_response_tls`) goes through it and the
  `_bytes` I/O twins (`sock_write_bytes`/`write_tls_bytes`) -- one write
  path for both kinds, so the two can never drift. `serialize_response`
  (`-> str`) keeps its exact output for a text `Response` and FAULTS on a
  `binary` one (its result type cannot carry the body; a silent drop or
  a lossy render would be a wrong answer). (b) Each writer branches on
  `r.binary` between the old str path and a new bytes path -- two write
  paths per transport. **Recommend (a).** The cost is one extra copy of a
  text body per response (`encode()`), on a path that already copies it
  into the serialized buffer.

- **DEC-363-4 -- Content-Length, chunked framing, keep-alive.** Over bytes
  exactly as over str, because `len()` is a byte count on both:
  `Content-Length: len(body_bytes)`, a chunk's size line is
  `format(len(piece), "x")`, an EMPTY piece is skipped (it would be the
  terminator, the #196 S3 response-splitting rule), `HEAD` drops the body
  but keeps the length. Keep-alive accounting is all on the READ side
  (leftover bytes after one request) and is unchanged. For the
  direct-`Socket` incremental writer, add `write_chunk_bytes(s, data:
  bytes, write_timeout)`, the twin of `write_chunk` (same empty-chunk rule;
  `write_response_chunked`/`write_chunk_end` carry no body and need no
  twin). **Recommend: as stated** -- no new knobs.

- **DEC-363-5 -- the TLS twins.** `write_response_tls` takes the DEC-363-3
  path (`serialize_response_bytes` + `write_tls_bytes`, its partial-write
  loop and cumulative deadline unchanged, now slicing `bytes`);
  `read_request_tls` is unchanged (`request_body_bytes` covers it).
  **Recommend: as stated.**

- **DEC-363-6 -- `httpclient` symmetry (gitea #160).** Receive:
  `response_body_bytes(r: ClientResponse) -> bytes` (DEC-363-1's twin;
  `ClientResponse.body` stays `str`). Send: `request_bytes(method, url,
  headers, body: bytes, timeout_ms, ca)` and `client_request_bytes(calls,
  replies, method, url, headers, body: bytes, timeout_ms, ca)`; the request
  WIRE becomes `bytes` internally (`_Prep.wire`, `_write_all` over
  `sock_write_bytes`/`write_tls_bytes`) and the existing `str` `request`/
  `client_request` `.encode()` their body into the same path -- the
  server's one-write-path argument again. **Recommend: as stated.**

- **DEC-363-7 -- names.** The `_bytes` suffix of naming.md R64
  (`sock_read_bytes`): `request_body_bytes`, `response_bytes`,
  `response_stream_bytes`, `serialize_response_bytes`,
  `write_chunk_bytes`; `httpclient.response_body_bytes`, `request_bytes`,
  `client_request_bytes`; fields `body_bytes`/`chunks_bytes`/`binary`.
  **Recommend: as stated** (one naming.md entry, R81).

**S1 (one slice, both backends):** everything above. **Pins** (codegen
parity: VM == native, absolute expected values), every body containing a
NUL and a `\xff`: a `serve_ready` loopback whose handler answers
`response_bytes(request_body_bytes(req))` for a POSTed binary body (echo),
twice on ONE keep-alive connection; a `response_stream_bytes` reply decoded
by the client; `serialize_response_bytes` exact-bytes and `HEAD`
(Content-Length kept, body dropped); `serialize_response` on a binary
`Response` FAULTS; `write_chunk_bytes`; the TLS twin
(`write_response_tls` of a binary body read with `read_tls_bytes`); the
`httpclient` round trip (`request_bytes` up, `response_body_bytes` down)
over plain TCP against the stdlib server. All loopback pins use `listen(0)`
+ the `Chan[int]` ready signal (docs/loopback-tests.md).

**S1 as landed.** As designed, with one deviation in the httpclient
factoring: DEC-363-6's "the `str` `client_request` encodes its body into the
same path" is NOT a forward to `client_request_bytes` -- a `List` parameter
(`headers`) forwarded into a task that itself parks (`send`/`recv`) is
outside the C backend's read-only forwarding proof (`call_forward_target`
refuses an effectively-async callee, codegen.c), and the forward declined
every native caller of `client_request` (review Blocker). The two are
siblings over `_prep` + a new `_await_reply(replies, id)`; `request` ->
`request_bytes` does forward (that callee does not park directly).
`serialize_response_bytes` renders a TEXT response as
`serialize_response(...).encode()`, so the text body renderer stays one
copy. Pins
(`tests/lang_cases/codegen/`, all VM == native with an absolute value):
`native_http_bytes_serialize` (10 exact checks), `native_http_bytes_
serialize_str_faults`, `native_http_bytes_keepalive_echo` (106: one
connection, two binary echoes and a binary stream), `native_http_bytes_
write_chunk` (111, plus the public `write_response` of a binary body),
`tls_http_bytes_round_trip` (11), `httpclient_bytes_
loopback` (9, including the session's reuse), `httpclient_bytes_tls` (11).
`serialize_response`'s head moved into `_response_head`, the one copy both
renderers share. Residue seen while writing the pins (pre-existing, not
http.velo's): a `return <call>` or an `if <call> == x:` whose callee PARKS
declines natively (`the callee has no plain symbol`, codegen_gate.c) --
the pins bind the call's result to a local first, as the existing http
pins already do.

## gitea #133: protocol dispatch into an async method (CLOSED)

S5's stopgap above declined the shape. This is the root fix, and the one
structural fact worth carrying forward is why it is NOT a change to the
dispatch thunk.

**The thunk cannot be the thing that parks.** `emit_native_dispatch_helpers`
writes one ordinary C function per (protocol, method) — a `switch` on the
receiver's tag forwarding to a concrete `velo_user_<S>___S___<m>`. A plain C
function has no state machine to resume into, so it can neither await nor be
awaited. Threading the caller's nursery, future pool and arena into it so it
could spawn-and-return-a-future was weighed and rejected: the arms differ in
the CHILD TYPE, so nothing folds, and the only gain would be code size.

**So the call site parks, and the tag only selects.** The lowering is the
existing sync-call-to-async pipeline with its SPAWN half wrapped in a switch
(`lower_native_proto_dispatch_spawn`, codegen_async_spawn.c):

```c
{
    velo_cgproto <fut>___I___dsp = <receiver>;          /* hoisted once */
    if (<dsp>.velo__obj == NULL) { fault; goto terminate; }
    switch (<dsp>.velo__tag) {
    case <struct index>:
        <the ordinary spawn block, self = (struct velo_user_<S> *)<dsp>.velo__obj>
        break;
    ...
    default: fault; goto terminate;                     /* the thunk's own */
    }
}
```

Everything after it — the synthetic future temp, the await park, the state
counting, the owner shape, the nursery join — is shared unchanged, which is
why from the awaiting side a dispatched async call is indistinguishable from a
direct one. The receiver is hoisted into a block-local temp because it is read
twice (tag, then obj) and must not be evaluated twice. The `obj == NULL` check
mirrors the thunk's, for the thunk's reason: a `None` struct widened into a
protocol keeps its implementor's real tag with a NULL obj, so testing `obj` is
what covers both `None` forms.

**DEC-133-1: the dispatch is async-shaped as a WHOLE whenever ANY reachable
implementation parks.** Every arm spawns its implementation's `_run` machine,
a NON-parking one included — that implementation simply runs to completion
inside its first slice and the caller's await finds the future already ready.
The alternative (a per-arm split: plain call + inline fulfil for the sync arm,
spawn for the async one) would need a second, hand-written result hand-off
beside `lower_child_future_fulfill` for every crossing shape — two copies of
the crossing rule on two axes, the drift class the named-predicate rule exists
to prevent. A consequence worth naming: a non-parking implementation reached
by such a dispatch becomes CHILD-shaped (`spawn_graph_scan` records the
implicit spawn edge for it too) and so gets a `_run` machine beside the plain
symbol #53 already gives a spawned-but-sync body. Pinned by
`native_protocol_dispatch_mixed`.

**One predicate per question, and the gate/emitter halves read the same one.**

| Name | Says | Read by |
|---|---|---|
| `proto_dispatch_impls` (codegen_classify.c) | THE membership rule: the (struct, method) pairs a dispatch reaches — every struct that PROVIDES the slot (`struct_provides_slot`: name AND ctypes), capped at `VELO_CG_MAX_PROTO_IMPLS` | the shape test, the gate, the spawn graph, the switch emitter |
| `node_is_proto_async_dispatch` (codegen_classify.c) | the SHAPE: a protocol-receiver method call at least one of whose implementations is async_eff | `node_is_async_user_call`, `node_has_async_call`, `spawn_graph_scan`, `lower_native_async_call_root`, `call_to_async_ok` (the shape test feeding admission) |
| `proto_async_dispatch_ok` (codegen_classify.c) | the ADMISSION: the receiver's protocol is boundary-copyable, and EVERY implementation clears the per-callee fences | `call_to_async_ok` |
| `async_callee_fences_ok` (codegen_classify.c) | the per-CALLEE half of the sync-call-to-async ruling, receiver-crossing excluded — extracted so the protocol arm runs it once per implementation instead of re-inlining it | `call_to_async_ok`'s velo arm, `proto_async_dispatch_ok` |
| `lower_native_async_call_root` (codegen_async_spawn.c) | the one spelling of "lower a root's spawn half", static callee or tag-selected | all three root emitters |
| `protocol_decl_dispatch_ok` (codegen_native.c) | `protocol_dispatch_ok`'s rule from the protocol DECL — so the THUNK is written for exactly the pairs whose plain call sites are admitted | `protocol_dispatch_ok`, `emit_native_dispatch_helpers` |

`protocol_dispatch_ok` SURVIVES, narrowed: it is no longer "a parking protocol
method does not dispatch" but the plain-call question alone — a NESTED protocol
call has nothing but the thunk to reach, and the thunk cannot be written. The
emitter now SKIPS exactly those thunks (previously it emitted one
unconditionally, so a program that declined at the gate still carried an
uncompilable helper in principle). The two use deliberately different
membership rules: the gate's walk uses `struct_satisfies_protocol` (by NAME,
the conservative superset the boundary walk uses, so it only declines more),
the switch uses `struct_provides_slot` (name AND ctypes, exactly the `case`
arms it writes).

**Measured: no admitted program's emission moved.** `--emit-c` output is
BYTE-IDENTICAL before and after across all of `examples/` + `apps-velo/` +
`modules/` (209 programs, 0 differing), and for an all-sync two-implementation
protocol specifically (`native_protocol_dispatch_all_sync_plain`).

**What this did NOT unblock — BOTH FENCES HAVE SINCE LANDED as gitea #90
(`6afa73e4`, `3fd914f6`); `serve` with a parking `Handler` now lowers, and
`native_http_serve_handler_parks` pins the whole accept loop running
natively.** The two fences had nothing to do with protocols — both were
measured to decline a DIRECT `s.handle(req)` on a concrete receiver
identically:

1. **`-> Response` is a native-struct RESULT.** ~~`call_to_async_ok` admits
   only a scalar / enum / str / error-union / `@extern`-handle result.~~
   **LANDED, gitea #90 part 1 (`6afa73e4`)** — see the section below.
2. **`req: Request` is a mutable BY-REF argument.** ~~The VM runs the blocked
   call against the caller's own `Request` IN PLACE while a spawn hands the
   child a deep COPY, so admitting it needs the same read-only proof
   `node_uses_recv_beyond_reads` discharges for `self`.~~ **LANDED, gitea #90
   part 2 (`3fd914f6`)** — the read-only proof is exactly what discharges it,
   and it is now ONE predicate (`param_is_read_only`) read by both the
   receiver fence and the argument fence.

## gitea #90 part 1: a native struct RESULT crosses the sync-call-to-async await

**The fence that moved, and the argument that moved it.** `call_to_async_ok`
used to admit only a scalar / enum / str / error-union / `@extern`-handle
result from an async callee, on the ground that "a spawn deep-copies the
struct while the VM shares the blocked caller's reference". That difference is
only OBSERVABLE if the caller can also reach the returned object — and it
cannot, because nothing of the caller's reaches the callee by reference in the
first place. The named predicate that says so is
**`async_call_inputs_alias_free`** (codegen_classify.c): the receiver is used no
further than an immutable field read (`node_uses_recv_beyond_reads`), and
every argument is immutable-shareable (scalar/enum/str) or an `@extern` handle
passed unchanged on both backends. It runs BEFORE the result fence, and the
ORDERING IS THE CITATION — a callee nothing of the caller's reaches can only
return a value it built itself.

That argument is not new with #90; it is what has been carrying the str result
and (since gitea #107) the fallible `-> T ! E` whose ok half is a struct.
This slice only stops treating a PLAIN struct result as a different question
from a struct inside a union.

**The admission is a predicate, not a ctype test.**
`struct_decl_crosses_boundary_ok` — the DECL-level twin of what
`domain_await_ok` asks of a spawn's awaited result — is the one both now read,
so the two cannot drift into disagreeing about which structs a boundary takes.
A struct with a field no `velo_cguser_copy_<T>` can deep-copy (a `List` of
`List`, a handle field) still declines, by name, and
`native_sync_call_struct_uncopyable_declines` pins exactly that.

**The emitter needed no change.** A CT_STRUCT await result already took the
by-ref arm (`boundary_value_is_byref` → `emit_await_region_read`, the same
`{value, region}` pair a spawn's annotated `await` reads, adopted into a
region the owner owns before the child's arena dies). The whole slice is the
gate plus its pins.

**Pinned by** `native_sync_call_struct_result` (direct call),
`_method` (concrete receiver), `_dispatch` (the #133 protocol switch, one
fence discharge per implementation), `_byref_fields` (a result struct holding
a `str`, a `List[int]` and a `Tensor` — the deep copy, not a flat memcpy),
`_chain` (bind-then-return, two await boundaries in a row) and
`_uncopyable_declines`; all six with ABSOLUTE values through
`assert_codegen_value`, because a copy both backends perform from one
predicate is exactly the shape that produces a wrong answer they SHARE. The
system fixture `extern_complex_callee_native_ret.velo` — which used to pin the
decline and asked a future widener to re-read it — is RETARGETED to the
admitted shape (a VM `_runs` row, an `--emit-c --check` `_compiles` row, and
the runtime-extern parity leg that compiles and RUNS the native side).
`tools/parity-asan.sh` is clean over every one of them.

## gitea #90 part 2: a READ-ONLY by-ref struct ARGUMENT crosses too

**The claim that had to be settled.** The old fixture
`tests/system/scripts/extern_complex_callee_native_arg.velo` argued the fence
had to be on the TYPE, "because 'the body reads only' is a whole-program
property the gate cannot check at the call site". It is not whole-program and
the gate can check it: `call_to_async_ok` already RESOLVES the callee
declaration (every other per-callee fence needs it), and the read-only walk is
TOTAL over that body — it refuses ANY mention of the parameter and carves out
exactly one shape, `<param>.<field>` where the field's own type is
immutable-shareable. "The body passes it to something that might write" is
therefore not a hole: passing the bare name IS a mention.

**One predicate, two readers.** `node_uses_recv_beyond_reads` is renamed
`node_uses_binding_beyond_reads` (it was never keyed on the spelling "self" —
a `def bump(me)` defeated the version that was) and the entry point is
**`param_is_read_only(decl, prm)`**, read by the RECEIVER fence and by the
STRUCT ARGUMENT fence. The generalisation is real rather than cosmetic: with
`param_is_read_only` neutered, the pre-existing receiver pin
(`test_codegen_async_method_receiver_declines`) fails alongside the four new
argument pins.

**A struct argument must also CROSS.** Read-only is necessary, not sufficient:
the spawn pack deep-copies the struct with the generated
`velo_cguser_copy_<T>`, so the argument is additionally keyed on
`struct_crosses_boundary_ok` — the same predicate a plain `spawn`'s struct
argument is keyed on. The two refusals are kept apart by NAME, because they
are different questions with different fixes.

**What stays declined, and why it is not simply unbuilt work.** A
list / set / dict / `Tensor` argument PASSED DIRECTLY (not as a struct field)
still declines. The read-only proof does not generalise to a BARE container
parameter STRUCTURALLY: it has no name-shaped position to fall into any
admitted form — `len(xs)`, `xs[0]`, `for x in xs` are all uses of the
parameter's OWN bare name, and the by-ref-FIELD forms gitea #155 added are
all keyed on `<name>.<field>` (a struct's field) or a FORWARDED field, never
on a container that IS the parameter. A `Handler`'s `req.headers` — a
`List[Header]` FIELD of the `Request` struct argument — is exactly the case
#155 closes: `req.method` / `req.path` / `req.version` / `req.body` (`str`)
were already admitted, and `req.headers` now is too, when read only by
iteration/`len()`/index (`native_http_serve_handler_byref_field_admitted`,
formerly `_declines`); WRITING through it (`.append()`, an index-write) is
unaffected and still declines
(`native_http_serve_handler_byref_field_writes_declines`).

**Pinned by** `native_sync_call_struct_arg` (2407, and the caller reads its
OWN field back after the call), `_method` (207 — the receiver and the argument
judged by the one predicate, reached twice), and three refusals whose teeth
are MEASURED divergences, not arguments: `_writes_declines` (a callee that
writes a field — with the fence down, `tools/parity.sh` says
`DIVERGE native='807' vm='808'`), `_returns_declines` (a callee that returns
the argument, writing NOTHING — `DIVERGE native='799' vm='9999'`, because on
the VM the caller got its own object back), and `_uncrossable_declines` (a
read-only callee whose struct cannot be deep-copied; gitea #454 later
admitted both `_writes` and `_uncrossable` by BORROW, see
docs/crossing-table-design.md). The `_returns` case is
also part 1's safety argument made concrete: the only way a returned struct
could alias the caller is through a parameter, and that is exactly what this
fence refuses. `tools/parity-asan.sh` is clean over all of them and over the
whole `serve` accept loop.

**gitea #170 AS LANDED — the read-only proof now sees THROUGH a plain sync
callee.** `param_is_read_only` used to admit exactly one shape,
`<param>.<field>` read of an immutable field; passing the parameter ON to
ANOTHER call was a bare-name mention and declined outright — which is
precisely what made `write_response_tls(c, r)` refuse: its body's only use
of `r` is `serialize_response(r)`, a bare forward. The rule now has a
second, RECURSIVE carve-out: `<name>` forwarded bare and positionally to a
PLAIN task (flat or dotted, never a method or a protocol dispatch — those
still fall through to the ordinary bare-name rule unchanged) counts as a
read when that callee's own corresponding parameter is — through the same
predicate, applied to the callee's own body — itself read-only. The
recursion is CYCLE-GUARDED and DEPTH-CAPPED (`CG_ROP_MAX_CHAIN`, 8): a
self- or mutually-recursive forwarding chain terminates by assuming a
re-entrant frame safe (the outer frame's own body scan is what actually
finds a write, if there is one), and a chain deeper than the cap is refused
rather than chased — the safe direction. A `mut`-declared parameter on the
forwarded-to callee refuses the forward even when its body never actually
writes: the DECLARATION is the caller-visible promise, not a property this
syntactic walk can disprove. A keyword argument, an omitted default, or an
arity mismatch on the forwarding call is declined BY NAME rather than
guessed, since the checker's own argument binder is not reachable from this
purely-syntactic walk.

**Pinned by** thirteen `tests/lang_cases/codegen/` cases prefixed
`native_sync_call_struct_arg_forward_*` (`_admitted`, `_writes_declines`,
`_mut_param_declines`, `_stores_declines`, `_returns_declines`,
`_chain_admitted`/`_chain_writes_declines` — a two-level forwarding chain,
`_parks_declines`, `_field_list_admitted` — forwarding a by-ref FIELD
rather than the whole struct (RETARGETED by gitea #155, below; formerly
`_field_list_declines`), `_kwarg_declines`, `_default_admitted`,
`_generic_admitted` — resolved through the monomorphized clone, never a
generic original, `_recursive_admitted` — the cycle guard's own teeth,
`_method_declines`) plus the real-struct
`_forward_http_response_admitted` case above. `tools/parity.sh` and
`tools/parity-asan.sh` are clean over every admitted shape (exit 0) and
decline (exit 3) on every refused one. Teeth: reverting `codegen.c` to
HEAD turns every `_admitted` pin's native side back to a decline (exit 3
under `tools/parity.sh`), and the pre-existing #90 part 2 pins are
untouched.

**gitea #155 AS LANDED — `write_response_tls`/`serialize_response`
ADMIT.** `serialize_response`'s body does not only read scalar/str fields
of its `r` parameter — `for h in r.headers:` reads `r.headers`, a
`List[Header]` field, DIRECTLY — which used to be exactly the by-ref-field
residue this section's "What stays declined" paragraph named for
`Handler`/`req.headers`. `node_uses_binding_beyond_reads` (the read-only
proof's one walker) gained a FOR/`len()`/INDEX-aware reading of a by-ref
`List` field: `for h in r.headers:` is admitted because every use of the
loop variable `h` is itself a scalar field read (`h.name`/`h.value`) —
the same two-model-agreement argument the field's own scalar/str reads
already relied on, applied one level down to the element a `for` extracts.
gitea #170's forwarding carve-out and this field rule COMPOSE without
either changing: `write_response_tls` forwards `r` bare to
`serialize_response` (#170), whose body's use of `r.headers` is now itself
proven read-only (#155), so `param_is_read_only` is satisfied end-to-end
and the whole call lowers. Confirmed directly: `tls_http_round_trip`
(`tests/lang_cases/codegen/`) — the real TLS+HTTP round trip
(`http.read_request_tls`/`write_response_tls` over a genuine loopback TLS
handshake, `tests/fixtures/tls/localhost.{cert,key}.pem`) — used to reach
`write_response_tls` only through an EXPLICIT `spawn ... inside d; await`;
it now reaches it through a BARE call, and `tools/parity.sh`/
`tools/parity-asan.sh` both report clean agreement (`'11'`) on the exact
same case. Widening `serialize_response`'s READ was the residue; a
WRITING handler (`.append()`/an index-write on a by-ref field) still
declines by the unchanged ASSIGN-target and plain-ATTR rules
(`native_http_serve_handler_byref_field_writes_declines`,
`native_sync_call_struct_arg_field_append_declines`) — #155 admits
READING a by-ref field, never mutating one.

**Pinned by** the retargeted `native_sync_call_struct_arg_forward_field_
list_admitted` and `native_http_serve_handler_byref_field_admitted` above,
`tls_http_round_trip`'s bare-call retargeting, and a dedicated sweep of
eleven new `tests/lang_cases/codegen/` cases prefixed
`native_sync_call_struct_arg_field_*` (`_iter_scalar_admitted`,
`_len_admitted`, `_index_admitted`, `_nested_list_admitted` — a by-ref
field two structs deep, `_loopvar_stored_declines`, `_alias_declines`,
`_append_declines`, `_element_parks_declines`, `_element_readonly_callee_
admitted` — #155 composed with #170 one level down a loop, `_tensor_
declines`) plus `native_http_serve_handler_byref_field_writes_declines`
and a dedicated `test_codegen_async_method_receiver_byref_field_len_
admitted` unit row (moved OUT of the pre-existing decline table in
`tests/unit/test_lang_codegen_*.c`, where `len(self.xs)` used to be the one
row only this fence's by-ref-read term declined). `tools/parity.sh` and
`tools/parity-asan.sh` are clean over every admitted shape and decline
(exit 3) on every refused one. Teeth: reverting `codegen.c` to HEAD while
keeping every new/retargeted test turns every one of them back to a
decline (measured: 9 failures, all and only the new/retargeted admitted
pins), and the pre-existing decline pins are unaffected.

**gitea #155 REVIEW FIX (a follow-up commit, same issue): "every use of
the loop variable is itself read-only" is necessary but was not
sufficient.** The FOR arm's first landing classified the container shape
and then returned straight out — the immutable-shareable-element branch's
`return false`, or the struct-element branch's recursion keyed on the
LOOP VARIABLE's own name — without ever checking the loop BODY for a
SIBLING mention of the ORIGINAL binding (`for it in rec.items:
mutate(rec)`, where the loop admits `it` cleanly but the body also
sync-calls a mutator on `rec` itself). A review confirmed this as a real
VM/native DIVERGENCE, not a theoretical gap. The precise rule, as fixed:
the loop body is walked for the ORIGINAL binding's name FIRST,
unconditionally, and only once that comes back clean does either
element-shape branch (admit outright for a scalar/str element, or recurse
keyed on the loop variable for a struct element) get to answer. Both
branches needed the same guard; one check, run before either, covers
both. See `src/velo/lang/codegen.c`'s `node_uses_binding_beyond_reads` FOR
arm and its own doc comment for the fixed rule in full.

**Other residue.** A protocol with more than `VELO_CG_MAX_PROTO_IMPLS` (32)
implementations declines the async switch by name; an all-sync protocol of any
size is unaffected (the plain thunk has no bound). A struct that satisfies a
protocol by NAME but not by ctypes is not dispatched natively at all — it
declines at the gate, as it did before.

## gitea #178: a sync call to a DOMAIN-OPENING callee lowers (CLOSED)

`async_callee_fences_ok` (codegen_classify.c — see the predicate table under gitea
#133) refused every callee that opens a `with Domain()`, unconditionally and
BEFORE the alias-freedom proof `async_call_inputs_alias_free` that #90 / #155 /
#167 / #169 / #170 / #171 narrowed for every other fence:

```
decline: serve@<line>: sync-call-to-async: callee opens a Domain (#60 slice 4)
```

For this design that is exactly `http.serve` — one long-lived `Domain` over an
accept loop — so `match serve(port, h, 1)` from a plain `main` declined, and
the only way to reach the driver natively was to spawn it into a wrapper
Domain and await it (`examples/http_hello.velo`'s `main`, which needs its own
Domain anyway to run a client task beside the server).

**THE PREMISE HAD EXPIRED.** The refusal was one item in the original sync-call
ruling's "the child fences `native_spawn_ok` carries, mirrored" list (commit
`ee772361`, August 2026). #60 slice 3 then made OWNER-ness and CHILD-ness
independent axes — the struct, terminate and spawn-site emitters carry them
separately — and `native_spawn_ok` itself stopped refusing a Domain-opening
target, which is what `spawn serve(...) inside d` has lowered on ever since.
The mirror was refusing a shape its own original admits. The same expired-
premise argument that removed the "a spawned child spawns at its own top level"
fence for the implicit-owner chain (#47) removes this one.

**THE GATE WAS THE WHOLE WORK.** The fence-lift probe (CLAUDE.md's gate-
widening discipline: delete the fence in a `tools/scratch_copy.sh` throwaway
and read the diagnostics) produced NONE — every shape emitted, compiled and
agreed with the VM on the first build. The callee's emission never depended on
how it is called: `task_is_owner_shape` keys on `task_has_domain`, so a
Domain-opening callee already carried its `velo__nursery` members, its Domain
emitter and its terminate sweep, and the implicit spawn edge the sync-call
lowering records (`cg_spawn_graph`'s `edge_call`) supplies the child-axis
members independently. The two compose, which is what slice 3 built.

**Semantics, unchanged from the VM's.** The caller awaits the callee's ordinary
future, and a `with Domain()` joins its children on every exit edge (the
Domain escape edge, backlog #42b), so that future is fulfilled only once the callee's
whole scope has closed. A fault in a child — or a grandchild — propagates
through that join and fails the caller on both backends. A deadline expiring
inside the callee is not a fault (DEC-FP-9): it cancels what is outstanding,
the block closes, and the call returns normally.

**What stays declined, and both are named** (the recursive cycle among
them until gitea #207 S2: the review-fix guard that stopped the gate's
own unbounded recursion declined a sync-call cycle by name; it now admits
it coinductively — see docs/http-resources-design.md's header and
`native_sync_call_*_recursive_admitted`). The CALLER-side rule is a
different rule and is untouched: a task that opens its own Domain may not make
such a call at its TOP level (the `with` owns the nursery lifecycle, so there
is no implicit nursery to spawn against) — put the call inside the Domain body
instead. And `http.serve`'s own `h: Handler` argument still refuses — but for
a DIFFERENT, more fundamental reason than the one below: `h`'s static type is
a PROTOCOL (`CT_PROTOCOL`), which `async_call_inputs_alias_free`'s own
per-argument disjunction never routes to the struct arm — and therefore never
to `param_is_read_only` — at all; it lands directly in the "a mutable by-ref
argument" decline (list/set/dict/Tensor/protocol all share that arm). So
`http.serve` is not yet plainly callable regardless of how `h` is forwarded
inside `serve`'s own body; a Domain-opening callee taking scalars, strs, or a
NATIVE STRUCT it only reads fields of (or now forwards bare into its own
spawn, next paragraph), is. (Superseded twice: gitea #248 routed a protocol argument through the
read-only proof, and gitea #467 let that proof follow `h` into the ASYNC
`_serve_loop` — a plain `serve(port, h)` call is now admitted, §11.)

**gitea #181 (CLOSED): the STRUCT case — a different argument shape from
`http.serve`'s own `Handler` above — is now admitted.** The measurement this
section used to record as an open question
(`native_sync_call_domain_callee_struct_arg_spawn_forward_declines`'s own
docstring) is now the widening itself: a spawn's struct argument is
DEEP-COPIED into the child's own region AT THE SPAWN CALL on BOTH backends — a
`mut` spawn parameter writing through its struct leaves the spawner's field
(a scalar OR a `List` field alike) unchanged on the VM and on native, and a
parent mutation made AFTER the spawn but BEFORE the child's body observes the
argument is likewise invisible to the child on both backends — so forwarding
a native-struct parameter bare into a `spawn` is alias-free in exactly the
sense #170's forwarding CALL is, unconditionally: no proof about what the
spawned callee's own body does with its copy is needed at all (unlike #170's
own forwarding-CALL carve-out, which still needs the callee's read-only
proof, since a plain call passes the SAME reference rather than a copy). The
case is now pinned as `native_sync_call_domain_callee_struct_arg_spawn_
forward_admitted` (an absolute value, not a decline), alongside four more:
the same by-ref LIST FIELD shape forwarded bare, the same struct forwarded
into TWO separate children, an accept-loop shape spawning one child per
iteration (the classifier's own `serve`), and a keyword forward (still
declines by name — a spawn argument must be positional regardless). The
classifier's own `examples/classifier_serve.velo` `main` now calls `serve`
exactly as the dream listing spells it, `match serve(m, ...):`, with no
spawn+await wrapper — see docs/classifier-app-design.md's "#181 AS LANDED"
note for the residual gap (gitea #182) that keeps `main`'s own `argv:
List[str]` PARAMETER form (as opposed to the `sys.args()` idiom it still
uses) declined.

**Pins.** Seventeen `native_sync_call_domain_callee_*` cases in
`tests/lang_cases/codegen/` — the three root positions, the result shapes
(int/str/struct/`T ! E` with a struct ok half), grandchildren, a sequence, a
loop, an enclosing Domain body, a chain, a method, a protocol dispatch, the
grandchild fault (`assert_case_vm_fails`), the deadline cancel, and the two
declines above — fifteen of them with an ABSOLUTE expected value beside the
VM == native diff.

---

## 11. Deployment: TLS at Nginx or native TLS (gitea #364)

Two supported ways to serve HTTPS. Neither is "the" answer; pick per
deployment.

**Terminate at Nginx (the v1 recommendation).** The velo process speaks plain
HTTP/1.1 on a loopback port (`http.serve`), Nginx faces the internet. Choose
this when you want:

- certificate rotation and ACME renewal handled by existing tooling
  (`certbot`, a reload) with no velo restart;
- HTTP/2 or HTTP/3 to clients, compression, rate limiting, static files and
  caching: velo's server is HTTP/1.1 only and has none of these;
- one TLS configuration (protocols, ciphers, OCSP stapling) shared by every
  service on the box;
- normalisation of hostile raw clients before they reach velo's parser.

Minimal reverse proxy (velo listening on `127.0.0.1:8080`):

```nginx
upstream velo_app {
    server 127.0.0.1:8080;
    keepalive 16;
}

server {
    listen 443 ssl;
    server_name example.org;
    ssl_certificate     /etc/letsencrypt/live/example.org/fullchain.pem;
    ssl_certificate_key /etc/letsencrypt/live/example.org/privkey.pem;

    location / {
        proxy_pass http://velo_app;
        proxy_http_version 1.1;
        proxy_set_header Connection "";          # let upstream keep-alive work
        proxy_set_header Host $host;
        proxy_set_header X-Forwarded-For $remote_addr;
        proxy_set_header X-Forwarded-Proto $scheme;
        proxy_read_timeout 60s;
    }
}
```

velo's `read_timeout` (default 30 s) also ends an IDLE keep-alive connection:
keep it longer than the upstream idle time Nginx will use (`keepalive_timeout`
in the `upstream` block, 60 s by default in recent Nginx; raise velo's or lower
Nginx's), so Nginx closes first and never reuses a socket velo just closed
(a non-idempotent `POST` is not retried and would surface as a 502). Neither
velo timeout bounds a handler's own compute time. The whole program can be
a plain call (gitea #467: the `Handler` argument is admitted, each connection
gets its own copy of it on both backends; gitea #466: a fallible `main` that
parks lowers natively) — an error such as the port being taken is `main`'s
own, rendered and exit status 1:

```velo
from http import Request, Response, response, serve

struct App:
    hits: int
    def handle(self, req: Request) -> Response:
        return response(200, "hello")

task main() -> int ! IoError:
    return serve(8080, App(0))!
```

The handler never sees the TLS session: read
`X-Forwarded-Proto` if it must know the client used https. Plain
`http.serve` is also the shape that scales with `velo --cores N` (the
per-connection handlers are placed across cores, `docs/lang/README.md`
"Scaling across cores").

**Native TLS (single binary).** Choose this when the service must ship as one
file with no proxy (an appliance, a Windows host, an internal service). The
`tls` module (`server_context(cert, key)`, `accept_tls`) plus
`http.read_request_tls` / `http.write_response_tls` share the plaintext
server's `Request`/`Response` wire format, so one handler serves either
transport. `http.serve_tls(port, ctx, h)` / `serve_ready_tls(port, ctx, h,
ready)` (gitea #460) are `serve`/`serve_ready` over TLS — the same accept
loop (`max_conns`, graceful `stop`/`drain_timeout`, isolated handler
faults), `ctx` a `server_context(cert, key)` MOVED in: the server frees
it after its last handler (DEC-460-1 (b)), so the caller does not close it
-- a later use of `ctx` is a compile error:

```velo
ctx = server_context(cert, key)
if ctx == None:
    fail TlsError("server_context", error_string())
n: int = serve_tls(8443, ctx, App(0))!
```

They do not take `ws=` yet (a `WsHandler.session` drives a `Socket`; a
`wss://` session needs its own surface), so a server that also upgrades to
WebSockets writes the accept loop itself, as
`examples/classifier_serve.velo` does:

```velo
ctx = server_context(cert, key)
if ctx == None:
    fail TlsError("server_context", error_string())
listener = listen(port)!
with Domain(isolate=True) as d:
    while True:
        conn = accept(listener)!
        spawn handle(ctx, conn, m) inside d   # handle: accept_tls ->
                                              # read_request_tls ->
                                              # write_response_tls
```

Things to know before choosing it:

- The native path is close-per-request (no keep-alive on `read_request_tls`),
  and certificate rotation means restarting the process. The handshake is
  bounded by `read_timeout` (gitea #481): a client that never sends a
  ClientHello is dropped, not parked on.
- Reading the certificate/key is the only trust configuration a server needs.
  The system trust store matters for the OUTBOUND side: `httpclient` with
  `ca` omitted verifies `https://` peers against the platform roots (`$SSL_CERT_FILE` when
  set, else the Windows `ROOT` store or the distribution bundle on POSIX), so a native-TLS service that also calls other https services needs
  no extra CA file on any platform.
- `--cores N` placement (gitea #460, DEC-460-1 (b), RULED 2026-10-13):
  `serve_tls`'s handlers spread across cores like `http.serve`'s. The
  OpenSSL context is safe to mint sessions from on several threads once
  configured; the hazard was the FREE -- a `close_context` reachable by
  another task while a placed child still uses the context is a
  use-after-free one core's cooperative order can hide (measured with the
  first prototype: clean at `--cores 1`, ASan use-after-free at
  `--cores 4`). The ruling is MOVE semantics, enforced by the checker
  (`src/velo/lang/typecheck_tlsctx.c`):
  - a TlsContext parameter the task frees (`close_context`, directly or
    through another owning parameter) OWNS it, and passing a context to it
    MOVES the caller's variable -- a later use is a compile error.
    `serve_tls`/`serve_ready_tls` own theirs (freed after the loop's
    `with Domain` block joins every handler, in a `defer`; on a failed
    `listen` too), so callers no longer `close_context` it;
  - a parameter that only READS the context (`accept_tls`/`connect_tls`'s
    first argument, a borrowing parameter, a `== None` test) BORROWS it,
    and a borrowed context crosses the spawn edge when the spawner keeps
    it un-freed, un-moved, un-aliased and un-captured inside the `with
    Domain` block the spawn is `inside` (and in any loop around it): a local
    bound only from `server_context`/`client_context`/
    `system_roots_context`, a parameter the spawner OWNS, or a parameter
    every spawn of the spawner keeps alive in turn (`velo --why-pinned`
    says `remote-safe`; otherwise `arg-extern-handle` as before). A
    hand-written TLS accept loop of the same shape is placed too
    (`examples/classifier_serve.velo`'s handlers are).
  Pinned by `cores_https_1/2/4`, `cores_native_https_1/4` and the
  discrimination rows `cores_https_placed_2`/`cores_native_https_placed_2`
  (`scripts/cores_https_placed.velo`: only the TLS handlers can run on
  core 1), `tsan_cores`, parity-asan, and `test_lang_placement`'s
  `place_tls_ctx_borrow` / `place_serve_tls_handlers_placed`.
- A handler that FAULTS (a bug, not a checked error) runs no `defer`, so
  its `close_conn` never runs -- but the session is OWNED by the Socket it
  rides (gitea #489, `socket.h` `tls_sessions`), and the handler's pool,
  which reclaims the socket on any exit, frees the `SSL*` first (and with
  it the session's hold on the `SSL_CTX`). Fixed: before #489 a fault a
  remote client could trigger at will grew memory without bound. Pinned by
  `tls_fault_frees_session` under `codegen_parity_asan`. The checker keeps a
  TlsConn from leaving the task owning its Socket (no spawned-task result,
  no channel element); a Socket moved into a spawn leaves its sessions with
  the SPAWNER's pool (gitea #499), freed exactly once whether the spawner
  closes one, returns, faults or is cancelled holding it, or a child handed
  the TlsConn closes it (`tls_fault_split_spawn_*`). The check follows struct
  fields, sum variants and every implementor of a protocol. Residue: an
  acceptor that begins the session and hands `(s, t)` to a handler keeps an
  unclosed session until the ACCEPTOR ends (never, for a serve loop), and a
  kept session's `close_conn` leaves the fd non-blocking. The stdlib HTTPS
  server begins TLS inside the handler, so neither applies to it.
- TLS needs a build with OpenSSL (`tls.available()`), and `velo --link-libs`
  reports `-lssl -lcrypto` for it.

Rule of thumb: Nginx in front for anything internet-facing and long-lived;
native TLS for a self-contained binary or where no proxy is available.

## 12. gitea #257: TRUE incremental streaming through `Handler`/`serve()`

**Status: IMPLEMENTED (2026-10-13) as recommended, except DEC-257-8, whose
recommendation was revised by a measurement during implementation (below);
the DEC-257-* items await the user's confirmation.**

The gap (§6 item 9's residue, `http.velo`'s STREAMED RESPONSES census):
`response_stream(status, chunks: List[str])` and #363's `_bytes` twin carry
a body PRE-COMPUTED as a list; a handler reached through
`Handler.handle(self, req) -> Response` cannot express a producer that
emits piece N+1 only after piece N is on the wire (an inference endpoint
emitting tokens as it decodes them). The issue named two gaps; both were
re-probed on master (0b3d20b7):

1. **A struct-embedded `Chan[T]` crossing OUT of a child.** Still
   declines natively -- `this \`await\` result type does not cross the
   task boundary (codegen_gate.c:3414)` for `b: Box = await f` with
   `struct Box: ch: Chan[str]` -- and the VM FAILS the same program at run
   time (`awaited task failed`; the bare-`Chan` result form names the
   reason, error 1304 `returning a channel is not supported`). This is
   not a gate omission but `docs/channel-lifetime.md`'s rule (a channel
   returned out of the child that owns its cell), and the placement rule
   (b) (`include/velo/lang/placement.h`: "a `Chan` result still pins").
   Residue to file: the checker should reject a `Chan`-carrying task
   result statically instead of the VM's run-time 1304.
2. **A producer-task home.** Still absent: `Handler.handle` is a plain
   method call inside `_handle_conn`, with no `Domain` of its own. And a
   push design adds a third obstacle the issue predates: the CONNECTION
   task would `recv` the chunks, and under `--cores N` a task whose
   reachable body receives from a channel is PINNED (DEC-447-5 (a),
   `body-chan-recv`). `_handle_conn`'s body is shared by every
   connection, so one `for chunk in ch` there would pin EVERY connection
   of every server to core 0 -- undoing #447 S2's placed handlers.

The recommended shape needs neither gap: the connection task PULLS.

- **DEC-257-1 -- the surface.** (a) `Response` carries a `Chan[str]` the
  connection task drains while a producer task sends (push): needs gap 1
  (a channel-lifetime rule, not a gate widening), a Domain the handler
  does not have, and pins every connection (above). (b) A handler variant
  handed a writer (the borrowed `Socket`, as `WsHandler.session` is): the
  producer can then write anything to the wire (headers twice, a broken
  frame), and the per-route choice needs a second protocol on every
  `Router` route. (c) **A PULL source in the `Response`** -- the WSGI
  iterable's shape: `protocol ChunkSource: def next_chunk(mut self) -> str`,
  a new `response_source(status, src: ChunkSource) -> Response`, and
  `_handle_conn` writes the head, then calls `next_chunk()` and writes
  each piece as one wire chunk the moment it returns, until the source
  answers `""`. The connection task IS the producer's home (gap 2 solved
  by construction), there is no channel to receive from (placement
  unchanged: `--why-pinned` stays remote-safe unless a user source itself
  receives, the same rule `Handler.handle` already has), and nothing
  crosses that does not already: probed natively (a protocol-typed,
  defaulted struct field, a `mut self` dispatch that parks, the struct
  returned through a protocol method) -- zero declines, `tools/parity.sh`
  ok, remote-safe. **Recommend (c).** `next_chunk` may park (`sleep`,
  `await`, IO, `recv`), so a source that decodes a token per call is
  exactly the issue's inference endpoint.
- **DEC-257-2 -- the end of the stream.** (a) `""` ends it. (b) A
  `str?`/sum result. **Recommend (a):** a zero-size chunk IS the wire's
  end marker, and `write_chunk` already refuses to frame `""` for that
  reason; a source that has nothing to say this instant simply parks.
- **DEC-257-3 -- binary.** **Recommend** the #363 twin in the same slice:
  `protocol BytesChunkSource: def next_chunk_bytes(mut self) -> bytes`,
  `response_source_bytes(status, src)` (`b""` ends it). `Response` gains
  three DEFAULTED trailing fields (`pulled: bool = False`, `source:
  ChunkSource = EmptySource()`, `source_bytes: BytesChunkSource =
  EmptySource()`), so every existing positional spelling still builds;
  `binary` picks the twin exactly as it picks `chunks_bytes`.
- **DEC-257-4 -- client disconnect.** (a) A write failure (a genuine
  `IoError`, or `write_timeout` expiring, 1505) STOPS THE PULLS: no further
  `next_chunk` call, no terminator, the connection closes -- the source is
  "cancelled" by never being resumed (it runs inside the connection task,
  so there is no separate task to cancel). (b) Also call a
  `def cancelled(mut self)` hook. **Recommend (a)**: a hook is a second
  method every source must write for a resource the `Response`'s own
  teardown already reclaims. A source parked INSIDE `next_chunk` is
  reached by the server's ordinary `d.cancel()` (graceful stop's drain, a
  Domain deadline), as any parked handler is. A peer that closed is seen
  on the first write the kernel refuses -- one or two chunks after the
  FIN, never unbounded.
- **DEC-257-5 -- back-pressure.** (a) Pull is ONE chunk deep: the next
  `next_chunk` runs only after the previous chunk's `sock_write` returned,
  and a peer that stops reading parks that write (gitea #306), so the
  source is never more than one chunk (plus the kernel's send buffer)
  ahead of the client. (b) A bounded channel between a producer and the
  writer. **Recommend (a)**; no knob to tune.
- **DEC-257-6 -- the write timeout of a stream.** `write_timeout` bounds
  EACH write (the head, each chunk, the terminator), not the whole
  response: a stream's total length is unbounded by design, so a
  total-transfer bound (what `write_response` has for one buffer) would
  cut every long stream. A stalled reader is still bounded per chunk.
  **Recommend.**
- **DEC-257-7 -- HEAD, keep-alive.** A `HEAD` request gets the head
  (`Transfer-Encoding: chunked`, exactly what `response_stream` renders for
  HEAD) and the source is NEVER PULLED -- no body is generated at all.
  Keep-alive is unchanged: after the terminator the connection serves the
  next request when both sides want to persist; a failed write closes it
  (DEC-257-4). **Recommend.**
- **DEC-257-8 -- the other writers.** (a) `write_response`/
  `write_response_tls` stream a sourced `Response` the same way. (b) Only
  the connection loop pulls; every one-shot writer FAULTS on a sourced
  `Response` (printing why, like `_fault_binary_as_str`).
  **Recommend (b)** -- revised from (a) by measurement: pulling advances
  `r.source`, and a task that does that to a `Response` PARAMETER no longer
  crosses the sync-call-to-async boundary natively (`the callee uses this
  struct argument beyond field reads`, codegen.c), for EVERY caller of
  `write_response` -- the read-only proof is per callee, not per call. The
  pull therefore runs INLINE in `_handle_conn`, where the `Response` is a
  local. A hand-written loop (the classifier's TLS server) drives a source
  with `write_response_chunked`/`write_chunk`/`write_chunk_end`;
  `serve_tls` (gitea #460) pulls a sourced response inline in
  `_handle_conn_tls` the same way, so streaming over TLS needs no
  `write_chunk_tls` trio. `serialize_response`/`_bytes` fault for the
  original reason: draining a possibly endless, possibly parking source
  into one buffer is never what a caller of a renderer means.
- **DEC-257-9 -- a producer running AHEAD of the network** (decode token
  N+1 while N is being written). Out of scope: it needs the push shape,
  i.e. a receive that does not pin (a channel minted and received only by
  the connection task is home-local -- a DEC-447-5 refinement) and a
  per-response Domain. **Recommend** deferring; file it. A source that
  wants it today can still do its own work inside `next_chunk`.

Behind Nginx a streamed response needs `proxy_buffering off;` (or the
response header `X-Accel-Buffering: no`, which a handler sets with
`response_set_header`) or Nginx collects the body before forwarding it.

**A compiler gap closed on the way.** The gated pin's source reads a
`Chan` FIELD (`len(self.seen)`) and another sends on one
(`send(self.pulls, i)`) from a `mut self` method the connection task
reaches through a sync-call-to-async dispatch; both declined natively
("method uses self beyond field reads or a direct field write"). A `Chan`
field passed straight to an ordinary call whose result carries nothing
back is now a READ for both walkers (`expr_is_handle_field`, codegen.c --
the Socket/File carve-out of gitea #454: one shared cell on both
backends), and a `None`-typed builtin's result counts as carrying nothing
back (`call_result_is_handle_free`). Pin: `native_sync_async_chan_field_read`.

(Closed by gitea #476: `recv(self.ch)` in a method lowers natively -- a
park's channel operand may be a struct-field read, `chan_park_operand_ok`.)

**Residue (to file):** a source that RECEIVES pins anyway
(DEC-447-5), so the pins poll with `len`; the checker should reject a
`Chan`-carrying task result statically rather than the VM's run-time
1304 (gap 1 above); DEC-257-9's ahead-of-network producer.

**Pins** (all `tests/lang_cases/codegen/`, parity + parity-asan clean,
each planted: ignoring a failed write, buffering the body, pulling for a
`HEAD`, and reverting the gate widening each fail their pin):
`native_http_source_incremental` -- the source GATES chunk N+1 on the
client having READ chunk N (the client acks on a `Chan[int]` the source
polls with `len` -- a non-incremental writer starves the client until its
read timeout, so the case proves incrementality, not the final body); `_disconnect_stops_pulls` -- a client that reads one chunk and closes,
against an endless source: the pull count stays small (3 measured) and the
server returns; `_backpressure_stalled_reader` -- a client that never
reads: the pulls stop at the socket buffers (about 114 x 16 KiB measured)
and `write_timeout` ends the stream; `_head_keepalive_bytes` -- a `HEAD`
that never pulls, then a text and a binary stream on the same keep-alive
connection, exact frames; `_serialize_faults`.

## 13. gitea #913: several accept loops

`serve(..., accept_loops=K)` runs K whole `_serve_loop`s, one `SO_REUSEPORT`
listener each. The choices, each with what it rejects:

- **One listener per loop, not K loops on one fd.** A language `Socket` has one
  owner, so a shared fd would need new ownership rules, and #902's table
  measured independent listeners.
- **Each member reuses `_serve_loop` unchanged.** Stop, drain, the listener's
  close and the isolate Domain stay in one place; a group adds only the fan-out.
- **`_serve_members` chains through `spawn`, next step first.** A `Socket` cannot
  wait in a list (only a name that owns it moves into a spawn), so each step binds
  and spawns two children. Round-robin placement from the spawner's core means
  next-then-loop gives K consecutive cores; loop-then-next took every second core.
  A flat fan-out cannot total the results (no list of handles) and a `recv` would
  pin `serve_ready` to core 0 for every program. The step past the last member
  sends `ready`. A member task that was itself the loop would need a sync call
  inside a Domain, which does not lower.
- **Two known costs of the chain.** A member fault ends the group promptly, but
  the report is `await rest`'s generic "awaited task failed", not the member's
  cause (`accept failed`); `await member` first would hide a bind failure until
  stop, so the fix belongs in the Domain: report the sibling's first fault. A
  member fault during binding, a window of milliseconds, cancels the step that
  would send `ready`, so that one case strands a waiter on `ready`.
- **A plain `listen` runs first**, then closes, because a shared bind alone
  would join a live server where one loop gets an `IoError`. Two groups starting
  at the same instant can both pass; that window is the price of no lock file.
- **The default is 1.** A group changes accept order and is Linux-only, so a
  program opts in. A later default of "one per core" needs a way to read the core
  count from velo, which does not exist yet.
- **`max_conns > 0` runs one loop**: the count is exact only if one task owns it.
- **Windows and every non-Linux POSIX run one loop.** BSD `SO_REUSEPORT` does not
  balance, Windows has none; `listen_shared` refuses and `_serve_shared` falls
  back. A Windows path with several loops needs shared `AcceptEx`-style polling
  on one listener, which is a separate slice.
- **TLS stays one loop.** The `TlsContext` is owned by its loop, so a group needs
  a shared owner first.
