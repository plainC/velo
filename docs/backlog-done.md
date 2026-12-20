<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Backlog — Completed

Items that shipped, moved out of `docs/backlog.md` so it lists only open work.
Kept in full rather than summarised: several of these record *why* a design was
chosen over the alternatives, and that reasoning is the part that stays useful
once the code itself has moved on.

## 1. Per-scheduler bank / arena allocator — ✅ DONE (v1)

> **Done (v1):** a per-scheduler scratch **bump arena** —
> [`include/velo/arena.h`](../include/velo/arena.h) /
> [`src/velo/core/arena.c`](../src/velo/core/arena.c), embedded in
> `velo_scheduler_t.scratch`, reset at the per-slice quiescent boundary, reached
> via `velo_scheduler_arena()`. Inline checked `velo_arena_alloc` + the checkless
> `velo_arena_reserve`/`velo_arena_alloc_checkless` fast path; chained chunks
> reused across reset (rewind-and-keep ⇒ no malloc/free in steady state, no QSBR
> needed given the single-owner/no-escape/slice-lifetime contract). Unit test
> (`tests/unit/test_arena.c`) + microbenchmark (`tests/bench/bench_arena.c`,
> registered smoke) sweeping the candidate record sizes — before/after numbers
> (malloc vs. arena vs. checkless) recorded in [`docs/arena.md`](arena.md), which
> also documents the design. **Leverage-not-need:** the
> primitive + the per-scheduler seam landed, with **no live consumer wired yet**
> (no clean slice-reset fit today). Deferred follow-ons listed at the end of this
> section. The salvage notes below are the original description.

**Source:** `../cloudc/old-cloudc/types/ptrie/bank.h` (clean); `../cloudc/mem.c`
(unfinished scratch around the same idea — ignore the half-written CAS paths).

A fixed-size **bank** is a block carved into a header plus a region, allocated by
bumping an `ap` pointer *downward* toward `base`. A **memory** pool owns N banks
(N ≤ 64) tracked by a free-bank bitmask; each handed-out bank is stamped with a
monotonically increasing `generation`. Highlights worth keeping:

- **Checkless bump fast path.** `bank_malloc_checkless` (no bounds check) is, per
  the prototype's own notes, ~3× faster than the bounds-checked `bank_malloc`
  and ~10× faster than the CAS-guarded `bank_malloc_r`. The pattern: validate
  capacity once at a coarse boundary, then bump without per-alloc checks.
- **Compressed 32-bit pointers.** `bank_get_offset32` / `bank_get_ptr32` pack the
  bank id into the low bits and the in-bank offset into the high bits, so a node
  can reference another in 4 bytes instead of 8. Directly reusable for **ptrie
  node references**, where halving pointer width shrinks nodes and improves
  cache behaviour.
- **Generation tagging** gives a cheap epoch stamp per bank — useful for
  region-based reclamation or ABA avoidance.

**Why Velo might want it:** the runtime currently leans on `malloc` + QSBR for
ptrie nodes and per-task/value allocation. A per-scheduler bank arena (one owner
thread, no locking on the hot path) could cut malloc pressure on the allocation
hot paths and pairs naturally with the share-nothing scheduler model.

**Shape if pursued:** a `velo_arena` in `core`, owned per-scheduler, exposing a
checkless bump API plus a reset/retire path that hands spent banks to QSBR.
Respect the layering — `core` only, no upward deps. Start with a unit test
mirroring `bank.h`'s benchmark loop before wiring it into anything live.

**Original design intent (worth honouring):** the oldest prototype already framed
this as *"the queue arena each worker owns to pass messages in queues"*
(`wondercore/wondercore/config-options.h`, `queue-arena.h`). I.e. a per-scheduler
arena was meant to back the **message payloads** a scheduler pushes into queues,
not just generic allocation — which ties this item to the fan-in queue (item 3):
the queue carries cheap handles, the arena owns the bytes. A `core_allocator_t`
**pluggable malloc/malloc0 vtable** (`wondercore/wondercore/allocator.h`) was also
sketched but is deliberately *not* recommended — hot-path indirection for little
gain; keep allocation direct.

**Best worked variant — size-classed pools:**
`meta-bcode/src/cloud_c/features/allocation/pool8.h` is the most polished take. A
pool is a 512-byte **aligned** block (`posix_memalign`), so any pointer into it
recovers its pool header with one mask (`ptr & ~0x1ff`) and addresses its slot
with a **1-byte** offset (`(ptr & 0x1ff) >> 1`) — i.e. an 8-bit intra-pool handle,
even cheaper than the bank's 32-bit offset. Allocation is a lock-free CAS bump;
pools chain into groups; and a pool carries a `closed` **timestamp** so a whole
pool can be retired as an epoch once quiesced (a natural QSBR fit). If item 1 gets
built, weigh bank-style banks vs. these aligned size-classed pools — the
alignment-locates-the-pool trick is the nicer pointer encoding.

**Independent confirmation:** `old-cloud-c`'s TODO reaches the same conclusion from
a different direction — to fix an ABA race in its **synchros**, it notes *"use
memory pool allocator (each thread has own pool)."* A per-scheduler pool isn't just
a throughput optimisation; it also sidesteps cross-thread ABA on lock-free
structures. Another reason this item earns its place.

**Two more techniques worth lifting** (`older-threadmill/threadmill/allocator/`):
its `region_allocator.h` / `frame_allocator.h` are clean, MIT-licensed, header-only
lock-free bump allocators that add ideas the bank/pool variants lack —
(1) **per-allocation finalizer callbacks** tied to the region's lifetime
(`region_malloc_with_cleanup(size, cb)` runs `cb` when the region is cleared), so
arena-allocated objects can still own external resources; and (2) a **two-bank
"frame" allocator** that flips between two banks (`frame_swap`) and copies forward
only the pointers you registered with `frame_keep_ptr` — a manual, GC-free
two-space copy at *frame* granularity, with the live bank tagged in the pointer's
low bit. Good fits for scoped/per-request allocation where a whole frame is
reclaimed at once. (`old_ctrie/README.md` (2020) states the contract crisply:
one initial `malloc`, nothing ever individually freed, and a **two-generation
sliding window** — after a `frame_swap`, allocations from the generation *before
last* become unreachable, so anything still live must have been copied forward.)

**Arena-as-call-stack variant:** `old/cloudc/cloudc/types/runtime/arena.h`
(tested) is a third shape worth knowing — one tagged arena that is simultaneously
a heap *and* a coroutine **operand/frame stack**: objects push downward from the
top (`sp`) while a frame pointer (`fp`) rises from the bottom, overflow when they
meet. The arena id is packed into header bits 32–47, size in the low 32. It's the
allocator tuned for the stackless-coroutine frame use case (Velo's embedded
`*_base`/`*_top`/`*_max` triplets do this per-task today); a shared per-scheduler
arena that backs *all* tasks' frames is the generalisation. (Note its
`cc_arena_new` has a `malloc(sizeof(size))` typo — concept sound, code isn't.)

## 2. Ptrie node-layout / branching-factor analysis — ✅ DONE

> **Done:** folded into [`docs/ptrie/node-layout.md`](ptrie/node-layout.md) (the
> W = 1…10 header-packing table, the `TRIE_LOG.txt` insert/find/GC-round
> baseline, and the `old_ctrie` HAMT lineage note), linked from the ptrie
> README. The notes below are the original salvage description.

**Source:** `../cloudc/CTRIE.txt` (and `TRIE_LOG.txt` for the GC-round
benchmarks).

`CTRIE.txt` tabulates, for branching factor W = 1…10, how the node header packs:
prefix bits, prefix length field, bitmap width, resulting `max_level`,
`max_branches`, node size in bytes, and leftover header bits. Velo's ptrie is
fixed at 32-way (W = 5). This is **reference design material** for any future
attempt to tune the node layout (e.g. shrinking nodes for cache, or widening for
shallower trees).

**Action:** no code. Fold the table into `docs/ptrie/` as a design note (or link
it from there) so the trade-off analysis isn't lost. The `TRIE_LOG.txt`
insert/find/GC-round numbers are a useful historical baseline to compare against
if ptrie performance ever gets revisited.

**Lineage note — the original HAMT:** `old_ctrie/ctrie.h` (2020) is the seed
Velo's ptrie grew from — a 16-way (4-bit-nibble) bitmap trie with popcount-indexed
sparse child arrays, but keyed on a **hash** of a generic key with `hash`/`equal`
callbacks and **collision buckets** (and a `CTRIE_MULTIMAP` switch for multiple
values per key). Velo's ptrie went a different way: keyed *directly* on `uint64_t`
(the key is the path, no hashing, no buckets), with a separate `hashmap.c` for
hashed keys. The one idea here Velo doesn't have is a **persistent, lock-free-read
hashmap** — i.e. the ptrie's copy-on-write + QSBR treatment applied to *hashed*
keys with collision buckets (a Clojure-style `PersistentHashMap`). If a
many-reader hash map ever needs the lock-free-read story `hashmap.c` lacks, this
HAMT-with-buckets shape is the starting point. (The code itself is buggy and
incomplete — seed, not reference.)

## 6. Declarative validation column in the CLI/config X-macro — ✅ DONE

> **Done:** each `cli_options.spec` row carries a `valid` expression over the
> candidate value `v` (the `cores` row is `v >= 1 && v <= VELO_CONFIG_MAX_SCHEDULERS`).
> `cli.c` generates a per-option validator, `cli_store` evaluates it after
> conversion (uniform diagnostic; INT overflow clamped so a wrapped cast can't
> slip past), and `cli_parse` returns bool. The hand-rolled check left `main.c`;
> `MAX_CORES` now aliases `VELO_CONFIG_MAX_SCHEDULERS`. The notes below are the
> original salvage description.

**Source:** `../wondercore/wondercore/config-options.h` — its `Option(...)` table
carries, per row, a **validation expression** alongside the type, default, and
description (e.g. `value_int >= 0 && value_int < CORE_MAX_NBR_OF_WORKERS`) plus
separate short/long descriptions.

Velo's `include/velo/cli_options.spec` is the direct descendant of this table but
**dropped the validation column**: the `cores` row documents "1-64" only in its
help string, and the actual bound check lives by hand in `cli.c`. Adding a
validation-expression field to the X-macro row would put each option's constraint
back at the single source of truth — the consumer that generates the parse/store
arm could expand it into the bounds check and into the `--help` metavar, so the
documented range and the enforced range can't drift apart.

**Shape if pursued:** extend the `X(...)` row with a validation token and update
`cli_store()` in `cli.c` to evaluate it (emitting a uniform "value out of range"
diagnostic). Small, self-contained, and squarely in the spirit of the existing
spec. The only real cost is one more column on every row.

## 9. Structured concurrency + polymorphic blocking — ✅ DONE

