<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Contained-fault Domains — design round (gitea #134)

**DESIGN ROUND (2026-09-18, Fable). DEC-CF-1 … DEC-CF-6 below carry this
round's recommendation. STATUS: all six SHIPPED as recommended (DEC-CF-4 refined by #590) (CF-S1
`9105e47a`, CF-S2 `0abd87f9`, CF-S3 `faf093f7`; see "AS LANDED").** Ruled already on the issue
(user, 2026-09-12): containment is a DOMAIN-LEVEL flag, not a per-spawn
marker — the owner of the scope decides; it maps onto the supervisor
primitives in core; `http.serve` turns it on by default so gap G10 closes
without touching handler code. This document is the census and the design
under that ruling.

## 1. The problem (pinned, current behaviour)

Under the fault-propagation semantics ruled on 2026-09-06
(`docs/fault-propagation-design.md`, DEC-FP-1/3/4), a spawned child's FAULT —
an index out of range, a zero divisor, an ordinary handler bug — cancels its
siblings and re-raises in the task that opened the `with Domain()`. For
`http.serve` that is: ONE buggy request handler cancels every other in-flight
connection, then kills `serve`, then whoever spawned `serve`. The case
`native_http_serve_handler_fault_cancels_all` (tests/lang_cases/codegen/)
pinned exactly this, on both backends, as gap G10 of the HTTP epic — correct
per the ruling, but the wrong availability posture for a server behind
nginx, where a crashed worker is a 502 for ONE client, never an outage. (AS
LANDED, CF-S3: `serve` now opens `Domain(isolate=True)`, so this is history,
not current behaviour — the case above was flipped to
`native_http_serve_handler_fault_is_contained`, see the AS LANDED section
below.)

## 2. Census — the mechanism today (file:line)

The whole propagation lives in ONE runtime path plus ONE observation site per
backend, which is what makes containment small:

- **The child reports.** A faulted child's `run_fn` returns
  `VELO_TASK_STATUS_FAILURE` (DEC-FP-2(i)); the scheduler's terminal switch
  (`src/velo/core/scheduler.c:1395-1401`) prints ONE `VELO_CRITICAL` line
  ("Exception caught in task type %u! Error %d: %s") and calls
  `velo_task_notify_owner(task, false)` — the FAIL completion.
- **The owner credits it.** `velo_nursery_credit` (`src/velo/core/nursery.c`,
  ~640-662): `if (!ok && !nursery->failed) { nursery->failed = true;
  velo_nursery_cancel(nursery); }` — the latch AND the sibling cancel, in one
  place, in shared runtime C that BOTH backends call.
- **The owner observes the latch at its join.** VM: the `DOMAIN_JOIN` arm
  (`src/velo/lang/vm.c:~6344-6370`) snapshots `velo_nursery_failed` before
  `vm_scope_pop` and raises `"a spawned task failed"`. Native: the drain
  emitter (`src/velo/lang/codegen_async.c:~7102-7118`) emits the same
  snapshot (`velo__failed_s<N>`) and the fault bail after the fini.
- **`http.serve`** (`src/velo/lang/stdlib/http.velo:1094-1098`): one
  `with Domain() as d:` around a `while` accept loop, `spawn _handle_conn(c,
  h) inside d` per connection with the socket MOVED (#110). `_handle_conn`
  closes `c` on every path it CONTROLS; a fault is not one of them — there the
  child's own teardown closes it: the per-task socket pool is freed at the
  task's end on both backends (`codegen_async.c:9143`
  `velo_lang_socket_pool_free(&velo__t->velo__sockets)`; `vm.c:1958`), so a
  moved socket is closed exactly once by whoever owns the pool when the task
  ends — faulting included.
- **The Domain header** (`src/velo/lang/parser.c:~3153-3170`): `Domain(` then
  an OPTIONAL expression (the scope deadline, a duration) then `)`. No keyword
  form exists yet. A Domain name is a compile-time scope label, not a value
  (`docs/lang/naming.md` R15) — there is nothing to call `.faults` on.
