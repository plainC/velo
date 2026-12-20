<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Defer on cancel — design round (gitea #154; the cancel half of #99)

## Current state (2026-10-29): S0-S5 LANDED — #154 complete (every DEC-DC-1..9 recommendation accepted, §12); the PANIC half (#99) S1 LANDED on §10's sketch

**#99 S1 + S2 (2026-10-29, ruled DEC-99-1/2/3):** a built-in FAULT runs
the armed defers and errdefers on both backends, through this design's
chain — see §10's "S1 as built". A fault inside an exit edge's obligation
owes the rest of that edge (a Domain's join before anything outside it),
then everything still armed: the exit plan's per-obligation `fault_next`.
S2 (DEC-99-3): every statement that may fault (#861: the shared
may-fault rule, fault_plan.h) is a fault exit of the checker's
moved-handle accumulator, so a defer that would read a handle moved by a
`spawn` and not yet revived when a fault hits is refused — see §10's "S2
as built".

**Landed:** S0 (2f91e449, the checker ban on waits in a defer body), S1
(the shared cancel plan `velo_lang_cancel_plan_create` + `--dump-cancel-plan`),
S2 (the NON-OWNER chain on both backends: a task cancelled at a park that
owes only defers runs them, LIFO, before it settles) and S3 (OWNERS: a park
inside an open Domain, and a Domain's fall-through / escape join park, runs
its scopes' defers and resumable cancel-joins in §5's order) and S4 (a park
inside a SYNC CALL — the callee frames' chains first, then the caller's —
and the #383 cut, whose callee frames run their chains before the owner
faults at its call line) and S5 (the docs: README, error model, TLS
note, NEWS) — see §9's "S0 as built" … "S4 as built" (and "#451 as built": a
sync call into an `accept_tls`/`connect_tls` wrapper is a native-only park). Every
park now runs its whole chain on both backends. The text below is the
design round as ruled.

**Ruled (user, 2026-10-09, gitea #154): option A.** Active `defer` blocks
run when a task is CANCELLED — by a Domain deadline or `d.cancel()` — on BOTH
backends, for EVERY park kind. That rules the CANCEL half of #99; the PANIC
half stays open and §10 only says how this design would extend to it.
DEC-C16-3 stands (TLS handles are not pool-owned); the #154 leak goes away
because the `close_conn`/`close_context` defers run.

**Measured today (15 probes at `ad248dca`, §2):** a child cancelled while
parked runs NO defer on either backend for every park kind that exists
(`sleep`, `recv`, `accept`, `sock_recv`, TLS, `await`, `select`, a nested
join, a bounded `send`, a loop-iteration defer, `d.cancel()`, the #383 cut),
and `parity.sh` agrees. There is no "generator pull" park; an ABANDONED
instance runs no defers on `break` today and keeps that rule here.

**The design in one line: the cancel record is the RESUME POINT, and the
cancel sequence is an out-of-line LANDING CHAIN.** Both backends already
persist where a parked task resumes (native `user_state`, VM `frame.pc`),
and the defers armed / Domains open there are lexical, so known at compile
time. Each backend emits once per task one landing per `defer` node and one
per Domain scope (a resumable cancel-join), chained by jumps, plus a table
from resume point to chain head. A cancel runs the chain, then the existing
settle-and-free tail. Zero cost on the uncancelled path, O(defers + scopes)
code, and NO fourth copy of exit-edge logic: the chain is built from the
per-scope floors `emit_exit_defers` / `emit_domain_exit_joins` already hold,
and a park is not an exit edge (§5, §8).

**Ordering on the cancel edge (§5):** signal every open nursery innermost
first at once; then per scope innermost first: its active defers (LIFO,
above its floor) → its cancel-join (parks, bounded by the shutdown budget);
then the task-level defers; then settle; then the task-end frees (#228
§4.1: iteration values intact). A fault inside a cancel-time defer skips
the remaining DEFERS, never a JOIN, and the future FAILS (DEC-DC-4); the
give-up edge runs no further defers (DEC-DC-5).
**No double run (§4.3):** every chain head comes from an EXPLICIT (defer
floor, scope) pair the emitting site passes — never from the compilers'
live stacks, which at both Domain-join sites still hold the defers that
just ran; a second TERMINATE while the chain parks is ignored under
`unwinding`.

**#400 (§8):** land #154 FIRST; it adds no edge logic and produces the
obligation list #400 wants, onto which #400 can retarget the inlined
`return`/`fail`/`!` copies. **Slices (§9):** S0 checker ban on waits in a defer body → S1 the shared
cancel plan → S2 non-owner chain → S3 owners and cancel-joins → S4 the
#383 cut and the implicit sync-call nursery → S5 docs; ~8 slices, S2-S4
each BOTH backends. Pins: a parity case per park kind (the §2 set), a TLS
ASan leak case, order/emission pins, teeth (§7).

**Status:** DESIGN ROUND. Every mechanism claim below was read at
`ad248dca`; every probe and number was MEASURED there (Debug, 32-thread
desktop, `VELO_TENSOR_ACCEL=ON`, native programs built with
`tools/codegen_parity.cflags`, runs caged). One review pass (velo-reviewer,
2026-10-10) re-ran four probes and the micro-bench (agree) and found three
Blockers in the first draft — heads read from the compilers' live stacks
(§4.3), the implicit sync-call nursery missing from the model (§4.1,
§6.3), native shipped ahead of the VM (§9) — plus eight should-fix items
(§6.9, DEC-DC-3/4/9, S0's set, the VM key, the cut floor, the emitter
context); all fixed as prescribed.

---

## 1. The problem

gitea #154: a task cancelled by a Domain deadline while parked inside
`handshake_tls` / `read_tls` / `write_tls` never runs its `defer:` blocks,
so `close_conn` / `close_context` never run and the `SSL*` /
`velo_tls_conn_t` / `velo_tls_ctx_t` leak for the life of the process
(ASan-measured by the C16 review: 118 KB / 392 allocations on ONE cancelled
handshake, zero on an uncancelled round trip). `TlsConn`/`TlsContext` are
deliberately not pool-owned (DEC-C16-3, `docs/classifier-app-design.md`
~1507-1527), so no scheduler-teardown finalizer catches them either — the
leak is only the VISIBLE instance of a general rule: on BOTH backends, a
cancelled task runs none of its cleanup. A `Socket` hides the same hole
behind its pool; a `with open(...)` file (whose close IS a block defer since
the re-desugar) hides it behind task-end fd reclaim; a user `defer` that
releases anything the runtime does not pool simply leaks.

The language reference states today's contract explicitly: "a cancelled
child runs no cleanup it wrote" (`docs/lang/README.md` ~6757-6758, the
#383 paragraph), and "An ABANDONED generator ... runs no armed defers"
(~6282-6286). The ruling changes the first sentence; this design keeps the
second (§6.8).

Why it needs a design round rather than a fix: today the set of active
defers exists ONLY at compile time, as copies of each body inlined at every
exit edge (§3). A cancel never passes through an exit edge: it arrives from
the runtime (`velo_task_apply_signal`) at the task's terminate path, which
runs no user code. So the work is a RUNTIME-reachable record of "which
defers are active here", on both backends, with the ordering against the
Domain joins, the no-double-run guard, the fault-inside-defer and give-up
edges, and the #383 cut all settled identically on both.

## 2. Current behaviour, measured

Fifteen probe programs, one per park kind, each a child with
`defer: print("... defer ran")` parked under `with Domain(50ms)` in `main`
(or under `d.cancel()`), run through `build/src/velo --quiet` (VM) and
`tools/parity.sh` (native vs VM) at `ad248dca`:

| probe | park kind | VM prints | native | parity |
|---|---|---|---|---|
| p01 | `sleep` | `main after block` only | same | ok |
| p02 | `recv` on an empty channel | same | same | ok |
| p03 | `accept` on a listener nobody connects to | same | same | ok |
| p04 | `sock_recv` on a connection nobody writes to | same | same | ok |
| p05 | `handshake_tls` against a peer that never handshakes; run with `VELO_PARITY_ARGS` = the two `tests/fixtures/tls/localhost.*.pem` paths (and the same two args on the VM run), and `handshaking` printed first, so the park is real | same | same | ok |
| p06 | `await` of a grandchild, inside the child's own nested Domain | same (neither the block nor the top defer) | same | ok |
| p07 | `select` on a grandchild's future | same | same | ok |
| p08 | the child's NESTED Domain drain-join | `kid block defer ran` — the FALL-THROUGH edge, run before the join parks; the top-level defer does not run | same | ok |
| p10 | `d.cancel()` while parked in `sleep` | nothing | same | ok |
| p11 | #383 sync-call cut: `r = kid()` under the deadline | `awaited task failed` at the call line, rc 1, no defer | same | ok |
| p12 | `errdefer` + `defer`, parked in `sleep` | neither | same | ok |
| p13 | a defer armed per loop iteration, parked mid-iteration | neither the iteration's nor the top defer | same | ok |
| p14 | an OWNER cancelled while parked in its nested Domain's join | `mid block defer ran` (fall-through, as p08) | same | ok |
| p15 | `send` on a full `Chan(1)` | nothing | same | ok |
| p09 | a lazy generator with a defer, consumer cancelled mid-loop | nothing | DECLINED (`an async construct not at a top-level park position`, a parking lazy-`for` body) | — |

The first version of p09, with `sleep` INSIDE the generator body, is a
compile error on both: `a generator body cannot suspend — it is driven by
its consumer, one yield per pull` (`src/velo/lang/typecheck_decl.c:3023-3082`,
`gen_body_reject_parks`). So "generator pull" is not a park kind; §6.8.

Two more probes that bear on the constraints:

- **q01**: a top-level `defer` in an async task body with NO trailing
  `return` runs on both backends (a reviewer-flagged suspicion that the
  native fall-through path lacks it is false — `emit_async_branch` emits
  the body-level fall-through defers at `codegen_async.c:8082-8087`).
- **q02**: a defer body that PARKS (`defer: time.sleep(10); print(...)`) RUNS on
  the VM (prints after the sleep) and is DECLINED natively (same decline
  text as p09). The checker does not ban a park in a defer body — `in_defer`
  is read only by the `!`/`fail`/`return`/`break`/`continue` bans
  (`typecheck.c:13850, 16725, 16783, 17194, 17256`) — so "defers stay
  straight-line" (`docs/async-terminate.md:137-138`, §4b's "`defer` may NOT
  await — for now") is a NATIVE-GATE property and a VM-permitted shape. The
  corpus (`tests/lang_cases/*.velo`, `examples/`, `apps-velo/`, `modules/`,
  the stdlib) has ZERO defer bodies containing a WAIT — a scripted scan for
  `sleep`/`await`/`select`/`recv`/`send`/`spawn`/`with Domain`/`accept`/
  `sock_recv`/`sock_read`/the TLS parking natives inside a defer body. Two
  shapes the scan does NOT cover and the review probed: a defer that CALLS
  a parking helper runs on the VM and declines natively (the same split as
  q02), and `write(f, ...)` inside a defer is in the corpus
  (`codegen.velo` `with_defer_order`, `typecheck.velo` `defer_in_with_ok`)
  — on the VM it is `IO_WRITE`, which parks `IO_WAIT` on WOULDBLOCK, while
  natively it is a blocking call. This design needs the straight-line rule
  to be TOTAL for WAITS (§4.3); S0 makes it a checker rule with file I/O
  carved out (DEC-DC-1, §9). Found beside this, pre-existing and filed
  separately: a generator body that calls a parking helper is a VM
  RUNTIME fault (`GEN_PULL_PARK`) but ABORTS the native emitter
  (`codegen_gate.c:3900`, `classify_async_stmt: Assertion '!unknown_kind'`).

## 3. Current mechanics, with citations

### 3.1 How a cancel reaches a task (core, both backends)

- `velo_task_apply_signal` (`src/velo/core/task_pipeline.c:1070-1137`):
  ignores any signal but TERMINATE (1072); does NOTHING if the task is
  already TERMINATING / SUCCESS / FAILURE or has `unwinding` set
  (1088-1091); otherwise sets `sched_state = VELO_TASK_STATUS_TERMINATING`
  (1095). A parked task (BLOCKED / BLOCKED_RECEIVE) is taken off all three
  wait registries and re-queued under a guard reference:
  `velo_scheduler_io_cancel` / `_timer_cancel` / `_future_cancel`, then
  `velo_scheduler_queue_task` (1127-1136). A READY/YIELD task simply meets
  TERMINATING at its next dispatch (1097-1098). Callers: `velo_task_signal`
  (1144; inline on the home thread at 1166, via the inbound bus at 1410),
  from `velo_nursery_cancel` (`src/velo/core/nursery.c:526`, the signal at
  573) and the supervisor.
- The re-entry guard: `VELO_TASK_UNWIND_BEGIN` (`include/velo/task.h:691-697`)
  sets `unwinding = 1` once and takes a reference; the flag exists because a
  park inside cleanup overwrites `sched_state`, so TERMINATING does not
  survive it (`include/velo/types.h:1095-1121`). The termination contract —
  UNWIND_BEGIN at the top of terminate, record a cleanup `user_state`
  before parking, wait only on what the task can itself cancel — is at
  `task.h:820-850`.
- The bounded cleanup park: `velo_task_unwind_park`
  (`src/velo/core/timer.c:273`): with no budget it parks BLOCKED_RECEIVE
  and returns true; it stamps the shutdown deadline on the FIRST
  suspension; past the deadline it logs and returns FALSE — the give-up
  edge (`docs/async-terminate.md` §8: bounded SHUTDOWN, not bounded
  cleanup; pools and arena are leaked on purpose).
- A Domain deadline: natively `velo_cgdomain_expire`
  (`src/velo/lang/cgdomain.c:29-55`) cancels every nursery from the
  innermost to the expired one; the VM twin is `vm_scope_deadline_expire`
  (`src/velo/lang/vm.c:703-734`), which also sets the #383 `cut` mark on a
  scope opened below the parked frame. `d.cancel()` is `velo_nursery_cancel`
  on the named slot, no park, no join (`codegen_async.c:7801-7812`;
  `VELO_OP_DOMAIN_CANCEL`, `vm.c:7277-7302`).

### 3.2 Native: the emitted run function

- Entry switch: `case VELO_TASK_STATUS_TERMINATING: break;`
  (`src/velo/lang/codegen_async.c:10351-10353`) — it breaks rather than
  jumps so the locals restore runs first; the jump is re-issued AFTER the
  restore (`10759-10765`: `if (sched_state == TERMINATING) goto
  velo__terminate;`), with the rationale at 10733-10757 ("a cleanup that
  ever wants a local — a `defer` that awaits ... — needs the phase to
  behave like the rest of the machine", 11466-11471). This is the
  pre-arranged seam: cancel-time defers can read C locals.
- The resume dispatch `switch (velo__self->user_state) { case N: goto
  velo__<task>_sN_label; ... }` (`11373-11389`), filled from the park
  count (`native_async_state_count` 776 over `native_block_park_count`
  334; ceiling `VELO_CG_MAX_TASK_STATES`).
- `velo__terminate:` (`11394`), in order: fault site/message first-wins
  (11395-11420); `velo__cancelled = (sched_state == TERMINATING)` for a
  child with a future (11421-11436; field at 1815); for an OWNER
  `VELO_TASK_UNWIND_BEGIN` (11473), `velo_nursery_cancel` on every live
  slot innermost first (11496-11520), the unwind-join resume label
  (11522) + a drain over all slots (11523-11542), the resumable park
  `velo_task_unwind_park(..., &velo__unwind_deadline, ...)` with
  `user_state = <unwind_join_state>` (11554-11569; the state reserved at
  11328-11331), the `velo__joined` snapshot (11624-11643), then
  `velo_lang_future_pool_free` / `velo_chan_pool_free` only if joined
  (11644-11693), `velo_nursery_abandon` if not (11701-11722),
  `velo_nursery_fini` (11723-11736); then the child-side settle —
  `if (velo__cancelled) velo_promise_break(future) else` fail or fulfill
  (11762-11887; the three-phase rule join → settle → release is stated at
  11745-11761 and 11939-11960); region destroys (11891-11902);
  `velo_arena_fini` (11908-11929). **No defer body appears anywhere in this
  block.** The shape is visible in the emitted C of probe p01: the child's
  terminate block is `cancelled = …; break-or-settle; arena_fini; return`.
- A SYNC task never parks (`codegen_stmt.c:6320-6322`); its TERMINATING arm
  (`6260-6295`) can only fire before the first dispatch, when nothing is
  armed. A spawned-but-sync child (the #53b substitution, `codegen_async.c:
  10878ff`) runs its plain C function in one slice. Neither needs a chain.

### 3.3 Native: where defers are emitted today

- Compile-time state: `eu_defers[16]`, `eu_defer_err[16]`, `n_eu_defers`
  (`src/velo/lang/codegen_internal.h:643-648`; its comment that "the async
  walkers have no defer arm" is stale), the Domain mark stack
  `domain_marks[]` (711ff), `eu_defer_loop_entry` (695),
  `in_eu_defer_body` (671).
- Arming emits NOTHING: the `VELO_AST_DEFER` arm (`codegen_stmt.c:3649-3660`)
  stores the node and its errdefer flag.
- The ONE lowering of bodies: `lower_eu_defer_bodies_down_to`
  (`codegen_stmt.c:2655-2707`) — LIFO from `n_eu_defers-1` down to a floor
  (2695), errdefers only on an error exit (2696), each body through
  `lower_native_stmt`; every body is guarded by `if (*velo__err ==
  VELO_SUCCESS)` (visible in p01's emitted C), so a faulting defer skips the
  ones after it.
- Exit edges, sync: return with value (value hoisted into `velo__dret`
  first, then defers: `4392-4433`), bare return (4437-4439), `!` (4366-4371),
  TRYPROP preamble (3135), `fail` (3611), break/continue (4651-4703: defers
  down to the loop's floor, then `lower_sync_edge_rewinds`, then the jump),
  function end (5553-5557, 6480-6481), block fall-through
  `lower_block_stmts_scoped` (102-127, pops `n_eu_defers = mark`).
- Exit edges, async (`emit_async_branch`, `codegen_async.c:7365`, the one
  async defer scope): break/continue 7451-7486 (defers + Domain joins via
  `emit_domain_exit_joins`, 9996-10011; then `lower_async_edge_rewinds`
  3516; then `goto`); RETURN leaving a Domain 7814-7951 (order documented
  at 7834-7838: value → per scope innermost first its defers THEN its
  drain-join → outer defers → jump); FAIL 7952-8008 (same, error exit; the
  comment at 7972-7976 notes the join happens BEFORE `UNWIND_BEGIN` so a
  `cancel` still lands); TRYPROP 8009-8076; Domain block end
  (`emit_async_domain_block` 10023: push `domain_marks[slot] = n_eu_defers`
  at 10167, walk the body — its defers run at fall-through — pop, THEN
  `emit_domain_drain_join` 9771, whose park state is therefore allocated
  with the block's defers already popped); loops (`emit_async_loop`
  8816-8817, `defer_floor` 8904; per-pass rewind AFTER the body's defers
  9044-9049); the recv-loop tail 9429-9447; the generator walker
  12683-12800.
- The #228 rule, both emitters: defers → Domain joins → rewinds → jump;
  never on return/fail/`!`/cancel (7478-7481; `codegen_stmt.c:4645-4661`).
- The fault edge runs NO defer bodies — `codegen_stmt.c:5074-5180`, the
  comment at 5139-5156 ("Whether a defer SHOULD run on a panic exit is a
  language question for both backends at once ... filed, not decided
  here" = `docs/backlog.md:3921-3923` = gitea #99); async fault bails are
  `goto velo__terminate` (`emit_fault_bail_goto` 698-731,
  `emit_fault_bail_if_latched` 761-773 before every park).
- Gate: a `defer` body is admitted by `native_block_ok` (`codegen_gate.c:
  6645-6649`); inside a Domain body / the async walker,
  `domain_branch_plain_stmt_ok` (3996-4013) declines a statement with a
  buried park — which is why q02 declines.

### 3.4 Native: the park points

There is NO single park helper; each emitter repeats bump-state → label →
`lower_async_persist_locals` (1621, 22 call sites) → `user_state = N` →
`return <wait>`. The sites: sleep 4289-4307; select 3665-3921; bounded send
4483-4543; await prologue 4721-4807 (callers 5188, 5224, 5332, 5452, 5481,
5560); sync-call-to-parking-callee roots 5375 and 11010-11177 (`CG_AWAIT_
SYNC_CALL`); accept / sock_recv 5719-5785; accept-with-timeout 5899-6015;
sock_read 6166-6340; socket write 6502-6728; TLS 6906-7202 (every
`@native` parking row of `stdlib/tls.velo:282-333` lowers here); coop-loop
yield 8856/9083 (a YIELD, the task stays queued); recv 9151-9293 (wrappers
9490, 9531, 9544); the Domain deadline sub-park 9708-9769 (reuses the
caller's state); the drain-join 9771-9813; the implicit-owner end drain
11258-11283; the terminate-phase unwind join 11554-11569. Every one
already stores `user_state`, and at every one the emitter holds
`n_eu_defers`, `eu_defer_err[]` and `domain_marks[]` — the record §5
needs is in hand at emission time.

### 3.5 VM: how a cancel reaches the unwind, and the park points

- There is no terminate label; the check sits at the top of each run_fn
  and precedes any bytecode: `lang_vm_run_fn` (`vm.c:8549`, the arm at
  8567-8583: `if (sched_state == TERMINATING || velo_task_is_unwinding(self))
  ... return lang_vm_unwind(self, t);`) and `lang_vm_child_run` (8988; the
  TERMINATE arm at 9017-9021 latches `ch->cancelled = true`, the separate
  unwinding arm at 9023-9029 does NOT, for the reason at 9010-9016: a
  faulted child's resumed cleanup must not be relabelled cancelled).
  `vm_run_until_suspend` is never entered, so no bytecode runs on a cancel.
- The unwind: `lang_vm_unwind` (8345) / `lang_vm_child_unwind` (8885) →
  `lang_vm_cleanup_join` (8257): `first = !velo_task_is_unwinding(self)`
  (8264), `VELO_TASK_UNWIND_BEGIN` (8268 — the only use in vm.c), on the
  first pass `velo_nursery_cancel` on every scope innermost first
  (8275-8279), `vm_scopes_drain_all` and `velo_task_unwind_park` while
  outstanding (8297-8309), then `vm_scope_pop` per scope or
  `velo_nursery_abandon` on give-up (8316-8339). Then `vm_state_fini`
  (top, 8353) or `lang_vm_child_finish` (8736: `velo_promise_break` for a
  cancelled child 8766-8783, raise the task exception if faulted
  8867-8875, `vm_state_fini` 8876). Give-up: the deliberate leak, a pinned
  reference (8379-8380; child twin 8897-8911).
- `vm_state_fini` (2167-2273) frees in this order: extern dispatch, leftover
  scopes, `velo_arena_fini(&locals_arena)` (2221), operand stack and frames,
  generator instances (2235-2244), `velo_lang_future_pool_free` (2249),
  value pools. So the cancel-time defers must run BEFORE `lang_vm_cleanup_
  join` finishes — before any of this.
- Frames carry NOTHING about defers: `vm_frame_t { chunk, pc, locals,
  locals_mark, stack_base }` (159-168). Every park saves
  `frames[nframes-1].pc`, `sp`, `nframes` and returns a `vm_outcome_t`
  (432-458); resumption is always "re-enter `vm_run_until_suspend` at the
  saved pc" (2916-2918, where `vm_sync_call_poll` and the #383 cut check sit
  at 2936-2940). Per opcode the saved pc is either the park op itself
  (`pc-1`, re-run) or the next op (`pc`): CHAN_SEND-full 3994-4033 (pc-1),
  CHAN_RECV 4088-4156 (pc-1), CHAN_FOR_NEXT 4173-4243 (pc-1), IO_READ
  4250-4264, FOR_ITER-file 4508-4629, IO_WRITE 4721-4744, PRINT(file=)
  4756-4839, accept/sock_recv 4850-4916, SOCK_READ 4966-5045, SOCK_WRITE
  5098-5240, TLS_STEP 5242-5394 (all pc-1, IO_WAIT), EXTERN_CALL complex
  5835-5981 (pc-1), SLEEP 6627-6653 (pc), COOP_TICK 6694-6705 (pc, a
  YIELD), AWAIT 7114-7151 (pc-1), SELECT_WAIT 7213-7275 (pc = the re-poll
  JUMP), DOMAIN_JOIN 7303-7340 (pc-1), BREAK/debugger 7489-7540, GEN_YIELD
  7444-7451 (a sub-VM, not a task park; a parking generator faults
  `GEN_PULL_PARK` 7436-7440). A SYNC CALL to a parking callee is not a
  separate park: `CALL`/`CALL_VALUE` (6439/6376) push frames on the SAME
  `vm_state_t`, so the callee's park is one of the rows above with
  `nframes > 1` — the caller frame's resume point is its CALL.
- The #383 cut at `done:` (7580-7595): `nframes = scopes[cut]->open_depth`,
  the callee frames are discarded "(a fault does not unwind; vm_state_fini
  releases their locals wholesale)", the fault is relabelled `awaited task
  failed` at the caller's saved pc.
- A fault runs no defers: `done:` 7573-7577 ("every cleanup (a block defer)
  is inlined at its compile-time exit edges"); pinned by `fault_skips_defer`
  (`tests/lang_cases/vm.velo:2040`, `tests/unit/test_lang_vm.c:1912`).

### 3.6 VM: where defers are emitted today (compiler.c)

- State: `defers[].{body, on_error_only}`, `n_defers`
  (`src/velo/lang/compiler.c:243-261` — "EMITTED (duplicated) at each exit
  edge"); `domains[].entry_n_defers` (146-155); `loops[].entry_n_defers`
  (173-200); `defer_emit_n_loops` (156-162).
- Arming emits nothing: `case VELO_AST_DEFER` (5145-5155) records body and
  flag (`errdefer` = the parser's `node->flag`, `parser.c:3485`).
- `compile_block` (4248-4258) saves `mark = n_defers`, emits the block's
  fall-through defers with `emit_defer_bodies_down_to(co, mark, false)` and
  pops. `emit_defer_bodies_range` (4728-4739) inlines LIFO through
  `compile_block(co, defers[i].body)`, skipping errdefers on a non-error
  exit (4733).
- `emit_exit_defers(co, down_to, error_exit, join_scopes)` (4764-4790): for
  each Domain being left, innermost first, that scope's defer range down to
  its `entry_n_defers` floor, then `VELO_OP_DOMAIN_JOIN`, then the rest down
  to `down_to`. Callers: `return` (5156-5177, after `emit_return_gen_frees`
  4897-4918 and the value), `fail` (5129-5144, error exit), `!` TRYPROP
  (2257-2314, error exit at 2309), the fallible-generator propagate block
  (5340-5365), break/continue incl. named (5640-5780: defers+joins, then
  per level GEN_FREE / POPs / `SCOPE_REWIND`, then the jump; the
  `defer_emit_n_loops` guard 5666-5677), loop fall-through
  (5420-5428, 5491-5495, 5572-5576: body defers → `emit_scope_rewind` →
  COOP_TICK → JUMP), Domain fall-through (5790-5845: DOMAIN_OPEN, push with
  `entry_n_defers = n_defers` at 5808, body — its defers run "BEFORE the
  join below" 5834-5840 — then DOMAIN_JOIN 5844), task fall-off-end
  (6056-6061). `bytecode.h:592-599` ("only the compiler can emit defers")
  and 782-789 (`SCOPE_REWIND` after defers and joins, never on
  return/fail/cancel) state the invariants.
- There is no defer opcode and no runtime record.

### 3.7 The checker and parser rules on `defer`

`case VELO_AST_DEFER` sets `in_defer` and `defer_loop_depth`
(`typecheck.c:16755-16767`). Bans inside a defer body: `!` (13850-13854),
`fail` (16725-16729), `return` (16783-16787), a `break`/`continue` that
leaves the body (17194-17211, 17256-17260; backlog #56). A defer inside a
defer is a PARSE error (`parser.c:3476-3478`); a defer may sit at any block
depth (3467-3475). Inside a generator body, `gen_body_reject_parks`
(`typecheck_decl.c:3023-3082`) recurses into defer bodies and rejects the
DIRECT forms only: `sleep` / `spawn` / `await` / `select` / `with Domain` /
`cancel` / a coop loop / `recv` / `accept` / `sock_recv` / `sock_read`
(3030-3071) — not a bounded `send`, a TLS native, `sock_write`, a complex
`@extern`, or a CALL to a parking helper (that last one is a VM runtime
fault, `GEN_PULL_PARK`). Outside generators, NOTHING bans a park in a
defer body (§2 q02).

## 4. The design

### 4.1 The cancel record IS the resume point

At every park (and, on the VM, every call site, since a callee's park is
the caller frame's resume point) the compiler knows exactly which defers
are armed and which Domain scopes are open: arming is lexical (Zig, not
Go), the set is a function of the program position, and the position is
what both backends already persist — native `user_state`, VM `frame.pc`.
So nothing new is stored on the uncancelled path. What is new is a
compile-time TABLE from resume point to the obligations active there, and
an out-of-line place to run them.

The obligations at a resume point P, innermost first:

1. the defers armed above the innermost open scope's floor (LIFO);
2. that scope's cancel-join (the children were signalled at entry; this
   WAITS for them, resumably);
3. the next scope out: its defers above ITS floor, its join; …
4. the task-level defers down to 0 (LIFO).

There are THREE kinds of obligation, not two: a defer, a Domain scope's
cancel-join, and the cancel-join of the IMPLICIT SYNC-CALL NURSERY. A task
that makes a sync call to a parking callee is natively an implicit OWNER
with its own `velo__nursery[0]` and an end drain (`codegen_async.c:
11258-11283`; the `CG_AWAIT_SYNC_CALL` roots 5375, 11010-11177), and the
callee runs as its child. At that park the head is the implicit slot's
cancel-join FIRST, then the caller's obligations — so a cancelled caller's
defers never run while the callee it called is still unwinding (the
review's `r09` probe: `main` → `mid()` with a defer → `inner()` with a
defer and a `sleep`, under a deadline; `inner defer ran` must precede
`mid defer ran` on both backends). On the VM the callee is frames of the
same task and the #383 cut runs the callee frames' chains before the
caller's (§4.5), which is the same order.

This is exactly the list `emit_exit_defers` (VM, `compiler.c:4764-4790`)
and the native RETURN-leaving-a-Domain arm (`codegen_async.c:7834-7838`)
emit at a `return` edge, with the join replaced by a cancel-join — the
cancel edge is the return edge of a task that has no value to return.
The data it needs (`domains[].entry_n_defers` / `domain_marks[]`, the
defer stack, the errdefer flags) is held by both compilers at every park
emission (§3.4, §3.6).

### 4.2 The landing chain: one copy per obligation, not one per park

The obligation lists of all resume points in a task form a TREE: a park's
list is its own innermost segment followed by the list of the enclosing
position. So each backend emits, once per task, one LANDING per `defer`
NODE and one per Domain scope, each ending in a jump to the landing of
the obligation armed just before it (or to the chain end). A resume
point's entry in the table is its chain HEAD. Code is O(defers + scopes)
per task, not O(park states × active defers); a loop that re-arms the
same `defer` node every pass shares one landing.

Why a node, not a stack index: after a sibling block pops, the next
sibling's first defer reuses stack index n, with a different body. The
landing identity is the AST node (native: a per-task counter stamped on
the DEFER node during the walk; VM: the body's bytecode address).

### 4.3 No double run, by construction plus the existing guard

Three shapes could run a defer twice, and each is closed structurally:

- **A park taken after a block's defers already ran** — the fall-through
  drain-join at a Domain's end (p08, p14) and the escape-edge join emitted
  inside `emit_exit_defers` / `emit_domain_exit_joins` after that scope's
  defers were inlined (a `return`/`break` out of an inner Domain whose
  child is slow). The head of such a park must be "cancel-join THIS scope,
  then the obligations at this scope's ENTRY". **The compilers' live stacks
  do not say that at either site, on either backend** (the review's B1,
  verified): `emit_exit_defers` lowers only a LOCAL `top` while
  `co->n_defers` still holds the just-inlined defers when `DOMAIN_JOIN` is
  emitted (`compiler.c:4764-4790`); `emit_domain_exit_joins` calls
  `emit_domain_drain_join` BEFORE `cg->n_eu_defers = mark` and never pops
  `n_domain_marks` (`codegen_async.c:9996-10011`); and at the fall-through
  join the scope is already POPPED before the join is emitted
  (`compiler.c:5841` `n_domains--` precedes `DOMAIN_JOIN` at 5844;
  `codegen_async.c:10178` `n_domain_marks = slot` precedes
  `emit_domain_drain_join`), so "the innermost open scope" would name the
  OUTER one. A head read from the globals would therefore run the block's
  defers TWICE at an escape join and, at a fall-through join, omit this
  scope's cancel-join and run the outer scope's defers while this scope's
  children are still live — breaking §5 rule 2 in exactly the p08/p14
  shapes. So the rule is: **a head is never derived from the live stacks.**
  The head-noting helper on both backends takes an EXPLICIT
  `(defer_top, scope_depth, joining_scope)` triple from the emitting site
  — `emit_exit_defers` passes its `top` and `i`, `emit_domain_exit_joins`
  its `mark` and `d`, the fall-through joins the scope they just popped,
  every ordinary park its current stacks — or, equivalently, the head is
  looked up in S1's AST plan keyed on (park node, scope level) for a join
  and on the park node alone otherwise (§4.6). This is also why the VM
  table is a PER-PARK entry and not a lexical pc-range per defer: a range
  would still cover the inlined copies at an escape edge and the join that
  follows them. Pinned by `_escape_join_vm` / `_escape_join_native` and
  the p08 case (§7), with a teeth plant that reads the head from the live
  stacks and makes the block defer print twice.
- **A park INSIDE a cancel-time defer.** A body that could park would sit
  inside its own chain, and a cancel during that park would re-enter the
  chain at its head. DEC-DC-1 bans parks in a defer body at the checker
  (today only the native gate does; the corpus has none), which makes the
  chain straight-line between joins and the invariant total on both
  backends.
- **A second TERMINATE while the chain is parked in a cancel-join.** The
  chain starts with `VELO_TASK_UNWIND_BEGIN` (already emitted for owners
  at `codegen_async.c:11473`; in `lang_vm_cleanup_join` at `vm.c:8268`,
  which moves to the chain's start); `velo_task_apply_signal` ignores a
  signal while `unwinding` is set (`task_pipeline.c:1089-1091`), and a
  woken chain resumes through the unwinding arm at its join's own resume
  point, never at the head. A non-owner child's chain has no park, so no
  guard is needed beyond the one TERMINATING observation.

### 4.4 The native backend

In `velo__terminate:`, between the nursery-cancel sweep (11496-11520) and
the existing drain (11522-11569), when `velo__cancelled`:

```c
if (velo__t->velo__cancelled) {
    switch (velo__self->user_state) {      /* the resume-point table */
    case 0:  goto velo__cchain_end;        /* not started: nothing armed */
    case 1:  goto velo__cl_3;              /* park 1: defers 3,2 then join S0, then 1,0 */
    case 2:  goto velo__cj_0;              /* the drain-join of S0: join, then 1,0 */
    ...
    case 7:  goto velo__cchain_end;        /* the terminate-phase unwind join */
    default: VELO_TASK_FAIL(velo__self);
    }
velo__cl_3:  if (*velo__err == VELO_SUCCESS) { <defer 3 body> }  goto velo__cl_2;
velo__cl_2:  if (*velo__err == VELO_SUCCESS) { <defer 2 body> }  goto velo__cj_0;
velo__cj_0:  /* cancel-join of scope 0 — resumable */
velo__<task>_s8_label:;
    { int velo__nout = velo_nursery_drain(&velo__t->velo__nursery[0], ...);
      if (velo__nout > 0) { if (velo_task_unwind_park(velo__self, &velo__t->velo__unwind_deadline, &velo__ust)) {
          <persist>; velo__self->user_state = 8; return velo__ust; }
          goto velo__cchain_abandon; } }
    goto velo__cl_1;
velo__cl_1:  ...  goto velo__cl_0;
velo__cl_0:  ...  goto velo__cchain_end;
velo__cchain_abandon:   /* the give-up edge: no further defers (DEC-DC-5) */
velo__cchain_end:;
}
```

- The bodies are lowered by the SAME `lower_eu_defer_bodies_down_to`
  machinery (`lower_native_stmt` per statement, the `*velo__err` guard per
  body), with `n_eu_defers`/`eu_defers[]` set to the landing's own node —
  no new body lowering, but a RESTORED emitter context: `velo__terminate:`
  is emitted after `cg->in_native_main_task = false; cg->cur_native_task =
  NULL;` (11391-11392), and `lower_native_stmt` reads both, plus
  `sync_loop_chain` and `cur_fault_site`, so the landing emission saves
  and re-installs the task's context around the chain (an emission pin
  covers a landing that calls a native helper and one inside a loop).
  Locals are live: the TERMINATING jump sits after the restore
  (10759-10765), which is the seam 11466-11471 reserved for exactly this.
- A landing statement that faults must record a SITE: today a defer body
  records none — `jump = guard && cg->in_eu_defer_body == 0`
  (`codegen_stmt.c` ~5118-5122) suppresses the edge that emits
  `velo_cgsite(N)` — and the chain sits AFTER terminate's first-wins
  `fault_site`/`fault_msg` take (11395-11420). So the chain (a) stamps a
  site per landing statement on its fault edge despite `in_eu_defer_body`,
  and (b) re-takes site and message after `velo__cchain_end`. Then the
  child's fault record names the defer's line (§6.9).
- The chain's trigger is a field that exists on EVERY async task that
  emits a chain: today `velo__cancelled` is declared and written only
  under `is_child && native_has_futures` (11420-11434, whose comment warns
  that member and writer must share one predicate). A main / module
  command task has no such field, so a shell `kill` or a supervisor
  TERMINATE of a top-level task would run the chain on the VM (which has
  one unwind arm for every task) and not natively. The field becomes
  "entered terminate via TERMINATING", declared and written under
  "this task has a chain", and DEC-DC-9 decides whether a top-level
  TERMINATE runs it at all — on both backends alike.
- An implicit sync-call owner (§4.1's third kind) joins its
  `velo__nursery[0]` through a cancel-join landing exactly like a Domain
  scope, placed FIRST in the head of its `CG_AWAIT_SYNC_CALL` park.
- Each scope's cancel-join gets its own reserved resume state (today there
  is one `unwind_join_state`, 11328-11331; it becomes one per nursery
  slot) and reuses `velo_task_unwind_park`, so the shutdown budget bounds
  every cancel-join as it bounds today's.
- The table is filled where the states are allocated: a `cancel_head[]`
  array in the emitter indexed by state, written at every site that writes
  `user_state = N` (the 22 `lower_async_persist_locals` callers, §3.4) by
  ONE helper `cg_note_park_head(cg, state, defer_top, scope_depth,
  joining_scope)` that takes its inputs EXPLICITLY from the site and never
  reads `n_eu_defers` / `domain_marks[]` itself (§4.3). A state nobody
  noted is caught at EMISSION time: after the walk, an assertion that
  every state `0..N` has a head fails the emit (the switch's `default:
  VELO_TASK_FAIL` arm is only the runtime backstop, reached when a task is
  cancelled at exactly that state), and an emission pin counts `case` arms
  against the state count.
- After `velo__cchain_end` the existing tail runs unchanged: the drain of
  every slot (now settled or abandoned), `velo__joined`, the pool frees,
  the settle (`velo_promise_break`, or FAIL if a chain body faulted —
  DEC-DC-4: `if (velo__cancelled && velo__status == VELO_SUCCESS) break
  else if (status != SUCCESS) cgfuture_fail`), regions, `velo_arena_fini`.
  Defers therefore run before every task-end free, which is #228 §4.1's
  obligation.
- A non-owner child (p01's `kid`) has no nurseries: its chain is a plain
  `switch` → straight-line bodies → `velo__cchain_end`, no park, no
  `UNWIND_BEGIN` needed (one TERMINATING observation, no re-entry).
- Code size: one copy per defer node + one join per scope, so the growth
  per task is bounded by the bodies already inlined once at the
  fall-through edge. Measured on the corpus at `ad248dca`: `examples/`,
  `apps-velo/` and `modules/` hold only FOUR programs with a `defer`
  (11 park states, 6 defers in total), so the corpus-wide growth is
  negligible; the design still avoids the O(states × defers) shape
  because `tests/lang_cases/codegen/` has tasks near the 16-defer cap.
- Cost on the uncancelled path: ZERO instructions. The alternative, a
  runtime armed mask (`uint16_t velo__armed`, `|=` at arm and `&= ~` at
  block pop and before every escape-edge join), was MEASURED on a 2M-pass
  loop with one defer per pass, emitted C hand-patched, parity cflags:
  -O0 6 ms → 10 ms (+2 ns/pass, +67 % on an otherwise empty loop), -O2
  4.0 ms → 4.2 ms. Small in absolute terms, but it is a hot-path store the
  table design simply does not need, and it would have to be emitted at
  every exit edge that precedes a park — the edge-logic copy #400 warns
  about (§8).

### 4.5 The VM backend

The same chain, as BYTECODE, so the VM's resumability is the frame's pc:

- **Landings.** After the task chunk's HALT, the compiler emits for each
  `defer` node one copy of its body (through `compile_block`, the same
  inlining used at exit edges) followed by `JUMP <previous landing>` (or
  `CANCEL_END`); for each Domain scope a `CANCEL_JOIN <slot>` landing
  followed by its jump. Two new opcodes: `VELO_OP_CANCEL_JOIN d` (drain the
  scope — its nursery was signalled at entry — parking through
  `velo_task_unwind_park` like today's cleanup join, popping the scope when
  settled, or taking the give-up edge) and `VELO_OP_CANCEL_END` (this
  frame's chain is done; it resets `sp` to the frame's `stack_base`, since
  a frame cut at a CALL site has live operands under it).
- **The table.** `velo_lang_chunk_t` gains `cancel_heads[]: {park_pc,
  landing_pc}` sorted by pc, filled by ONE helper `emit_park(co, op, arg,
  defer_top, scope_depth, joining_scope)` used at every park-opcode
  emission AND at every `CALL`/`CALL_VALUE` (because the caller frame's
  resume point is the call), replacing the bare `emit(...)` at those ~20
  sites (§3.5's rows); the floor/scope inputs come from the site, never
  from `co->n_defers` / `co->domains` (§4.3). The key is the PARK
  INSTRUCTION'S OWN pc (for a CALL frame, the CALL's pc), NOT the saved
  resume pc: arming a defer emits no bytecode, so a `pc`-convention park
  (SLEEP, COOP_TICK, a CALL frame) saves the NEXT instruction's pc, which
  can itself be a `pc-1`-convention park op with a different head (SLEEP,
  then `defer:`, then an operand-less park op) — two heads, one key. The
  driver normalises a frame's saved pc back to its park op (the per-opcode
  convention table, written once), and a Debug assert at emission checks
  the keys are unique per chunk. A second Debug assert in the driver fires
  if a cancelled frame's park pc has no entry — a new park kind that
  bypasses `emit_park` is loud, not silent. The table is
  per chunk, so a callee frame carries its own, and the lookup needs no
  frame-depth bookkeeping. Cost on the uncancelled path: ZERO opcodes
  (the alternative, `DEFER_ARM`/`DEFER_DISARM` opcodes, was estimated from
  a measured VM per-op cost of ~17 ns in Debug — an extra `x = 1` per pass
  on a 2M-pass loop: 292 → 362 ms — i.e. ~35 ns per defer-bearing pass).
- **The driver.** `lang_vm_unwind` / `lang_vm_child_unwind` gain a
  cancel-unwind phase BEFORE `lang_vm_cleanup_join`, taken only on the
  TERMINATE edge (`ch->cancelled`; for the top-level task `sched_state ==
  TERMINATING`, subject to DEC-DC-9), never on the fault-bail edge (#99
  open): `VELO_TASK_UNWIND_BEGIN`; cancel every
  scope innermost first (today's first-pass loop, 8275-8279); then for the
  frames top → bottom, set `frames[top].pc = cancel_heads[pc]` and run
  `vm_run_until_suspend` in cancel mode: `CANCEL_JOIN` returns a park
  outcome (resumed through the unwinding arm, which re-enters the driver;
  the driver's cursor `{frame, phase}` lives in `vm_state_t`), `CANCEL_END`
  pops the frame and continues with the next, and at the bottom frame the
  driver falls into `lang_vm_cleanup_join` (now mostly a no-op drain of
  already-joined scopes, kept as the fallback that still joins everything
  after a faulting defer) and the existing finish/fini. Defers run in their
  own frame, with their own locals, before `vm_state_fini`.
- **A fault in a landing body** goes to `done:` as any fault; the driver
  records it, stops running DEFERS (sets the cursor past this frame's
  chain), and continues with the JOINS through `lang_vm_cleanup_join`;
  `lang_vm_child_finish` then fails the future with the fault instead of
  breaking it (DEC-DC-4; the cancelled flag no longer wins over a real
  fault record, mirroring native).
- **The #383 cut** (`done:` 7580-7595): before truncating `nframes` to
  `open_depth`, the driver runs the chains of the frames ABOVE the cut
  floor (the callee frames, top → bottom, including any Domain the callee
  opened — those scopes were cancelled by `vm_scope_deadline_expire`
  (703-734) and are joined by their `CANCEL_JOIN` landings), resumably,
  then truncates and relabels `awaited task failed` as today. The OWNER's
  frames run no chain: natively the owner takes a FAULT on its await (its
  defers do not run, #99 open), and the VM must match. Two details the
  cut phase must get right: (1) its "cancel every scope innermost first"
  loop is FLOORED at `open_depth` — the owner's own non-expired sibling
  scopes are not cancelled by the cut (natively they are cancelled only
  later, when the owner's await faults into terminate), so cancelling them
  early would change the observable order; (2) the hand-off: `done:` is
  inside `vm_run_until_suspend`, so on a cut it returns a new outcome
  `CUT_UNWIND` with the fault record parked in `vm_state_t`; the run_fn's
  park wrapper enters the driver with floor `open_depth`, each
  `CANCEL_JOIN` park resumes through the unwinding arm back into the
  driver, and when the last cut frame's `CANCEL_END` pops, the driver
  truncates, restores the owner frame's cursors, applies the relabel, and
  re-enters the DONE path exactly where `done:` would have left it.
- Generators: `GEN_FREE`/`gen_release` (7462-7470, 2437-2456) stay as they
  are; no CANCEL chain is emitted for generator bodies (§6.8; a
  generator's fault runs its fault chain, §10).
- Debugger: a landing body carries ordinary line records, so a breakpoint
  inside a defer body stops during a cancel-time run too; `SCOPE_REWIND`'s
  debugger no-op is unaffected (the cancel edge never rewinds).

### 4.6 The shared piece

Both chains are built from the same lexical facts — the defer nodes of a
task, their enclosing blocks, the Domain scopes, the arming order — and
the two backends today re-derive those facts in two walkers (`eu_defers`
+ `domain_marks` natively, `defers` + `domains` on the VM). S1 lifts the
facts into ONE front-end function over the checked AST, in the family of
`velo_lang_scope_value_escapes` (`src/velo/lang/escape.c`):
`velo_lang_cancel_plan(program, task)` returns, per task, the defer and
scope nodes with ids, each node's "previous obligation" link (the chain
edge), and for every park/call node its chain head. Each backend maps its
own resume points (states / pcs) to AST nodes and asks the plan for the
head, and emits landings in the plan's order. The plan is also what
`--why-not-native`-style tracing prints (`--dump-cancel-plan`: one line per
park: `park: <decl>@<line> <kind>: head <defer@line | join <scope> | end>`),
and what #400's exit-edge layer later generalises (§8).

## 5. Ordering rules on the cancel edge (both backends)

1. **Signal first, at once.** On entry every open nursery is cancelled,
   innermost first (today's sweep on both backends). The subtree stops as
   early as possible; a straight-line defer cannot observe the difference
   from "cancel scope S only when its turn comes", and the return edge's
   interleave is preserved where it is observable (next rule).
2. **Per scope, innermost first: its defers, THEN its join.** A defer of an
   outer scope runs only after every child of every inner scope has
   SETTLED, because those children may reach what the defer releases (a
   channel the children send on, a context a `spawn` arg borrowed). This
   is the return-edge order (`compiler.c:4764-4790`;
   `codegen_async.c:7834-7838`), and NOT the shape `docs/backlog-done.md`
   ~2380 recorded as a divergence (every armed defer before any join,
   measured and reverted) — that shape was wrong on the return edge for the
   same reason it would be wrong here.
3. **Task-level defers after the last join.** Then the chain ends.
4. **Settle after the chain.** `velo_promise_break` (or the DEC-DC-4 fail)
   comes after the defers, so a parent's `await` observes the child's
   outcome only once its cleanup is complete and a faulting defer can still
   turn the outcome into a fail. The nursery's `outstanding` count, which
   the parent's drain-join waits on, drops at task exit as today.
5. **Frees last.** `velo_lang_future_pool_free`, `velo_chan_pool_free`,
   regions, `velo_arena_fini` / `vm_state_fini` — #228 §4.1's obligation.
   No `SCOPE_REWIND` / `velo_arena_rewind` runs on the cancel edge, so a
   defer armed in a loop iteration reads that iteration's values intact
   (p13's `iter defer ran <i>` prints the CURRENT `i`).
6. **A fault inside a cancel-time defer** skips the remaining defers (the
   per-body `*velo__err` guard; the VM's `done:`), never a join; the task
   exits as a FAULT (DEC-DC-4).
7. **The give-up edge** (`velo_task_unwind_park` returning false in a
   cancel-join): no further defers run, the remaining scopes are abandoned,
   the pools and arena are leaked as today (DEC-DC-5).
8. **`errdefer`** on the cancel edge: DEC-DC-3.

## 6. Interactions

### 6.1 The Domain join on the way out
Covered by rule 2. The `UNWIND_BEGIN` placement that
`codegen_async.c:7972-7976` protects (a `fail` edge's join runs BEFORE the
unwind mark so a `cancel` still lands) is unaffected: a cancel-join is
already past the mark by definition — the task IS being cancelled.

### 6.2 Defers before the task-end frees (#228 §4.1)
Rule 5. The scoped rewind never runs on `return`, `fail`, `!` or cancel
(`bytecode.h:782-789`; `codegen_async.c:7478-7481`), so iteration values
are intact; an iteration that already exited popped its arming record, so
no chain head names it. The VM's `GEN_FREE` on `return`/`fail` is not
emitted on cancel: a cancelled task's generator husks live to
`vm_state_fini` (2235-2244), as #228 noted — a leak class, never a wrong
free.

### 6.3 A cancelled sync-called child (#383)
Natively the callee is a real task: its chain runs; the caller's await
raises `awaited task failed` and the caller takes a FAULT, so the CALLER's
defers do not run (#99 open). On the VM the callee is frames of the same
task: the cut phase runs exactly the CUT frames' chains and none of the
owner's (§4.5). Parity pin: the callee's defer prints, the caller's does
not, same stderr fault line. Through a chain of sync calls (`main` →
`mid()` → `inner()`, each with a defer), the VM runs the cut frames'
chains top first; natively each caller in the chain is an IMPLICIT OWNER
whose `velo__nursery[0]` holds the callee it called (§4.1's third
obligation kind), and its head joins that slot BEFORE its own defers — so
`inner defer ran` precedes `mid defer ran` on both backends. Without that
join kind native would run `mid`'s defers while `inner` is still
unwinding: a parity divergence, and a use-after-free for a borrowed
argument. Pinned by `_sync_call_cut_nested` (§7).

### 6.4 The await-time holder (#228 S2a)
Unchanged: a cancelled VM child breaks its future and the holder dies with
the cell (`result_holder_unconsumed`); the defers run before the break.

### 6.5 `errdefer` vs `defer` on cancel
DEC-DC-3. The exits are now four: ok, error (`fail`/`!`), fault, cancel.
`errdefer` is defined on the ERROR exit; a cancel is neither ok nor error
(DEC-FP-9: not a fault either). The chain either includes errdefer nodes
or skips them; nothing else differs.

### 6.6 Nested Domains
Rule 2 generalises to any depth: one join landing per scope, innermost
first, each resumable with its own state. `deadline × depth` on the
shutdown budget is unchanged from today's per-task stamping.

### 6.7 The shutdown-deadline give-up edge
Rule 7 / DEC-DC-5. An outer defer that ran while an inner scope's child was
still alive would be the use-after-free `docs/async-terminate.md` §8
refuses; skipping it keeps "the owner releases NOTHING a live child can
reach" literal.

### 6.8 Generator bodies
A generator body cannot park (`gen_body_reject_parks`), so a generator is
never the parked site; its consumer is, with the instance mid-stream. The
reference already says an abandoned generator runs no armed defers on
either backend (README ~6282-6286) — `break` abandons today without a
finalizer, and a cancel is a `break` the consumer did not write. The chain
of the consumer does not include the instance's defers. Natively the shape
declines anyway (a parking lazy-`for` body, p09). Residue, not a change;
a future generator-finalization epic would address `break` and cancel
together.

*Since gitea #568 S4 (DEC-568-1 (b), docs/generators-design.md §4.5):* a
consumer's own exit edge -- `break`, `return`, `fail`, `!`, a named
`break` / `continue` -- now CLOSES the abandoned instance, running its
armed defers and errdefers. A cancel (TERMINATE) still does not:
DEC-568-1 (iii) kept DEC-DC-8 (a), so "matching `break`" above no longer
holds, but the cancel rule itself is unchanged.

### 6.9 A fault inside a cancel-time defer
Rule 6 / DEC-DC-4. Natively the `*velo__err` guard on every body already
produces "skip the rest"; the joins are unconditional landings; the settle
reads the status. VM: `done:` plus the driver's cursor. The observable,
on both backends: the CHILD's fault record names the defer's line (which
natively needs the per-landing site stamp and the re-take after the chain,
§4.4 — today a defer body records no site at all), while the PARENT
reports what it reports on the return edge today (measured by the review:
`awaited task failed` at the await line for an awaited child, `a spawned
task failed` at the Domain line for an un-awaited one, rc 1) — never the
defer's line. `parity.sh` compares the stderr fault line, so the parent's
line is the pinned text and the child's record is pinned through the
VM-side `assert_fault_position` of the child's own run.

### 6.10 `with <file>` blocks, `Socket`s, channels
The close is a block defer, so it rides the chain: a cancelled task closes
its file. A `Socket`'s fd and a `Chan` are pool-owned and were already
reclaimed at task end; now a user-written `close(s)` in a defer runs
earlier, in the chain, and the task-end pool free meets a handle the
program already closed. That is not a new obligation: on every NORMAL exit
today a `defer: close(s)` runs at the return edge and the same pool free
follows in terminate, so the pools already tolerate it (a closed slot is
skipped, not closed twice). What is new is only that the cancel edge now
takes the same path.

### 6.11 A cancel that lands while READY (not parked)
A task at a coop-loop YIELD (`codegen_async.c:8856/9083`; `COOP_TICK`
`vm.c:6694-6705`) stays queued and meets TERMINATING at dispatch; its
resume point (the yield's state / the pc after the tick) is a table entry
like any park. A task cancelled BEFORE its first run resumes at state 0 /
pc 0, whose head is the chain end — nothing was armed. A spawned SYNC
child (#53b) is the same case.

### 6.12 The debugger and `kill`
A `kill` on a PAUSED task is a TERMINATE (`vm.c:8571-8581`); for a child
the chain runs as for any cancel, after `velo_lang_debug_stop_clear`. For
a TOP-LEVEL task (`main`, a module command) — which the shell's `kill`, a
supervisor TERMINATE and engine shutdown can all reach — whether the chain
runs is DEC-DC-9, decided for both backends together (§4.4's trigger
field). DAP sees ordinary line events from the landing bodies.

## 7. Pins and teeth

**Parity cases (`tests/lang_cases/codegen/`, `assert_codegen`), one per
park kind — the §2 probe set made into cases** with the loopback rules of
`docs/loopback-tests.md` (a `Chan[int]` ready signal instead of
`listen(0)`-and-hope where a peer is involved; a unique fixed port where
one is needed; `tools/check_loopback_ports.sh` gates it): `defer_on_cancel_
sleep`, `_recv`, `_accept`, `_sock_recv`, `_tls_handshake` (fixture certs,
`assert_codegen_tls_args_value`), `_await_nested`, `_select`,
`_nested_join` (pins the p08 shape: `kid block defer ran` exactly ONCE,
then `kid top defer ran`), `_send_full`, `_cancel_verb`, `_loop_iteration`
(prints the current `i`), `_owner_in_join` (p14), `_sync_call_cut` (#383:
callee defer prints, caller's does not, `assert_fault_position` on the
call line), `_sync_call_cut_nested` (`main` → `mid` → `inner`, two
defers: absolute order `inner defer ran` / `mid defer ran`, §6.3),
`_escape_join_vm` / `_escape_join_native` (a `return`/`break` out of an
inner Domain whose child is slow, the OUTER deadline expiring while the
task is parked at that escape join: the block defer prints exactly ONCE
and BEFORE the outer defer — the B1 shape), `_errdefer` (per DEC-DC-3),
`_fault_in_defer` (DEC-DC-4: the first defer faults, the second does not
run, every join still runs; the parent's await raises `awaited task
failed` at the await line as on the return edge, and the child's own fault
record — pinned VM-side with `assert_fault_position` — names the defer's
line), `_fault_in_defer_unawaited` (the same child NOT awaited: the owner's
block raises `a spawned task failed` at the Domain line, rc 1 — the
DEC-FP-9(a) amendment made visible), `_order_two_scopes` (absolute printed
order: inner defer, inner child settled, outer defer).

**ASan leak pin:** `tls_cancelled_handshake_no_leak` — a server that
accepts and never handshakes, a client cancelled inside `handshake_tls`
with `defer: close_conn(tc)` / `defer: close_context(ctx)` — run under
`codegen_parity_asan` (native, instrumented) and `asan_runtime_tier` (the
VM under ASan via `test_lang_codegen`'s VM arm / `test_lang_vm`); LSan must
report zero leaks where today it reports the 392 allocations of #154.

**Emission / bytecode pins:** native — the `velo__cl_<k>` / `velo__cj_<s>`
landings exist once each, the `switch` has one `case` per state, a park
inside a Domain maps to that scope's join landing, the drain-join state
maps to the join and NOT the block's defers; VM — the op-string pin for a
two-scope task's chain (`…CANCEL_JOIN 1 … CANCEL_JOIN 0 … CANCEL_END`) and a
`cancel_heads` table row per park kind.

**Byte-identity proof** for every slice: with the chain emission forced
off, `--emit-c` / `--emit-module` byte-identical over the 2711-program
corpus; live, every differing program emits a chain; checked-in
`modules/*/*.gen.c` regenerated with `tools/check_gen_fresh.sh --fix`
where a module has a defer.

**Teeth (each a plant in a `tools/scratch_copy.sh` copy, run through
`tools/teeth_run.sh`):**
- chain emission removed → every `defer_on_cancel_*` case prints nothing
  from the defer (the §2 baseline);
- the head read from the compilers' LIVE stacks instead of the explicit
  site triple → `_escape_join_*` prints the block defer TWICE and
  `_nested_join` runs the outer defer before the inner join (the B1
  plant);
- the implicit sync-call nursery dropped from the head → `_sync_call_cut_
  nested` prints `mid defer ran` first natively;
- the drain-join's head mis-set to the block's defers → `_nested_join`
  prints the block defer TWICE;
- the per-scope order inverted (join before defers, or outer defers before
  the inner join) → `_order_two_scopes` fails on absolute order;
- the settle moved before the chain → `_fault_in_defer` reports a broken
  future instead of the fault;
- `emit_park` bypassed at one VM park site → the Debug assert in the driver
  fires on that case;
- the cut floor set to 0 → `_sync_call_cut` prints the caller's defer;
- the S0 checker ban neutered → q02 compiles again (a VM-only case pins the
  rejection text).

## 8. #400: can #154 land first?

Yes, and it should. #400's concern is a FOURTH hand-written copy of
exit-edge logic (checker, VM, native gate, native sync, native async
already disagree in #183/#383/#387/#391/#393/#394). This design adds no
exit-edge logic: a park is not an exit edge, the table is written where
PARKS are emitted, and the chain's contents are read from the per-scope
floors the exit edges already maintain (`entry_n_defers` /
`domain_marks[]`) — the one thing the cancel edge needs from the exit-edge
layer is the thing that layer already exposes. The runtime-mask
alternative (§4.4) is the one that WOULD have added edge logic (a disarm
at every escape-edge join), which is a second reason to reject it.

What #154 produces is also the artefact #400 asks for first: "one
representation of a statement's exits with their ordered obligations",
materialised out of line, once per task. #400's first migration step can
retarget the inlined `return`/`fail`/`!` copies onto the same landings
(a return becomes "store the value, jump to the chain head for this
position with join-not-cancel-join") and delete `emit_defer_bodies_range`'s
copies, one edge kind at a time, byte-identity-provable natively and
parity-pinned on the VM — exactly its stated method. S1's shared cancel
plan (`velo_lang_cancel_plan`, §4.6) is the seed of that layer: the
obligation tree over the checked AST, consumed by both backends.

Waiting for #400 would hold a ruled leak fix (and the TLS deadline use
case, the ordinary one) behind a 0.2.0 design round; folding #400's layer
into #154 would make the riskiest slice (the VM driver and the cut) carry
a representation change at the same time. Recommendation: #154 on this
design now; #400 consumes S1's plan and the landings.

## 9. Slice plan

| slice | what | both? | est. |
|---|---|---|---|
| S0 | Checker: a WAIT inside a `defer:`/`errdefer:` body is a compile error (DEC-DC-1): a wait on another task, on time, on a socket or on TLS — `sleep`, `await`, `select`, `spawn`, `with Domain`, `cancel`, `recv`, a bounded `send`, `accept`/`sock_recv`/`sock_read`/`sock_write`, the TLS parking natives, a complex `@extern`, and a CALL to a task that (transitively) does any of these — the last needs a transitive "callee parks" walk the checker does not have today (`gen_body_reject_parks` is DIRECT forms only, §3.7; the walk is a fixpoint over the call graph like return-type inference, written once and reused by the generator rule); FILE I/O is NOT banned (`write(f, ...)` is in the corpus and is a blocking call natively; the VM driver resumes an in-landing `IO_WAIT` at its saved pc, never at the chain head). Rejection pinned in `tests/lang_cases/typecheck.velo`; README "defer may not wait"; the native gate's decline becomes unreachable and stays as a belt | checker | 0.75 |
| S1 | `velo_lang_cancel_plan` (`src/velo/lang/cancelplan.c`): per task the defer/scope obligation tree, chain-head query per park/call node, `--dump-cancel-plan`; `test_lang_cancelplan` rows over the §2 shapes; no backend consumer; `--emit-c` byte-identical | front end | 1 |
| S2 | NON-OWNER chain, BOTH backends in one slice: native `cg_note_park_head` at every `user_state` site (explicit triple), the per-state `switch`, the landings with the restored emitter context and per-landing site stamp, the trigger field, the DEC-DC-4 settle; VM landings after HALT, `CANCEL_END`, `emit_park` + `cancel_heads` keyed on the park pc with the uniqueness assert, the single-frame driver before `lang_vm_cleanup_join`, the finish's fault-over-cancel settle. Parity (`assert_codegen`, both backends from the first commit): sleep / recv / accept / sock_recv / tls / send_full / cancel_verb / loop_iteration / fault_in_defer / fault_in_defer_unawaited; the TLS ASan pin on both arms; emission + bytecode pins; teeth | both | 2.5 |
| S3 | OWNERS, both backends: per-scope cancel-join landings with reserved native states and `CANCEL_JOIN` on the VM, the multi-frame driver, DEC-DC-5's give-up edge, the explicit-triple heads at both Domain-join sites (B1); parity await_nested / select / nested_join / owner_in_join / order_two_scopes / escape_join_vm / escape_join_native; `modules/*/*.gen.c` regenerated; teeth (the live-stack plant) | both | 2 |
| S4 | The #383 CUT and the implicit sync-call nursery (§4.1's third kind), both backends: the VM cut phase with the `open_depth` floor and the `done:` hand-off; the native implicit-owner cancel-join landing; parity sync_call_cut / sync_call_cut_nested; fault-position pins | both | 1.5 |
| S5 | Docs: README runtime-faults/cancel text ("a cancelled task runs its active defers, innermost scope first, then joins"), the #383 paragraph, `src/velo/lang/stdlib/tls.velo:249-260` (the "A CANCELLED PARK LEAKS THE SESSION" note), `docs/classifier-app-design.md` ~1507-1521 (the DEC-C16-3 addendum), `docs/scoped-pools-design.md:894` ("Today `defer` does not run on cancel"), `docs/async-terminate.md` item 12 and the stale "declines" lines, `docs/lang/error-model.md`'s four-exit table, NEWS; #99 comment with §10 | docs | 0.5 |

**S0 as built (gitea #154 S0, `src/velo/lang/typecheck_defer.c`).** A post-pass
of the RECORDING check (after every body and clone; it reads `resolved_decl`,
`rtype` and the operator-dunder rewrites), so it runs on every backend's path
and `--check`, not under the test-only `velo_lang_typecheck`. The transitive
walk is plain call-graph REACHABILITY with a per-defer visited set (a revisit
is "already explored", so recursion needs no special case — unlike the
escape discipline's path proof); a METHOD call resolves on the receiver's
recorded struct, a PROTOCOL/SUM call fans out to every method of that name,
a struct CONSTRUCTOR walks its field defaults,
and a FUNCTION-VALUE call fans out to every task the program names as a value
plus every lambda (conservative, named in the message; filtering by the
callee's function type is a possible later tightening).
`retarget_calls` now repoints a generic call's `resolved_decl` at its clone
on the recording check, so the walk reads the clone's stamped body on the
FIRST check (before, only a backend's re-check caught a wait behind a generic
callee). Decisions beyond this
table: a `coop` loop and `for v in ch` are waits (a yield / a channel park is
a resume point); a `send` is a wait iff the program mints a bounded
`Chan(N)` anywhere (the C backend's own latch — capacity is not in
`Chan[T]`; BOTH backends park a send on a full bounded channel — the VM's
`CHAN_SEND` re-runs at pc-1 after a `VM_OUTCOME_CHAN_RECV` park, despite the
opcode table's stale "never blocks"); `connect`/`listen`/`sock_send` and non-parking `@native`/
`@extern` calls (`close_conn`) stay legal with file I/O (they block, they do
not suspend); the implicit sub-VM dunders (`__str__`, a set's
`__hash__`/`__eq__`) cannot park at all (they fault), so they need no rule.
Corpus sweep: zero new rejections over every `tests/lang_cases` block,
`examples/`, `apps-velo/`, `modules/` and the stdlib.

**S1 as built (gitea #154 S1, `src/velo/lang/cancel_plan.c`,
`include/velo/lang/cancel_plan.h`).** `velo_lang_cancel_plan_create(program,
decl)` (it allocates, so `create`/`destroy` rather than §4.6's bare name)
returns per body two tables: OBLIGATIONS (a `defer`/`errdefer` node, a
`with Domain()` scope's cancel-join, and one CALL_JOIN per call to a parking
callee — §4.1's third kind) each with a `prev` link (the chain edge, always
to a lower index), and PARK POINTS keyed `(node, joining_scope)`, each with
its `head`, the explicit `(defer_top, scope_depth, joining_scope)` triple, a
`call_join` (the NATIVE head when set; the VM head is always `head`, since
the callee frames' chains run first) and a native/VM `backends` mask. The
heads come from one AST walk in evaluation order, never from a backend
stack; the two join kinds take theirs from the SCOPE (its join, whose `prev`
is the scope's entry), so a join after a block's defers ran never lists them
again. What a CALL parks on is S0's walker, not a second copy: the walker
moved behind a private query (`src/velo/lang/waits.h`, `velo_lang_waits_call`)
with three MODES that differ only at the leaves — CHECK (S0's rule,
unchanged), NATIVE (CHECK minus `accept_tls`/`connect_tls`, which take a
native label but never store `user_state`) and VM (NATIVE minus every
TLS position, plus a comprehension over a File under the pipe latch; file I/O
and a `for` over a File park on both backends only under that latch, and
without it both wait in place); in the backend modes a call into a GENERATOR is no wait either
(DEC-DC-8). A coop loop's yield is keyed on its body block, so a `coop for`
over a channel keeps both parks under distinct keys. One key may stand for
several VM emission sites — a defer body's inlined file I/O, and a `!`'s
escape join, emitted once per error variant. Not in the plan by
construction: the native terminate-phase unwind join and an implicit
owner's end drain — both run after every armed defer already ran, so their
head is the chain end. A park inside a defer body (file I/O only) heads at
that defer's `prev`, whichever copy is running; a lambda body is its own
frame (head = end). Generator bodies: "generator, never parks" (DEC-DC-8): no CANCEL
chain (a generator's fault runs its fault chain, §10).
`--dump-cancel-plan` prints it (`park: <decl>@<line>:<col> <kind>
[top/depth/joining]: <chain>`). MEASURED agreement with both backends at
2f91e449+S1: every park class against the VM's park opcodes per compiled
chunk — 17171 functions over every `tests/lang_cases` block plus 1424 over
`examples/` and `apps-velo/`, 0 mismatches — and the native park count
against the `user_state` writes of every emitted run function — 4322 tasks
over the lang cases plus 334 over `examples/`/`apps-velo/`, 0 mismatches
(the census found the two non-waiting TLS ops and the untimed socket write,
now excluded). The corpus holds neither a `coop for` over a channel nor a
`!` over a multi-variant union inside a Domain, so the census could not see
those two shapes; the review found both and they are pinned as cases
(`cp_coop_chan_for`, `cp_multi_err`), as is the TLS exclusion (`cp_tls`). `test_lang_cancel_plan` pins the §5/§6 shapes as exact text
and re-runs that cross-check per case. Notes for S2: (1) a parameter
default is not walked — the VM compiles it into each CALLER's chunk, so a
park in one has no single body; none exists in the corpus; (2) S0's CHECK
mode still bans `accept_tls`/`connect_tls` in a
defer body although neither backend suspends there (every `sock_write` parks
since gitea #1972) — harmless over-strictness
today, a one-line widening if a cleanup ever needs one; (3) the native
emitter's park sites read `(node, joining_scope)` from the plan: a site
whose node the walk does not visit (none known) is the emission assert's
job (§4.4).

**S2 as built (gitea #154 S2).** THE BOUNDARY RULE, one copy for both
backends — `velo_lang_cancel_plan_run_head` (`cancel_plan.c`): a park runs its
chain only when the whole chain is defers / errdefers — not a SCOPE_JOIN or
ESCAPE_JOIN park, not inside an open Domain (`scope_depth > 0`: its defers sit
above a cancel-join), not a CALL park, not in a lambda. Every other park runs
NOTHING, exactly as before #154 — never a partial chain. The CALLEE side of a
sync call is held to the same line by each backend: on the VM only a task
suspended in its BOTTOM frame runs a chain (a callee is frames above it); natively
the callee is a separate task, so the sync-call spawn
(`lower_native_async_spawn_call`, `borrow_handles`) sets `velo__no_cchain` on it
— S4 removes both. MEASURED: no Debug assert fires over the whole suite; parity
over the 157 defer-bearing corpus programs moved only toward agreement.

- **Native** (`codegen_async_domain.c`): `cg_cancel_note` / `_note_none` at every
  resume-label site, keyed on the park's own node (the AWAIT node now reaches
  `emit_await_park_prologue` through its `call` parameter); `emit_cancel_chain`
  is lowered while the task's emitter context is still installed and placed at
  the TOP of `velo__terminate:` — before the first-wins fault-site take, so a
  faulting landing is the recorded site — under `sched_state == TERMINATING`
  (every task kind: DEC-DC-9 (a)). Placing it there rather than between the
  nursery sweep and the drain (§4.4) is exact for S2: at every head it runs, no
  child of the task is alive. A landing's statements SKIP on a latched fault
  and stamp their site, never jump (`lower_native_stmt`; since gitea #421
  every defer body stamps, not only a landing's, and the `in_cancel_landing`
  flag that restricted it is gone).
  `velo__cancelled` gains `&& status == VELO_SUCCESS` on a task with a chain
  (DEC-DC-4 (a)). An emission-time check: every resume state was noted
  (an assert until gitea #451; now a DECLINE in every build, below).
- **VM** (`compiler.c`, `vm.c`): `emit_park` keys each park opcode's RESUME pc
  (the op itself, or the next index for SLEEP / COOP_TICK / SELECT_WAIT — so the
  driver needs no per-opcode normalisation; adjacent parks that would share a
  key share a chain, asserted); `emit_join_park` keys a DOMAIN_JOIN as owing
  nothing; `compile_cancel_landings` compiles one landing per live obligation
  after HALT, the chain end being that HALT (which returns the frame — no
  CANCEL_END needed for one frame; S3/S4 add it). `lang_vm_cancel_chain` runs
  from both unwinds before `lang_vm_cleanup_join`, on the TERMINATE edge only,
  at most once, resumable across a landing's file-I/O park; `no_park` keeps
  the debugger out of a landing; a stopped (paused) task runs none. A faulting
  landing sets `cchain_faulted`, which clears the child's `cancelled`.
- **Found and fixed beside it:** natively, the TOP-LEVEL walk of an async task
  had no fall-off-end edge, so a body ending without `return` dropped its
  task-level defers while the VM ran them (`native_fall_off_defers_after_park`).
- **The #154 leak:** a client cancelled inside `handshake_tls` — before S2
  LSan reported 118472 B in 392 allocations on BOTH backends; after, zero
  (`defer_on_cancel_tls_handshake`, run by `codegen_parity_asan` with the
  fixture pair and by the ASan tier's `test_lang_codegen`).
- **Not in S2:** select / await parks are always inside a Domain (S3); a
  debugger breakpoint inside a cancel-time landing does not stop; and,
  deviating from §6.12, a `kill` on a debugger-STOPPED task runs no chain (it
  is suspended at a breakpoint, not at a keyed park).
- **Implemented but UNPINNED residue:** DEC-DC-9 (a)'s top-level TERMINATE
  (every case cancels a child; nothing in the suite TERMINATEs a parked
  `main`), and the VM driver's resume across a landing's own file-I/O park
  (reached only when a cancel-time `write` hits WOULDBLOCK). Both are designed
  and reviewed, neither is exercised by a test yet.

**S3 as built (gitea #154 S3).** THE BOUNDARY moves in its one copy,
`velo_lang_cancel_plan_run_head`: a chain may now hold SCOPE_JOIN obligations,
so a park inside an open Domain and a SCOPE_JOIN / ESCAPE_JOIN park run their
chains. Still S4's, and still running nothing: a CALL park (and so a CALL_JOIN
on a chain, which by construction cannot occur), a lambda frame, and a
sync-call callee (`velo__no_cchain` natively, the single-frame driver on the
VM).

- **Native** (`codegen_async.c`). The chain STAYS at the top of
  `velo__terminate:` rather than moving between the tail's sweep and drain
  (§4.4): when a live obligation is a scope join it carries its OWN entry
  sweep — `VELO_TASK_UNWIND_BEGIN`, then `velo_nursery_cancel` on every usable
  slot innermost first (§5 rule 1) — so it is self-contained and still runs
  ahead of the first-wins fault-site take (DEC-DC-4's site). A SCOPE_JOIN
  landing drains its slot and parks through `velo_task_unwind_park` on a
  RESERVED resume state of its own (`cg_cancel_reserve_joins`, after the body
  walk and before the resume dispatch is filled; `native_async_state_count`
  over-counts by the body's `with` count), resuming at its own label inside
  the chain; settled, it clears the slot's deadline and finis its nursery, so
  the tail's sweep/drain skip it. The GIVE-UP edge jumps to the chain end — no
  further defer (DEC-DC-5 (a)); the tail then re-signals (a no-op on an
  unwinding child), gives up at once (the budget is spent) and abandons, as
  always. An UNUSABLE nursery (`owner_id <= 0`, a failed init: its children
  run but never report) is the same give-up edge on both backends, never a
  skip — skipping would run outer defers under live children (review S2).
  A landing about to park first takes terminate's first-wins fault site and
  message (`emit_fault_record_takes`, shared with terminate's own take): the
  wake resets the thread-local slots, so a faulted defer landing ahead of a
  parking cancel-join would otherwise lose its record to a later, skipped
  landing's stamp (review S1 — invisible to parity today, since an explicit
  `await` does not adopt the child's record; it would surface with S4's
  adoption or a TERMINATEd `main`). The entry sweep signals only USABLE
  slots, as the tail's sweep always has; the VM's chain signals every scope,
  as `lang_vm_cleanup_join` always has (an existing asymmetry, copied). The join parks are keyed on the explicit pair (§4.3): the WITH and
  its slot at the fall-through join, the ESCAPING node and the scope's depth
  at each escape join (`emit_domain_drain_join` / `emit_domain_exit_joins`
  now receive the node) — S2's `cg_cancel_note_none` there is gone. The
  `velo__cancelled` snapshot of a chain task moves ABOVE the chain (a
  cancel-join parks, and the resumed chain no longer sees TERMINATING) and is
  cleared at the chain end when a landing faulted (DEC-DC-4 (a)).
- **VM** (`compiler.c`, `vm.c`, `vm_ops_async.inc`). One new opcode,
  `CANCEL_JOIN d` (appended to the async family: BREAK 141 → 142, COUNT 143):
  the landing of scope `d`, after the HALT — drain, park (`VM_OUTCOME_JOIN`,
  re-run on the wake) while children are outstanding, then pop the scope; no
  deadline, never a raised child failure (a cleanup join); an unusable
  nursery ends the chain (`cchain_unusable`), the native landing's twin. `emit_join_park`
  keys every DOMAIN_JOIN on (WITH | escaping node, depth) — the escape edge
  of a FALLIBLE generator pull (`for v in g()!` inside a Domain) on the pull
  site's `!`, as the plan walks it; a join the plan does not list is a site keyed
  on the wrong node — a Debug assert (the native twin's un-noted state is
  loud the same way; measured silent over the whole suite), in Release
  keyed as owing nothing, the pre-#154 behaviour, never a partial chain.
  `lang_vm_cancel_chain` signals every open scope at the chain's start and
  clears their deadlines, parks a CANCEL_JOIN through `velo_task_unwind_park`
  (the wake re-enters through the unwinding arm and re-runs the CANCEL_JOIN,
  never the head), and on give-up stops the chain; `lang_vm_cleanup_join`
  then joins (or abandons) whatever is still open. The cleanup join's
  "first pass" test is now its OWN once-flag (`scopes_cancelled`, shared with
  the chain's sweep), not `unwinding`, which the chain sets first. NO
  `CANCEL_END` and no multi-frame cursor: every scope a bottom-frame park sits
  in was opened by that frame, so one frame's chain names them all — the
  multi-frame cursor is S4's, for the cut's callee frames.
- **The order, measured** (single-core, both backends): the owner runs its
  innermost scope's armed defers BEFORE the children it just signalled get to
  run — they run their own chains while it parks in that scope's cancel-join
  — then the next scope out, then the task-level defers, then it settles.
  This is §5 rules 1-2 as ruled ("signal first, at once"; "per scope: its
  defers, THEN its join"); a scope's own defers are not ordered after its
  children's chains.
- **Pins** (`assert_codegen_out`, absolute stdout + parity): owner in await /
  select / its own fall-through join / after its block closed; nested
  Domains; a three-level owner tree under `d.cancel()`; escape joins on
  `return` / `break` / `fail` (errdefer included) / `!`; a fault in an
  owner's landing (remaining defers skipped, the join still runs, the
  future fails — `assert_fault_position_after`); the two S2 boundary cases
  now RUN (renamed `defer_on_cancel_owner_await` /
  `_escape_join_return`). Emission pin (`test_codegen_defer_on_cancel_owner_
  emission`): sweep before the head switch, the drain-join's head IS the
  join landing and the block defer has no landing at all, park → give-up →
  fini → next order, the snapshot above the chain. VM pin
  (`test_cancel_landings_vm_owner`): one `CANCEL_JOIN` per scope after the
  HALT, every DOMAIN_JOIN keyed to its own scope's CANCEL_JOIN, every await
  to a defer landing.
- **Not reachable in-suite: the give-up edge's behaviour.** On a single-core
  run every signalled child settles before the owner's next wake (a child's
  cancel-time chain cannot wait — S0), and the cancel-join drains before it
  asks the budget, so `velo_task_unwind_park` never returns false there with a
  child outstanding. It is pinned structurally (the emission pin's
  park → give-up-to-end order; the VM driver's arm is three lines beside it).
  The plausible real-world triggers, for whoever writes a behavioural pin
  (S5 or later): a child stuck in a `runtime="complex"` `@extern` job that
  does not return, or a cancel-time `write` hitting WOULDBLOCK on the VM;
  either needs a fixture the suite does not have.
- **Zero cost, measured.** `--emit-c` over 4875 programs (every
  `tests/lang_cases` block, `examples/`, `apps-velo/`, `modules/`) against
  the pre-S3 binary: 4806 byte-identical; the 69 that differ all emit a
  chain, and outside `velo__terminate:` (and the S2 member / sync-spawn
  writer) their only change is the resume dispatch's added `case` for a
  reserved cancel-join state. Checked-in units: all fresh.
- **Still unpinned residue:** DEC-DC-9 (a) for a top-level OWNER (nothing in
  the suite TERMINATEs a parked `main`).

**S4 as built (gitea #154 S4).** The slice boundary is gone:
`velo_lang_cancel_plan_run_head(plan, park, backend)` returns every park's
head, and the one backend difference is a CALL park's — natively its
`call_join` (the callee is a child the caller implicitly spawned), on the VM
the lexical `head` (the callee is frames above, whose chains run first). A
lambda frame owes nothing (head -1 by construction: a lambda body is an
expression) and the frames below it run theirs.

- **Native** (`codegen_async.c`). `velo__no_cchain` (member, sync-spawn
  writer, trigger) is GONE: a sync callee runs its chain like any cancelled
  child. A sync call's await park is noted through `cg_cancel_note_call`,
  which records the call's result-future local for its CALL_JOIN. The
  CALL_JOIN landing is `emit_cchain_join_landing` with `is_call`: a reserved
  resume state (`cg_cancel_reserve_joins`, now over `cg_cancel_ob_is_join`;
  the state over-count adds `native_count_user_calls`), the drain/park
  through `velo_task_unwind_park` on the slot the callee was spawned into
  (`cg_cancel_join_slot`: the plan's `scope` counts the scopes open at the
  call, so slot = scope - 1, or the implicit slot 0), the give-up and
  unusable-nursery edges as a scope join's — but it does NOT fini the slot
  (inside a Domain it is the scope's slot, closed by that scope's own join
  later on the chain; the implicit slot 0 is closed by terminate's tail), and
  it ADOPTS a fault the callee's chain raised (below). The entry sweep fires
  for a live CALL_JOIN as for a SCOPE_JOIN.
- **DEC-DC-4 across a sync call (the one reading S4 had to make).** On the VM
  the callee is frames of the caller's task, so a faulting cancel-time defer
  in a callee frame is the TASK's fault: the remaining defers of every frame
  are skipped, the joins still run, the future fails. Natively the call-join
  matches it by adopting the callee's failed future (`velo_cgfault_adopt`,
  the #183 rule the same call's uncancelled await applies; a cleanly
  cancelled callee BREAKS its future and is no fault —
  `!= VELO_ERROR_FUTURE_BROKEN`). The alternative — a call-join that never
  raises, like a scope join — would need the VM to isolate one frame's fault
  from the rest of its task and would lose the callee's record on the VM
  entirely; it was not taken. Pinned by
  `defer_on_cancel_sync_callee_fault_in_defer`.
- **VM** (`compiler.c`, `vm.c`, `vm_ops_async.inc`). CALL / CALL_VALUE /
  CALL_METHOD go through `emit_park`, keyed on the pc PAST the call (the
  caller frame's saved pc). Every chunk's landings end at ONE new
  `CANCEL_END` (BREAK 142 → 143, COUNT 144), compiled after the HALT —
  the HALT the S2/S3 chains ended on would RESUME a caller frame past its
  call. The driver is a MULTI-FRAME CURSOR (`lang_vm_cchain_advance`,
  `lang_vm_cchain_run`): top frame first, each frame from the head its saved
  pc keys; `CANCEL_END` marks the frame done and suspends to the driver,
  which joins any scope the frame still holds (a sync callee with a Domain
  and no `defer` has no plan at all — natively its terminate tail joins its
  scopes before its caller's call-join returns, so its children settle
  before any frame below runs a defer), pops it, and moves down to the
  floor. `CANCEL_JOIN d` counts `d` from the scopes the RUNNING frame opened
  (`open_depth == nframes`). A task whose frames owe nothing unwinds exactly
  as before (`vm_cchain_owes` is asked first).
- **The #383 CUT** (`vm_run_until_suspend`'s `done:` and entry, `vm_run_step`).
  When a cut's callee frames owe a chain, `done:` hands off
  (`VM_OUTCOME_CUT_UNWIND`) instead of discarding them; `vm_run_step` — the
  body path of both run_fns — runs the CUT phase: the same cursor with the
  floor at the cut scope's `open_depth`, parking like the BODY (an ordinary
  mailbox JOIN, as the native caller's await of the cut child is — not the
  shutdown budget, the owner is not being cancelled), signalling nothing (the
  expiry already cancelled every scope above the floor). Then `cut_relabel`
  makes the dispatch loop fault the owner at its call site exactly as the cut
  always did: "awaited task failed", and the owner runs NO defers (a fault
  exit, #99 open) — matching native, where the cut callee is a cancelled
  child that runs its chain before breaking the future the owner's await
  then faults on. A landing that FAULTS ends the phase with THAT fault as the
  owner's (no relabel): natively the callee's future fails with the record
  and the owner's await adopts it. A TERMINATE that lands during the phase
  takes the cursor over (`lang_vm_cancel_chain`, floor dropped to 0), so the
  owner frames' chains follow the callee frames' — natively the cancelled
  owner's chain begins with the cut child's call-join. The #383 checks (the
  sync-call poll and the cut mark) are skipped while a chain runs.
- **Interleaving residue (not pinned).** A SIBLING of a sync callee — a
  child spawned into the same scope as the call — is unordered against the
  callee's chain and the caller's block defers, and the two backends order
  it differently. Natively the call's CALL_JOIN drains the WHOLE slot it
  waits on (the callee's and its siblings'), so the siblings' cancel-time
  defers settle before the caller's block defer; on the VM the callee frames
  and then the caller's block defer run inline and the siblings run at the
  scope's CANCEL_JOIN (review-measured: native `sib / inner / mid block /
  mid top`, VM `inner / mid block / sib / mid top`; a plan-less owner frame
  between orders a grandchild and the callee oppositely too). The same
  asymmetry already exists on the uncancelled path (a sibling's and a sync
  callee's first prints come out in opposite orders, `parity.sh` DIVERGE),
  so S4's pins keep a sync callee's siblings silent. Both orders satisfy §5
  — no outer defer before an inner child settled; narrowing the native wait
  to the call's own future is the follow-up if the order ever needs to be
  identical.
- **Review fixes.** The native state over-count (`native_count_user_calls`)
  counts EVERY call — a method, protocol, constructor-default or
  function-value call reaches a parking callee too, and counting only task
  calls made the emitter assert (Debug) / decline (Release) on a sync
  method callee under a defer. And DEC-DC-4 holds through a DEFER-LESS
  frame: `task_has_cancel_chain` also answers true for a task with a sync
  call to a parking callee, so a caller that arms nothing still has its
  call's CALL_JOIN and adopts the callee's fault, as the VM's single task
  does (pins `_sync_method_callee`, `_sync_call_cut_method`,
  `_sync_callee_no_defer_between_fault`,
  `_sync_call_cut_no_defer_between_fault`).
- **Pins** (`assert_codegen_out`, absolute stdout + parity):
  `defer_on_cancel_sync_callee` (the S2 boundary case, now running),
  `_sync_chain_deep` (three frames), `_sync_callee_no_defer_between` (a
  plan-less frame between), `_sync_callee_owner` (the callee owns a Domain),
  `_sync_callee_fault_in_defer` (DEC-DC-4 across the call), and the cut:
  `_sync_call_cut`, `_sync_call_cut_nested`, `_sync_call_cut_owner`,
  `_sync_call_cut_fault_in_defer` — each with its fault position (the call
  line; the defer's line for the faulting one). VM-only:
  `defer_on_cancel_lambda_frame` (test_lang_vm). Emission pin
  `test_codegen_defer_on_cancel_call_join_emission` (no `velo__no_cchain`;
  drain → park → adopt → next, no fini); VM pin `test_cancel_landings_vm_call`
  (CALL keyed past the call to a defer landing; one `CANCEL_END`; no landing
  jumps to the HALT). **DEC-DC-9 (a) is pinned at last**:
  `defer_on_cancel_top_level_terminate`, TERMINATEd natively by
  `test_lang_codegen`'s SIGNAL_DRIVER and on the VM by a debug session's
  `velo_lang_debug_kill_debuggee` from its poll hook (`test_lang_debug`) —
  `main` parked in its block runs block defer, cancel-join, task defer.
- **Teeth** (each in a scratch copy, caged): the VM half neutered (the S3
  single-frame rule + no cut phase) fails 3 tests; the native half reverted
  to HEAD fails 4; a native head that skips the call-join (callee chain
  after the caller's) fails 3 on the order; dropping the cut phase fails the
  cut pins; dropping the native adoption fails the DEC-DC-4 pin.
- **Zero cost, measured.** `--emit-c` over 4890 programs (every
  `tests/lang_cases` block, `examples/`, `apps-velo/`, `modules/`) against
  the pre-S4 binary: 4592 byte-identical; 65 differ only by the removed
  `velo__no_cchain` member and trigger term; the other 233 are exactly the
  async tasks that make a sync call to a parking callee (with or without a
  `defer` — the review's defer-less-frame fix gives them all a chain), and
  every line they LOSE is a resume-state number or label inside
  `velo__terminate:` (the unwind join moving past the reserved call-join
  state) or the cancelled snapshot moving above the chain; what they gain
  is terminate-only chain code and the resume dispatch's case for the
  reserved state. Checked-in units: all fresh.

**#451 as built (after S5).** A sync call into a WRAPPER whose only park
position is an `accept_tls` / `connect_tls` — found by #160's httpclient —
aborted the native emitter (`emit_cancel_chain`'s `!missing`). The two
sides disagreed on what the wrapper IS: the plan's NATIVE mode dropped
both ops everywhere (they never wait), but codegen_classify.c's `node_has_async_impl`
counts every TLS kind, so natively the wrapper is a state-machine task and
the caller's call an implicit spawn + await — a resume state the plan did
not list. Fix, in the one walker: the NATIVE mode counts either op reached
INSIDE a callee body (`dw_native_position_in_callee`, which counts a
`reply` there too since #1638; the call itself
still stores no state), so such a call is a NATIVE-ONLY CALL park with its
CALL_JOIN; the VM, whose frames never suspend there, lists none. The two
backend modes are therefore no longer nested (waits.h), each consumer reads
only its own `backends` bit (`cg_cancel_note`, `emit_park`), and the
cross-check accepts a native-only park of the CALL kind alone. The belt: an
un-noted resume state now DECLINES the task (`CG_DECLINE`, every build)
instead of asserting — a guessed chain runs the wrong defers, an empty one
skips them. Sweep (parity, both backends, with defer / errdefer / a nested
wrapper / inside a Domain): wrappers around `sleep`, `recv`, `accept`,
`sock_recv`, `sock_read`, `await`, `select`, `handshake_tls`,
`read_tls[_bytes]`, `write_tls[_bytes]` already agreed; `connect_tls` /
`accept_tls` were the only gap. Pins: `cp_tls_wrapper` (plan text +
both-backend census), `defer_on_cancel_tls_wrapped_begin`,
`_tls_wrapped_handshake`, `_tls_wrapped_begin_in_domain` (absolute output;
`codegen_parity_asan` runs them under LSan with the fixture pair).

Total ~8 slices (S0 0.75 + S1 1 + S2 2.5 + S3 2 + S4 1.5 + S5 0.5). The
backends move in LOCKSTEP inside every slice: an `assert_codegen` case
diffs native against the VM, so a native-only slice could not carry one,
and shipping cancel-time defers on one backend for several commits is
exactly the silent-divergence class this project forbids
(`docs/fault-propagation-design.md` §5; CLAUDE.md). If S2 proves too big
for one review, the fallback is to land native chain emission behind an
emitter flag that stays OFF (emission pins only) and switch both backends
on together in the VM commit — never native on, VM off. S0 first because
every later slice's no-double-run argument leans on it. S1 before S2 so
native and VM consume one plan rather than two walkers that must then be
reconciled.

## 10. How the design extends to the PANIC half (#99; S1 landed)

If #99 were ruled "yes", the fault edge is the cancel edge with a
different trigger: the resume point of a fault is the statement that
faulted, which is a position the compiler knows (natively every fault bail
is `goto velo__terminate` from a site with a known `n_eu_defers`; on the VM
`done:` has the faulting pc). The chain heads would be recorded at every
FAULT SITE as well as every park (natively: a `velo__fault_head` field set
beside `velo_cgsite(N)`; VM: `cancel_heads` keyed on the fault pc, or the
`site` already recorded), the driver entered from the fault arm with
"skip defers after the first faulting defer" already in place (rule 6),
and the settle as a FAIL with the original fault, not the defer's. The
fault-latch save/clear/restore #99 names is what lets a defer body run
under a latched `*velo__err`: the per-body guard would read a saved copy.
Nothing in §4-§5 would change; only the set of resume points grows.
Deliberately NOT designed here: whether a defer should run under a bug at
all (the reference's "a panic unwinds nothing", README ~6326), and the
supervision-restart interaction.

### S1 as built (#99, ruled DEC-99-1: errdefers run too; DEC-99-2: the original fault wins)

- **The head of a fault** is the FAULT PLAN's `armed` for the faulting
  statement / head (fault_plan.h): the obligation armed last in the frame
  there (a DEFER node, or a Domain WITH for its cancel-join), read off the
  one walk (plan_walk.h's site callback carries it). Inside a defer body it
  is what was armed before that defer. Both backends map it into their own
  cancel plan by node (`velo_lang_cancel_plan_ob_of`).
- **VM:** the compiler notes, per statement, the head from each pc on
  (`fault_heads`, one row per range, resolved to landing pcs after HALT);
  the landings are the cancel chain's, made live for fault heads too. A
  fault leaves its frames in place (`done:` saves the top frame's pc), and
  the cancel driver runs in FAULT mode (`cchain_fault`): every frame top
  first from its fault-head row, the original status and diag saved and
  restored, a landing's own fault dropped and the chain continued at the
  next landing (each landing's pcs head at its `prev`).
- **A fault inside an exit edge** (a defer body run by `return` / `fail` /
  `!` / `break` / `continue` / a block's fall-through, a Domain join that
  raises a failed child, a generator close-time defer) owes what that edge
  has not run yet and then everything still armed outside it: the exit
  plan's `fault_next` per obligation (exit_plan.h) — a chain obligation's
  cancel-chain predecessor (so an errdefer the ok edge skipped runs on the
  fault, DEC-99-1), a loop-structural one's next chain obligation or the
  edge's floor. A fall-through defer outside an exit edge owes its chain
  predecessor the same way. The finished part of the edge never runs again,
  and a Domain block's join comes before any defer outside the block (a
  defer outside must not close what a live child still uses). The VM notes
  the fault head per obligation (`emit_one_defer`, `emit_join_park_owing`,
  the GEN_FREE close); native follows each edge defer body with an owed
  bail (`lower_owed_fault_bail`: the sync inline cleanup from the owed
  defer, or `velo__fhead` = the owed obligation), and the drain-join's two
  bails owe the join itself (before it) and what follows it (a failed
  child, raised once the scope is closed).
- **Native, a sync body** (a helper, a method, a sync `main`): the bail
  inlines every armed defer and errdefer (the emitter's own armed stack,
  the one every exit edge reads), each under a cleared latch and followed by
  `velo_cgfault_drop`, then restores the fault. A faulting `return` / `fail`
  value leaves through the same edge.
- **Native, an async run with a plan:** the bail stores the head in
  `velo__fhead` (obligation + 1); terminate enters the cancel chain's
  landings in fault mode ahead of the cancel entry (the original record
  taken first, the latch saved in `velo__fsave`, every open nursery
  signalled), and the chain's end restores the fault.
- **Nested runs.** A SPAWNED generator is a task: its fault runs its own
  chain (gitea #1061; the generator's cancel plan holds its obligations,
  though it never parks). A PULLED or eagerly collected generator, a
  delegated one, and a dunder the runtime calls run their own frames' chain
  before the fault reaches the frame that pulled or called them (gitea
  #1060): the VM's `vm_nested_fault_chain` from `gen_run` and the dunder
  sub-VMs, natively the step's `emit_gen_fault_leave` and the sync arm of
  `lower_fault_defers` (a dunder is a plain method there). Innermost first,
  so the consumer's defers run last.
- **Pins:** `tests/lang_cases/codegen/40_defer_on_fault.velo`
  (`test_codegen_defer_on_fault`), every block context, absolute stdout and
  the original fault's position on both backends; the exit-edge rows
  (`defer_on_fault_domain_*`, `_sync_return_edge`, `_async_return_edge`,
  `_loop_break_floor`, `_in_exit_defer`) pin that each obligation runs once.
- **Ordering note:** a fault signals every open scope as it enters the
  chain (§5 rule 1), so in nested Domains an outer child's cancel-time
  defer may print before the outer block's own defer, on both backends
  alike; that is the design, not an ordering bug.
- **Not pinned:** a TERMINATE arriving while a fault's chain is parked at a
  scope join. The chain takes the unwind mark before it parks (native
  `emit_fchain_entry`, the VM's `unwinding`), as a cancel's does, so a second
  TERMINATE is ignored; a deterministic schedule for it needs a child that
  cannot be cancelled promptly, which a single-core run does not give.

### S2 as built (#99, DEC-99-3: a fault position is a moved-handle exit)

- Every statement the checker visits (but a `defer` being armed) records a
  pending FAULT exit for each armed defer / errdefer that reads a handle
  moved into a spawned task (`flow_fault_at`, the cancel edge's record with
  `fault` set; not inside a defer body, a lambda or a generator).
  `tc_check_cancel_moves` resolves it against the shared fault plan: the
  statement's row heads the cancel chain at its `armed`, and a defer on
  that chain is an error naming the move and the faulting line.
- So a defer may not read a moved handle anywhere between the move and the
  statement that revives it — the revive itself included, since its value
  is evaluated (and may fault) before the name is rebound.
- **#861: only a statement that MAY fault is a position.** The one rule is
  `velo_lang_fault_stmt_may_fault` (fault_plan.h; native reads the same
  rule for its head stamps and to drop the fault jump after a leaf statement
  that cannot fault): `pass` / `break` / `continue`, an `if` / `elif` /
  `while` whose condition is a name or a scalar comparison / logical /
  wrapping-arithmetic combination, a `return` of nothing or of such a
  scalar, a binding or `=` / `+=` / `-=` / `*=` of such a scalar to a scalar
  name, and a `=` of a handle name to a handle name cannot fault; everything
  else may (a call — any callee statement, the VM's call-depth limit — an
  allocation, out of memory included, so `g = stdin()` still counts). The
  rule holds on the VM because the VM reserves a frame's whole operand
  depth when the frame is entered (DEC-861 (a)): the compiler's kind walk
  records each chunk's deepest span (`velo_chunk_t::max_depth`, plus
  `landing_depth` for the cancel / fault landings), `vm_frame_need` is
  reserved at the entry frame, every CALL / CALL_VALUE / CALL_METHOD and a
  generator resume, so an out-of-memory surfaces at the call (already a
  position); the dispatch loop only checks the headroom, and a breach (a
  walk undercount) aborts in every build rather than growing or faulting
  mid-frame. The Debug lane checks every executed pc's span against
  `max_depth`. Every other way the VM faults inside these shapes is an
  internal-invariant error (a bad scope slot, a bad opcode) or the
  compile-time macro step budget, whose run has no engine and so no
  `spawn` to move a handle. An
  exit additionally counts when its edge runs a defer body or a generator's
  close (`velo_lang_exit_plan_runs_code`): a fault there owes the rest of
  the chain, errdefers the ok edge skipped included. A scope join's fault
  is not counted: it runs a subset of what a cancel at that join runs, and
  the join is a cancel park already resolved. A loop's next-pass head is a
  fault position under the back edge's state. Census: the five #758/#799
  rows whose window holds only such statements (revived from a handle name)
  are accepted again; the call row and a `stdin()` revive stay refused.

## 11. Risks

- **The VM driver is the riskiest piece** (S2-S4): a new execution mode in
  `vm_run_until_suspend`, resumable across parks, entered from three arms
  (top-level unwind, child unwind, the cut). Mitigations: S1's plan makes
  the contents data; the driver is one function with a cursor struct; the
  Debug table assert; every S2 case is already a native-side oracle.
- **State-count drift natively**: a cancel-join state per scope joins the
  park count; `node_count_escape_joins`-class desync aborts loudly on the
  park-count assert (CLAUDE.md's "park-count check"), as #42b's miss did.
- **Checked-in generated C** (`modules/*/*.gen.c`): any module with a
  defer changes; `echo_module_generated_fresh` catches a stale unit.
- **Ordering vs. the observed output of existing cases**: no existing case
  observes a cancel-time defer (there are none), so no printed order
  changes; `native_domain_cancel_await_raises` and the #383 cases keep
  their outcomes (a broken future / `awaited task failed`), only with
  cleanup now run first.
- **S0 could reject a user program** that parks in a defer body on the VM
  today. The corpus has none; the diagnostic names the construct and the
  rule.
- **Deadline × depth** of the shutdown budget now also bounds per-scope
  cancel-joins — the same per-task stamping as today, no new budget.

## 12. DEC list

**DEC-DC-1 — a park inside a `defer` body.** (a) BAN WAITS at the checker
(both backends; a wait on another task / time / a socket / TLS, including
transitively through a call — the §9 S0 list; the corpus has zero; native
already declines; makes the no-double-run invariant total and the chain
straight-line between joins) and CARVE OUT file I/O (`write(f, ...)` /
`read` in a defer stay legal: a blocking call natively, an `IO_WAIT` park
on the VM that the driver resumes in place, never at the head — the
corpus has these); (a') ban every park including file I/O (simplest
invariant; rejects two corpus cases and a common cleanup shape — writing a
trailer or a log line in a defer); (b) keep allowing waits on the VM and
treat a park inside a landing body as a nested unwind point (a second
table level; native stays declined; the two backends keep differing in
what they accept). **Recommend (a).**

**DEC-DC-2 — the cancel record.** (a) the RESUME-POINT TABLE + landing
chain (§4: zero uncancelled-path cost, O(defers+scopes) code, touches park
emission only, no edge logic; measured alternative costs in §4.4/§4.5);
(b) a RUNTIME ARMED MASK (native `uint16_t` field, VM `DEFER_ARM`/
`DEFER_DISARM` opcodes + a frame field; one landing per body dispatched on
mask bits; a hot-path store/opcode per arm and a disarm at every
escape-edge join — the edge-logic copy #400 warns of; measured +2 ns/pass
-O0 native, ~35 ns/pass VM Debug); (c) a runtime DEFER STACK with the exit
edges rewritten to pop it (Go's model; removes the inlined copies but IS
#400's layer, too big for #154). **Recommend (a).**

**DEC-DC-3 — does `errdefer` run on cancel?** (a) NO: cancel is not the
error exit; `errdefer` keeps meaning "`fail`/`!` left this block" (DEC-FP-9's
spirit: a cancelled child is not an error); (b) YES: cancel is a
did-not-complete exit and `errdefer` exists to undo partial effects (a
half-written file cut by a deadline is exactly its use case). Note the
caller CAN tell the two apart — a `fail`ed child's error arrives as a
matchable VALUE (`match await a: case Boom(c)`, `tests/lang_cases/
vm.velo:762`) while a cancel arrives as a broken-future fault — so the
argument for (b) is the partial-effects one alone, not caller symmetry.
**Recommend (b)**, with the reference text "errdefer runs on the error exit AND on
cancellation; not on the ok exit" — and note it is a one-line change in
the chain builder either way (include errdefer nodes or not), so the
ruling does not affect the slice plan.

**DEC-DC-4 — a fault inside a cancel-time defer.** (a) the FAULT WINS: the
remaining defers are skipped (every join still runs), the fault line is
reported at the defer's position, the task's future FAILS with it (the
parent's await raises either way; the stderr line now names the bug);
(b) cancel wins: the fault is swallowed, the future breaks as for a clean
cancel. **(a) AMENDS DEC-FP-9(a)** (`docs/fault-propagation-design.md:
381-388`: "cancelled-wins at the child ... so `d.cancel()` and deadline
expiry never manufacture a scope fault"): under (a) a deadline-cancelled,
UN-awaited child whose cleanup faults reports FAIL, and the owner's Domain
block then raises `a spawned task failed` at the Domain line (rc 1, the
return-edge behaviour the review measured) — a deadline can now fault the
owner, but only through a BUG in the child's cleanup, never by itself.
Pinned by `_fault_in_defer_unawaited`. **Recommend (a)** with DEC-FP-9(a)
amended to "cancelled-wins at the child unless the child's cancel-time
cleanup itself faults" — hiding a bug in cleanup is the worse failure, and
it is what the return edge already does with a faulting defer.

**DEC-DC-5 — the shutdown-budget give-up edge inside a cancel-join.**
(a) run NO further defers; abandon the remaining scopes; leak pools and
arena as today ("bounded shutdown, not bounded cleanup"; an outer defer
could free what a still-live inner child reaches); (b) run the remaining
defers anyway (they are user code that may not touch children's memory —
but nothing proves it). **Recommend (a).**

**DEC-DC-6 — the shared cancel plan (S1).** (a) ONE front-end function
`velo_lang_cancel_plan` over the checked AST, consumed by both backends
and the trace (escape.c's pattern; the seed of #400's layer); (b) each
backend derives the chain from its own existing defer/domain stacks (less
new code now, two derivations to keep in step, nothing for #400 to
inherit). **Recommend (a).**

**DEC-DC-7 — #400 sequencing.** (a) #154 lands first on this design; #400
consumes S1's plan and the landings; (b) #154 waits for #400's exit-edge
layer; (c) #154 includes #400's layer. **Recommend (a)** (§8).

**DEC-DC-8 — abandoned generator instances on cancel.** (a) unchanged: no
instance defers run on cancel, matching `break` (the reference's rule;
natively unreachable today); (b) run the instance's armed defers on cancel
only (a cancel-only generator finalizer, diverging from `break`).
**Recommend (a)**, and file generator finalization (break + cancel
together) as its own issue if wanted.

**DEC-DC-9 — does a TOP-LEVEL TERMINATE run the chain?** A `main` or a
module-command task is terminated by the shell's `kill`, by a supervisor,
or by engine shutdown; the VM has one unwind arm for every task
(`lang_vm_run_fn`'s, `vm.c:8567`), native main/command tasks have no
cancel trigger field today (§4.4). (a) YES, on both backends: the chain
runs for every task kind, so a `kill`ed program closes what it opened —
the trigger field is emitted for every async task with a chain, the VM
runs it from `lang_vm_unwind` too; (b) NO: only a CHILD (a spawned task or
a cut callee) runs cancel-time defers; a top-level TERMINATE is process
teardown and leaks as today, on both backends alike (one line less of
scope; the shell's `kill` keeps today's posture). **Recommend (a)** — the
ruling says "every kind of wait", a `kill`ed server that leaks its TLS
contexts until exit is the #154 shape from the other side, and the cost is
one field and one arm; but it is a user-visible scope choice the ruling's
text did not name, so it is a DEC rather than an assumption.