> **Status: both phases shipped.** `velo_nursery` (include/velo/nursery.h,
> src/velo/core/nursery.c) gives blocking **spawn/join** (Phase 1, commit `240ac49`):
> a parent spawns N child tasks and parks until all complete, built on the messaging
> tier — a child reports completion via `velo_subtask_complete`, the parent joins via
> the mailbox-consumer pattern + `BLOCKED_RECEIVE`. Children self-free on completion.
>
> **Phase 2 adds cooperative cancellation** — the true-nursery / scope-ownership part
> (the `domain.velo` `with Domain()` guarantee). `velo_nursery_cancel` terminates the
> outstanding children and joins their unwinding, built on a new general
> **control-signal primitive** (`velo_task_signal` / `VELO_TASK_SIGNAL_TERMINATE`,
> include/velo/task_pipeline.h) that the home scheduler applies on its own thread, so
> it reaches **light (mailbox-less) tasks** race-free — the missing piece, since
> nursery children carry no mailbox. The nursery tracks only outstanding children (ids
> forgotten as completions drain) so a cancel never signals a recycled registry slot.
> Full design: [`docs/structured-concurrency.md`](structured-concurrency.md).
>
> **Phase 3 adds failure handling.** A failed child (cooperative
> `velo_subtask_fail`, or simply returning `VELO_TASK_FAIL`) auto-cancels its
> siblings and latches `velo_nursery_failed`; the runtime reports a child to its
> owner *however* it ends, through a `report_to` back-link (an id, kernel-style) the
> scheduler's terminal path acts on — so an **uncaught** failure can neither hang the
> join nor leak the child's registry slot. The `VELO_NURSERY_JOIN` scope macro also
> shipped.
>
> *Deferred (follow-ups, not blockers):* a multi-level supervisor/restart layer
> (→ #17), cross-core join coverage, load-balanced child placement, and a join
> timeout (needs #15). The polymorphic-blocking idea below is still unimplemented.
> Original provenance follows.

**Source:** `../hohto/old/tests/spawn/spawn.c` and `blocking/blocking.h`.

Two task-composition ideas from hohto, recorded honestly about their maturity:

- **Structured spawn/join (nurseries).** `hohto/old/tests/spawn/spawn.c` reads
  beautifully — nested `HOHTO_SPAWN(child, fn) { ... }` blocks with a
  `HOHTO_JOIN(a, b, c) { ... }` barrier whose body sees each child's `->value`
  result. Scoped child tasks with a join barrier is exactly the model worth
  wanting — but in hohto `HOHTO_SPAWN`/`HOHTO_JOIN` are **defined nowhere**, just
  aspirational test code. **The working reference is `old-cloud-c`'s `subtasks`
  feature** (`features/subtasks/request_{spawn,join,terminate}.h`, `parent.h`,
  `children.h`): `DOWN_REQUEST_SPAWN` creates a child task, `task_attach`es it to
  the parent, and schedules it with load balancing; `DOWN_REQUEST_JOIN` blocks the
  parent until the child finishes; parent/child links make termination cascade.
  NEWS clocks it at ~350k spawns/sec. *That* is the spawn/join semantics to study
  for a Velo task-API nursery — hohto only showed the desired surface syntax.
- **Polymorphic blocking condition.** hohto's `blocking.h` models a block as an
  *object* with a vtable `is_runnable(self)` predicate the scheduler re-tests to
  wake the task, instead of a fixed set of block reasons. `old-cloud-c` takes the
  pragmatic middle ground — a compact `blocked_reason : 8` bitfield on the task
  (`features/blocked/blocked.h`) tagging *why* a task parked, for diagnostics and
  feature-specific wake logic. Velo today blocks with `VELO_TASK_STATUS_BLOCKED` +
  an external re-queue; either a reason code or a first-class blocking object would
  generalise that (block on a timer, a queue, a join barrier, an fd — all one
  shape). Relatedly, `old-cloud-c`'s **synchros** (`features/synchros/`) are a real
  cross-thread primitive worth knowing: `SYNCHRONIZE(cb, task, arg, …)` runs a
  callback inline if you own the task, else ships it as a `synchro` object onto the
  owner thread's atomic `issues` list to run at its next queue boundary — i.e. safe
  "run this on the task's owner scheduler," which is how threadmill woke the far end
  of an ITC connection without data races.

**Status:** vision for the ergonomics, but — unlike most vision items here —
`old-cloud-c` proves the mechanics work. Both belong to the same future as the
dataflow model (item 4) and sit on top of Velo's task/scheduler primitives.

## 12. IO multiplexing: block tasks on fd readiness — ✅ DONE

> **Status: shipped** (commits `b7f6bbe`, `c8c36ab`, `ce90094`, `2d142e3`).
> `velo_io_wait(self, fd, events)` parks a task on fd readiness; the engine
> `poll()`s and wakes it (readiness model). "Has IO" keeps the engine alive, so a
> server task can block on a socket without the run loop exiting. Phase 2 added a
> per-scheduler **wakeup self-pipe** so cross-core delivery / shutdown break a
> blocking `poll(-1)` instantly (no multicore interim). POSIX `poll`; Windows
> stubbed (`WSAPoll`/IOCP still future). The `--shell` server is the first
> consumer. Full design: [`docs/io-multiplexing.md`](io-multiplexing.md).
>
> *Not yet done (future):* `epoll`/`io_uring` backends; migrating the remaining
> busy-poll callers (`shell_client.c` stdin, the in-process REPL in `shell.c`).
> The rest of this section is the original prototype provenance.

**Source:** `../old-cloud-c/threadmill/features/io_multiplexing_poll/` — a real,
unit-tested feature (TODO eyes `io_uring` next).

This is the one capability the whole lineage keeps wanting and Velo doesn't yet
have: a task that **suspends on an fd and is woken by the scheduler when the fd is
ready**. Each OS thread keeps a `pollfd[]` and a parallel `io_tasks[]`; the
scheduler's IO hook runs `poll(fds, n, 0)` every tick and, for each ready fd,
pushes the owning task back onto the ready queue. A task calls
`DOWN_REQUEST_READ_FD(fd, buf, size, &bytes)`, parks, and resumes with the `read()`
done once POLLIN fires; `request_poll_fd`/`unpoll_fd`/`write_fd` round it out. The
thread's "has work" test includes "any polled fds," so the scheduler stays live
while only IO is outstanding.

**Why Velo wants it:** today Velo's schedulers run compute and hand off via
mailboxes; `ipc.c` can `poll` an AF_UNIX socket, but there's no general "block this
task until *this* fd is readable/writable, and wake it from the scheduler loop."
That facility is what turns Velo from a compute runtime into a **networked/async-IO
runtime** — the precondition for the server/shell-over-socket and the "cloud"
direction every prototype reached for. It also gives the polymorphic-blocking idea
(item 9) its most important concrete block reason.

**Shape if pursued:** a `core` IO-readiness registry per scheduler (start with
`poll`, leave room for `epoll`/`io_uring`), a `VELO_TASK_STATUS_BLOCKED` variant
keyed to an fd, and a scheduler hook that drains ready fds into the ready queue at
slice boundaries. Keep it cooperative — non-blocking fds, `poll` timeout 0, never
stall a scheduler that still has runnable tasks. The Windows story (no `poll` on
SOCKETs the same way) needs `WSAPoll`/IOCP or a documented degrade, like `--shell`.

**Buy-vs-build, settled long ago:** the *original* async-IO in the lineage
(`ideariihi/aiflow`, 2020) was **libuv** — a full event loop plus a worker
thread-pool (`on_peer_connected`/`on_peer_read`/`on_work_submitted`) — talking to
PostgreSQL via `libpq`. By `old-cloud-c` (2022) it had become hand-rolled `poll`.
That arc is the decision in miniature: libuv is batteries-included but a heavy
external dependency at odds with Velo's lean, layered, cross-compiled core; the
hand-rolled `poll`/`epoll`/`io_uring` path keeps the dependency surface flat. Lean
home-grown is the right call for Velo — but libuv is the named "buy" alternative if
networked IO ever needs to ship fast. (`OptiPlex/cheerleader` (2020) chose a third
point: **libev**, with `ev_io` fd-watchers and `ev_timer`s wrapped as first-class
resource objects — `mainloop`/`io_watcher`/`timer` with `run`/`quit` methods. Note
its **timer** object is the natural home for `domain.velo`'s `sleep 50ms`: a one-shot
timer watcher that re-queues the task, exactly what the `→ io_uring timeout yield`
line wants. libev is the lighter "buy" than libuv.)

## 23. Compile-time diagnostics + the `@` meta layer — ✅ DONE

> **Status: shipped (2026-07-12), eight commits.** Not salvaged from the archive —
> this one grew out of a single question ("we only have compile errors; let's add
> warnings and lint issues") and pulled a whole seam behind it.

**What was missing.** Every `domain.velo` diagnostic was an *error*: sticky,
first-one-wins, fatal, reported through the single `velo_lang_eval_diag_t`
out-param. There was no way for the compiler to say *"this compiles, but you
probably didn't mean it"*, so a rule either rejected the program or did not exist.
That ceiling is why the mandatory-docstring rule had to be a hard error, and why
nothing could ever be advisory.

**Three severities** (`velo/lang/diag.{h,c}`): **`error`** (rejects), **`warning`**
(compiles, probably a mistake), **`note`** (compiles, a lint). Errors stay sticky
and stop the check; warnings and notes accumulate into a `velo_lang_diag_list_t`,
so one compile reports all of them. **The front end also puts its error into that
list**, which makes the list the single reporting channel — every diagnostic, in
one pass, each with its own source file. `--warnings-as-errors` / `--notes-as-errors`
(two `cli_options.spec` rows, so the env vars come free) promote a tier; promotion
is the **driver's** policy, applied before a single opcode runs.

**Each diagnostic names its own file.** A merged multi-file program has one AST but
several sources, so `velo_lang_diag_t` carries a `path` (NULL = the file being
compiled). This replaced the old hack of splicing the path *into the message text*
while the renderer printed one too — the file came out twice, the wrong one first,
and a long path ate the 160-byte message.

**The `@` meta layer** (`velo/lang/meta.{h,c}`) — `@` marks **compile-time
evaluation**. An `@attribute` is never executed and never reaches a backend as
code; it is interpreted while the program compiles, and what it produces is a
compile-time effect. It is its own module from day one because much more is coming.
The lexer, parser and AST carry an arbitrary `@name[args]` / `@name(args)` (a
`VELO_AST_META` node), so **adding an attribute is a row in `g_attrs`, not a
grammar change**. The pass runs inside the shared type check, which is what puts
`@` on *every* backend's path.

**Two forms, told apart by the bracket** — the distinction the language already
draws, where `[…]` is the compile-time bracket (`list[int]`) and `(…)` is the call:

- a **decorator**, `@name` / `@name[args]`, *parameterises the declaration below
  it* (or the module, above its docstring). Held in that node's `metas` list. Its
  arguments are a call's: positional, then keyword — `@extern[header="matrix.h"]`.
- an **action**, `@name(args)`, decorates nothing: the compiler **invokes it where
  it stands**, in source order, as it reads the file. Held in the program's
  `actions` list — deliberately *not* in `items`, which is the declarations: an
  action lowers to no code, and a `META` node among the declarations would have to
  be skipped by every top-level walk in the checker and both backends, where the
  one that forgot would walk into it with uninitialised state.

`@deprecated` (a decorator):
- On a **task**: every *call* warns, at the call site — including across an import.
- On a **module** (above its docstring): every `from X import …` warns **once**, at
  the import, where the dependency is declared; running the module directly warns
  once; and every task it exports records the deprecation in its `velo_task_info_t`.
- A use *inside* deprecated code does not warn (the C/C++ rule — code on its way
  out may call its deprecated peers).

`@compile_error("msg")` / `@compile_warning` / `@compile_note` (actions): report
`msg` verbatim, at the line the attribute stands on, at that severity — the author
writes the diagnostic. The action pass runs at the FRONT of the check (a decorator's
runs at the back), because an action fires as the compiler *reads* it: an
`@compile_error` guarding a stub reports itself instead of being buried under the
type errors of the stub it guards. Promotion applies (`--notes-as-errors`), and an
imported module's actions fire as that file is read, attributed to *it*.

**The compile-time EXPRESSIONS** — `@typeof(x)` (the static type of `x`, standing
wherever a type does), `@typename(x)` (that type's name, as a string literal), and
`@if` / `@elif` / `@else` (a statement that picks an arm at compile time). The front
end **EXPANDS** them: the live `@if` arm is spliced into the enclosing block, a
`@typename` is rewritten into the STRING it evaluates to, and a `@typeof` annotation
is rewritten into the TYPE node that spells its type. **The dead arm is never
type-checked** — which is what lets each arm assume its own types — and **no backend
ever sees a meta node**, so the gate/emitter drift trap does not apply. A condition
must be foldable (a `@typeof` comparison, a bool literal, `and`/`or`/`not`); a merely
runtime condition is an ERROR, never a silent demotion to a runtime `if`.

Three seams this established, each of which drew blood:

- **An expansion must not free — it must ORPHAN.** The checker retains an expression
  NODE (`tc_op_check_t::node`) to re-validate a generic's operator per instantiation,
  *after* the walk. A subtree expanded away is exactly the kind a later pass forgets
  it points into. Dead subtrees go on the PROGRAM's `orphans` pool (like
  `owned_texts`) and die with the program.
- **The PROVISIONAL pass must neither mutate nor GUESS.** The return-inference
  fixpoint re-walks unannotated bodies with the environment incomplete. Splicing there
  makes a guess permanent; even *walking* the guessed arm is unsound, because
  inference's join only WIDENS — a dead arm returning `float` retypes an `int` task
  and never retracts, so the program's TYPE depends on declaration order, with the two
  backends disagreeing about the same source. It now fails closed (`meta_undecidable`
  → `ret_unresolved` → the fixpoint retries).
- **A rewritten annotation is RE-RESOLVED**, so its spelling must round-trip exactly.
  Three bugs lived here: a future has no annotation name at all; a two-parameter
  generic struct stores its second argument where a dict stores its KEY (opposite
  orders); and a function type is spelled by its SHAPE, so a rewrite copying only the
  fields a NAMED type uses yields a nameless node.

**SPECIALISATION INSIDE GENERICS — ✅ SHIPPED (`23d9afd`, front-end monomorphization).**
A generic task's body is now checked ONCE PER INSTANTIATION, against its own CLONE of
the tree, so inside a clone `x` really IS an int and `@if @typeof(x) == int:` folds. One
source task becomes two C functions, each holding only its live arm — and neither arm
type-checks for the other's type, so it compiles at all only because the dead arm is
never checked. The checker retargets the calls and drops the generic originals, so the
program reaching a backend holds only CONCRETE tasks: **both backends needed no changes.**
See §24 for what it unlocked, what it cost, and what is left.

(Still not yet: naming a `dict[K, V]` in an `@if` condition — a subscript takes one index
in the expression grammar.)

**Docstrings, settled.** Always `"""…"""` (a plain `"…"` — or an f-string — in a
docstring position is a parse error). Module = mandatory; task/method = a note;
struct = fully optional and inert. They **flow into the generated C**, reflowed to
the block-comment shape.

**Dead code is a note.** Any expression statement that can neither act nor raise —
including the `==`/`=` typo, which gets its own message. `pass` was added so a
block can be left *deliberately* empty, which is what makes a dead literal
unambiguously a mistake.

**Load-bearing seams this established:**

- **The loader owns the module graph.** `merge_program` keeps every module's
  *declarations*, not the modules — `from X import` nodes do not survive the merge —
  so any diagnostic *about* a module can only be raised in `loader.c`. `meta.c`
  still owns what an attribute *means*; the loader only supplies the site.
- **The C backend is a gate and an emitter, and they must agree.** A gate
  (`native_*_ok`) that accepts what the emitter cannot lower is a **segfault**, not
  a clean "unsupported" error — the emitter walks in with uninitialised state. This
  happened when `pass` was added. The emitter no longer trusts the gate. See the
  CLAUDE.md section "Adding a Language Construct".

**Open follow-ups:**

1. ~~**A field-less struct emits `struct velo_user_X {};`**~~ — ✅ **DONE.** It was
   worse than the pedantic warning it was filed as. The empty member list is a GNU
   extension, but it also made the struct **size zero**, and `velo_arena_alloc(a, 0)`
   returns the SAME pointer twice — so two distinct values *aliased*, and struct `==`
   (REFERENCE equality) answered true natively where the interpreters answer false. A
   silent backend divergence, not a lint.
   **Not** rejected in the checker: a field-less struct is a legitimate shape — a
   methods-only stateless value, or a doc-only **unit type** (the payload-free variant
   of a sum type; a bare empty body is already a parse error, so a field-less struct is
   always deliberate). Rejecting it would force a dummy field onto every unit variant.
   Fixed by emitting a placeholder member, which buys the identity back. Pinned by the
   `native_fieldless_struct` parity case — which must RUN, not merely type-check.
   The generalisation: the codegen-parity suite now compiles the emitted C with
   **`-pedantic-errors`**, so a GNU extension in generated C fails the suite instead of
   the user's build. That needed `VELO_TASK_INFO` (emitted into every generated program
   with no optional fields) to stop invoking a variadic macro with zero variadic
   arguments — it now forwards through an empty trailing argument.
2. **A collection literal statement (`[1, 2]`) is effect-free but not flagged** — a
   deliberate, recorded false negative; a one-case extension of
   `expr_is_effect_free` whenever it is wanted. (XS)

3. ~~**The LIBRARY is not `-Wpedantic`-clean**~~ — ✅ **DONE.** The two emitted-C
   helper-block string literals in `codegen.c` (4463 and 5367 chars) exceeded the
   4095-char limit ISO C99 compilers must support (`-Woverlength-strings`); each was
   split into two `fputs` at a helper-function boundary (byte-identical emission — the
   seam falls on an adjacent-literal boundary, and the run-the-emitted-C parity suites
   cover both blocks). With that cleared, **`-Wpedantic` (warn-only) now rides on the
   library + executable targets** (`VELO_STRICT_WARNINGS` in `src/CMakeLists.txt`,
   GNU/Clang only; test targets stay out — Unity is prototype-less), so a GNU
   extension is caught AT THE SOURCE, not three hops downstream in a user's build. It
   immediately surfaced one latent non-prototype (`velo_shutdown()` → `(void)` in
   `engine.c`). Left a warning rather than `-Werror` because `-Wpedantic`'s exact
   diagnostics drift across compiler versions. The emitted C and the public headers
   were already ISO C11 (the two codegen-parity suites at `-pedantic-errors`;
   `VELO_TASK_INFO` / `VELO_MODULE` / `VELO_LOG` de-GNU-ified).
4. **Per-hole f-string columns.** A diagnostic inside an f-string is attributed to
   the whole f-string (previously it was attributed to *line 1 of the file* — the
   sub-lex's coordinates). Per-hole precision is available if wanted: the source
   span of each hole is known while the desugar is built. (S)
5. **The next `@` forms.** A module-level attribute now has an anchor (the mandatory
   module docstring), and `@type` — compile-time type expansion — is the form the
   language has been pointing at. (M+)

---

*Provenance: distilled from the `../Projects/ideariihi`, `../old-wondercore`,
`../wondercore`, `../old_ctrie` (2020), `../async-ai`, `../async-coro`,
`../older-threadmill`, `../old-threadmill` (2021),
`../hohto/old` (2022), `../old-cloud-c` (2022–2023), `../old-threadmill2`,
`../cscript`, `../meta-bcode`, `../old/cloudc` (2024), `../cloudc` (2024–2025),
the `../Projects/Projects/metascript` repo with its `{III,IV,Lisp}` iterations, and
`../Projects/Projects/OptiPlex/cheerleader` (snapshot undated) on 2026-06-21.
Once those trees are archived/deleted, this document is the surviving record of
why they mattered.*

## 24. Front-end monomorphization — ✅ DONE (tasks B1, structs B2)

**Phase B1 — generic TASKS: ✅ DONE (`23d9afd`).** The checker clones each generic task
per instantiation, substitutes `T` out of every annotation (reusing the `@` layer's
`type_to_annotation`), renames it (`describe__int`), checks it as ORDINARY CONCRETE CODE,
retargets the call sites, and drops the generic originals. `velo_task_info_t` reports the
name the programmer wrote (`describe[int]`); the mangling is the backend's business.

Why cloning and not a cleverer re-walk: **a node carries ONE `rtype` and ONE `aux`**. Two
instantiations cannot record their answers on the same node. That single slot is the whole
reason a generic body could not be checked concretely — and it is the same slot that limits
generic struct methods (below).

**Three restrictions fell out, and they were all the same restriction** — the backends had
nothing to specialize *from*. Cross-generic calls; a generic struct's method on a
generic-typed receiver; a generic reached through a nested var-bearing binding. Plus the
16-instantiation cap, which meant "more than the monomorphizing BACKENDS can specialize" —
and they no longer specialize anything.

**Three bugs this drew, none visible from a green suite** (all caught in review):

1. **Clone identity used the BACKEND's notion of sameness** (native class, under which
   `list[int]` ≡ `list[str]` — one C variant). Two instantiations collapsed onto one clone
   and **a working program regressed**. It must be STRUCTURAL. The same bug stopped the
   monomorphization fixpoint dead, which is why polymorphic recursion never reached its cap.
   Do NOT loosen the shared `type_same` to fix this — the inference fixpoint depends on it
   staying conservative ("missing a change is unsound"); monomorphization gets its own
   `inst_type_same`.
2. **A function type has no NAME** — it is spelled by its SHAPE — so every one of them
   mangled to the token `x`, two clones shared a name, and the same C function was emitted
   twice. A clone name that is not unique is now an error, not two bodies sharing a sig.
3. `snprintf`'s return — the length it WOULD have written — used as the length written:
   a stack-buffer overflow in the clone's name.

Polymorphic recursion (`f(x)` calling `f([x])`) is bounded by type DEPTH, not instantiation
count: a program may legitimately use a generic at many types, but only a runaway one binds
a type a level deeper every round. The depth cap is a blunt backstop — see the follow-ups.

### Phase B2 — generic STRUCTS at multiple instantiations: ✅ DONE

The restriction *"a generic struct with methods must be used at a single instantiation"* is
gone. The design shipped as written: the checker clones the whole `STRUCT_DECL` per
instantiation — `Box__int`, `Box__str` — substituting `T` through fields AND methods, and
codegen's `velo_user_` + `owner->text` + `_get` naming specialized every method for free
(verified: neither backend changed by a single line). A methodless generic struct is
deliberately NOT cloned — its fields already project per instance through the recorded
type's elem/key.

**The ordering trap was dissolved, not dodged.** Instantiations are no longer discovered
from recorded rtypes; they are recorded EAGERLY, tc-side, at the two points where a
`Box[int]` type is *formed* — `ty_from_annotation`'s struct branch and `check_struct_ctor`
(`record_struct_binding`: real pass only, var-free tuples only; every value of the type
traces to one of the two). With discovery independent of checking order, everything checks
first (generic method bodies only as clones, inside the same task+struct fixpoint in
`monomorphize` — a task clone can construct `Box(x)`, a method can call a generic task),
and the rewrite runs ONCE, after all checking, in four steps: retarget ctor callee lexemes;
rewrite `Box[int]` annotations to the plain clone name (argument children ORPHANED into the
program pool — recorded rtypes still point into them); repoint recorded rtypes at the
clones by a REACHABLE-ONLY walk of the post-drop tree (the typeinfo pool holds stale
descriptors from quiet inference rounds — chasing those was the bug this shape avoids),
failing LOUDLY on an instance no clone owns; recompute every method call's receiver-struct
aux against the FINAL declaration order (dropping struct decls shifts codegen's
`struct_by_index`, and one recorded aux cannot name two clones — the VM never reads it).

**What it cost / the sharp edges that surfaced:**
- New rejects, each turning an impossible-to-monomorphize shape into a named error: an
  uninstantiated generic-with-methods (its method bodies would otherwise ship UNCHECKED,
  the task rule's twin); a bare `Box` annotation (no single clone to mean); a sum variant
  naming one (the name leaves the program); a METHODLESS generic holding a methodful one at
  its own type parameter (`type_opens_mono_struct` — no concrete tuple to rewrite, dangling
  decl otherwise); polymorphic recursion through a struct (a method making `Box[[T]]`),
  depth+count capped in `record_struct_inst`.
- A recorded descriptor keeps no function signature, so the repoint matcher relaxes
  `TY_FUNC` and demands a UNIQUE clone match (two clones differing only in a function-typed
  argument would otherwise be indistinguishable — refuse, don't guess).
- The generic-struct half of the deferred op-check post-pass died: a clone's concrete body
  check subsumes it (`Box[List[int]]`'s `self.value < other.value` now fails in the clone
  like a direct `list < list`; the old test still fails, at the same severity).
- The opaque render leaks the mangle (`#Box__int`) for a `__str__`-less struct — both
  backends agree (parity holds); neither reads `src_name` for structs. Accepted.
- `except Oops[int]:` works across cloning (the arm's annotation rewrites like any other);
  a bare `except Oops:` on a methodful generic is the bare-annotation error.
- Match PATTERNS naming a generic struct still error as before B2 (`unknown type 'T'` —
  pattern field types resolve unsubstituted); making patterns instantiation-aware via the
  subject's type is possible now that clones exist, but is its own small slice.
  DONE (gitea #609): a pattern resolves against the subject's instance (or clone) and
  a monomorphized generic's pattern is renamed to the clone it binds.

### Follow-ups (from B1, none blocking)

- ✅ DONE: the PROGRAM node's `flag` records the completed rewrite; a second check of the
  same tree skips the whole monomorphization complex by declaration, not by accident, and
  typecheck.h now says the pass REWRITES the program.
- ✅ DONE: `build_task_sig` returns the signature's INDEX; `monomorphize` holds each clone's
  sig by index instead of re-finding it by name (where a collision handed back the wrong
  one). Also: a call-site recording OOM now FAILS the check (the old `call_sites_oom` flag
  was read by nobody — an unrecorded call is a call never retargeted, a quiet miscompile).
- ✅ DONE: the deferred `op_checks` machinery is DELETED entirely (`tc_op_check_t`,
  `record_op_check` + 6 call sites, `op_constraint_ok`, `cur_generic_struct`, both
  re-validation post-passes) — B2 made it provably dead (no generic body is checked in the
  real pass; every operator validates concretely in a clone). `cur_generic_task` stays, with
  one reader: `fail_if_generic`, whose TRUE return in the quiet inference pre-pass stops a
  `@typeof` from folding while `T` is abstract.
- ✅ DONE: `subst_tparams`'s replacement is total (`aux`/`op`/`flag` come from the spelled
  node too — the old leftover `aux` was a STALE type-variable-context value the clone
  carried from the generic original).
- ✅ DONE: the sharp polymorphic-recursion discriminator is the GROWTH CHAIN. Every
  instantiation records which clone's body was being checked when it was first seen, and
  every clone inherits its instantiation's parent — so ancestry is walkable, across task and
  struct clones alike. A decl re-instantiated at a type that strictly CONTAINS a same-decl
  ancestor's tuple counts one growth step; at `TC_MAX_GROWTH_STEPS` (8) the check fails with
  the precise runaway message. Mutual recursion (f growing through g) is caught in ~8 rounds
  — the depth backstop caught it only 30 clones later — while a deliberate, `@if`-bounded
  single growth step (`wrap(x)` -> `wrap([x])` whose bigger clone takes the non-recursive
  arm) stays legal, which "fail on the first bigger re-instantiation" would have rejected
  (that sharper-sounding rule is UNSOUND; the corpus pins the accepted case). The blunt
  `TC_MAX_INST_DEPTH` stays as defense in depth.

## 30. Own the mangling joint — one helper per family — ✅ DONE

> **Status: DONE 2026-07-17.** Landed before §26's mangling slice, which is the
> change that would otherwise have paid slice 0's cost again, doubled. The
> record below is kept because it is the argument for the shape of the fix.

**The evidence.** Slice 0 (`0e8a126` — reserving `___` and `velo__`) took
**four review rounds and produced three real defects**, and every one was the
same shape: **two places that must agree, and only one moved.**

| round | the defect | how it would have shown |
|---|---|---|
| v2 | moved the collision **check**, not the **~30 emitters** | **silent** shadow (VM 3003, native 12) — and it deleted the only test that catches it |
| v3 | replaced `%s__`, missed `fputs("__")` in the generic-struct joint | `Box__int` forgeable (VM 1000; the C would not compile) |
| v4 | moved the **joints**, not the **8 comments** specifying them | one comment sat *two lines above* the `fputs` v3 missed |

None of these were carelessness in a way more care would fix. They are what a
**sweep** is: one grep pattern away from a miss.

**The root cause: the joint is SPELLED, not OWNED.** `___` lives at ~40 sites
and is spelled **five different ways**, so no single grep can find them all:

| # | mechanism | where |
|---|---|---|
| 1 | `fputs("___", cg->out)` | `codegen.c:1928,1932,4083` |
| 2 | `snprintf(…, "___%s", tok)` | `codegen.c:1979,1984` |
| 3 | `snprintf(cand, "%s___%s", …)` — the **collision check** | `codegen.c:965` |
| 4 | `mangled[mlen++] = '_';` **×3, character by character** | `typecheck.c:6841,7091` (twins) |
| 5 | `"%s___k"` **inline in a format string** | `codegen.c:7304–7460` (~35) |

Mechanism 4 is invisible to a grep for `___`. Mechanism 5 hides the joint inside
a `for (int64_t %s___k = 0; …)` literal. **A sweep cannot be made reliable
here; the sweep has to stop existing.**

**Two implementations of one rule, today.** `emit_struct_suffix` (streaming,
`fputs`) and `struct_suffix_str` (buffered, `snprintf`) both compute the
instantiation suffix and **must agree** — v3 is precisely what happens when they
do not. `typecheck.c`'s two mint sites are likewise twins of each other.

**A live instance, in the tree when this was written.** `FOR_TEMP_SUFFIXES[]`
was the collision check's list of what the loop emitters mint. Its own comment
recorded that it *was* `{start,stop,step,count,k,seq}` while the emitters minted
`lst`/`d`/`s` and no `seq` at all — **three unchecked and one imaginary**. It
agreed only because someone noticed. Nothing made it agree. It is now deleted:
the check iterates the same role table the emitters mint from.

**The fix: one helper per family, in a header that owns the rule.** A new
`include/velo/lang/mangle.h` — the lexer *reserves* the joint, the checker and
codegen *mint* with it, and today those three files each spell it themselves:

- **`VELO_MANGLE_SEP`** — `___`, one spelling, read by every minter **and by the
  lexer's reservation**. Mechanisms 1–4 collapse into it.
- **a for-temp ROLE enum + `velo_mangle_for_temp(buf, cap, base, role)`** — and
  the collision check iterates **the same enum**. A role the emitter mints but
  the check does not know becomes **unrepresentable**, which is strictly stronger
  than `FOR_TEMP_SUFFIXES[]` being correct.
- **one suffix builder**, buffered; the streaming emitter calls it and writes the
  result. `emit_struct_suffix` and `struct_suffix_str` stop being two answers.

**The test is "nothing changed"** — byte-identical output across the 1230-case
corpus — the same proof shape as §26 slice 1, and the reason these two belong
back to back rather than merged: **do the refactor while the output is frozen,
then change the output.**

**Scope boundary.** This owns the joint; it does **not** close the C namespace.
`velo_user_<Struct>_<method>` joins two user names with a **single** `_`, so
struct `A` + method `b` still collides with `task A_b` — that, plus
`velo_cgstr`, `switch_` (emit_ident's keyword escape), and `velo_user_main_run`,
are listed in `docs/lang/README.md`'s leak list and are **§26's** to close, by
codegen owning the namespace for user names.

### What shipped

`include/velo/lang/mangle.h` (+ `mangle.c`) owns `VELO_MANGLE_SEP`, the two
reservation predicates, and an X-macro **role table** that generates the enum,
the spellings, and a `_Static_assert` per row that a role fits its buffer. The
collision check iterates that enum, so `FOR_TEMP_SUFFIXES[]` is gone. The two
streaming/buffered twin pairs in codegen (`emit_mangle_ctype`/`mangle_ctype_str`
and `emit_struct_suffix`/`struct_suffix_str`) had their **decision** factored out
(`mangle_ctype_parts`, `struct_suffix_args`) rather than being collapsed — the
streaming halves are unbounded by design and the buffered ones truncate, so the
mechanisms must differ while the answer may not. `typecheck.c`'s two char-by-char
twins now call the `name_append` that sat 200 lines above them.
`scripts/check-mangle-joint.sh` + a pre-commit step keep the easy path honest.

**Proof:** emitted C byte-identical across all 47 examples and probes covering
all 8 roles + the 2-arg struct suffix (paths the corpus never reaches); VM output
identical against a pristine `0e8a126` build; 84/84; tidy 0.

**Three lessons worth more than the refactor:**
- **The teeth-check must use a DISJOINT spelling.** `"____"` is a *superstring*
  of `"___"`, so a leftover hand-spelled site hides inside it and the check
  passes. `"_Q_"` is what actually proves the joint moved.
- **Two verification pipelines silently reported success while checking
  nothing.** `grep -E '"[^"]*___'` matches NOTHING under ugrep 7.5.0 (which ships
  as `grep` here); and a `| head -30` truncated tidy's output at exactly the line
  carrying its one finding. Both returned a confident clean. A check you have not
  watched FAIL is not a check — which is the same claim as #30's, one level up.
- **The fix reintroduced its own defect class**, caught in review: `char
  base[160]` beside a derived `CG_FOR_TEMP_NAME_MAX`, two bounds that must agree
  with nothing making them. Naming the bound is the whole point.

**What is NOT owned, and is documented as such:** `VELO_MANGLE_RUNTIME_PREFIX`
owns the lexer's **reservation only** — codegen spells `velo__` at ~419 sites, so
moving the constant unreserves a namespace the generated C still uses. It sits in
mangle.h next to the joint and is *not* its equal; the header says so.

## 33. The loop-variable collision — ✅ DONE (the gate declines it)

**Status 2026-07-20: CLOSED.** The parked branch's four reviewer Blockers were
fixed and the fix landed; the cross-cutting entry above records the shipped
rule. What closed each Blocker, in the order fixed:

- **The generic `inst` pointer compare — DROPPED.** The premise (the checker
  forbids one name holding two instantiations of one generic struct) was
  verified directly — `mut b: Box[int] = Box(1)` then `b = Box("x")` is a
  checker error — and is now PINNED by a test, so if the checker ever loosens,
  the gate's identity is flagged as needing the instantiation back.
- **CT_SUM / CT_PROTOCOL — one absorption rule,** made DIRECTIONAL because the
  FIRST binding is what types the declaration: a tagged (`velo_cgproto`)
  declaration absorbs a later struct or tagged binding; nothing absorbs a
  scalar; and a struct-typed declaration absorbs no later tagged binding
  (`c = A(3)` then `mut c: S = pick()` declines).
- **Parameters — the probe is seeded from the matching param**
  (`param_ctype`/`param_struct`), mirroring `native_local_type`'s param-first
  lookup. Fault-injected: with the seed neutered, `task f(n: P)` then
  `mut n: int = 5` is accepted and the emitted C fails exactly as predicted
  (`n = 5` against a `struct velo_user_P *`).
- **The match-capture sentinel is now EXPLICIT:** the visitor marks a capture
  by its `VELO_AST_MATCH_CASE` node kind (which no binding statement can be)
  instead of running `binding_ctype` over a pattern. Captures coexist with
  each other — one name captured in two arms stays native — but not with any
  other binding kind; and the arm-BODY recursion is now tested (a `mut n: int`
  inside an arm body collides with an outer loop var and declines).

A probe of the CHECKER's actual surface narrowed Blockers 2–3: a plain `s = 5`
against a sum/protocol-typed local is rejected by the checker (an assignment,
not a rebinding), so the collision's accepted spelling is the re-let
`mut s: int = 5` — that is what the gate guards and the tests pin.

**Still a decline, not a lowering.** Representing a re-bound name natively
needs a C name per (name, ctype) and per-use resolution — item #31's name
allocation. When that lands, this gate clause simply gets deleted.

### The lessons, which outlast the branch

**Five versions, and not one of the four failures was caught by reading.** Three
were OVER-declines that broke real examples and a shipped parity case; they
surfaced only by re-running the corpus. **The metric that caught two of them:
count how many of `examples/*.velo` still emit native C — it must stay 54.** Run
it after ANY gate change: a refusal that is correct in the abstract can still
refuse real code.

**Version 2 violated #30's own rule inside the edit that applied it.** It
factored `binding_ctype` so the gate and emitter could not disagree about a
binding's TYPE, then hand-copied the traversal so they could disagree about what
a binding IS. Copying looked cheaper because the existing traversal was a
first-match SEARCH, not a structure anything could iterate — the abstraction was
not there to reach for. **When copying a walk looks easier than reusing one,
that is the signal to factor it, not to copy.**

**Asking the right question is not the same as verifying the answer.** Blocker 1
exists because the parameter loop was removed and the reviewer was ASKED to
confirm parameters were still covered, rather than the coverage being checked
directly.

**Read the emitter to the END.** Blockers 2 and 3 both come from reading
`emit_native_type` only as far as the branch that was needed; `CT_PROTOCOL` and
`CT_SUM` share a spelling several lines further down.

**Process, recorded because it was broken twice while being written down:** do
not modify the tree mid-review (the reviewer read a stale `docs/backlog.md`
both times), and hand it a FINAL diff with the fault injection already run.

Why this is HARD rather than merely fiddly — the five implicit concepts and the
flat-declaration/flat-scope impedance mismatch — is written up under #31, which
this case is the strongest argument for.

## 39. List[enum] == over-declines natively — ✅ DONE (with its tier-2 comparison siblings)

Closed with its two comparison siblings in one slice: CT_ENUM joined
the list-== element whitelist (the dict arm beside it always had it);
float MEMBERSHIP compares by value (velo_cgset_f64_contains — the
census's membership twin of the float-== work; a raw slot scan
diverged on -0.0); and protocol == rides the same-sum {tag, obj}
identity predicate (the widening its own comment prescribed). Pinned
by native_tier2_comparisons (=1111). Original report:

Found adjacent to the boxing-== closure (2026-08-06), pre-existing: the
== gate's LIST element admission is INT|BOOL|STRING|FLOAT while the
DICT admission also carries CT_ENUM — `List[Color] == List[Color]` runs
on the VM but declines natively, though an enum element is a plain slot
compare. One token (`elem == CT_ENUM` in the list arm) plus a pin.

## 40. Defer-mutates-returned-var divergence — ✅ DONE (capture-first)

RESOLVED on BOTH the return and the fail edges: the native RETURN arm
hoists the return value into a block-scoped temp BEFORE the defer
bodies run (the VM's — and Zig/Go's — semantics; the tryprop path
already had this shape via its preamble), on the main, sync-helper,
fallible ok-wrap, and by-value tuple paths; the FAIL arm hoists the
error construction before the errdefer/defer bodies the same way (the
review caught the twin: VM 7 vs native 500). Pinned by
native_defer_return_capture (976705, all five legs independently
distinguishable) + native_defer_faulting_return (the fault-path order
also converged on the VM's). Original report:

Pre-existing (reproduces at 6ea1d06; found incidentally during the tuple
slice-2 review): `mut r: int = 0` + `defer: r = 0` + `r = 9` + `return
r` returns 9 on the VM but 0 natively — the native return reads the
variable AFTER the exit-edge defer bodies ran, the VM captures the
return value first. Decide the semantics (Go returns the pre-defer
value for a non-named result; Zig runs defers after the value is
computed) and make the backends agree; today it is a silent divergence,
the exact class the parity suite exists to prevent — add the pin with
the decision.

## #48 — mint-only `Chan()` in a sync task emits uncompilable C — ✅ DONE (the chan pool joined the threaded pool family)

A `Chan()` mint whose channel is never sent/received/closed leaves the task
SYNC-classified (`node_has_async_impl` counts send/recv/close, not the mint),
so the sync main-struct builder runs — and it has no `velo__chans` pool — while
the mint still emits `velo_chan_new(velo__chans)`: undeclared identifier,
uncompilable C (found during the close(ch) slice; reproduces at pre-close
HEAD). Harmless in practice (a mint with zero uses does nothing) but it should
DECLINE cleanly, not fail in the C compiler. Fix candidates: count the mint in
the classifier, or gate-decline a chan ctor whose channel has no ops.

**Resolution (the lowering arc's slice 0a):** neither candidate — the pool
became REAL everywhere instead. `velo_chan_pool_t` joined the program-wide
threaded pool family exactly like the files pool, keyed on the existing
`cg->native_has_channels` latch: a member in BOTH task-struct builders, a
`velo_chan_pool_t *velo__chans` leading param in every native signature
(dunders included — the checker rewrites the whole dunder protocol into
ordinary method calls, so there is no exempt class), threaded through every
call site including the per-struct set/dict helper families
(`pool_prefix_strings` / `pool_args_string` share the one spelling). A
non-minting task's pool is calloc-zeroed and its frees are no-ops (24 B/task).
Pinned by `native_chan_mint_only` + `native_dunder_pool_threading` (both
compiled-and-run; both fail at the pre-slice HEAD). This also fixed the LATENT
sibling: a files-latched program with a `set[Struct]` emitted conflicting
helper prototypes at HEAD.

## #51 — a `Chan()` mint inside a struct METHOD emits an undeclared pool — ✅ DONE (both halves)

`velo_chan_new(velo__chans)` is emitted wherever a mint lowers, but the
`velo__chans` pool alias exists only in a minting TASK's run_fn — a method
body has none, so the generated C fails to compile on the mint line
(pre-existing; found during the recycle-at-close review). Same family as
#48/#50 (mint-site pool plumbing narrower than the mint's admission). The
recycle arm would add a second use of the same undeclared symbol there, so
the method-pool fix must cover both.

**Half-resolution (slice 0a, with #48):** the pool alias now exists in every
native fn — methods and dunders included — so the mint no longer emits
uncompilable C; it DECLINES cleanly.

**Resolved (slice 0b).** The re-census corrected the half-resolution's own
diagnosis: `CT_CHAN` args were never the wall. Slice 0a's pool threading had
already made a chan ARG lower on the sync call path (`helper(ch, v)` with an
unused channel) and made method mints/sends native — measured, compiled and
run. What still declined was the SEND: `task_is_async` counted a bare send, so
any send-bearing task lowered to a state-machine run_fn and a nested sync call
to it found no symbol. A send-only body needs no state machine (the sync
emitter lowers it to the never-blocking `velo_chan_send_raw`), so
`node_has_sync_unlowerable_async` now drops the send term — the one rule the
method gate and the task classification share — and `close` rides its OWN
flag, since a close never parks whatever the bound is (review Blocker: one
merged flag declined a bounded program's close-in-a-method, which lowers
fine).

Fixed three pre-existing defects on the way, all of the uncompilable-C /
silent-divergence class: a bounded send in a METHOD lowered to the raw
cap-ignoring send (native/VM divergence); a task both spawned and called
emitted a call to a symbol that does not exist (now a decline — #53); and the
cgrt.h include gate named neither channel latch, so a MINIMAL bounded program
(a `Chan(N)` mint plus sends and nothing else) emitted `velo_cgchan_new_cap`
undeclared. That last one had hidden behind two accidents: every example with
a bounded channel pulls cgrt.h in through some other feature, and the
examples-native metric only checks that emission SUCCEEDS, never that the
emitted C compiles.

Pins: parity cases `native_chan_sync_send_helper` (the flat call),
`native_chan_sync_send_nested` (if / while / match / for / method / `*args` —
the async gates refuse a nested send, so the sync path is that class's only
lowering), `native_chan_close_in_method_bounded` (the flag separation),
`native_chan_bounded_minimal` (the include gate);
`test_codegen_chan_sync_send_dotted_module` for the cross-module call
(`assert_codegen` cannot import); two fences in
`test_codegen_chan_sync_send_declines`; example `chan_sync_helper.velo`.

## #54 — cooperative file I/O is unimplemented on Windows — ✅ DONE

`velo_file_reader_open` is a stub on Windows (`src/velo/core/file.c`, the
`#else /* _WIN32 */` arm) returning `VELO_ERROR_NOT_IMPLEMENTED`, because the
reader is built on the IO-multiplexing layer, which is itself stubbed there.
The practical effect is a LANGUAGE gap, not just a test gap: `open()`,
`with open(...) as f:`, `write`, `read` and `lines` do not work at all in a
program run on Windows — every open returns an `IoError` carrying code 4.

Found via issue #16: five lang unit tests failed on Visual Studio for this one
reason. They are now `#if !defined(_WIN32)`-guarded, matching the system
runner's pre-existing policy ("cooperative file I/O is POSIX-only", which
already skips `read_input` / `write_file` / the socket examples). That is
honest but it is a fence, not a fix.

**The shape of the fix.** What is missing is only the reader/writer COROUTINE
primitives — the blocking path already works on Windows: `velo_file_read_all`
is fully implemented in that same non-POSIX arm (a real `fopen`/`realloc`/
`fread` loop). And the struct is already built for this: `include/velo/file.h`
documents `fd` as ">= 0, or -1 (blocking fallback)", so the field can stay as
it is. MSVC ships `_open`/`_read`/`_close` in `<io.h>`, so no `FILE *` rework
is needed either. Files never park on Windows today (the stub's own comment
says as much), so `velo_file_read_step` reporting the whole file in one step —
exactly what a regular file already does on POSIX — is enough for a first cut,
with no IO-multiplexing work. Ordering note: `velo_ipc` has the same
POSIX-only shape and is separately stubbed, so this can land alone.

**Definition of done.** Remove the four `#if !defined(_WIN32)` guards in
`tests/unit/test_lang_vm.c`, the `meta_if_in_with_file` table row guard in
`tests/unit/test_lang_meta.c`, and the body guard in
`test_parity_with_return_closes`; un-skip `read_input` / `write_file` in
`tests/system/run_tests.py`; drop the file bullet from CLAUDE.md's portability
block. If those guards are still present, this is not done.

Worth doing because it is user-visible: a Windows user following
`docs/lang/README.md`'s file section gets a runtime `IoError` with no
explanation, and `examples/read_input.velo` / `examples/write_file.velo`
cannot run there at all.

**Resolved.** `src/velo/core/file.c`'s Windows arm now implements the reader
and writer primitives on the CRT's low-level IO (`_open`/`_read`/`_write`/
`_close`/`_filelengthi64` from `<io.h>`, the `_`-prefixed spellings because
MSVC deprecates the bare POSIX names). Three properties are the whole design:

- **`_O_BINARY` is mandatory.** Windows opens in TEXT mode by default and
  translates CRLF in transit, which would desynchronise every byte count from
  the file's real size and make a `"\n"` round-trip as two bytes. Velo files
  are byte streams on both platforms.
- **The descriptors are blocking**, so `VELO_FILE_WOULDBLOCK` is never
  returned — which is exactly what POSIX already does for a REGULAR file, and
  what `file.h` has always documented. Nothing new for a caller to handle.
- **`_read`/`_write` count an `unsigned int`**, 32-bit against a 64-bit
  `size_t` on LLP64, so requests are clamped to `INT_MAX`; the callers already
  loop.

`src/velo/lang/file.c` needed the matching half: its two close paths were
inside `#if !defined(_WIN32)`, harmless only while Windows could not open a
file — with real descriptors that would have LEAKED one per File. Both now go
through a shared `velo_lang_file_close_fd`, and the poll-retry blocks became
`velo_lang_file_wait_{readable,writable}` (no-ops on Windows, where a blocking
fd never yields WOULDBLOCK).

Guards retired, per this item's own definition of done: the four in
`test_lang_vm.c`, the `meta_if_in_with_file` table row, and
`test_parity_with_return_closes`'s body. The system runner's Windows skip is
now the explicit `NEEDS_POSIX_SOCKETS` set instead of the `temp_cwd ||
stdin_text` heuristic — that conflation was itself a defect, since `tcp_echo`
carried `temp_cwd=True` ONLY to borrow the skip, so a naive un-skip would have
started running the socket examples on a platform where `velo_ipc` is still a
stub. `test_parity_file` stays POSIX-only: its guard is about the TEST's own
`mkstemp`, not the file layer.

New coverage that runs on BOTH platforms: `test_reader_writer_regular_file`
(the primitives over a regular file — write, byte-exact read-back including a
CRLF and a UTF-8 sequence, append, double-close) and `test_reader_open_missing`
(a missing path is `VELO_ERROR_FILE_OPEN`, not the `NOT_IMPLEMENTED` Windows
used to answer). Before this, nothing exercised the reader/writer primitives on
the maintainer's MSVC run at all — only `velo_file_read_all`, which had its own
independent `fopen` implementation.

**Still POSIX-only, deliberately:** `velo_ipc` (sockets), and the *cooperative*
half of file I/O — a Windows read cannot park, because the IO-multiplexing
layer is still a stub. For regular files that is invisible; a pipe or socket fd
would block the thread instead of yielding. Implementing `velo_io_wait` on
Windows (IOCP or WSAPoll) is the separate, larger piece.

## #55 — a recv-LOOP declines inside a `with Domain()` body — ✅ DONE

```python
with Domain() as g:
    spawn producer(ch, 20) inside g
    while i < 2:
        r += recv(ch)          # <- the admitted recv-loop shape...
        i += 1                 # ...but not admitted HERE
```

`domain_branch_ok` has no `while_is_recv_loop` arm: its plain-loop arm routes a
park-bearing `while` to `native_park_loop_ok`, which excludes a recv-FIRST loop
(that shape belongs to `while_is_recv_loop` / `emit_async_recv_loop`), and
nothing else in the Domain body admits it. So an owner may `recv` once — slice
2 — or in a loop only OUTSIDE a Domain. The same gap shows up one level down: a
recv-loop inside a park-bearing `match` arm or `if` arm in a Domain body.

**Pre-existing, and verified so:** it declines identically at 1505d6b, before
slice 2 admitted the standalone recv and before that slice added the explicit
recv-first exclusion to `native_park_loop_ok`. Neither caused it.

The fix looks like one arm — `if (st->kind == VELO_AST_WHILE &&
while_is_recv_loop(cg, mod, st)) continue;` in `domain_branch_ok`, placed
BEFORE the plain-loop arm (whose `native_park_loop_ok` excludes a recv-first
loop). `emit_async_branch` already routes a recv-first `while` to
`emit_async_recv_loop`, and that walker IS the Domain body's walker, so the
emitter and the park count should both need nothing.

**Where the hazard is NOT.** An earlier draft of this entry warned that
`emit_async_recv_loop` lowers its body TAIL with the sync `lower_native_stmt`,
so a Domain body's richer statement set might leak in. It cannot:
`while_is_recv_loop` gates its own tail with `!node_has_async && !node_has_return`
and never delegates to `domain_branch_ok`, so the tail is park-free by
construction whatever the surrounding block allows. (Confirmed twice —
by reading the gate, and by the slice-3 review independently.)

**Where it IS.** The loop is a repeating park in a block that ends in a
drain-join, which no existing shape does: slice 2 put a SINGLE recv park in an
owner, and the recv LOOP re-parks arbitrarily many times before the join. Start
the hazard hunt at the interaction between the loop's self-looping resume state
and the owner's join/terminate, and at its by-ref adopt path (each iteration
adopts a region into the owner's pool, or into the per-binding slot that frees
the previous one). Probe an owner whose loop never receives its full count with
children still outstanding.

**Resolved.** One arm in `domain_branch_ok`, and the emitter, the park count
and the by-ref machinery all needed nothing — `emit_async_branch` already
routed a recv-first `while` to `emit_async_recv_loop`, and that walker IS the
Domain body's walker.

The arm's PLACEMENT is the whole contract: after the coop arm, before the
plain park-loop arm, mirroring `emit_async_branch`'s dispatch order (coop flag,
then recv-first WHILE, then plain park-loop). Admitting the shape through
`native_park_loop_ok` instead would be gate/emitter drift of exactly the kind
slice 2 shipped; that gate's explicit recv-first exclusion is the other half of
the same agreement, and the two must be read together.

**The hazard, checked where this entry said to look.** The loop is a REPEATING
park in a block that ends in a drain-join, which no earlier shape was: slice 2
put a single recv park in an owner. Probed and matching the VM — eight children
feeding one draining loop; a by-ref (`str`) loop adopting a region per
iteration; a loop followed by an `await` of a separate child; a loop inside a
Domain `match` arm. ASan+UBSan+LSan clean.

**Memory: two independent growths, and the second is CONDITIONAL.** On an
unbounded channel the QUEUE grows — an eager producer enqueuing everything
before the cooperative owner runs (1836 KB -> 2988 KB over 200 vs 2000
iterations, FLAT at 1708 KB once the channel is `Chan(1)`). Backpressure is the
user's lever there, not a defect.

The RECEIVER's own growth depends on the per-binding region slot, which is
gated per NAME by `collect_slot_candidate` -> `binding_value_escapes`. When it
engages (`velo_region_destroy(velo__t->s___I___brgn)` at each re-adopt) the
loop is flat. When the escape gate DECLINES the binding, the emitter falls back
to `velo_lang_region_track` and the region lives until terminate, so the
receiver grows with the message count EVEN ON A BOUNDED CHANNEL. Measured on a
sum element consumed by `match` (no slot emitted): 1836 KB at 200 messages
against 13684 KB at 20000, `Chan(1)`. A tuple read by index and a value aliased
to an outer name behave the same.

An earlier draft of this entry claimed the receiver is flat unconditionally —
true only of the shape it measured (a `str` consumed by `len`, which the escape
gate admits). The review caught it; both measurements above are reproduced.

Pins: `native_domain_recv_loop` and `native_domain_recv_loop_byref`, both
compiled-and-run, both failing with the gate arm reverted.

## 14. Shell concurrent-job multiplexing — don't block the session on a pending job

> **Status: DONE.** The single pending-job slot is replaced by a tracked job set
> (`velo_shell_jobs_t`, `src/velo/shell/shell_jobs.c`); the in-process REPL and
> the server now keep reading input while jobs run. Spawned jobs are registered
> (so `kill`/`ps` reach them by id), acknowledged with an id-tagged "running"
> frame, and their results delivered tagged with that id when they complete. The
> client/server protocol is now **async**: the server ships ack + result frames
> independently of requests, and the client (`shell_client.c`) drains the
> connection each slice regardless of when it sends. `exit`/EOF triggers a
> graceful drain (finish in-flight jobs, print their results, then close). The
> shared eval session is guarded by an atomic so concurrent evals serialize (a
> second eval job yields until the first releases the evaluator) rather than
> corrupting it. Tests: `test_shell` (async/tagged REPL), `test_shell_server`
> (ack+result frames), the existing kill tests, and the `--shell` system tests.
> The rest of this section is the original write-up.

When a shell command spawns a cooperative job (an `eval` job, or a `velo_nursery_job`),
the **whole session blocks until that job finishes**: the in-process REPL
(`velo_shell_run`) and the server control task (`shell_server.c`, the `SRV_AWAIT`
state) both *poll the pending job each slice without reading new input*. So while a
job is in flight you cannot issue another command — including the `kill` that would
cancel it, or a `ps` to inspect it. A single pending-job slot also means at most one
job at a time.

Consequences:
- **Interactive `kill` is unreachable.** You cannot cancel a long-running job from
  the same session that launched it. `kill` is only exercisable by driving the command
  dispatch directly against a live engine — which is why `test_shell_kill` and
  `test_shell_nursery_kill` are integration tests, not black-box `--shell` transcripts.
- "Spawn-then-kill via the shell" cannot be a black-box system test today.

Fix direction: keep reading commands while jobs run. Replace the single `pending`
slot with a small set of tracked jobs (by registry id), poll them between input
reads, and deliver each job's result when it completes (tagged with its id) rather
than parking the session on one. The control task already owns the registry, so `ps`
listing and `kill` routing are in place; the missing piece is the input/await
interleave in `velo_shell_run` / the server loop. Modest and self-contained in the
`shell` layer (+ apps). Unblocks interactive cancellation and a true black-box
spawn-then-kill system test.

## 15. Timer / timeout subsystem — task-facing time

> **Status: DONE** — `velo_task_sleep_ms` + monotonic clock (P1); the timeout
> waits `velo_task_receive_timeout` / `velo_io_wait_timeout` with a
> `velo_task_timed_out` flag + eager cancellation of the losing wait (P2); and
> `velo_periodic_t`, a drift-free interval task (P3). See
> [`docs/timer-subsystem.md`](timer-subsystem.md). Now unblocks #16's watchdog
> clock.

Velo has **no task-facing notion of time**. The only timeouts anywhere are internal:
the engine's degraded IO-poll fallback and the IPC/stdin polls (`config.h`,
`ipc.h`). A task cannot `sleep` for a duration, cannot receive *with a timeout*,
cannot put a deadline on `velo_io_wait`, and there is no periodic/delayed work. The
Linux analogues are hrtimers, the timer wheel, `jiffies`, and `schedule_timeout`;
`task.h:358` itself lists "timeouts" as a not-yet.

This is foundational — backoff, retries, heartbeats, deadlines, and a cooperative
watchdog (#16) all need it. Sketch: a per-scheduler min-heap (or timer wheel) of
`(wake_at, task)` entries; the engine drains expired entries at the top of each tick
and re-queues those tasks (the same re-queue path `velo_io_wait`/`BLOCKED_RECEIVE`
wakeups already use). Task-facing surface: `velo_task_sleep_ms`, a timeout argument
on the receive/`io_wait` blocks (wake with a "timed out" status), and a periodic
helper. Monotonic clock only; integrates with the existing parked-task wakeup
machinery. **Gates #16's watchdog clock and any deadline-aware scheduling.**

## #56 — `break` / `continue` inside a `defer:` body overflows the C stack — ✅ DONE (checker rejection)

Reproduced at `a4af9e1` and earlier; found while reviewing the Domain
escape-join, which rewrote the BREAK arm this travels through.

The checker bans `return` / `fail` / `!` in a defer body (`typecheck.c`) but not
`break` / `continue`. The compiler then emits the defer body at the break's own
exit edge — and that range still contains the defer being emitted, so it
re-emits itself without bound:

```
compile_stmt (BREAK) -> emit_exit_defers -> emit_defer_bodies_range
  -> compile_block -> compile_stmt (BREAK) -> ...
```

SIGSEGV from C-stack exhaustion (rc=139), not an out-of-bounds read — the BREAK
arm does guard `n_loops == 0`, so `loops[-1]` is never reached.

```velo
task main() -> int:
    mut r: int = 0
    mut i: int = 0
    while i < 3:
        i += 1
        defer:
            break
        r += 1
    return r
```

A compiler crash on a legal-looking program, so the fix belongs in the CHECKER
beside the existing three bans, not in the emitter: a defer body is emitted at
every exit edge of its scope, so "which loop does this break target" has no
stable answer even in principle. Cheap (one rule) and it wants a fixture
asserting the diagnostic.

**Fixed** as a CHECKER rule beside the existing `return`/`fail`/`!` defer bans,
which is what the diagnosis called for: the crash was circularity, not a bad
index, so there was nothing for an emitter guard to guard.

**BOTH backends crashed identically**, so the rejection is a joint fix rather
than prophylaxis for one of them. The VM's cycle is
`compile_stmt(BREAK)` → `emit_exit_defers` → `emit_defer_bodies_range` →
`compile_block` → `compile_stmt(BREAK)`; codegen's is the mirror,
`lower_eu_defer_bodies_down_to` ↔ `lower_native_stmt_body` ↔
`lower_native_stmt`.

The VM compiler additionally carries a loud `co_fail` (the `@if`/`@for`
precedent in the same switch) for the CHECKER-LESS path: `velo_lang_compile_task`
is public and documents no type-check-first precondition, and a direct call on
the repro SIGSEGV'd. Verified both ways — the guard reports cleanly, and
neutering it restores the crash. Codegen's equivalent is backlog #57(b); it
needs a C-loop-depth notion codegen lacks, since a bare emitting-a-defer flag
would also reject a break targeting a loop the defer body opened itself.

It keys on the LOOP DEPTH at defer-body entry, not on `in_defer` alone — a loop
the body opens itself is ordinary and its `break` stays inside. A ban written on
`in_defer` alone would have rejected that legal program, so the negative case is
pinned too (`break_in_defer_own_loop_ok`).

## 41. A losing select arm's by-ref future region leaks — FIXED

Pre-existing (reproduces with str results at e8cc089; surfaced by the
tuple slice-3 review's LSan sweep): in a multi-case native select, the
arm that LOSES the race never adopts its future's child-minted region —
LSan reports `velo_region_create` from the loser child's fulfill (32 B
per lost arm). Every by-ref result shape reaches it (str, sum,
protocol, eu, and now tuple); single-case selects can't see it and the
parity pins are single-case. Fix direction: the select's done-path must
drain/adopt-and-destroy the losing futures' regions (or the future's
destroy must own an unadopted region); add a multi-case LSan pin.

**FIXED, and it took the SECOND of the two directions above.** The first — the
select's done-path reclaiming the losers — cannot work: at the moment a select
resolves, a losing child may not have fulfilled YET (in the repro it is still
sleeping), so there is no region to reclaim there. Only after the block's
drain-join has every child reported.

Nor can a generic sweep recover the region from the payload: its offset depends
on the value type, which is `void *` for a str but `velo_cgproto` for a
sum/protocol and an errunion or tuple type at the sibling producer sites.

So the REGION TRAVELS ON THE FUTURE, and **the consumer TAKES it**. Both halves
are required, and shipping only the first turned the leak into a USE-AFTER-FREE:
`velo_promise_fulfill_region` records the region before the release-store that
publishes the fulfilment, and `velo_lang_future_pool_free` / `_recycle` reclaim
what is still recorded — but the per-binding region SLOT path DESTROYS the
previous crossing's region on each re-adopt, and a select's futures are never
recyclable, so iteration 1's pooled future kept naming a region iteration 2 had
freed. Measured as an ASan heap-use-after-free at the drain-join, on a program
that lowers with no decline.

**The discriminator is OWNERSHIP HAVING LEFT the future, not the region's
state.** The reader adopts and then calls `velo_future_forget_region`, so what
the transport still names is exactly what nobody took; the SEALED/ADOPTED test
is a backstop. The transport can only reclaim what nobody took, and it can only
know that if the taker says so — one producer site
(`region_fulfill_close`) mirrored by one consumer site
(`emit_await_region_read`).

One producer site changed, because every by-ref shape already funnels through
`region_fulfill_close` — which is why str, sum, protocol, eu and tuple are all
covered by the one fix.

**WHY THE CORPUS MISSED IT, worth keeping**: it already had multi-case selects
and by-ref selects, never both in one program. `select.velo` has two arms
returning `int` (by VALUE — no region exists), while `sum_select.velo` and
`protocol_select.velo` carry by-ref results through a SINGLE arm (nothing
loses). `examples/select_multi_byref.velo` is the intersection, and it is an
EXAMPLE rather than only an assert_codegen case because the defect is invisible
to a correctness run — the winning value is right either way. Replanted the bug
against it: LSan fails, as it must.

TWO examples, though, because there are TWO CONSUMER PATHS and escape analysis
chooses between them: an escaping capture is tracked in the adoption pool, a
non-escaping one gets a per-binding region slot.
`examples/select_multi_byref_loop.velo` is the slot path, and it is the one that
catches the use-after-free above — the first example never touches that branch.
Four unit cases in `tests/unit/test_lang_future_pool.c` pin the core contract,
with the caveat recorded there that they bite only under ASan.

## #59 — the native drain-join cannot park with a deadline — FIXED

`with Domain(50ms)` — a scope deadline — is VM-only. The VM arms an absolute
deadline at `DOMAIN_OPEN` and parks the drain-join with the remaining budget
(`VM_OUTCOME_RECV_TIMEOUT`, the machinery `select`'s timeout arm already uses);
on expiry it cancels the outstanding children, clears the deadline, and keeps
draining unbounded so the cancelled children still settle.

The C backend parks its drain-join with a bare `VELO_TASK_BLOCK_RECEIVE`, so
`native_domain_ok` DECLINES a bounded Domain. That is deliberate: emitting an
unbounded join for a bounded block would make the two backends disagree on what
the program MEANS, which is worse than not lowering it. Verified before the
decline landed — native accepted the program and emitted no `receive_timeout`.

The work is the mirror of the VM's, and it is FOUR park sites, not one — a
native slice that bounded only the join would bound strictly less than the VM,
which is the divergence the decline exists to prevent. A persisted absolute
deadline on the task struct, then each of the block's waits on its children
parking with the remaining budget instead of flat:

- the **drain-join** (and each escape edge's join),
- an **await**,
- a **select** (with or without its own timeout arm — when both deadlines are
  live, whichever comes first wins),
- a **recv**, which on expiry must FAIL rather than re-park: cancelling does not
  make a channel produce a value.

`task_has_select_timeout` already persists a `velo__deadline` field for select
arms, so the storage pattern exists; these are further consumers of it.

Then drop the `with->a != NULL` decline in `native_domain_ok` (and its pins:
`test_codegen_declines_bounded_domain`, AND the two `--why-not-native` system rows
`why_not_native_traces_the_rule` / `why_not_native_is_opt_in`, whose fixture
`tests/system/scripts/why_not_native.velo` uses a bounded Domain precisely because
it is a stable decline — when this lands it lowers, exit becomes 0, and both rows
fail; give the fixture a different declining shape rather than reverse-engineering
what it needed), and promote the VM cases —
`domain_deadline_cancels` + `domain_deadline_control`, plus
`domain_deadline_bounds_await`, `_bounds_select` and `_bounds_recv` — note the PAIR is still needed, since a parity case alone
cannot see a deadline that never fires (drop it and both backends change alike).

**DONE — and it is FIVE waits, not four.** This entry's census was one short:
a `send` on a FULL channel parks exactly like a recv and the VM bounds it too,
so leaving it flat made a bounded block hang natively where the VM failed
(measured 3.01s / exit 0 against 0.30s / exit 1, with the owner never resuming
and being dropped at engine idle). Found by a review, not by the census. The
five are the join (and every escape edge's join), an await, a select, a recv and
a send. Each parks with what is LEFT of the tightest enclosing budget.

**They are not uniform, which the entry half-predicted and a fence-lift
measured.** join / await / select can CANCEL AND RETRY on expiry — cancelling
breaks the children's futures, so the retry raises by itself and matches the
VM's "awaited task failed". A RECV or a SEND cannot: cancelling children does
not make a channel produce a value or drain one, so the wait would simply park
again and the bound would mean nothing. There, expiry FAILS, mirroring the VM's
`vm_domain_deadline_expired` and its distinct error.

**Three more review findings, each a silent divergence rather than a decline:**
- the bounded recv first parked on the MAILBOX (`velo_task_receive_timeout`),
  which is registered with neither the channel nor the future registry — so a
  `send` no longer WOKE the receiver and stdout order diverged. It parks on
  `velo_future_await_timeout(velo_chan_recv_future(...))` now, as the VM does;
- the arming did no RANGE VALIDATION, so `Domain(0ms)` — documented as
  UNBOUNDED — cancelled immediately, and a negative duration wrapped into the
  past. Both exited 0 while the VM disagreed. Now the VM's three-way arm;
- the deadline arm was keyed on the PROGRAM-WIDE flag while the struct members
  it writes are emitted on the OWNER axis, so a `recv` in a NON-owner consumer
  child emitted C that did not compile — invisible to `--emit-c` (exit 0) and to
  examples_lower_natively (emission only). One predicate,
  `task_has_domain_deadline`, now keys all three sites.

**Shape**: a per-scope `velo__domain_deadline[N]` parallel to slice 4c's N
nursery slots, armed absolutely at each OPEN and cleared at each close; two
helpers in the new `include/velo/lang/cgdomain.h` mirroring the VM's
`vm_scope_deadline` (TIGHTEST enclosing, not innermost) and
`vm_scope_deadline_expire` (cancel innermost-down-to-outermost-expired, then
clear so the block keeps draining unbounded). One shared emitter
(`emit_domain_deadline_park`) serves the three retrying waits; the recv emits
its own failing arm.

**FLAG-GATED** on `native_has_domain_deadline`, so a program with no bounded
Domain emits exactly the C it did before — which is also why this slice's diff
does not touch 142 examples' output.

**The two helpers are a SECOND copy of VM logic** (the shapes cannot be
unified — VM scopes are individually heap-allocated for stable addresses, the
native ones are contiguous arrays), so they cross-reference each other and lean
on the VM pairs, which stay for the reason recorded above.

**Pin churn, exactly as predicted here.** `test_codegen_declines_bounded_domain`
became `..._bounded_domain_emits_a_bounded_wait`, which now asserts BOTH
directions of the flag: a bounded program must emit the budget and a timed park,
an unbounded one must emit neither. And
`tests/system/scripts/why_not_native.velo` was given a new declining shape (a
compound `s = s + await h` in a Domain body) rather than reverse-engineering
what it needed — with the same coupling caveat written into it, since any
fixture there is hostage to whichever gate it trips.

Six VM cases promoted to parity plus two for the 4c interaction
(outer-bounds-inner, inner-is-tighter). Teeth: neutering the budget fails the
four BOUNDED cases and leaves both CONTROLS passing.

## #67 — the nursery's two growth doublings have no overflow guard — FIXED

`velo_nursery_reserve`'s child-array growth and `velo_nursery_fini`'s
`pending_cap * 2` both double an `int` capacity with no check. A PAIR, and they
should be fixed together: they are the same expression on the same struct, and
fixing one leaves a reader assuming the other was considered and rejected.

Not reachable today by any realistic program — it needs a child or deferred-
completion count near `INT_MAX`, and `VELO_CONFIG_MAX_TASKS` (65536) bounds the
children long before that. Filed because the cap that makes it unreachable lives
in a different file from the doubling, so the safety is incidental rather than
stated: a future lift of the registry ceiling (see #22's "task registry is the
next real target") removes it without anything here noticing.

**Fix**: saturate at a stated maximum, or fail the grow, in both places, with
the bound named rather than implied. XS.

**DONE.** One helper (`velo_nursery_grown_cap`) serves BOTH doublings, which was
the point of filing them as a pair: they are the same expression on the same
struct, and fixing one alone leaves a reader assuming the other was considered
and rejected. A refused grow returns 0, and each caller reports it and fails
exactly as it already does for OOM.

`VELO_NURSERY_MAX_CAP` (1 << 20) is stated in nursery.c rather than inferred
from `VELO_CONFIG_MAX_TASKS` — the whole reason to write an unreachable guard is
that the bound making it unreachable lives in ANOTHER FILE, so a lift of the
registry ceiling (#22 names it as the next real target) must not silently remove
it. A cap this code states itself cannot be invalidated from a distance.

Pinned by `test_nursery_reserve_refuses_to_overflow`, which sets the capacity by
hand — no allocation occurs, because the guard returns before the realloc, which
is what makes faking a capacity that large safe. Teeth-checked.

## #66 — an owner FAULT abandons a bare-spawned child natively — FIXED; five of eight park emitters

Found while probing #60 slice 4c's terminate sweep; **pre-existing, and it
reproduces at HEAD with a SINGLE Domain**, so it is nothing to do with nesting.

```velo
task slow(tag: int) -> int:
    """d"""
    sleep 400ms
    print("SLOW-RAN")
    return tag

task main() -> int:
    """d"""
    mut s: int = 0
    with Domain() as a:
        spawn slow(1) inside a
        xs: list[int] = [1, 2]
        s = s + xs[9]          # out-of-range: the owner FAULTS
    return s
```

`DIVERGE native='SLOW-RAN'(rc=1) vm=''(rc=1)`. Both fail, so the exit status
agrees and only the child's OUTPUT tells them apart: native lets the child run
to completion, the VM cancels it. A silent backend disagreement about what a
program MEANS — this project's costliest defect class — hidden behind a matching
return code.

Note the interaction that makes it worth filing promptly: it MASKS the
terminate-sweep coverage, i.e. a fault-driven test cannot serve as the pin for
"cleanup cancels every open scope's children", because the fault route is itself
broken. The external-signal route is sound and is what
`test_codegen_signalled_owner_joins_nested_children` uses instead.

**FIXED.** The cause was not the fault path but the LATCH model meeting a PARK.
A faulting op only sets `*velo__err`; the statements after it are wrapped in
`if (*velo__err == VELO_SUCCESS)` and skip themselves. **A park cannot skip
itself — it WAITS**, so a faulted owner walked into its next park and sat there
holding children the VM had already cancelled.

**Five of the EIGHT park emitters were missing or mis-placing the already-faulted
bail**, and the three that had it (sleep, bounded send, the socket parks) are why
this looked like a one-off rather than a pattern. Missing: the Domain block's
fall-through DRAIN-JOIN, the AWAIT park, the SELECT park, the RECV park, and —
found only by a reviewer's independent census after mine reported seven
emitters — the IMPLICIT OWNER's end drain-join. The await and select each
already had a bail for the OTHER direction — a child FAILED its future — which
is exactly what made the gap easy to miss when reading: the guard was present,
just answering a different question.

**And the fifth was a guard that existed but could not be reached.** The recv
park's `_s<N>_label` is not only its resume target, it is the LOOP BACK-EDGE
target, so a bail emitted before the label — correct for every other emitter —
is jumped straight past on each iteration. A recv LOOP whose body faults still
parked; in the variant where nobody sends again, native returned SUCCESS WITH
THE WRONG VALUE (rc=0) against the VM's failure, which is a worse class than the
rest of #66, where both backends at least fail together. The bail now sits AFTER
that label, covering first arrival, resume and back edge with one guard.

Found by sweeping the park emitters rather than by repros; `emit_fault_bail_goto`'s
own comment had predicted this ("the hunt that missed the recv edge"), and this
is the third through seventh time that hunt came up short. The lasting fix is the
one that comment proposes, and it is now DONE rather than deferred:
`emit_fault_bail_if_latched` is the single named seam, nine call sites fold onto
it, and the stale "SIX sites" census in that comment is deleted rather than
corrected — a count in a comment is what went stale and would again, so the
census is now a grep for the helper's name.

Pinned by SIX parity cases — `native_fault_skips_domain_join` / `_await_park` /
`_select_park` / `_recv_park`, plus `_recv_loop_backedge` and
`_recv_loop_in_child` for the back edge. Not one per emitter: the sleep,
bounded-send and socket guards predate this and have their own cases, and the
implicit-owner guard has none (no divergence is constructible for it — see
above).

Neutering each guard in turn produces a clean diagonal: every case fails for its
own emitter and no other, so none is redundant and none masks another. A parity
case is the right net here precisely because the two backends DISAGREED. For
five of the six that means both still fail (rc=1) and only the child's output
separates them; `_recv_loop_in_child` is the exception and the reason it earns a
case of its own — there native returned rc=0 with the wrong value against the
VM's rc=1.

## #65 — a FALLIBLE Domain owner's `return` escape emits C that does not compile — FIXED

Found by the review of #60 slice 4c, in the course of checking a comment's
claim rather than the code — the comment asserted the case was unreachable, and
it is not.

A task declared `-> T ! E` that opens a `with Domain()` and simply `return`s a
value from inside it (no `fail`, no `!` — so nothing `domain_branch_ok`
declines) reaches the Domain-escape arm in `codegen_async.c`. That arm has only
the NON-union half of what the sync return path does: `codegen.c`'s return
lowering branches on `retct == CT_ERRUNION` and calls `lower_eu_wrap_ok`, while
the escape arm always calls `lower_native_expr_to`. The emitted C is then
`velo__t->velo__result = (y + 1);` against a `velo_cgeu_*` union member, which
the compiler rejects: *incompatible types when assigning to type
`velo_cgeu_i64_Bad_0`*.

**PRE-EXISTING, from #60 slice 3** — it became reachable when a SPAWNED Domain
owner was admitted (before that a Domain owner was `main`, which may not return
a union). Reproduced at that commit, not only on the branch that found it.

**Fix**: give the escape arm the same two-armed shape as the sync path —

```c
if (retct == CT_ERRUNION) { lower_eu_wrap_ok(cg, mod, task_ret_type(...), n->a); }
else                      { lower_native_expr_to(cg, mod, n->a, retct); }
/* (lower_eu_wrap_ok is now lower_eu_return_value — see the rename below.) */
```

**Currently ENFORCED, not fixed**: slice 4c makes the arm `cg_fail` on
`CT_ERRUNION`, which turns C that would not compile into a clean decline.

**The program that reaches the arm — this is #65's test.** Two things make it
work, and both are what blocked the shapes tried first: the fallible task is a
SPAWNED CHILD rather than `main` (slice 3's admission is what makes a fallible
Domain owner lowerable at all), and `main` never inspects the union — a bare
`spawn child(5) inside d` sidesteps both the `await …!` type error and a `match`
on an `int!E`, each of which declines earlier for its own unrelated reason.

```velo
"""A FALLIBLE Domain owner with a plain `return` escaping the block."""

error struct Bad:
    """d"""
    code: int

task w(n: int) -> int:
    """d"""
    sleep 10ms
    return n

task child(n: int) -> int ! Bad:
    """d"""
    with Domain() as a:
        h = spawn w(n) inside a
        y: int = await h
        return y + 1
    return 0

task main() -> int:
    """d"""
    mut s: int = 0
    with Domain() as d:
        spawn child(5) inside d
        s = s + 1
    return s
```

The VM prints `1`; before the fence, `--emit-c` produced C that would not
compile. Both halves verified on the slice-4c tree. That program compiling and
agreeing with the VM's `1` IS the whole test.

**Do not assume the wrap is the only missing piece.** What was measured is that
the ASSIGNMENT is malformed; the rest of a fallible owner-child's path — settling
its future with a union payload, and the parent reading it — is unexercised
because no program has ever reached it. Expect the wrap to un-mask the next
thing, which is the ordinary shape of every gate-widening in this epic. That is
why this is its own entry with its own test rather than a line in slice 4c.

**FIXED, and the caveat above was half right.** The wrap was indeed the whole
fix for the escape edge: `lower_eu_wrap_ok` (since renamed
`lower_eu_return_value`, when it grew a second arm for a return whose value is
ALREADY the union) is now exported from codegen.c and
the Domain-escape return has the same two-armed shape the SYNC return always
had, so the fence is gone and the recorded repro lowers and agrees with the VM.
Settling a union-carrying future and the CHILD side needed nothing.

**What the wrap did NOT un-mask, and why the boundary sits where it does**: a
parent that INSPECTS the union still declines — `match await c` inside a Domain
body is not admitted by `domain_branch_ok`, the same pre-existing gate site that
declines `s = s + await h`. So the shipped pin uses a BARE spawn. That is a
separate widening (a match-on-await in a Domain body), not #65 residue, and it
is what the earlier "every route I could build declines earlier" note was
running into.

Pinned by `native_fallible_domain_owner_returns`, teeth-checked by restoring the
fence.

**One caveat when lifting the fence**: it is an EMITTER `cg_fail`, not a gate
decline, so `program_is_native` still answers yes and `--why-not-native` prints
no `decline:` line for it. Correct as a fence, but it means an example with this
shape would fail `examples_lower_natively` rather than counting as an honest
decline — so add the wrap rather than promoting the fence to a gate.

## #62 — a REFCOUNTED task registration — DONE, and the shape was decided by measurement

**SHIPPED**: `velo_task_registration_acquire` / `_release` (`task_pipeline.h`), used by
`velo_nursery_init` / `_fini`. N nurseries per owner are N holders of one index; the
slot clears when the last lets go.

**THE SHAPE WAS MEASURED, NOT CHOSEN.** The simpler alternative below (delete `fini`'s
unregister, let the task own its slot) was tried FIRST, in a copy, because its cost
looked free: 65536 slots, one per task, and the shell job already holds its slot for
life. It FAILED — `test_nursery_stack` reported "a registry slot survived the run" —
and the attribution matters more than the failure: removing this file's own harness
cleanup and re-running on unmodified code still passed, so PRODUCTION clears that
slot, and the only difference between the two runs is `fini`'s unregister. Therefore
**`velo_nursery_fini` is what clears a MAILBOX-PARKED owner's slot**, reached from the
task's own `terminate:`. The teardown drain walks only the ready bands, and the
terminal path (`velo_task_notify_owner`) is never reached for such a task — the
slice-1 residue again. "The task owns its slot" is FALSE in this codebase, which is
what killed the simpler shape.

**The stale-count hole is closed at the source**: `velo_task_unregister` zeroes the
count with the slot, because it is the unconditional terminal clear and is reached
from paths that know nothing about holders. Without that, a recycled index would
inherit a count > 0, could never be released, and the registry would fill index by
index over a process lifetime.

**A correction this work forced on `ea72c6b`.** That commit's hazard-2 case passed for
the WRONG REASON: its held child used `VELO_TASK_ENTRY_1`, which dispatches only
READY/INFO/TERMINATING, so the child's first yield hit `default:` and `VELO_TASK_FAIL`ed
it — the runtime then reported that FAILURE to the owner (the unexplained second
credit), and the late report never happened because the reporter was dead, not because
the owner was unregistered. With the kid on `ENTRY_2`, hazard 2 is real and this change
fixes it, teeth-checked both ways.

It also sharpened the test: **the two hazards differ in mechanism AND in the ordering
that triggers them.** Hazard 1 (the demux) bites only when a completion arrives BEFORE
the inner join drains. In the late-report ordering nothing mis-credits, so the outer
scope now closes correctly — one credit, its own payload — while hazard 1 still hangs
the first case. Slice 4 therefore has exactly one hazard left to fix.

## #63 — a GUARDED mailbox-park helper in core — DONE, with one part deliberately left

**SHIPPED** as `VELO_TASK_BLOCK_RECEIVE_CHECKED` (`task.h`), raising the new
`VELO_ERROR_TASK_NOT_MESSAGING`, pinned in `tests/unit/test_task_tiers.c` (a light
task raises and is NOT left looking parked; a promoted one parks — both halves,
since a guard that refuses a legitimate park is its own bug). The VM's
`lang_vm_child_no_mailbox` now raises the same code, so a tier violation reads
identically wherever it is caught; it keeps its richer path because a child must
also SETTLE ITS RESULT FUTURE, which a core macro cannot know about.

**A census found only ONE runtime-tier park site** — the VM's spawned child.
`chan_host`, `supervisor` (4 sites) and `ptrie_writer` are all messaging *by
construction* (`velo_messaging_task_header_init`), so plain
`VELO_TASK_BLOCK_RECEIVE` is correct there and converting them would be noise.

**NOT converted, and the reason is worth keeping:** the four EMITTED-C park sites in
`codegen_async.c`. The checked macro returns `VELO_TASK_STATUS_FAILURE`, and in
generated code a bare `return` BYPASSES the emitted `velo__terminate:` label — which
frees the arena, the pools and the region slots. So the guard there would trade a
hang for a leak. It needs an emitted form that `goto velo__terminate`s with the
status latched instead, which is a codegen change rather than a macro swap.

**RE-SCOPED by a review to something cheaper and better.** The tier is STATICALLY
known natively — `task_is_owner_shape` drives both the header tier and the park
emission — and it was verified empirically that a light task's parks go elsewhere (a
channel recv lowers to `velo_future_await`) and that `select` cannot escape it (its
arms admit only `case <ident> = await <expr>`, a future comes only from
`spawn … inside d`, and `Future` is not a surface type). So the cheapest defence
against slice 3's Blocker-4 class is a **generation-time assertion in the emitter** —
assert `task_is_owner_shape` where a mailbox park is emitted — which costs nothing at
runtime, catches drift at compile time, and needs no `velo__terminate` plumbing. Keep
the emitted `goto velo__terminate` form as the fallback if a non-owner mailbox park
ever becomes legitimate.

Also from that review, two census corrections: `src/velo/lib/lisp_session.c` is another
park site (messaging by construction, so the conclusion holds), and the one genuinely
runtime-tier site the census MISSED was `VELO_NURSERY_JOIN` itself — reachable through
the public API, since `velo_nursery_init` accepted any header and a light owner's drain
returns `outstanding` without draining. Fixed not by guarding the park but by
REJECTING a light owner at `velo_nursery_init`, where the precondition was already
documented but unenforced, which also covers hand-rolled drain+park loops.

## #60 — nested nurseries: grandchildren, and the nursery stack — COMPLETE (both capabilities, both backends)

**STATUS: slices 1-3 SHIPPED — capability (A) works on BOTH backends.** A spawned
`domain.velo` task now opens its own `with Domain()` and spawns grandchildren, to
any depth, with cancellation and failure propagating in both directions, on the VM
and natively. What remains is slice 4 (capability B, the nursery stack). The
original framing follows, with each limit's current state.

Three limits, and the runtime had none of them — `velo_nursery_t` nests fine and
supervisors explicitly nest into a tree. This was a LANGUAGE-LOWERING limit on a
runtime already ahead of it.

- ~~a spawned VM child has `vm->owner == NULL`, so `DOMAIN_OPEN` fails — and the
  error is SWALLOWED (the child still reports DONE, so the parent joins and the
  program succeeds; pinned by `child_nested_domain_is_swallowed`)~~ — **CLOSED by
  slice 2.** A child is given `vm.owner = &ch->header` at spawn, and the case that
  pinned the limit is now `child_opens_its_own_domain` (plus seven siblings);
- ~~natively `native_spawn_ok` refuses a Domain-bearing child
  (`task_has_domain`)~~ — **CLOSED by slice 3.** The fence is gone and the
  emitter carries the owner and child axes independently;
- ~~`domain_body_has_nested_domain` rejects a Domain inside a Domain, because a
  task carries exactly ONE embedded nursery~~ — **CLOSED on the VM by slices
  4a/4b.** The core drain is stack-aware (a task's scopes share one mailbox and
  each completion is credited to whichever scope owns its sender), the VM
  carries a stack of scopes, and the predicate is deleted. The C backend still
  DECLINES a nested Domain — its emitted task struct embeds one nursery — which
  is slice 4c.

**TWO SEPARABLE CAPABILITIES**, and conflating them mis-scopes the work:

**(A) Grandchildren** — a SPAWNED child opens its own Domain. Each task still
owns one nursery, so NO stack is needed. Lets you compose by SPAWNING a helper
that spawns.

**(B) Nested Domain in ONE task** — needed to CALL a helper that uses
concurrency, since the call shares the caller's `vm_state`. This is the one that
needs a nursery STACK per task, plus the escape/cancel/deadline machinery taught
to address a stack rather than a field.

### (A) was ATTEMPTED and reverted — what it actually costs

Explored 2026-08-10; the patch is not kept. What the attempt established:

1. **Storage was never the problem.** Every `vm_state_t` already carries a
   `velo_nursery_t`, a child's included. The child was missing an OWNER, not a
   nursery.
2. **Tier promotion is real but tractable.** A Domain owner must be MESSAGING
   tier (its join parks on a mailbox). Children are light. `hdr->tier` is a
   runtime field, so a child can embed the messaging header and be initialised
   LIGHT unless its chunk opens a Domain — the mailbox (the heap cost) is then
   taken only where needed. The parser already computes
   `VELO_TASK_FLAG_MESSAGING`; carrying it onto the chunk is a one-line
   `opens_domain` field.
3. **`lang_vm_child_run` has no owner arms.** It handles SLEEP/YIELD/CHAN_RECV/
   IO_WAIT and its comment asserted "it never yields VM_OUTCOME_JOIN". Once a
   child can own, JOIN/AWAIT/RECV_TIMEOUT fall through to the DONE path — a park
   becomes a completion, so the owner-child returns its zero-initialised result.
   Adding the arms is mechanical.
4. **The apparent blocker — a parked owner-child never resumes.** With the above
   in place, an EMPTY Domain in a child worked, but one with an outstanding
   grandchild lost BOTH the worker and `main`. This was diagnosed twice as a
   *wake* problem (first a registry/id collision, then the delivery path). Both
   were wrong; see below.

### The core-level reproduction, and the diagnosis it finally produced

`tests/integration/test_nursery_nested.c` builds the shape with NO language
involved — root (owner) → mid (root's child AND an owner) → leaf.

- **It is NOT a registry/id collision.** `velo_nursery_init` REUSES an existing
  registration rather than adding a second, so mid holds one id in both roles.
  Measured: root `owner_id=1`, mid `owner_id=2`, mid `report_to=1`, and leaf's
  completion is delivered to slot 2. All correct.
- **It was NOT a wake problem either** — the conclusion this file carried until
  slice 1, and the third wrong hypothesis in a row. It was a **use-after-free**:
  the scheduler's `BLOCKED_RECEIVE` arm drops the pop reference, and a
  nursery-spawned child's only reference IS the queue's
  (`velo__nursery_spawn` drops the creation ref), so an owner-child hit
  refc 1 → 0 → `free()` **at the park**. Every later measurement — ids correct,
  delivery "succeeding", the wake declining — was a read of freed memory, which
  is why each hypothesis looked confirmed and then died.

  **The durable lesson:** when instrumentation of a "never woken" task shows
  plausible-but-shifting state, probe the REFCOUNT at the park before theorising
  about the wake path. Freed memory answers questions convincingly. The class was
  already named in `docs/async-terminate.md` (`VELO_TASK_UNWIND_BEGIN`: "a bare
  `VELO_TASK_BLOCK_RECEIVE` registers with nobody"); a join park is that sentence
  applied to a BODY park.

### Slice 1 — the JOIN PIN (shipped)

`velo_nursery_init` takes a reference on the owner and stores the POINTER (a new
`velo_nursery_t.owner`); `velo_nursery_fini` releases through that pointer, never
a registry lookup — an owner-child that reported before fini has already
unregistered, and a recycled slot could name a stranger. `test_nursery_nested`
flipped from pinning the limit to pinning the capability.

Cost: a skipped fini now leaks the whole owner task, not just the child array.
Residue recorded at the time, both still open: engine teardown with a join
outstanding leaks the pinned owner-child (only its own `terminate:` can release
the pin — still a strict improvement over the UAF), and `BLOCKED_RECEIVE` still
drops the LAST reference for a NON-owner task parked on its mailbox.

Worth naming precisely, because slice 2 multiplies it: for an owner-child the pin
is a **self-reference** (`nursery->owner == self`), and a bare mailbox park
registers with nobody — so a child parked on its own join at engine teardown is
reachable by NO finalizer (`velo_scheduler_io_fini` / `_timer_fini` /
`_future_fini` all miss it). That is an unbreakable cycle, and slice 2 turns it
from one task into N tasks, each holding a `vm_state` plus a mailbox ring. It is
the shape the Termination Cleanup Invariant warns about (a per-task registration
with no teardown finalizer), so it wants a real fix even though this slice does
not attempt one.

### Slice 2 — VM grandchildren (shipped)

Four changes, and one design decision that is the load-bearing part:

1. **The child gets an owner.** `ch->vm.owner = &ch->header` at spawn. It already
   had a nursery — every `vm_state_t` does.
2. **Tier promotion is decided WHERE THE DOMAIN OPENS, not from the chunk.** A
   Domain owner must be messaging tier (its join parks on a mailbox); children are
   born light, since most never open a Domain and the ring is kilobytes. The
   attempt-era plan above proposed an `opens_domain` chunk field — **that would be
   wrong**, because a synchronous CALL shares the caller's `vm_state`, so a called
   helper's `with Domain()` opens on the *child's* task even though the child's own
   chunk holds no `DOMAIN_OPEN`. And getting it wrong is a **HANG**, not a decline:
   a light owner's `velo_nursery_drain` returns `outstanding` without draining.
   So `DOMAIN_OPEN` promotes its owner in place via a new core primitive,
   `velo_task_promote_messaging` — idempotent, so the top-level task passes
   straight through, and no static analysis has to be right. Pinned by
   `child_domain_through_call`. (`velo_task_mailbox_init` became `bool` for it: a
   MESSAGING tier over a NULL ring is worse than a light task.)
3. **The owner-side arms `lang_vm_child_run` lacked**: the completion drain before
   resuming, `JOIN`/`AWAIT` (mailbox park), `RECV_TIMEOUT` (a bounded Domain or a
   select with a timeout), the bounded channel park, and the fault-bail edge out of
   a Domain body. Without them a park fell through to the DONE path — a suspension
   became a completion returning the zero-initialised result.
4. **One cleanup, not two.** The cancel-and-join cleanup is factored into
   `lang_vm_cleanup_join`, shared by the top-level task and an owner-child, so the
   give-up/deliberate-leak edge cannot drift between them. A child adds only the
   result-future settling: `lang_vm_child_finish` is now the single exit for a
   normal DONE, a fault bail and a cancellation, and it tests `cancelled` BEFORE
   the status — a cancelled child's `vm.status` is still SUCCESS, so keying on the
   status alone fulfils the future with a zeroed result (the silent-0 bug).

Nine VM cases pin it (`child_opens_its_own_domain`,
`grandchild_domain_three_deep`, `child_domain_join_only`,
`child_domain_through_call`, `child_domain_cancelled_with_grandchild`,
`child_cancels_its_own_domain`, `child_bounded_domain_deadline`,
`grandchild_failure_reaches_its_owner`, `child_faults_inside_its_domain`), all
teeth-checked. **A codegen-parity case cannot pin any of this** — native still
declines — so a VM assertion is the whole net, and two of them had to be rewritten
because their first versions passed on the OLD behaviour: asserting "it failed"
matched the child's Domain failing to open, and a bare cancel-and-return matched
there being nothing to cancel. Both now assert a value that only exists if
generation three really ran, and the two cancellation cases additionally bound
elapsed time (their grandchildren sleep 5s, and the engine stays alive while a
timer pends, so a cleanup that failed to CANCEL would return the right number five
seconds late). `child_faults_inside_its_domain` is the one case whose teeth are
against the `cancelled`-latch LINE rather than against the base commit (it reports
VELO_ERROR_FUTURE_BROKEN in place of the child's real error if the latch keys on
the unwinding flag), and it says so.

The new core primitive is pinned on its own in `tests/unit/test_task_tiers.c`
(light ⇒ no mailbox and sends rejected; promote ⇒ ring present, accessor finds it,
send accepted; idempotent second call keeps the SAME ring; teardown frees it) —
binding a scheduler id first, so the send's verdict is really about the tier and
not about an out-of-range scheduler index.

### The Blocker review found, and what it changes

Risk "can a child reach a mailbox park while still LIGHT?" was argued from the
future-producing paths and the argument was WRONG. `VELO_OP_SELECT_WAIT` returns
`VM_OUTCOME_AWAIT` / `VM_OUTCOME_RECV_TIMEOUT` **with no future involved at all**
when the select has no case arms — and a case-less select PARSED, because
`parse_select` counted `items` while a `timeout` arm is an item too. So
`select:` / `timeout 0ms:` in a spawned child reached `VELO_TASK_BLOCK_RECEIVE` on
a light task: free-at-park, reproduced as a `heap-use-after-free` under ASan (read
back in `velo_nursery_abandon`, from the very `vm_state_fini` branch this slice's
comment calls dead). The `timeout 10ms` variant instead hit
`velo_task_receive_timeout`'s "task has no mailbox", returned FAILURE, and so
never settled the result future — the silent 0 again, plus a 67 KB leak.

Three fixes, at three altitudes:

1. **`parse_select` counts CASE arms.** A `timeout`-only select is a parse error,
   so no backend is handed the shape. This also closes the PRE-EXISTING top-level
   variant, where the same select parked `main` forever.
2. **The tier is checked AT the mailbox park**, not argued at a distance. The
   invariant was wrong once; a future widening of `select`, a channel, or a new
   outcome must not be able to get past it silently.
3. **A failed PARK routes through the child's exit path** (`lang_vm_child_parked`).
   A park helper can fail — no mailbox, a timer-heap or fd-waiter allocation — and
   returning that FAILURE straight out skipped `lang_vm_child_finish`, leaving the
   future unsettled. "Always settle the future" now holds for a failed park, not
   only a failed body. (Two of those failure modes, `sleep` and `io_wait`, were
   pre-existing.)

Also from the review: **`DOMAIN_OPEN` now refuses an UNUSABLE nursery** rather
than letting the body's `DOMAIN_JOIN` park on it. `velo_nursery_init` takes the
JOIN PIN only when the owner registered, so on a full registry the nursery was
active-but-unusable, children were queued with `report_to = 0`, and the join
parked with no pin — a hang for the top-level task and, for an owner-child, a
free-at-park with grandchildren still holding its pools. Failing at OPEN means
there is nothing to strand, and `lang_vm_cleanup_join`'s matching guard becomes
the belt rather than the only defence. And `velo_messaging_task_header_init` now
raises the tier only if the ring was allocated, the same order the new primitive
uses: in a release build a failed allocation leaves a task that REJECTS sends
instead of one that hands every sender a mailbox with NULL storage.

**Residue slice 2 adds, deliberately:** the give-up edge (a shutdown deadline
expiring while grandchildren are still live) now exists for a CHILD too, and takes
the same posture — release nothing, hold a reference that is never dropped, break
the result future so the parent's `await` raises rather than reading a zeroed
slot. Same trade as `docs/async-terminate.md` records for the top-level task: a
bounded hang would be traded for heap corruption, since the grandchildren hold a
bare future out of this child's pool and copy results straight into its pools.
Unlike the top-level task there is no `abandoned` flag, because a child has no
caller doing a belt-and-braces fini to be told to skip.

### Slice 3 — native grandchildren (shipped)

**The gate was never the work; the emitter was.** Lifting the fence in a
throwaway copy FIRST is what established that — it produced three compile errors,
and only two were the predicted ones (the light `velo_task_header_init` and the
`velo__nursery_spawn` argument, both now tier-correct at the spawn site). The
third was the finding:

**OWNER and CHILD were an XOR throughout the emitter**, because the gate
guaranteed no task could be both. `emit_native_async_struct` emitted owner
members ELSE child members; the terminate emitted the owner's cancel-and-join
ELSE the child's future settle. An owner-child needs the UNION, so with the fence
down the generated C referenced a `velo__future` its own struct did not have.
They are now independent axes (`task_is_owner_shape` / the new
`task_is_child_shape`): the header tier follows the owner axis, owner members the
owner axis, child members (result future, by-ref param snapshot regions) the
child axis, with the one `velo__regions` pool de-duplicated for a task that is
both.

**No runtime tier promotion natively**, unlike the VM: a sync call to an async
task lowers to an IMPLICIT SPAWN rather than sharing a `vm_state`, so
`task_is_owner_shape` answers the tier at compile time and the mailbox is
embedded eagerly. The two backends differ here for a REASON, which is worth
stating because "the VM promotes at DOMAIN_OPEN" would otherwise look like the
rule to mirror.

Pinned by `examples/async_grandchildren.velo` (a four-generation chain, wired
into the codegen-parity suite so the emitted C is compiled AND RUN) plus eight
`assert_codegen` cases. Teeth-checked twice over, which matters because the two
halves fail differently: with the whole change reverted the cases fail "cannot
natively compile" (the gate), and with only `codegen_async.c` reverted they fail
"generated C failed to compile" (the emitter union).

### The three Blockers the review found — all in the SAME mistake

Lifting the fence was not the whole widening: the owner/child axes touch more
sites than the struct, and moving a field without moving the code that uses it is
what all three were.

1. **A by-ref PARAM's snapshot region leaked for an owner-child.** The struct
   FIELD moved to the child axis; the child's `velo_region_adopt` and its
   terminate `velo_region_destroy` stayed on `!is_owner`. So an owner-child with a
   `list`/`struct`/`dict`/`set`/`tuple` param declared the field, had the spawner
   fill it, and never claimed or released it. `param_needs_arg_region`'s doc
   already said those sites are ONE SET; it now also names the axis, and says to
   add a fifth site there if one appears.
2. **A use-after-free: the adoption pool was freed BEFORE the child-side settle.**
   The settle deep-copies this task's result, and that result may BORROW a pooled
   region — an await/recv binding whose value escapes falls back to the pool
   instead of a per-binding slot. Measured: `heap-use-after-free` in
   `velo_cgstr_dup` / `velo_cguser_copy_*`. **This also corrects the rule this
   slice first wrote down.** It is not "owner half then child half" but THREE
   phases: (i) cancel and join my children, (ii) settle my future — it READS my
   result, which may borrow my pools/arena, (iii) release pools/regions/arena.
   `velo_arena_fini` already obeyed that; the region pool did not.
3. **A previously-working shape stopped compiling.** Nesting the pool MEMBER under
   `is_child` narrowed the old `!is_owner`, which had also covered a task that is
   NEITHER — a Domain-less `main` that recvs a by-ref element — while its free
   stayed on `!is_owner`. The member and the free now read ONE predicate,
   `velo_async_needs_regions`, so they cannot drift again.

Durable shape of all three: **when a widening changes an AXIS, grep every site
that reads the old one.** A member, its initialiser, its consumer and its free are
one set, and the compiler only catches the subset that names the member.

**A FOURTH instance, found by a re-review sweeping `is_owner` after the three
above were fixed — the same mistake in the TASK-INFO emission.** Owning a nursery
and parking on an fd are independent properties, but the manifest was emitted as
`if (is_owner) … else if (has_io_park) …`. So an owner-child that parks on a socket
took the owner arm and declared **no `.io` at all**, and the runtime's
`io_check_manifest` ABORTED the process (exit 134) while the VM ran the same
program and printed 5 — a hard backend divergence, not a decline, on a shape this
slice newly admits. The terms now COMPOSE. Every other socket example parks in a
plain child, which is precisely why the whole suite stayed green through it;
`examples/socket_owner_child.velo` is the case that did not exist, and restoring the
XOR fails its parity arm.

That is four sites for one axis change, three of them found only by sweeping.
**Sweep the axis, do not enumerate the sites you happen to think of.**

### The harness gap this exposed (worth its own fix)

All three defects were in a tree whose full `verify.sh` ladder was GREEN, and two
of them are invisible to it by construction: the codegen-parity harness compiles
the emitted C with a fixed `gcc -std=c11 -pedantic-errors -fwrapv` line and never
a sanitizer (`tests/system/run_tests.py`), so an emitted-C leak or use-after-free
cannot fail CI — the programs print the right answer. Only defect 3 (a compile
failure) had teeth.

`native_grandchild_byref_param` and `native_grandchild_byref_escaping` pin the
shapes and SAY in their comments that the memory proof was a hand ASan run;
`native_neither_owner_nor_child_byref_recv` is the one with real CI teeth. **The
gap itself is unfixed** — but it is CHEAP, and the recipe belongs here so nobody
re-derives it. An ASan arm needs a second, INSTRUMENTED set of velo static libs
(verified: ASan-linking only the generated C against the normal libs reports
nothing, because the allocations originate inside them):

```sh
cmake -B build-asan -DCMAKE_BUILD_TYPE=Debug \
      -DCMAKE_C_FLAGS="-fsanitize=address -fno-omit-frame-pointer -g" \
      -DCMAKE_EXE_LINKER_FLAGS=-fsanitize=address
cmake --build build-asan -j"$(nproc)"
# then, per program: velo --emit-c prog.velo > prog.c; cat tests/system/
# codegen_driver.c >> prog.c; compile it with -fsanitize=address against
# build-asan/src/libvelo_*.a and run with ASAN_OPTIONS=detect_leaks=1.
```

Both memory Blockers above reproduce under it and it is clean on the fixed tree
(confirmed independently by the reviewer, who built it in ~2 minutes). Worth
promoting to a ctest variant. Until then the rule stands: a slice that widens the
native async gate must be ASan-run over the newly admitted shapes — which is how
these were found.

**What these cases do NOT pin, measured rather than assumed:** the ORDER of the
owner and child halves of an owner-child's terminate. Swapping them leaves every
grandchild case green, because the parent is blocked on its join and only learns
of the completion when the run_fn returns, so it cannot observe an early settle.
The order is still required (a grandchild holds a bare future out of the child's
pool and str/region borrows into its arena) and is recorded as such at the
emitter, with a do-not-reorder note. Exposing it needs the deadline give-up edge.

Unchanged and still correct: **#59** keeps a bounded `with Domain(50ms)` declining
natively, so an owner-child with one declines too. Two shapes that decline are NOT
slice-3 regressions — `s = s + await b` with two children declines identically
when the owner is `main` and no child at all (control built and measured).

### Slice 4 — the nursery STACK (capability B)

`tests/integration/test_nursery_stack.c` asks the question at the CORE level with
no language involved — the move that corrected slice 1's diagnosis after two wrong
guesses — and it **corrects the framing this entry used to carry**. TWO independent
hazards, both measured, and neither is "the drain credits the wrong scope, so you
get a wrong answer":

1. **The demux, whose real consequence is a HANG.** Both scopes share ONE owner id
   (`velo_nursery_init` reuses an existing registration), so both completions land
   on the one mailbox and `velo_nursery_drain` credits every envelope it pops to
   itself. Measured: the inner join credits BOTH (2 completions, payload sum 103
   where its own child contributed only 3), and the OUTER join then parks on a
   completion already consumed — `outer.outstanding` stays 1 forever. The test
   returns only because the engine goes idle with the task still parked.

   That reorders the work: a stack-aware drain is not a crediting nicety, it is the
   difference between a scope that closes and one that cannot. It also rules out
   "skip what is not mine": a mailbox is a FIFO ring with peek/pop_discard, so
   whoever pops an envelope OWNS it. The drain must consume the mailbox once and
   credit each completion to whichever nursery in the stack owns that sender — and
   the key already exists, since the drain already looks the sender up
   (`velo_nursery_forget_child(nursery, env->sender_task_id)`). Membership in
   `child_ids` is the demux; no new registration scheme is needed (the old option
   B, not option A).

2. **The registration LIFETIME — not the demux, and the bigger one.**
   `velo_nursery_fini` UNREGISTERS the owner id. The inner scope finis first, while
   the outer scope is still live, so a child that reports LATE finds a NULL registry
   slot: `velo_task_send` fails and `velo_subtask_report` cannot deliver at all.
   Measured with the outer child held back until after the inner join — its report
   never lands. **The unregister belongs to the LAST scope to close**, so the
   registration must be owned by the stack (or refcounted), not by each nursery.

Also measured, and good news: the SPAWN side already works, and the registry still
drains at teardown (the parked owner is terminated and its terminate cancel+finis
both scopes), so the hang does not additionally strand a slot.

Then lift `domain_body_has_nested_domain` (compiler.c) plus the codegen twin, and
teach escape/cancel/deadline to address the stack top. Planned core → VM → native,
the epic's established order; natively the nesting DEPTH is statically known per
task, which the VM cannot assume.

## #62 — a REFCOUNTED task registration (decide before #60 slice 4's stack)

**Measured, not hypothetical** — `tests/integration/test_nursery_stack.c` (#60 slice
4a) pins it: `velo_nursery_fini` UNREGISTERS the owner id, and with two live
nurseries in one task the INNER scope finis first, while the outer scope is still
live. A child that reports LATE then finds a NULL registry slot, `velo_task_send`
fails, and `velo_subtask_report` cannot deliver at all. The second case in that file
holds the outer child back on purpose and shows the report never landing.

**Do NOT special-case "the last scope to close."** The registration is a resource
with several potential holders, and the answer is an explicit acquire/release pair:

```c
int  velo_task_registration_acquire(velo_task_header_t *task);  /* idx, or <= 0 */
void velo_task_registration_release(int idx, velo_task_header_t *task);
```

- `acquire` on an already-registered task returns the SAME idx and bumps a per-slot
  count (`velo_nursery_init` already reuses an existing registration — slice 1
  measured that, and it is why both scopes share one id).
- `release` is identity-guarded (as every unregister site here already is) and
  clears the slot only at zero.
- N nurseries per owner become N acquisitions: the natural case, not a special one.

**It generalises past nurseries, which is the argument for doing it now rather than
patching the stack.** `velo_supervisor` registers itself (`supervisor.c:268`), and
the terminal paths unregister unconditionally (`velo_task_notify_owner`,
`velo_subtask_report`, the scheduler's teardown drain) — so "who owns this slot" is
already answered differently in four places. A count makes the question answerable
once. The terminal paths stay unconditional on purpose: the task is dying, so
clearing the slot is right, and a nursery's later `release` finds the identity guard
false and does nothing.

**THE HOLE TO CLOSE IF YOU PICK THIS SHAPE.** `g_velo_task_registry[]`
(`task_pipeline.c`) is a bare pointer array with no per-slot metadata, and the
TERMINAL unregisters (`velo_task_notify_owner` twice, the scheduler's teardown
drain) zero the slot UNCONDITIONALLY. A count living beside the slot must therefore
be zeroed by those paths too — otherwise the next `velo_task_register` to recycle
that index inherits a stale count > 0, its slot can never be released, the registry
fills, and `velo_nursery_init` starts warning "registry full; the nursery is
unusable" for every later nursery in the process. That is a slow-burn resource bug
from an otherwise correct design, so it belongs in the first patch, not a follow-up.

### The simpler alternative, which may be better

**Delete `velo_nursery_fini`'s unregister entirely and let the TASK own its slot.**
`velo_task_notify_owner` already unregisters on every terminal path — including the
ownerless case and the `velo_nursery_abandon`-disowned one — and the scheduler's
teardown drain covers a still-queued task. So a slot released only at task death
needs **no count and no new API**, and it collapses the "four different answers to
who owns this slot" by DELETION rather than by arithmetic. `fini` keeps only the
JOIN PIN release.

Cost: a long-lived task that used a nursery once holds one registry index until it
dies — though note it already holds one from `init` to `fini` today, so the exposure
is bounded by `VELO_CONFIG_MAX_TASKS` and only bites if many long-lived tasks each
briefly own a nursery. **Measure that before choosing**: if the shell's job tasks or
a supervisor tree fit that shape, acquire/release earns its keep; if not, deletion is
strictly less machinery.

Either way, small, self-contained, and **worth landing before the nursery stack** —
the stack written against the current API would need a "last scope" rule that both
of these delete.
## #63 — a GUARDED mailbox-park helper in core (`velo_task_block_receive_checked`)

A mailbox park has two preconditions, and the codebase now enforces them in two
different places at two different altitudes:

- **The reference** — the task must be held by something other than the ready
  queue's reference, or the park frees it. Enforced repo-wide since `4c4bc20` by a
  debug assert in the scheduler's park arm.
- **The tier** — the task must actually HAVE a mailbox. Enforced in exactly ONE call
  site: the VM's spawned-child path (`#60` slice 2, after a case-less `select`
  reached a mailbox park on a light task and freed it — an ASan-confirmed UAF).

The tier half wants the same treatment as the reference half: one core helper rather
than one call site at a time.

**Spell it as a MACRO, not a bare function**, because the thing it mirrors is a
macro that RETURNS from the `run_fn`:

```c
#define VELO_TASK_BLOCK_RECEIVE_CHECKED(self)  /* wraps the fn + returns */
velo_task_status_t velo__task_block_receive_checked(velo_task_header_t *self);
```

A caller who copies `VELO_TASK_BLOCK_RECEIVE`'s usage and writes the function call
as a bare statement would fall straight through into the code after the intended
park, with `sched_state` already set to `BLOCKED_RECEIVE` — silently running past a
park, which is exactly the class this entry exists to prevent. Both spellings must
behave identically.

It parks when the task is messaging-tier, and **raises** (`VELO_RAISE_EXCEPTION`
with a code, not merely a `FAILURE` status) when it is not: a tier violation that
fails with no exception frame is about as hard to locate as the hang it replaces. A
light owner's `velo_nursery_drain` returns `outstanding` without draining, so the
park would never wake — a HANG, the worst outcome available.
`VELO_TASK_BLOCK_RECEIVE` stays for tasks that are messaging by construction; the
checked form is for any path where the tier is a RUNTIME property, which is now a
real category (`velo_task_promote_messaging`).

Then convert the VM's hand-rolled check to it, and the invariant lives in core with
the assert instead of in one backend.

## #53 — a plain task that is BOTH spawned and called (SHIPPED)

Both symbols are emitted now and the call gate reads `task_emits_plain_fn`, the
same predicate the emitter answers. Residue tracked as #53b in docs/backlog.md:
the trivial child still INLINES the body rather than calling the plain function,
so it is lowered twice — pinned for agreement by
`native_task_both_spawned_and_called`.

Original entry:

```python
task twice(v: int) -> int:
    return v * 2

task main() -> int:
    mut r: int = 0
    with Domain() as g:
        c = spawn twice(10) inside g
        r = await c
    return r + twice(1)      # <- no `velo_user_twice` symbol exists
```

The emit dispatch writes EITHER a state-machine run_fn OR a plain callable
function, never both, and being a spawn target forces the run_fn. At HEAD the
call gate keyed on asyncness alone, so it admitted this call and emitted
`velo_user_twice(...)` against a program defining only `velo_user_twice_run`
— **uncompilable C**, the class this project ranks worse than a decline. Slice
0b closed the hole by gating the call on `task_needs_async_lowering` (the one
authority on whether a plain symbol exists), which turns it into an honest
decline; the fence is row 2 of `test_codegen_chan_sync_send_declines`.

The LOWERING is straightforward and worth doing: for a task that needs the
run_fn only because it is spawned (not because it parks), emit the plain
function as well and have the trivial one-state child call it. That removes a
decline the "task_is_native ≡ true" arc will otherwise have to carry, and it
gets more valuable now that send-only producers are ordinary callables (#51) —
a producer being both called and spawned is a natural shape.

## #77 — USE-AFTER-FREE in the checker: a `sig` pointer into a realloc'd table

An ordinary `velo prog.velo` run reads freed memory whenever a generic is
instantiated with a FUNCTION-typed argument. ONE such instantiation is enough —
monomorphize's fixpoint re-runs `clone_for` against the recorded tuple after
the clone's own `build_task_sig` has grown the table. Nothing meta, nothing
exotic:

```python
"""d"""

task twice(x: int) -> int:
    """d"""
    return x * 2

task describe[T](v: T) -> int:
    """d"""
    return 1

task main() -> int:
    """0 — an ABSOLUTE, because this body becomes the regression case."""
    mut bad: int = 0
    if describe(twice) != 1 or describe(41) != 1:
        bad = bad + 1
    print(bad)
    return bad
```

ASan, on the plain binary — one type check, no test harness:

```
ERROR: AddressSanitizer: heap-use-after-free ... READ of size 4
    #0 inst_type_same   typecheck.c:4101   (a->sig->nparams)
    #1 clone_for        typecheck.c:11657
    #2 monomorphize     typecheck.c:11881
freed by:
    #1 build_task_sig   typecheck.c:12323  (realloc of tc->sigs)
    #2 monomorphize     typecheck.c:11912
previously allocated by:
    #1 typecheck_impl   typecheck.c:16110
```

**THE CAUSE IS ONE LINE OF REPRESENTATION.** `tc->sigs` is a `realloc`-grown
array of `sig_t`, and `type_t.sig` holds a raw POINTER into it. `remember_mono`
stores each instantiation tuple's `type_t` BY VALUE, so a recorded tuple keeps
that pointer. Monomorphization then calls `build_task_sig` for every clone it
synthesizes (typecheck.c:11912) — and the moment that grows the table, every
`sig` already recorded dangles. `clone_for` dereferences them on the NEXT
instantiation of the same generic, and why a scalar-only
instantiation is safe (a scalar `type_t` carries no `sig` to follow). The `sig`
of a task-as-value comes from `&tc->sigs[i]` via sig_lookup, NOT from the
individually-allocated `intern_sig` pool — which is why an annotation-derived
function type does not reach this and a named task does.

The fix direction is already written down eight lines above the free site:
`build_task_sig` returns an INDEX because "the index is stable across the
table's reallocs", the pointer explicitly is not. So either a recorded tuple
keeps the index too, or the sig table stops moving (chunked, or an array of
individually allocated `sig_t`). The second is the smaller behavioural change
— every `&tc->sigs[i]` becomes `tc->sigs[i]` and no other invariant moves.

**It is a silent wrong answer before it is a crash.** The read returns whatever
now occupies the freed block, so `inst_type_same` can answer either way: a
spurious "same" collapses two instantiations onto ONE clone body (a miscompile
— the wrong specialisation runs), a spurious "different" makes a redundant
clone. Two observed garbage values were `0xa61` and `0x3d20746e69203a6e`, the
ASCII of `n: int =` — i.e. a SOURCE TEXT address dereferenced as a `type_t *`.
Whether it crashes depends only on whether the address is mapped: the standalone
run above completes with the right answer, and the same program inside a test
binary (680 cases of heap history) segfaults.

**Found by** the `@has_signature` slice (gitea #9). That form's natural pin is a
generic guarded on `@has_signature(@typeof(v))` and instantiated twice — once
with a task value, once with an int — which is exactly the shape above, so the
demonstration that most shows why the operator exists CANNOT BE PINNED until
this is fixed. Add `meta_has_signature_generic` (both instantiations, absolute
expectation) as this fix's regression test.

**DONE.** The fix is the entry's own second direction, the smaller one: the
sig table stopped moving — `tc->sigs` became an array of individually
allocated `sig_t` (the `sig_pool` shape from eight lines away), so
`type_t.sig` and every recorded mono tuple keep raw pointers that survive
the table's growth. `build_task_sig` still returns the index (its callers
keep `sig_idx`), the pointer-arithmetic index derivation went with the value
table, and both fini paths free the slots. The `sig_pool` comment that
called the value table "stable" — the exact false belief — now records what
it cost.

Pinned by `meta_has_signature_generic` (tests/lang_cases/codegen.velo +
assert_codegen + a VM absolute), the shape the entry prescribed: the guarded
generic instantiated with a task value and an int, with ABSOLUTE
per-instantiation rows because both backends fold `@if` in the front end and
a parity diff cannot see a shared wrong answer. Teeth: with typecheck.c
reverted to HEAD the suite SEGFAULTS exactly at this case (the entry's
"inside a test binary segfaults", measured again), and the entry's repro
program runs ASan-clean with the fix where it reported the
`inst_type_same` use-after-free before. PIN DURABILITY, stated: the CI-run
protection is a SEGFAULT that depends on the test binary's heap history (the
standalone run completed with the right answer even unfixed) — it does crash
today, measured, but no gate runs this case under ASan (test_lang_codegen is
excluded from asan_runtime_tier for time; codegen_parity_asan covers
examples/, not lang_cases/). The pin is a crash, not an assertion. NOTE: test_lang_typecheck's
asan_runtime_tier exclusion does NOT lift with this — its failure is a
separate 1376 B leak, measured, not this UAF.

## 46. Async STRUCT METHODS have no native lowering (contained: they decline)

A struct method whose body parks (`sleep`, `coop while/for`, a
recv-loop, a socket park, `with Domain()`) is admitted by
task_is_native's async branch exactly like a top-level task, but
method bodies always go through the SYNC emitter — there is no async-method machinery (a
method is a free function; an async one needs a task struct, a resume
enum, and a persisted `self` field). Before containment this was a
three-way gate/emitter split (census 2026-08-07): a recv-loop or
socket-park method SEGFAULTED the compiler (one NULL-decl deref), a `coop` loop method compiled to a plain C
loop (cooperation silently dropped — a long coop method starves the
scheduler natively while cooperating on the VM), and sleep/Domain
methods hit the lower_native_stmt cg_fail. struct_is_native now
declines any task_is_async method (the containment); the real fix is
routing methods through emit_native_async_run with self as a persisted
param field (size L). The containment already removes the one known
reachable path to the two "statement not supported" cg_fails
(codegen.c lower_native_stmt/lower_native_expr defaults); the real fix
keeps them unreachable — they remain the defensive default for any
un-gated AST kind, not deletable.

**DONE (2026-08-17).** The scouted four edits landed as recorded (owner-
qualified async naming via `cg_async_name_stem` / `cg_method_owner_struct`;
the async struct + run_fn forward decl from INSIDE the existing struct arm;
the async RUN body in the method-bodies loop; `program_has_async` walking
methods), and the call site — the piece the scout left — arrived as the
SIBLING resolver `callee_method_decl` + `callee_async_target_decl`, shared by
the whole sync-call-to-async family so gate and emitters cannot disagree.
The receiver rides the ordinary struct spawn-arg region path as the method's
own `self` param; three axis walks had to learn the method edge, each caught
by a compile error or probe rather than reading (`node_calls_task_async` —
the child-axis members, measured as a missing region field;
`task_is_child_shape`'s caller loop; `spawns_reach` — measured as the chain
probe's unemitted callee). The containment collapsed to `task_is_native`.

THE NEW FENCE, and it guards a MEASURED divergence: the method's only
admitted receiver use is a scalar/enum/str FIELD READ, under whatever name
its first parameter carries (`node_uses_recv_beyond_reads`, INVERTED — any
other mention declines) — the VM runs the blocked call against the caller's
receiver in place while the spawn snapshots it, and with the fence planted
off, `v, c.n` answers 42/42 on the VM and 42/41 natively. The review of this
slice DEFEATED the first fence four ways (a receiver renamed off the literal
"self"; append / index-write / dict-write through a field; a sync method on a
struct field — each a measured silent divergence) and found two
uncompilable-C splits besides (a compound-assign root reaching the nested
call gate with no plain symbol; the two method driver arms made exclusive,
which a name-collision with a spawned task breaks). All six are decline/
parity rows now, one per escape spelling.
Pinned by four codegen cases + a decline row + the VM shared-receiver
premise case (84), each teeth-checked one-plant-at-a-time (naming, reach,
child-axis, fence — every plant failed exactly its own case), plus
`examples/async_method.velo` under the ASan glob. Explicit
`spawn c.tick() inside d` of a method stays declined (spawn_target_decl
resolves no method), and a method opening a Domain keeps call_to_async_ok's
task_has_domain fence.

## 42b. `!` escaping a `with Domain()` still declines — split the TRYPROP preamble

The `fail` half shipped: emit_async_branch has a FAIL arm that closes the
block on the way out — this scope's error-exit defers, its drain-join,
then the outer scopes', innermost first — mirroring the RETURN arm beside
it. `!` is its exact twin semantically and is still DECLINED, for a
mechanical reason worth stating so the next attempt does not re-derive it.

`lower_eu_tryprop_preamble` (codegen.c, static) emits the operand hoist
AND the whole error edge — defers, result, jump — as ONE unit, with no
seam a join can interleave into. The FAIL arm needed no such split
because the walker could build the error value itself from three shared
helpers (`expr_struct`, `struct_index`, `lower_native_expr`).

THE WORK: split the preamble into a hoist half (`velo__eu<k>` + the
`if (…is_err) {` opener) and a propagation half, so the Domain edge can
emit hoist → its own defers/joins → jump while the sync path keeps
emitting the two back to back. Then add the TRYPROP-root LET/ASSIGN arm
to emit_async_branch, add VELO_AST_TRYPROP to `node_count_escape_joins`
IN THE SAME COMMIT as that arm (an uncounted join desyncs every resume
state after it — the park-count assert catches it, loudly, which is how
the FAIL arm's own miss surfaced), and drop the TRYPROP decline in
domain_branch_ok.

AND CHECK `native_arm_body_ok` HAS NOT REGRESSED to `node_has_return`.
That guard is what fails FIRST for a newly-counted kind: it read
node_has_return when FAIL joined the count, so a `fail` in a `case` or
`timeout` arm counted a join lower_native_select cannot emit and
`--emit-c` ABORTED on a legal program (found by review, fixed by moving
the guard to node_has_escape). `!` is covered by that same predicate
today, so the arm-gate half of admitting it is already done — but a
regression there re-opens both the crash and the silent divergence the
same fix closed (`!` in a select arm orphaned the sibling child: native
`3` against the VM's `slow done / 3`).

WHAT NOT TO DO, measured: do not let the escape join at the shared
terminate label instead. It runs every armed defer before any join (VM
`worker finished / outer defer`, native the reverse — disagreeing with
native's own `return` edge too), and it puts the wait past the task's
unwind mark, so a `cancel` no longer reaches it and a cancelled scope's
grandchild runs to completion. Both were built, measured and reverted.
The runtime-fault control case pins why the label itself cannot join.

This is what `with open(…) ! as f:` inside a Domain body is waiting on
(see #42).

**DONE (2026-08-17).** Exactly the entry's plan: the preamble split into
`lower_eu_tryprop_hoist` (operand + the error-arm opener) and the shared
`lower_eu_rewrap_store` (ONE re-wrap spelling with the sync path, which
recomposes unchanged), plus a third shared piece the entry did not name —
`lower_eu_tryprop_ok_bind`, one ok-value landing for the sync LET/ASSIGN
arms and the walker. The walker arm composes hoist -> re-wrapped store ->
interleaved per-scope error-defers/joins -> jump, with the joins INSIDE the
conditional error arm (unlike fail, the escape is conditional; the ok path
falls through to the block's end-join). VELO_AST_TRYPROP joined
node_count_escape_joins in the same commit; native_arm_body_ok still reads
node_has_escape, and the select-arm coverage note was corrected — #42b does
NOT bring select-arm `!` back (lower_native_select is not the walker), the
guard still declines it. Pinned by the escape case (printed ORDER absolute:
worker finished / outer defer / handled — the join waits, defers interleave)
and the ok-path twin; teeth both ways: the uncounted-join plant aborts on
the park-count drift assert, the neutered-arm plant fails the case with
`worker finished` VANISHED — the exact orphaning the edge exists to prevent.
`return f() !` in a Domain body stays declined (a TRYPROP return value is
expression-position); `with open(...) ! as f:` inside a Domain (#42's
waiter) now has the machinery it was waiting on.

## `lang_example_grad_descent` FAILS on a fresh `VELO_TENSOR_ACCEL=OFF` build — SHIPPED

Filed 2026-09-07 closing the lowering-gaps epic (LG-S6); fixed same day. A
fresh `cmake -B build` on a box with no CBLAS auto-detects
`VELO_TENSOR_ACCEL=OFF` (the pure-C tensor path, also the DEFAULT on the
4-core travel box); `examples/grad_descent.velo`'s `matmul_accel` calls then
run the pure-C fallback instead of BLAS, and the system runner's
`lang_example_grad_descent` pattern — an exact-digits transcript of the
training loop's printed loss, calibrated from an ON/accel run — no longer
matched, going red ("Missing expected patterns") on every fresh OFF clone.
Worse than a lone red example: `verify.sh` bails at the ctest rung on a
failing case and never reaches the tree-wide clang-tidy rung, so **every
fresh OFF clone silently skipped tidy** (macro-S1's `astvalue.c` shipped 6
real tidy findings this way; only the master ON ladder caught them).

**Measured divergence** (same box, same commit, OFF vs ON, `examples/grad_descent.velo`
unmodified): `epoch 0`, `20`, `30` identical; `epoch 10` already differs in
the last printed digit (`0.708697` OFF vs `0.708698` ON); from `epoch 40` on
the pure-C and BLAS `matmul_accel` kernels sum in a different order and the
100-iteration loop compounds the rounding difference — `epoch 80`:
`5.39239e-09` (OFF) vs `5.42747e-09` (ON); `final loss`: `2.50679e-11` (OFF)
vs `2.75122e-11` (ON), a ~9% relative difference despite both being a
correct fit. Confirmed PRE-EXISTING and unrelated to tensor math changes: an
unmodified master OFF checkout reproduces it identically. Confirmed the VM
and the compiled-C native path never diverge FROM EACH OTHER on either accel
setting (both call the same `matmul_accel`) — the codegen-parity suite that
also reads this example's fixture row was never at risk; only the
fixed-digits system-test pattern was.

**Fix (option b, deterministic output, plus a loosened pattern as a second
net):** `examples/grad_descent.velo` now tracks whether the loss decreased,
checked every epoch (not just the printed ones — strictly stronger than
sampling the 10 printed checkpoints, at no visible cost), and whether the
final loss is converged near zero (`converged = final_loss < 1.0e-8`, three
orders of magnitude above either FP path's ~2.5–2.75e-11 final value),
printing both as `True`/`False` lines. Both are `True` identically on OFF
and ON — the qualitative claim gradient descent is supposed to demonstrate
holds on both FP paths even though the printed loss digits do not. The
transcript still prints the actual falling loss every 10 epochs for a human
running the example by hand; the system test's pattern no longer pins those
digits (matched via a real float grammar) and instead pins the shape of the
transcript plus the two deterministic booleans. Verified PASS on both a
fresh `-DVELO_TENSOR_ACCEL=OFF` build and a `-DVELO_TENSOR_ACCEL=ON` build
side by side, full `tests/system/run_tests.py` suites green on both. Teeth
of the new pin measured by the review (`velo-reviewer`, scaling the
gradient's effective learning rate as a stand-in for a wrong adjoint): a
±20–25% error in the derivative flips `converged`/`monotonically decreasing`
to `False` identically on both OFF and ON — the 9% OFF/ON divergence itself
comes nowhere near that boundary. Un-masks the tidy rung: a fresh OFF
clone's `tools/verify.sh` now reaches all five rungs, tidy included.

## 5. Computed-goto coroutine resume (evaluated alternative — low priority)

**Source:** `../async-coro/include/coroutine/controls.h` — `Coro_block` /
`Coro_yield` store a resume point as a label address (`coro->label = &&L;`) and
re-enter with `goto *coro->label`.

An alternative to Velo's switch-based `VELO_TASK_YIELD_RESUME`: instead of
enumerating resume points in a dispatch `switch` and tracking a `user_state`
integer, the GCC/Clang **computed-goto** extension lets a coroutine resume at any
label directly, which makes the yield/block macros simpler and removes the
fixed resume-point count.

The idea recurs across the archive — the earliest form is
`wondercore/src/ideas/new.c` (2020), where a "construct" phase captures the
addresses of several named entry points (`&&mul`, `&&div`) into the task struct so
a *caller* can later resume the task at a chosen entry by setting
`task->label = task->mul`. That's effectively a small vtable of resume points —
multiple callable entries on one coroutine — a neat trick if a port/method model
ever wants it, but the same ISO-portability caveat applies.

`hohto/old/co_routine.h` (2022) builds the goto-recursion layer on top of it:
`HOHTO_CALL_LABEL(label)` pushes `&&return_point` onto the coroutine's stack and
jumps to a labelled subroutine; `HOHTO_RETURN_FROM_CALL()` does `goto *pop()`.
Same mechanism as cloudc's `LOCAL_CALL`/`LOCAL_RETURN` — and the same reason Velo
doesn't need it: `lisp_eval.c` reifies recursion as continuation frames instead.

**Verdict:** not worth churning the established pattern. The trade-off is
**ISO portability** — computed gotos are a GCC/Clang extension. Velo's Linux and
Windows (mingw-gcc) builds would both accept it, but adopting it forecloses any
future non-GCC toolchain (e.g. MSVC-native) and Velo's switch-based resume
already works cleanly. Recorded here so the option isn't rediscovered from
scratch; revisit only if the switch-based resume-point ceiling ever bites.
(`old/cloudc/TODO` shows the MSVC escape hatch was contemplated — a
`CC_LABEL_TO_PTR` / `CC_LABEL_JUMP_PTR` pair backed by inline asm,
`__asm{ mov [p], offset case_1 }` — so the gap is bridgeable, but wrapping
label-as-value behind a per-compiler macro is exactly the complexity the
switch-based scheme avoids.)

## 8. Dynamically-loaded command/task plugins

> **MOVED 2026-09-11 (backlog triage) — status text below is STALE:** the dlopen loader, manifest export, lifecycle hooks and the Win/POSIX dynlib shim ALL SHIPPED (`src/velo/core/module_loader.c`, `dynlib.c`, `docs/modules.md`); the "still open" list below predates them.

> **Partial:** the **task info-query seam** landed (a small slice toward the ABI
> version-negotiation below). Every task self-describes: `VELO_TASK_INFO(maj, min,
> pat, name, desc)` at the top of a `run_fn` declares a `static const`
> [`velo_task_info_t`](../include/velo/version.h) holding the task's own
> major.minor.patch, name, and description, with the Velo version it was built
> against and `sizeof` auto-filled (forward-compat via `struct_bytes`). The
> runtime reads it with `velo_task_request_info(task)`, which invokes the
> `run_fn` with a light query task in the new `VELO_TASK_STATUS_INFO` sched-state;
> the `VELO_TASK_ENTRY_*` macros answer it from a mandatory `INFO` case (parallel
> to `TERMINATING`) by pointing the thread-local `tl_velo_task_info` at the
> record and returning before the body runs. Versions are plain `uint16` triplets
> (0..65535, no bit-packing) in [`version.h`](../include/velo/version.h); the seam
> lives in [`task.h`](../include/velo/task.h)/[`task.c`](../src/velo/core/task.c).
> Mandatory by construction — a task using an `ENTRY` macro must declare
> `VELO_TASK_INFO` (or `VELO_TASK_INFO_ANON()`) or it fails to compile, so every
> dispatched task self-documents. Zero cost to normal dispatch (the `INFO` case
> rides the existing entry switch). Tests: `tests/unit/test_task_info.c`.
> **Contract:** safe only on info-aware tasks (querying a `run_fn` that has no
> `ENTRY` dispatch would run its body against the light query header).
> **Still open:** the actual dlopen loader, manifest/catalogue export, lifecycle
> hooks, and the Win/POSIX shim below.

**Source:** `../hohto/old/{plugin.c,server.c}` — the only *implemented* plugin
loader in the archive.

hohto's commands aren't linked in — they're **shared objects discovered at
runtime**. The server scans a startup directory for `lib*.so`, `dlopen`s each,
and calls a single well-known export `const char** hohto(void)` that returns a
NULL-terminated **catalogue** of the coroutine-entry symbol names the library
provides. Each name is `dlsym`'d and spawned as a coroutine. Adding a command is
"drop a `.so` in the directory" — no core rebuild.

**Why Velo might want it:** Velo's shell is already **command-agnostic** — it
dispatches a caller-supplied `velo_shell_command_t` table and names no concrete
command (see CLAUDE.md, "Commands are data"). A plugin loader that populates that
table from `.so` files at runtime is the natural extension: third-party or
optional commands without touching `velo_apps_builtins[]` or relinking. The
catalogue-export convention (one symbol returning a manifest) is a clean, minimal
ABI seam.

**Caveats if pursued:** `dlopen`/`dlsym` are POSIX; Velo cross-compiles to
Windows, so this needs a platform abstraction (`LoadLibrary`/`GetProcAddress`)
alongside the existing `sync`/`thread` shims — and the Windows fallback is "no
plugins," mirroring how `--shell` degrades. It *complements* the static builtins,
it doesn't replace them. Lifetime/ABI versioning (a plugin outliving an engine,
or built against a stale header) needs a real story before this is more than a
convenience. Lives in `apps`/executable, not the library core.

**Proof the model scales:** `meta-bcode/src/cloud_c` (loader in `dll.c`) carried
this much further than hohto — a whole `plugins/` tree where each module is a
`module.h` + `functions.c`, and real third-party libraries were hosted as plugins:
**SQLite, OpenSSL, linenoise, sockets/IO, even a web server**. Evidence the
"commands/integrations as loadable modules" model holds up at scale. One concrete,
cheap win to lift independently: the **linenoise** plugin gave the REPL line
editing and history — a small, self-contained upgrade to Velo's shell with no
plugin system required.

**Best ABI to copy — `old-threadmill/threadmill/plugin.h`.** The plugin model
recurs across the whole lineage (hohto 2022, old-threadmill 2021, meta-bcode 2024),
so it is clearly the intended distribution mechanism — and this 2021 version is the
cleanest seam, answering the ABI caveat above directly: a plugin exports one
`get_info()` returning a manifest with **version negotiation**
(`required_platform_version[3]` + `plugin_version[3]` triples), name/description,
and a NULL-terminated **task table** (name + description per entry). The loader
`dlsym`s each named task and recognises **`init` / `destroy` lifecycle hooks** by
name. That manifest-plus-version-triples-plus-lifecycle shape is exactly the seam
Velo would want — adopt it, not hohto's bare name catalogue.

## 17. Supervision trees — structured-concurrency depth

> **MOVED 2026-09-11 (backlog triage) — status text below is STALE:** Phase 2 (one_for_all/rest_for_one, restart limits, structured shutdown) SHIPPED — the earlier "Remaining" bullet lists exactly what Phase 2 delivered.

> **Status: PHASE 1 DONE** — `velo_supervisor` with restart policies, intensity limits and nested escalation shipped; the vision-level piece remains (below).
> analogue). Single-level failure handling shipped in #9; the multi-level
> supervisor layer shipped here across two phases.

The nursery now gives single-level join + cooperative cancel + **failure
propagation**:
- ✅ **Failure propagation** *(shipped in #9)* — a failing child auto-cancels its
  siblings and latches `velo_nursery_failed`; the scheduler's terminal path reports a
  child to its owner however it ends (the `report_to` back-link), so an uncaught
  `FAILURE` can neither hang the join nor leak a registry slot.
- ✅ **Exit-status surfacing** *(shipped)* — the owner's `on_done` learns success vs.
  failure per child (`ok` flag), and `velo_nursery_failed` flags an aborted scope.

Remaining — the larger, vision-level piece:
- **Supervision trees** — an Erlang-style supervisor layer over **multi-level** task
  trees: restart strategies (one-for-one / one-for-all / rest-for-one), restart
  limits, and structured shutdown ordering.

This is the runtime's analogue of the kernel's process tree + init-style supervision.

> **Phase 1 DONE** — `velo_supervisor_t` (`supervisor.h`/`supervisor.c`): a
> reusable messaging task that restarts children created from factory specs
> (`velo_child_spec_t`: factory + restart policy permanent/transient/temporary)
> under the **one_for_one** strategy. Restart-intensity limit (max restarts per
> window, via the #15 clock) → on overload the supervisor gives up, terminates
> its children, and reports `FAIL` to its own owner — so supervisors **nest into
> a tree** (a parent restarts a failed child supervisor). Structured shutdown
> terminates children in reverse start order and joins them. The supervisor holds
> one self-reference for its parked lifetime (it blocks in `BLOCKED_RECEIVE`).
> See [`docs/supervision.md`](supervision.md).
>
> **Phase 2 DONE** — the `one_for_all` and `rest_for_one` strategies. A warranted
> child exit (decided by the exited child's own policy) now drives a **two-phase
> machine**: signal the affected *live* siblings to terminate (youngest first),
> park until their exits drain, then re-create the affected slot set in start
> order. `one_for_all` affects every slot; `rest_for_one` affects the exited slot
> and every slot started after it; `one_for_one` (P1) still touches only the
> exited slot. A `TEMPORARY` child in the affected set is terminated with the
> group but not re-created; the triggering exit counts as one restart against the
> intensity window regardless of group size. State lives in two new fields
> (`restarting`, `restart_from`) re-derived at each `BLOCKED_RECEIVE` re-entry.
> Tests in `tests/integration/test_supervisor.c`.
Builds entirely on the existing nursery, messaging, the `velo_task_signal` control
primitive, and the `report_to` terminal-report hook.

## 19. Futures / promises — one-shot awaitable value cells

> **Status: P1 + P2 SHIPPED.** `velo_future_t` (`include/velo/future.h`,
> `src/velo/core/future.c`): a ref-counted write-once cell — `velo_promise_fulfill`
> / `_fail` / `_break`, `velo_future_await` / `_get` / `_is_ready` / `_failed`.
> Awaiters live in a per-scheduler future-waiter registry modeled one-to-one on
> the IO-waiter registry; resolving scans it and re-queues every awaiter on the
> existing parked-task wakeup path. Multi-waiter, broken-promise, and the
> termination-cleanup invariant (`velo_scheduler_future_cancel` in
> `velo_task_apply_signal`, `_fini` in scheduler teardown) are wired and tested
> (P1, single-home).
>
> **P2 shipped** — two follow-ons:
> - **`velo_future_await_timeout`**: the deadline-bearing await, arming a timer
>   alongside the future-waiter park; whichever fires first cancels the other
>   (`velo_task_timed_out` discriminates), mirroring `velo_task_receive_timeout`.
>   `velo_scheduler_timer_drain` cancels a paired future-waiter, symmetric to its
>   IO-waiter cancel.
> - **Cross-scheduler resolution**: the **producer may run on any scheduler**;
>   awaiters of one future still share a single home (the registry stays
>   single-owner, lock-free). Implemented as **poll, not push** (the original
>   design sketch below proposed routing via `velo_task_signal`; the shipped
>   design is simpler and lossless): `state`/`home_sched` are atomic; the producer
>   publishes `state` (release/seq_cst) and routes a wake to the awaiters' home
>   (the `velo_scheduler_queue_task` idiom — `cond` broadcast + IO wakeup pipe);
>   the home's engine polls its own registry each tick and in the idle backoff
>   (`velo_scheduler_future_poll`), and a seq_cst **park/resolve handshake**
>   (publish-home-then-recheck-state on the awaiter; publish-state-then-read-home
>   on the producer) plus a `velo_scheduler_future_any_ready` guard in the engine's
>   idle-wait predicate close the lost-wakeup window. ThreadSanitizer-clean across
>   stress runs. (One subtle bug caught in review and fixed: the park recheck-
>   unwind must also cancel an `await_timeout` timer, else it re-dispatches the
>   completed task.)
>
> Tests: `tests/unit/test_future.c` (incl. hand-driven two-scheduler-id routing),
> `tests/integration/test_future_system.c` (incl. a real two-core cluster:
> awaiter on core 0, producer on core 1, plus a timeout-racing-the-park
> regression). A **toy-compiler integration test**
> (`tests/integration/test_toy_compiler.c`) demonstrates the headline use — semantic
> analysis (type inference) as a **future dataflow over a fixed AST**: every node
> carries a future, one analyzer task per node is spawned under a nursery (the
> `Domain()` scope), each awaits its dependency nodes' futures and fulfills its
> own, so the scheduler resolves the AST bottom-up. That is the concrete first
> step toward #13's `domain.velo` semantic pass and #4's dataflow model — the
> language track's `async`/`await` lowering, in miniature, on shipped primitives.
>
> Original design notes (forward-looking, pre-implementation) follow. Like #18 it
> was not salvaged from the archive — the prototypes never grew a futures type (the
> one `future/` path in the lineage, `hohto/old/future/srsw_queue.h`, is a
> misnamed SRSW queue, not a promise; see the "not salvaged" table). It is
> recorded here because it is the one task-composition primitive Velo's current
> set leaves a clean gap for.

**The gap.** Velo has three ways for one task to learn another's result, and none
is a plain "compute X elsewhere, hand me a handle, I'll await the value later":

- **Mailboxes** are a *stream* of N messages to a single consumer — the wrong
  shape for a single write-once result, and the receiver must own a mailbox
  (messaging tier).
- **Nurseries** (#9) give *join*: a parent blocks until its children finish, and a
  child reports completion (`velo_subtask_complete`) — but the join is structural
  and all-or-nothing, not a per-result handle the parent can pass around, store,
  or await out of spawn order.
- **`velo_io_wait` / timers** park on an *event*, not a *value*.

A **future** is the missing shape: a one-shot, write-once cell that starts
*pending* and transitions exactly once to *fulfilled (value)* or *failed
(error)*. The producer holds the **promise** (write end); any number of consumers
**await** the **future** (read end), parking until it resolves and resuming with
the value. It is the async value-return primitive — `spawn` returns a handle, you
await it when you actually need the result.

**Why Velo wants it.** It is the natural value-carrying generalisation of the
nursery's completion message, and the substrate `domain.velo`'s `async`/`await`
(`docs/domain.velo`) lowers onto: `x = await spawn f()` is "spawn a task whose
result is a future, park on it." It also composes cleanly with everything already
built — a future is just another *block reason* on the same parked-task wakeup
path that IO, timers, and `BLOCKED_RECEIVE` already share.

**Shape if pursued** (a `core` primitive, layering-respecting):

- **`velo_future_t`** — a `ref`-counted (`ref.h`) one-shot cell: a state
  (`PENDING`/`FULFILLED`/`FAILED`), a value slot, and a small list of parked
  awaiter task ids. Producer and each consumer hold a reference; the cell outlives
  whichever end drops first.
- **Producer:** `velo_promise_fulfill(future, value)` / `velo_promise_fail(future,
  err)` — write-once (a second resolve is a no-op or an error), then re-queue every
  parked awaiter onto the home scheduler's ready queue (the existing wakeup path).
- **Consumer:** `velo_future_await(self, future, &out)` parks the task
  (`VELO_TASK_STATUS_BLOCKED` keyed to the future) and resumes with the value;
  `velo_future_is_ready` / `velo_future_get` are the non-blocking probes;
  `velo_future_await_timeout` (needs **#15**) wakes on value-or-deadline with the
  `velo_task_timed_out` discriminator, mirroring `velo_task_receive_timeout`.
- **Single home, cross-core via the home scheduler.** Keep a future owned by one
  scheduler so awaiter wakeups stay on that scheduler's re-queue path; a cross-core
  `fulfill` routes through the owner via the same control-signal mechanism
  `velo_task_signal` already uses to reach a task on its home thread — no new
  cross-thread wakeup machinery.
- **Termination-cleanup is load-bearing here** (see the invariant in `task.h`). An
  awaiting task is a *per-task, per-scheduler registration*, so it must be wired
  into **both** `velo_task_apply_signal`'s cancel set **and** the scheduler
  teardown finalizer — exactly as the timer and IO registries are — or a
  terminated/torn-down awaiter leaks or dangles. Symmetrically, dropping the last
  **promise** reference while still pending is a **broken promise**: fail all
  awaiters with a well-known error rather than hang their `await` forever.

**Multi-waiter is the one real departure** from the existing primitives: a mailbox
has a single consumer, but a future can have many awaiters that all wake on one
resolve (a barrier/broadcast on a value). That argues for the awaiter list rather
than reusing the single-consumer mailbox path.

**Relationships:** generalises the #9 nursery completion into a passable value
handle (a child's result *as* a future); reuses #15's timeout-wait pattern and the
#12/#15/#16 parked-task wakeup path; is the lowering target for `domain.velo`'s
`async`/`await` alongside #13; and a future is a natural first-class
**capability-passing** payload (#18) once messages can carry caps. If fan-in
completion (await *the first of* / *all of* N futures) is ever wanted, that is a
combinator layer on top — and it leans on the SRMW fan-in queue (#3) for the
many-producers-one-awaiter case.

**Status:** vision-level but cheap and self-contained — the core cell plus
await/fulfill on the existing wakeup path is a small, well-bounded `core` addition
(the timeout variant and cap-passing are follow-ons). Unlike most vision items it
has no language prerequisite; it could land as soon as it earns priority, and it
makes #9's results and #13's `await` materially nicer.

## 27. Private declarations — a leading `_`, and `static` in C

> **Status: ✅ SHIPPED (2026-07-18).** A top-level declaration (task / struct /
> const / enum / protocol / sum) whose name starts with `_` is module-private:
> reachable from its own module as always, an error to reach from any other.
>
> **The one owned rule.** `velo_ast_name_is_private(text, len)` (ast.c) defines
> the marker (`text[0] == '_'`). `velo_ast_visible_from` — the ONE copy of flat
> visibility — gained a single line after its own-module arm: a private decl is
> visible only from its own module (`return false` before the import scan). That
> one line covers the FLAT-reference path AND `from X import *` (the wildcard arm
> never runs for it, so `*` silently skips it — Python's behaviour).
> `velo_ast_reachable_as`'s alias branch guards private too (defence-in-depth).
>
> **Clean messages.** The loader's import-item validation (`loader.c`) gives
> `from X import _secret` (and `_secret as s`) its own "'_secret' is private to
> module 'X'" message — "has no" would be a lie, the name IS declared. DOTTED
> access (`X._secret`, always cross-module) is guarded at the checker's four
> dotted-resolution sites (check_call, check_expr ATTR, ty_from_annotation, and
> the dotted-struct-pattern branch) — a name-based check right after the module
> resolves, routed through the shared predicate.
>
> **The C `static`.** A private top-level task gets internal linkage in ONE
> place: `emit_native_signature` prepends `static ` when the task is a top-level
> (not a method), private, and not `main` — the single signature site the
> definition and the forward-decl pass share (async run-fns are already static).
> #26 mangling already namespaces the symbol, so `static` is a linkage nicety
> (keeps it out of the program's exports for @extern/embedding, lets `cc` inline
> it), not what makes it private.
>
> **Scoped as decided:** TOP-LEVEL declarations only (a `_` method or field means
> nothing — the settled bikeshed). Pinned by five loader tests
> (`test_private_*`: own-module runs, flat/alias import rejected, dotted rejected,
> wildcard skips) and `examples/imports_private/` (parity — a public wrapper over
> a private helper, the private task emitted `static`, 20). **Follow-up done:**
> math's `c_floor`/`c_ceil` (the motivating example) are now `_floor`/`_ceil` —
> genuinely private, wrapped by the public `floor`/`ceil`; the README no longer
> has to apologise that "the `c_` prefix is a signal, not a fence".

> Original notes (pre-implementation):
> Small, and it closes a gap the
> language reference currently has to apologise for.

**What is missing.** velo has no privacy marker at all. Import visibility
(`ecd7462`) made an *unimported* name unreachable — but a name you *ask for*,
you get. So a module cannot keep an internal helper, and the standard library
already needs one: C's `floor` answers a `double` where velo's answers an `int`,
so `math` bound the C function under a lower-level name (`c_floor`) and exported a
velo `floor` that wrapped it. That binding existed only to be wrapped, yet
`from math import c_floor` reached it anyway. The reference said so, because it
had to:

> It is **not private**, though: velo has no privacy marker, so
> `from math import c_floor` still reaches it. The `c_` prefix is a signal, not
> a fence.

**The rule.** A top-level declaration — `task`/`struct`/`const`/`enum`/`type` —
whose name begins with `_` is **private to its module**. Its own module's code
reaches it exactly as now; `from math import _floor` is an error. Python's
convention, enforced rather than hoped for — the same trade slice 0 of §26 made
for `___`, and for the same reason: a convention that nothing checks is a
convention that something eventually violates.

**The C half is the good part.** A private task emits **`static`**. Internal
linkage keeps the symbol out of the generated program's exports, so it cannot
clash with a host's C — which matters wherever the generated file is linked
beside other code (`@extern`, embedding) — and it lets the C compiler inline
freely. The mechanism is already there: `codegen.c:5259` emits `static ` for an
`@extern` wrapper today, so this is a condition on an existing emission, not a
new one.

**Two seams.**
- `loader.c:397` — import validation. A private name needs its OWN message:
  today's *"module 'math' has no '_floor'"* would be a lie, and lying to
  someone who spelled the name correctly is exactly the failure mode `ecd7462`
  set out to fix for out-of-scope names.
- codegen's task-signature emission — the `static` condition.

**It does NOT replace §26, and should not be sold as doing so.** The merged
program is ONE translation unit, so `static` does nothing about module A's
`_helper` clashing with module B's — that is still mangling's job. Privacy
shrinks the collision surface and buys internal linkage; it namespaces nothing.
Landing it after §26's mangling means a private name mangles like any other and
the two features do not interact.

**Settle first:** does `_` mean anything on a METHOD or a FIELD (`struct P` with
an `_x`)? Start with top-level declarations only — a field's privacy is a
different question in a language with no accessors, and answering it here would
be scope creep wearing a related name.

## 35. `match` with captures inside a `defer:` body — gate/emitter drift

> **MOVED 2026-09-11 (backlog triage) — status text below is STALE:** FIXED by `e5e4d86e` (a defer body is a block context in BOTH walkers), pinned by `native_local_declared_in_defer_body`.

Found adjacent to the fallible-open review (2026-08-03), pre-existing: the
C backend's gate ACCEPTS a `match` with capture arms inside a `defer:`
body, but the emitter references the capture bindings without declaring
them — the generated C fails to compile (`'x' undeclared`), the classic
gate/emitter drift class (a decline would be fine; emitting broken C is
not). Reproduces with no file I/O involved. The error-model migration puts
`match` in more positions (every fallible seam), so the shape is likelier
to be written now. Fix direction: either teach the defer emitter the
match-capture declaration walk the ordinary statement path has, or decline
match-with-captures in `native_defer_ok` until it does.

## 37. select-with-timeout inside a coop loop: gate accepts, emitter

> **MOVED 2026-09-11 (backlog triage) — status text below is STALE:** the walk is now recursive — `subtree_has_select_timeout` in `codegen_async.c` (`53f53cd5`).
references a missing `velo__deadline` member

Found adjacent to the select-union review (2026-08-03), pre-existing
(reproduces with a plain int future, no error unions): a `select` with a
`timeout` arm nested inside a `coop while` emits
`velo__t->velo__deadline` for a task struct that never declared the
member — the generated C fails to compile (loud, not a wrong answer).
The VM runs the shape. The same gate/emitter class as the select-name
findings; the fix is either declaring the deadline member whenever a
nested select needs it or declining the nesting in the gate.

Addendum to #36 (select-union review, 2026-08-03, pre-existing on the
await path at HEAD): a FOURTH variant — two eu bindings sharing a name
with the SAME error decl but DIFFERENT ok halves (`int ! Boom` vs
`float ! Boom`) pass the gate and emit non-compiling C. The eu identity
is (CT_ERRUNION, sdecl), but the C typedef is chosen by the OK HALF,
which the identity ignores. The same local_decl_represents seam fixes
it: fold the ok half into the identity (ctype_of_type(elem->elem), or
the rendered eu_cname_buf name, beside sdecl).


ADDENDUM (2026-08-07, found again via a tuple select-in-loop pin): the
same missing-deadline emission also reproduces with a PLAIN `while` (a
scalar `select: ... timeout:` inside `while` in a Domain — so it is not
coop-specific, and it predates the coop-in-Domain increment). Root
cause confirmed: `task_has_select_timeout` (codegen_async.c) iterates
only each top-level WITH's immediate statements. Fix: make the walk
recursive over block bodies (if/while/for arms), mirroring the other
body-feature detectors; pin with a scalar select-timeout-in-while
parity case.

## 38. `break` in a recv-loop body emits a bare C `break` outside any loop

> **MOVED 2026-09-11 (backlog triage) — status text below is STALE:** now a safe DECLINE via `block_has_own_loop_ctrl` in `codegen_gate_park.c` (`d826e4dc`).

Pre-existing (dated to before the block-defer lift; found during its
review): `while_is_recv_loop` admits BREAK via native_stmt_ok, but
emit_async_recv_loop lowers the body tail through the sync path,
emitting `break;` inside the manual goto machine — the generated C fails
to compile ("break statement not within loop or switch"). Loud, not a
wrong answer; the VM runs the shape. When fixing: emit_async_recv_loop
is also the one loop emitter that does NOT set cg->eu_defer_loop_entry,
so a break there would emit defers down to the ENCLOSING mark —
unobservable today only because the break never compiles; set the mark
alongside the fix.

## Sentinel-collision sweep after the signed bands — DISPOSED BY MEASUREMENT (2026-08-17)

Queued after three -1/>=0 sentinels broke silently when priority bands
went signed (meta.c's band lookup, vm.c's spawn_band, the
velo_lang_meta_priority out-contract — all fixed with
VELO_LANG_META_PRIORITY_NONE in the #31 slice). The sweep: (a) the BAND
axis is clean — no `>= 0` / `== -1` guard on a band value remains
(grepped, and the #31 review verified independently); (b) the fresh
surface — velo enums with NEGATIVE explicit values, which the stdlib's
TaskPriority now depends on — was probed through BOTH backends: values,
arithmetic, `match` dispatch and `@unique` all correct and ASan-clean,
pinned permanently by native_enum_negative_values /
native_enum_negative_match; (c) the remaining -1/>=0 guards in the lang
layer are all INDEX-space sentinels (stack pointers, pcs, jump patches,
registry slots), a domain that cannot go negative. The general rule
stands recorded: when a value space gains negative members, every
`>= 0` and `= -1` guard on that axis is suspect — audit at the moment of
the signing, as here.

## Decline self-naming in Domain fall-throughs — DISPOSED BY MEASUREMENT (2026-08-17)

Queued as "several bare `return false` arms still answer --why-not-native
with nothing inside a Domain". Probed (EXPR_STMT, ASSIGN, function-typed
LET, the await shapes; try/except is no longer a language form): every
reachable Domain decline now answers with at least the statement-line row
plus the scope cascade. The two real instances of the class were fixed
earlier the same day: the NO-ROW class (an admitted CT_ENUM await died on
an internal failure printing nothing — now a named decline row) and the
WRONG-SECOND-LINE class (an arm-body refusal printing "must name a future"
under the real reason — the arm hoist). The recorded triage
(project_velo_decline_trace) stands: ~222 bare falses vs 46 messages is
NOT a backlog; predicates, propagation and disjunction alternatives must
stay silent or they print FALSE declines. Reopen only with a concrete
repro that prints no row at all.

## #61 — CLOSED (L4, the enum-match totality slice): the emitted C fell off the
## end of a non-void function

`-Wall` on the codegen-parity compile (added with the #60 slice-3 follow-up)
surfaced 2 hits of **"control reaches end of non-void function"**
(`-Wreturn-type`) across `examples/` — `match_captures.velo` and
`async_guard.velo`. The shape: a `match` that returns from every arm emits
`velo__match0_end:;` and then closes the function with no trailing `return`, so a
receiver matching NO arm falls off the end — UB by the letter of C11 6.9.1p12 if
the value is used.

**The "REACHABLE fall-through" this entry once carried does not hold under the
tree as it stands today**, re-examined while lifting the demotion: a bare
CAPTURE/WILDCARD arm's own emitted guard is the unconditional `if (1)`
(`lower_any_match_arm` / `lower_struct_match_arm`), so nothing after an
UNGUARDED one is reachable, and the one shape that genuinely could reach a
None past a capture — a value-returning task whose sum/protocol match has
ONLY a bare capture arm — is refused as a native DECLINE (`--why-not-native`),
not emitted, verified by direct construction. Whatever this entry's "obj !=
NULL" review finding was pinned against, the fix at codegen.c:3517
("the arms now test obj != NULL") already closed it before this entry was
revisited.

**The fix**, once the reachability concern was retired: generalise the
existing fault-BAIL tail (`lower_native_error_bail`, previously gated to
`cg->native_has_fallible`) to fire whenever a value-returning, non-generator
body does not end in a top-level `return`/`fail` — fallible or not. That
function already knows how each function kind leaves (main jumps to
terminate, a generator step returns DONE, a void function bare-returns, a
valued one returns its zero), so widening its GATE needed no new case. This
is a `return <ct_zero>`, the exact thing the entry's first version argued
against — sound now because the position is proven UNREACHABLE (a wildcard's
`if (1)`, an enum-total dispatch's checker-verified member coverage, or a
declined program), never a live fallback for a case that can truly run.

**`-Wno-error=return-type` is LIFTED** from `tools/codegen_parity.cflags` —
swept clean across all of `examples/` before removal, and the codegen-parity
+ `test_lang_codegen` ladder stays green with it gone. `examples/async_guard.velo`
`attempt` (the one hit `-> str`/`-> int` twins WAS-2 had left) is closed by
the same generalised tail as measured fallout, not by a targeted fix.


## #64 — park teardown: both halves shipped; the join-pin cycle CUT; the mailbox-drain leak remains

> **MOVED 2026-09-11 (backlog triage) — status text below is STALE:** the title's "mailbox-drain leak remains" is stale — the body records RESIDUE CLOSED; only a `scheduler.c` comment/code wording mismatch is left.

Found by the review of #60 slice 4c's prerequisite, while enumerating every path
that clears a registry slot (the enumeration was the point — the fix there rests
on "the terminal unregister always runs").

`velo_scheduler_io_fini` (`io.c`), `_timer_fini` (`timer.c`) and `_future_fini`
(`future.c`) each release the parked reference at teardown — **freeing the
task** — and none of them calls `velo_task_unregister`. `g_velo_task_registry[idx]`
is then left naming freed memory. That is exactly the hazard the teardown drain
at `scheduler.c` already guards against for the tasks IT frees; the three
finalizers were simply never given the same treatment.

Adjacent and already recorded under #60: a MAILBOX-parked task is on no ready
band and in none of the three finalizers, so nothing frees or unregisters it at
all and its slot leaks to process exit. The two are one question — "who clears
the slot of a task that is parked when the engine goes down" — and the recorded
answer for the mailbox half (a scheduler-side registry for mailbox parks) would
close both if the finalizers unregister as they free.

**Fix**: give each of the three the identity-guarded `velo_task_unregister` the
drain has. Cheap and local; the reason it is filed rather than done inline is
that it is a teardown-lifetime question of its own, not part of the spawn-side
hold count that surfaced it.

**ORDER IT BEFORE THE RELEASE, not after** — this reads as "append it" and that
version is broken. All three finalizers at the time ended
`velo_task_release_unwinding(t); velo_ref_dec(&t->refc);` (today the drop is
`velo_task_release`, same hazard), and the `ref_dec` may
FREE the task, so an unregister appended after it dereferences freed memory in
its own identity guard (`g_velo_task_registry[idx] == t`). The teardown drain gets
away with the natural reading only because it unregisters before
`velo_task_destroy`.

**DONE.** All three finalizers now unregister BEFORE the release, and the
ordering above was the whole trap — an appended unregister reads `task_id` out
of freed memory inside its own guard.

The identity guard is no longer hand-rolled anywhere:
`velo_task_unregister_task(task)` (task_pipeline) is the by-task form, and FIVE
sites use it — the three finalizers, the scheduler's ready-band drain, and
`velo_task_notify_owner`'s abandoned-child arm. Two of those were the existing
copies; adding three more would have made five copies of a predicate the
compiler cannot keep in step, which is the shape this codebase turns into a
named function.

Pinned by `tests/integration/test_parked_task_teardown.c`, one case per
registry. It uses NO engine and no threads: the park functions only need a
scheduler bound to the calling thread, and driving this through
`velo_engine_run` is not merely awkward but impossible — the engine deliberately
STAYS ALIVE while a timer or fd waiter pends, so the state under test is the one
an engine run will not exit in. Teeth-checked by reverting all three
finalizers: each case fails on its own assertion. The IO case is POSIX-guarded
(`velo__io_wait` is stubbed on Windows, so `_io_fini` has no waiters there).

**THE MAILBOX HALF (#64b) — the SLOT is now reclaimed; the task itself can still
leak, and that residue is stated below.**

A MAILBOX-parked task is in none of the three registries either — a bare
`VELO_TASK_BLOCK_RECEIVE` registers with nobody — and is on no ready band, so
nothing at teardown reached it. `velo_scheduler_destroy` now sweeps the registry
for any task whose HOME is the scheduler being torn down and unregisters it.

**Keyed on the HOME, not on a park state.** A bare `VELO_TASK_BLOCK` (a
then-extant macro, since removed) registered
with nobody just as a `BLOCK_RECEIVE` does, and enumerating park states is
precisely the census that has come up short repeatedly here (#66 five times,
#59 once). The rule is NOT "such a task is unreachable" — that is false, and the
park invariant in `scheduler.c` says so: a mailbox park REQUIRES an external
keeper. The weaker, true statement is what justifies the sweep: **nothing can
ever run it again**, its home scheduler being gone, so its SLOT must not outlive
that scheduler; the holder keeps the memory. A linear sweep of the registry,
affordable only because it is teardown (~79 µs upper bound, once per scheduler,
never on a dispatch path).

**HOME ALONE IS NOT ENOUGH — it aliases, and a review falsified the first cut.**
`velo_task_header_init` leaves `task_id` 0 and the home bits are stamped only
when a task is QUEUED, so a registered-but-never-queued task reads as home 0 —
indistinguishable from scheduler 0. Destroying scheduler 0 therefore unregistered
a LIVE task somebody else owned, whose eventual terminal
`velo_task_unregister` would then have handed away a stranger's recycled id.
Hence the INIT skip at the time.

**THE SKIP IS GONE — the cleaner alternative SHIPPED**: `velo_task_header_init`
now stamps `VELO_SCHEDULER_ID_NONE`, so "no home yet" is representable and an
unqueued task cannot match any real `sched_id`. The sweep asks one question
again instead of two. It also fixed the second latent bug named here (a send to
a registered-but-unqueued task resolving home 0) — such a send now routes to the
CALLER's scheduler — and a third nobody had noticed: `velo_scheduler_queue_task`
stamped the home only on `INIT`, a PROXY for "no home yet", so a task queued in
any other state was never stamped at all and worked only because the unstamped
value 0 happened to be the right scheduler.

**IT DOES NOT `velo_ref_dec`, and the asymmetry with the three finalizers is
load-bearing.** Each of those drops the reference IT TOOK at park time
(io/timer/future each `velo_ref_inc`). A bare mailbox park takes none — that is
what makes it unreachable — so there is no reference to give back, and deccing
one anyway frees a task somebody else still owns. Measured: an immediate double
free. An UNWINDING reference IS released, since a cleanup that parked on its
mailbox will never resume to release it.

**THE JOIN-PIN CYCLE IS CUT (the #60 residue this section carried).** An
owner-child parked on its own join holds a SELF-reference (its nursery pins its
owner, and the owner is itself), and for a while no teardown could free it —
"the sweep does not know where its nursery lives". That premise expired when
the nursery stack moved onto the messaging task header (`velo_task_nurseries_of`),
so the cut is now `velo_nursery_teardown_scopes`: abandon each scope's
children, fini each scope, drop each pin — called at every site that decides
nothing can ever run the task again (the three park finalizers, the ready-band
drain, and this sweep — five call sites, each individually pinned by a
one-site-neutered teeth check in `test_parked_task_teardown.c`; the sweep wraps
it in a transient reference because, unlike the finalizers, it holds no park
reference of its own). The DECISION taken: cut at teardown, not a weak
back-reference — a weak pin reintroduces the freed-owner completion bug the pin
exists for, and cannot be made safe without a registry generation counter.

**RESIDUE CLOSED (structural item B, the must-check `velo_ref_dec`).** The
paragraph below described the bare-free class as it stood; it closed when
`velo_ref_dec` stopped freeing (caller-frees, must-check return) and every
task-reference drop moved to `velo_task_release`, whose last-reference path
(`velo_task_free`) drains and destroys the mailbox ring and releases task
storage before the free. Pinned by
`test_runtime_last_release_frees_ring_and_envelopes` (LSan teeth: neutering
`velo_task_free` back to a bare free reports the ring and the envelope).
Historical text, kept for the shape of the defect:

Where `velo_task_release_unwinding` DID drop the last reference, the
`velo_ref_dec` behind it is a bare `free()`: no `velo_task_mailbox_drain` /
`_destroy`, no storage release, unlike `velo_task_destroy`. For a MAILBOX-parked
task the ring and any undelivered envelopes are guaranteed present, so what
leaks there is the ring too. The three park finalizers have the same shape, so
this is consistent rather than new — but "a plain leak" should not be read as
"the header only". What this closes is the DANGLING SLOT, turning a
use-after-free hazard into a leak.

Pinned by the PARK_MAILBOX case in
`tests/integration/test_parked_task_teardown.c`, beside the three the finalizer
half added.

**Small residue observed by the join-pin cut's review** (all pre-existing,
none from that diff): (a) the sweep's comment says the INIT-skip workaround
"is gone" but the loop condition still tests `VELO_TASK_STATUS_INIT` — the
comment argues removal is behaviour-preserving post-sentinel; reconcile code
and comment one way or the other. (b) RESOLVED (2026-08-17, the ledger-shrink slice): `test_timer_timeout`'s
152 B envelope leak was the rcv fixture calling pop_discard without
free(peek) — the canonical consumer frees; fixed and the binary now runs
in asan_runtime_tier on every ladder. (c) RESOLVED (2026-08-17): the ASan
parity gates were not green from a fresh build because the instrumented
COMPILER leaked — `@derive`-synthesized tasks unowned by the expansion pool
on the shallowly-freed merged program, and fold_const_ref orphaning a dotted
const ref's base — so `derive_name`, `dotted`, `str_enum` "declined" with
LSan's exit code. Both front-end leaks fixed; the whole examples corpus
emits leak-free on a fresh instrumented compiler, and the three lang test
binaries came off asan_runtime_tier's exclusion ledger. WHICH GATE PINS
WHICH (review-measured, one neuter at a time): the tier's three re-included
binaries pin the FOLD class; the DERIVE class is pinned only by the parity
ASan gates, which skip without a build-asan — the split is recorded in the
tier script's ledger. The test_lang_codegen exclusion's real reason was also
corrected there: its harness links emitted C without the sanitizer
(undefined __asan_* references), not slowness — making that link line carry
-fsanitize=address is the remaining step to full tier coverage.

**A larger alternative, if this class keeps recurring**: have a nursery track
`{id, task *}` PAIRS rather than bare ids. Every identity question in the file —
`velo_nursery_slot_is_our_child`, and the release that cannot currently live in
`velo_nursery_forget_child` because recovering the pointer from
`g_velo_task_registry[id]` makes the guard tautological — becomes answerable without
a registry lookup. Bigger change, and the current shape is coherent with
`velo_task_unregister`'s documented "unconditional terminal clear"; noted so the
option is not rediscovered from scratch.

**Note the interaction with that hold count.** Counting the spawn's hold means a
spawned child that opens and closes its own nursery no longer clears its slot
mid-life, so one more shape now reaches these two teardown paths. That is not a
regression — the old early clear WAS the defect, and it "mitigated" this one by
unregistering a task that was still running — but it does mean this entry is
slightly more reachable than it was.

## #69 — `apps_velo_parity_asan` FAILS where it means to SKIP (one missing property)

> **MOVED 2026-09-11 (backlog triage) — status text below is STALE:** `SKIP_RETURN_CODE 77` is present in `tests/system/CMakeLists.txt`.

`tools/parity-asan.sh` exits **77** when there are no instrumented libs, and
says why in its own comment: *"77, not 2: ctest turns this into a visible SKIP
rather than a pass."* That contract needs the consumer to opt in —
`SKIP_RETURN_CODE 77` — and only ONE of the two gates does:

```cmake
set_tests_properties(codegen_parity_asan PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 300)   # honours the contract
set_tests_properties(apps_velo_parity_asan PROPERTIES TIMEOUT 600)   # does not
```

So without `build-asan/`, `codegen_parity_asan` reports **Skipped** and
`apps_velo_parity_asan` reports **Failed** — same script, same exit code, same
cause, opposite verdicts. Measured:

```
$ VELO_ASAN_BUILD=/nonexistent-asan sh tools/parity-asan.sh apps-velo/*.velo
$ echo $?
77
```

**Fix:** add `SKIP_RETURN_CODE 77` to `apps_velo_parity_asan`.

**Why this is worth an entry rather than a silent one-line fix.** The
registration comment already *claims* the correct behaviour — "Skips visibly
(77) without build-asan, like its sibling" — so the defect is a comment that
describes an intent the code does not implement, sitting in the file that
registers the project's gates. Reading the source is what led here; running it
is what proved it. That is this repo's recorded pattern (a check that reports
without checking, `cases_registered`, `tools: three checks that reported
without checking`), and it is why the fix should land WITH a replant rather
than alone.

**The teeth.** A fix here cannot be pinned by the ordinary route — a gate whose
skip path only fires when `build-asan/` is ABSENT cannot be exercised on a box
that has one, and the ctest case cannot assert its own SKIP status. Two
options, in preference order:

1. Extend `tools/scratch_selftest.sh` (ctest case `scratch_tooling`) with a
   case that greps `tests/system/CMakeLists.txt` and asserts **every**
   `*_parity_asan` gate carries `SKIP_RETURN_CODE 77` — a structural invariant
   over the registration, which is exactly where the drift is, and which
   catches the NEXT asan gate somebody adds without the property.
2. Or a `ctest -R apps_velo_parity_asan` run under `VELO_ASAN_BUILD=/nonexistent`
   asserting `Skipped`, which tests the real path but needs the env var
   threaded through the registration.

Option 1 generalises; prefer it unless the env-var route is needed for another
reason.

**How it surfaced.** A full ladder run in a scratch copy (#scratch-root work,
0d9e314): a fresh `scratch_copy.sh` copy has no `build-asan/` — it is
gitignored, and a copied build dir is useless anyway (its paths are baked to
the original tree). So the first clean-copy ladder run in a while hit the
absent-asan path on both gates at once and the disagreement was visible side by
side. Anyone verifying in a copy will hit this; it reads as a real failure and
costs a diagnosis each time.

## #73 — refinement types, motivated by the array work (not by bit ops)

> **MOVED 2026-09-11 (backlog triage) — status text below is STALE:** closed by the tensor epic T1–T4 rather than implemented (`docs/tensor-design.md`, gitea #49); refinement types proper are gitea #44.

**Raised while scoping gitea issue #12 (the `bits` module), and deliberately
NOT attached to it.** Note the two numbering spaces: this file's `## #NN` is
its own, while the gitea tracker has its own low numbers (`#12` here is
"IO multiplexing — DONE"; `#12` there is the bit module). Cross-references say
which.

**WHY NOT #12.** The candidates in a bit API were `clz(0)`/`ctz(0)` (undefined
in the intrinsics) and the shift distance in `rotr(x, k)`. Both were closed by
making the operations TOTAL instead — 64 at zero, `k & 63` — so there is no
precondition left for a type to express. A refinement like
`k: int where 0 <= k < 64` would only let the compiler REJECT calls that work
correctly today. Totality and refinement are competing answers to the same
question, and for word-level operations totality is the cheaper one: no checker
work, no runtime check, no backend-divergence risk. The one genuinely
ill-typed thing there is `ffs`, which returns 0 for "no bit set" — that is an
OPTIONAL, not a range, and a refinement would still let the sentinel be used
as an index.

**WHERE IT WOULD PAY: gitea issue #30's array/NumPy work.** Shape agreement —
`matmul(A: array[f64, M, K], B: array[f64, K, N])` — is the canonical case:
the constraint relates two ARGUMENTS, it is statically known for the shapes
that matter, and violating it is a memory-safety bug rather than a wrong
number. Bounds-checked indexing and slice ranges are the same family. Any
design should start there, not from a scalar range.

**THREE CONSTRAINTS THAT MAKE THIS AN EPIC, all from existing invariants:**

1. **Both backends must agree.** A refinement enforced by the VM and erased
   natively is precisely the silent-divergence class this project pays most
   for. The check exists in both or in neither.
2. **No boxing.** A refined value must erase to its base type's representation
   — the refinement lives in the checker and never in a runtime tag. That is
   compatible with the language invariant, but it forbids carrying evidence at
   run time, which pushes the hard cases onto static reasoning.
3. **The error model has to say what a violation IS.** Provable at compile
   time is the easy half. For a value known only at run time there are three
   options and each costs something: reject the unprovable call (needs a real
   solver to be usable), insert a runtime check (needs a channel — a fault or
   `T!E` — which changes call signatures), or trust the annotation (unsound,
   and velo does not do unsound).

**CHEAPER THING TO TRY FIRST:** const-generic dimension parameters would give
shape agreement without a general refinement solver, and monomorphization
(#24) already clones a generic body per instantiation, so the machinery to
specialise on a compile-time value partly exists. Measure that against the
full feature before committing to a solver.

## #74 — an out-of-range shift DIVERGES: the VM faults, native prints and continues

> **✅ SHIPPED (2026-09-05).** Resolved by taking the SECOND of the two
> options below — the native side now raises before the enclosing print
> statement's side effect, so nothing reaches stdout, matching the VM and
> keeping the sharper diagnostic. The fix is general, not shift-specific:
> `lower_native_print_stmt` (`src/velo/lang/codegen.c`) wraps a print's
> render (every `fprintf`/`fwrite`, and the trailing newline) in an
> intra-statement `if (*velo__err == VELO_SUCCESS)` whenever the program
> threads a fault latch (`cg->native_has_fallible`). This gates on the
> WHOLE-PROGRAM latch flag, not a syntactic per-arg shape, precisely so a
> fallible CALL argument (a user task, a `@native` like `bits.ushr`, a
> runtime `@extern`) short-circuits too — a per-arg `node_has_fallible`
> narrowing left this `ushr` case still diverging because a call is not a
> fault-node KIND. Same root cause as the plain `print(xs[i])` subscript
> divergence (an E-track filler fixed in the same commit). Pinned by
> codegen-parity cases `native_print_faulting_call_arg_writes_nothing`
> (this shift/call class), `native_print_faulting_arg_writes_nothing`,
> `native_print_faulting_middle_arg_writes_nothing`, and
> `native_print_faulting_arg_in_domain_writes_nothing` (the async block
> context) — each compiles and RUNS the emitted C and diffs stdout+rc
> against the VM, and each fails (writing the bogus default before `E`)
> with the fix reverted. The census that scoped the fix found print the
> UNIQUE affected statement: assignment RHS, `return`, `if` conditions,
> call arguments, and container mutations (`append`/dict store/index
> write) with a faulting sub-expression already short-circuit correctly.

**MEASURED 2026-08-16**, found by a review of the `bit_length` change (gitea
issue #12's follow-up), and PRE-EXISTING — nothing in that change caused or
touched it.

```
from bits import ushr
task main() -> int:
    """d"""
    print(ushr(0 - 1, 64))   # 64 is past ushr's documented 0..63
    print(999)
    return 0
```

`tools/parity.sh` reports `DIVERGE native='0'(rc=1) vm=''(rc=1)`. Both FAIL, so
the exit status agrees — but the OBSERVABLE BEHAVIOUR does not: the VM raises
`shift amount out of range [0, 63]` *before* the print, so nothing reaches
stdout, while the native program prints `0` and only then stops. A program
whose output is consumed by something else sees a different stream on each
backend.

**Why it matters more than the shift itself.** The interesting half is not that
an out-of-range shift is refused — it should be — but that the two backends
refuse it at DIFFERENT POINTS relative to the program's side effects. That is
the divergence class this project treats as its costliest, and the equal exit
status is exactly what makes it easy to miss: a gate that compares only rc
sees two failures and calls it agreement.

**Reachability.** Not reachable from the stdlib today: `bits.bit_length`'s
documented domain starts at a span of 2 (a span of 1 would make the shift 64),
and `secrets.randbelow` guards with `ule(n, 1)` before it can get there
(`secrets.velo:44`). So this is a latent trap for a caller writing the mask
formula by hand, not a live bug — which is why it is filed rather than fixed
inside an unrelated slice.

**What to decide, since both behaviours are defensible.** Either the shift
becomes TOTAL (mask the distance, as the rotates do — then `ushr(x, 64)` is 0
and both backends agree trivially), or it stays an error and the NATIVE side
must raise before evaluating the enclosing statement's side effects. The first
is cheaper and matches what `velo_bit_rotl64` already does for rotates; the
second keeps the sharper diagnostic. Note the choice is observable in a
program's output either way, so it wants a parity case pinning the ORDER, not
just the result.

## #75 — the dunder table names three methods that do not exist, so a rule silently misses

> **✅ SHIPPED (2026-08-18, the naming freeze's N3b).** The table now
> carries exactly the live dispatch set (three phantoms out,
> `__getitem__`/`__contains__` in), pinned per DIRECTION —
> `dunder_contains_no_set_priority` + `dunder_getitem_no_set_priority`
> (a live name refuses) and `ordinary_method_named_like_phantom_dunder`
> (a phantom-lookalike is ordinary) — rather than the per-name pin this
> entry asked for; the membership rule's comment now names the
> authorities (build_dunder_call, arith_dunder_of, the rewrites, the
> three VM hooks).

**MEASURED 2026-08-16**, found by a review of the `__truediv__` slice (gitea
issue #5), PRE-EXISTING and untouched by it.

`method_is_dunder` (`src/velo/lang/typecheck.c`) holds the list of methods that
run "as part of whatever task rendered or compared the value" and therefore may
not call `set_priority()` — a task has no band to set when its body is running
inside someone else's task. Three of its entries name nothing:

```c
"__str__", "__eq__",  "__hash__", "__iter__", "__len__",
"__get__", "__set__", "__in__",   "__lt__",   "__le__",     /* <- these three */
"__add__", "__sub__", "__mul__",  "__truediv__", NULL,
```

The real names are `__getitem__` and `__contains__`; `__get__`/`__set__`/
`__in__` match no method velo defines. The comparison is an exact-length
`memcmp`, so they can never match, and the rule quietly does not apply to the
two real dunders they were meant to cover.

**Reproduced**, both from a program that compiles today:

```python
def __getitem__(self, i: int) -> int:
    set_priority(TaskPriority.LOW)   # ACCEPTED — prints 7 and runs
    return self.v
```
against the same body in `__add__`:
```
velo: error: set_priority() cannot be called in a '__add__' dunder: it runs as
part of whatever task rendered or compared the value
```

**Why it is worth more than its size.** A table that LOOKS exhaustive and is not
is the failure shape this project keeps paying for: nothing is wrong at the
call sites, the list simply under-covers, and every reader assumes the opposite.
The same table is the one place a future dunder gets added, so the gap widens
by default.

**The fix and its cost.** Replace the three names with `__getitem__` and
`__contains__` (and check whether `__set__` was meant to be a setter dunder
that does not exist yet — if so, drop it rather than leave a placeholder). It is
a BEHAVIOUR CHANGE: a program that today calls `set_priority()` inside
`__getitem__` stops compiling. That is the intended correction, but it wants a
test per name, and the pin should assert the refusal for EVERY entry in the
table rather than a sample — the whole defect is that a sample looked fine.

## gitea #31 — the 8-band priority model (the BIT half shipped; the SEMANTICS half is this entry)

> Naming-freeze residue (2026-08-18, docs/lang/naming.md R7): if a band
> GETTER is ever wanted, its name is frozen as bare `priority()`.

**SHIPPED (2026-08-17), with one better-than-sketched decision (the user's):
the band bits are SIGNED, NORMAL = 0 in the middle** — a zeroed header
defaults to NORMAL by REPRESENTATION (the old "0 = highest band" hazard and
its init line are gone), negative is more urgent, positive more deferrable.
The ladder: CRITICAL -4 (reserved by convention; permission gate awaits the
security model), URGENT -3, HIGH -2, UTILITY -1, NORMAL 0, LOW +1,
BACKGROUND +2, DEFERRED +3 (conditions-gated: velo_priority_set_deferred_
enabled — closed means invisible to dispatch/idle/steal through the ONE
velo_priority_band_runnable predicate; reopening broadcasts the work cond;
a single-core engine with only gated work exits cleanly). The stdlib
TaskPriority carries the same signed values explicitly. TWO signed-band
sentinel bugs were caught by the suites during the sweep: meta.c's
`band = -1` not-found sentinel became UTILITY (every above-NORMAL
@priority silently rejected) and the VM's `spawn_band >= 0` guard dropped
above-NORMAL spawn overrides (a measured VM/native ORDER divergence) —
both now use VELO_LANG_META_PRIORITY_NONE. Pinned by
test_deferred_gate_blocks_and_releases (dispatch/idle/steal x closed/open)
and native_priority_eight_bands_order (the ladder's stdout order, spawn
order reversed). The original sketch follows.

The third priority bit landed with the header bit renegotiation (owner_gen
slice): `priority:3`, header still 64 bytes, clamp defensive until the bands
exist. What remains is the MODEL — user-specified sketch, refine against
existing systems (Linux nice/RT classes, Erlang process priorities, GCD QoS
tiers are the obvious comparisons; GCD's QoS ladder is the closest fit):
  - LOWEST: a conditions-gated band — may not advance AT ALL while external
    conditions are unfavorable (the driving example: electricity price).
    Needs a runtime enable/disable gate on the band, not just ordering;
    naming TBD (candidates in GCD spirit: DEFERRED / OPPORTUNISTIC /
    WHENEVER).
  - BACKGROUND: runs mostly on idle — strict priority already gives "only
    when every higher band is empty", so this may be pure ordering.
  - ... the existing bands between ...
  - second-highest: above HIGH, the user's most-important tier (GCD:
    USER_INITIATED-like).
  - CRITICAL (highest): engine/core system-repair work (resource exhaustion,
    structure scaling); to be permission-gated to engine/core code once the
    security model exists — until then, document the intent.
Work items: the band enum + VELO_CONFIG_PRIORITY_BANDS raise, ready_bands
sizing, the conditions gate mechanism for the lowest band, @priority[BAND]
name surface in the lang, ps/proc rendering, and the strict-priority
work-stealing interaction (stealing takes the lowest-priority task — a
conditions-gated band must not be stolen into execution).

## gitea #45 item 6 — arena OOM in emitted code (RESOLVED: a positioned, fatal fault)

**SHIPPED.** The generated-code runtime headers never NULL-checked
`velo_arena_alloc`, so an arena that could not grow was a write through NULL —
a **SIGSEGV**, measured at HEAD on a fallible and an infallible allocating
program alike, at 64 MB / 128 MB / 256 MB `ulimit -v` (rc 139 every time).

The issue offered two options — thread a fallible latch through the copy
helpers, or state that arena OOM is fatal by design. **The decision is the
second, upgraded**: OOM is fatal to the task, is not an error VALUE, no
signature grows a `! E`, and no program can catch it — but it is reported as a
**positioned, clean fault**, `velo: <path>:<line>:<col>: runtime error` with a
non-zero exit and no signal, riding the fault seam #49 T2b shipped.

The mechanism is one checked wrapper, `velo_cgalloc` (cgobj.h), plus the
thread-local latch binding `velo_cgerr_bind` (cgrt.h) that lets a helper with
no `velo_error_code_t *` parameter reach the running task's latch without
changing ~30 helper signatures. The emitter binds it at every task run_fn
entry, beside `velo_cgsite_reset()` and for the same reason: the slot is
per-THREAD, so an inherited binding would latch into a dead task's status word.

Named, measured residue, all of it strictly better than the crash it replaces:

- **An INFALLIBLE task has no latch to bind**, so its OOM has no fault edge to
  ride and no fault-site table in its unit. It reports the position-less
  `velo: runtime error` and exits 1 from the wrapper. Measured 19 of 163
  `examples/*.velo` are in this class (they allocate and carry no other
  fallible operation). Closing it means making every allocating construct
  fallible — i.e. essentially every program — which buys a position at the
  cost of a per-statement fault edge everywhere; deliberately not taken.
- **The OOM values are shared empties** (`velo_cg_oom_str` / `_list` / `_dict` /
  `_dict_ii`), returned so a failed allocation never propagates a NULL into the
  next helper in the same statement. The three mutating helpers refuse that
  exact pointer, because a later, smaller allocation in the same statement can
  still succeed and would otherwise hang arena storage off a program-lifetime
  object that another task's `velo_arena_fini` then frees.
- **The VM was already correct** and is unchanged: same code
  (`VELO_ERROR_OUT_OF_MEMORY`), same statement position — verified by running
  both backends on the same program under the same cap and comparing the
  reported `line:col`.

## #77 — CLOSED: a cross-enum literal in an or-pattern emits an invalid C
## comparison — and the VM's own "fold" was ALSO wrong

Found by the L4 enum-totality review, PRE-EXISTING (reachable through the
ordinary wildcard-totality path too — a trailing `case _:` changes nothing,
and reachable through a BARE literal pattern, no `|` needed at all).
`case Color.RED | Size.SMALL:` over a `Color` subject is ACCEPTED by
`check_pattern`'s PAT_OR/PAT_LITERAL handling, whose comment says the
compiler folds a never-matching alternative so no comparison is emitted —
but the emitter did not fold the cross-ENUM shape: it emitted a direct
`velo__match0 == velo_user_Size___S___SMALL` against an
`enum velo_user_Color` operand, which GCC rejects under
`-Werror=enum-compare` (exit: GENERATED C DID NOT COMPILE).

**The census turned up a second, worse bug the original filing assumed away:
the VM was NOT unaffected.** `compiler.c`'s fold (`pattern_class` /
`pattern_never_matches`) is the ONE place "the compiler folds it" actually
happens — the native side had no analogous mechanism at all; a cross-KIND
literal (`case 5:` on a str subject) merely happens to be gate-declined for
native because its ctype bucket (CT_INT vs CT_STRING) already differs, not
because anything folds it. But `pattern_class` grouped int/float/bool/enum/
char into ONE `PC_NUMBER` bucket with no regard for WHICH enum, so a
cross-enum pair (or an enum-vs-plain-number pair, `case 0:` on an enum
subject) was never folded and instead compiled to a bare `EQ_INT` — silently
MATCHING whenever the two ordinals happened to coincide. Measured before the
fix: `case Size.SMALL:` (ordinal 0) against `Color.RED` (ordinal 0) matched
in the VM, printing the dead arm's body instead of falling through. This is
the exact class `typecheck.c`'s `eq_comparable` already document-and-guards
for the ordinary `==` operator ("an enum compares ONLY to the SAME enum —
never to a different enum, and never to a plain number... `Color.RED ==
Size.BIG` is true because both are member 0") — patterns just never inherited
that rule.

**The fix, in both backends, keys on the PROPERTY (does this literal's
declared enum match the subject's?), never the coarse KIND bucket:**

- `compiler.c` (VM): `pattern_never_matches` now special-cases `PC_NUMBER` —
  when either the subject or the literal is (via `pattern_enum_decl`, reading
  the resolved type's `sdecl`) statically an enum, the pair only compiles to
  a comparison when BOTH name the SAME enum decl; otherwise it folds to the
  existing unconditional-skip path, exactly as a cross-kind pair does. This
  is a genuine VM behavior fix, not just a native one.
- `codegen.c`: a new `native_pattern_lit_dead` predicate compares
  `nominal_decl(pat->rtype)` (the SUBJECT's — or, for a sequence, the
  ELEMENT's/POSITION's — enum, recorded on the pattern node by the checker)
  against `nominal_decl(pat->a->rtype)` (the literal's own). Three call
  sites, all three found necessary only after an independent review of the
  first pass caught the two this entry originally missed:
  - `lower_int_pattern_cond` (shared by the sync AND async match emitters)
    folds a dead PAT_LITERAL to the constant `0` and drops a dead PAT_OR
    alternative from the `||` chain entirely (contributing nothing, not even
    a joint) — an ARM whose alternatives are ALL dead folds the whole
    condition to `0` too (the never-taken-arm shape), mirroring the VM's own
    PAT_OR loop leaving its `matched_chain` unpatched when every alt is dead.
  - `lower_seq_elem_literal_cmp` (a LIST element against its `int64_t` slot,
    shared by the sync and async list-arm emitters) folds a dead element to
    `0` inside its `&&`-chained condition. **This site COMPILES either way**
    (the slot is a plain int, so no `enum`-vs-`enum` C clash can arise) — the
    first pass's census wrongly assumed that made it safe. Left unfixed it
    is not a compile failure but a silent cross-backend DIVERGENCE: the VM
    (fixed) folds every literal-pattern position uniformly, including a
    sequence element, so native's un-folded raw-ordinal compare disagreed
    with it — measured, `match xs: case [Size.SMALL]:` over `xs =
    [Color.RED]` (ordinals both 0) answered `native='1' vm='0'`
    (`tools/parity.sh` exit 5, DIVERGE) before this site was fixed.
  - `lower_tuple_match_arm`'s inline literal test (heterogeneous TUPLE
    positions, sync only — native's async match gate excludes `CT_TUPLE`
    outright) folds a dead position the same way. **This site is the OTHER
    class the first pass missed**: a tuple position keeps its OWN real C
    type (`velo__match<seq>.velo__p<k>` is declared `enum <Name>`, unlike a
    list's shared int64 slot), so it hits the identical
    `-Werror=enum-compare` compile failure a plain enum subject does —
    `tools/parity.sh` exit 4 before the fix.
  The gate (`native_enum_pattern_ok` / `native_list_pattern_ok`, the latter
  shared by list AND tuple subjects) is UNCHANGED and deliberately still
  admits a cross-enum alternative/position — declining the whole match here
  (the precedent `native_stmt_ok`'s CT_STRUCT arm sets two cases up) would
  have been safe but would break the required shape: a live alternative,
  position, or wildcard beside a dead one must still lower and match
  natively, not box the entire statement.
- Census of neighboring literal-vs-slot comparisons, corrected after the
  review: a LIST element's slot IS a plain `int64_t` (no `enum`-vs-`enum` C
  type ever appears there, confirmed above), but a heterogeneous TUPLE
  position is NOT — it keeps its own per-position C type and needed the
  identical fold a plain enum subject does. Dict keys/values ARE genuinely
  out of scope: `native_dict_pattern_ok` requires a value literal's ctype to
  be `CT_INT` (never `CT_ENUM`), and the checker independently keeps a
  mapping pattern's key type consistent with the dict's own — so no
  cross-enum dict shape reaches native at all, gate-declined on an axis this
  entry's fix does not need to touch. **RESIDUE CLOSED (2026-09-04, the
  #77-RESIDUE slice):** a struct-field literal sub-pattern for an ENUM-typed
  field was separately declined (`native_any_pattern_ok` admitted only
  `CT_INT` literal fields — an over-decline, not a divergence, since the
  checker's `check_pattern` PAT_STRUCT arm already recurses into
  `check_pattern` per field exactly like a sequence element does, so the VM's
  generic `pattern_never_matches` recursion (`compile_pattern_test`'s
  PAT_STRUCT arm) was ALREADY correct at this position — no VM bug existed
  here, unlike the bare/or-pattern/list/tuple positions above). Widened the
  gate to admit a `CT_ENUM` field literal alongside `CT_INT`, and applied the
  identical `native_pattern_lit_dead` fold at BOTH struct-pattern emitters —
  `lower_any_match_arm` (a sum/`any` subject, reading the field through the
  tagged `velo__obj` cast) and `lower_struct_match_arm` (a CONCRETE-STRUCT
  subject, XG1, reading the field directly) — each of which keeps the field's
  own real `enum <Name>` C type in its `&&`-chained test, hitting the
  identical `-Werror=enum-compare` hazard the tuple position does. Pinned by
  `enum_match_cross_enum_struct_field` and `enum_match_cross_enum_sum_field`
  (`tests/lang_cases/codegen.velo` + `test_lang_codegen.c`, via
  `assert_codegen`), each with a live same-enum field arm beside a dead
  cross-enum field arm whose ordinal coincides with the live arm's OTHER
  member on purpose. Teeth
  (`tools/teeth_run.sh -t test_lang_codegen -r './build/tests/unit/test_lang_codegen'
  src/velo/lang/codegen_gate.c src/velo/lang/codegen.c`): reverting both
  files fails exactly these 2 new cases with "the C backend cannot natively
  compile this program" (the gate decline), 862 other cases unaffected.
  `eq_comparable`'s wider `==`-operator rule was not touched —
  patterns still legally permit a cross-kind literal that plain `==` would
  reject; only the ENUM-identity narrowing inside its own PC_NUMBER class was
  missing, and it is now applied at every position a literal pattern can
  occupy: bare, or-pattern alternative, list element, and tuple position.

No soundness impact on `enum_match_is_total` — its coverage counting is
decl-pointer-identity based and correctly ignores the bogus alternative, so a
match with a dead cross-enum alternative beside its live members is still
correctly TOTAL with no `case _:` needed, and the emitted C still compiles
clean under `-Werror=return-type` (pinned).

Pins (`tests/lang_cases/codegen.velo` + `test_lang_codegen.c`, via
`assert_codegen`): `enum_match_cross_enum_or_pattern` (a mixed or-pattern
whose dead `Size.MEDIUM` alternative shares `Color.GREEN`'s ordinal on
purpose — the case a raw-ordinal fold would have wrongly matched either way,
compiled or not; the live `Color.RED` alternative and the wildcard both still
work), `enum_match_cross_enum_all_dead` (every alternative of the arm is
cross-enum — the never-taken-arm shape, over all three `Color` members, each
of which numerically coincides with a different dead `Size` member),
`enum_match_cross_enum_total` (the L4 interaction: a TOTAL enum match, no
`case _:`, one arm's live member riding beside a dead cross-enum
alternative), `enum_match_cross_enum_tuple_position` (a `Tuple[Color, int]`
subject, `case [Size.SMALL, _]:`, ordinal-coincident on purpose — the compile
failure class), `enum_match_cross_enum_list_element` (a `List[Color]`
subject, `case [Size.SMALL]:` against `[Color.RED]`, ordinal-coincident on
purpose — the divergence class, since this shape compiles either way).

Teeth (`tools/teeth_run.sh -t test_lang_codegen -a native_pattern_lit_dead`):
reverting BOTH `src/velo/lang/codegen.c` and `src/velo/lang/compiler.c`
fails exactly the 5 codegen.c-dependent new cases (the four compile-failure
ones plus the list-element case, which — with the VM's own fold ALSO
reverted — happens to still agree with native's un-folded answer and pass,
the exact "both backends consistently wrong" shape this entry's second pass
exists to close) with "generated C failed to compile", 857 other cases
unaffected. Reverting `codegen.c` ALONE (the VM's fold left standing)
isolates the divergence this review actually flagged:
`enum_match_cross_enum_list_element` then fails as a genuine VALUE mismatch
("Expected 'I 0' Was 'I 1'"), not a compile error, alongside the four
compile failures — 5 failures total, teeth confirmed for both defect
classes.


## #79 — parallel for: spawn a child per iteration; the compiler rejects shared mutation

> **MOVED 2026-09-11 (backlog triage) — status text below is STALE:** epic CLOSED (`67ed0703`, gitea #79, `docs/parallel-for.md`).

Filed 2026-09-04 at the maintainer's direction, with the design DIRECTION
ruled at filing time (maintainer's own words carried into the diagnostic):
**"in a parallel for you can only mutate what you create inside the
loop."** The simple approach, deliberately: one spawned child per
iteration, and if anything mutable would need a lock, the compiler REJECTS
the program with that message — no locks exist in this language and none
are added; everything a lock would protect is refused instead.

Why this is velo-shaped rather than a bolt-on (the coherence argument, so
the eventual design round starts from it rather than re-deriving):

- **Spawn-per-iteration is the nursery/Domain machinery verbatim.** A
  parallel for is a scope that spawns N children and JOINS at its end —
  `velo_nursery_spawn`/`_drain` plus the escape-join rule (every exit edge
  joins) already define the lifecycle, including early exits and
  cancellation. The loop body lowers as a task body; the loop is the
  owner.
- **The mutation rule is a CHECKER rule keyed on DECLARATION SCOPE**: a
  name declared inside the loop body is the iteration's own (each child
  has its own copy by construction — spawn's share-nothing crossing);
  a name captured from outside is READ-ONLY inside the body, and any
  mutation of it (assignment, mut-method call, element/field store) is a
  compile error carrying the ruled message. This extends the shipped
  loop-var-immutability rule and the existing mut tracking — static
  where possible, per the #44 precedent, and there is no dynamic arm at
  all: no lock, no fault, just rejection.
- **Captured values follow the EXISTING spawn crossing rules** (deep-copy
  / option-B region ownership; str shares immutably). Arrays/Tensors are
  refused at every crossing today (array_fence), so a parallel for
  capturing one is refused by machinery that already exists — consistent
  with the rule, and the door that opens if/when the tensor crossing
  story grows (T6-5-adjacent) rather than a special case here.
- **Reductions are rejected by the rule** (`acc += x` mutates outer
  state): v1's honest answer is combine-via-channel or a post-loop pass
  over per-iteration results; a dedicated reduction clause is a possible
  follow-on DEC, not v1.
- **Scheduling comes free**: children land on the ready bands and
  work-stealing spreads them across schedulers; backlog #78 (topology)
  is the sibling item about how well that spreading uses the cores.

Needs its own census+DEC design round before any code (a Fable round per
the cadence policy): the SYNTAX (naming freeze — `par for`? `parallel
for`? a spawn-flavored spelling? every option censused against the
parser like #63's round did), the loop-var/iterable semantics (the
iterable is evaluated ONCE in the owner; the loop var is each child's
own), what `break`/`continue`/`return` mean inside a parallel body
(probably all refused v1 — a child cannot break its siblings; cancel-
the-Domain is the existing spelling for that), the interplay with named
loops (#63) and coop, and both backends' lowering (the VM's spawn path +
the native Domain emission are the templates).

## #80 — the security framework's first step: --file-root=PATH, then ls/cd/pwd

> **MOVED 2026-09-11 (backlog triage) — status text below is STALE:** SHIPPED through slice 80-4 (`docs/file-root.md`, `modules/{ls,cd,pwd}`).

Filed 2026-09-04 at the maintainer's direction, as the SIMPLEST concrete
step toward #18's capability vision (which stays the destination; this is
one enforceable slice of it, not a substitute): "we restrict access to the
file system, or at least provide an option to do it — --file-root=PATH and
that is the only location visible inside Velo." Once it exists, every file
operation (`open` and friends) FOLLOWS the policy; after that, `ls`, `cd`
and `pwd` join the shell (velo-written, the modules/ pattern), presenting
the sandboxed view.

Design-round questions (a Fable census+DEC round precedes any code — this
is SECURITY-SENSITIVE and the enforcement mechanism is the whole item):

- **THE ENFORCEMENT MECHANISM IS THE MEAT, not the flag.** A naive
  string-prefix check is bypassed by `..` traversal and symlinks escaping
  the root. The round censuses: Linux's openat2(RESOLVE_BENEATH) — the
  kernel-enforced modern answer (no TOCTOU, symlinks contained) — vs
  realpath-then-prefix (portable, but TOCTOU-shaped and symlink-fragile;
  if it ships anywhere it ships with the caveat DOCUMENTED). The Windows
  arm (file.c's CRT path) needs its own answer. Escape attempts become
  PINNED security tests with teeth: .., symlink-out, absolute path, a
  symlink swapped between check and open if the mechanism is racy.
- **ONE CHOKEPOINT**: src/velo/core/file.c is where both platform arms
  live and where the lang file builtins land — census that EVERY file
  operation (open/read/readline/write/close, the with-file desugar, any
  stdlib path/datetime file touch) routes through it, so the policy is
  one seam, both backends free. CLI plumbing per the layering rules: the
  EXECUTABLE parses --file-root (cli_options.spec row) and configures the
  core via a seam (velo_file_set_root — the velo_log_set_destination
  precedent); the engine owns no policy.
- **AF_UNIX SOCKET PATHS are filesystem paths** (connect(path)/
  listen(path)) — does file-root cover them? A DEC: covering them is the
  consistent reading of "the only location visible"; excluding them is a
  documented hole.
- **GENERATED NATIVE PROGRAMS**: an emitted program links the same core
  file layer but parses no velo CLI — how does the policy reach it (its
  own flag? an env var? compiled-in when emitted under a rooted velo?).
  A DEC with the honest options.
- **DEFAULT: unrestricted** (backward compatible); --file-root opts in.
  Relative-path semantics under the root, and what open("/abs") means
  (rebased? refused?) — DEC.
- **ls/cd/pwd AFTERWARD** (the maintainer's sequencing): ls needs a
  directory-enumeration surface that does not exist yet (a readdir
  binding — core reader + @native row, the uptime_ns precedent, and it
  must follow the file-root policy from birth); cd/pwd need a CWD MODEL
  DEC (process cwd vs a shell-session-local cwd; under --file-root, pwd
  presents the path relative to the root, chroot-style). All three are
  modules/ commands on the echo/ps/date pattern once the surface exists.

#18 remains the vision (unforgeable caps, authority along the supervision
tree); this item deliberately ships an ambient, process-wide restriction
first because it is simple, useful alone, and the enforcement chokepoint
it builds (the file layer's policy seam) is exactly where #18's file
capability would later attach.

## An out-of-range index into a `List[Tuple[…]]` SEGFAULTS natively where the VM faults cleanly — PRE-EXISTING, found reviewing LG-S2 — QUEUED after GI residue (2026-09-07)

> **MOVED 2026-09-11 (backlog triage) — status text below is STALE:** FIXED by `bccd4cbf` (`lower_tuple_slot_read_guarded`).

**Found by the LG-S2 review (2026-09-07)**, reproduced and confirmed
PRE-EXISTING — MEASURED identical on `1dea6b49` (the commit before LG-S2) and
on LG-S2's own HEAD, so nothing in that slice caused or touched it:

```
task main() -> int:
    """d"""
    xs: List[Tuple[int, str]] = [(1, "a")]
    print("before")
    t: Tuple[int, str] = xs[5]
    print("after")
    return 0
```

`tools/parity.sh` reports `DIVERGE native=''(rc=139) vm='before'(rc=1)` — the
VM raises "index out of range" cleanly after printing "before"; the native
binary segfaults before printing anything (the crash happens mid-statement,
before the buffered "before" is even flushed).

**Root cause.** A heterogeneous-tuple element rides the container slot as an
arena-minted cell (the same precedent LG-S2 followed for a sum/protocol
element): `lower_slot_read_open`'s `CT_TUPLE` arm derefs the slot
unconditionally — `(*(name *)velo_cglist_i64_get(xs, i, velo__err))` — with
no check of `*velo__err` between the bounds-checked `get` (which returns 0
and LATCHES the error on an out-of-range index, per `cgobj.h`'s
`velo_cglist_i64_get`) and the deref. `0` cast to the tuple's pointer type is
a NULL dereference. This is the SAME 0-slot hazard DEC-LG-7 named and fixed
for the cgproto cell (`velo_cgproto_slot_get` guards a 0 slot as the None
pair rather than dereferencing it) — the tuple arm never got the equivalent
guard, because a tuple has no "None" value to read the 0 back as, so the
right fix for THIS arm is not "read back a sentinel" but "check `*velo__err`
before the deref and skip it", mirroring the fault-bail pattern
`lower_native_error_bail` already applies at statement boundaries.

**Why it wasn't caught before.** `tools/parity.sh` classifies a segfault as a
DIVERGE, and `nb4_double_eval` (the lowering-gaps census's own control,
`docs/lowering-gaps-design.md` §2.1) specifically probes a side-effecting
tuple index and calls it "parity ok... because that path hoists" — but the
hoisting only covers a NON-constant, side-effecting index re-evaluation
concern, not an out-of-range one. Nothing in the existing corpus indexes a
`List[Tuple[…]]` out of range.

**What to decide.** The fix is narrow (one `if (*velo__err == VELO_SUCCESS)`
guard around the CT_TUPLE deref in `lower_slot_read_open`/`_close`, or
equivalently around each of its three call sites — the index read,
`lower_list_elem_read`'s tuple arm, and `cg_slot_expr`'s tuple arm all share
the same unconditional-deref shape and want the same audit), but it touches
`codegen.c`'s slot-contract helpers LG-S2 also touched, so it should land as
its own reviewed slice rather than folded into an unrelated one. Pin: the
program above, `tools/parity.sh` exit 5 (DIVERGE) today, must become a clean
fault on both backends (`rc != 0`, identical stdout) once fixed — and
`tools/parity-asan.sh` on the same program, since a NULL deref through ASan
reports cleanly but the underlying defect is the same class #60 slice 3
shipped twice.

## `List[<sum>]` as a field of a struct that is ITSELF a member of that sum SEGFAULTS natively — SHIPPED as gitea #69 (JL-S1..S5, 2026-09-11; docs/json-lowering-design.md)

Found by macro-S1 (the `ast` module). The self-recursive extension of the
lowering-gaps epic: LG-S5 pinned a `List[Shape]` STRUCT FIELD lowering when the
struct is NOT part of the sum (the `Bag`/`Shape` shape). But when the struct is
itself a MEMBER of the sum whose list it holds, native emission SEGFAULTS.
MEASURED (macro-S1's probe): `type Expr = … | Call | …` with
`struct Call: args: List[Expr]` (Call being an Expr variant) emits C that
crashes; a wrapper `struct W: items: List[Expr]` where `W` is NOT an Expr
variant lowers fine (exactly LG-S5's pinned shape). So the gap is narrow and
specific: **a `List[<sum>]` field inside a struct that participates in that same
sum's recursion** — the cell/deep-copy machinery doesn't handle the cyclic type
reference. User ACCEPTED the workaround for now (2026-09-07): the macro `ast`
module uses hand-rolled `ExprNil`/`ExprCons` cons-lists for AST children instead
of `List[Expr]`; fixing this gap would later enable an optional `List[Expr]`-shaped
convenience on the `ast` types. Pin: the `Call.args: List[Expr]` shape must lower
and run VM==native (parity ok), plus `tools/parity-asan.sh` (a NULL/dangling
cell through the recursive cell chain is the #60-slice-3 class). Likely touches
the same slot-contract helpers LG-S2/S5/S6 did; land as its own reviewed slice.

**CLOSED (gitea #69 JL-S1/JL-S3/JL-S4, `docs/json-lowering-design.md`):** the
lowering gap itself is fixed (JL-S1 cycle-guards the boundary-copyability walk
so `Call.args: List[Expr]` is a named decline rather than a segfault; JL-S3
map-threads the cgproto copy so the same shape actually LOWERS, VM==native,
under `tools/parity.sh`/`tools/parity-asan.sh`) and the workaround this entry
accepted is REMOVED, not merely superseded: JL-S4 un-cons-listed the `ast`
module outright (`ExprList`/`ExprNil`/`ExprCons`, `StmtList`/`StmtNil`/
`StmtCons`, `ParamList`/`ParamNil`/`ParamCons`, `FieldList`/`FieldNil`/
`FieldCons`, `DeclList`/`DeclNil`/`DeclCons` — fifteen names, all gone, no
alias) in favor of the direct `List[Expr]`/`List[Stmt]`/`List[Param]`/
`List[Field]`/`List[TaskDecl]` this note anticipated. The design doc itself
is still JL-S5's to flip to SHIPPED (DEC-JL-8).
