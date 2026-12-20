<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# A memory budget on a Domain, and size literals (gitea #22)

## Current state (RULED, 2026-11-27)

Phase 1 of #22 (census and design) is done. DEC-MEM-1..14 are ruled (section
7): all (a) as recommended, with DEC-MEM-1 and DEC-MEM-10 superseded by the
user's no-refactor ruling below. Phase 2: S1 (size literals) and S3 (the
budget, both backends) and S4 (the getter, section 4.9) are done.

**As S3 built it** (where it differs from section 4.3):
- `memory=` takes a LITERAL (a size, or 0), checked like `isolate=` and
  copied onto the WITH node's `ival`; it rides in the node's `items[0]`, so
  no new AST kind. A computed budget, and its run-time range fault, is a
  follow-up.
- The owner's previous budget is saved in the NURSERY (`budget_saved`), not
  a backend scope slot: `velo_nursery_fini` restores it on every edge, so
  neither backend has an edge to miss.
- A nursery captures the owner's budget at init; a child takes its
  nursery's (a sync-call callee its caller's). The per-task table holds
  `budget` (never copied at spawn) beside the slot for #1537's session
  pointer (copied): `stdio_table_t` in `core/task_stdio.c`.

**The ruled scope (user, 2026-11-27, not a DEC):** "it should be
efficient. let's only count arena. shared dicts and channels are out if
not efficient", and "if it cannot be done, we drop it". So the budget
counts only at arena chunk events: a chunk made, refitted, moved or freed.
Nothing is added to a bump, an element store or a scalar operation, and
nothing is counted per allocation.

**DEC-MEM-1 RULED (user, 2026-11-27): go, with NO VM refactor.**
- **Native** counts all its arenas at the chunk events, at zero cost.
  Every native value is a bump in an arena (section 2.1).
- **The VM** counts only what it already keeps in arena chunks: dicts,
  sets, list cells and structs, at the same zero-cost chunk point. VM
  strings, lists and tuples (a tuple is a VM list), tensors and generator
  records are separate mallocs and are NOT counted (2.2). The VM's limit is
  therefore looser: a string-heavy program may never trip it.
- **Both backends enforce a budget, APPROXIMATE PER BACKEND.** Not every
  byte is measured. Excluded on both: scheduler data structures, channels,
  shared collections, `@extern` C memory and task structs; on the VM also
  its malloc'd values.
