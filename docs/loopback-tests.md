<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Loopback test cases: the port + ready-signal rule (gitea #137)

A "loopback" case is any `.velo` program (a `tests/lang_cases/{codegen,vm}.velo`
`@case`, or a whole `examples/*.velo` file) that spawns a server task and a
client task into the same `Domain()` and has them talk over a real TCP or
AF_UNIX `Socket` — `raw_socket_*`, `native_http_serve_*`, `native_http_*
_loopback`, `tls_*`, `classifier_serve_round_trip`, `native_socket_move_*`,
`native_accept_loop_in_match_arm`, `native_contained_fault_socket_closed_once`
(gitea #134), and the socket examples (`tcp_echo.velo`,
`http_hello.velo`, `tls_echo.velo`, `raw_socket.velo`,
`socket_write_after_close.velo`, `echo_server.velo`, `socket_accept_if.velo`,
`socket_owner_child.velo`).

## The bug this closes

Every one of these programs binds a **fixed port literal** (or an AF_UNIX path)
chosen at write time, and the client's own "wait for the server" mechanism used
to be a single `time.sleep(<n>ms)` immediately before its one `connect()` attempt.
Both are structural races:

- **H1 — port collision.** Two DIFFERENT cases sharing the same literal port
  collide when they run at the same time: two ctest workers under `-j16`, two
  codegen suites racing in two clones on one box, or the `-j16`+concurrent-tidy
  load `tools/verify.sh` itself produces. The census for #137 found this LIVE:
  `tls_match_subject_round_trip` and `tls_write_direction_park` both bound
  18787; `classifier_serve_round_trip` and `tls_http_plaintext_client_gets_
  value` both bound 18791. `tls_write_direction_park`'s own sighting in the
  issue (`Expected 4194304 Was 0`) is fully explained by this: under load, its
  client could connect into `tls_match_subject_round_trip`'s server instead of
  its own, which speaks a completely different protocol. REPRODUCED directly:
  running the two original (colliding, both @ 18787) programs concurrently, 10
  trials, gave exactly one failure EVERY trial (never both, never neither —
  whichever program's `listen()` lost the race got EADDRINUSE, or whichever
  program's own accept() ate the other's connection); after renumbering one of
  the pair, the same 10-trial run is 10/10 clean on both sides.
- **H2 — the sleep-then-connect race.** A one-shot `time.sleep(<n>ms)` in front of a
  single `connect()` attempt is a GUESS at how long the peer server's own
  `listen()` takes to complete under the CURRENT load. Under enough concurrent
  load the guess is sometimes wrong — the client's `connect()` gets refused
  (nothing is listening yet) and, since there was never going to be a second
  attempt, the case answers with a wrong value instead of the right one after a
  short delay.

`tools/check_loopback_ports.sh` (ctest case `loopback_ports_unique`) closes H1
mechanically: every fixed port literal a loopback case binds must be unique
across the WHOLE corpus (`tests/lang_cases/{codegen,vm}.velo` and every
`examples/*.velo`), checked by grep/awk, no compiler needed. It fails loudly on
a duplicate, naming both cases; see the script's own header for exactly what it
does and does not catch (an AF_UNIX path collision is a different class, and
every path-based case here already runs from a fresh per-process temp cwd, so
it is out of this gate's scope).

## THE FIX FOR H2: a `Chan[int]` ready signal — no sleep, no retry

**This is THE canonical shape for a new loopback case.** The server does its
`listen(0)` — an EPHEMERAL port, gitea #240 — then `send`s the BOUND port
(`sock_port(s)`) once the listener is actually bound; the client `recv`s
that port before its one `connect()` — so the client's connect can only
ever run after the server's listen has already succeeded, deterministically,
no guessed duration, no bounded-attempts fallback, and no port literal
anywhere for two suites to collide on:

```
task server(ready: Chan[int]) -> int ! IoError:
    s: Socket = listen(0) !
    send(ready, sock_port(s))   # the BOUND port, the instant listen() returns
    c: Socket = accept(s)!
    ...

task client(ready: Chan[int]) -> int ! IoError:
    rdy: int = recv(ready)      # parks until the server's send arrives
    c: Socket = connect("127.0.0.1", rdy) !
    ...

task main() -> int:
    ready: Chan[int] = Chan()
    with Domain() as d:
        srv = spawn server(ready) inside d
        cli = spawn client(ready) inside d
        ...
```

**A failed `listen` must still signal** (gitea #501): `listen(0) !` returns
before the `send`, and the client is stranded in `recv` — the run then ends
in the runtime's deadlock report with the real cause (say, a loopback-port
shortage under load) nowhere in sight. A server whose clients matter sends a
sentinel first — `match listen(0): case IoError(ep, code): send(ready, -1)`
then `fail IoError(ep, code)` — and the client checks for a negative port
(`examples/tls_echo.velo`'s `listen_ready`).

With `http.serve_ready(0, h, ready, …)` as the server the same holds —
it sends `sock_port(listener)` itself, and -1 when the listen fails.
**The multi-client form** the
converted corpus uses: `main` `recv`s the port ONCE right after spawning
the server and hands `rdy` to each client it then spawns
(`spawn client_a(rdy)`, `spawn client_b(rdy)`), since `serve_ready` sends
exactly once; the FIFO N-send rule below applies to a raw server that
must wake N clients that `recv` for themselves.

`Chan[T]` already crosses a `spawn` boundary by reference natively (it is a
task-to-task conduit by design — `examples/channels.velo`), so this shape
lowers on both backends with no gate work. **Two mechanical details, each
found by probing one case before converting the rest (per CLAUDE.md's
"lift the fence in a throwaway copy first" playbook) and both now load-bearing
in every converted case:**

- **`recv(ready)` must be BOUND, never a bare statement.** `rdy: int =
  recv(ready)` lowers; a bare `recv(ready)` (its value discarded) declines
  natively (`this statement does not lower natively`, codegen_gate.c) — the
  same class of rule that requires an `await` bind to be annotated. The bound
  local (`rdy`, unused otherwise) is the idiom every case below uses.
- **A channel is a FIFO, not a broadcast.** A server with N clients must
  `send(ready, 1)` N TIMES (once per client) right after `listen()` succeeds,
  before doing anything else — `native_socket_move_accept_loop` (3 clients,
  sends 3 times), `native_socket_move_child_outlives_parent_statement` (2
  clients, 2 sends) and `native_accept_loop_in_match_arm` (2 clients, 2 sends)
  are the worked examples. Two INDEPENDENT server/client pairs in one program
  (`tls_parks_two_pairs`) use two SEPARATE channels, one per pair — sharing
  one channel between unrelated pairs would let either client consume the
  wrong pair's readiness signal.

**A case with a deliberate mid-protocol `sleep`** (a real timing window the
case is pinning the behaviour of, not a readiness guess) keeps that sleep
untouched — only the ORIGINAL connect-guarding sleep becomes a channel recv.
`tls_write_direction_park` and `tls_http_write_backpressure_loop` are the two
examples: each has a deliberate `time.sleep(300ms)` deep inside the client, after
the connection and handshake, forcing real OS-level TCP backpressure to
form — that is the property the case exists to prove, it cannot be replaced
by a channel or a barrier without losing what the test verifies, and it stays
a fixed, documented, load-bearing wait, not a readiness guess.

### What did NOT convert, and exactly why

**Four cases whose "server" is the stdlib `http.serve()` call itself**
(`native_http_serve_dispatch_200_404`, `native_http_serve_malformed_400`,
`native_http_serve_oversize_431` (renamed from `_oversize_413`, gitea #308
-- an oversize header block now answers 431, not 413), `native_http_serve_
max_conns_closes_listener`) used to have no test-owned hook between
`listen()` and
`accept()` — `serve()`'s own body calls `listen()` internally
(`src/velo/lang/stdlib/http.velo`), so a case spawning `serve(port, h,
max_conns)` directly could not insert a `send(ready, 1)` without changing
`serve()`'s own signature, a real stdlib API change that was out of scope
for the flake fix at the time. **Converted for real as of gitea #241**,
which added that signature: `http.serve_ready(port, h, ready: Chan[int],
max_conns=0)` sends the bound port on `ready` the instant `listen()`
returns, before the first `accept()`, and all four cases now spawn
`serve_ready` and `recv` before connecting — no retry loop. `examples/
http_hello.velo` (the one example whose server is `http.serve()` directly,
same as these four) converted the same way — it is EXECUTED and output-
checked by the system suite (`lang_example_http_hello`,
`tests/system/run_tests.py`), so it was exactly the one program in the
ladder that kept the H2 race class live until #241 closed it. See
`docs/http-server-design.md`'s "Readiness (gitea #241) AS LANDED" note for
the full design, including why `serve` itself keeps its old signature
(the native codegen gate has no arity-preserving way to give `serve` an
optional channel parameter) and why the shared accept loop is reached by
`spawn`, never a plain sync call (`h`'s `Handler` protocol type has no
admission in the sync-call-to-async gate — a narrower compiler gap than
#242's, filed as gitea #248).

**Six PRE-EXISTING cases still carry the bounded connect-retry** — a
named, 10-attempt, 20ms-apart loop, not a bare sleep:

```
mut i: int = 0
mut r: int = 0
mut done: bool = False
while not done and i < 10:
    time.sleep(20ms)
    match connect(<args>):
        case IoError(ep, code):
            r = 0
        case c:
            <rest of the body, reporting its result through r>
            done = True
    i += 1
return r
```

(`native_http_serve_incomplete_no_hang`, `native_http_serve_handler_parks`,
`native_http_serve_handler_fault_cancels_all`'s `bad_client`/`good_client`
(since flipped to `native_http_serve_handler_fault_is_contained`, gitea
#134 CF-S3 — same retry-loop clients, `bad_client`/`good_client` still by
those names), `native_http_serve_handler_byref_field_admitted`,
`native_http_serve_handler_byref_field_writes_declines`) — all
`serve()`-based (not `serve_ready`), added when an earlier sighting of
this same race was fixed locally, and OUT OF SCOPE for gitea #241 (which
converted only the four cases named in its own issue text plus the one
example). Left untouched: proven, working, and not authored in this pass
either.

**One case, `classifier_serve_round_trip`, DECLINED when first converted
(gitea #137) and was reverted to its pre-#137 sleep-based form** (see "A
decline found, later fixed at the root" below) — **converted for real as
of gitea #242**, which closed the gap the decline named.

### A decline found, later fixed at the root (gitea #242)

`classifier_serve_round_trip`'s `server` is reached via `run_server`, a PLAIN
SYNC CALL (not `spawn`) — added by gitea #181 specifically to exercise that
call shape. At the time of gitea #137, adding a `ready: Chan[int]` parameter
to `server` and threading it through `run_server` declined natively:

```
decline: server@135: sync-call-to-async: a mutable by-ref argument (the VM
    shares the reference; a spawn deep-copies) (codegen.c:3061)
decline: run_server@179: the callee has no plain symbol (it lowers only as a
    state-machine run_fn) (codegen_gate.c:1923)
decline: run_server@179: this `match` scrutinee EXPRESSION does not lower
    natively (codegen_gate.c:5883)
decline: run_server@179: this statement does not lower natively
    (codegen_gate.c:6136)
decline: run_server@167: a body statement does not lower (codegen.c:9196)
decline: run_server@167: task does not lower (see the lines above)
    (codegen.c:15293)
```

A `Chan[int]` argument crosses a `spawn` boundary natively (that is its
purpose), but at the time NOT a plain sync call to an async callee — the gate
treated it as a "mutable by-ref argument" the VM would share directly and a
spawn would deep-copy, and a plain call had no admitted path for that. The
case was left in its PRE-#137 form (a `time.sleep(30ms)` guarding the client's
first `connect`, unchanged) rather than converted or worked around — the
compiler gap was the orchestrator's to file/queue, never a reason to route
around the gate in test code. It was filed as gitea #242, and closing it
(`chan_arg_shares_task_boundary`, `docs/channel-lifetime.md`'s "AS LANDED"
note) resolved the FIRST decline in the chain above; the rest were cascades
of it (`run_server`'s own body has no plain symbol / does not lower once its
one reachable statement — the `match` around `server(...)` — is unreachable
C). The case now carries the ready-signal shape like every other converted
case in this file: `server` `send`s once `listen()` succeeds, `client` `recv`s
before its one `connect()`, replacing the `time.sleep(30ms)` guess.

## Ephemeral ports: BUILT AND THE CORPUS CONVERTED (gitea #240) — the paragraph below is history

**Rule for new cases: prefer `listen(0)` + `sock_port`.** A fixed port collides
across clones running the ladder at once AND, since the Windows sockets landed
(gitea #129 S2), across a native run and a wine run of the same program
(`win_system_tests` shares the host's network with `system_tests`); the
unique-literal gate cannot see either (gitea #456).

`listen(0)` binds an ephemeral port on both backends, `sock_port(s)`
reads it back, and `http.serve_ready` sends the BOUND port on its ready
channel, so a loopback case is written as `listen(0)` / `serve_ready(0,
…)` with the client connecting to the port it `recv`s — no port choice to
keep unique at all (`native_sock_port_ephemeral`, and every converted
case below). Part 3 converted the corpus:
the 45 cases of the `port = <literal>` shape with a ready signal in
`tests/lang_cases/codegen/` (25 `serve_ready` cases now ask for port
0 and their clients connect to the `rdy` they receive; 20 raw-`listen`
cases now `listen(0)` and send `sock_port(s)` instead of a bare `1`).
Since gitea #456 NO case is on a literal port any more (the six plain-
`serve(` cases moved to `serve_ready(0, …)`; the `p = N`/`port_slow`/inline-
literal cases, `http_hello`, `tls_echo` and the bench programs became
ephemeral too; the S2 rows were converted by #129 S2).
`loopback_ports_unique` now FAILS on any fixed port literal outside its
ALLOWED list (today only the `listen(5000)` decoy, a user task shadowing the
builtin). What
follows is the pre-#240 census, kept for the record of WHY the gate was
the fix that shipped first.

### Ephemeral ports: probed, not built (pre-#240)

`listen(0)` — the conventional "let the OS pick a port" spelling — is
REJECTED before it ever reaches a bind() syscall: `nat_listen`
(`src/velo/lang/native.c`) validates `1 <= port <= 65535` and faults
(uncatchably — `runtime error: listen() port must be 1..65535`, not an
`IoError` value) for `0`. The same floor exists one layer down in
`velo_ipc_listen_tcp` (`src/velo/core/ipc.c`: `if (port <= 0 || port > 65535)
return -1;`), so the restriction is not merely a native-lowering gap — the
language does not support ephemeral TCP ports at all today. There is also no
port-read-back accessor anywhere in the surface (`git grep -i
'getsockname\|local_port\|bound_port\|sock_port'` under `src/velo/lang/` and
`src/velo/core/ipc.*` returns nothing). Building `listen(0)` support plus a
`sock_local_port(s: Socket) -> int`-shaped accessor on both backends would be
the structurally complete fix for H1 (no port choice to keep unique at all) —
left unbuilt in this pass per instruction; the port-uniqueness gate above is
the fix that shipped instead.

## Writing a new loopback case

1. **Prefer the `Chan[int]` ready-signal shape** above — no sleep, no retry,
   for any case whose server does its own `listen()`/`accept()` directly.
2. **Take no port at all** — `listen(0)` / `serve_ready(0, h, ready)` and
   connect to the port you `recv` (gitea #240; the server sends
   `sock_port(srv)`, and `serve_ready` already sends the bound port).
   `loopback_ports_unique` REFUSES a new fixed port literal in a case
   (gitea #456) unless its case-id is in the gate's ALLOWED list with a
   written reason; if the ephemeral shape declines natively, STOP per item 4.
   Use a fresh AF_UNIX path only for a Unix socket.
3. **If the server is `http.serve()`, spawn `serve_ready(0, …)` instead** and
   `recv` the bound port from its ready channel (plain `serve` has no hook
   between `listen()` and `accept()`) — never a bare `time.sleep(<n>ms)`
   immediately before a single `connect()` attempt.
4. **If a straightforward `Chan[int]` conversion declines natively, STOP —
   do not work around the gate.** Leave the case in its prior form (sleep or
   retry, whichever it already had) and report the exact decline text; the
   compiler gap gets filed/queued separately, never patched around inside a
   test case.
5. **Never remove an existing case's ready-signal or retry mechanism** to
   "simplify" it back to a one-shot sleep; that is exactly how this class of
   flake got into the tree the first time.

See `feedback_no_load_control` (this project's own working notes): a load
correlation is a hypothesis until a no-load control is run, and a race that
load merely exposes is the likelier cause — which is exactly what the census
here found: two real, fixable structural defects (H1 port collisions, H2 the
sleep-then-connect race), not a load-only phenomenon needing a "known flaky"
skip.
