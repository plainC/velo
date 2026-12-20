<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# HTTP resources as tasks — design round (gitea #207; the #55 north star)

## Current state (2026-10-13): S1 + S2a + S2 LANDED; DEC-207-10 RULED (a) and built

**S2 shipped** (`http.velo`: `protocol Resource` (`mut self`), `_Proxy` +
`mount(r, prefix, inbox, max_queue=1024)`, `serve_resource(template, inbox)`,
`path_tail`, `Router.mounts`; `examples/http_counter.velo` + system row
`lang_example_http_counter`; lowers natively, zero declines, parity + ASan
clean). **DEC-207-10 RULED (a)**, built in `codegen.c`: a RECURSIVE
sync-call-to-async lowers (task_inst_is_native answers a re-entry
PROVISIONALLY with a Tarjan lowlink; frames that leaned on a provisional
answer are memoized TENTATIVELY and promoted when the root closes — dense
24-member ring 0.10 s, pin `native_sync_call_dense_parking_cycle_admitted`);
the receiver read-only proof admits method calls on a tracked binding
(`self.helper()`, `r.h.handle(req)`), a `Chan` field read and a bare
`send`/`ask` payload. Pins: end of §3.3.

**DEC-207-11/-12 (§8), -11 RATIFIED by the user 2026-10-13:** receiver
MUTABILITY is part of protocol satisfaction (`mut self` ≠ `self`, both ways;
BREAKING in NEWS); protocol_decl_dispatch_ok reads the thunk's own
satisfier set (struct_provides_slot), not the name-only superset.

**Every `Router` program is a parking dispatch now** (`_Proxy.forward`
parks, so `Router.handle` is async-effective whether or not anything is
mounted): one hidden child per routed request, the shape `serve` took for a
parking `Handler` since #133; `examples/http_routes.velo` lowers and agrees
unchanged. Pre-S3 cost unchanged (§4.6, DEC-207-4): a mount pins the
server's connection tasks.

**#479:** `close` FAILS a request channel's queued calls (§4.4); a resource
that RETURNS leaves its queue to a successor until the run is QUIESCENT with
its entry parked (DEC-479-1 (c)), then every queued call fails (§4.5).
**DEC-479-2 RULED (a) (user, 2026-10-13):** the coarse quiescence rule
stands for 0.1.1 — a live receiver stuck on another dead resource loses its
queue too; the exact rule by reachability is #505 (0.1.2).

**S1 shipped** (`Chan[Req, Resp]`, `ask`/`recv`/`reply`, owed-reply obligation
+ teardown fail; both backends; README "Request channels", naming R82).
**S2a shipped**: the E1 cell (a struct holding a `Chan` FIELD crosses INTO a
child natively, the pointer SHARED; never OUT) and reachable-only protocol
fan-out in placement (row `why_pinned_unreachable_satisfier`).

**Next slice reads:** §3.3 (as built), §7, then S3's row.

Slices (§7): ~~S1~~ → ~~S2a~~ → ~~S2~~ → **S3** `ask(…, timeout=)` → **S4**
`supervise_resource` → **S5** path templates → **S6** post-#447-S3
measurement.

Decisions (§8, -1..-10 RULED (a), -11/-12 ratified, 2026-10-13): -1
one-method `protocol Resource` with `mut self`; -2 `Chan[Req, Resp]` +
`ask`/`reply`, one owed reply per (task, channel); -3 prefix `mount` +
`path_tail`; -4 accept the pre-S3 pin cost; -5 bounded inbox + `max_queue`
→ 503; -6 no ask timeout until S3; -7 velo-level supervision; -8 the
resource sees the verb unchanged; -9 `bytes` bodies cross by the STRING
row; -10 lift #178 natively; -11 receiver mutability is part of protocol
satisfaction; -12 the plain-dispatch fence reads the thunk's own set.
---

## 0. The crux, up front

Three facts decide the shape, all measured (§1):

1. **State needs ONE task.** The language has no shared mutable object across
   tasks by design (every struct crossing a spawn is a snapshot; the no-boxing
   invariant and the crossing table both say so). The only thing that keeps
   state across requests AND serializes mutations AND can be cancelled,
   supervised and restarted is a long-lived task with one inbox. That is the
   north star's claim, and it holds.
2. **The verb is a message, and the loop exists.** `req = recv(inbox); rep =
   r.handle(req)` is the whole dispatch; it lowers today. The north star's
   "signal" wording maps onto "a message on the resource's one inbox"; task
   SIGNALS proper (TERMINATE) stay the runtime's cancellation path, as now.
3. **The reply needs a slot that rides the message.** Nothing in the language
   can carry "where to answer" today: a `Chan` is not a channel element, and a
   shared reply channel misroutes. The slot is the ONE new primitive, and the
   runtime already has the right object for it: `velo_future_t` is refcounted,
   carries a by-ref result through a region (`velo_promise_fulfill_region`),
   survives its awaiter's death (the producer holds its own reference across
   the resolve — #447 S2), and is the one hand-off that is already correct
   across cores. `ask` = mint a future, send `{req, future}`, park on the
   future; `reply` = fulfil it. Everything else is velo in `http.velo`.

## 1. Census — what is true today (file:line, probes)

Probe programs lived in a scratch dir and are reproduced as the pins of §6;
every verdict below was read from `velo --quiet`, `velo --why-not-native
--emit-c`, `velo --why-pinned` and `tools/parity.sh` on the lane build.

### 1.1 The server as built (what a resource plugs into)

- `src/velo/lang/stdlib/http.velo`: `protocol Handler: def handle(self, req:
  Request) -> Response` (l.2537); `Router{routes: List[Route]}` is itself a
  `Handler` dispatching exact `(method, path)` rows, `?query` stripped,
  `HEAD`→`GET` fallback, 405+`Allow`, 404 (l.2596); `_handle_conn` calls
  `h.handle(req)` once per request (l.2898) inside the per-connection task;
  `_serve_loop` spawns `_handle_conn(c, h, read_timeout, write_timeout)
  inside d` under ONE `Domain(isolate=True)` (l.3093-3104), `h` a COPIED
  protocol value.
