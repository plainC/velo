<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Key architectural patterns

## Key Architectural Patterns

### Polymorphic Tasks
Any concrete task embeds `velo_task_header_t` as its **first member**. `VELO_CONTAINER_OF(ptr, type, member)` recovers the concrete struct via pointer arithmetic — the same pattern as Linux's `container_of`.

```c
typedef struct {
    velo_task_header_t header;  // MUST be first
    uint64_t my_state;
} my_task_t;

static velo_task_status_t my_run(velo_task_header_t* self) {
    my_task_t* task = VELO_CONTAINER_OF(self, my_task_t, header);
    // ...
    return VELO_TASK_STATUS_YIELD;  // or SUCCESS / FAILURE
}
```

### Task Header Tiers (light vs messaging)

Task headers form a **single-inheritance capability hierarchy** (`velo_task_tier_t`); each tier embeds the previous as its first member, so a higher tier is a strict superset.

- **Base / light** (`velo_task_header_t`, 72 B) — carries no mailbox. The default for a task that runs to completion (or yields) without receiving messages. Init with `velo_task_header_init` / `velo_task_create`. A light task is **not a valid message target**.
- **Messaging** (`velo_messaging_task_header_t` = base + `velo_task_mailbox_t`, 112 B) — embed this (not the base) as the first member when the task must receive messages; init with `velo_messaging_task_header_init`. The base sits at offset 0, so `VELO_CONTAINER_OF(self, my_task_t, header.base)` and the `run_fn(velo_task_header_t*)` signature are unchanged.

Reach a mailbox polymorphically only via **`velo_task_mailbox_of(hdr)`** — it returns the mailbox for messaging-tier tasks and `NULL` for light ones. `velo_task_send` uses this to **reject sends to a light task**. Never assume a header has a mailbox; never poke a mailbox through a raw `velo_task_header_t`. Per-tier byte budgets are asserted in `limits.h` (`VELO_LIMIT_TASK_HEADER_STRUCT_BYTES`, `VELO_LIMIT_MESSAGING_TASK_HEADER_STRUCT_BYTES`) — kept tight; bump deliberately or add a new tier.

### Task Lifecycle
Tasks return `velo_task_status_t` from their `run_fn`:
- `VELO_TASK_STATUS_YIELD` — re-queue at the tail for the next slice
- `VELO_TASK_STATUS_BLOCKED` — suspend until an external event re-queues the task
- `VELO_TASK_STATUS_SUCCESS` — completed, reference is dropped
- `VELO_TASK_STATUS_FAILURE` — error, exception frame is logged and reference dropped

### Termination Cleanup Invariant
Every task must have a `terminate:` label (see the contract in `task.h`). The
split of responsibility on termination is **load-bearing**:

- **The task** releases only the resources *it* owns (heap buffers, fds it
  opened, mailbox payloads it still holds).
- **The runtime** auto-cancels any *per-scheduler, per-task registration the task
  was parked on*, before the terminate label runs: `velo_task_apply_signal`
  (the `VELO_TASK_SIGNAL_TERMINATE` path) calls `velo_scheduler_io_cancel` +
  `velo_scheduler_timer_cancel` + `velo_scheduler_future_cancel` when it
  re-queues a parked task, so a terminated task never leaves a stale **timer**
  (`velo_task_sleep_ms`/`*_timeout`), **fd waiter** (`velo_io_wait`/`*_timeout`)
  or **future await** (`velo_future_await`/`*_timeout`) behind. Teardown does the
  same for every parked task via `velo_scheduler_*_fini`. The cancel set and the
  finalizer set are the SAME THREE; if you find yourself listing two, one is
  missing.

