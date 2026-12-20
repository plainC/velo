<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# The `http` module: design notes

## Current state

The design notes of `src/velo/lang/stdlib/http.velo`, moved here verbatim
from the module's header comment (gitea #1967) so the module holds code.
Comments and docstrings in the module cite these notes by section name
("docs/http-module-notes.md's KEEP-ALIVE section"); the section names are
the capitalised lead-ins below. The epic's own design and rulings are
docs/http-server-design.md; the denial-of-service bounds are
docs/dos-census.md. The notes are history-rich: read the module's code and
docstrings for what holds today.

## The notes

```text
The `http` standard-library module: parse an HTTP/1.1 request off a raw
byte stream (gitea #55, HTTP-server epic S3; see docs/http-server-design.md
for the whole epic and DEC-HTTP-1..11 for the rulings this module follows).

Ordinary velo over `str` and `List` -- nothing here is `@extern` or
`@native`, same dogfood posture as `json` (docs/json-lowering-design.md):
a pure-velo parser lowers natively and is parity-tested value-for-value on
both backends. The one thing this module could NOT express in velo --
a parked, partial-return raw socket read -- is S1's `sock_read`/
`sock_write` (docs/lang/README.md's raw-stream sockets section), which this
module sits directly on top of.

THE SHAPE (DEC-HTTP-2/3/10):
  struct Header  { name: str, value: str }   -- name LOWERCASED at parse
  struct Request { method, path, version: str; headers: List[Header];
                   body: str }
  error struct HttpError { msg: str, status: int, pos: int }
  error struct Incomplete { msg: str }

`List[Header]`, NOT `Dict[str, str]` (the same call `JObj.entries` made,
for the same reason): HTTP allows repeated header names (e.g. multiple
`Set-Cookie` lines) that a `Dict` would silently collapse to one, and a
`List` preserves the wire ORDER a `Dict` does not promise to. Both the
checker and the native lowering handle `List[Header]` today (an ordinary
struct element, not a sum -- ⁣none of `json`'s sum/protocol boundary-crossing
machinery is needed here) exactly as well as they would handle
`Dict[str, str]`, so the tie goes to the representation that cannot lose
data. `header_get` below is the common-case convenience a `Dict` would have
given for free; everything else is an ordinary `for h in req.headers:`
loop over an ordinary struct field.

`str` FOR BODIES (DEC-HTTP-2), `bytes` BESIDE THEM (gitea #363): `str` is
a length-counted, binary-tolerant byte buffer (see docs/lang/README.md's
"byte/codepoint two-level rule"), so the whole READ path is byte-exact --
a NUL or `\xff` in an uploaded body arrives intact in `Request.body`.
BINARY BODIES (gitea #363, docs/http-server-design.md section 10,
DEC-363-1..7): a handler takes the upload as `bytes` with
`request_body_bytes(req)` (the identity `req.body.encode()`) and answers
with `response_bytes(status, body: bytes)` or `response_stream_bytes(
status, chunks: List[bytes])`, which give the `Response` a `Bytes` or
`ChunksBytes` body (`Body`).
There is no `bytes` -> `str` bridge besides the validating `decode()`, so
a binary body cannot travel as `str`; instead EVERY writer here
renders through `serialize_response_bytes` and the `_bytes` I/O twins,
one write path for both kinds. `serialize_response` (-> `str`) FAULTS on
a binary `Response`, whose body its result type cannot carry.

"NOT COMPLETE YET" IS ITS OWN ERROR:
`parse_request` fails `HttpError` for a request that can never parse (its
`status` the HTTP status to answer, its `pos` the byte offset where the
problem was found) and `Incomplete` when `raw` is a valid PREFIX of a
request with not enough bytes in hand: no blank line yet, a body shorter
than its `Content-Length`, a chunk not all here. `read_request`'s
accumulation loop reads on at `Incomplete` and fails at `HttpError`.

SIZE POLICY (DEC-HTTP-9): `max_header_bytes`/`max_body_bytes` bound the
request the way `VELO_IPC_FRAME_MAX` bounds a framed message, except a raw
stream has no protocol-level ceiling of its own, so this module supplies
one. Oversize is a REAL error, never folded into the `Incomplete`
case -- an over-budget request is never going to complete, so
looping on it would hang the connection instead of rejecting it.
PRECISE CODES (gitea #308): the header block AS A WHOLE over
`max_header_bytes` is `431` (RFC 6585 section 5, "Request Header Fields
Too Large" -- 431 is NOT an RFC 9110 code; `413` is RFC 9110 section
15.5.14, "Content Too Large", for an oversize CONTENT/body, which this
never was); a request-target over the new `max_request_target_bytes` is
`414` (RFC 9110 section 15.5.15, "URI Too Long"); a declared/decoded body
over `max_body_bytes` stays `413` (section 15.5.14, the code's actual
purpose). `max_request_target_bytes` is deliberately far SMALLER than
`max_header_bytes`, not merely "also 8 KiB" -- see its own doc comment
for why a bound anywhere near `max_header_bytes` could never fire on its
own. The defaults are policy, not a protocol constant, and are deliberately
generous for a small origin server behind Nginx (which can enforce its own,
stricter limits in front); a future slice may make them caller-configurable.

THE READ TIMEOUT (gitea #193, closing G6/G9): `read_request`'s
accumulation loop is bounded by `read_timeout` ms per `sock_read` -- a
slow-loris peer (opens the connection, then sends nothing) no longer pins
the call forever. See `default_read_timeout_ms` and `read_request`'s own
docstring for the exact contract, and the KEEP-ALIVE section below (gitea
#195) for how a SUBSEQUENT read's timeout, on a connection that already
served at least one request, differs from the FIRST read's.

WHAT DOES NOT LOWER (YET): `read_request`'s OWN body lowers fine (it is an
ordinary native park-loop, `sock_read` + a `match`), and — CLOSED, gitea
#107 — its RESULT, `Request ! HttpError` (a struct OK half, with a
`List[Header]` field), now crosses a task boundary to a CALLER fine too, by
EITHER crossing mechanism: a plain synchronous call to it (sync-call-to-
async's implicit spawn+immediate-await) or an EXPLICIT `spawn
read_request(s) inside d; await` — `eu_cname_buf`'s ok-half whitelist
(codegen.c/codegen_gate.c) now admits int/float/bool/str/struct, keyed on
the SAME boundary-copyability predicate a plain (non-fallible) struct
result already used. See the `native_fallible_struct_*` codegen-parity
cases (`tests/lang_cases/codegen/`) for the positive pin, both
crossing mechanisms and both the ok and err halves. `json.velo`'s own
module docstring records a DIFFERENT, still-open class of this same gap
for `parse -> Json ! JsonError` ("spawning a task that returns a Json ...
still DECLINES") — that one is a bare SUM ok-half, which this widening
did not touch (CT_SUM/CT_PROTOCOL are a separate axis from CT_STRUCT).

WHAT ALSO NOW LOWERS (gitea #110): `read_request`'s `s: Socket` PARAMETER
used to be unable to cross a spawn (or a sync-call-to-async) at all,
regardless of return type — a Socket/File handle was excluded from
`native_spawn_ok`'s / `call_to_async_ok`'s argument fences ("a Socket/File
handle is owned by the minting task's own pool ... so exclude it", a
double-close hazard, not a divergence one). It now crosses a `spawn` by
being MOVED: ownership transfers to the child at the spawn statement (the
checker rejects a later read of the parent's binding), so the two
per-task pools never both think they own the same fd. `call_to_async_ok`
(the sync-call-to-async form) deliberately KEEPS the exclusion — that
callee is spawned and immediately joined in the same statement, so a move
would buy nothing a plain share does not already give the VM; see
docs/lang/README.md's "moving a handle into a spawned task" section.
PRACTICAL EFFECT: a native accept-loop SERVER (S5) may now spawn its
connection-handler task and hand it the accepted socket directly
(`spawn handle(conn) inside d`, one handler per connection) — the shape
this whole epic exists for — rather than only calling `read_request` from
within its own body. `parse_request` itself has none of the Socket
restriction (a plain, non-parking call over `str`; see
`examples/http_parse.velo`), and `read_request`'s own loopback round trip
is PROMOTED off the VM-only pin: `tests/lang_cases/codegen/`'s
`native_http_read_request_loopback` now runs as an ordinary native
codegen-parity case (`test_codegen_http_read_request_loopback_native`),
since neither its RESULT (#107) nor its Socket ARGUMENT (#110) blocks it
any longer.

WHAT THIS MODULE DOES NOT DO (v1 scope, DEC-HTTP-5 -- SUPERSEDED FOR
CONNECTION SEMANTICS BY GITEA #195, see the KEEP-ALIVE section below, AND
FOR `Transfer-Encoding: chunked` BY GITEA #196, see the CHUNKED TRANSFER
ENCODING section below): no header FOLDING (obsolete multi-line headers),
no case-preservation of a header's ORIGINAL casing (rendered lowercase,
per HTTP's own case-insensitivity -- a caller that needs the original
casing back is out of scope for v1). This module now covers the request
side (S3), the response side (S4), the accept-loop SERVER DRIVER (S5),
PERSISTENT CONNECTIONS (gitea #195), and CHUNKED TRANSFER ENCODING
(gitea #196, below).

THE SERVER DRIVER (S5): `serve(port, h, max_conns)` and, since gitea #241,
`serve_ready(port, h, ready, max_conns)` are each a thin entry point --
`listen()`, then (for `serve_ready`) the readiness `send` -- around ONE
shared accept loop, the module-private `_serve_loop(listener, h,
max_conns)`: a `while` loop spawning one `_handle_conn` per connection
(`native_socket_move_accept_loop`'s pinned shape, gitea #110 -- see
docs/lang/README.md's "moving a handle into a spawned task" section);
each handler reads a request, calls the handler, writes the response, and
then either reads the NEXT request off the SAME connection or closes --
PERSISTENT connections, gitea #195, superseding DEC-HTTP-5's "one request
per connection"; see the KEEP-ALIVE section below for the full contract.
An entry-point call SYNC-CALLS `_serve_loop` directly (gitea #284,
superseding #241's "SPAWNED, NEVER SYNC-CALLED" finding below) -- ONE
`Domain`, `_serve_loop`'s OWN (`isolate=True`, gitea #134 CF-S3, DEC-CF-5),
holding the `_handle_conn` children; one handler's fault never takes down
another connection or the call itself; see this docstring's own #134
section below and `serve`'s/`serve_ready`'s/`_serve_loop`'s own docstrings
for the full contract. There is no OUTER Domain any more: `serve`'s own
external contract (signature, return value, listener lifecycle, fault
containment) is UNCHANGED by any of this -- only the extra spawn+await
`serve`/`serve_ready` used to need is gone.

READINESS (gitea #241): `serve_ready` is the sibling entry point that
additionally `send`s the bound port on a caller-supplied `Chan[int]` the
instant `listen()` returns, before the first `accept()` -- see its own
docstring, and `docs/loopback-tests.md`'s `Chan[int]` ready-signal shape
this generalises from a test's own `listen()` to this module's. `serve`
stays the no-signal entry point (see ITS docstring for why it cannot
simply grow an optional channel parameter instead).

THE HANDLER SHAPE, DECIDED (DEC-HTTP-4 as given, but NOT a bare function
value): DEC-HTTP-4 asks for "a single handle(req) -> Response the accept
loop calls". A raw function VALUE cannot be that -- `native_expr_ok`'s
func-call arm (codegen_gate.c) only admits calling a func value with ONE
`int` argument (the #76 residue this module's own design doc names), and
`native_spawn_ok`'s argument fence has no CT_FUNC disjunct at all, so a
`(Request) -> Response` value could not even cross the per-connection
`spawn`. So `Handler` below is a `protocol` with one method,
`handle(self, req) -> Response` -- DEC-HTTP-4's own spelling, just
dispatched through a struct instead of held in a bare function slot. A
protocol value already has a proven native crossing (`velo_cgproto_copy`,
`cgproto_type_crosses_boundary_ok`; see `protocol_spawn_arg_deep_copy` in
`tests/lang_cases/codegen/`), and dispatching `h.handle(req)` inside
the spawned handler is an ordinary native protocol method call
(`codegen_gate.c`'s method-call arm) -- no new machinery, unlike a
function-value crossing would have needed. It also gives a handler its
application STATE for free: state a handler needs (a model, a counter, a
config value) lives in the FIELDS of the struct implementing `Handler`,
which cross each connection's spawn as an ordinary part of that
boundary-copyable protocol value -- the same "state rides in the value"
answer `docs/classifier-app-design.md`'s "what #55's S5 must look like"
section asks S5's handler to give a served model somewhere to live.

THE CLASSIFIER DREAM'S SPELLING, AND WHY IT DIFFERS ON PURPOSE:
`docs/classifier-app-design.md`'s `examples/classifier_serve.velo` listing
does NOT call this module's `serve` at all -- it writes its OWN
`task serve(m: Classifier, port, cert, key) -> int ! TlsError` and
`task handle(ctx: TlsContext, s: Socket, m: Classifier) -> int` directly
in the CALLING module, using this module's primitives (`listen`, `accept`,
`read_request_tls`/`write_response_tls` (gitea #128 / C17, below),
`response_json`, `response_error`) rather than a generic driver taking a
handler value. Two reasons, both real: (1) it needs TLS terminated in the
handler's own accept loop rather than through this module's generic
`serve` (there is no `serve_tls` for it to call, and building one is not
this slice's job -- see the TLS TWINS section below for what IS built),
and (2) its "state" is a single typed parameter (`m: Classifier`) bound
directly as ITS OWN `spawn handle(ctx, conn, m) inside d` argument, which
is simpler than wrapping that same value in a `Handler`-implementing
struct purely to satisfy a generic driver's signature. Writing your OWN
`serve`/`handle` pair directly against this module's primitives is a
fully supported, EQUALLY-idiomatic pattern -- it is exactly what
`native_socket_move_accept_loop` (this module's own template) already
pins, and it is the pattern to reach for when a handler needs a
transport this module does not yet support (TLS) or a bespoke accept-
loop shape. `serve`/`Handler` below are the OTHER pattern: a fixed,
stateless-or-value-stated handler with no need to touch the accept loop
itself. The two coexist by design, not by omission -- see
`docs/http-server-design.md`'s S5 row for the same argument recorded
once, and `examples/http_hello.velo` for the positive pin of this
module's own `serve`/`Handler` pattern.

LISTENER LIFECYCLE (G7): the listener is `close`d when the accept loop
exits, however it exits -- `max_conns` reached, or (not built; S7) a
`Domain` deadline / engine shutdown cancelling the parked `accept`.
`serve` itself carries no NEW cancellation mechanism: a `Domain()`
deadline or an owning nursery's `cancel` already reaches a task parked on
`accept` (the runtime's existing per-task-registration cancel set,
`task.h`'s contract), and every live `_handle_conn` child is joined (or
cancelled, if the caller cancels the `Domain` `serve` runs its accept
loop under) before `serve`'s own `close(listener)` runs -- structured
concurrency's ordinary "a Domain does not close until its children do"
rule, not a new mechanism for sockets.

THE PER-CONNECTION TIMEOUT (gitea #193, closing G6/G9): each of
`_handle_conn`'s own reads off `c` is bounded by `read_timeout` ms -- a
slow or hostile peer can no longer pin a connection's handler forever.
The accept loop itself is unaffected either way (it is a DIFFERENT task,
parked on a different fd), but the `Domain` `serve` opens will not
finish draining until every live handler resolves, one way or another.
GITEA #195 builds PERSISTENT connections on top of this same bound --
see the KEEP-ALIVE section below for what happens when that bound fires
on the SECOND (or later) request rather than the first.

THE NURSERY SPAWN CAP (G5), CONFIRMED NOT A GAP: `serve`'s accept loop
spawns one child per connection into ONE nursery for the server's whole
lifetime, so the question is whether that nursery's bookkeeping is sized
by LIVE children or by CUMULATIVE spawns. It is LIVE:
`velo_nursery_forget_child` (`src/velo/core/nursery.c`) swap-removes a
completed child's slot and decrements `child_count` the moment it
reports done, so a long-lived accept loop with short-lived handlers
stays bounded near its PEAK CONCURRENT connection count, not its total
connections served ever (the backing array's ALLOCATED capacity is a
one-way high-water mark -- it never shrinks back down after growing to
fit a burst -- but that is a memory-sizing property, not a correctness
cap). Verified directly: 200 sequential connections against
`serve(port, h, 200)` on both backends, no growth-related failure.

A PROTOCOL METHOD THAT PARKS NOW LOWERS NATIVELY (gitea #133 CLOSED).
The dispatch hop this module surfaced is built: a call through a
protocol whose implementation parks takes the sync-call-to-async shape,
with the receiver's runtime tag choosing WHICH concrete child to spawn
and the CALL SITE parking on its result future exactly as a direct call
on a concrete receiver does (the dispatch thunk is a plain C function
and cannot park in its own frame, so it was never the thing that could
await). See `native_protocol_method_parks` and its siblings in
`tests/lang_cases/codegen/`.

`serve` WITH A PARKING HANDLER LOWERS NATIVELY since gitea #90. It took
two more rulings after #133 closed the dispatch hop, on fences that were
never about protocols at all -- `call_to_async_ok` applies both to EVERY
sync-call-to-async root, concrete receivers included: a native-struct
RESULT crossing the await (#90 part 1, admitted when the struct is
boundary-copyable) and a mutable BY-REF argument (#90 part 2, admitted
when the callee provably only READS it). See
`native_http_serve_handler_parks`, which pins the whole accept loop
running natively.

THE RESIDUE, and it shapes how a handler is written: WRITING a field of
`req`, storing it, or returning it still declines by name
(`--why-not-native` names each). READING is admitted -- the `str`
fields and, since the read-only proof grew to cover it, `req.headers`
through `header_get` too (the "a handler that needs a header value is
VM-only" residue this paragraph used to state is gone, gitea #206's probe
p6; `native_ws_handshake_refusals` pins a handler reading
`header_get(req, "upgrade")` natively).
A `Handler` whose `handle` is a PLAIN (non-parking) method lowers
natively as it always did -- ordinary application logic (string
building, a lookup, a computed reply) is unaffected.

A HANDLER THAT FAULTS -- NEVER ONE THAT FAILS (gitea #134, G10) -- and
its blast radius is CONTAINED (CF-S3): "a handler that fails" cannot even
be written -- `Handler.handle`'s signature carries no `!`, so a fallible
implementation does not structurally satisfy the protocol at all (the
checker rejects it before this module is ever reached). A handler that
FAULTS (a genuine bug: an index out of range, a division by zero) is a
different matter entirely, and `serve`'s own Domain below opens
`Domain(isolate=True)` (DEC-CF-5, `docs/contained-fault-design.md`)
specifically so that fault stays CONTAINED to its own connection: the
fault is logged exactly once, by the runtime's own terminal line (no
second line this module adds); the faulting connection's OWN teardown
reclaims its resources -- the moved socket closed once, same as any
other connection's end -- and the accept loop's Domain never latches, so
every OTHER in-flight connection is untouched and `serve` keeps
accepting up to `max_conns`. The faulting connection's own PEER sees the
connection CLOSE with no response -- a fault is uncatchable, so no `500`
can ever be written for it; behind Nginx that is a `502` for that ONE
client, never an outage for the others. A handler that wants to answer a
`500` uses ordinary fallible calls and `response_error` -- the checked
error path, unaffected by any of this. See `docs/http-server-design.md`'s
G10 (closed) and `docs/contained-fault-design.md` for the full argument,
and `native_http_serve_handler_fault_is_contained`
(`tests/lang_cases/codegen/`) for the pinned behaviour -- the OTHER
connections get real responses, and `main` returns a value rather than
faulting, the opposite of this gap's pre-#134-CF-S3 pin.

THE MOVED-SOCKET CLOSE RELIES ON A SPAWN-ARGUMENT MOVE, on BOTH backends
(review Blocker on the first CF-S3 commit, fixed in the same slice):
native has always moved a `Socket` spawn ARGUMENT's pool-array slot into
the CHILD's own embedded pool (gitea #110,
`velo_lang_socket_pool_move`), but the VM's `VELO_OP_SPAWN` did not --
the handle stayed in the PARENT's (`serve`'s) own pool, closed only once
`serve` ITSELF eventually returned. Under this module's OLD abort-all
posture that was invisible (a fault killed `serve` soon after anyway);
under containment, `serve` at its true default `max_conns=0` never
returns, so a crashed connection's peer would have hung in `sock_read`
for the server's entire remaining lifetime -- VM only, never native.
`VELO_OP_SPAWN` (`src/velo/lang/vm.c`) now calls the SAME
`velo_lang_socket_pool_move` native does. See
`docs/contained-fault-design.md`'s AS LANDED addendum for the pins.

ROUTING (gitea #194, DEC-HTTP-4's optional S6): a METHOD+PATH TABLE ON TOP
OF `Handler`, in velo, no new C. `Router` is itself a `Handler` -- a
struct with `routes: List[Route]` and a `handle(self, req)` that walks the
table: the first row whose `path` AND `method` equal the request's
dispatches to that row's own `h: Handler` (`r.h.handle(req)`); a path
that matches some row but no row's method answers `405 Method Not
Allowed` with an `Allow` header listing every method registered for
that path, each once (RFC 9110 §15.5.6 requires the header, §10.2.1
defines it as a SET); no row at all answers `404`. The request target's
`?query` is stripped before matching (`/x?a=1` routes as `/x`) but left
in `req.path` for the handler. Exact, case-sensitive matching on both
otherwise (HTTP methods ARE case-sensitive): no patterns, prefixes or
path parameters. `HEAD` IS implied by a registered `GET` route (gitea
#256, RFC 9110 §9.1's own "a server SHOULD support HEAD for every
resource that supports GET"): `Router.handle` tries an exact
(method, path) match first -- so an explicit `route(r, "HEAD", ...)` row
still overrides the auto-dispatch -- and only when that misses AND the
request's own method is `HEAD` does it fall back to that same path's
`GET` row (the response's BODY is then stripped by `_write_response_conn`
/ `serialize_response`, not by the router -- see the HEAD / OPTIONS
section below); a `405` for any OTHER method now lists `HEAD` in its
`Allow` whenever `GET` is also listed there. `OPTIONS` gets no special
casing at all -- it was already an ordinary method (no allow-list ever
excluded it), so it already reaches a registered handler or the router's
plain `404`/`405` -- residue, beside DEC-HTTP-4's "HTTP-verb-signal
resource" north star, is patterns/prefixes/path parameters only now. A
free-task API,
this module's own convention: `router()` mints an empty table and
`route(mut r, method, path, h)` appends a row, so a program builds one
in `main` and hands it to `serve`/`serve_ready` exactly where a single
handler went (`examples/http_routes.velo`).

RESOURCES (gitea #207 S2, docs/http-resources-design.md): a STATEFUL
handler is a long-lived TASK, not a `Handler` -- `serve` deep-copies a
`Handler` into every connection, so its `mut self` cannot persist. A
struct implementing `Resource` (`handle(mut self, req) -> Response`) runs
as ONE `serve_resource(template, inbox)` task the program spawns itself,
draining a request channel `Chan[Request, Response]`; `mount(r, prefix,
inbox, max_queue=1024)` adds a `_Proxy` row to the router that `ask`s that
inbox for every request at `prefix` or below (any method -- the resource
answers `405` itself; DEC-207-8), so mutations are serialized by
construction and the state persists across connections
(`examples/http_counter.velo`). Exact `route` rows win over a mount; the
LONGEST matching mount prefix wins among mounts (DEC-207-3);
`path_tail(req.path, prefix)` gives a resource the part below its mount.
`max_queue` (1024 by default, `0` for no cap) answers `503` +
`Retry-After: 1` once that many calls are queued (DEC-207-5, DEC-DOS-13;
the inbox's own `Chan(cap=N)` bounds memory). A
resource that faults while answering FAILS that call, so the connection
closes with no response, as for a faulting `Handler` (no `ask` timeout
until S3, DEC-207-6). Until gitea #447 S3 a `Router` pins its server's
connection tasks to the accept loop's core (`mounts` holds channels;
DEC-207-4): a server that wants its handlers PLACED across cores serves a
plain `Handler`, not a `Router`. WHAT A MOUNT COST THE COMPILER
(DEC-207-10 (a)): `_Proxy.forward` parks on its `ask`, so `Router.handle`
-- which dispatches rows through `Handler`, a protocol `Router` itself
satisfies -- is a PARKING method that reaches itself through the
protocol fan-out: a recursive sync-call-to-async, which the C backend
refused by name until this slice (the gitea #178 cycle fence; now a
coinductive admission in codegen.c's task_inst_is_native) and whose
receiver proof had to learn a method call on a tracked binding, a bare
request forwarded into a method, a `Chan` field read and an `ask`
payload (node_uses_binding_beyond_reads). Every `Router` program is a
parking dispatch now, `examples/http_routes.velo` included: one hidden
child task per routed request, the same shape `serve` already took for a
parking `Handler` since gitea #133.

WHAT IT COST THE EMITTER: `Router` is the first COMPOSITE in the tree --
a struct that implements a protocol AND dispatches through that SAME
protocol inside its implementing method -- and it made the C backend
STACK-OVERFLOW (SIGSEGV, not a decline): `node_is_proto_async_dispatch`
("may this dispatch park?") walked every implementation of `Handler`,
`Router.handle` among them, and RESET the call-graph depth budget to
the maximum on every hop instead of spending it, so it re-entered the
very method holding the dispatch forever. Fixed at the root (the arm
now threads `depth - 1` exactly as the direct-call arm always did;
pinned socket-free by `native_protocol_composite_self_dispatch`), not by
shaping the router around it.

KEEP-ALIVE (gitea #195, supersedes DEC-HTTP-5's "one request per
connection, respond `Connection: close`"). `_handle_conn` now serves
MULTIPLE requests off one accepted connection: an OUTER loop over
requests wraps the EXISTING accumulate-off-`c` loop (unchanged in shape
from S1/S1b -- see its own docstring), and after each response decides
whether to read another request off the SAME `c` or to close it. The
connection closes when, and only when:
  - the request itself carries `Connection: close`;
  - the request is HTTP/1.0 (DEC-195-4, below) and did NOT ask for
    `Connection: keep-alive`;
  - the response is streamed or pulled and the request is HTTP/1.0
    (gitea #485, RFC 9112 section 6.1): its body is close-delimited
    (`_delimit_for`), whatever the request's `Connection` said;
  - the HANDLER's own response carries `Connection: close` (a handler
    may opt OUT of persistence per response -- it may not opt IN where
    the request/version above already said close, DEC-195-2 below);
  - the connection has been answered `max_conn_requests` times (`serve`'s
    keyword, default `default_max_conn_requests`, 100; 0 is no cap): that
    last response says `Connection: close` and the client reconnects. It
    bounds what one connection can hold between requests (Apache's
    MaxKeepAliveRequests default; nginx's keepalive_requests is 1000). That
    close goes through the ERROR-THEN-CLOSE shutdown + drain below, so a
    client that pipelined past the cap gets the whole last response and a
    clean end of stream for the requests left unanswered (RFC 9112 section
    9.6), never an RST;
  - a parse failure (400/431/414/413/505, gitea #308): the error
    response is sent, then the connection closes -- unconditionally,
    since there is no `Request` to read a `Connection` header from and a
    peer that sent garbage has already shown it cannot be trusted to
    pipeline correctly;
  - a read TIMES OUT on a request AFTER the first (DEC-195-1, below);
  - the peer closes (EOF) with no bytes yet read for a NEW request, on
    any request after the first (the ordinary, graceful end of a
    persistent connection's life -- DEC-195-1's same posture, extended
    to a clean FIN the way it already covers an idle timeout). EOF with
    bytes ALREADY accumulated for the request in progress (any request,
    including the first) stays the pre-#195 400 -- a peer that started a
    request and abandoned it mid-stream is a protocol violation, not a
    graceful close, whichever request number it was.

DEC-195-1 -- AN IDLE CONNECTION'S TIMEOUT IS SILENT, NEVER A 408. The
FIRST request's read timing out is still a `408` (gitea #193's own
contract, unchanged: a peer that connects and sends nothing has not yet
proven it is a real client). A SUBSEQUENT request's read timing out is
different in kind, not just in count: a keep-alive connection sitting
idle between requests is the NORMAL end of its life (the client simply
has nothing more to ask), not an error -- so `_handle_conn` closes `c`
with no response at all, the same way a plain graceful EOF closes it.
Writing a `408` there would be actively wrong: RFC 9110 reserves `408`
for "the server did not receive a complete request... within the time
it was prepared to wait" on a request ALREADY IN PROGRESS, and there is
no request in progress on an idle connection to report one for.

DEC-195-2 -- THE INTERNAL WRITER TAKES AN EXPLICIT `keep_alive: bool`;
THE PUBLIC `write_response`/`serialize_response` DEFAULT TO close, so
neither existing caller's behaviour or wire bytes change one bit.
`serialize_response(r, keep_alive: bool = False) -> str` (a plain sync
task, so the default always cost nothing at any call site -- unlike an
async task's OWN defaulted parameter at a SPAWN site before gitea #251
closed that gap elsewhere in this module) emits
`Connection: keep-alive` when `keep_alive`, `Connection: close`
otherwise -- ALWAYS one or the other, explicitly, never omitted: HTTP/1.1
does not strictly need the header when persisting, but sending it
anyway costs nothing and keeps ONE code path instead of a third,
omit-the-header case. The module-private `_write_response_conn(s, r,
keep_alive) -> int ! IoError` is `write_response`'s own body with
`keep_alive` threaded through instead of hard-coded `False`; only
`_handle_conn` calls it. `write_response(s, r)` itself is UNCHANGED --
still `serialize_response(r)` with the implicit default, so an external
caller (the standalone `read_request`/`write_response` pattern, or a
hand-written accept loop like `docs/classifier-app-design.md`'s) sees
the exact same bytes it always has.

DEC-195-3 -- NO GENERAL "read another request off this open connection"
PUBLIC PRIMITIVE, AND WHY ONE CANNOT EXIST UNDER THE CURRENT Socket-MOVE
MODEL (gitea #110). `_handle_conn`'s own docstring already explains why
it cannot delegate to `read_request` even ONCE: `read_request` is itself
an async TASK, and BOTH ways to invoke one -- an explicit `spawn ...
inside d; await`, or the implicit sync-call-to-async form -- hand the
`Socket` argument away for good (moved into the callee's own pool,
closed at ITS terminate). That argument applies with EQUAL force to a
hypothetical "read the NEXT request" sibling meant to be called
REPEATEDLY by an external caller that still holds the socket: the very
first such call would move the socket into the call's own short-lived
child task and close it there, so a second call on the same connection
could never be written -- the checker would refuse the reused binding
as "used after it was moved" even if it had somewhere left to reach
(there is no "hand a moved Socket back" mechanism on any crossing this
module -- or the language -- has). So there is no `read_request_conn`
sibling: the per-connection accumulation buffer is nothing more than
`_handle_conn`'s own LOCAL `buf` variable, now carried across
ITS OWN outer per-request loop instead of being dropped after one
request, exactly the way `read_request_tls`'s own inlined loop already
has to live inside ONE task for the identical Socket-liveness reason.
The only way to serve more than one request off a connection is for ONE
task to own that connection for its WHOLE lifetime -- `_handle_conn`, or
a hand-written accept loop that follows the same shape, never a
repeatable external call. `read_request`'s OWN public signature and
single-shot behaviour are therefore UNCHANGED by gitea #195 -- it still
reads exactly one request and hands the (now consumed) socket to
whichever task called it, unaffected by anything above.

PIPELINING (item 2 of gitea #195): bytes read past one request's end
(the client sent a second request before reading the first reply, or a
`sock_read` chunk just happened to span the boundary) are NOT dropped.
The module-private `_ParsedPrefix{req: Request, consumed: int}` struct
and the sync helper task `_parse_prefix(raw, st) -> _ParsedPrefix !
HttpError` are `parse_request`'s own body, widened to also report how
many bytes of `raw` the successfully-parsed request occupied;
`parse_request(raw) -> Request ! HttpError` itself is now a 3-line
wrapper that calls `_parse_prefix` and drops the count -- its PUBLIC
signature and behaviour are UNCHANGED (see `examples/http_parse.velo`).
`_handle_conn`'s own inner accumulate loop calls `_parse_prefix` instead
of `parse_request` so it can slice `buf[consumed:]` into the NEXT
request's starting buffer rather than resetting to `""`, and tries a
parse of whatever is ALREADY in `buf` BEFORE issuing a new `sock_read` --
so a fully-pipelined second request already sitting in `buf` is answered
with NO extra read at all (see `native_http_keepalive_pipelined_both_
answered`). `_ParsedPrefix` is a STRUCT, not a `Tuple[Request, int]`, on
MEASURED grounds, not a style preference: `--why-not-native` on a
`Tuple[Request, int] ! HttpError`-returning sync task named the decline
verbatim -- `the return type is not a native ctype (codegen.c:9163)` --
because the fallible-union OK-half whitelist (`eu_cname_buf`,
codegen.c/codegen_gate.c) admits `int`/`float`/`bool`/`str`/`struct`
(gitea #107's own widening) but has no `Tuple` arm at all, independent
of any spawn/await crossing; the identical shape as a plain STRUCT
(nesting `Request` one level deeper, the same mechanism #107 already
proved for `Request` itself) compiles and matches the VM bit-for-bit --
confirmed directly with a throwaway probe before this struct was
written. `read_request`/`read_request_tls` do NOT switch to
`_parse_prefix` -- neither needs the consumed count (see DEC-195-3
above), and doing so would buy nothing while adding a call neither
backend has proven for their own (async, crossing) shapes.

DEC-195-4 -- `parse_request` NOW ACCEPTS `HTTP/1.0`, NOT ONLY
`HTTP/1.1`. Necessary, not incidental: item 1 of gitea #195 names "the
request is HTTP/1.0 without `Connection: keep-alive`" as one of the
connection-closing conditions, which presupposes such a request PARSES
at all -- pre-#195 it did not (`native_http_parse_bad_http_version`
pinned exactly `HTTP/1.0` as a 400, since DEC-HTTP-5 read "parse
HTTP/1.1" as HTTP/1.1-only). That pin now uses a genuinely-unsupported
literal (`HTTP/2.0`) to keep pinning the OTHER-version reject class;
`HTTP/1.0`'s own connection-default (close unless it explicitly asks for
`keep-alive`) is `native_http_keepalive_http10_closes`'s pin. The
response's OWN status line still always reads `HTTP/1.1` regardless of
the request's version (RFC 9110 permits a server to answer with the
highest version it itself supports) -- `serialize_response` is
unchanged on that point, deliberately out of this slice's scope.

CHUNKED TRANSFER ENCODING (gitea #196, the S7 backlog item): REQUEST
bodies encoded `Transfer-Encoding: chunked` are decoded, and a handler
may answer with a STREAMED (also chunked) response -- `parse_request`'s
`Content-Length`-only restriction and the writer's Content-Length-only
output (S7's own former limitation) are both closed. Decoding lives in
`_parse_prefix`, WIDENED rather than duplicated: the same header block,
request-line and Incomplete/431/414/400/505 machinery (gitea #308) runs
either way, and only the BODY step branches on whether `Transfer-
Encoding` is present --
`_parse_chunked_body` (its own docstring carries the full grammar and
size-policy argument) is to a chunked body exactly what `_content_length`
+ a plain slice is to a `Content-Length` one. `_parse_chunked_body`
itself works ACROSS `sock_read` CHUNK BOUNDARIES the same way
`_parse_prefix` always has: it is a function of whatever prefix of the
wire bytes `_handle_conn`'s (or `read_request`'s) own accumulate-and-
retry loop has assembled so far, reporting `Incomplete` ("not here yet")
until the terminator is actually in hand -- no new I/O-facing code was
needed for this, only a new BODY-shaped case inside the existing
incomplete-vs-error split `_parse_prefix` already made for a
`Content-Length` body. ONE addition to that split (the #196 review's
B1): the decoder is RESUMABLE, not re-run from the body's start on
every retry -- each loop owns a `_ChunkDecode` state (`pos`/`pieces`/
`decoded`, advanced only at a complete chunk boundary, reset per
request) and hands it back on each retry, so a request costs
O(chunks), never O(reads x chunks); the state struct's docstring
carries the measurement that forced it.

DEC-196-1 -- `Transfer-Encoding` TOGETHER WITH `Content-Length` IS A 400,
UNCONDITIONALLY (checked in `_parse_headers` (gitea #305 factored this
header-only half out of `_parse_prefix`), before either framing
header is even inspected for validity). RFC 9112 §6.3 permits a
recipient to treat `Transfer-Encoding` as authoritative and silently
ignore an accompanying `Content-Length` -- the "lenient" reading --
but this module takes the STRICTER, REFUSING posture instead: a request
carrying BOTH is exactly the shape request smuggling exploits (a
front-end proxy and this origin server disagreeing about where the body
ends), and a server sitting behind a reverse proxy -- this module's own
stated deployment shape, DEC-HTTP-9's "small origin server behind
Nginx" -- is precisely the position that posture is meant to protect.
Refusing is also the SIMPLER rule to implement correctly: there is no
"which one wins" logic to get right, and no scenario where accepting
the ambiguous request was ever the goal.

DEC-196-2 -- ONLY `chunked` IS SUPPORTED; ANY OTHER CODING IS A 501. A
`Transfer-Encoding` value that is anything but exactly `chunked`
(case-insensitively, after stripping surrounding whitespace) -- `gzip`,
`identity`, empty, or a codings LIST such as `gzip, chunked` (RFC 9112
requires `chunked` to be the FINAL coding when more than one is
stacked, a case this module does not attempt to parse at all) -- is
refused with `501 Not Implemented` rather than silently mis-framed or
passed through undecoded. `reason_phrase`'s existing 501 entry (S4,
predating this slice) already gives it a real reason phrase for free.
Both decisions key on the header's PRESENCE (`_headers_count`), never
on its value -- a bare `Transfer-Encoding:` line with an empty value
is present, hence a 501 -- and a `Transfer-Encoding` OR a
`Content-Length` header that appears MORE THAN ONCE is a 400 (only the
first line's value is ever read, so accepting a duplicate would make
the verdict depend on the sender's line order: `chunked` then `gzip`
is not the same request as `gzip` then `chunked`, and `Content-Length:
0` then `Content-Length: 45` is the classic CL.CL desync -- a front
end honouring the LAST value sees one request whose body is the 45
bytes this server would serve as a smuggled second request).

SIZE POLICY, CHUNKED (extends DEC-HTTP-9's `max_header_bytes`/
`max_body_bytes` to the chunked case, no new constants for the body
itself): the DE-CHUNKED total (the sum of every chunk's own declared
size) and the ENCODED total (the raw bytes of the chunked framing
itself, size lines and per-chunk CRLFs included) are EACH independently
bounded by `max_body_bytes`, exactly as `_content_length` bounds a
`Content-Length` body -- see `_parse_chunked_body`'s own docstring for
why BOTH bounds are needed (a many-tiny-chunks pattern can hold the
decoded total under the cap while the encoded overhead itself grows
without bound) and for the ONE new constant this slice does add,
`_max_chunk_line_bytes` (a chunk-size LINE's own length cap -- a
legitimate one is always a handful of hex digits, so an absurdly long
one with no CRLF in sight is malformed input, not "not here yet",
mirroring `max_header_bytes`'s own role for the request's header
block). An oversize chunk's declared size alone triggers its 413 --
`_parse_chunked_body` never reads that chunk's data bytes to do it.

STREAMED RESPONSES (gitea #196): the WRITER side, for a handler that
wants to emit a body as several pieces instead of one buffer. Two
surfaces, deliberately NOT one, because they sit on opposite sides of a
real architectural constraint (see "THE HANDLER SHAPE, DECIDED" above):
a `Handler.handle(self, req) -> Response` never gets the connection's
`Socket` -- only `_handle_conn` (inside `serve`'s accept loop) has it --
so a handler cannot itself drive an incremental write loop against the
wire.

  - `response_stream(status, chunks: List[str]) -> Response` is the
    `Handler`/`serve()`-reachable surface: `chunks` is the body
    PRE-COMPUTED as an ordered list of pieces, carried in a `Response`
    value (new `chunked`/`chunks` fields, `Response`'s own docstring)
    that crosses the SAME spawn/await boundary every other `Response`
    already does (gitea #90/#107/#133 -- unaffected by these two new
    fields, confirmed directly: see the CENSUS paragraph below).
    `serialize_response`/`_write_response_conn`/`write_response` render
    it in ONE PASS (headers, then every chunk's own `_chunk_frame`
    framing, then the `0\r\n\r\n` terminator, all still ONE `sock_write`
    call) -- a real `Transfer-Encoding: chunked` response on the wire,
    but not a WRITE that happens incrementally, because every piece was
    already known before the write began.
  - `write_response_chunked`/`write_chunk`/`write_chunk_end` are the
    GENUINELY incremental surface, for a caller with direct `Socket`
    access (a hand-written accept loop, mirroring `docs/classifier-app-
    design.md`'s own pattern -- see "THE CLASSIFIER DREAM'S SPELLING"
    above): each chunk is written to the wire the INSTANT it is
    produced. This is the shape a genuinely-incremental producer (a
    large-model inference endpoint emitting tokens as they are decoded,
    the issue's own example) actually needs, and it is unreachable from
    inside `Handler.handle` for the Socket-access reason above.

THE CENSUS (gitea #196): why `List[str]`, not something that would let
`response_stream` be genuinely incremental TOO. Two alternatives were
probed with `--why-not-native` before this shape was picked, neither a
vague judgment call:
  - a `Chan[str]` field on `Response`, with a producer task `send`ing
    into it while the `Handler`/`serve()` machinery drains it: DECLINES
    the instant such a `Response` crosses an `await` -- `--why-not-
    native` names it verbatim, `this \`await\` result type does not
    cross the task boundary (codegen_gate.c:3333)` -- the struct
    ok-half whitelist (`eu_cname_buf`, gitea #107) that admits
    `int`/`float`/`bool`/`str`/`struct` has no path for a struct
    CONTAINING a `Chan` field, unlike a bare `Chan[T]` argument crossing
    a spawn on its own (gitea #242's own admission, a different site in
    the gate entirely). A GENERAL fix is real, scoped follow-up work --
    filed as gitea #257 -- not a shape this slice can widen in passing;
    see docs/channel-lifetime.md for the channel-crossing rules this
    would extend. Even setting that gap aside, a `Chan[str]`-based
    design still needs a PRODUCER task somewhere `send`ing into it, and
    that producer needs a `Domain` to run in that the handler itself
    does not own (`Handler.handle` is a plain, unparented method call
    from inside `_handle_conn` -- see "THE HANDLER SHAPE, DECIDED"
    above) -- a second, independent reason this shape does not fit the
    current architecture even once the gate admits it.
  - a generator return type (`-> yields str`) as a struct FIELD: not
    merely a decline but a SYNTACTIC non-starter -- `yields` is a TASK
    return-type annotation (`docs/lang/README.md`'s "Generator tasks"
    section), not a reusable TYPE with its own grammar position a field
    could be declared with; there is no `Generator[T]`-shaped type to
    write `chunks: Generator[str]` with in the first place.
  - the shape actually shipped -- a `bool` + `List[str]` field pair on
    the EXISTING `Response` struct, crossing exactly the way its
    existing `List[Header]` field already does -- was confirmed CLEAN
    with a throwaway probe (`--emit-c --why-not-native`, zero declines)
    before any of the real implementation was written, then re-confirmed
    end to end with `tools/parity.sh` (native and VM agreeing bit for
    bit) on the same probe.

THE RESIDUE, CLOSED BY gitea #257 (docs/http-server-design.md section
12, DEC-257-1..9): TRUE incremental streaming through `Handler`/`serve()`
is a PULL source carried in the `Response`, not the channel/generator
field the census above probed. `protocol ChunkSource: def next_chunk(mut
self) -> str` (and `BytesChunkSource.next_chunk_bytes`, the #363 twin);
`response_source(status, src)`/`response_source_bytes` build a
`Response` with a `Pulled` body. The CONNECTION task (`_handle_conn`,
inline) writes the head, then calls `next_chunk()`
and writes each piece as one wire chunk the moment it returns, until the
source answers `""` (`b""`) -- so the producer's home is the connection
task itself (no Domain is needed), back-pressure is one chunk deep (the
next pull waits for the previous chunk's write), a failed write STOPS the
pulls (a client that went away cancels the producer by never resuming
it), a `HEAD` request never pulls at all, and no channel is received
from, so `--cores N` placement of the connection tasks is unchanged (a
connection task that RECEIVES is pinned, DEC-447-5 (a) -- the reason the
push shape was not taken). The pull runs INLINE in `_handle_conn`, which
owns the `Response` as a local: every one-shot writer --
`serialize_response`/`_bytes`, `write_response`, `write_response_tls` --
FAULTS on a sourced `Response` (`_fault_sourced`; `write_response`'s
docstring has the measured reason). A hand-written loop drives a source
with the direct-`Socket` writers (`write_response_chunked`/`write_chunk`/
`write_chunk_end`), exactly as `_handle_conn` does. Over TLS, `serve_tls`'s
`_handle_conn_tls` pulls inline the same way (gitea #460).

HOST HEADER VALIDATION (gitea #305, RFC 9112 section 3.2): an HTTP/1.1
request MUST carry exactly one `Host` header; a request with none, or
with more than one, is a 400. HTTP/1.0 predates `Host` being mandatory
at all -- a request with no `Host` header on THAT version is accepted
(and this module does not police a duplicate on 1.0 either, since the
RFC's MUST is 1.1-only). Checked in `_parse_headers`, the ONE place
both `parse_request`'s one-shot callers and every accumulation loop
(`read_request`/`read_request_tls`/`_handle_conn`) share, keyed on
PRESENCE (`_headers_count`, never the value) for the identical reason
DEC-196-1/DEC-196-2 already key their own duplicate-framing-header
checks that way -- a bare `Host:` line still counts as present.

EXPECT: 100-CONTINUE (gitea #305, RFC 9110 section 10.1.1): a client
that sends `Expect: 100-continue` is asking permission to send its body
before actually sending it -- curl does this automatically for a body
over ~1 KB (`-d`/`-T`), and without this, IT WAITS ~1 SECOND for an
interim reply that never comes before sending the body anyway (measured
before this slice: every such upload to a velo server stalled for
that second). Handled in two places that divide the work exactly the
way `_ParsedHead`'s own docstring explains:
  - `_parse_headers` decides the ANSWER: `expect_continue == True` when
    `Expect`'s value is exactly `100-continue` (case-insensitively); any
    OTHER value FAILS the whole parse with 417 (checked LAST, so a
    request that would fail for another reason -- a bad Content-Length,
    a missing Host -- fails with THAT status instead, never earns a
    417 it has no business getting: "only when the request is otherwise
    acceptable", the issue's own wording). No `Expect` header at all is
    simply `expect_continue == False`, no different from any other
    request.
  - `read_request`/`read_request_tls`/`_handle_conn` decide the TIMING:
    each re-checks `_parse_headers(buf)` (or its TLS-transport twin)
    BEFORE every retry of its OWN accumulation loop, and the FIRST time
    it comes back with headers complete, writes the interim
    `HTTP/1.1 100 Continue\r\n\r\n` immediately if `expect_continue`,
    tracked by a per-request `sent_continue` flag so it is written AT
    MOST once. This is deliberately NOT decided inside `_parse_prefix`/
    `_parse_headers` themselves, which stay PURE (no I/O, callable from
    the one-shot `parse_request` with no socket at all) -- the write
    needs a live transport, so only a caller that HAS one can do it,
    exactly the same split `read_timeout` already draws between the
    pure parser and its socket-owning callers.
`parse_request` itself (fed an already-complete request, one shot, no
socket to write an interim reply to) still ENFORCES an unacceptable
`Expect` value as a 417 -- the check is a request-validity question
independent of transport -- it simply never has occasion to write the
`100 Continue` a live accumulation loop would, since by the time
`parse_request` is called the client has, by construction, already
sent everything.

DATE (gitea #305, RFC 9110 section 5.6.7): every response `serialize_
response` renders carries a `Date` header in IMF-fixdate
(`Sun, 06 Nov 1994 08:49:37 GMT`), from `datetime.now().http_date()` --
ALWAYS added, and any caller-set `Date` entry is dropped first (the
same drop-then-add rule `Content-Length`/`Connection`/`Transfer-
Encoding` already follow, extended to a fourth header rather than
given a second mechanism). `datetime` had no IMF-fixdate renderer
before this slice (only `isoformat()`, ISO 8601) -- `DateTime.http_date
()` is the small, properly-pinned addition (fix-don't-go-around: the
stdlib gained the missing capability rather than http.velo growing its
own private copy of a weekday/month name table), pure velo like the
rest of that module's calendar arithmetic, so it is FFI-free on the ONE
non-deterministic input (`now()`'s own realtime clock read) and parity-
tested on the deterministic FORMAT (a regex over its shape), never the
exact value.

THE ONE THING NOT BUILT HERE: `read_request_tls`/`write_response_tls`
stay exactly as S1/C17 left them -- close-per-request, no `read_timeout`
parameter, no keep-alive. `read_tls`'s park waits on a DIRECTION the TLS
record layer decides at each step (WANT_READ/WANT_WRITE), not on fd
readability, so giving it an idle-timeout (the prerequisite the plaintext
side already needed, gitea #193, before persistence could even be
considered) needs that whole shape built a SECOND time over a materially
different wait primitive -- gitea #253, real scoped follow-up work, not a
gap in this slice. `read_request_tls`'s own docstring carries this same
note. The classifier's own hand-written accept loop
(`examples/classifier_serve.velo`) is unaffected either way -- it never
called `serve`/`Handler`, so it never inherits keep-alive from this
module at all (see "THE CLASSIFIER DREAM'S SPELLING" section above).

THE RESPONSE WRITER (S4): `Response{status, reason, headers, body}` is
`Header`/`List[Header]` reused verbatim from the request side (SAME
lowercased-name convention -- see `Header`'s own docstring), so a handler
that echoes a request header straight into a response header needs no
re-casing anywhere. `response`/`response_json`/`response_html`/
`response_error` are the one-line constructors for the common cases;
`response_set_header` mutates one in place,
replace-by-lowercased-name-or-append (order preserved, never a duplicate).
`serialize_response` renders the exact wire bytes --
it ALWAYS appends `Content-Length` itself, and `Connection: keep-alive`
or `Connection: close` depending on its own `keep_alive` parameter
(gitea #195, DEC-195-2 above; the default is `False` = close, unchanged
from DEC-HTTP-5's original v1 behaviour) after whatever headers the
caller set, dropping any caller-set `content-length`/`connection` entry
first so the two are REPLACED, never duplicated. `write_response` is the
`sock_write` (S1) pairing of `read_request` -- still `Connection: close`
always, per its own unchanged default.

A FREE-TASK API, NOT STRUCT METHODS, mirroring `header_get`/
`parse_request` -- the existing shape every task in this module already
uses -- even though a `mut self` method demonstrably lowers natively too
(`json.velo`'s `JsonWriter` mutates `self.out`/`self.counts` in exactly
this shape and is pinned natively via `json_escapes_round_trip`). Picked
for consistency with THIS module's own existing surface, not because the
method shape would have declined.

`write_response`'S RESULT CROSSES A SPAWN/AWAIT BOUNDARY WITH NO
RESTRICTION, unlike `read_request`'s (see the "WHAT DOES NOT LOWER (YET)"
section above): its OK half is a plain `int` (`sock_write`'s own return
type), squarely inside `eu_cname_buf`'s scalar/str whitelist, and
`sock_write` itself never parks (S1's own note), so `write_response` needs
no park-loop return-shape workaround either. Confirmed with a real
codegen-parity case over a loopback socket
(`native_http_response_write_loopback`) run with NO VM-only carve-out --
the first http.velo shape in this epic that crosses a task boundary with
no restriction at all. **No compiler gap was hit or filed by S4.**

STATUS-RANGE BOUND (DEC-HTTP-9): a status outside 100-599 is not a real
HTTP status at all -- a programming error, not a rare-but-legal input --
and FAULTS rather than producing a malformed wire response, the same
"wrong kind faults, never a silent zero" posture `json.velo`'s
accessors take for a different invariant. Checked in BOTH
`reason_phrase` (so every constructor inherits it) AND `serialize_response`
itself (so a hand-built `Response(9999, "whatever", [], "")` that never
went through `reason_phrase` -- its `reason` is already non-empty -- still
cannot reach the wire). An unlisted but IN-RANGE status (e.g. 299) is the
other case entirely and never faults: `reason_phrase` answers a generic
"Unknown Status" phrase for it.

HEADER-INJECTION BOUND: a header NAME or VALUE containing a raw `\r` or
`\n` is response splitting waiting to happen (a `\r\n` inside a header
VALUE forges the start of a second header line or an early
blank-line-plus-body; inside a NAME it is nonsensical whatever produced
it), and a NAME containing `:` or whitespace is never a legal HTTP
header field-name at all (RFC 9110's `token` grammar) -- all three are
programming errors, the same DEC-HTTP-9 posture the status-range bound
above takes, and FAULT via `_check_header_safe` rather than silently
passing the bytes through onto the wire. Checked in BOTH
`response_set_header` (so the ordinary path catches it immediately) AND
`serialize_response` itself, for every header actually emitted (so a
hand-built `Response(200, "OK", [Header("X-Evil", "a\r\nX-Injected:
yes")], "")` that never went through `response_set_header` still cannot
reach the wire) -- the same two-call-site shape the status-range bound
uses, for the same reason.

HEAD / OPTIONS (gitea #256, found by the #195 review): `parse_request`
accepts `HEAD` (and any other token) as an ordinary method -- there is no
method allow-list -- so a `Handler` sees `req.method == "HEAD"` exactly
as it would see `"GET"`, and MAY answer with a body (the module's own
docstring says so: "a handler returning a body for HEAD is fine"). What
changes is the WRITER: `_handle_conn` computes `is_head` off the
request it is about to answer and threads it into
`_write_response_conn`, which threads it into `serialize_response`'s new
`head` parameter -- every header `serialize_response` would have emitted
for the SAME response to a GET (the real `Content-Length`, or
`Transfer-Encoding: chunked`, per DEC-195-2/DEC-196's own rules,
unaffected) still renders, only the BODY bytes (and, for a chunked
response, the chunk frames and terminator -- RFC 9112 §6.3, a HEAD
response carries no message body AT ALL) are skipped. This is a WRITER
concern, not a handler one, because the reason it matters is keep-alive
framing (gitea #195): a client that (correctly, per RFC 9110 §9.3.2) does
not expect a body after HEAD would otherwise leave the server's
erroneously-sent body bytes sitting unread on the wire, corrupting the
NEXT response's own framing the instant this connection persists.
`write_response`/`write_response_tls` (the public, non-`_handle_conn`
writers) both pass `head=False` EXPLICITLY at their own call to
`serialize_response` -- never the omitted default -- for the identical
arity-wall reason `keep_alive` is already explicit there (see
`write_response`'s own docstring): once a plain sync task gains a THIRD
parameter, every existing forwarding call site must keep naming every
argument it already named, or a future widening of one of THOSE callers'
OWN signatures risks silently reintroducing the #170/#251 arity wall this
module has hit twice already.

`Router` (gitea #194) now serves `HEAD` off a registered `GET` route
automatically (RFC 9110 §9.1's own "a server SHOULD support HEAD for
every resource that supports GET" -- this module makes it structural
rather than a per-route chore): `Router.handle` tries an EXACT
(method, path) match first, exactly as before (so an explicit
`route(r, "HEAD", ...)` row still overrides the auto-dispatch when a
program wants a HEAD-specific answer -- e.g. one that skips expensive
work the GET handler would otherwise do only to have its body dropped
on the floor), and only when that misses AND the request's own method
is `HEAD` does it fall back to that path's `GET` row. A `405` (a path
hit, no method hit) now lists `HEAD` in its `Allow` header whenever
`GET` is also listed there -- the same "HEAD is GET's twin" rule applied
to the negative case, so a client asking `Allow` about a GET-only path
is told the truth. `OPTIONS` gets NO new special casing at all: it was
already an ordinary method as far as `parse_request`/`Router` are
concerned (no allow-list to have excluded it), so it already reaches a
`Handler`'s own logic, or the router's ordinary `404`/`405` -- a
"defined answer" either way, never an implicit/accidental body (the
HEAD fix above does not touch it: `is_head` is `req.method == "HEAD"`
only, so an `OPTIONS` response's body -- typically empty, a caller's own
choice -- renders exactly as the handler built it).

ERROR-THEN-CLOSE WITHOUT AN RST (gitea #255, found by the #195 review):
`_handle_conn`'s `had_error` branch writes a `400`/`431`/`414`/`413`/
`408`/`505` (gitea #308 added 431/414/505 to this set) and used to
`close(c)` immediately after. If the peer's own request bytes were
still arriving (an oversize body mid-stream, or a pipelined SECOND
request sent right behind the first) those bytes are still sitting
UNREAD in the socket's kernel receive buffer at that instant, and
Linux's `close(2)` on a socket with unread data queued sends a TCP RST
instead of a clean FIN -- the client can then see `ConnectionResetError`
BEFORE it ever reads the error response this connection carefully wrote,
losing the very answer the error path exists to deliver. Fixed with the
standard half-close-then-drain sequence: `sock_shutdown_write(c)` (a new
native, gitea #255, naming.md R57 -- `shutdown(fd, SHUT_WR)`: sends a
FIN, leaves reads open) immediately after writing the error response,
then an INLINE drain loop (`_handle_conn`'s own body -- a separate task
declined natively, `call_to_async_ok`'s Socket-argument fence, the same
restriction `read_request(c)` hits; see `_handle_conn`'s own docstring)
reads and discards whatever the peer sends next until EOF, a read
timeout, or `_drain_max_bytes` (64 KiB) of total drained bytes --
WHICHEVER COMES FIRST, so a peer that keeps streaming forever cannot pin
this connection's handler task open indefinitely; it is cut off and
closed anyway once the cap is reached. Only THEN does `close(c)` run, by
which point the receive buffer is empty (or the drain gave up under the
cap, the documented, bounded worst case) and the close is the ordinary
graceful kind. The `silent_close` branch (an idle keep-alive
connection's timeout, or a clean peer EOF between requests --
see the KEEP-ALIVE section above) needs none of this: there is no error
response to protect and, by construction, nothing else the peer meant to
send.
```