- Consequence, measured (P1): `struct Counter: n: int; def handle(mut self,
  …): self.n += 1` served three connections → `1 1 1`. The checker accepts a
  `mut self` implementation against a `self` protocol method; the copy makes
  the mutation private to the connection. Config rides in handler fields;
  STATE cannot.
- `docs/http-server-design.md` §6 item 10: routing has "no patterns/prefixes/
  path parameters … (residue, with the verb-signal resource north star)".

### 1.2 Channels, crossings, placement (the rules a resource must obey)

- `chan_elem_boundary_ok` (`typecheck.c:2986`) admits scalar/`str`/`bytes`/
  List/Set/Dict/struct/sum/protocol/tuple-per-position; a `Chan`, future,
  Func, File, Socket is refused. Nested fields are deliberately NOT walked
  there ("the VM's deep copy rejects it at runtime") — P2, a struct with a
  `reply: Chan[str]` field sent on a channel: VM `runtime error: cannot send
  this value on a channel: a member cannot cross a task boundary`; native
  DECLINE at the `send(c.reply, …)` statement (a field is not an admitted
  channel expression). Neither backend mislowers; the shape is simply out.
- A `Chan` AS a spawn argument shares the pool pointer on both backends
  (`chan_arg_shares_task_boundary`, #242); a struct HOLDING one does not cross
  E1 natively (P9: `codegen_gate.c:3032` "this spawn argument does not cross
  the task boundary natively"; via a protocol: P8c `codegen_gate.c:2986` "a
  spawn argument's sum/protocol type does not cross … (an obj struct behind it
  is not boundary-copyable)"). The field walk is
  `struct_decl_boundary_copyable_rec` (`codegen.c:9434`): scalar/enum/str/
  Array/struct/cgproto/container arms, no `CT_CHAN` arm → false. The VM shares
  the pointer and runs P8/P9 correctly (`ok 1 / ok 2 / hi`, `7`).
- `include/velo/lang/placement.h` (DEC-447-4 (b)): a `Chan` parameter "or a
  field/element of one" PINS (`arg-chan`); a body touching a `Chan` PINS
  (`body-chan`); a protocol fans out to every satisfying struct. P8
  `--why-pinned`: `spawn: main@57: pinned: arg-chan …` for the server spawn
  whose router holds a proxy with a `Chan` field.
- Futures: `include/velo/future.h` — refcounted (`velo_future_release`),
  `velo_promise_fulfill_region` records the result region, the last release
  reclaims an untaken region; `include/velo/lang/future_pool.h:64` "THE
  PRODUCER HOLDS ITS OWN REFERENCE (gitea #447 S2)". Multicore §4.3:
  "Futures (await): unchanged contract — producer anywhere, awaiter = the owner
  on its home."
- `select` arms are `case x = await <future>` and `timeout` only
  (`parser.c:3358`); there is no `recv` arm and no `recv(…, timeout=)`.

### 1.3 The resource loop lowers today — with two shape rules

- P10a/P10b/P11 (`protocol Res: def handle(mut self, req: Req) -> Rep`;
  `task loop(mut r: Res, inbox: Chan[Req], out: Chan[Rep])` with `while True:
  req = recv(inbox); rep = r.handle(req); send(out, rep)`, a `match
  req.method: case "POST": …` inside `handle`, ended by `d.cancel()`): VM
  `1 405 1 / done`, native emits, **`tools/parity.sh`: PARITY ok**.
- Rule A — **a fresh by-ref binding INSIDE the recv loop declines natively**
  (P4b `r: Req = recv(ch)` in the loop → `codegen_gate.c:7200`; the
  per-binding region reclaim gate, `codegen_gate.c:7890`). Declare the
  `mut req`/`mut rep` OUTSIDE the loop and assign (P4e/P4g lower). The
  stdlib loop is written that way.
- Rule B — **a `send` inside an `if`/`else` branch inside the recv loop
  declines** (P4h, int element, `codegen_gate.c:7200`; the recv-loop tail is
  "park-, return- and loop-control-free" except a bounded send,
  `codegen_gate.c:4293`). Keep the reply as the loop's own tail statement;
  branch INSIDE `handle`, not around the send.
- `for req in inbox` lowers natively since gitea #732 (README "ITER-CHAN") and
  ends on `close(inbox)`; `while True` + `recv` is the older spelling, ended
  by cancellation (P11) or by `close(inbox)` (a `recv` on a closed, drained
  channel faults — the loop's end).
- `chan_use_after_join_ok` (`codegen_gate.c:2856`): a channel MINTED in a task
  and mentioned both inside a `while`/`for` that contains a Domain join and
  after it declines ("an outside-minted cell is freed by iteration 1's join
  and read by iteration 2"). A channel that is a PARAMETER is exempt: P7b's
  supervisor loop lowers; P7 (inbox minted in the same task as the loop) does
  not. Hence the supervisor is its own task (§4.5).

### 1.4 The misroute, measured (why a reply slot is not optional)

P3 (three connection tasks `send(inbox, Req(cid, …))` then `recv(outbox)`;
one resource replies `Rep(cid, …)` in order) happens to match on the VM's
wake order. P3b adds `time.sleep(50ms)` to conn 1 BETWEEN its send and its recv:
`conn 2 got reply for 1 body 1 / conn 3 got reply for 2 … / conn 1 got reply
for 3 …`, `mismatches 3`. Several receivers parked on one channel are
first-taker by the core's design (`channel-lifetime.md` §1); a correlation id
cannot fix delivery, only detect it. This is the whole reason §3.2 exists.

## 2. The model

```
                    ask(inbox, req) ──────────────►  inbox: Chan[Request, Response]
 _handle_conn ──┐   (parks on a future)                      │ recv(inbox) → req
 (one per conn, │                                            ▼
  Router → Proxy)│   Response ◄──── future fulfilled ──  _resource_loop(mut r: Resource, inbox)
                └──  (region adopted at the park)        reply(inbox, r.handle(req))
                                                          one task · one inbox · state in r
```

- A **resource** is one long-lived task (`_resource_loop`) owning ONE copy
  of a user struct that implements `Resource`; it drains ONE inbox; every
  verb is a `Request` VALUE delivered as a message; mutations are serialized
  by construction (one task, one receiver).
- A **connection** stays what it is: `_handle_conn` → `Router.handle` → a
  `Proxy.handle` that `ask`s the resource's inbox and returns the `Response`.
  The accept loop is untouched (§4.8).
- A **reply** rides a per-call future inside the message; the resource never
  learns who asked, cannot reply to the wrong caller, and a dead caller's
  reply is dropped by refcount, not by luck.

## 3. Surface

### 3.1 The resource (DEC-207-1)

```python
protocol Resource:
    """A stateful HTTP resource: one task, one inbox; `handle` runs ONCE per
    request on the resource's own task, so `mut self` persists."""
    def handle(mut self, req: Request) -> Response
```

Deliberately the SAME shape as `Handler` but `mut self`: the one line of
difference that matters. Verb dispatch is the body's own `match req.method`
(string patterns lower — P11). A verb the resource does not implement is
answered by the resource itself (`response_error(405)` + `Allow` via
`response_set_header`); a stdlib helper `allow(resp, methods)` is nice-to-have.
No new declaration kind, no decorator in S1: a `resource` block with verb arms
would be grammar on both backends plus the checker for a sugar the macro
system can add later (`@verbs`-style, DEC-207-1 (c)).

### 3.2 The request channel (DEC-207-2): `Chan[Req, Resp]`, `ask`, `reply`

```python
inbox: Chan[Request, Response] = Chan(64)   # a REQUEST channel; bounded like any Chan
resp: Response = ask(inbox, req)            # send + PARK until replied (or faults, §4.4)
req: Request = recv(inbox)                  # take ONE call; a reply is now OWED on inbox
reply(inbox, resp)                          # fulfil the owed call; the asker wakes
```

- **Type.** `Chan[Req, Resp]` is a channel whose sends expect a reply; the
  two-parameter spelling reuses the generic-args grammar `Dict[K, V]` already
  has. Both element types obey `chan_elem_boundary_ok` (the request crosses at
  the ask, the reply at the fulfil). `send` on a request channel is a type
  error (every call expects an answer); `len`, `close`, `Chan(cap=N)` work as
  on `Chan[T]`.
- **`ask(ch, v) -> Resp`** mints a future in the ASKER's future pool (2 refs:
  the pool's and the slot's), copies `v` into a region exactly as a by-ref
  `send` does (E7), enqueues `{envelope, future}`, and parks on the future —
  the existing await-a-future park on both backends. On a FULL bounded
  channel the ask parks on the send side first, as a bounded `send` does. The
  result is adopted into the asker's binding like an `await` result (E5 cells:
  struct, cgproto, containers, tuple all admitted).
- **`recv(ch) -> Req`** on a request channel pops the envelope AND records the
  slot's future as the receiving TASK's pending obligation for `ch` (a small
  per-task table alongside its socket/chan/future pools — the task owns the
  obligation, so its teardown can settle it, §4.5). A second `recv` on `ch`
  while a reply is owed FAULTS ("a reply is owed on this channel"); so does
  `reply` with nothing owed, and `reply` twice. One pending per (task,
  channel): a resource answers in order, which is what serialization means.
  A worker POOL is N resources behind N inboxes, not N receivers on one.
- **`reply(ch, v)`** copies `v` into a region, `velo_promise_fulfill_region`s
  the owed future, releases the slot's reference, clears the obligation.
  A dead asker's future (its pool freed at its terminate) is still alive
  through the slot's reference: the fulfil publishes into a cell nobody
  awaits and the last release reclaims the region — no UAF, no leak, the
  same discipline `future_pool.h:64` already documents for placed children.
- **Teardown.** A task ending (return, cancel, FAULT) with an obligation owed
  FAILS the future (`velo_promise_fail`), so the asker never parks forever;
  the asker's `ask` then faults (S1) or returns the error (S3, DEC-207-6).
  Undelivered envelopes in a request channel at `velo_chan_pool_free` fail
  their futures in the slot destructor before the envelope is freed.
- **Both backends.** VM: `VELO_OP_ASK`/`VELO_OP_REPLY` + a request-channel
  arm in the recv op; a `Chan[Req, Resp]` value is the same `struct velo_chan`
  with a `reply` elem kind. Native: `cgchan.h` helpers `velo_cgchan_ask`/
  `_reply`; the gate admits `x = ask(…)` wherever `x = recv(…)` is admitted
  (statement classifier `classify_async_stmt`, the recv-loop tail
  `while_is_recv_loop`, Domain bodies, a parking protocol METHOD — #133/#90
  already lower a parking `handle`), and `reply(ch, v)` wherever a bounded
  `send` is (the one park-free tail statement). The checker types all three
  and refuses `send` on a request channel. One predicate for "is a request
  channel" read by checker, VM compiler and gate (CLAUDE.md's named-predicate
  rule).

### 3.3 `http.velo` (S2)

```python
task serve_resource(mut template: Resource, inbox: Chan[Request, Response]) -> int:
    """The resource task: ONE copy of `template` lives here; runs until the
    inbox is closed or the task is cancelled."""
    mut r: Resource = template          # the copy that persists
    mut req: Request = Request("", "", "", [], "")   # Rule A: bound OUTSIDE the loop
    mut resp: Response = response_error(500)
    while True:
        req = recv(inbox)
        resp = r.handle(req)
        reply(inbox, resp)              # Rule B: the tail, no branch around it
    return 0

struct _Proxy:                          # NOT a Handler (as built): a `mounts` row
    prefix: str
    inbox: Chan[Request, Response]
    max_queue: int
    def forward(self, req: Request) -> Response:
        ib: Chan[Request, Response] = self.inbox     # a channel operand is a binding
        if self.max_queue > 0 and len(ib) >= self.max_queue:
            mut busy: Response = response_error(503)     # DEC-207-5
            response_set_header(busy, "retry-after", "1")
            return busy
        rep: Response = ask(ib, req)
        return rep

task mount(mut r: Router, prefix: str, inbox: Chan[Request, Response],
           max_queue: int = 1024):
    """Every verb at `prefix` and below (`/kv`, `/kv/…`) goes to the resource
    behind `inbox`; exact `route` rows win over a mount; the longest mounted
    prefix wins among mounts (DEC-207-3)."""
```

`Router` gains `mounts: List[_Proxy]`, consulted after the exact rows and
before 404/405 (a mount answers every method, so the 405 computation stays the
rows' own). AS BUILT: `_Proxy`'s method is `forward`, not `handle`, so it is
not a structural `Handler` (a channel-holding satisfier would pin every
server's connection tasks, not only a mounting router's); `Router.handle`
binds every answer before returning it (`ans: Response = r.h.handle(req)`
— a parking call lowers only at a root position) and picks the longest
mount in two passes over the loop variable (the receiver proof tracks a
`for m in self.mounts` variable, not an element bound by index);
`router()` is `Router([], [])`. `path_tail(req.path, prefix) -> str` gives the resource the part
below its mount (query already stripped by the router's key; `req.path` is
untouched, as today). `Request`/`Response` are NOT changed (no `params`
field: #363's lane is editing `Request`'s body; a Dict field would also
widen every crossing of the struct). Path templates (`/kv/{key}`) are S5.


**S2 pins (as built):** the five `native_sync_call_*_recursive_*` pins
flipped from `_declines` to `_admitted` (absolute values);
`native_sync_call_struct_arg_forward_method` and
`native_async_mutual_recursion_cycle` admitted too; new
`native_sync_call_proto_composite_async_self_dispatch`,
`_proto_dispatch_ask_chan_field_resource`, `_self_method_call_admitted`,
`_dense_parking_cycle_admitted`, and the declines
`_method_on_tracked_receiver_mut_self_declines`,
`_method_forward_arg_returned_declines`, `_cycle_root_fails_declines`;
`test_tc_protocol` pins DEC-207-11.
### 3.4 Example — `examples/http_counter.velo` (the S2 pin)

```python
"""A stateful counter resource beside a stateless route: GET /counter reads,
POST /counter bumps, anything else is 405; three connections print 1 2 3."""

from http import Request, Response, Resource, Handler, response, response_error
from http import router, route, mount, serve_resource, serve_ready

struct Hello:
    """Stateless, as before."""
    def handle(self, req: Request) -> Response:
        return response(200, "hello")

struct Counter:
    """ONE copy lives on the resource task; `n` persists across connections."""
    n: int
    def handle(mut self, req: Request) -> Response:
        match req.method:
            case "POST":
                self.n += 1
                return response(200, str(self.n))
            case "GET":
                return response(200, str(self.n))
            case other:
                return response_error(405)

task main() -> int:
    inbox: Chan[Request, Response] = Chan(64)
    mut r = router()
    route(r, "GET", "/", Hello())
    mount(r, "/counter", inbox, max_queue=32)
    ready: Chan[int] = Chan()
    with Domain(10000ms, isolate=True) as d:
        res = spawn serve_resource(Counter(0), inbox) inside d
        srv = spawn serve_ready(0, r, ready, 3) inside d
        cli = spawn client(ready) inside d          # three POST /counter → 1 2 3
        rc = await cli
        rs = await srv
        close(inbox)                                 # ends the resource: recv faults → contained
    return 0
```

(`client`/`probe` as in `examples/http_routes.velo`.) AS BUILT the example
runs five probes — the stateless row, two `POST /counter` bumps, a `GET
/counter/x?q=1` that reports the count plus `path_tail` (`2 /x`), and a
`DELETE` the resource answers 405 + `Allow: GET, POST` itself — and the
system row `lang_example_http_counter` pins those lines. The resource is
spawned by the USER beside `serve_ready`, never by `serve`: its life, restart policy
and ending are the program's, and a server `stop` does not kill it.

## 4. Semantics

### 4.1 Request and response as messages (copy rules; bodies — DEC-207-9)

Both are ordinary by-ref structs today (`Request{method, path, version,
headers: List[Header], body: str}`, `Response{status, reason, headers, body,
chunked, chunks}`), already crossing E1/E5 in the server. At the ask the
`Request` is deep-copied into a region (E7's struct cell); at the reply the
`Response` is copied into a region the asker adopts (E5's). Two copies per
request, each bounded by DEC-HTTP-9's `max_header_bytes`/`max_body_bytes`.
`bytes` bodies (#363, in flight) ride E7/E5's STRING row cell for cell
(`bytes-design.md` §7; `chan_elem_boundary_ok` has the `TY_BYTES` arm) — a
resource needs no rule of its own for them, whichever field shape #363 lands.
A streamed `Response` (`chunked` + `chunks: List[str]`) crosses as the list it
is; TRUE incremental streaming from a resource is #257's shape, out of scope.

### 4.2 Reply routing — why a future and not a channel

- Correctness: one slot per call, addressed by identity, no first-taker race
  (P3b is the counter-example pin).
- Lifetime: a reply channel in the message would be a pointer into the
  asker's chan pool, freed at the asker's terminate — a cancelled connection
  would turn the resource's `send` into a UAF; refcounted channels are the
  `channel-lifetime.md` §5 "multiple listeners" future, not a day's work. A
  future is already refcounted with the producer-holds-a-reference rule.
- Multicore: the future is the ONE cross-core-proven hand-off (S0/S2 landed
  on it). `ask`'s reply path needs nothing when #447 S3 lands (§4.7).

### 4.3 Back-pressure (DEC-207-5)

Two bounds, both existing mechanisms: the inbox's `Chan(cap=N)` bounds MEMORY
(an `ask` on a full channel parks the connection — the client waits, exactly a
bounded producer's shape, `examples/double_buffer.velo`); the proxy's
`max_queue` bounds LATENCY: `len(inbox) >= max_queue` → immediate `503` with
`Retry-After: 1` so a slow resource degrades to fast refusals instead of a
wall of parked connections (`len` on a channel is O(1); an acquire load after
S3). Default `max_queue = 1024` (DEC-DOS-13 (a), gitea #2020; it was `0`,
off); `max_queue=0` turns it off, and the channel's cap alone then rules.
Pinned by the INTERLEAVE/count, never by totals (`channel-lifetime.md` gap 2's lesson).

### 4.4 Timeouts, a client that goes away, cancellation (DEC-207-6)

- A connection parked in `ask` is not woken by its peer closing (no EOF
  detection while parked on a future — the same as a slow `Handler` today);
  the reply is written to a dead socket, `_write_response_conn` fails, the
  connection ends. Bounds: S1 has the Domain deadline (`serve` opens none by
  default; a user's enclosing `with Domain(d)` reaches every parked ask). S3
  adds `ask(ch, v, timeout=<duration>) -> Resp ! <error>` (the `sock_read(…,
  timeout=)` precedent, naming.md R52); the proxy maps a timeout to `504` and
  a failed slot (resource died) to `503`. The timed `ask` itself landed as
  gitea #24 PT-S2 (`Resp ! TimeoutError`); the proxy's `504` landed as
  PT-S2b: `mount(..., ask_timeout=30s)` (DEC-PT-26 (b), R224).
- `d.cancel()`/deadline reaching an asker: the standard park-cancellation path;
  its future stays alive through the slot's reference; the eventual reply is
  dropped at the last release. Reaching the RESOURCE parked in `recv`: it ends
  with no obligation owed; queued envelopes fail their futures at pool free —
  or at once when the inbox is CLOSED (gitea #479: a request channel's close
  drops its queue through the slot destructor, and a call racing the close
  from another core is dropped the same way, so give-up's `close` really
  does fail every waiting asker). A resource that merely RETURNS leaves the
  queue for a successor (§4.5's "the queue survives") — until no task that
  could receive is left (DEC-479-1 (c), §4.5).
- Pipelined requests on one connection are answered in order because
  `_handle_conn` serves one at a time (unchanged).

### 4.5 Supervision, restart, state loss (DEC-207-7)

```python
task supervise_resource(template: Resource, inbox: Chan[Request, Response],
                        max_restarts: int) -> int:
    mut restarts: int = 0
    while restarts <= max_restarts:          # a COUNT only: no sliding period window (see below)
        with Domain(isolate=True) as d:
            r = spawn serve_resource(template, inbox) inside d
        restarts += 1                         # the join returns only when the resource ended
    close(inbox)                              # give-up: every further ask faults/503s at once
    return restarts
```

- Works on both backends today in shape (P7b: the inbox is a PARAMETER, so
  `chan_use_after_join_ok` admits the per-iteration Domain; the VM restarted
  twice). `isolate=True` contains the fault to the scope; the implicit join
  does not raise; the loop re-spawns a FRESH copy of `template` — a
  supervisor's restart semantics (`docs/supervision.md`) in velo, no new
  runtime. This loop counts restarts but has NO sliding `period` window; a real
  intensity window (max N restarts in a period) is in the `supervise`
  stdlib (docs/lang/supervise.md).
- **State loss is the template's initial value**; durable state is the
  resource's business (`sqlite3`, a file). **The queue survives**: the inbox
  belongs to its minting task's pool; envelopes queued when the resource
  faulted are drained by its successor. The ONE in-flight call dies with the
  task: its future is FAILED at teardown (§3.2), the asker faults (S1) — that
  connection closes with no response, a `502` behind nginx, the same posture
  as a faulting `Handler` (`contained-fault-design.md`) — or gets a `503`
  (S3). Give-up `close`s the inbox so askers fail fast instead of parking.
- **No successor (gitea #479, DEC-479-1 (c), RULED 2026-10-13).** "A
  successor will come" and "nobody will ever receive" look identical at
  the resource's return, so the return fails nothing. The queue is failed
  instead once the OWNER IS JOINING AND NO TASK THAT COULD RECEIVE IS LEFT,
  realized as QUIESCENCE: every task of the run parked, nothing able to wake
  one (no timer, no I/O, no extern job — the #482 detector's condition),
  with the entry still parked. Then no task can ever take a call, so
  `velo_chan_quiesce_drop` pops every call queued on a channel this run
  armed (a process-wide list of armed channels, tagged by the arming
  scheduler's id; the run forgets its tags at its join) and fails it
  through the slot destructor — the close's path and wording — and wakes
  any would-be asker parked on a full inbox, whose call fails at the next
  quiescence. The askers fault; the run goes on; only a run still stuck
  with nothing to fail is #482's deadlock. One core: the lang cluster's
  settle loops fail-and-rerun before the deadlock verdict; across cores:
  the termination group's QUIESCENCE HOOK (`velo_termination_set_quiesce_hook`,
  run once per quiescence under a mutex that re-proves quiescence, so a
  second detector never fails calls of a group the first one woke). A
  supervisor still running (between a death and the respawn) keeps the run
  live, so the queue survives for the successor — pinned
  (`native_ask_return_successor_drains`, `cores_chan_ask_return.velo`).
  Holder/receiver counting on the channel was rejected: who can still
  receive is reachability of the channel from live tasks (spawn args, E1
  struct fields), which no counter sees. Quiescence is already computed,
  but it is COARSER than the ruling: it fails every queued call of the run
  at once, so a live server parked on its own call to a returned backend
  loses its queued callers along with the backend's
  (#479's pin of that shape faulted three askers, then reported the #482
  deadlock, where exact (c) fails one call and answers two). Failing
  one channel per quiescence does not fix it (the order picks the victim).
  **DEC-479-2 RULED (a) (user, 2026-10-13):** the coarse rule stands (it
  only ever turns a run that was a deadlock into faults); (b), exact (c) via
  a reachability census of the parked tasks' channel holdings on both
  backends, is #505 (0.1.2).
  **#505 (DEC-505 (A), user, 2026-10-30): holding a channel is not being
  able to receive on it, so the exact rule counts RECEIVERS.** The checker's
  receive summary (`typecheck_rx.c`) stamps each task's request-channel
  parameters it may receive on (directly, or through what it calls or
  spawns; a fixpoint) and each `Chan()` mint its minting task itself
  receives on. At run time a mint so stamped is held for the channel's life
  (`velo_chan_rx_hold_owner`) and each spawn of a task with such parameters
  counts the child as a live receiver of those arguments until its reqstate
  settles (`velo_lang_reqstate_rx_hold`, released on every exit edge). At
  the quiescence the EXACT pass fails only the queues of channels nobody
  holds; if that fails nothing, the coarse pass above runs (never worse than
  DEC-479-2). A receive the summary cannot track (a channel read from a
  field, an element, an alias, a closure; a receive in a method or lambda;
  a receiving task taken as a value) holds every channel of the program, so
  only the coarse rule applies. Pinned: the renamed
  `native_ask_quiescence_fails_only_unreceived` (one fault, two answers),
  `native_ask_quiescence_returned_receiver`,
  `native_ask_quiescence_fallback_held`,
  `native_ask_quiescence_untrackable_alias`, `cores_chan_ask_exact.velo`.
  A minting task that only SPAWNS receivers does not hold its channel: if
  it would spawn a successor receiver only after a failure elsewhere woke
  it, the exact pass may already have failed that queue (as the coarse rule
  always did).
- No runtime supervisor is needed: `isolate=True` + a loop IS one_for_one;
  the tree is nesting (the `supervise` stdlib is built the same way).

### 4.6 Coexistence with stateless `Handler`s (DEC-207-4)

One `Router` holds exact rows AND mounts; `serve`/`serve_ready` are unchanged;
a program mixes freely (§3.4). The cost, until #447 S3: the proxy's `Chan`
field pins EVERY connection handler of that server to the accept loop's core
(the `Handler` protocol fans out to `Router` → `List[Route]`/`mounts` →
`_Proxy`; placement.h (a)). `--why-pinned` says so per spawn site. A program
that needs placed stateless handlers in 0.1.1 runs them in a second
`serve_ready` with a router that has no mounts (two ports) — documented, not
engineered around.

### 4.7 Under `--cores N`, before and after #447 S3

- **Before S3 (0.1.1):** the resource task is pinned (`body-chan`) to its
  spawner's core; every `_handle_conn` of a server whose router carries a
  mount is pinned (`arg-chan` via a field) to the accept loop's core; the
  whole server is single-core, correct, and says so. The reply future is
  minted and awaited on that same core. Nothing in S1/S2 touches the ring.
- **After S3** (the ring becomes a spinlocked MPSC ring, senders anywhere, all
  receivers of a channel on one home — DEC-447-5 (a)): `_handle_conn`s are
  placed again (the proxy's field is a Chan a SENDER holds — the S3 rule
  retires `arg-chan`/`body-chan` for senders), each `ask` is a cross-core
  send, the resource stays the single-home receiver on its core, and the
  reply is "producer anywhere, awaiter on its home" — already the future's
  contract. `len(inbox)` from a placed proxy becomes the acquire load S3
  specifies. The per-task obligation table is owner-thread only (the
  resource's). **No resource-side change is planned for S3**; S6 measures it
  (`apps-velo/httpbench.velo` gains a resource route).
- Determinism: a resource serializes its own state, so `--cores N` changes
  WHICH connection's POST is counted first, never the count (the §3.4 pin
  asserts the SET of bodies `{1,2,3}` per connection order only where the
  client is sequential).

### 4.8 The accept loop stays a plain Domain

`_serve_loop` and `_handle_conn` are not edited for resources (S2 touches
`Router`, adds `mount`/`_Proxy`/`serve_resource`/`path_tail`). The resource
task is the user's child, outside `serve`'s `Domain(isolate=True)`; `stop`/
`drain_timeout_ms` keep their meaning (connections drain; a resource keeps
running until its owner ends it). The one new thing a connection does is
park inside `Router.handle` → `_Proxy.forward` → `ask`. That premise — "a
parking protocol method, admitted since #133/#90" — was FALSE as written
(the header's DEC-207-10 story): `Router.handle` parking makes it a
recursive sync-call-to-async through the `Handler` fan-out, which the gate
refused until DEC-207-10 (a) lifted the #178 cycle fence and taught the
receiver proof the composite's shapes.

### 4.9 WebSocket touchpoint (#206, designed concurrently — not a dependency)

A WebSocket connection task (long-lived, framing `bytes`) can `ask` a
resource per inbound frame exactly as an HTTP connection does — request/reply
needs nothing from #206 and #206 needs nothing from here. Server PUSH (a
resource notifying N live connections) is a different primitive: a
connection-owned `Chan` handed to the resource, i.e. a channel as a message
element with a lifetime — `channel-lifetime.md` §5's multi-listener future.
Named here so neither design pretends the other covers it.

## 5. What S1 touches (file level)

- `include/velo/lang/chan.h`, `src/velo/lang/chan.c`: a request-channel elem
  kind; the slot envelope grows a `velo_future_t *reply` (NULL on a plain
  channel); slot destructor fails an undelivered reply.
- `include/velo/chan.h`/`src/velo/core/chan.c`: nothing structural — the
  envelope is the language layer's; `velo_chan_set_slot_dtor` already exists.
- Per-task obligation table: VM `lang_vm_task` (beside its pools, `vm.c:4027`
  region) and native `velo__t` (beside `velo__sockets`, `codegen_async.c`);
  settled in the task-end path both backends already run for pools.
- Checker (`typecheck.c`): `Chan[Req, Resp]` type (TY_CHAN with a reply
  type), `ask`/`reply` builtins, `send` refused on a request channel, the
  recording of both element types for placement (`typecheck_place.c` needs no
  new rule: a `Chan` is a `Chan`).
- VM (`compiler.c`, `vm.c`, `vm_ops_chan.spec`): `ASK` (send-park on full,
  then await-park), `REPLY`, recv's obligation record.
- Native (`codegen_gate.c`, `codegen_async.c`, `codegen_cross.c`, `cgchan.h`):
  gate arms for `ask` beside recv's (statement classifier, recv-loop tail,
  Domain body, method body), `reply` beside bounded send's; E7 cells reused
  for the request, E5's for the reply adoption; `--why-not-native` names the
  new declines with `CG_DECLINE`.
- `docs/lang/README.md` channels section, `docs/lang/naming.md` R82 (§9).

S2 adds the `CT_CHAN` arm to `struct_decl_boundary_copyable_rec` (SHARE the
pointer; the generated `velo_cguser_copy` copies the field as a pointer) and
the `http.velo` surface. The `cg_crossing` E1 cell's `reason` text for the
old decline stays for the census; `tools/decline_census.sh`'s baseline moves
by the admitted rows only.

## 6. Pins / teeth

- `tests/lang_cases/codegen/` (`assert_codegen`, registered):
  `native_ask_reply_roundtrip` (int→str); `native_ask_reply_struct_payload`
  (a Request-shaped struct with a `List` field in, a struct out);
  `native_ask_reply_three_askers_dawdler` — P3b's shape under `ask`: every
  asker prints ITS OWN cid back, `mismatches 0` (teeth: route replies through
  a shared outbox and the same program prints `mismatches 3`);
  `native_ask_bounded_inbox_parks` (cap=1, the interleave pinned);
  `native_reply_without_pending_faults`, `native_recv_twice_owed_faults`,
  `native_reply_twice_faults` (both backends, same text);
  `native_ask_resource_faults_pending_fails` — the resource faults between
  `recv` and `reply` under `isolate=True`; the asker's fault is contained and
  the program ends (teeth: neuter the teardown fail → the asker parks until
  the case's Domain deadline, a different output);
  `native_ask_asker_cancelled_reply_dropped` under `tools/parity-asan.sh`
  (the dead-asker reply is the UAF/leak shape parity cannot see);
  S2: `native_struct_with_chan_field_spawn_arg`, `native_protocol_with_chan_
  field_spawn_arg` (parity + ASan).
- `examples/http_counter.velo` + `tests/system/run_tests.py` row
  `lang_example_http_counter` asserting `^1$ ^2$ ^3$` (P1's `1 1 1` flipped);
  it counts toward `examples_lower_natively` and `apps_velo_codegen_parity`.
- `why_pinned_traces_each_spawn` gains the mounted-router spawn
  (`arg-chan` through a field — the pre-S3 cost, pinned so S3 can flip it).
- Supervision (S4, planned, not built): `native_supervise_resource_restarts_keeps_queue` — two
  faults, three queued calls, the third answered by the second incarnation
  with reset state.
- Every new case through `tools/parity-asan.sh` (a gate-widening's standing
  rule), and `bench_lang_eval_runs` after the `.velo` edits.

## 7. Slice plan

| Slice | Content | Size / model | Lands |
|---|---|---|---|
| **S1** (LANDED) | `Chan[Req, Resp]`, `ask`/`reply`, obligation table + teardown fail, checker + VM + native, pins §6 (first 8 cases), README + naming R82 | 1.5–2 days, Opus (gate/emitter + both backends; the velo-reviewer full pass) | 0.1.1 |
| **S2** (LANDED) | E1 `CT_CHAN` field cell (share, S2a); DEC-207-10 (a): the recursive sync-call-to-async admitted + the receiver proof's method/chan-field/ask-payload arms; `http.velo`: `Resource`, `serve_resource`, `mount`, `_Proxy` (+`max_queue`/503), `path_tail`, `Router.mounts`; `examples/http_counter.velo` + system row; why-pinned row (S2a) | 1 day, Sonnet (velo + one cell) with an Opus review | 0.1.1 |
| **S3** | `ask(…, timeout=) -> Resp ! <err>`; proxy maps 504/503; `_Proxy` on a failed slot | 1 day, Opus | 0.1.2 |
| **S4** | NOT BUILT: `supervise_resource` moves into the `supervise` stdlib (gitea #1321: intensity window, give-up closes inbox), pin | 0.5 day, Sonnet | 0.1.5 |
| **S5** | path templates `/kv/{key}` → `path_params(req, template) -> Dict[str,str]`, longest-match rules | 0.5–1 day, Sonnet | 0.1.2 |
| **S6** | after #447 S3: measure `httpbench` with a resource route at 1/2/4/8; retire the §4.6 two-port note | 0.5 day | 0.1.2 |

S1 is the critical path and the only compiler work; S2 can start on the gate
cell in parallel once S1's type spelling is fixed (the `http.velo` half needs
S1 to run). If S1 slips past Wednesday, S2's `http.velo` half still lands
with the VM-only `ask` behind a decline — but that is exactly the "VM-only
new surface" CLAUDE.md forbids, so the honest fallback is to DEFER both to
0.1.2 rather than ship half.

## 8. Decisions (DEC-207-n; each RULED by the user 2026-10-13 — every recommendation accepted)

- **DEC-207-1 — Resource declaration surface.** (a) `protocol Resource: def
  handle(mut self, req: Request) -> Response`, verb dispatch in the body;
  (b) a new `resource` declaration with verb arms (`on GET:` …) — parser +
  checker + both backends; (c) `@resource`/`@verbs` decorator generating (a)'s
  plumbing via the meta layer/macros. **RULED (a)** (user, 2026-10-13) for S1/S2 — zero
  grammar, lowers today (P10/P11), one line from `Handler`; (c) is later
  sugar on top of (a); (b) is rejected (VM-only risk, grammar for no gain).
- **DEC-207-2 — The reply slot.** (a) `Chan[Req, Resp]` + `ask`/`reply`,
  one owed reply per (task, channel), slot = refcounted future; (b) an
  explicit `Call[Req, Resp]` handle returned by `recv` (out-of-order replies,
  heavier typing, a handle that still cannot ride a message); (c) velo-only
  correlation id + shared outbox; (d) a `Chan` inside the message.
  **RULED (a)** (user, 2026-10-13). (c) misroutes (P3b); (d) is a UAF/lifetime project; (b)
  buys little a one-task resource needs and can be layered later.
- **DEC-207-3 — URL → resource mapping.** (a) prefix `mount(r, prefix,
  inbox)`, exact rows first, longest prefix among mounts, `path_tail` helper,
  `Request` unchanged; (b) templates with params in S2 (`Request.params`
  field); (c) one resource per exact path only. **RULED (a)** (user, 2026-10-13) now, (b) as
  S5 WITHOUT a `Request` field (a helper returning `Dict[str, str]`) — #363 is
  editing `Request`, and a Dict field widens every crossing of it.
- **DEC-207-4 — Coexistence and the pre-S3 pin cost.** (a) accept that one
  mount pins the server's handlers until #447 S3 and say so in `--why-pinned`
  + the README; (b) block S2 on #447 S3; (c) a separate `serve_resources`
  entry point so stateless servers never pay. **RULED (a)** (user, 2026-10-13) — correct and
  explicit; (c) is a second accept loop for a cost that S3 removes anyway.
- **DEC-207-5 — Back-pressure.** (a) bounded inbox (memory) + proxy
  `max_queue` → `503` + `Retry-After` (latency), default off; (b) park only
  (bounded channel semantics, no 503); (c) 503 only. **RULED (a)** (user, 2026-10-13).
- **DEC-207-6 — Timeouts / client gone.** (a) S1: no ask timeout; the Domain
  deadline bounds; a dead resource FAULTS the asker (contained per
  connection, the faulting-Handler posture); S3: `ask(…, timeout=) -> Resp !
  <error>` with a named error struct (name fixed at S3 in naming.md), proxy →
  504/503; (b) fallible `ask` from S1. **RULED (a)** (user, 2026-10-13) — S1 stays small and
  nothing is painted out of (b).
- **DEC-207-7 — Supervision and state loss.** (a) velo-level
  `supervise_resource` (re-copy the template under `isolate=True`; queue
  survives; give-up `close`s the inbox); (b) expose the C `velo_supervisor_t`
  to the language; (c) hand state over across restarts (snapshot/restore).
  **RULED (a)** (user, 2026-10-13); (c) is #20's task-serialization vision.
- **DEC-207-8 — Verbs the resource sees.** (a) the resource receives the
  method UNCHANGED, `HEAD` included (the body strip is `_handle_conn`'s, as
  for `Router` today), and answers 405 itself; (b) the proxy rewrites `HEAD`
  → `GET` and synthesizes 405/`Allow` from a declared verb set. **RULED
  (a)** (user, 2026-10-13) for S2; (b) belongs with DEC-207-1 (c)'s sugar.
- **DEC-207-9 — Bodies, incl. `bytes` (#363).** (a) a resource message is the
  whole `Request` value; whatever body shape #363 lands crosses by the
  existing STRING/struct cells; no resource-specific rule; (b) a slimmer
  resource-specific message struct. **RULED (a)** (user, 2026-10-13).
- **DEC-207-10 — `Router.handle` as a recursive sync-call-to-async.** (a)
  lift #178's cycle fence natively; (b) `spawn` + `await` per routed request;
  (c) a `serve_router` entry point; (d) no `Router.mounts` in 0.1.1.
  **RULED (a)** (user, 2026-10-13) and BUILT in S2 — the fence was the whole
  residue for the plain cycle (every recursive shape emitted and agreed with
  the VM with it deleted); the protocol composite additionally needed the
  receiver proof's method arm (header).
- **DEC-207-11 — Receiver mutability is part of protocol satisfaction**
  (the S2 slice's; for the user to ratify). (a) `mut self` ≠ `self`, both
  directions (`typecheck.c` struct_satisfies_protocol, mirrored by
  `codegen_struct.c` struct_provides_slot); (b) variance (`self` satisfies a
  `mut self` slot, not the reverse); (c) ignore it (the pre-S2 rule).
  **TAKEN (a)**: under (c) every `Resource` was a structural `Handler`
  (same name, same types) — a stateful struct served stateless by accident
  and the Router fan-out carrying a satisfier whose `mut self` the receiver
  proof must refuse; under (b) every `Handler` (Router included) is a
  `Resource`, so `serve_resource`'s own dispatch becomes a hidden spawn per
  call for an arm never taken. (a) is "the one line of difference is `mut
  self`" made literal. PRECISELY WHAT IT RULES: the DECLARED receiver
  spelling is part of the slot's signature — nothing more. A `self` method
  may still mutate through a container field (`self.seen.append(...)`, the
  rewritten #467 copy pin) or by calling a `mut self` helper through
  `self` (pre-existing checker behaviour, unchanged); read-only behaviour
  of a receiver is guaranteed only by the C backend's receiver proof, not
  by `self`. The corpus had ONE mismatched satisfier (that #467 pin's
  `mut self` Handler, rewritten to keep its per-connection state in a list
  through a plain `self`, expected value unchanged) and the heuristic
  sweep found no other.
- **DEC-207-12 — The plain-dispatch fence reads the thunk's own set** (the
  S2 slice's). `protocol_decl_dispatch_ok` used the name-only superset
  (`struct_satisfies_protocol`, "declines more, never less"); with
  `Router.handle` parking, every protocol with a slot NAMED `handle`
  (`Resource`) lost its sync dispatch in any program that also had a
  Router. The thunk's arms are struct_provides_slot's members, so a struct
  outside that set has no symbol in the thunk to be missing: the fence now
  reads that set. No admitted program is affected (the superset only ever
  added declines).

## 9. Naming (docs/lang/naming.md, entered as R82 at S1; R81 is #363's)

`Resource` — R2 CapWords protocol, `Handler`'s sibling. `ask`, `reply` — R11
free-function concurrency family beside `send`/`recv`. `Chan[Req, Resp]` — R2
container spelling, two parameters like `Dict[K, V]`. `mount`,
`serve_resource`, `supervise_resource`, `path_tail`, `path_params` — R3
snake_case verbs/nouns mirroring `route`/`serve`/`serve_ready`. `max_queue`,
`timeout` — R6 lowercase kwargs (`timeout` reuses R52's spelling). `_Proxy`,
`_mount_matches` — module-private, naming.md #27; `_Proxy.forward` — R3 verb
(deliberately not `handle`, §3.3 as built).