- **Supervision** (at the time the C `velo_supervisor_t`, since replaced by
  the velo `supervise` stdlib, `docs/supervision.md`): a
  separate messaging TASK holding child SPECS (a factory + a restart policy:
  `PERMANENT` / `TRANSIENT` / `TEMPORARY`) and a strategy
  (`ONE_FOR_ONE` / `ONE_FOR_ALL` / `REST_FOR_ONE`), with restart-intensity
  escalation. It watches children through the SAME `report_to` completion
  mechanism the nursery uses; it differs only in the RESPONSE to an exit.

## 3. The design

**Containment is a nursery MODE, set by the scope's owner, honoured in the
one crediting site.** A `velo_nursery_t` gains one field, `bool isolate`
(default false; set right after `velo_nursery_init` by the backend that opened
the scope), plus a counter `uint32_t contained_faults`. In
`velo_nursery_credit`:

```c
if (!ok) {
    if (nursery->isolate) {
        nursery->contained_faults++;        /* observed, never latched */
    } else if (!nursery->failed) {
        nursery->failed = true;
        velo_nursery_cancel(nursery);       /* today's canonical path */
    }
}
```

Everything else is unchanged by construction:

- **Siblings** are untouched (no cancel is issued).
- **The owner's loop continues**: `failed` never latches, so the join's
  snapshot is false on both backends and no fault is raised; the accept loop
  keeps accepting.
- **Resources** are reclaimed by the child's own teardown exactly as for any
  faulted child today — arena, region, futures, and the socket pool (the moved
  socket closed once). Containment adds no cleanup; it only stops the SCOPE
  from reacting. This is verified by a pin, not assumed (§5).
- **The fault is logged** by the line the runtime already prints for every
  faulted task (`scheduler.c:1396`, code + error frame). A contained scope
  adds no second line: one fault, one line. The per-scope counter is the
  observable for tooling (`ps`/`proc` — a follow-up, see §7).
- **An awaited child** in an isolated scope that faults still raises
  `"awaited task failed"` at the `await` (DEC-CF-2): the awaiter asked for a
  value that does not exist, and a non-fallible parent has no other way to
  hear it. Containment governs the IMPLICIT observation (the drain) and the
  sibling reaction, never an explicit one. `http.serve` never awaits a
  handler, so nothing changes there.
- **Nesting**: containment is a property of the scope that CATCHES. A
  contained child that itself opens a non-isolated Domain whose grandchild
  faults: the grandchild's fault propagates to the child (its scope is not
  isolated), the child faults, and THAT fault is contained at the outer
  isolated scope. An isolated Domain inside a plain outer one: the isolated
  owner never faults from its children, so nothing propagates outward. Both
  fall out of the one-site rule; both are pinned.
- **Cancellation and deadlines** are untouched: `d.cancel()` and a deadline
  expiry cancel an isolated scope's children exactly as before (cancelled
  children report DONE, DEC-FP-9(a)); an isolated scope never has a latched
  fault, so DEC-FP-9(b) has nothing to decide.
