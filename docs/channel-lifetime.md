<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Channel Lifetime & Reclamation — Design Notes

Status: **design doc**. Nothing here is implemented unless it names a
commit. (This is the third of three engine prerequisites the codegen
decline-elimination arc asked for: a sync drive-to-completion driver
(velo_task_drive, b82d596), per-iteration future reclaim
(velo_lang_future_recycle, 77dc6ef), and this — a lifetime/reclamation
story for channels.) The near-term goal is a reclamation
story for channels that matches what futures got
(`velo_lang_future_recycle`); the second half explores the channel FUTURE —
multiple listeners and multiple senders — far enough that the near-term work
does not paint us out of it.

## 1. Where channels stand today (facts)

- **Core** (`include/velo/chan.h`): `velo_chan` is an unbounded FIFO of raw
  64-bit slots. `send_raw` enqueues and never blocks; recv-on-empty parks on
  a **channel-owned** wake future (`recv_waiter`), and a send fulfils it.
  Was single-core cooperative by declaration (a plain ring, no atomics);
  **since gitea #447 S3 a spinlocked ring**: senders on any scheduler,
  `len`/`is_full`/`is_closed` acquire loads, receivers of one channel on
  one home (the checker pins a receiving child, `placement.h`
  `body-chan-recv`), bounded-send waiters kept per home. See 4c below for
  how that resolves the option list written before it.
- **Several receivers already share one channel**: they park on the shared
  wake future, a send wakes them all, **one takes the value and the rest
  re-park**. First-taker (work-queue) semantics exist at the core level
  today; nothing in the buffer is per-receiver.