**Rule when adding a new per-task scheduler-side registration** (a future
watchdog slot, a priority-queue entry, …): wire it into *both*
`velo_task_apply_signal`'s cancel set *and* the scheduler-teardown finalizer, or
a terminated/torn-down task will leak or dangle. There are **three** finalizers —
`velo_scheduler_io_fini` / `_timer_fini` / `_future_fini` — and the rule governs
a new per-task **reference** exactly as it governs a registration: a PARKED task
is off every ready band, so `velo_scheduler_destroy`'s drain loop never sees it
and `velo_task_destroy` is never called on it. Assuming otherwise is how the
unwinding reference leaked whole tasks (`velo_task_release_unwinding` is called
from destroy *and* from all three finalizers). Counting the fini calls in
`velo_scheduler_destroy` gives FOUR, and the extra one is not a fourth
per-task registration: `velo_scheduler_send_fini` (the backpressure wake
cells) holds FUTURES, never tasks — `velo_task_send_wait` parks its producer
through `velo_future_await` precisely so the cancel set and the finalizers
above already cover it (the contract paragraph in `task.h` carries the full
argument).

A second obligation rides on the same sites: every SCHEDULER-TEARDOWN path
that decides nothing can ever run a task again must also call
`velo_nursery_teardown_scopes` — the release path for the join-pin cycle (a
nursery owner is pinned by its own scope, and only its `terminate:` ever
reached fini). Five call sites today: the three finalizers, the ready-band
drain, and the mailbox-park sweep — each individually pinned in
`test_parked_task_teardown.c`. Deliberately NOT wired: the dispatch loop's two
contract-violation arms (an illegal `run_fn` return status), which keep the
old leak posture — a mid-run cut there is unreviewed territory for a path
that should never execute.

**CLEANUP MAY SUSPEND** (the async-termination epic; design and full reasoning in
`docs/async-terminate.md`). `terminate:` is no longer straight-line: it may park
and resume, which is how an owner joins children it has cancelled before
releasing what they borrow. The mechanics are ordinary — parking overwrites
`sched_state`, so a woken cleanup re-enters through the normal READY arm that
restores locals and dispatches on `user_state` — but three obligations come with
it, and the first two were each learned from a bug:

- **Run `VELO_TASK_UNWIND_BEGIN` at the top of `terminate:`.** It marks the task
  unwinding (so a second `VELO_TASK_SIGNAL_TERMINATE` cannot re-enter cleanup at
  the *top* and run it twice) and takes the reference that keeps the task alive
  across the park. A bare `VELO_TASK_BLOCK_RECEIVE` registers with nobody, so a
  task whose last reference is the ready queue's — every nursery child — is
  freed the instant its cleanup suspends.
- **Record a `user_state` before parking.** A wake resumes at whatever state was
  last recorded; an unrecorded one lands on the dispatch's `default:`, which
  fails the task.
- **Wait only on something the task itself arranged and can itself cancel.**
  Anything else makes the hang unbounded — nothing else is obliged to finish so
  this task can exit. (The runtime guarantees only the double-terminate no-op;
  nothing distinguishes a cleanup resume from a body resume.)

**When a cleanup gives up waiting, it releases NOTHING a live child can reach.**
The shutdown deadline (`velo_engine_set_shutdown_deadline_ms`, opt-in, 0 =
unbounded) bounds the wait; on expiry the promise is *bounded shutdown, not
bounded cleanup*. Freeing there would trade a hang for heap corruption — pool
futures are handed to children as bare pointers and a `str` spawn arg points
into the owner's arena — so the pools and arena are leaked deliberately, and an
abandoned child is disowned (`velo_nursery_abandon`) before the owner
unregisters. (A completion aimed at a recycled slot is now also refused
structurally — the registry generation check, `g_velo_task_registry_gens` +
`owner_gen`, verified in `velo_task_notify_owner` — so the ordering is
intent-honest hygiene rather than the only fence.)

**The one exception: after a proved settle.** Once the settle has proved that no
task of the run can run again (the run drained on its own and every member
thread is joined), a task torn down without finishing frees its
frame arena, region pool and futures at its last reference, through the release
its run_fn registered (`velo_task_settle_register`). Nothing can then read what
it frees. (docs/async-terminate.md section 9.1)

### Publish-then-park audit (gitea #226, 2026-10-12)

**The class.** A task *publishes completion* (resolves a future the owner
awaits, sends the `DONE`/`FAIL` mailbox message, credits a nursery) and THEN
returns a terminal park. The owner may observe the publish and `release` /
`destroy` at once, so the window before the park's scheduler callback can strip
the creation reference and fire the parked-task keeper assert (`scheduler.c`,
`refc >= 2`), and the post-publish park write races the destroy (TSan). Two
instances (the lisp eval job, `njob_finish`) were fixed in `2b908a8`; the fix is
**complete with SUCCESS, never publish-then-park**.