- **Escape edges** (DEC-FP-7, "fault wins on `return`/`break`"): for an
  isolated scope there is no scope fault to win, so a `return` past it returns
  its value. The escape-join itself (every exit edge joins) is unchanged. The
  native fault-site latch (#68, `velo__fault_site`) records only the owner's
  OWN faults and is not reached by a contained child's — no interaction.
- **Owner-faults-first with live children**: unchanged (cleanup joins, no
  re-raise), isolated or not.
- **`parallel for`** (an implicit Domain, §2.8 of the FP doc): no isolate
  form in v1 — a faulting iteration aborts the builder, as today.

**Both backends by construction.** The VM sets the bit when it pushes the
scope (`vm_scope_push` from the `DOMAIN_ENTER` op, which gains an operand
bit or a sibling opcode); native emits `velo__t->velo__nursery[<slot>].isolate
= true;` right after the `velo_nursery_init` it already emits. The crediting
logic is one copy of runtime C both call, so the two backends cannot disagree
about what a contained fault does; the parity pins prove the SURFACE agrees
(stdout, exit status, the CRITICAL line count on stderr).

**Why not a real supervisor task** (the C `velo_supervisor_t` of the time, since deleted). The ruling says containment "maps onto
the supervisor primitives"; the honest mapping is: an isolated Domain IS a
scope whose children carry the supervisor's `VELO_RESTART_TEMPORARY` policy —
an exit is noted, siblings are left alone, nothing restarts. Building it BY
INSTANTIATING `velo_supervisor_t` would replace the Domain's embedded nursery
(a field of the owner's task struct natively; a VM scope) with a separate
messaging task plus a FACTORY per spawn — machinery that exists to RE-CREATE
a child, which a one-shot `spawn f(c, h)` has no use for. The nursery-mode
bit is the `TEMPORARY` policy expressed where the Domain already lives, at
the cost of one branch. The supervisor's other policies (`PERMANENT`,
`TRANSIENT` restarts with intensity limits) are the natural future extension
of the same header slot (`Domain(restart=...)`, needing a language-level
factory = the spawn expression re-evaluated), recorded in §7, not built.

## 4. Decisions — DEC-CF-*

- **DEC-CF-1 — Spelling: a keyword argument in the Domain header,
  `with Domain(isolate=True) as d:` / `with Domain(50ms, isolate=True) as
  d:`.** RECOMMENDED. The ruling named the `isolate=True` class; the header
  already takes a positional duration, so a trailing `name=value` reads as
  the call syntax the language has everywhere else, and `isolate` is a
  contextual word recognised only inside `Domain(...)` (naming.md's
  soft-keyword row: lowercase, single word, no lexer row — the `priority`
  clause precedent). Alternatives: a trailing clause `with Domain() as d
  isolate:` (a second contextual position, less discoverable); a bare
  `Domain(isolate)` (reads as a value); an enum `Domain(faults=Faults.
  CONTAIN)` (more surface than one boolean needs today, but the shape
  restart policies would want — revisit if `restart=` lands). Name
  alternatives for the word itself: `contain` (the issue's own verb),
  `supervised`. `isolate` wins on the Erlang reading ("crash in isolation")
  and on the ruling's wording.
- **DEC-CF-2 — The flag is a LITERAL (`True`/`False`), checked, not a
  runtime value.** RECOMMENDED. The containment posture of a scope is a
  property of the code; a runtime bool would put a branch on the crediting
  path for no use case, and a literal keeps the header a declaration. The
  checker rejects a non-literal with a positioned diagnostic.
- **DEC-CF-3 — An explicit `await` of a contained child that faulted still
  raises in the awaiter.** RECOMMENDED (§3). A `select` case arm over that
  child's future is the same explicit observation and raises the same way
  (measured in the CF-S2 review: both backends, `"awaited task failed"`).
  Alternative: make the await return … nothing — there is no value and the
  parent may be non-fallible; silently continuing would hide a fault the
  program asked to observe.
  The opt-in to a value is the fault view (gitea #1318): `await h !
  TaskFault` (or `case r = await h ! TaskFault:`) yields the child's result
  with the prelude's `TaskFault` in its error set instead of raising; a plain
  `await` keeps this rule.
- **DEC-CF-4 — Logging: the runtime's existing terminal line is the log; no
  second line; a per-scope `contained_faults` counter is the tooling
  observable.** RECOMMENDED. Alternative: an additional `VELO_WARNING` at
  the credit ("contained: child faulted, N so far") — two lines per fault is
  noise on a busy server; the counter gives the number without the noise.
  Where the counter is READ (a `ps`/`proc` column, the debugger) is #162/#98
  territory, filed as residue.
  **Refined by gitea #590:** the scheduler's terminal line is a DEBUG line
  for a language fault (the language layer reports a joined or awaited fault
  itself). A fault CONTAINED by an isolated scope has no other report, so the
  nursery's credit logs one WARNING for it (`contained child fault: <child>
  (spawned at line N): <why>`, the text #586 builds), visible at the default
  level, from a native executable too (its driver opens the same stderr log
  stream at the warning level, #1656). A failure that is not a language
  fault stays CRITICAL.
- **DEC-CF-5 — `http.serve` isolates by default, unconditionally (no
  opt-out parameter).** RECOMMENDED. A server that aborts every connection
  on one handler bug is never the wanted posture; a caller who wants
  abort-all writes an accept loop with a plain Domain (five lines, the
  classifier dream's own shape). Alternative: `serve(..., isolate=True)` as a
  parameter — a knob nobody would turn off. The faulting connection's peer
  sees the connection CLOSE without a response (the child's teardown closes
  the moved socket; a fault is uncatchable so no 500 can be written — the
  same thing a crashed worker behind nginx looks like, a 502 at the proxy).
  Documented in docs/http-module-notes.md as the contract.
- **DEC-CF-6 — The classifier's hand-written accept loop (docs/
  classifier-app-design.md §1.5 listing + `examples/classifier_serve.velo`)
  ALSO opens `Domain(isolate=True)`, listing and example updated together
  (the byte-for-byte gate `classifier_examples_match_listings` stays).**
  RECOMMENDED: the dream is a server; the dream should not die on one bad
  request. Alternative: leave the dream on the plain Domain as a document of
  the abort-all semantics — but then the shipped classifier server has the
  outage posture the issue exists to remove.

## 5. Slice ladder (both backends in lockstep, each slice reviewed)

1. **CF-S1 — runtime.** `isolate` + `contained_faults` on `velo_nursery_t`,
   the one-branch change in `velo_nursery_credit`, a setter
   (`velo_nursery_set_isolate`) so no backend pokes the field, doxygen
   naming every reader. C unit pins (tests/unit/test_nursery*.c): a faulting
   child under isolate → no latch, no sibling cancel, counter = 1, the join
   completes with all siblings' results; the same scope with isolate off →
   today's pin unchanged; teeth by neutering the branch.
2. **CF-S2 — language.** Parser: the keyword argument in the Domain header
   (DEC-CF-1/2), checker diagnostic for a non-literal; VM: the scope-push
   flag; native: the emitted setter after `velo_nursery_init`; naming.md
   R-entry. Parity pins (`assert_codegen_value`, absolute): (a) contained
   fault, two siblings finish, owner continues and returns their sum; (b)
   the faulted child's CRITICAL line appears exactly once on stderr (the
   VM-fails helper family compares stderr); (c) awaited contained child
   raises (DEC-CF-3); (d) nesting both ways; (e) `d.cancel()` / deadline on an
   isolated scope unchanged; (f) a MOVED SOCKET is closed once: a loopback
   case whose handler faults after `accept` — the client observes EOF, and a
   second connection is served (the listener and the loop survive); ASan on
   every new case (a gate widening); (g) `--why-not-native` names any shape
   still declined.
3. **CF-S3 — consumers.** `http.serve` → `Domain(isolate=True)`, G10's pin
   `native_http_serve_handler_fault_cancels_all` flipped to
   `..._is_contained` (the other connections get their responses; the
   faulting one closes); the classifier listing + example (DEC-CF-6);
   README's Domain section; http-server-design.md's G10 row closed with the
   landed hash.

## 6. Naming

One new contextual word, `isolate`, inside `Domain(...)` only — an R-entry
(next free R-number; `tools/check_naming_rules.sh` gates uniqueness). Runtime
C names: `velo_nursery_set_isolate`, the `isolate` and `contained_faults`
fields, following `velo_nursery_failed`'s spelling. No new type, no new
builtin.

## AS LANDED (CF-S1/S2, 9105e47a / 0abd87f9)

CF-S1 (`409c7d0c`) landed exactly §3's one-branch change: `velo_nursery_t`
gained `isolate` and `contained_faults`, set only through
`velo_nursery_set_isolate` (include/velo/nursery.h, src/velo/core/nursery.c).
C unit pins: `tests/integration/test_nursery_isolate.c`.

CF-S2 (this commit) landed the language surface, both backends:

- **Grammar**: `with Domain([dur][, isolate=<expr>]) as d:` — a bare
  `Domain(isolate=<expr>)` (no deadline) or a trailing `, isolate=<expr>`
  after the deadline (`src/velo/lang/parser.c`'s `parse_with`). The AST slot
  is `VELO_AST_WITH`'s previously-unused `c` (the raw expression, so a
  non-literal still PARSES) and `flag` (the checked literal's value, the
  field both backends read) — see `include/velo/lang/ast.h`'s doc comment.
- **Checker**: `typecheck.c`'s `VELO_AST_WITH` arm requires `c`, when
  present, to be a `VELO_AST_BOOL` node; a non-literal is
  `"Domain's 'isolate' takes a literal True or False"`, positioned at the
  expression (DEC-CF-2).
- **VM**: `VELO_OP_DOMAIN_OPEN`'s `arg` gained a second, independent bit
  (`VELO_DOMAIN_ISOLATE_BIT`, `include/velo/lang/bytecode.h`) alongside the
  existing has-deadline bit — the same idiom `VELO_SPAWN_ARG` already uses.
  `vm.c`'s `DOMAIN_OPEN` handler calls `velo_nursery_set_isolate` right
  after `velo_nursery_init` succeeds.
- **Native**: `codegen_async_domain.c`'s `emit_async_domain_block` emits
  `velo_nursery_set_isolate(&velo__t->velo__nursery[<slot>], true);` right
  after the emitted `velo_nursery_init` call, guarded on the WITH node's
  `flag`. No gate arm changed — `native_domain_ok` never reads `flag`, so
  every isolated form lowers exactly as its non-isolated twin does
  (confirmed: `--why-not-native` is clean over every new case).
- **Pins**: `tests/lang_cases/codegen/`'s
  `native_contained_fault_siblings_complete` (a), `..._awaited_raises` (c),
  `..._nested_plain_inner` / `..._nested_isolated_inner` (d, both nesting
  directions), `native_domain_cancel_isolated` /
  `native_domain_deadline_cancels_isolated` (e), and
  `native_contained_fault_socket_closed_once` (f, a loopback case, port
  19112) — registered in `tests/unit/test_lang_codegen_*.c`, ASan-clean on
  every one. `tests/lang_cases/typecheck.velo`'s `with_isolate_non_literal`
  (h) pins the diagnostic. `docs/lang/naming.md` R50.
- **A gate gap found along the way, unrelated to `isolate` itself**: a
  `match` directly over a call expression returning a fallible/parking
  result (`match sock_read(c, 256):`) declines natively
  (`codegen_gate.c:5883`'s scrutinee-expression check) — the existing
  `native_socket_move_accept_loop` case never exercised this shape because
  its own `client` never matches `sock_read`'s result directly. Pin (f)
  binds the call to a LET first (`reply = sock_read(c, 256); match reply:
  ...`), which lowers cleanly; the underlying gate gap is real but out of
  this slice's scope (filed as residue below, not fixed here).

## AS LANDED (CF-S3, faf093f7)

CF-S3 (`0941c01c`) landed exactly §5's consumers slice:

- **`http.serve`**: its one `with Domain() as d:` is now
  `with Domain(isolate=True) as d:` (DEC-CF-5), unconditional, no
  opt-out parameter. The module docstring's S5 section and G10 paragraph,
  `serve`'s own docstring, and `Handler`/`_handle_conn`'s docstrings all
  now state the contract in place of the old abort-all one: a handler's
  fault is logged once by the runtime's terminal line, its own task's
  teardown reclaims its resources (the moved socket closed once), every
  OTHER connection is unaffected, and the accept loop keeps running to
  `max_conns`; the faulting connection's own peer sees the connection
  CLOSE with no response (a fault is uncatchable, so no 500 can be
  written — the same thing a crashed worker behind nginx looks like, a
  502 at the proxy). A handler that wants to answer with a 500 uses
  fallible calls and `response_error`, same as any other checked error.
- **G10's pin flipped**: `native_http_serve_handler_fault_cancels_all`
  (tests/lang_cases/codegen/) is now
  `native_http_serve_handler_fault_is_contained` — same fault shape (an
  index-out-of-range bug in a `Handler`), but now the OTHER connections
  get real 200 responses, `serve` returns the full accepted count (3),
  and `main` returns an absolute value (3011) instead of faulting.
  Measured, not assumed, before the case was written
  (`tools/parity.sh` against a throwaway probe): the faulting
  connection's peer observes its `sock_read` return SUCCESSFULLY with an
  EMPTY string (a clean EOF is success, per `velo_cg_sock_read_raw`'s and
  the VM's `VELO_OP_SOCK_READ` arm's own doc comments/code) — identical on
  both backends, byte for byte, so the pin asserts that one outcome, no
  `IoError`-or-empty either/or. Registered in
  `tests/unit/test_lang_codegen_*.c`; ASan-clean
  (`tools/parity-asan.sh`).
- **DEC-CF-6**: `docs/classifier-app-design.md` §1.5's listing and
  `examples/classifier_serve.velo` both open
  `with Domain(isolate=True) as d:` in their hand-written accept loop,
  updated together so `classifier_examples_match_listings` (byte-for-byte)
  stays green.
- **Docs**: `docs/http-server-design.md`'s G10 row closed AS LANDED with
  this hash and its S5 paragraph updated; `docs/lang/README.md`'s http
  section now mentions containment; `examples/http_hello.velo`'s header
  is unaffected (it describes `serve`'s normal path, not the fault one).

**REVIEW BLOCKER, FIXED IN A FOLLOW-UP COMMIT (this commit): the VM never
moved a spawned child's `Socket` ARGUMENT into the child's own pool.**
`0941c01c`'s own containment fix was correct at the ONE site it touched
(`serve`'s Domain), but it exposed a PRE-EXISTING, independent gap one
layer down that a plain (non-isolated) Domain's own cancel-and-abort
posture had always masked: native's `emit_native_spawn_arg`
(`codegen_async_spawn.c`) has always moved a `CT_SOCKET`/`CT_FILE` spawn
argument's pool-array slot into the CHILD's own embedded pool
(`velo_lang_socket_pool_move`, gitea #110), but the VM's `VELO_OP_SPAWN`
never had an equivalent — the handle stayed in the PARENT's
`vm.socket_pool` regardless, so only the PARENT's own eventual
`vm_state_fini` ever closed it. Before containment this was invisible: a
faulting child cancelled the whole scope and its owner soon after, which
happened to free the parent's pool quickly enough that nothing ever
waited long. Containment removes that quick death — `serve`'s accept
loop now runs INDEFINITELY past a contained fault — so the SAME
pre-existing gap now means a crashed connection's peer hangs in
`sock_read` for the server's entire remaining lifetime on the VM alone,
never on native. Fixed by giving `VELO_OP_SPAWN` (`src/velo/lang/vm.c`)
the VM twin of native's move: for a Socket-typed spawn argument, it now
calls the SAME `velo_lang_socket_pool_move` (one helper, both backends)
to move the handle from the parent's `vm.socket_pool` into the child's,
right beside the existing by-reference deep-copy loop, with a
debug-only assertion (`vm_debug_socket_pool_contains`) that the parent's
pool no longer holds it afterward. Two new pins (both backends,
ASan-clean): `native_socket_spawn_move_closes_at_child_exit` (a
NON-fault, `http`-free pin of the ownership model itself — a spawned
child that returns without closing its moved socket must have the fd
close at ITS OWN exit, proven by a channel-ordered race against the
parent's own long `sleep`) and
`native_http_serve_handler_fault_closes_promptly` (the pin
`native_http_serve_handler_fault_is_contained` could not be: its own
`max_conns=3` had every connection already in flight before any
`await`, so `serve`'s accept loop could — and, on the pre-fix VM, did —
reach its cap and start unwinding before the assertion ever ran, freeing
the leak "in time" by accident; this case orders the awaits so the
crashed connection's result is checked BEFORE the second connection is
even attempted, so `serve` is provably still parked mid-loop when it
matters). Teeth, both MEASURED via `tools/teeth_run.sh` reverting only
`src/velo/lang/vm.c` to the commit before this fix: the ownership pin's
own value flips 101 -> 1 (a clean divergence — VM disagrees with
native), and the prompt-close pin HANGS past its wall clock entirely (a
cage kill, not a wrong value) rather than passing.

## 7. Residue (recorded, not built)

- A `match` scrutinee that is directly a fallible/parking CALL (e.g.
  `match sock_read(c, 256):`) declines native lowering
  (`codegen_gate.c:5883`); binding the call to a LET first works around it.
  Found by CF-S2's loopback pin, not this epic's own concern — worth a
  native-slice look some day (`docs/contained-fault-design.md`'s own
  landing note above has the repro).
- Reading `contained_faults`: a `ps`/`proc` column and a debugger readout
  (#162, #98).
- Restart policies now exist as the `supervise` stdlib
  (docs/supervision.md); `Domain(restart=...)` would be an in-scope
  alternative and needs a language-level factory (the spawn expression
  re-evaluated per restart).
- A `parallel for` isolate form.
- A 500 response for the faulting connection would need a catchable fault,
  which the error model deliberately does not have; the proxy's 502 is the
  contract.