- **Ownership**: a channel is REFERENCE-COUNTED (gitea #1451). The
  minting task's per-run `velo_chan_pool_t` holds the first reference —
  the future-pool model — and the last `velo_chan_release` tears it down,
  on whichever thread drops it. Channel *values* borrow the pointer and
  may cross a spawn boundary; the nursery joins children before the pool
  is freed, so a borrow never outlives the pool's reference **within** the
  Domain block. (It does not hold after it: see gap 0.) A holder the
  minter may not outlive takes a counted reference of its own: a channel
  queued in another channel's slot (`velo_chan_retain`, released by
  `velo_chan_slot_release`), a task that received one
  (`velo_chan_pool_adopt`, released at that task's pool free), and an
  in-flight by-reference element whose value holds one (a struct field, a
  tuple position, ...): the element's deep copy shares the channel and
  counts a reference into the envelope (the VM's holder pool; natively
  `velo_chan_copy_share` into `velo_cgchan_env`'s pool), which the receiver
  takes into its own pool (`velo_chan_pool_take`) and an undelivered
  envelope releases. A channel element type that can reach a channel of
  itself is refused by the checker, so no channel ever holds a reference to
  itself (a reference cycle would never be freed).
  **AS LANDED (gitea #242):** the SAME borrow also crosses the
  sync-call-to-async ruling's IMPLICIT spawn — a plain `y = f(ch)` call to
  an async `f` — which used to decline it outright as "a mutable by-ref
  argument" alongside List/Dict/Set/Tensor (codegen_classify.c's
  `async_call_inputs_alias_free`). A channel is not actually that class:
  unlike a list/dict/set/Tensor argument (still declined, gitea #175), a
  channel is never deep-copied at a spawn boundary in the first place — its
  handle is the identical pool pointer on both backends (the `byref_copy_
  kind` ARG_COPY_NONE arm, codegen_async.c) — so there is nothing for the
  VM's in-place sharing and native's implicit-spawn lowering to disagree
  about, and the two admissions (an ordinary `spawn`'s argument disjunction
  and the sync-call ruling's own) now read ONE predicate,
  `chan_arg_shares_task_boundary`. This is the shape `docs/loopback-
  tests.md`'s ready-signal pattern needed for a server reached through a
  plain sync call (`classifier_serve_round_trip`) and could not have before
  #242 landed.
- **By-reference elements** ride as a pointer to a `{value, region}`
  envelope (the region minted by the sender, detached, adopted exactly once
  by the receiver — shipped in 7229ad8). The channel's per-slot destructor
  (`slot_dtor`) reclaims every **UNDELIVERED** envelope at
  `velo_chan_pool_free`, so an abandoned queue leaks nothing at end of run.
- **Receiver-side region growth is bounded *for gate-admitted
  bindings***: an adopted region lands in the binding's per-binding region
  slot (`<name>___I___brgn`, fd86b86) and the adopt site destroys the
  previous one — one live region per binding. The escape gate declines
  hard (`codegen_gate.c` "Per-binding region reclaim"), and a declined
  binding still tracks into `velo__regions`, freed only at terminate — so
  a long-lived recv loop over an unrecognised consumption shape still
  grows linearly. Widening that gate is its own work, not a prerequisite
  here.

## 2. The lifetime gaps (ranked)

0. **Two open defects, already filed (`docs/release-0.1.0.md`, the two
   channel items).** The owner's drain-join frees the channel pool and
   resets it, so (a) a channel *used* after its `with Domain()` block
   dereferences freed memory — `send(ch, 9)` segfaults in `chan_push`
   under ASan, scalar elements included — and (b) a channel *minted*
   after the block is never freed, with any undelivered by-ref value in
   it. One fix, one slice, and it must land **before** anything below:
   every design here assumes the pool's free points are correct.
1. **Per-iteration `Chan()` mint grows the pool** — one cell per iteration
   held to end of run. The exact shape the future pool had before
   `velo_lang_future_recycle`. STATUS: `velo_chan_recycle` + the
   census-gated recycle-at-close shipped with `close(ch)` — but the loop
   shape itself is natively UNREACHABLE today (backlog #50: a loop-body
   mint is not an admitted async-loop-body statement), so the recycle fires
   on the reachable straight-line closes and bounds the loop from day one
   when #50 lands. The VM keeps the pooled model, as with futures.
2. **No backpressure**: the FIFO is unbounded by design. A long-running
   producer with a slow (or absent) receiver grows the buffer without
   limit. Not a leak — `pool_free` reclaims — but unbounded live memory on
   the happy path, which the 0.1.0 gate treats as a defect class.
   STATUS: **CLOSED for a bounded channel** by 3b — `Chan(cap=N)` parks the
   sender on both backends. `Chan()` is still unbounded, deliberately (that
   is the default's documented meaning), so this gap now reads as "a
   producer that wants a bound must ASK for one" rather than "there is no
   bound to be had". `examples/double_buffer.velo` is the worked example,
   and its test row pins the INTERLEAVE rather than the total — a fact
   worth repeating wherever backpressure is tested, because an unbounded
   channel delivers the same values (backlog #52 measured exactly that).
3. **In-flight envelopes live to end of run**: an UNDELIVERED by-ref
   envelope is reclaimed only at `pool_free`. Bounded by (2)'s fix.
4. **North star — a channel that outlives its minting task.** A
   module-crossing, long-lived channel has no owner scope smaller than the
   run. Today the rule "the owner outlives every borrower" is enforced by
   nursery join order; a channel handed to a *detached* service has no such
   scope (no detached spawn exists today — every `spawn` is `inside` a
   Domain — so this is a north star, not a present hole). This is the
   "channel-lifetime arena reclamation" item: the
   channel (and its regions) want a lifetime keyed to *connectivity* (no
   sender + no receiver ⇒ dead), not to a task.
   STATUS (gitea #1451): the core half is in — a channel's lifetime is its
   holders' (the reference count above), so one sent through a channel
   outlives the task that minted it. A receiving task holds what it was
   sent in its own pool. **Per-binding release (gitea #1482):** when a
   received channel is bound to a name whose value no copy outlives
   (velo/lang/chan_bind_plan.h: every read of the name is the channel
   operand of `send`/`recv`/`close`, the value of a `send`, or the iterable
   of a `for`; no alias, container or field store, call or spawn argument,
   lambda; not in a generator), the name's pool hold takes each new one and
   releases the previous (`velo_chan_pool_rebind`; the VM's `CHAN_REBIND`,
   natively `<name>___I___bchn`). That drops the receiver's reference only;
   another holder keeps the channel alive. A receive loop rebinding its
   name then holds one channel, not one per message; the last one, and any
   name the plan refuses, is released at the pool's free as before.
   **The minter side (gitea #1673)** reads the same plan: a `Chan()` mint
   bound to a name it admits turns the minting reference into the name's
   hold (`velo_chan_pool_rebind` takes the newest mint as it takes the
   newest adopt; the VM's `CHAN_REBIND` after `MAKE_CHAN`, natively
   `velo_cgchan_rebind_mint`). A client minting a reply channel per request
   and sending it (which a close cannot recycle) then holds one, not one per
   request; the server it was sent to holds its own reference. A held mint
   is no longer in the pool's mint list, so a close-recycle of it is a
   no-op and the next rebind releases it.

## 3. Near-term reclamation design (0.2.0 candidates)

**3a. Chan recycle (mirror the future seam).** `velo_chan_recycle(pool,
ch)`: dtor-drain the queue, release `recv_waiter`, unpool (swap-remove),
free. Emitted when the gate can prove the channel is dead. Note the
future analogue does **not** transfer directly: a channel exists to be
borrowed across a spawn, so "no borrow escapes" is false for exactly the
per-iteration shape gap 1 names. The sound analogue is the
**drain-join**: a channel minted inside a `with Domain()` (or inside a
loop whose body opens one) has every borrower joined at the join, which
is already the owner's free point — key liveness there, not to
escape-freedom. A `close(ch)` gives the same guarantee explicitly for
the non-Domain cases. The future-recycle review's durable lesson still
binds whatever rule is chosen: **an occurrence-count gate is
flow-insensitive** — the admission rule must be structural. Prefer landing `close(ch)` in the language first: it makes
liveness the programmer's statement rather than an inference.
**Closedness is runtime state**, though — the channel crosses tasks, so a
send/recv after close is a runtime error, not a type error. A checker can
only catch the conservative same-statement-list case (a `close` textually
earlier in the same list than a use), and it should decline everything
else rather than guess.

**3b. Bounded capacity + send parking (backpressure). — SHIPPED (with the
close(ch) arc): `Chan(N)` / `Chan(cap=N)` (a positive int, capped at
INT32_MAX; a computed one is judged at the mint), the send-side wake future, and the send park on both backends;
`Chan()` stays unbounded; a bounded-free program's emission is
byte-identical.** `Chan(cap=N)`: a
full send parks on a `send_waiter` future, symmetric to `recv_waiter` (the
channel owns both; a recv from a full channel fulfils the send waiter).
This bounds (2) and (3) at N in-flight elements. Note the
single-home rule below (4a) applies to a `send_waiter` too:
bounded-channel backpressure is single-scheduler for the same reason. The core machinery is a
mirror image of what exists; the lang work is the `Chan(cap)` surface and
both backends' park wiring. Unbounded stays the default — `Chan()` today
means unbounded, and changing that silently would be a semantics break.

## 4. The future: multiplicity (explored, not scheduled)

The user's question: channels with multiple listeners, or multiple senders?
The organizing constraint is the **ownership-transfer contract**: a by-ref
element's region is adopted **exactly once**. Every multiplicity below is
judged by whether it preserves that.

**4a. Multiple listeners, first-taker (work queue) — already true, keep
it. COVERAGE LANDED (staging item 3): the core shared-wake-future/fresh-
re-park protocol is unit-pinned (test_chan_fan_in_shared_wake_future) and
the two-consumer shape runs on both backends (chan_two_consumers.velo,
sum-joins to 100 — no gate or runtime change was needed, as predicted).** The core semantics (shared wake future, one taker per value) IS a
work queue, and it composes with ownership transfer: each envelope is
adopted once, by whichever receiver takes it. The lang surface already
admits it: nothing in the gates counts receivers (`CT_CHAN` is an
unrestricted spawn argument, `codegen_gate_spawn.c`; `while_is_recv_loop` vets
one loop's shape, not a channel's fan-in), so two spawned consumers on
one channel should lower today. What is missing is *coverage*, not
capability — no test exercises two parked receivers at either level
(`tests/unit/test_chan.c` covers only `slot_dtor`; every parity case has
exactly one consumer). Note the separate, real restriction that
constrains the shape: a Domain **owner** cannot recv (`native_park_loop_ok`
boxes a recv-loop in a Domain body), so both receivers must be spawned
children. The bound this rides on: the channel's fan-in is one shared
wake future, and **all awaiters of a future must share one home
scheduler** (`future.h`, "Scope (P2)") — the producer may be anywhere,
the awaiters may not. So multi-receiver is a *same-scheduler* work
queue; cross-core fan-in is blocked by that registry, not only by the
ring, and belongs with 4c.

**4b. Multiple listeners, broadcast (every listener sees every value) —
does NOT compose with transfer.** One region cannot be adopted N times.
The options, in order of fit:
  1. **Library pattern, no engine change**: a broadcaster task owns N
     ordinary channels and re-sends each value, deep-copying by-ref
     elements through the existing boundary-copy machinery
     (`velo_cgproto_copy` / `velo_cguser_copy` — the same copies a
     spawn-arg makes). Cost is explicit and visible at the fan-out point.
  2. Refcounted immutable regions (adopt-shared). Rejected for now: it
     reintroduces a shared-ownership value model next to the single-owner
     one — exactly the "parallel value models" drift the no-engine-drift
     rule forbids — and every reader of a region would pay for the
     possibility.
  Recommendation: (1). Broadcast is a *pattern*, not a primitive.

  The pattern, concretely (VM-runnable today; it does not yet LOWER
  natively — the recv-loop gate admits only the accumulate body, and a
  broadcaster is recv-then-RESEND, backlog #52 — so it lives here rather
  than in examples/, which the every-example-lowers gate protects):

  ```python
  task broadcaster(inbound: Chan[int], out1: Chan[int], out2: Chan[int],
                   k: int) -> None:
      """Re-send k inbound values to BOTH listeners (the explicit
      fan-out; a by-ref element would deep-copy per listener exactly as
      any send does)."""
      i: int = 0
      while i < k:
          v: int = recv(inbound)
          send(out1, v)
          send(out2, v)
          i += 1
  ```

  Each listener drains its OWN channel; the producer sends once, into
  `inbound`. Verified on the VM: two listeners each see every value
  (weighted join 60 from the 1+4+5 stream).

**4c. Multiple senders (MPSC).** Within one scheduler, already safe: the
cooperative single-core contract means send calls never interleave
mid-operation — N senders on one core need nothing. **Cross-core** senders
are the real question, because the ring has no atomics. Options:
  1. **Route the send, not the memory** (share-nothing): a cross-core send
     becomes a message to the channel owner's scheduler through the
     existing task pipeline (the SPSC inbound buses), and the owner's core
     performs the enqueue. Order rides the per-core lane
     (`inbound_buses[sender core]`), hence per-sender FIFO; no global
     order across senders (none is promised today either). Matches the
     architecture — the bus layer exists and is lock-free. Two properties
     to design around, not around: the bus is a **bounded** 64-slot ring
     whose full state refuses the send (`task_pipeline.c`), so a routed
     cross-core send acquires a failure/retry mode a local send does not
     have — which argues for landing 3b's bounded semantics first so the
     two agree; and the bus delivers to a **task mailbox** (messaging
     tier only), while a channel is not a task, so this needs either a
     proxy task on the owner's core or a new envelope kind.
     `velo_task_signal` — applied on the target's home scheduler and able
     to reach a mailbox-less task — is the nearer precedent.

     **A THIRD property, learned by hitting it (gitea #45 item 5).** The
     engine's own park-until-space send, `velo_task_send_wait`, ships for a
     SAME-SCHEDULER target and DECLINES to park on a cross-core route,
     returning a yield instead. The reason is exactly the one this option
     has to solve and should solve once: the wake cell must be published by
     the producer core and consumed by the target core, and a lock-free
     hand-off of a REFCOUNTED cell has no safe reclamation point —
     the consumer's `velo_promise_fulfill` races the producer's
     `velo_future_release` on the same cell, and the window between loading
     the published pointer and taking a reference on it cannot be closed by
     ordering alone. The runtime already owns the tool (QSBR: schedulers are
     participants, and the contract is never to hold a pointer across a
     yield), so the shape of the answer is a **QSBR-deferred future
     release** rather than a new protocol — but it is engine work with its
     own review, not a detail of a send. Whoever builds (1) inherits this:
     a routed cross-core send needs the same cell, so land the reclamation
     seam first and both fall out.
  2. Per-sender SPSC rings inside the channel + receiver-side fair drain.
     More throughput, more machinery; a second place that re-implements
     what the buses do.
  3. Lock the ring. Rejected: the runtime has no locks on hot paths.
  Recommendation: (1), and only when a concrete consumer exists.
  Ownership transfer composes with MPSC in every option: each envelope
  still has one producer and is adopted once at the single consumer.

  **AS LANDED (gitea #447 S3, docs/multicore-runtime-design.md §4.3 and
  §8.6): option (3), ruled in the multi-core design round.** The ring is
  spinlocked (`atomic_flag`, the scheduler's `queue_lock` discipline:
  critical sections of a few stores, no park and no wake inside), and the
  THIRD property above — the refcounted wake cell's reclamation window — is
  closed by the lock itself: the waker takes its reference to the waiter
  future UNDER the lock and fulfils it after the unlock, so the home thread
  may replace and release the channel's waiter at any time and the waker
  still holds the cell. The lost-wakeup corner (a value landing between a
  receiver's try-recv and its park) is closed in `velo_chan_recv_future`,
  which never hands out a pending future while the channel holds a value.
  The hot-path cost is one uncontended atomic exchange per op at `--cores
  1`; the `chan_host` façade stays for the `@extern` Emit path. What stays
  single-home is the AWAITER side: every receiver of a channel shares one
  scheduler (DEC-447-5 (a)), and the send-side waiter is kept per home so
  bounded senders may be anywhere.

**4c′. Should a channel be its own TASK?** (Asked directly; answered:
not by default — but yes exactly where task-ness pays.) A channel task
would resolve 4c's delivery fork in favour of the proxy task (messaging
tier ⇒ mailbox ⇒ the buses deliver to it) — though not its bounded-bus
refusal mode, which still argues 3b first — and the shared wake future
disappears: each receiver parks on its OWN mailbox, so 4a's
single-home-awaiters bound (`future.h`, "Scope (P2)") stops binding
rather than being satisfied. It would also give the north star a real
lifecycle (cooperative cancel, a `terminate:` that frees the buffer; this
does not displace the gap-0 fix — every design here still assumes the
pool's free points are correct), and put fan-in/backpressure policy in
one loop. Two clauses are load-bearing for the north star reading: the
façade task is the owner-of-RECORD while the death condition stays
connectivity (4d's endpoint count — it terminates when the last endpoint
drops, not at its spawner's scope); and with no detached spawn today, a
façade owned by the minting Domain's nursery is joined at the SAME
drain-join and buys no extra lifetime — so the ownership story needs an
owner scope above the Domain before this is the north star's answer.
Against it: the passive ring's fast path is load-bearing — a
same-scheduler send is a plain function call, and a recv on a non-empty
channel takes the value inline with no park at all (a parked receiver
costs one re-queue, never a message round-trip); through a task every op
becomes a scheduling round-trip instead of a function call; and a
messaging-tier task per channel (a 96 B header whose mailbox eagerly
mallocs a 1024-slot envelope ring — 8 KB on a 64-bit build,
`VELO_CONFIG_MBOX_CAPACITY` — plus one of the 65536 fixed task-registry
slots, a hard ceiling) would turn gap 1's per-iteration mint into
per-iteration TASK minting. **The hybrid**: the passive ring stays the
same-scheduler mechanism (core = mechanism); a channel escalates to a
TASK-BACKED façade exactly when it needs distribution (4c's proxy task,
grown into the design) or a lifetime beyond its minting task. Tasks own
policy, core owns mechanism — and the channel is already half an actor
(it owns its wake future); task-backing extends the same idea across
cores.

**4d. What multiplicity does to the north star (2. item 4).** With one
sender and one receiver, "dead channel" is decidable at close/scope-exit.
With N senders/listeners, deadness becomes *connectivity* (last endpoint
drops ⇒ reclaim), which wants endpoint counting — a small, channel-local
refcount of ENDPOINTS (not of values; the value model stays single-owner).
`close(ch)` from 3a is the first step of exactly that: an explicit
endpoint-drop primitive. Design 3a so the close bookkeeping generalizes
from 1 sender to N (a count, not a bool).
**AS LANDED (gitea #1451):** two counts, kept apart. `open_endpoints` is the
close bookkeeping above (an endpoint drop closes); `refs` counts HOLDERS of
the cell (the minting pool, a channel queued in another channel's slot, an
in-flight element holding it, a receiving task's pool) and frees it at the
last. The cell is shared, never
copied, so the value model of everything else stays single-owner.

## 5. Staging

0. Fix the two filed channel free-point defects (gap 0) — everything
   below assumes the pool's free points are correct.
1. `close(ch)` in the language + chan recycle at close (3a) — smallest,
   unlocks the pool growth fix, seeds endpoint counting (4d).
2. `Chan(cap=N)` backpressure (3b) — bounds in-flight memory.
3. Pin first-taker fan-in with tests (4a) — a core unit test for two
   parked receivers plus a two-consumer codegen-parity case. No gate or
   runtime change expected; if one turns out to be needed, that is the
   finding.
4. Cross-core send routing (4c option 1, after 3b) — SHIPPED as 4c′'s
   task-backed façade: `velo_chan_host_t` (core, chan_host.{h,c}) — a
   messaging-tier task on the channel's scheduler; remote senders ship
   `{chan, bits}` through the existing bus fabric (velo_chan_host_send;
   false = the bounded lane's refusal, retry with a pause) and the host
   enqueues LOCALLY. Fire-and-forget past the bus: a closed-channel send
   drops (counted); a bounded-full send is stashed in the host's bounded
   pending buffer and retried each slice (the host YIELDS while pending),
   and a full pending buffer STOPS the drain — the mailbox backs up and
   the refusal propagates to the remote senders end-to-end. The
   LANGUAGE stays single-core (generated programs run one-core engines) —
   the consumer is the C-API/modules layer. Pinned end-to-end on a real
   two-scheduler cluster (test_chan_host).
5. Broadcast stays a documented library pattern (4b option 1) — the
   pattern is now WRITTEN OUT in 4b (VM-verified); it graduates to a wired
   example when the recv-then-resend body lowers (backlog #52).