**Why the class is now unwritable.** The bare-park macro `VELO_TASK_BLOCK` no
longer exists (`task.h` defines only `VELO_TASK_BLOCK_RECEIVE[_CHECKED]`). Every
remaining terminal park is one of: (a) a REGISTERED park (future / timer / fd /
send-waiter registry takes the keeping reference and re-checks after
registering, so a publish that lands first just re-queues); (b) a mailbox park
`VELO_TASK_BLOCK_RECEIVE`, which registers with nobody and so needs a keeper
(creation reference held by the owner, a self-ref, a JOIN PIN, or the unwind
ref). Only (b) can ever race, and only if a COMPLETION publish precedes it.

**Census.** Method: grep every `VELO_TASK_BLOCK_RECEIVE`, `return
VELO_TASK_STATUS_BLOCKED*`, `velo_future_await*`, `velo_task_sleep_ms`,
`velo_task_receive_timeout`, `velo_task_unwind_park`, `VELO_TASK_IO_WAIT*`,
`velo_task_send_wait` in `src/`, `include/`, `modules/` (generated `*.gen.c`
and the codegen EMITTER sites included; tests excluded), then every completion
publisher (`velo_subtask_complete/fail`, `velo_promise_fulfill*/fail/break`,
`velo_task_notify_owner`). "Touches after" = what the task reads or writes
after the publish. Lines are as of this commit (the `codegen_async.c:` lines
predate its gitea #401 split into the `codegen_async*.c` family).

Completion publishers (what each does after publishing):

| Site | Publishes | Parks after? | Verdict |
|---|---|---|---|
| `lib/lisp_session.c` `JOB_DONE` (job run_fn) | `completed` release store | no: returns SUCCESS; light tier, no storage, owner's creation ref (`2b908a8`) | SAFE |
| `apps/nursery_job.c` `njob_finish` | `completed` release store | no: returns SUCCESS (`2b908a8`) | SAFE |
| `apps/nursery_job.c:54` child `terminate:` | `velo_subtask_complete` | no: returns SUCCESS | SAFE |
| `core/task_pipeline.c` `velo_task_notify_owner` (called from scheduler.c's terminal arms) | DONE/FAIL to owner | scheduler terminal arm, no park | SAFE |
| `lang/vm.c:~4797-4874` `lang_vm_child_finish` | result future fulfil/fail/break | no: `vm_state_fini`, returns SUCCESS/FAILURE; grandchildren joined BEFORE (`lang_vm_child_unwind`) | SAFE |
| `lang/vm.c:~4959` and `:~5023` (`lang_vm_child_no_mailbox`) give-up edges of `lang_vm_child_unwind` | `velo_promise_break` | no: returns SUCCESS holding a deliberate never-dropped extra ref | SAFE |
| `lang/codegen_async.c:~12700-12790` emitted terminate settle (`lower_child_future_fulfill`) | result future fulfil/fail/break | no: only region/arena release then `return SUCCESS/FAILURE`; every join park (`:10642`, `:12161`, `:12427`) is emitted BEFORE the settle | SAFE |
| `core/chan.c:42,109,158,162` | wakes a parked chan peer's future | a peer wake is not a completion; the peer cannot free the publisher | SAFE (n/a) |
| `core/task_pipeline.c:1032` send-waiter wake | wakes producers parked in `velo_task_send_wait` | scheduler code, not a task | SAFE (n/a) |
| `core/extern_pool.c:360`, `lang/extern_ffi.c:1376` | extern result future | pool worker thread, not a task | SAFE (n/a) |
| `lang/vmdebug.c:1236` `velo_lang_debug_resume` | wakes the stopped task's future | waker is the debugger; task was parked via `velo_future_await` (registered) | SAFE |
| `main.c:443` xcore receiver ACK | mailbox ACK to the sender | no: `VELO_TASK_SUCCEED` | SAFE |
| `lib/lisp_session.c` stream `done`/`failed` (`:470-492`) | flag stores | no: `VELO_TASK_SUCCEED` only; the stream is messaging tier and safe only because it is driven directly, never queued (lisp_session.h), so no scheduler destroy overlaps the owner's | SAFE |
| orphan-future settles on spawn refusal (`codegen_async.c:3999`, `vm_ops_async.inc:539`) | owner fails a child's future | owner-side, no park | SAFE |

Terminal mailbox parks (`VELO_TASK_BLOCK_RECEIVE` and its emitters), the only
sites that can race:

| Site | Published before the park | Touches after / keeper | Verdict |
|---|---|---|---|
| `main.c:427` xcore receiver | none (ACK is sent after, then SUCCEED) | `g_xcore_recv` holds the creation ref | SAFE |
| `core/chan_host.c:109` | waking channel peers (`chan_push` fulfil), not completion | ctx / emit boot holds the creation ref (`extern_ffi.c`, `cgchan.h`) | SAFE |
| `lib/lisp_session.c:482` stream | none (`done` unset when it parks) | owner holds the creation ref | SAFE |
| `lib/ptrie_writer.c:43` | trie inserts (data, not completion) | writer's creator holds the creation ref | SAFE |
| `lang/vm.c:3995`, `:4437` cleanup join (`velo_task_unwind_park`) | none: settle comes AFTER the join | unwind ref (`VELO_TASK_UNWIND_BEGIN`) | SAFE |
| `lang/vm.c:4699` top-level JOIN/AWAIT | none | top-level owner's reference / JOIN PIN | SAFE |
| `lang/vm.c:5201` child JOIN/AWAIT/RECV | none | nursery JOIN PIN (`velo_nursery_init`); light tier refused at the park (`lang_vm_child_no_mailbox`) | SAFE |
| `lang/codegen_async.c:4707,5611,10642,12161` emitted mid-body parks | none (spawn/recv/drain) | JOIN PIN / owner reference, same as the VM | SAFE |
| `lang/codegen_async.c:~12440` emitted `velo_task_unwind_park` | none (settle follows the join) | unwind ref | SAFE |

Registered parks (cannot race by construction; listed for completeness):
`core/future.c:535-614` (await re-checks after registering), `core/timer.c`
(`velo_task_sleep_ms`, `velo_task_receive_timeout`; `velo_task_unwind_park` is
registered only when a shutdown deadline is set, else a bare mailbox park kept
by the unwind ref — see the mailbox table),
`core/io.c:112,158`, `core/file.c:602`, `shell/shell_server.c:233,270`,
`core/periodic.c:59,83`, `core/task_pipeline.c:983` (`velo_task_send_wait`),
`main.c:484,554,564,582` (xcore sender: seeded, `run_cluster` holds the seed's
reference), and every `lang_vm_top_parked` / `lang_vm_child_parked` future,
fd and timer park in `vm.c` (`:4096-4134`, `:4629-4665`, `:5114-5140`).

**Totals.** 13 completion-publisher rows + 10 terminal-mailbox-park rows + the
registered-park list: **SAFE all / UNSAFE 0 / UNCLEAR 0.** No third instance, so
no `tools/` grep gate. Stale comments claiming a job "completes BLOCKED"
(`apps/nursery_job.h`, `shell/shell_server.c`, `shell/shell_internal.h`,
`formats/lisp_session.h`) and a false "LIGHT tier" claim in
`apps/nursery_job.c` were corrected. Not covered: the public
`VELO_NURSERY_JOIN` macro (nursery.h; owner join, JOIN PIN keeper) and the
emitted `velo_task_unwind_park` at `codegen_async.c:2184` (unwind ref, runs
before any settle) — both SAFE.

**Rules for a NEW completion-publishing task** (the part a future job type must
re-earn): publish as the LAST act, then `return SUCCESS`/`FAILURE`. If the
task is not LIGHT-tier-without-storage like the lisp job (the nursery job is MESSAGING tier and relies on its owner destroying on the scheduler it was queued on), re-prove that the
scheduler's SUCCESS arm (`velo_task_notify_owner` then `velo_task_destroy`,
whose gut is idempotent only sequentially) cannot overlap an owner destroy
harmfully. Never park on a mailbox after a publish the owner can act on.
Test-only tasks are outside this census.

### Per-Task Embedded Stacks (for stackless coroutines)
Tasks can carry typed embedded stacks using pointer triplets named `<prefix>_base`, `<prefix>_top`, `<prefix>_max`. Two macro families operate on them:

- `VELO_TASK_STACK_PUSH/POP/PEEK/…` — shorthand targeting the `stack` prefix
- `VELO_MULTI_STACK_PUSH(task, prefix, val)` — explicit prefix for multiple stacks per task

On overflow/underflow the macros call `VELO_TASK_SET_ERROR` and `return VELO_STATUS_ERROR` directly from the calling `run_fn`. Used heavily in the JSON parser (`state_*` and `data_*` stacks).

### Messaging — Two-Tier Pipeline
1. **Cross-thread** (`velo_zero_alloc_bus_t`): cache-aligned lock-free SPSC ring with 64 fixed-size slots (128-byte payloads). Lives in `velo_scheduler_t.inbound_buses[]`.
2. **Per-task local** (`velo_task_mailbox_t`): non-atomic heap-allocated pointer ring, only touched by the owning worker thread. Embedded in the **messaging tier** (`velo_messaging_task_header_t`), not in the light base header — reach it via `velo_task_mailbox_of`.

**Consuming a mailbox:** follow the canonical pattern in
[`docs/mailbox-consumer.md`](../mailbox-consumer.md) — public API
(`velo_task_mailbox_of` + `is_empty`/`peek`/`pop_discard` + `free`), copy
payloads out (never alias envelope memory), frame events by `message_type`, and
park with `VELO_TASK_BLOCK_RECEIVE`. Citable example:
`tests/integration/test_mailbox_consumer_reference.c`; production gold standard:
`src/velo/lib/ptrie_writer.c`. Do **not** copy the older parsers' direct
`mbox->head/tail/storage/mask` poking.

### Shared Data — Lock-Free Reads + QSBR (ptrie)
A second concurrency model alongside share-nothing messaging, for read-mostly
data shared across tasks. `velo_ptrie_t` is single-writer / many-reader: readers
acquire-load an atomically published root and walk an immutable snapshot
(lock-free, never blocking); the single writer rebuilds the affected path
copy-on-write and publishes a new root with one release store. Displaced nodes
are not freed immediately (a reader may still hold them) but retired into a QSBR
domain (`velo/qsbr.h`) and freed once every participant has passed a quiescent
state. Schedulers are the QSBR participants: they report quiescent at slice
boundaries (and leave the registry while parked in deep sleep), so a cooperative
GC task (`ptrie_gc.h`) reclaims displaced nodes automatically as the engine
ticks. The contract: never hold a node pointer across a yield.

### Work-Stealing Backoff (engine.c)
When a core's local queue drains it probes its peers on each pass of a ladder: three `sched_yield()`s, four 10 us naps (a termination-group member naps on its private wake, so a send ends the nap), one full sweep, then a blocking level-3 arm. A lone engine and an engine with fd waiters and a wakeup pipe skip to level 3. Full text: `docs/scheduling.md`, "The idle ladder".

### Error Handling
`VELO_RAISE_EXCEPTION(task_hdr, code, msg_str)` writes file/line/code into the task's embedded `velo_task_error_t exception`. In `VELO_CONFIG_TINY=1` mode the message string is discarded at compile time to save flash/SRAM.

### Header Guardrails (enforced by convention)
- **`types.h`** — passive domain data only; no behavior, no heavy includes
- **`config.h`** — pure preprocessor constants; zero system headers
- **`macros.h`** — stateless macros used by ≥80% of files; only `<stddef.h>` and `<stdint.h>` allowed
- **`internal.h`** — private to `*.c` implementation files; never include in public headers

## Code Style

Enforced via `.clang-format` (LLVM base). Key rules:

- **Indent**: 4 spaces, no tabs, 80-column limit
- **Braces**: opening brace on its own line for functions; same line for structs and enums
- **Return type**: always on its own line for function definitions
- **Pointer alignment**: asterisk anchored to the name — `velo_ref_t *obj`, not `velo_ref_t* obj`
- **No short forms**: no single-line functions, blocks, or if-statements

Run `clang-format -i <file>` to auto-apply.