- **The backends do not fail at the same point.** This is an explicit,
  user-ruled exception to the "both backends agree" invariant, limited to
  WHERE the limit trips. The language, the checker and the fault shape are
  identical (section 6.1 proposes the invariant's text).

**The design, as ruled:** `with Domain(50ms, memory=1MB) as d:`
- A size literal is an int of bytes.
- The budget covers the owner's body while the block is open, and every
  task spawned into the block.
- It counts the live chunk bytes of counted arenas.
- Each chunk carries the budget it was charged to and is credited back to
  that same budget when freed. A refcount keeps the budget record alive.
- A task that spends the budget faults with its own error code.
- Nested budgets each count. A session carries no budget.

**Slices:** S1 size literals; S3 the budget; S4 the getter, docs and pins
(S2, the VM refactor, is dropped by the ruling).

**The thread budget (gitea #2142).** Compile-time evaluation reuses this
record: `velo_lang_macro_run` installs one as the thread's budget
(`velo_memory_budget_thread_swap`), which `velo_task_memory_budget_running`
answers first, so the counted arenas charge it as they charge a Domain's.
While one is installed the VM's malloc'd rows of section 2.2 are charged
too, per allocation, through the `velo_memory_budget_malloc` family; with
none installed (every run but a macro's) that family is malloc and free
behind one branch, so the ruled zero-cost shape of a Domain budget is
unchanged. docs/macros-design.md DEC-MACRO-7 point 1 has the rest.

**Coordination with #1537's sessions** (`docs/os-api-design.md` 7.1): the
session pointer goes beside `budget` in the per-task table, copied at spawn
where the budget never is (DEC-MEM-11; the S3 bullet above).

## 1. The issue and its cross-references

What #22 asks for (user):
- `with Domain(50ms | 300KB) as d` limits a Domain's memory.
- Size tokens B, KB, MB, GB, TB.
- A getter for a task's size.
- The size is "taken from arena allocation size, not by actual bytes
  allocated by the task (no or nearly none performance penalty)", and
  checked when the arena is resized.
- Engine structures do not count.
- Maybe the limit is rounded down to a power of 2.

The 2026-10-16 feasibility comment found:
- the token is one lexer row;
- native growth happens at one point;
- the OOM path already exists;
- no task-header bump is needed;
- the VM is the real cost, because its constructors call `malloc`.

That comment proposed a VM allocation wrapper with a counter on every
allocation. The 2026-11-27 rulings rule that wrapper out and accept a
looser VM count instead (DEC-MEM-1).

Who wants the budget:
- **#1326, the shell's in-process `run prog.velo`:** "a runaway allocation
  is not [contained]: needs a per-program budget before `run` is the
  default".
- **#229 / #1449, the daemon:** `docs/daemon-design.md:120` says a Domain
  budget "counts arena allocation only: a budget, not a cage". The daemon
  cages each run in a process instead (DEC-229-1); #22 serves trusted work
  that runs in-process.
- **#1317 row 35 (the Erlang/OTP audit):** a per-task memory limit, like
  Erlang's `max_heap_size`.

**A budget is not a cage.** It bounds what a velo program allocates in its
counted storage. It does not bound:
- a C library behind `@extern`;
- a runaway in the runtime;
- the kernel.

For untrusted or broken code, the process cage (`tools/memcap.sh`, the
daemon's cgroup leaf) remains the tool.

## 2. Feasibility: where memory comes from (census)

### 2.1 Native: values are in arenas

- **Values.** `velo_cgalloc` (`include/velo/lang/cgobj.h:116-124`) bumps
  `velo_arena_alloc`.
- **The OOM fault.** On NULL, `velo_cgalloc` latches
  `VELO_ERROR_OUT_OF_MEMORY` (`velo_cgerr_latch_kind`, `cgrt.h:703`), and
  the task faults at a position (`runtime error: out of memory`,
  `faultmsg.h:124`). With no latch bound, `velo_cgalloc_die`
  (`cgobj.h:86-100`) exits.
- **Transient buffers.** A few buffers are short-lived mallocs, freed
  within the operation: the carry-out at `cgobj.h:761`, and the number
  buffers at `cgobj.h:2104` and `cgshared.h:518`.
- **A task's arenas:**
  - `velo__arena` and the long-lived `velo__ll` (`codegen_task.c:1252,1266`);
  - per-call regions (`velo_arena_borrow_spare`, `codegen_task.c:275`,
    `arena.c:519`);
  - spawn and fulfil regions (`codegen_async_spawn.c:440,806`,
    `codegen_async_fulfill.c:42`).
- **Regions are arenas.** A `velo_region_t` is an arena plus a state
  (`core/region.c:38-41`). MM v3's long-lived and per-call regions are
  therefore arenas, and they grow through the same code.
- **`arena.c` gets or returns memory in exactly four places,** and all four
  already call `velo_memstats_arena_chunk(delta)`
  (`include/velo/memstats.h:107-112`):
  - `chunk_create` (`arena.c:44-62`, `malloc` at :49 and :53), reached
    from the one fit funnel `position_fit` (:148-211);
  - `chunk_refit` (:109);
  - `chunk_move` (:377), the `realloc` behind `velo_arena_grow_last`;
  - `velo_arena_fini` (:300), the free.

  `steal_spare` (:77) moves a lender's spare chunk into a per-call region
  of the same task, so it adds no new memory.
- **Runtime-internal arenas, which must NOT be charged (4.3):**
  - the scheduler's slice scratch (`scheduler.c:289`);
  - the task storage block's arena (`task.c:133`);
  - the program-lifetime descriptor arenas (`compiler_desc.c:48`).
- **Outside every arena, so not counted (4.5):**
  - channels (`core/chan.c:156,191,259`);
  - shared collections (`shared_coll.c:103`, ptrie nodes on every put);
  - task structs and futures;
  - region headers (`region.c:46`);
  - the scheduler's structures.

### 2.2 The VM: half in arenas, half not

Values are owned by per-run pools in `vm_state_t` (`vm.c:403-422`). There is
no allocation wrapper; constructors call libc directly.

| kind | where its bytes live | counted (at a chunk event)? |
|---|---|---|
| dict, set | object `calloc` (`dict.c:64`, `set.c:34`); its table in a per-object arena (`dict.c:82`, `set.c:53`, 256 B chunks) | table yes, object no |
| list cells | an arena (`list.c:70`) | yes |
| struct, closure | the struct pool's chunk allocator (`struct.c:729-760`: `malloc` :750, dead-chunk free :738, pool free) | yes, with one more hook there (both directions) |
| str | one `malloc` per string, object plus bytes (`string.c:72`, :581) | **no** |
| list object | `calloc` per list (`list.c:93`) | **no** |
| list body | `calloc` (`list.c:97`), `realloc` on growth (:203) | **no** |
| array (tensor) | `calloc` (`array.c:56,75,81`) | **no** |
| generator record | `calloc` of a frame-sized block (`vm_gen.inc:218`), spill `realloc` (:326) | **no** |
| range, future | small fixed objects (`range.c:20`, `future_pool.c:29`) | no (pool bookkeeping) |
| File/Socket buffers | `file.c:195,291,690` | no (I/O buffers, like a channel's ring) |
| operand stack, frames | `vm_scope.inc:397-405` | no (native's C stack is not counted either) |

The **no** rows hold much of a program's data. Counting them would need a
counter at each `malloc` (the per-allocation cost the ruling excludes) or a
refactor moving them onto arenas, which the ruling drops. So on the VM
they are NOT counted, and the VM budget bounds only the **yes** rows. Native
keeps all of these kinds, generator state included, in its arenas.

### 2.3 The verdict (ruled)

| | zero hot-path cost? | both backends enforce? | same trip point? |
|---|---|---|---|
| native: every arena chunk | yes | yes | |
| VM: the arena-backed kinds only | yes | yes | no: the VM is looser |

The user ruled this shape (DEC-MEM-1, 2026-11-27). The cost of the ruling,
stated plainly: on the VM a program whose data is mostly strings, lists,
tuples, tensors or generators is effectively unbounded by `memory=`. A
program whose data is mostly dicts, sets and structs is bounded on both.
The VM's alternatives that would close the gap (a per-allocation counter,
or moving the VM's strings and lists onto arenas, a large refactor with
use-after-free risk: a list body minted below a scope mark and grown above
it would be freed live by `velo_lang_scope_rewind`, `scope_mark.c:65-81`)
are recorded here and NOT planned.

## 3. The surface

```velo
with Domain(memory=4MB) as d:                    # memory only
    h = spawn parse(text) inside d
with Domain(50ms, memory=1MB, isolate=True) as d:
    h = spawn job(n) inside d
    r = await h ! TaskFault
```

### 3.1 Size literals (S1)

**The lexer row.** One row goes beside `VELO_TOK_DURATION` (`lexer.c:62`):
`{VELO_TOK_SIZE, "[0-9]+(B|KB|MB|GB|TB)", 0}`.
- `0B1` stays binary: longest match picks the binary rule (`lexer.c:65`),
  which is longer.
- A bare `0B` becomes a size of zero bytes. Today it lexes as INT `0` then
  IDENT `B`.
- Hex `0x1B` stays hex.
- No program changes meaning. Today `10KB` lexes as INT then IDENT, which
  is a syntax error, and no stdlib or test `.velo` file uses `KB`, `MB` and
  so on as a name.

**A size is an int of bytes,** the way a duration is an int of milliseconds.
- The duration's path: the one decoder `velo_lang_parse_duration_ms`
  (`string.c:884-911`), the checker (`typecheck_expr.c:1469-1492`), the VM
  (`compiler_expr_core.c:425-434`), native (`codegen_expr.c:473`).
- A size is decoded by the int decoder, `velo_lang_parse_int_literal`, which learns the suffixes (DEC-MEM-13 (a)); under (b) it gets its own decoder.
- An overflow past `INT64_MAX` is the checker's "out of range", as for a
  duration.

**How it reaches the AST (DEC-MEM-13).** A new AST kind would touch far
more than three consumers: `VELO_AST_DURATION` appears in about 25 files.
- Compiler internals: `escape.c`, `prune.c`, `fault_plan.c`,
  `file_park_plan.c`, `codegen_park_hoist.c`, `codegen_gate.c`,
  `codegen_seq.c`, `typecheck_*`, `astvalue.c:89/581/601`,
  `astvalue_reflect.c:887`.
- The generated operand table `tools/tables/expr_operands.velo` (gate
  `codegen_tables_generated_fresh`).
- User-visible names: the macro layer's `ast.Expr` sum
  (`stdlib/ast.velo:340/518`, its `Duration` variant),
  `apps-velo/veloscan.velo` `Tok.DURATION`, and
  `src/velo/lang/stdlib/velo/syntax.velo:122`. A new `Expr` variant breaks every
  user `match` over `Expr` that has no default arm.

Ruled (a): the parser makes an ordinary `VELO_AST_INT` that keeps its
lexeme (`300KB`), and the one int decoder, `velo_lang_parse_int_literal`,
learns the size suffixes. Every INT consumer already decodes `text` through
that seam (`const_int`, `compiler_expr.c:1449`; `codegen_expr.c:451`;
`ast.c:2333`; `codegen_expr_net.c:237`; `codegen_gate_pattern.c:55`), so:
- Every int consumer works unchanged; S1 re-greps for a consumer that
  decodes `text` around the seam before landing.
- No marker bit: the checker's hazard rules (3.2) read the suffix.
- The token kind `VELO_TOK_SIZE` still exists, so veloscan and the vsh
  highlighting gain `Tok.SIZE`.
- `ast.reify` keeps the spelling. The user-visible effect: a macro reading
  an `ast.Int`'s text can see `300KB`; R140 records it.

Option (b) is a new kind `VELO_AST_SIZE` plus an `ast.Size` variant,
touching all the sites above.

Units and case are DEC-MEM-6. The naming row is R140
(`docs/lang/naming.md`); it covers `Tok.SIZE`, and also `ast.Size` under
(b).

### 3.2 The Domain argument (DEC-MEM-5)

Today `with Domain(...)` takes an optional deadline expression of ANY int
type (`typecheck_stmt.c:1776`: "Domain requires a duration, got %s") and
`isolate=` (`parser_stmt.c:2128-2208`). A size is an int, so the size
literal brings two hazards, whatever syntax is chosen:
- `Domain(300KB)` would be a 307 200 ms deadline.
- `Domain(50ms | 300KB)`, the issue's spelling, is ALREADY VALID once the
  literal exists: a bitwise OR of two ints, a deadline of `50 | 307200` ms.

So the checker refuses each of these, with a hint:
- a size literal in the deadline position;
- a duration literal in `memory=`;
- `|` between a duration literal and a size literal, anywhere.

It reads the literal suffixes (a duration's node kind, a size INT's lexeme), so a computed int still works in both places.

**Ruled (DEC-MEM-5 (a)): a keyword `memory=<int>`,** parsed as `isolate=` is.
- It is contextual: recognised only in `parse_with` after the deadline, so
  `memory` stays an ordinary identifier everywhere else (R50's shape).
- The keywords come in any order after the optional positional deadline.

**Where it goes in the AST.** A node has three children, `a`/`b`/`c`
(`ast.h:1039-1041`, pinned by `velo_ast_size_pin`), so there is no fourth.
The Domain node's `c` becomes a small options node, a new kind
`VELO_AST_DOMAIN_OPTS` with `a` = the isolate literal and `b` = the memory
expression. It is made only when an option is present. The node's doc block
(`ast.h:223-235`) says so.

### 3.3 Value rules (DEC-MEM-7)

- **A plain byte count, no rounding.** The issue's power-of-2 rounding only
  surprises (`721KB` becoming `512KB`), and a compare against a byte count
  costs the same.
- **`memory=0` is unbounded** (a size cap keeps the count rule; the duration
  `Domain(0ms)` faults since DEC-TIMEOUT-7 (a)).
- **Below a floor is an error:** a literal at check time; a computed value
  at run time, as a range fault (the twin of
  `VELO_LANG_FAULT_DOMAIN_DEADLINE_RANGE`, `faultmsg.h:121`).
- **The floor is 1 MB (DEC-MEM-7 (a)).** A native task can take a 64 KiB chunk
  (`VELO_CONFIG_ARENA_CHUNK_SIZE`, `config.h:329`) on first use of each of
  `velo__arena`, `velo__ll`, a per-call region and a spawn or fulfil
  region. So a trivial native child can cost 128-256 KiB, while the VM's
  256 B table chunks cost almost nothing. With a floor near that native
  baseline, the same small program could fault natively and pass on the
  VM. S3 measures the baseline and states it in the reference.

## 4. Semantics

### 4.1 What is counted (ruled: storage growth)

The budget counts the **live bytes** of the counted storage:
- **native:** the chunks of a task's arenas and regions;
- **VM:** per-dict and per-set arenas, list-cell arenas and the struct
  pool. Not its strings, lists, tuples, tensors or generator records
  (2.2).

An arena keeps its chunks across a rewind, so its live chunk bytes are its
high-water mark. A loop that rewinds every pass costs its peak, not its
total.

Whether bytes come back when storage is freed is DEC-MEM-3. The
recommendation is live bytes, not a count that only grows.

### 4.2 Who is counted (DEC-MEM-2)

Ruled (a): everything that runs inside the block.
- **Every task spawned into the Domain** (`spawn ... inside d`), and every
  task those spawn into Domains of their own, whose budgets chain to this
  one (4.6).
  - A task's budget comes from the Domain it is spawned INTO, not from its
    spawner.
  - `nursery_spawn_on` (`core/nursery.c:470-650`) sets the child's
    current-budget pointer from the target nursery.
- **The owner, while the block is open.** Storage the owner grows between
  open and close is charged to the block. Two reasons:
  - Without it, `with Domain(memory=1MB): d = {i: i for i in
    range(100000000)}` would not trip.
  - Without it, the backends would disagree on a sync call. Natively, a
    sync call to a parking task runs as an implicit child (`ref-14`, "A
    SYNC CALL to a task that parks IS bounded"), while the VM runs it as
    frames of the owner.

Option (b) counts only spawned children. It is the exact twin of the
deadline, which bounds the children's work, not the owner's own parks.
Under (b), the sync-call divergence above needs a VM fix of its own.

### 4.3 The mechanism

**The budget record** is one per budgeted Domain:
`{ _Atomic int64_t charged; int64_t limit; _Atomic uint32_t refs; struct
budget *parent; }`.
- It is heap-allocated by one core call that both backends make,
  `velo_nursery_set_memory_budget`, the twin of `velo_nursery_set_isolate`
  (`nursery.c:1478`). The nursery (`include/velo/nursery.h:65-226`) holds
  one reference.
- It is freed at its last reference: the Domain's close, or the last
  charged storage freed after it.
- A region that outlives the block keeps the record alive and credits it
  when freed. Examples: a result handed to the owner, a by-ref channel
  element.
- `parent` is a counted reference too.

**The running task's current budget** is one pointer in the per-task table
behind `velo_task_header_t.stdio` (`types.h:1408`,
`core/task_stdio.c:48`), the table where #1537 puts the session pointer.
Three rules:
- **Never copied at spawn.** The table copy in `velo_task_header_init`
  zeroes it, and `nursery_spawn_on` sets it. Otherwise a child would
  charge its spawner's budget.
- **Never handed back from a parking callee** (`velo_stdio_call_end`).
  Otherwise the callee would replace the caller's budget.
- **Saved and restored by the owner's block.** The block saves the previous
  pointer in its own scope slot: VM `vm_scope_t` (`vm.c:342-368`); native,
  a per-slot array beside `velo__domain_deadline[]`
  (`codegen_async.c:1152-1165`). It restores the pointer at close, on
  every edge. So the table holds one pointer, not a stack, and nesting is
  as deep as each backend allows (the VM's `VELO_VM_MAX_DOMAIN_DEPTH` is
  64).

A task outside every budget has a NULL pointer. With no redirect and no
session it still has a NULL table. The task header stays within its
72-byte budget (`limits.h`).

**Charging is opt-in per arena.** `velo_arena_t` gains a `counted` flag.
- Set only by the arenas that hold program values: native task arenas and
  regions; the VM's dict, set and list-cell arenas; and the VM's struct
  pool (its own allocator, same flag).
- Left off for the scheduler's scratch, the storage block's arena, the
  compiler's arenas and the VM's `locals_arena` (`vm.c:402`, frame locals,
  uncounted like frames).
- So a budget refusal never reaches runtime code that cannot expect one.

**Each charge is tagged.**
- When a counted arena makes a new chunk, the chunk header records the
  budget record it was charged to and takes a reference on that record.
  This is one pointer: `velo_arena_chunk_t` (`types.h:1626`) grows from
  32 B to 40 B. The VM struct pool's `velo_lang_struct_chunk_t`
  (`struct.c:665-672`) gets the same tag, credited in `chunk_grow`'s
  dead-chunk loop and in the pool free.
- `chunk_refit` and `chunk_move` charge or credit their delta to the
  chunk's own tag.
- A free credits the tag and drops the reference.
- A chunk that moves between arenas keeps its tag: `steal_spare`,
  `velo_arena__adopt_chunks`, fulfil and channel hand-overs.
- **A kept chunk is retagged when it is reused.** An arena keeps its chunks
  across a rewind and a reset, so without a retag the owner could fill
  spare chunks from before the block, or from an earlier closed block
  (`for req in reqs: with Domain(memory=1MB): handle(req)`), charged to no
  live budget. When `position_fit`'s walk moves onto a kept chunk
  (`arena.c:172`), and when the struct pool reuses one, it compares the
  chunk's tag with the running budget. On a mismatch it credits the old
  tag, charges the new one and swaps the reference: one compare per chunk
  advance, nothing per bump. `steal_spare`'s chunk is retagged the same
  way.

So a free always credits the budget that paid for it, whichever task frees
it. A budget cannot be laundered by freeing in another task's context.

**The charge** sits beside each `velo_memstats_arena_chunk` call and in the
VM struct pool's `chunk_grow` (native structs are arena bumps):
1. Read the running task through an accessor over
   `tl_velo_task_running_task` (`task_stdio.c:60`; the scheduler sets it at
   dispatch, `scheduler.c:1589`), then its table, then its budget pointer.
2. If the pointer is NULL, stop.
3. Otherwise, for each record up the chain (4.6), do one
   `atomic_fetch_add` with a limit check. On a refusal, undo the levels
   already added and return NULL.

There are no grants or reservations. A reservation held by each live child
would exhaust a small budget with children that have allocated nothing.
One atomic per chunk event sits beside a `malloc` that costs far more.

**Abandon** (`velo_nursery_abandon`, `nursery.h:734`) does nothing to the
budget. Abandoned children keep their records alive through their own
references, as CLAUDE.md's give-up rule wants ("releases NOTHING a live
child can reach").

### 4.4 Over budget (DEC-MEM-8)

When the limit refuses a charge, the storage allocation returns NULL. The
allocating task then takes the path every allocation failure already
takes: on native, `velo_cgalloc`'s latch; on the VM, the 134
`VELO_LANG_FAULT_OOM` sites across `vm_ops_*.inc`, `native*.c` and `cg*.h`.

Ruled (a): a fault of its own.
- Code `VELO_ERROR_MEMORY_BUDGET`.
- Message `runtime error: the Domain's memory budget (1 MB) is spent`.
- Positioned like the OOM fault (`ref-02`: "Running out of memory is a
  fault, not an error value").
- The charge sets a thread-local "refused by a budget" bit, which the latch
  reads only on the NULL path.

The fault then behaves like any task fault:
- **A child, plain Domain:** the fault cancels its siblings, and the join
  re-raises it.
- **A child, `isolate=True`:** the fault is contained, and
  `await h ! TaskFault` sees it as a value with that `code`. This is the
  supervisor and shell-`run` shape.
- **The owner's own body:** the owner faults, and the unwind cancels the
  Domain's children, as for any owner fault.

It is not a `T ! E` on anything. That would make every concatenation
fallible, the same reason OOM is not.

### 4.5 Not counted (ruled scope; channels are DEC-MEM-14)

- **Channels.** A channel's ring is one `calloc` at creation (`chan.c:191`)
  plus one `malloc` per growth (:156), and receiver records (:259).
  - Counting at those points is as cheap per event as a chunk charge, so
    efficiency does not rule them out.
  - But a channel is made in one Domain and used across Domains (crossing
    the boundary is its point), so its bytes have no single owner.
    Charging the creator penalises it for traffic it does not control.
  - By-ref elements live in regions, which ARE counted, against the
    sender's budget until freed.
  - The user's condition was efficiency, and this reason is ownership, so
    DEC-MEM-14 asks.
- **Shared collections** (`shared Dict`/`Set`). A put allocates ptrie
  nodes and copies the stored string (`shared_coll.c:103`) on every put.
  That is a per-allocation cost, and the value is shared across Domains by
  design. Out, as ruled.
- **Everything else outside the counted storage:**
  - `@extern` C memory;
  - task structs, futures and region headers;
  - on the VM: its strings, lists, tuples, tensors and generator records
    (DEC-MEM-1 ruled), its dict and set objects, pool slot arrays, ranges,
    futures and File/Socket buffers;
  - the operand stack and frames;
  - the scheduler.

  These are not in an arena, or are bookkeeping the issue already
  excludes. The native C stack and the VM frames are bounded by the
  recursion guard (#1319), not by this budget.

### 4.6 Nesting (DEC-MEM-9)

Ruled (a): every enclosing budget counts.
- A record's `parent` is the budget the owner was charged to when the
  block opened, i.e. its current-budget pointer at that moment.
- A charge adds to each record up the chain and fails at the first one
  that is over.
- So an unbounded inner block inside `memory=10MB` is still bounded by the
  outer budget, and an inner `memory=1MB` is the tighter bound for its own
  part. This is the deadline's "tightest enclosing" rule.

### 4.7 Approximate per backend (DEC-MEM-1 ruled; DEC-MEM-4)

The backends do not fail at the same point, by the user's ruling:
- **What is measured differs.** Native measures every value in its arenas.
  The VM measures only dicts, sets, list cells and structs (closures share
  the struct pool); its strings, lists,
  tuples, tensors and generator records are not counted (2.2).
- **The units of growth differ.** Native grows in 64 KiB arena chunks; the
  VM's counted kinds in 256 B table chunks and struct pool chunks that
  double.
- **VM values are larger** where both count.
- **Within the counted kinds,** agreement to a constant factor also needs
  both backends to give memory back at the same points. They do today,
  because both read the shared exit plan's rewind and region facts. A loop
  that rewinds every pass on one backend and not on the other would be an
  O(1) peak against an O(n) one; that is a bug in the shared plan.

A refused growth leaves a thread-local note of the refusing limit. If a
grow-in-place is refused and the fallback then fits in the space `behind`,
the note outlives a success; it is cleared by the next charge, so it can only
relabel an out-of-memory that follows with no charge in between.

One more native-only difference: in a program that redirects a stream, a
parking sync callee hands its table back before it copies its result out
(`velo_stdio_call_end`), so that copy is not counted; elsewhere it is.

What stays identical: the language (`memory=`, the size literal), the
checker's acceptance and diagnostics, and the fault's shape (code, message,
propagation, containment). Only WHERE the limit trips differs.

Ruled for DEC-MEM-4 (a): document this as approximate per backend,
the way a deadline is timing-dependent, and pin it (section 5):
- a dict/struct-heavy program faults and does not fault, with at least a
  10x margin each side, on both backends, at budgets well above the floor.
  Its data must be what the VM counts: `Dict[int, int]` and structs of int
  fields. A `str` key, value or field is a VM string and uncounted;
- a string-heavy program is bounded natively and NOT bounded on the VM, so
  the documented gap is itself tested.

A program that needs exact accounting is outside what a chunk-event budget
can give.

### 4.8 Sessions (DEC-MEM-11)

#1537's sessions (os-api-design.md 7.1, DEC-OS-32..39) are references.
Every Domain that binds a session shares it, and the session lives as long
as the program keeps it. A budget, by contrast, belongs to a scope with a
structured lifetime.

Ruled (a): a session carries no budget.
- `with Domain(session=s, memory=64MB):` composes the two.
- The shell's or the daemon's per-request wrapper writes both.

Both put a pointer in the same per-task table, under opposite rules:
- a session is inherited from the spawner (copied);
- a budget comes from the target Domain (zeroed at the copy, set at the
  spawn).

S3 and #1537's S6a agree on the table's layout first.

### 4.9 The per-task getter (DEC-MEM-12)

#22 asks for "task size info". Ruled (a):
- `velo_task_report_t` (`types.h:1508-1515`) gains `mem_bytes`, filled by
  `report_push` (`scheduler.c:1017`).
- A new `debug.tasks_memory_bytes` reads it, beside `tasks_cpu_ns`
  (`debug.velo:110-180`, `native.c:2534-2544`). The name carries its unit,
  as the rest of the `tasks_` family does.
- `ps` and `top` can show it.
- The value is the bytes charged while the task ran under a budget: one
  counter in the task's table, next to its budget pointer. It is 0 outside
  every budget.
- **As S4 built it.** `velo_task_memory_note` runs inside the budget's
  charge and credit, so a chunk event adds to the counter only when the
  RUNNING task's own budget is the one charged or credited. The count is the
  net of the task's own events, so a task that frees a chunk another task
  charged under the SAME budget (an owner freeing a child's result inside
  its Domain) lowers its own count: signed inside, clamped to 0 on read,
  and the owner's `MEM(KB)` under-reports then. Approximate, like the
  budget; recording the charging task would cost a pointer per chunk. The
  budget itself is always credited right. The count carries across a nested
  block's close and a sync call's return, and restarts when the task leaves
  every budget. The hook counts an event whose budget is the task's current one or chains to or from it, since a nested block moves the task's kept chunks between the two. It is the task's net across the budgets it is nested in. A task under no budget reaches the hook and is filtered out. `ps` and `top`
  show it as `MEM(KB)`.

Option (b), a count for every task, needs a table per spawn.

## 5. Pins (S3, S4)

- **Fault and no-fault, counted kinds** (codegen parity,
  `tests/lang_cases/codegen/`), both backends, with the 10x margins of 4.7.
  The data is dicts, sets and structs of ints, the kinds the VM counts
  (no `str` inside, 4.7): a child
  that builds 10x its budget faults with the budget code, and one that
  builds a tenth of it does not.
- **The documented VM gap:** a child that builds 10x its budget in
  strings faults natively and completes on the VM. This is a per-backend
  pair (a `run_tests.py` system row per backend, not a codegen parity
  case, which diffs the two), and it is the test that the gap is what the
  reference says. If a future VM change starts counting strings, this row
  fails and the reference is updated with it.
- Every pin below that runs on both backends builds counted kinds (dicts,
  sets, structs of ints, 4.7); a string- or list-built version would pass
  vacuously on the VM.
- **Isolation:** under `isolate=True`, `await h ! TaskFault` reads `code`.
  In a plain Domain, the join re-raises.
- **The owner:** the owner's body over budget faults the owner
  (DEC-MEM-2 (a)).
- **Nesting:** an unbounded inner block inside a bounded outer one trips.
- **High-water, not total:** a rewinding loop under a budget its peak fits
  runs a million passes.
- **Live (DEC-MEM-3 (a)):** 1000 sequential children, each near the
  budget, all succeed.
- **No reuse hole:** a loop of budgeted blocks in which the owner's body
  exceeds the budget on iteration 2 faults on iteration 2.
- **No laundering:** a child's result handed to the owner and freed there
  credits the child's Domain; the owner's budget does not grow.
- **Checker:** `Domain(300KB)`, `memory=50ms`, `50ms | 300KB` and a literal
  below the floor are all rejected. A computed value below the floor
  faults at run time.
- **Cost:** `bench_lang_eval` over the bench corpus with no budget shows no
  change. The charge runs only at chunk events, so no per-construction
  row is needed.
- **Teeth:** neutering the charge hook fails the parity rows
  (`teeth_run.sh`).

## 6. What it does not do

- It is not a cage (section 1). C memory and the runtime's own structures
  are outside it.
- It does not reclaim. A Domain at its limit faults; the budget never frees
  anything on a task's behalf.
- No `T ! E` for allocation (4.4).
- It does not make the VM count its strings, lists, tuples, tensors or
  generator records (DEC-MEM-1 ruled).

### 6.1 Proposed text for `docs/dev/language-invariants.md`

S4 adds one sentence to the bullet "The two backends share one checker and
must agree" (line 16), as the user ruled (CLAUDE.md is not edited):

> One user-ruled exception (2026-11-27, gitea #22): a Domain memory budget
> (`memory=`) trips at a different point on each backend, because native
> counts every arena chunk and the VM only its arena-backed kinds (dicts,
> sets, list cells, structs). The exception is limited to WHERE the limit
> trips: the language, the checker and the fault's shape are identical, and
> `docs/domain-memory-budget-design.md` section 4.7 says what is measured.

## 7. Decisions (all ruled, 2026-11-27)

The user ruled DEC-MEM-1..14 all (a) on the loop board, then confirmed in
chat that the no-refactor ruling stands. So DEC-MEM-1 and DEC-MEM-10 are
SUPERSEDED as written below (no S2a/S2b; the VM counts only its arena part;
approximate per backend; slices S1, S3, S4). Every other DEC is ruled (a).
The options are kept for the record.

- **DEC-MEM-1, go or drop. RULED (user, 2026-11-27): go, with no VM
  refactor.** Native counts all its arenas at chunk events. The VM counts
  only its arena-backed kinds (dicts, sets, list cells, structs) at the
  same point. The budget is approximate per backend, and the trip point
  differs, as a user-ruled exception to the backend-agreement invariant
  (4.7, 6.1).
- **DEC-MEM-2, who is counted. RULED (a).**
  - (a) Everything inside the block: the owner's body while the block is
    open, plus every task spawned into it (4.2).
  - (b) Spawned children only, the deadline's twin, plus a VM fix for sync
    calls.
- **DEC-MEM-3, live or monotonic. RULED (a).**
  - (a) Live bytes: freed storage and ended children give their bytes
    back, so a long-running supervisor Domain keeps working.
  - (b) Bytes ever charged under the Domain.
- **DEC-MEM-4, precision. RULED (a).**
  - (a) Approximate per backend, documented, pinned with 10x margins
    (4.7).
  - (b) Exact. Not achievable at chunk-event granularity.
- **DEC-MEM-5, syntax. RULED (a).**
  - (a) Keyword `memory=<int>`, contextual like `isolate=`; the checker
    refuses the hazards of 3.2.
  - (b) The issue's `Domain(50ms | 300KB)`, special-cased in the parser.
  - (c) Both.
- **DEC-MEM-6, units. RULED (a).**
  - (a) `B KB MB GB TB`, powers of 1024, upper case only. This is the
    memory convention, and the issue's example assumes 1024.
  - (b) IEC: `KiB MiB GiB TiB` = 1024, and `KB MB` = 1000.
  - (c) Both spellings, all 1024.
- **DEC-MEM-7, value rules. RULED (a).**
  - (a) Exact bytes, no rounding; `0` = unbounded; below 1 MB an error (a
    literal at check time, a computed value at run time).
  - (b) The issue's rounding down to a power of 2, with a note.
- **DEC-MEM-8, over budget. RULED (a).**
  - (a) A fault with its own code `VELO_ERROR_MEMORY_BUDGET` and message;
    contained by `isolate=True` and seen by `await h ! TaskFault` (4.4).
  - (b) The plain out-of-memory fault.
  - (c) The Domain is cancelled, as by its deadline (no fault).
- **DEC-MEM-9, nesting. RULED (a).**
  - (a) Every enclosing budget counts; the tightest wins.
  - (b) An inner budget replaces the outer one for its part.
- **DEC-MEM-10, slice order. RULED, superseding (a) as filed: S1, S3, S4.**
  - (a) S1 size literals; S3 the budget on both backends in ONE commit; S4
    getter, docs and pins.
  - (b) The same, but S1 waits until S3 (the literal is useful only for
    budgets).
- **DEC-MEM-11, sessions. RULED (a).**
  - (a) A session carries no budget; `Domain(session=s, memory=...)`
    composes the two (4.8).
  - (b) A session holds a default budget for the Domains that bind it.
- **DEC-MEM-12, the getter. RULED (a).**
  - (a) `debug.tasks_memory_bytes`: a task's charged bytes, 0 outside
    every budget (4.9).
  - (b) Every task keeps a count, so the getter answers for all (a table
    per spawn).
  - (c) No getter yet.
- **DEC-MEM-13, the size literal in the AST. RULED (a).**
  - (a) An INT node that keeps its lexeme, the size suffix decoded by
    `velo_lang_parse_int_literal`; `Tok.SIZE` and `ast.Int` texts like
    `300KB` are the user-visible effect (3.1).
  - (b) A new `VELO_AST_SIZE` and an `ast.Size` variant (about 25 files,
    and user matches over `ast.Expr` break).
- **DEC-MEM-14, channels. RULED (a).**
  - (a) Out: the bytes have no single owner, and by-ref elements are
    already counted in regions (4.5).
  - (b) Charge ring growth to the sending task's budget.

## 8. Slices

| slice | what | proof |
|---|---|---|
| S1 | Size literals: the lexer row, the size suffixes in `velo_lang_parse_int_literal` (or the new kind under DEC-MEM-13 (b)), the checker hazards of 3.2, veloscan and vsh `Tok.SIZE`, R140 | lexer and parser unit rows; a codegen parity case printing sizes; the hazards as checker cases |
| S3 | Core: the record, `velo_nursery_set_memory_budget`, the current-budget pointer, the `counted` flag, chunk tags, the charge in `arena.c` and the struct pool. `memory=` parsed, checked and lowered on the VM (a `DOMAIN_OPEN` arg bit, `vm_ops_async.inc:158-259`) and natively (`emit_async_domain_block`, `codegen_async_domain.c:1418`; gate `native_domain_ok`, `codegen_gate_spawn.c:2647`). The fault code. The native per-task baseline measured | the pins of section 5; teeth on the hook |
| S4 | `debug.tasks_memory_bytes`, `ps`/`top`, the ref-14 and README text (what each backend measures), the `language-invariants.md` sentence of 6.1, NEWS | a debug row; docs |

S1 does not depend on the rest and could land first. S3 is the large
part.
