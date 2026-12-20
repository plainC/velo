<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Scoped pools — design round (gitea #228, the first step of #339)

## Current state (S5, 2026-10-10): COMPLETE (S0-S5)

The epic is finished. A loop iteration (VM `while` / `for`, native sync and
async loops, the recv loop) and a lazy generator INSTANCE give back what they
minted when `velo_lang_scope_value_escapes_carrying` (`carries == NULL`: the copy-nothing answer) proves nothing escapes, on both
backends, behind one predicate and one trace (`--why-not-rewind`). The
sections below are the design round as it was ruled, each slice's "landed"
paragraph after it, and §7/§9 for the residue and the traps; this header is
the only part written after the fact.

**What landed (master commits):**

| slice | commit | what |
|---|---|---|
| S0 | `208fbcab` | pool/future-pool rewind primitives, `scope_mark.h`, ASan poisoning in the arena, the amended task-owned-arena mark contract (R75) |
| S1 | `5905470e` | `velo_lang_scope_value_escapes` (`escape.c`/`.h`), the copy-class table, the shared callee visit, `--why-not-rewind` (R76) |
| S2a | `95de2b5e` | VM child results copied at the `await` via a future-owned holder (DEC-SP-10 (a)); the parks-with-pending-child clause deleted |
| S2b | `046e6ac5` | VM `SCOPE_MARK`/`SCOPE_REWIND`, `tools/rss_pin.sh` + ctest `scoped_pools_rss` |
| S3 | `bf39fd1a` | native loop-iteration scope, sync and async (R77) |
| S4 | `51911cc1` | generator-instance scope on both backends, `GEN_FREE` on `return`/`fail`, loops in generator bodies and the recv loop (R78) |
| S5 | (this commit) | README "When memory is reclaimed", `arena.md`, `cgobj.h`, NEWS, this header |

Between S4 and S5, gitea #391 (`40b81b66`) made user `__hash__`/`__eq__` run
a capacity-independent number of times on both backends; no copy runs a
dunder any more, which SUPERSEDES the S2a paragraph's remark that a struct-set
result re-runs its elements' dunders at the await copy.

**Measured (Debug, desktop; before -> after; every row is a cap in
`tests/rss/`).** VM: `spawn_await_loop` 464.6 -> 11.7 MB, `spawn_await_str_loop`
621.8 -> 12.1, `select_loop` 238.2 -> 12.1, `str_loop` 1274.1 -> 10.1,
`gen_instance_only` 136.0 -> 10.5, `gen_instance_return` 1334.4 -> 10.0.
Native: `select_loop` 197.5 -> 2.7, `str_loop` 455.1 -> 1.7,
`gen_instance_only` 45.5 -> 1.7, `gen_body_loop` 173.2 -> 1.7, `recv_loop`
55.5 -> 5.8 (`spawn_await_*` were already flat natively through the
per-binding recycle).

**Residue (each a leak class, never a wrong free; §7 has the reasoning).**
A `!` in the body of a lazy `for` declines its instance (a fallible pull's
own `!` no longer does, gitea #910: its failed exit skips the rewind; a `!`
edge frees the instance's husk, `gen_instance_propagate` pins it); a lazy `for` whose body parks declines
natively (a VM-only instance scope);
per-element garbage under a stateful generator; handle pools (DEC-SP-5); the
eager-collect generator form; a sync callee's loop garbage after a
frame-ending `return`; `velo__regions` entries of slot-declined bindings
outside a rewinding pass (#1746 below); the
interprocedural mutation facts left after DEC-SP-9 (b) (an implicit dunder on a
non-fresh receiver, a sum receiver), the closed builtin whitelist (`sock_send`
etc.), a recursive call its open frame does not cover, and an inner-Domain
spawn with a `str` argument (the
`spawn-shares` decline: S1 report's widening candidates); and survivors/compaction (rewind to the last
surviving allocation), which would let an `append`ing loop reclaim its
temporaries (data: 632 B/iteration VM, 226 B native, of which the live value
is ~20 B).

**Widened since (gitea #968, #1062).** A user callee's mutable arguments and a
method's outer receiver are walked in the callee frame with their own classes
(DEC-SP-9 (b)); a protocol call walks every satisfier's method; a call back
into an open callee frame is admitted when that frame's classes cover it;
`sock_write`/`sock_read` (and `_bytes`), `bytes(xs)` joined the whitelist and
`len` of a channel is no dunder site. DEEP mode (escape.c's file comment): a
third class bit, REACH, follows whether a fresh value's interior may reach
storage from before the mark, so a field or element read out of a value built
from fresh parts is fresh too; a store that would break it sends the walk
round again without DEEP mode; a user call's result is classed by what its
`return`s build, and a match's ok capture over a fallible call binds that
ok half alone (an error leaves by a failed exit, never a `return`, and an
ok arm takes the ok half only), so velolang.org's `str(real)` over
`fs.resolve` runs its `__str__` on a private receiver. CARRIED bindings: a
`str` / `bytes` name the pass writes and a later pass reads is copied out
before every rewind of the scope and back in after it (the exit plan's loop
table, `SCOPE_CARRY` on the VM, `velo_cgstr_carry_*` natively); a pure
accumulator is not carried. This is
the survivors residue for strings; `$`-mode sed and any other carried kind
are MM v3's (gitea #675).

**The CALL scope (gitea #1160, §2.5).** One call of a task is a third scope
kind, `VELO_LANG_SCOPE_CALL`: marked at entry, rewound at every `return` and
the fall-off end after the exit's defers, its `str` / `bytes` result copied
across the rewind as a carried binding is. The exit plan's `call_rewinds` /
`call_carries` are the one verdict both backends lower; a body that provably
mints nothing (`velo_lang_call_scope_mints_nothing`: the native loop
gate's allow-list, now shared, plus calls of word-returning tasks that
leave nothing) gets no mark.

**Adopted regions (gitea #1746).** A native async loop's iteration scope
also marks the task's `velo__regions` pool and rewinds it with the arena
(`CG_SCOPE_REWIND_REGIONS`, `velo_lang_region_pool_mark` / `_rewind`), so a
pass's awaited by-ref results die with the pass; a carried `str` in such a
region is copied out first (`velo_cgstr_carry_out` reads both); so does
the recv loop's (`cg_recv_loop_pools`: the region pool only). Not for a
loop that calls a frame borrower (`node_calls_frame_borrower`: the
borrower's argument region joins the caller's pool and holds what it stored
through the caller's objects, which the pass's proof does not see) and not
in a borrower (its adopts land in its caller's pool). Any other loop of a
frame-borrowing program rewinds: only the loop's own adopts join the pool
during its pass, since a borrower is reached only by a hidden spawn at a
call site that walk resolves (task, method, or each implementation of a
protocol dispatch; a generator or closure cannot park) and its caller is
blocked for the whole call.

**Carried futures (gitea #1786).** A future name an ITERATION scope writes
before every read of it in the pass (`pass_fresh`: the definite-assignment
walk without the reads outside the region), whose result is a scalar, a
`str` or a `bytes`, is a CARRIED FUTURE when the code after the loop (or
outside it) reads it: its in-pass reads take the class it was written, so
the in-pass `await` is no `await-outer-future`, and every rewind of the
scope keeps the one cell the name holds then. Both backends take the cell
out of the future pool before the rewind and put it back past the mark
after it (`velo_lang_future_pool_untrack_since` / `_track`), so the next
rewind that finds the name holding another releases it. Natively its
by-ref result's region rides the same way through the region pool
(`velo_lang_future_result_region`, `velo_lang_region_pool_untrack_since`);
on the VM the await's cached copy of a `str` / `bytes` result is copied out
and minted back into the cell (`velo_future_replace_value`), as a carried
binding's value is. A loop that spawns and awaits into such a name held
every pass's result until its task ended (5 GB at 1,000,000 passes of a
4 KB str); it now holds one.

**Where #339 picks up.** MM v3 (`memory-management-v3-design.md`, #1185)
adds a long-lived region per task, so a store into an outer plain container
no longer keeps the pass. A new boundary (a request handler: the
per-request-region shape) is a new reader of
`velo_lang_scope_value_escapes` plus its emission, not a new analysis. Each residue item above is a widening: a precise fact added to the
walk, a clause relaxed, a corpus row pinned (`scope_rewind_declines_*` under
`codegen_parity_asan`). The rewind is never on the cancel edge (§4.1), so
#154's defers-on-cancel must run before the task-end frees.

**Status:** COMPLETE (S0-S5). RULED 2026-10-09 (every §8 recommendation
accepted); S0, S1, S2a, S2b, S3, S4 and S5 LANDED (the paragraphs below).
Every
survey mechanism claim was read at `80eeaba0` and every
number was MEASURED there (§1), on the 32-thread desktop, Debug build,
`VELO_TENSOR_ACCEL=ON`, native binaries compiled with
`tools/codegen_parity.cflags`, every run caged through `tools/memcap.sh`
(`velo_memcap_run_capped`, 6 GiB, scope cage). One review pass
(velo-reviewer, 2026-10-09) reproduced two of the measurements in its own
scratch copy (VM `sa_200k` 49.6 MB, `gi_200k` 136.2 MB — agree) and found
six soundness holes in the first draft of the predicate; each is now a
clause (§3) or a decision (§8 DEC-SP-10), and §9 names them so the slices'
corpus pins each one.

**S0 landed (gitea #228, 2026-10-09):** the rewind PRIMITIVES with no
consumer yet — `velo_lang_future_pool_rewind` (settled-only, compacting),
the seven `velo_lang_<kind>_pool_rewind`s, the VM scope-mark bundle and
per-frame slot table (`velo/lang/scope_mark.h`: `velo_lang_scope_mark` /
`velo_lang_scope_rewind`, `velo_lang_scope_slots_init` / `_mark` /
`_rewind`; an unmarked slot holds an all-`SIZE_MAX` mark, so rewinding it is
a no-op), ASan poisoning on `velo_arena_rewind`/`_reset` with unpoisoning
on every allocation path (`VELO_ARENA_ASAN`), and `arena.h`'s mark contract
amended for a task-owned arena. Naming row R75. S1 is next.

**S1 landed (gitea #228, 2026-10-09):** the PREDICATE and its trace, with no
backend consumer yet — `velo_lang_scope_value_escapes(program, task, scope,
kind, why)` in `src/velo/lang/escape.c` / `velo/lang/escape.h` (`program` is
the checked PROGRAM node; the kinds are spelled `VELO_LANG_SCOPE_ITERATION` /
`_INSTANCE`; `why` carries the first escape's `velo_lang_escape_reason_t`,
node and declaration), the kind-level copy-class table
`velo_lang_cross_class_of`, the shared interprocedural discipline
`velo_lang_escape_callee_visit` (codegen_gate_escape.c's `callee_param_safe` is now
its adapter — `--emit-c` byte-identical over every example, app, module and
`codegen`/`parity`/`eval` case), and `--why-not-rewind` (one line per scope:
`scope: <decl>@<line> <for|while> <iteration|instance>: eligible` or
`…: escape: <rule-id> at <decl>@<line>: <text>`). Building it found seven
more holes in §3's text (B7, B8, B10–B14, §9; B9 turned out to be a belt)
and the review four more decline clauses (§9 "S1 review"); each is a clause
and a table row.
Naming row R76. S2 is next.

**S2a landed (gitea #228, 2026-10-09): DEC-SP-10 (a) and the clause
removal; no loop rewinds yet.** A VM child's by-reference result is now
deep-copied at finish into a HOLDER the result FUTURE owns
(`result_holder_t` in `vm.c`, a `chan_holder_t` plus the copy's static
type), published through a new core call `velo_promise_fulfill_owned`
(`future.h`: the cell records `result_storage` + its destructor BEFORE the
resolve, exactly as `result_region`, and frees it at its LAST release when
nobody took it). The FIRST consumption — `OP_AWAIT` or a winning
`SELECT_TRY` — copies the value into the parent's pools and calls
`velo_future_adopt_owned`, which frees the holder and makes the parent's
copy the cell's payload, so a second await of the same cell reads the SAME
value (the aliasing programs saw before; `result_holder_double_await`
pins 33). A never-awaited cell, a `select` loser, a cancelled or torn-down
owner: the holder dies with the cell (`result_holder_unconsumed`, LSan under
`asan_runtime_tier`). `lang_vm_child_t.result_pools` is gone — nothing but
the parent mints into the parent's pools any more. The
**parks-with-pending-child clause is DELETED** (with its helpers and the
walk's `can_park` fact); its eight rows (B4, B7, B7-method, print(file=),
fire-and-forget, select loser, and the codegen case, renamed
`scope_rewind_pending_child`) are ELIGIBLE expectations now. The caching
leaves ONE narrower hazard, so one narrower clause replaces it:
**`await-outer-future`** — an `await` / `select` case whose future operand
is not provably iteration-fresh (an outer or loop-carried binding, an
element read out of a container) escapes, because the first await caches a
copy minted above the pass's mark in a cell that outlives the pass. A cell
minted in the pass is released by the same rewind that frees its cached
copy (it is settled once consumed). Rows: `esc_await_outer_future`,
`esc_select_outer_future`, `esc_await_listed_future`; `esc_future_next_pass`
now reports this rule first. The extra copy per by-reference result is the
one the native region adopt already pays. (This paragraph originally added
that a struct-SET result re-ran its elements' `__hash__`/`__eq__` at the
await copy; gitea #391, `40b81b66`, removed that: no copy runs a dunder.)

**S2b landed (gitea #228, 2026-10-09): the VM loop-iteration scope.** Two
opcodes, `VELO_OP_SCOPE_MARK d` / `VELO_OP_SCOPE_REWIND d` (`bytecode.h`),
over S0's per-frame slot table: the slots are carved out of the frame's
locals-arena block right after its locals (`chunk->nscope_slots` of them,
UNSET at frame entry, dying with the frame's `locals_mark` rewind), so a
`continue` to the re-marking top and a sync callee's `return` need nothing.
The compiler (`compiler.c`, `begin_loop_scope` / `emit_scope_rewind`) asks
`velo_lang_scope_value_escapes(…, ITERATION)` for every `while`, plain
`for` and `for`-over-channel of a task body compiled against the CHECKED
program (a lambda chunk and the unchecked single-task path never rewind; a
lazy-pull `for` is declined by the predicate). For an eligible loop at
`loops[]` index `d` (its static depth in the frame): `SCOPE_MARK d` once,
after the iterable is evaluated and before the top label; `SCOPE_REWIND d`
on the fall-through tail AFTER the body block's defers and BEFORE the
`COOP_TICK`/back-edge; on `break`/`continue` the existing order is kept —
`emit_exit_defers` (defers, then the Domain joins the edge crosses) — and
then, per level innermost first, each left level's `GEN_FREE`/`POP`s
followed by its rewind, and finally the TARGET level's rewind (a
`continue L` included: its top holds no rewind). `return`/`fail`/`!`/cancel
emit none. The rewind covers the pool ROOT's seven value pools and this
`vm_state`'s future pool (settled cells only). **Under an attached debugger
`SCOPE_REWIND` is a no-op** (the DAP hand-off): a stop after the loop, or at
the next pass's top, renders every local slot, and a slot still names the
last pass's value. Pinned by `test_vm_scope_rewind_bytecode` (the exact
`M0 M1 P R1 R0 J …` order for an inner `continue outer` under a defer, and
no scope op for a declined loop), the parity case `scope_rewind_vm_edges`,
and the absolute pin's VM arm: `tools/rss_pin.sh` / ctest
`scoped_pools_rss`, fixtures in `tests/rss/` (`# rss-cap-kb:` /
`# rss-arms:` / `# rss-expect:` header lines; skips 77 without the cgroup
scope cage or for a sanitizer-instrumented `velo`, since
`ulimit -v` bounds address space, not RSS). Measured VM peak RSS on this
desktop, Debug, S2a binary -> S2b binary:

| fixture | N | before | after | cap |
|---|--:|--:|--:|--:|
| `spawn_await_loop` | 2M | 464.6 MB | 11.7 MB | 48 MB |
| `spawn_await_str_loop` | 2M | 621.8 MB | 12.1 MB | 48 MB |
| `select_loop` | 1M | 238.2 MB | 12.1 MB | 48 MB |
| `str_loop` | 2M | 1274.1 MB | 10.1 MB | 48 MB |
| `gen_instances` (the enclosing `while`; S4's instance scope not yet) | 200k | 136.3 MB | 10.2 MB | 32 MB |

Teeth: the S2a binary (no rewind emitted — a neutered rewind) dies with
the cage's 137 on all five; forcing every `while` ELIGIBLE in the compiler
makes 9 of the 10 `scope_rewind_declines_*` programs report
heap-use-after-free under an ASan `velo` (the tenth, `scalar_append`, pins
§3.3's NATIVE-only arena-growth clause: a VM list's item array is
`realloc`ed, not pooled, so it is clean on the VM by design). The
`SCOPE_MARK` carries no source position, so the loop's top label keeps
opening its own position-table row and debugger stepping is unchanged. The S1 hand-off "a future cell released by the rewind
never touches a rewound result value" holds by construction since S2a: a
release reads only the cell's `result_storage`/`result_region`, never its
payload, and the payload points into the cell's own holder until the
first await replaces it. Found on the way (pre-existing, native): a
labelled `continue outer` from an inner loop, in an outer body that also
holds a `defer` and a `with Domain()`, makes `--emit-c` fail with "named
break/continue target does not resolve to an enclosing loop" (the VM runs
it); the parity case therefore used an unlabelled `break`. Fixed by gitea
#394 (the park-free inner loop lowers resumably, so the jump takes the async
walker's own defers -> joins -> rewinds -> goto edge); `scope_rewind_vm_edges`
now takes the labelled `continue outer` on odd passes and the unlabelled
`break` on even ones.

**S3 landed (gitea #228, 2026-10-09): the NATIVE loop-iteration scope.**
One named predicate, `cg_loop_rewinds(cg, task, loop, futures_in_scope)`
(codegen_stmt.c, doc in codegen_internal.h), is the C backend's only reader
of `velo_lang_scope_value_escapes`; it answers a `CG_SCOPE_REWIND_ARENA` /
`_FUTURES` bit set (0 = no rewind), and is 0 for a generator body (its step
machine threads the CONSUMER's arena — S4's instance scope), for a function
with nothing to rewind (no arena in the program, no future pool in scope —
which keeps every such program byte-identical), and for a task the
recording check never stamped. Its four readers: the sync WHILE and FOR arms
(codegen_stmt_lower.c), `emit_async_loop`, and the async struct emitter; the
BREAK/CONTINUE lowerings read the answer cached in their loop frame
(`sync_loop_ctx.rewind`/`amark`, `loop_ctx_t.rewind`/`amark`/`fmark`), never
the predicate, so an edge and its loop cannot disagree. The emission:

- **Sync** (a real C loop — in a sync task, a helper or method body, or a
  park-free loop inside an async run_fn): a C local `velo_arena_mark_t
  velo__amarkN = velo_arena_mark(velo__arena);` once, right before the C
  loop opens — for a `for`, AFTER its iterable is evaluated (inside
  `lower_native_loop_open`, before each of its seven `for (` headers; a
  comprehension's reuse of that function passes no mark), for a `while` in a
  block of its own; `velo_arena_rewind(velo__arena, velo__amarkN);` at the
  fall-through tail (after the body's defers and the `cont` label a
  multi-level `continue` lands on, before the C advance), before every raw
  `continue;` and `break;` (after the defers), and before a multi-level
  `goto` for every level the jump leaves, innermost first — the target's own
  too for `break`, not for `continue` (its `cont` label precedes the
  target's tail rewind). A sync loop never parks, so it never rewinds the
  future pool.
- **Async** (a COOP or PARK loop, `emit_async_loop`): the marks are
  PERSISTED task-struct fields `velo__scopeN_amark` / `velo__scopeN_fmark` (N =
  the loop's preorder ordinal in the task body, `cg_scope_loop_ordinal`, so
  the struct emitter — which declares them for exactly the loops
  `classify_async_stmt` sends to `emit_async_loop` that the predicate admits
  — and the run emitter agree), set once after the loop's setup and before
  its pre-guard (a resume lands past them); the pass ends at the `_cont`
  label, after the body's defers and before the advance and back-edge, with
  `velo_arena_rewind` then `velo_lang_future_pool_rewind` (settled-only, an
  owner's pool only); the BREAK/CONTINUE arm emits, after its defers and
  Domain joins, one rewind per level left (innermost first; the target's own
  for `break` only — a `continue` reaches the target's `_cont`), then its
  goto. Edge order on every exit: defers -> Domain joins -> rewinds -> jump.
- **`select`**: an arena rewind never touches a region (a select loser's
  result region lives in its cell until the cell's last release), and the
  future rewind is settled-only, so a loser still running is KEPT above the
  mark and released by the first pass's rewind after it settles
  (`scope_rewind_native_select_loser`: a two-arm select per pass whose 1 ms
  loser is never awaited; each pass first sleeps 3 ms, so every rewind
  releases the previous pass's settled loser and this pass's winner and keeps
  this pass's pending loser — logged in review as `before=3 after=1` each
  pass; without the sleep all six passes ran inside the loser's 1 ms and the
  Domain-end pool free, not a rewind, released them).
- **A pass that mints nothing pays nothing.** An eligible loop whose pass
  provably puts nothing in the arena — a CLOSED allow-list walk inside
  `cg_loop_rewinds` (`velo_lang_scope_mints_nothing`, escape_mints.c,
  shared with the CALL scope since gitea #1160): word literals and
  operators, binding reads, word elements of a list/Array/Tensor read or
  stored at an existing index, `len`/`range` and `int`/`float`/`abs`/`min`/
  `max` of words, word `return`s, nested `while`s and `for`s over a range or
  a bound list — gets no arena mark and no rewind. Review measured the
  unconditional rewind at 2.7–3x on such loops (an opaque out-of-line call
  per pass blocks register promotion and vectorisation: a 400M-pass int loop
  0.43 s vs 0.14 s, a 700-cube `List[int]` matmul 0.38 s vs 0.14 s, Release,
  `-O2`); with the walk both probes emit C byte-identical to the S2b binary's,
  so the cost is zero, and `examples/matmul.velo` keeps a rewind only on
  `show`'s string-building outer loop, once per monomorphized clone
  (`nqueens`, `bubblesort`: none). A wrong "mints
  nothing" could only skip a rewind (a leak), never free a live value.
  The exit plan asks the same walk for every loop, with the CALL scope's
  rule for user calls (a call of a task that leaves nothing counts as
  nothing): `velo_lang_loop_scope_mints_nothing` in `ep_on_loop` gives such
  a loop no ITERATION scope on BOTH backends, for a task that parks nowhere but at a coop
  loop's per-pass yield (`velo_lang_task_may_park_beyond_coop`; a parking
  task's native pass also rewinds the futures it makes, and a loop holding a
  coop loop never qualifies).
  A word store that grows a named container (`xs.append(i)`, `s.add(i)`,
  `d[k] = v` over words) counts as nothing too: the container was made
  before the scope, so its growth is kept whether or not the pass rewinds,
  or by the scope, whose making already mints; such a loop takes no
  long-lived region.
  The CALL form also lets a task's returned `str` be its one mint (a str
  index or a two-operand concatenation over reads, returned directly or
  bound once by a top-level LET): the caller's scope owns the value, so the
  call takes no mark and carries nothing.

Not rewound natively in S3 (each a leak class, never a wrong free — an edge
that skips its rewind leaves that pass's garbage for the next rewind to the
same loop-entry mark): the recv-loop shape (`while …: x = recv(ch); …`,
`emit_async_recv_loop`), loops in generator bodies (S4), and the
`return`/`fail`/`!`/cancel edges (by design, §2.2). Measured native peak RSS, Debug,
the S2b binary (`046e6ac5`) -> S3, `tools/rss_pin.sh`'s fixtures:

| fixture | N | before | after | cap |
|---|--:|--:|--:|--:|
| `spawn_await_loop` | 2M | 2.9 MB | 2.9 MB | 48 MB |
| `spawn_await_str_loop` | 2M | 3.2 MB | 2.6 MB | 48 MB |
| `select_loop` | 1M | 197.5 MB | 2.7 MB | 48 MB |
| `str_loop` | 2M | 455.1 MB | 1.7 MB | 48 MB |
| `gen_instances` (the enclosing `while`) | 200k | 45.7 MB | 1.9 MB | 32 MB |

The native arm of `tools/rss_pin.sh` follows `perf_smoke_run.sh`'s recipe
(caged emit, the driver appended, `codegen_parity.cflags`, linked against
`<libdir>`'s `libvelo_*.a`, run under the fixture's cap; the driver's own
result line is dropped before the `rss-expect` comparison), and every
fixture now names `vm native`. `codegen_parity_asan` also runs every
`scope_rewind_*` case of `tests/lang_cases/codegen/` instrumented
(extracted to files by `tools/extract_cases.sh`, velo_case's own block
boundaries). Pins: `test_codegen_scope_rewind_native_emission` (squashed-text
ORDER pins — the sync mark after the iterable, a rewind immediately before
every raw `continue;`/`break;`, `break outer` = inner then outer then goto,
`continue outer` = inner only, the defer before the rewind, the async fields,
marks, `_cont` rewind and both breaks, the select loser's future rewind, six
marks across the block contexts, one mark around a lazy `for`, and NO mark
for four declined loops) and the five `scope_rewind_native_*` parity cases.
Teeth (scratch copies): neutering the native rewind to a `(void)` of the
mark kills the `select_loop`, `str_loop` and `gen_instances` native arms
with 137 (the two `spawn_await_*` native arms stay flat by design — the
per-binding recycle); forcing the predicate ELIGIBLE on the corpus's `as
scope` loops makes all 10 `scope_rewind_declines_*` programs report
`use-after-poison` natively under ASan (`scalar_append` included — the
native-only arena-growth clause) and 9 of 10 `heap-use-after-free` on the
ASan VM (`scalar_append` is clean there by design); dropping the rewind
before a raw `continue;` fails the emission pin. `--emit-c` is
byte-identical to the S2b binary over 2708 programs (every example, app,
module — `--emit-c` and `--emit-module` — rss fixture and every `codegen`/
`parity`/`eval` case) when `cg_loop_rewinds` is forced to 0, so every
difference the slice makes is a loop it rewinds; with it live, 426 of the
2692 `--emit-c` programs differ, each emitting a mark, and the 2266 that do
not differ emit none (plus 11 of the 16 `--emit-module` units). The eleven
checked-in `modules/*/*.gen.c` units with an eligible loop were regenerated
(`check_gen_fresh.sh --fix`; `vhello` has no checked-in unit). Naming row R77.

**S4 landed (gitea #228, 2026-10-09): the generator-INSTANCE scope on both
backends, plus the two native residues S3 left.** One question per backend
asks the predicate's `VELO_LANG_SCOPE_INSTANCE` kind of a `for` whose
iterable is a lazy generator pull: `instance_rewinds` in `compiler.c`,
`cg_instance_rewinds` in `codegen_stmt.c` (doc in codegen_internal.h).

- **VM** (the lazy arm of the FOR case): `SCOPE_MARK d` (d = the level the
  loop is about to occupy) BEFORE the receiver, the bound arguments and
  `GEN_MAKE`, so the arguments, the instance's unyielded garbage, its
  yields and the body's temporaries all sit above the mark; ONE
  `SCOPE_REWIND d` at the loop's end, where exhaustion (`GEN_NEXT`
  released the instance) and every `break` of the loop (`GEN_FREE`, then
  the jump) land. A `break`/`continue` that LEAVES the level for an outer
  target emits, in the per-level structural cleanup, the level's `GEN_FREE`
  and then its rewind (`emit_scope_leave_rewind`); a `continue` of the
  lazy loop itself stays in the instance and rewinds nothing.
  **Retention class (b) is fixed**: a `return` or `fail` statement now
  emits, BEFORE its value is compiled, the same per-level cleanup a `break`
  to the outermost enclosing lazy level would (`GEN_FREE` per lazy level,
  the `POP`s of an indexed level between them, innermost first —
  `emit_return_gen_frees`; nothing when no enclosing loop of the frame is a
  lazy pull, so every other program's bytecode is unchanged). No rewind on
  those edges (§2.2). Under a debugger the rewind is a no-op, as S2b's.
- **Native** (the sync C loop `lower_native_for` lowers a lazy pull to —
  a parking body declines the program, so an instance is never an async
  loop): `velo_arena_mark_t velo__amarkN = velo_arena_mark(velo__arena);`
  as the FIRST statement of the instance's block (before the state struct
  and its argument fill), and `velo_arena_rewind` after the C `for (;;)`
  closes — where exhaustion and a raw `break;` land — right before the
  block (and the instance struct) ends. The loop's `sync_loop_ctx` frame
  caches the answer (`inst_rewind` / `inst_amark`), and
  `lower_sync_edge_rewinds` emits the instance rewind for every level a
  break/continue LEAVES and for a multi-level `goto <brk>` that targets the
  lazy loop (its label sits after the block); a raw `break;`/`continue;` of
  the lazy loop carries none. Arena only — no future pool: the loop never
  parks.
- **Edge order** on every break/continue edge that ends an instance: the
  defers (and, on the VM, the Domain joins the edge crosses) -> per level
  innermost first, the level's `GEN_FREE`/`POP`s and then its rewind -> the
  jump. The VM's `return` / `fail` edge is the deliberate exception: its
  `GEN_FREE`s/`POP`s run FIRST, before the value is compiled and before the
  defers (a statement position holds no other operand-stack residue, and
  nothing the value or a defer reads lives in the husk — the same argument
  that lets code after a `break` read the loop variable), and it rewinds
  nothing.
- **A fallible pull is an instance scope since gitea #910.** Its failed exit
  carries an error value the instance minted out of the statement, so only
  the clean exits rewind: on the VM the exit target stays the propagate guard
  and `SCOPE_REWIND` sits on the guard's fall-through; natively the end
  rewind sits after the propagate path. A `!` in the loop's BODY still
  declines (the `propagate` clause).
- **Residue 1 lifted — loops inside a generator body, natively.**
  `cg_loop_rewinds` / `cg_instance_rewinds` no longer exclude
  `is_generator`: a loop whose pass yields is declined by the predicate
  (yield-in-scope), and the step machine lowers a yielding loop itself
  without asking; a yield-free loop or instance runs inside ONE step call
  (or one eager-collect call) and rewinds there. (The VM asked for
  generator bodies since S2.)
- **Residue 2 lifted — the recv loop** (`while …: v = recv(ch); …`,
  `emit_async_recv_loop`): a persisted `velo__scopeN_amark` (declared by
  `emit_async_scope_mark_fields` for `CG_STMT_LOOP_RECV` too, asked with
  `futures_in_scope = false` on both sides — the tail mints no future),
  taken once BEFORE the pre-guard (the resume label is also the back-edge
  target), and the rewind after the tail's defers, right before the back
  edge (handed over through `cg->recv_loop_amark`). The gate admits no
  break/continue of this loop and no return in its tail, so the back edge
  is the pass's only exit.

Measured peak RSS, Debug, this desktop, the S3 binary (`bf39fd1a`) -> S4
(`tools/rss_pin.sh`'s fixtures; the outer `while` of the three
`gen_instance_*` fixtures appends to an outer list, so it is DECLINED and
only the instance boundary reclaims — S4's effect measured independently of
S2/S3's loop rewind, which already flattened `gen_instances`):

| fixture | N | VM before | VM after | native before | native after | cap |
|---|--:|--:|--:|--:|--:|--:|
| `gen_instance_only` | 200k | 136.0 MB | 10.5 MB | 45.5 MB | 1.7 MB | 32 MB |
| `gen_instance_break` | 200k | 163.4 MB | 10.3 MB | 57.7 MB | 1.7 MB | 32 MB |
| `gen_instance_return` (retention (b)) | 200k | 1334.4 MB | 10.0 MB | 1.7 MB | 1.6 MB | 32 MB |
| `gen_body_loop` (residue 1) | 1M | 10.2 MB | 10.2 MB | 173.2 MB | 1.7 MB | 32 MB |
| `recv_loop` (residue 2) | 300k | 13.5 MB | 13.9 MB | 55.5 MB | 5.8 MB | 32 MB |

(`gen_instance_return`'s native arm and the VM arms of the two residue
fixtures were flat already — the native instance is a C local, and the VM
rewound those loops since S2; they guard against regression, not S4.)

Pins: `test_vm_scope_rewind_instance_bytecode` (the exact op string
`M1GPFJPFR1JPJPJR1J` — M1 before GEN_MAKE, `continue outer` = defer, F,
R1, jump, `break` = defer, F, jump, a `continue` of the lazy loop rewinds
nothing, one end R1 — plus a jump-TARGET check that every break of the lazy
loop lands ON that end rewind, and `first_len`'s `M0GM1M2GFXXFJR2R1JJR0`:
a `return` three loops deep frees both instances and pops the indexed
pair, rewinding nothing); `test_codegen_scope_rewind_instance_emission` and
`test_codegen_scope_rewind_residue_emission` (the mark opens the instance
block before its argument fill; the end rewind after the C loop; `break
outer`/`continue outer` rewind before their gotos, after the defer; no
rewind before a raw `break;`/`continue;` of the lazy loop or on a
`return`; no instance mark for any declined instance; the recv loop's mark
before its pre-guard and its rewind right before the back edge, after the
tail's defer; the generator body's marks in BOTH lowerings, none for its
yielding loop); the parity cases `scope_rewind_instance_{edges,stateful,
return,nested,label_edges}`, `scope_rewind_native_{gen_body,recv_loop}`, and the
declines corpus `scope_rewind_instance_declines_{retained_yield,abandoned,
nested,outer_append,outer_method}` (the fallible row became the eligible
`scope_rewind_instance_fallible{,_labels,_async}` in gitea #910) and
`scope_rewind_declines_gen_yield_loop` (each also a `test_lang_escape` row
with its rule id; `codegen_parity_asan` runs all of them instrumented).

Teeth (scratch copies): neutering the instance rewind on both backends kills
the `gen_instance_only` and `gen_instance_break` arms of BOTH with 137;
dropping `GEN_FREE` on the return edge kills `gen_instance_return`'s VM arm;
restoring the generator-body exclusion kills `gen_body_loop`'s native arm,
and neutering the recv-loop rewind `recv_loop`'s; landing the VM's `break`
past the end rewind kills `gen_instance_break`'s VM arm AND fails the
jump-target pin, and dropping the native instance rewind on a `break`
edge fails the emission pin ("break outer rewinds the instance"), and
(review) making `continue scope` from a nested loop rewind the instance it
stays in fails `scope_rewind_instance_label_edges`' emission pin — on its
own that mutation was a SILENT wrong answer natively (the stateful
generator's reclaimed `prefix` bytes are re-allocated before they are read,
so ASan cannot see it). Forcing
every INSTANCE scope ELIGIBLE made all five escaping declines cases report
`heap-use-after-free` on the ASan VM and `use-after-poison` natively, and
the fallible one tripped a loud fence on both (both gone since gitea #910:
that row is the eligible `scope_rewind_instance_fallible`); forcing generator-body loops
eligible natively makes `scope_rewind_declines_gen_yield_loop` report
`use-after-poison` (its eager collect); a planted per-ELEMENT rewind under a
lazy pull (the lazy-pull clause removed, a mark at the loop top) makes
`scope_rewind_instance_stateful` report `heap-use-after-free` on the ASan
VM — §2.3's stateful-generator hazard, while the stateless
`scope_rewind_instance_edges` stays clean. `--emit-c` is byte-identical to
the S3 binary over 2711 programs and 16 `--emit-module` units (stdout,
stderr and exit status) with the three S4 readers forced off; live, 76
programs differ and each emits more marks. No checked-in `.gen.c` changed.
An int-only generator's instance still pays one mark/rewind per INSTANCE
(no `scope_node_mints_nothing` skip — the cost is per instance, not per
element, and the generator body is a call the closed walk cannot see into).
Naming row R78.

**What this is for.** Two recorded residues share one shape: memory a task
mints inside a scope — a loop iteration, a generator instance — is held
until the TASK ends, because every pool and arena in the language is
task-lifetime. (1) The VM's future pool grows one cell per `spawn`+`await`
iteration until the task's `vm_state_fini`; (2) a generator instance's
unyielded garbage lives in the consuming task's pools/arena until that task
ends. The USER RULING (2026-10-03, #228): this is the first concrete step of
#339 — scoped rewind at exactly TWO boundaries, a loop iteration and a
generator instance; sound BY CONSTRUCTION (rewind only when the scope
provably lets nothing escape: no send, spawn, return, append/insert into an
outer container, assignment of a by-reference value to an outer binding;
any doubt = no rewind); the escape check written so #339 can generalise it
to arbitrary scopes; both backends; an absolute peak-RSS pin of the
`perf_smoke_run` class. Those points are SETTLED and this document keeps
them settled; the `DEC-SP-n` items are the choices the ruling left open.

The second ruling this must respect (2026-10-09, #154 option A): active
`defer` blocks run when a task is CANCELLED (landed, gitea #154), on both backends. §4.1
states how a scoped rewind interacts with that.

---

## 0. Headline (the recommendation in one page)

1. **One predicate, two consumers, both backends.** A new module
   `src/velo/lang/escape.c` exports ONE function,
   `velo_lang_scope_value_escapes(program, task, scope, kind, why)`, which
   answers "can a by-reference value minted inside this scope be reached
   after the scope exits, or can anyone else mint into this task's storage
   while the scope is open?" for a SCOPE node (today: a loop body = one
   iteration; a `for`-over-generator statement = one instance). Written
   over the checked AST's `rtype` kinds (not codegen ctypes) so the VM
   compiler and the C backend read the SAME verdict (§3). Its doc comment
   lists every reader (CLAUDE.md's named-predicate rule). The existing
   per-BINDING gate `binding_value_escapes`
   (`src/velo/lang/codegen_gate.c:8111`) stays what it is — the region
   SLOT's gate, a native-only mechanism — and §3.5 says how #339 can fold
   it in later.

2. **The mechanism is mark/rewind on the task's existing pools; nothing new
   is allocated.** Every VM value pool is already `{items, count, cap}`
   (`include/velo/lang/string.h:58-62` and ten siblings); a mark is `count`,
   a rewind frees `items[mark..count)`. The native task arena already has
   `velo_arena_mark`/`velo_arena_rewind` (`include/velo/arena.h:195-224`)
   and the task struct already persists state across parks. The mark is
   taken ONCE at loop entry and every iteration's exit edge rewinds to it
   (§2.1). The future pool gets `velo_lang_future_pool_rewind` (one copy in
   `future_pool.c`, used by BOTH backends) that releases only cells past
   the mark that are SETTLED (`VELO_FUTURE_FULFILLED`/`_FAILED`,
   `include/velo/future.h:67-69`) and keeps the pending ones ABOVE the mark
   so every later pass re-examines them — which is what makes the native
   `select` shape (182 MB / 1M iterations today, §1.1) reclaimable without
   a static settledness proof, losers included.

3. **The emission point is the iteration's EXIT EDGES, after that
   iteration's defers.** Rewind at the bottom, on `continue` (the sync C
   backend lowers `continue` to a raw `continue;`, so the rewind is emitted
   before it, not at a label), on `break` (every loop level a labelled edge
   leaves, innermost first), never on `return`/`fail`/`!`/the cancel edge
   (task end frees everything, after #154's defers have run — §4.1). A
   scope whose subtree contains a `yield` is NEVER eligible: a yield hands
   control to the consumer, which mints into the same pools/arena the
   scope would rewind (§3.2's suspension clauses).

4. **A generator instance is reclaimed as the `for` statement that drives
   it** (§2.3): the instance already mints into the consumer's pools/arena
   (`vm.c:2295`; `codegen_stmt.c:811-815`), so the statement scope's rewind
   frees its unyielded garbage AND its yielded values together, when nothing
   the loop produced escapes. No private instance pools, no copy at yield;
   §8 DEC-SP-3 offers the pre-aliasing private-pool model as the
   alternative and says why it comes second.

5. **The pin is absolute, on BOTH backends, and separate from the runaway
   smoke:** `tools/rss_pin.sh` (ctest `scoped_pools_rss`) runs a fixed list
   of residue programs under `velo_memcap_run_capped` with a PER-PROGRAM
   cap set at roughly 2x the post-fix measurement and far under today's
   (§5). Teeth are stated PER ARM: a neutered rewind is a cage kill (exit
   137) on every arm that grows today; and because a native arena rewind
   only moves a cursor, S0 adds ASan poisoning of the rewound range so a
   missed escape is a reported use-after-free rather than a silent stale
   read (§5.1).

6. **Honest scope.** What this does NOT reclaim, by design: a scope the
   predicate declines (a value appended to an outer list IS live); handle
   pools (files/sockets/channels/closures — a scope minting one is
   declined, §8 DEC-SP-5); the eager-collect generator form; the per-element
   garbage of a stateful generator inside its own `for` (§2.3); any scope
   that awaits a future minted OUTSIDE it (`await-outer-future`; the
   broader parks-with-pending-child decline was deleted when S2a moved the
   VM's child-result copy to the await). Each is named
   as #339 residue in §7.

---

## 1. Survey — what is measured and how it works today

### 1.1 Measurements at `80eeaba0`

Probe programs are in the lane's scratch (`sa_*.velo`, `gi_*.velo`,
`str_loop_2m.velo`; the shapes are spelled out in §5's pin list). Peak RSS
is `/usr/bin/time`'s `%M` inside the cage.

| shape | N | VM peak | native peak | per iteration (VM / native) |
|---|--:|--:|--:|---|
| startup floor (`print(0)`) | — | 9.8 MB | 1.9 MB | — |
| `h = spawn w(i) inside d; v: int = await h` | 200k | 49.7 MB | 2.9 MB | |
| same | 2M | **391.5 MB** | **2.9 MB** | 190 B / 0 |
| same, `-> str` child, `v: str = await h` | 2M | 517.4 MB | 2.9 MB | 254 B / 0 |
| two spawns + two awaits per pass | 1M | 393.1 MB | 2.9 MB | |
| `select: case v = await h:` per pass | 1M | 201.6 MB | **182.1 MB** | 192 B / 180 B |
| `for w in words(i): total += len(w)` (3 strs minted, 1 yielded) | 20k | 22.0 MB | 5.7 MB | |
| same | 200k | **135.7 MB** | **45.2 MB** | 632 B / 219 B |
| plain loop: `s = f"…"; t = s + "-x"; u = t + "-y"` | 2M | **1274.9 MB** | **454.3 MB** | 632 B / 226 B |
| futures appended to a list, awaited after the loop | 200k | registry full at ~65k live children | declined natively | |

Three findings the issue text does not contain:

- **Residue 1 is VM-ONLY on current master.** The issue's "2M iterations =
  361 MB" reproduces on the VM (391 MB here) but the native binary is FLAT
  at 2.9 MB: the C backend already recycles an awaited, consumed cell at the
  await (`velo_lang_future_recycle`, `src/velo/lang/future_pool.c:48-62`,
  emitted by `emit_await_future_recycle`,
  `src/velo/lang/codegen_async.c:4316-4330`, under the syntactic gate
  `future_binding_recyclable`, `:4286-4299`; `examples/async_await_loop.velo`
  documents it). The VM path "NEVER recycles"
  (`include/velo/lang/future_pool.h:17-19`). The one native shape that still
  grows is a future mentioned under a `select` — the gate returns on
  `VELO_AST_SELECT` (`future_slot_census`, `codegen_async.c:4206`) because a
  select-multiplexed cell may be a pending LOSER the child still borrows.
- **Residue 2 reproduces exactly as filed** (137 MB vs 58 MB filed; 136 vs
  45 here) and its per-instance cost (632 B VM / 219 B native) is the same
  per-ITERATION cost as a plain string-minting loop, because on both
  backends the instance mints into the consumer's storage.
- **The plain loop is the largest residue of the three** and is #339's
  literal shape. It is the SAME boundary (a loop iteration) and, as §3
  shows, the same predicate as residue 1, so §8 DEC-SP-2 asks whether #228's
  loop slice reclaims it too. Measured: 2M iterations of three temporaries
  costs 1.27 GB on the VM.

The list-of-futures row is a useful negative: a loop that keeps its futures
past the iteration is bounded by the task registry long before the pool
matters (`velo__nursery_spawn: registry full; child dropped`, then
`cannot spawn: the scheduler refused the child`), and the native await gate
takes only a bare name or an inline spawn (`codegen_gate.c:3250-3261`), so
that shape never reaches native emission.

### 1.2 The future pool

- One pool per TASK, not per Domain: `velo_lang_future_pool_t futures` is a
  field of `vm_state_t` (`src/velo/lang/vm.c:245`) and of every emitted
  async task struct (`codegen_async.c:1699-1703`, under
  `cg->native_has_futures`). The struct is a growable array of owned
  references (`future_pool.h:31-36`); `velo_lang_future_new` takes the
  reference and appends (`future_pool.c:26-46`); future VALUES only borrow
  the pointer (`future_pool.h:11-15`).
- **VM mint and consume:** `OP_SPAWN` mints at `vm.c:6872`, stores it as the
  child's `result_future` (`:6879`, field doc `:569-572` "Borrowed — the
  parent's future pool owns it and joins every child before it is freed"),
  pushes the value at `:6946`. `OP_AWAIT` (`:6949-6998`) parks until ready,
  consumes the stack slot (`:6988`) and reads the result (`:6995`) —
  nothing is released. The child settles at `lang_vm_child_finish`
  (`:8558`; break `:8605`, fail `:8607`, fulfil `:8659/:8664`). The ONLY free
  is `vm_state_fini` (`:2125`), reached at child finish (`:8699`), top-level
  DONE (`:8548`) and run teardown (`:9657`). `DOMAIN_JOIN` (`:7128-7192`)
  drains the innermost nursery and pops the scope but never touches the
  pool.
- **Native mint and consume:** `lower_native_async_spawn` mints at
  `codegen_async.c:2877-2895`; the child field is `velo__future`
  (`:1711-1714`); the child settles at its terminate (`:11572` on). The
  await reads the value in `emit_async_await_park_into` (`:5064-5167`) and
  recycles on every result arm (`:5099-5166`). The pool is freed at the
  slot-0 drain-join only (`emit_domain_drain_join`, `:9521`, free at
  `:9607-9611`, rationale `:9584-9606`: "the pools are per-TASK while the
  join is per-SCOPE"), at the implicit end join (`:11038-11044`) and at the
  terminate-phase cleanup join guarded by `velo__joined` (`:11394-11402`;
  "THE DELIBERATE LEAK" on an expired unwind budget, `:11338-11361`).
- **The recycle's soundness contract** (`future_pool.h:44-72`): callable
  once no one who could FREE the cell remains but the pool — after the
  await copied the result out (the child's last touch is its terminate-time
  fulfil/fail) and only for a cell no other binding aliases. SINGLE-CORE
  precondition: `future_resolve` reads `home_sched` AFTER its state store,
  so a multi-core awaiter freeing inside that window is a use-after-free.
  The C backend's driver is one core (`velo_cg_run_task`); the VM's engine
  is one core too (`vm.c:9562-9563`), and with an extern tier the steal
  domain is pinned to 1 (`:9569-9571`) so language tasks never leave core 0
  — the tier threads are the one multi-core producer and they hold their
  OWN reference across the resolve (`src/velo/core/extern_pool.c:363`).
  Both backends therefore satisfy the precondition today; §2.1 keeps it.
- Core lifetime: `velo_future_release` destroys an unadopted result region
  on the last reference and frees (`src/velo/core/future.c:97-122`); the
  ordering note at `include/velo/future.h:129-136` records that the emitted
  child borrows the pool's reference. States are PENDING / FULFILLED /
  FAILED (`future.h:67-69`); a `velo_promise_break` is a FAILED with an
  error code.

### 1.3 The VM's value pools, its spawn boundary and generator instances

- **Pools.** Thirteen by-value fields of `vm_state_t` (`vm.c:233-245`):
  list, array, struct, string, dict, set, chan, emit_ctx, range, file,
  socket, closure, futures. All the same `{T **items; size_t count; size_t
  cap;}` shape (`list.h:40-44`, `string.h:58-62`, `struct.h:44-48`,
  `dict.h:88-92`, `set.h:48-52`, `range.h:35-39`, `closure.h:37-41`,
  `array.h:133-137`, `file.h:59-63`, `socket.h:60-64`). Minting is
  alloc-then-append into the running `vm_state`'s own pools (there is no
  longer a separate "pull root": since #568 S6 a generator's frame runs on its
  consumer's `vm_state`, `docs/generators-design.md` §4.6, so no `vm_state`
  aliases another's pools; `VELO_OP_MAKE_STRING` mints a fresh copy per
  execution). Every compound records its minting pool in an
  `owner` field at offset 0 (`include/velo/lang/object.h:28`), which
  `lang_vm_owner` (`vm.c:1243-1275`) compares to detect FOREIGN values.
- **The only free is whole-pool, at task end:** `vm_state_fini`
  (`vm.c:2042-2151`, frees at `:2133-2150`), reached at DONE, run cleanup
  and TERMINATE (`:2036-2040`). A `CALL`/`RETURN` frees nothing from the
  pools — it marks/rewinds only the frame-locals arena (`locals_arena`,
  `:229-232`; mark `:528`, rewind `:7383`), which is the VM's one existing
  mark/rewind and the precedent for a per-FRAME, heap-resident mark that
  survives a park. No value pool has a partial free today; the nearest
  are `velo_lang_file_pool_drop` (last slot only, `file.c:106-120`) and the
  `*_pool_move` handle transfers (`socket.c:72`, `file.c:357`).
- **The spawn boundary: compounds are COPIED, `str`/`range`/handles are
  SHARED, and the result comes back when the CHILD finishes.** `OP_SPAWN`
  deep-copies only LIST/STRUCT/DICT/SET arguments into the child's pools
  (`vm.c:6859-6861`: `continue; /* scalar / str / range / handle: share */`;
  the copy itself is `lang_cow_value` -> `lang_value_deepcopy`, whose
  STRING arm at `:1750-1761` is reached only for a str NESTED in a copied
  compound). The child therefore BORROWS a top-level `str`/`range`/handle
  argument out of the parent's pools "on the stated ground that the parent
  outlives it" (`:8074-8078`) — the same sharing native does for `str`
  (§1.4), so a scope-minted `str` or `range` handed to a spawn is an escape
  on BOTH backends. The child's compound RESULT is deep-copied into the
  PARENT's pools inside `lang_vm_child_finish` (`:8654`,
  `lang_value_deepcopy(vm_pools(ch->result_pools), …)`), i.e. at the moment
  the child finishes — which can be WHILE THE PARENT IS PARKED inside a
  scope. That makes the child an ASYNCHRONOUS writer into the parent's
  value pools; §3.2's third suspension clause and DEC-SP-10 exist because
  of it. A child-owned future/chan cannot escape in a result
  (`reject_conduit`, `cow_map_t` `:1293`; `:1834-1846`). A by-ref `send`
  deep-copies into the channel's own holder (`chan_byref_copy`, `:1958`;
  `chan_holder_t` `:1873-1920`). Natively a child's result lives in a
  REGION the owner adopts at the await, never in the arena — so this one
  hazard is VM-only.
- **A generator instance is a frame its consumer pushes (#568 S6).**
  `gen_mint` mints a `velo_lang_gen_t` RECORD -- the closure header words
  `{owner; layout; fn}`, the resume pc, the spill count, the instance's own
  delegation `kids`, and the frame block itself -- not a sub-VM, so there is
  no `pool_owner` / `vm_pool_root` aliasing line: the generator body runs on
  the CONSUMER's own `vm_state` (`gen_run` pushes the frame, restores the
  spilled operand span, and re-enters the dispatch loop with `gen_floor`
  raised; `GEN_YIELD` spills the span and pops the frame), so what it mints
  lands in the consumer's pools directly, arguments are shared not copied,
  and a yielded value is handed out with no copy. The retention consequence
  of the old aliasing model is unchanged in kind: while a generator is
  suspended at a `yield`, the CONSUMER mints into the same pools -- a loop
  INSIDE a generator body cannot rewind across its own yield (§3.2's
  suspension clauses). What changed is the record's own lifetime:
  `gen_release` unlinks it and returns it to the minting `vm_state`'s
  per-chunk free list (`VELO_GEN_FREE_MAX` 8, the rest freed), called from
  `GEN_NEXT`'s DONE arm and `GEN_FREE` (which the compiler emits for a
  `break` out of a lazy loop); the fini reaper releases stragglers, so a
  `return` out of the loop (no `GEN_FREE`) holds the record until the
  minting `vm_state`'s fini -- for a `CALL` frame, task end (retention class
  (b) below), now a ~240 B record instead of a ~68 KB sub-VM
  (generators-design §4.6 has the measurements).
- **The pre-aliasing model** (`git log -S'alias' -- src/velo/lang/vm.c`:
  e9b82f92 "lang: generator instances alias the consumer's pools", lazy
  generators slice 3a): private instance pools + `lang_value_deepcopy` of
  each yielded value into the consumer's pools, freed at the instance's
  exhaustion. It was replaced because a sub-VM with its OWN pools made the
  consumer's values FOREIGN, so a mutation through a shared argument forked
  a COW copy (review Blocker B3; `typecheck_decl.c:3007-3012` records the
  argument-borrow rules that briefly guarded this and were LIFTED by
  aliasing). The 30 MB figure (with 137 MB / 58 MB, in `gen_mint`'s doc comment) is that model's.

### 1.4 The native task arena, regions and generators

- **One `velo_arena_t` per TASK**, in the task struct: sync tasks
  `codegen_stmt.c:5446-5450` ("per-run arena that owns every struct value;
  bulk-freed on terminate"), init `:5651`, alias `:5654`, fini at
  `velo__terminate` `:5903`; async tasks `codegen_async.c:1920-1925`,
  init inside the `velo__started` block `:10121-10133`, fini `:11664-11678`
  (guarded by `velo__started` and, for an owner, `velo__joined`). Sync
  helper functions THREAD the caller's arena (`codegen_internal.h:595-600`),
  so a helper's mints — and a helper's GROWTH of a caller's container —
  land in its caller's task arena. Every by-ref value is a `velo_cgalloc`
  into it (`include/velo/lang/cgobj.h:104-112`): string literals per
  evaluation (`velo_cgstr_lit`, `:415-421`), `velo_cgstr_dup` (`:441-447`),
  `velo_cgstr_concat` (`:463-469`), lists (`:209-220`), `split`'s elements
  one `velo_cgstr_lit` each (`:1365-1380`) — and CONTAINER GROWTH:
  `velo_cglist_i64_append` allocates a NEW items block in the arena
  (`:259-268`); `velo_cgdict_set` (`:1712` on) grows both key and value
  blocks in the arena AND stores the KEY POINTER itself. Those two facts
  are load-bearing for §3.3: appending a SCALAR to a list minted BEFORE a
  scope, or inserting ANY key into an outer dict, allocates AFTER the
  scope's mark. (`cgobj.h:12`'s "per-slice arena" wording is stale — the
  emitted code uses the task-lifetime arena; S5 fixes it.)
- **The arena's mark contract.** `include/velo/arena.h:195-206`: a mark
  is "a stack-discipline scratch scope inside a single run_fn … must not
  straddle a yield / return to the scheduler". That is the API's own text,
  written for the per-scheduler scratch arena; for a TASK-OWNED arena a
  mark may legally straddle a park ONLY because no other allocator can
  touch that arena while the task is parked — true once §3.2's suspension
  clauses exclude the one case where another party does (a generator's
  consumer). S0 amends the header to say so. Mark/rewind exists in
  production once: the `@export` entry wrapper marks the library arena
  before the call and rewinds after copying the result out
  (`codegen_stmt.c:11543-11548`, `:11930-11937`, the `cgexport.h` rule-4
  "everything the call built dies here"). `docs/arena.md:132-150` still
  says "no production consumer" — stale, S5. **A rewind frees nothing and
  poisons nothing** (`src/velo/core/arena.c:145-164`: cursors reset, chunks
  kept, no `malloc`/`free`; no ASan annotation anywhere in `arena.c`), so a
  read through a rewound pointer is a SILENT stale read under ASan today —
  §5.1's native teeth depend on S0 adding the poisoning.
- **Regions** (`include/velo/region.h:33-44`, BUILDING -> SEALED ->
  ADOPTED): a by-ref spawn ARGUMENT is snapshotted into `<param>___I___rgn`
  (`param_needs_arg_region`, `codegen_async.c:2213-2217`, "FOUR SITES, ONE
  SET" `:2202-2212`); a by-ref await/select/recv RESULT arrives in a region
  the owner adopts into either the per-binding SLOT `<name>___I___brgn`
  (`binding_region_name` `:2231-2243`; adopt-and-destroy-previous
  `:4836-4863`) when `binding_value_escapes` admits the binding, or the
  `velo__regions` pool freed at terminate (`:4864-4867`, `:11713-11733`).
  `include/velo/lang/region_pool.h:9-49` carries the measured split: an
  admitted binding is FLAT in N (2 live regions), a declined one LINEAR
  (~590 B per crossing). A `str` spawn arg is SHARED, not copied
  (`byref_copy_kind` with `copy_str=false` for E1,
  `src/velo/lang/codegen_cross.c:67-82`; `docs/crossing-table-design.md:81-
  83`), which is why `spawn_consumes_binding_safely` (`codegen_gate.c:8071-
  8100`) treats a str handed to a spawn as an escape. Which spawn/send
  argument classes COPY and which SHARE is the crossing table's business
  (`cg_cross_classify`, `codegen_cross.c:122-168`; `byref_copy_kind`
  `:77-120`, `ARG_COPY_NONE` = shared, e.g. an `@extern` handle struct) —
  §3.2 keys its spawn/send sinks on that classification, never on the
  language kind alone.
- **Generators** lower twice from one AST (`codegen_async.c:11829-11847`):
  a lazy step machine `velo_gen_<g>_step(state *, velo_arena_t *velo__arena,
  …, ELEM *out)` (`:13140-13161`) whose instance is a C stack local in the
  consuming loop's block (`lower_native_for`, `codegen_stmt.c:831-833`;
  "the instance dies with the block (its by-ref yields live in the threaded
  arena, so a held element survives the loop)", `:811-815`), and a
  collecting function `velo_user_<g>` appending to `velo__gen_acc`
  (`codegen_stmt.c:3675-3690`). A `yield from` delegation instance is
  `velo_cgalloc`'d INTO THE TASK ARENA on each delegation entry
  (`codegen_async.c:12623-12671`) — retention class (c). The step function
  takes the CONSUMER's arena, so a generator body's own loop that rewinds
  across a `yield` would free what the consumer minted in between — the
  suspension clauses again.

### 1.5 The escape facts the compiler already computes

- **`binding_value_escapes`** (`codegen_gate.c:8111-8260`, section header
  `:7758-7773` "Per-binding region reclaim (option B)"): a parent-first
  walk over one binding NAME — "True if any use of @p nm under @p n can leak
  a pointer into nm's region past the next re-adopt". Consuming shapes it
  admits: a word-typed field read (`:8122-8130`), `nm == None`
  (`:8131-8143`), a `nm = rhs` kill (`:8144-8150`), `len()`, a `send` ONLY
  where the crossing classifier says the element is COPIED
  (`:8203-8216`, `cg_crossing(... VELO_LANG_CROSS_CHAN_ELEM ...).copy !=
  ARG_COPY_NONE`), `print` per argument (`print_arg_str_safe`, `:7925`), a
  user call whose return and other params are words and whose BODY proves
  the param safe (`call_consumes_binding_safely` `:8037`,
  `callee_param_safe` `:7871`, `receiver_call_consumes_binding_safely`
  `:7986`; depth cap `VELO_CG_ESCAPE_GATE_MAX_DEPTH 32`, `:7848`; option A,
  gitea #85), a spawn that DEEP-COPIES the arg (`:8151-8188`). Everything
  unrecognised escapes; `collect_slot_candidate` (`:8272`) seeds the visited
  stack with the task itself. Its regression floor is the
  `region_slot_declines_*` corpus in `tests/lang_cases`. **It answers a
  different question from §3's** — "is THIS binding's region borrowed past
  its next re-adopt" — and it is keyed on codegen ctypes (`ctype_of`), so it
  cannot be the VM's predicate as it stands. §3.5 reconciles the two.
- **The Domain escape-JOIN predicates** (`node_has_escape`,
  `codegen_gate.c:3085-3104`; `node_count_escape_joins`,
  `codegen_async.c:202-223`; the loop-control variants `:110-181`) are about
  EXIT EDGES out of a `with Domain()` body, not about values; they matter
  here only as the inventory of exit edges a scope has: return, fail, `!`,
  break, continue (`docs/lang/ref-11-where-it-s-going-the-vision-condense.md:418-421`).
- **Scoping is FLAT.** The checker's symbol table has no block scopes
  (`typecheck_derive.c:2613`); a binding first written inside a loop body
  survives the loop, carried as `maybe_unassigned` through `sym_merge`
  (`typecheck_internal.h:457`, `typecheck.c:6006`). The checker's loop
  stack records `boundary = tc->nsyms` at loop entry (`tc_loop_push`,
  `typecheck.c:16516-16546`), so "symbol index >= boundary" already means
  "first bound inside this loop" — `reject_parallel_outer_write`
  (`:5635-5651`) uses exactly that. **Consequence for §3:** "declared in the
  scope" is NOT a lexical fact. `if c: s = f"…"` followed by `print(s)` in
  the NEXT iteration reads the previous iteration's value, and `print(s)`
  AFTER the loop reads the last one. The predicate must prove a binding
  iteration-FRESH, the way `future_awaits_mint_paired`
  (`codegen_async.c:4241-4280`) already proves a future binding is minted
  EARLIER IN THE SAME STATEMENT LIST than its await.
- **Name-write set:** `velo_ast_subtree_writes_name`
  (`include/velo/lang/ast.h:1714-1724`, `src/velo/lang/ast.c:665-721`) is
  "the ONE definition of the language's name-write set" (LET, FOR var and
  its extra targets, COMPREHENSION var, CASE/PATTERN capture, ASSIGN to a
  bare IDENT), kept in sync with `collect_locals` (`codegen.c:2081-2091`).
  §3 reads it rather than re-listing the forms — every one of those forms
  can bind a FRESH value when its source is fresh (a `for p in s.split(",")`
  binds one freshly minted element per pass), so each is a write site the
  fresh-binding test must see.
- **By-ref classification at the language-kind level:**
  `velo_lang_chan_elem_is_byref` (`include/velo/lang/chan.h:44-66`: STRING,
  BYTES, LIST, SET, DICT, STRUCT, SUM, PROTOCOL, TUPLE) and the checker's
  `main_return_cannot_escape` list (`typecheck_decl.c:2961-2992`, which adds
  CHAN, RANGE, FILE, SOCKET, FUNC, FUTURE, ARRAY). §3 needs the UNION
  (everything that is a pointer into a pool/arena/cell), which is the
  second list.
- **#110 moves** are Socket/File spawn arguments only
  (`mark_moved_spawn_args`, `typecheck.c:13212-13282`); there is no move for
  str, containers or `send`. Not an escape fact; relevant only in that a
  moved handle is a handle, and handles are out of scope (DEC-SP-5).

### 1.6 Loops, defers and the cancel edge

- **VM loop shape** (`compiler.c:5348-5398` WHILE; `:5059-5136` FOR with the
  lazy pull `GEN_MAKE`/`GEN_NEXT`): `Ltop: <cond>; JIF Lend; <body>; [COOP_
  TICK]; JUMP Ltop; Lend:` with a `loops[]` context carrying
  `continue_target`, `break_chain`, `pop_on_break`, `entry_n_defers`,
  `gen_on_break`, `domain_depth`, label (`:159-190`). `compile_block` is a
  defer scope (`:5379`). A `break`/`continue` (`:5423` on) FIRST runs
  `emit_exit_defers` (`:4744`) once, down to the target loop's floor
  (`:5511-5513`), THEN the per-level structural cleanup — iterator pops,
  `GEN_FREE`, Domain joins — level by level (`:5532-5566`); a `continue`
  jumps to `continue_target` (`:5556`), which is `Ltop`. A `return`/`fail`/
  `!` inside a SYNC CALLEE ends the FRAME, not the task (`frame_return`
  rewinds that frame's locals mark, `vm.c:7375-7383`) — so a per-frame
  structure, not a task-global stack, is the right home for loop marks
  (§2.2).
- **Native sync loops:** a C `while`/`for` (`codegen_stmt.c:4141`,
  `lower_native_for` `:802`); block bodies through `lower_block_stmts_
  scoped` (`:102-127`), which emits the block's defers at fall-through;
  `break`/`continue` run `lower_eu_defer_bodies_down_to` (`:2254-2302`) to
  `eu_defer_loop_entry` and then emit a RAW C `break;` / `continue;`
  (`:4008`, `kw = … "continue;\n"`) — there is no `_cont` label in the sync
  lowering, so a rewind "at the bottom" would be skipped by every
  `continue`.
- **Native async loops:** `emit_async_loop` (`codegen_async.c:8617`, doc
  `:8594-8616`): a coop loop's top label is a resume state, a plain park
  loop's is structural; the iteration boundary is top label (`:8792`) ->
  body via `emit_async_branch` (`:8821`) -> `_cont` label (`:8825-8829`) ->
  advance (`:8832-8845`) -> back-edge (`:8878`) -> done (`:8884`). Locals
  persist as `velo__t->` fields and the arena is task-lifetime, so a mark
  persisted in the struct can straddle a park under the amended contract
  of §1.4. The BREAK/CONTINUE arm (`:7236-7322`) joins Domains and runs
  defers down to the target's floor before its goto.
- **`defer` arms per iteration and runs at that iteration's exit**
  (`docs/lang/ref-11-where-it-s-going-the-vision-condense.md:12-16`); allowed at any block depth
  (`parser.c:3467-3492`). Both backends lower defers INLINE at every exit
  edge (`compiler.c:4721/:4744`; `codegen_stmt.c:2254-2302`; the async
  walker's `velo_dmark`, `codegen_async.c:7216`). A defer body may read any
  binding in scope at its lexical position (`typecheck.c:16738-16749`).
- **`defer` runs on cancel on both backends** (gitea #154, landed S0-S5;
  `docs/defer-on-cancel-design.md`): `terminate:` runs the active defers and
  the scopes' cancel-joins (`docs/async-terminate.md:45-98`) as an
  out-of-line chain, and the task-end pool/arena frees sit after that chain.
  (This section was written when a cancelled task ran none.)

---

## 2. Design

### 2.1 The runtime primitives (S0)

Every pool gains a rewind; the shape is the same as the existing free with
a lower bound, and each is NULL-safe and a no-op when `mark >= count`:

```c
/* string.h / list.h / struct.h / dict.h / set.h / range.h / array.h */
void velo_lang_string_pool_rewind(velo_lang_string_pool_t *pool, size_t mark);
/* … frees items[mark..count), count = mark; cap and items kept. */

/* future_pool.h — ONE copy, used by the VM and by emitted C */
void velo_lang_future_pool_rewind(velo_lang_future_pool_t *pool, size_t mark);
/* Releases every cell past @p mark whose state is FULFILLED or FAILED and
 * KEEPS every PENDING one, compacting the kept cells down to the mark so
 * they sit at [mark, mark + kept). A pending cell is one its child still
 * borrows (the child's last touch is its terminate-time settle), so it is
 * left for a later rewind or for velo_lang_future_pool_free. Same
 * SINGLE-CORE precondition as velo_lang_future_recycle (§1.2) — both
 * backends satisfy it; a multi-core producer must hold its own reference. */
```

**The mark is taken ONCE, at loop ENTRY, and every iteration's exit edge
rewinds to it.** Nothing an iteration mints survives it (that is the
predicate), so rewinding to the loop-entry mark at each iteration's end is
the same reclaim as a per-iteration mark would give — and it makes the kept
PENDING cells re-examined on EVERY pass: a `select` loser settled two
passes later is released at the next rewind, not at the drain-join. (A
per-iteration mark would have compacted the losers BELOW the next mark and
lost them until an enclosing scope's rewind — the review's S6.) A
`for`-over-generator INSTANCE scope marks before `GEN_MAKE` / the step
block and rewinds once, at the statement's end.

A VM scope mark is eight `size_t` (seven value pools + futures) in a slot
indexed by the loop's STATIC nesting depth within its FRAME, resident in
the frame like `locals_mark` (`vm.c:162`) — `SCOPE_MARK d` overwrites slot
`d`, `SCOPE_REWIND d` reads it, nothing is ever popped, and a frame exit
discards its slots with the frame (the review's S4: a dynamic stack was
unbalanced by `continue`'s jump to the re-marking top and by a sync
callee's `return`). A native scope mark is a `velo_arena_mark_t` plus one
`size_t` for the future pool, a C local in a sync function and a persisted
task-struct field in an async one. The VM's handle pools (file/socket/
chan/closure/emit) and the native `velo__regions` pool are NOT part of a
mark in #228 (DEC-SP-5; §7).

**S0 also adds two things the review showed to be missing:**
- `velo_arena_rewind` POISONS `[mark, cursor)` under AddressSanitizer
  (`ASAN_POISON_MEMORY_REGION` behind `__SANITIZE_ADDRESS__` /
  `__has_feature(address_sanitizer)`) and `velo_arena_alloc` unpoisons
  what it hands out, pinned by a unit test under `build-asan` that reads
  past a rewind and must be REPORTED. Without it a native rewind is a
  cursor move over still-mapped memory (`arena.c:145-164`) and no ASan
  gate can see a missed escape — "a suite that cannot fail".
- `arena.h:195-206`'s contract gains the task-owned-arena sentence from
  §1.4 (a mark may straddle a park iff no other allocator reaches the
  arena meanwhile).

Why settled-only is sound (the runtime half of the future rule): a cell
past the mark that is settled has, on a one-core engine, been settled
inside the child's `run_fn`, which has returned before the owner runs
again — so nobody but the pool (and, by §3's static half, nobody in the
owner) references it. A pending cell is exactly the select-loser / never-
awaited case the native gate declines today; keeping it costs one state
load. The static half (§3) guarantees the OWNER holds no reference past the
scope; the runtime half guarantees the CHILD does not. Neither alone is
sufficient. Two interactions with existing pool operations: (1) a Domain's
drain-join INSIDE the iteration runs `velo_lang_future_pool_free`, which
resets `count` to 0 (`future_pool.c:64-77`), so the loop-entry mark is
`>= count` at the rewind and the rewind is a no-op — never a wrong free
(cells minted after the free sit below the stale mark and wait for the
next boundary); (2) the native per-binding recycle's swap-remove
(`future_pool.c:54-58`) can move the pool's LAST cell into a freed slot
BELOW the mark — only ever a scope cell into a pre-scope slot, which the
rewind then skips (a bounded leak, never a wrong free), and since the
recycle gate pairs mint and await in one statement list the moved cell is
already settled and consumed.

### 2.2 The loop-iteration scope (S2 VM, S3 native)

**Eligibility** is per LOOP statement (`for`, `while`, their `coop` forms;
`parallel` loops are not scopes in #228), decided once by
`velo_lang_scope_value_escapes(program, task, loop, ITERATION, why)` (§3)
with the loop BODY as the scope. A loop whose subtree contains a `yield` /
`yield from`, or any lazy generator pull as its OWN iterable, is never an
ITERATION scope (§3.2). The verdict is cached on the loop node
(`rewind_ok`, a tri-state so the two native emission passes — the struct
emitter and the run emitter — read one answer, exactly as
`collect_region_slot_bindings` is "recomputed from the same inputs" in both,
`codegen_async.c:10327-10333`).

**Emission, VM** (`compiler.c` WHILE/FOR arms): `VELO_OP_SCOPE_MARK d`
once, BEFORE `Ltop:` (for a FOR, after the iterable is evaluated and
materialised — it is an OUTER value); `VELO_OP_SCOPE_REWIND d` before
`COOP_TICK`/`JUMP Ltop` (after the body block's own defers, which
`compile_block` already emitted at fall-through). On `break`/`continue`:
the existing order is kept — `emit_exit_defers` once down to the target's
floor (`:5511-5513`), then the per-level structural cleanup
(`:5532-5566`) — and the rewind joins that per-level cleanup: for EVERY
level from the innermost up to AND INCLUDING the target loop, innermost
first, one `SCOPE_REWIND d` if that level is eligible (a `continue L`
jumps to `Ltop`, which holds no rewind, so L's own rewind must be on the
edge; a `break L` leaves L, whose garbage dies with it). Batching all the
defers before any rewind is sound: an outer level's defer that reads an
inner level's binding makes that binding non-iteration-fresh for the
inner level, which then never became eligible. `return`/`fail`/`!` emit
nothing: a task-ending exit is freed by `vm_state_fini`; a frame-ending
exit discards the frame's slots and that frame's garbage stays in the
pools until an enclosing scope or task end (a leak class, never a wrong
free; §7).

**Emission, native sync** (`codegen_stmt_lower.c` loop arms): a C local
`velo_arena_mark_t <loop>___I___smark = velo_arena_mark(velo__arena);`
(and `size_t <loop>___I___fmark` when the task has futures) before the C
loop; `velo_arena_rewind(velo__arena, …)` + `velo_lang_future_pool_
rewind(&velo__t->velo__futures, …)` at the body's fall-through end, and
BEFORE EACH `break;` AND EACH `continue;` the BREAK/CONTINUE lowering emits
(`:4008`), after `lower_eu_defer_bodies_down_to` — once per eligible level
the edge leaves or targets, innermost first. The `___I___` joint is the
lexer-unforgeable internal joint (`codegen_async.c:2231-2243`'s rule), so
the names collide with nothing.

**Emission, native async** (`emit_async_loop`): the two marks are
PERSISTED FIELDS of the task struct (`velo__t-><loop>___I___smark`), set
once before the top label (`:8792`), rewound at the `_cont` label
(`:8825-8829`) before the advance, and in the BREAK/CONTINUE arm
(`:7236-7322`) after the defers/joins and before the goto, once per
eligible level LEFT (a `continue L` then reaches L's `_cont`, which runs
L's own rewind). A park inside the body returns from the `run_fn` with the
mark in the struct — legal under the amended contract (§1.4) because the
suspension clauses have excluded every other allocator. The region slots
`___I___brgn` and the `velo__regions` pool are separate regions, untouched
by an arena rewind, so a by-ref await/recv result bound in the iteration
keeps its existing slot/pool discipline (the slot already bounds it; the
arena rewind reclaims only what the iteration minted INTO THE ARENA — the
copies, concats, literals, lists, split elements and, natively,
delegation structs).

**Ordering on every exit edge:** iteration defers -> Domain joins the edge
crosses (`emit_domain_exit_joins`) -> the rewind(s) -> the jump. Defers run
BEFORE the rewind so a defer may read iteration values; a Domain join
before the rewind so the children an iteration spawned have settled their
cells (which the settled-only rewind then releases).

### 2.3 The generator-instance scope (S4)

The instance mints into the consumer's storage on both backends (§1.3,
§1.4), so its garbage is reachable by the SAME mark/rewind as a loop
iteration's. The boundary that corresponds to "one instance" is the `for`
STATEMENT that drives it: mark before `GEN_MAKE` / the step-machine block
opens, rewind after the loop ends (exhaustion fall-through and `break`;
`return` again frees nothing), with the scope being the whole `for`
statement — the generator's unyielded garbage, the yielded values AND the
consumer body's temporaries are all minted after the mark, and the
predicate (§3, kind INSTANCE) is asked whether anything minted inside the
statement escapes it. In the residue-2 probe nothing does (`total +=
len(w)`), so each of the 200k instances is reclaimed at its own loop end —
and the enclosing `while` iteration, also eligible, would reclaim it even
if the `for` were not. An INSTANCE scope that itself sits inside a
generator body is eligible only if the `for` statement contains no `yield`
(the suspension clauses) — a `for` that yields each pulled element hands
control to the outer consumer mid-scope.

**Why NOT per-element rewind inside the driving loop.** An iteration of
`for w in gen()` cannot rewind what the pull minted: the generator's own
by-ref state that is live across a yield (a `prefix: str` computed before
the first yield and read by the second; a `yield from` delegation struct
`velo_cgalloc`'d in the arena, `codegen_async.c:12623-12671`) was minted
during an EARLIER pull, after that iteration's mark, and the next pull reads
it. §3's walk sees the generator body only as "a call with a by-ref
result" and would admit it. So in #228 a loop whose iterable is a lazy
generator pull is NOT a per-iteration scope; it is an instance scope (this
section) and may sit inside an eligible outer iteration. A later widening
(#339, §7) can admit per-element rewind for a PULL-PURE generator (no
by-ref parameter, no by-ref local read after a yield, no delegation),
which the same module can classify.

**Retention class (b)** (`return` out of a lazy loop leaves the VM husk in
`gens` until task end, §1.3) is fixed in the same slice: the RETURN edge
emits `GEN_FREE` for every lazy loop it leaves, exactly as `break` already
does (`compiler.c:5543-5560`). Natively the instance is a C local and needs
nothing.

**The eager-collect form** (`xs: List[str] = gen()`, `len(gen())`, a
comprehension over `gen()`, a protocol-dispatched method) has no statement
scope — the collected list is the survivor and every pool here is a bump
discipline with no survivors. Out of scope for #228 (§7; DEC-SP-3's
option (b) would cover it).

### 2.4 VM / native agreement

WHEN memory is reclaimed is not observable by a program, so the parity
suite pins only that behaviour is unchanged. What must agree is the
VERDICT's safety on both backends, and the simplest way to get that is one
predicate taking the UNION of both backends' hazards. §3.3 lists them: a
shared `str`/`range` spawn argument (BOTH backends, §1.3/§1.4);
outer-container growth and dict key retention in the arena (native);
dict key retention on the VM too (`SET_INDEX` on a dict inserts and keeps
the key, `vm.c:5529`); an outside-minted pending future's result landing
in the pools during a park (VM, DEC-SP-10). A verdict one backend could
safely admit and the other could not is declined on both — one proof, one
corpus (DEC-SP-1).

### 2.5 The call scope (gitea #1160)

A loop that cannot rewind (it stores into a plain `Dict`) keeps every pass,
including what the helpers it calls made and threw away. The CALL scope
gives that garbage back per call, independently of the caller's verdict.

**The proof** (`velo_lang_call_scope_escapes`, escape.c's `call_walk`): the
root frame is the task's body. Every name it binds dies with the call, so a
local's writes are FRESH; a parameter starts OUTER (the caller made its
value before the mark), exactly as a callee frame entered with OUTER
arguments sees it, so storing a value made in the call into a parameter's
list, Dict or field, or `self`'s, is `outer-mutation` / `dict-set-store` as
for any outer value; rebinding a parameter is a local write. A `return`
of a fresh value is the `return` escape, except for the result the backends
copy: a `str` / `bytes`. The task must be non-generic and not a generator,
and its result a word, a `str` or a `bytes` (a fallible union or a container
would need a deep copy; `return` names it). A recursive call is
`callee-cycle` unless covered, as for a loop.

**The lowering** reads the exit plan (`call_rewinds`, `call_carries`; never
restated per backend). Rewinds run on normal exits only: a `fail`, a `!`
and a fault keep the call's memory (the error value lives there), so the
error edges need no proof.
- VM (`compiler_exit.c` `emit_call_mark` / `emit_call_rewind`): `SCOPE_MARK
  0` after the parameters, the loops' slots shifted by one (`scope_slot`);
  each `return`, after its defers, `SCOPE_REWIND 0` with the result on the
  stack (a word), or stored into a hidden slot that a `SCOPE_CARRY` copies
  across (a `str` / `bytes`); the fall-off end rewinds before `HALT`. A
  call that parks keeps its mark across the park (only its own task mints
  into its pools; a child's result waits in its future's holder).
- Native (`codegen_stmt.c` `lower_call_mark` / `lower_call_rewind`): the
  sync C function declares `velo__cmark` after its entry guard; each
  `return` evaluates into its result temp, runs the defers, and on no
  latched fault copies a carried result out (`velo_cgstr_carry_out`),
  rewinds and copies it back in. A task lowered as an async frame (it parks)
  and the entry task are not rewound natively: a leak, never a wrong free.

**Cost.** A body that provably mints nothing gets no mark
(`velo_lang_call_scope_mints_nothing`: the shared allow-list, where a call
of a user task counts as nothing when it returns a word and the callee
gives back what it makes or makes nothing, a cycle counting as nothing), so
a word helper and a word recursion (fib, a 900k-deep frame walk) pay
nothing. Otherwise one mark per call (on the VM one 64-byte slot per frame)
and one rewind per return; a `str` result costs one copy.

**Pins.** `test_escape_call_scopes` (the verdict and the plan per case);
`scope_rewind_call_returns` (a return in each block context, under
`codegen_parity_asan`); `call_scope_parks` (a VM call that parks);
`tests/rss/call_scope_loop.velo` (1M calls under a Dict-storing loop:
VM 556 to 11 MB, native 454 to 1.7 MB).

---

## 3. The escape predicate — `velo_lang_scope_value_escapes`

### 3.1 Signature and home

```c
/* src/velo/lang/escape.c, include/velo/lang/escape.h (lang layer, below
 * both backends; no cg_t, no vm_state_t). Runs over the CHECKED AST: it
 * reads rtype kinds and the stamped call kinds, so it is only meaningful
 * after velo_lang_typecheck_types. */
typedef enum { VELO_SCOPE_ITERATION, VELO_SCOPE_INSTANCE } velo_lang_scope_kind_t;

/* True if (1) a by-reference value MINTED inside @p scope (a loop body for
 * an ITERATION scope; a for-over-generator statement for an INSTANCE scope)
 * can be reached after the scope exits — through a binding, a container,
 * a child task, a return/yield/fail value, a callee, or a mutation of a
 * value that outlives the scope — or (2) some OTHER party can mint into
 * this task's pools/arena while the scope is open (a yield inside the
 * scope; a child whose result lands in the pools while the scope parks —
 * DEC-SP-10). Also true when the scope mints a HANDLE (file/socket/channel/
 * closure) or contains a construct the walk does not know. False ONLY when
 * every by-ref value is proven to die with the scope and the scope's
 * storage is proven private to it.
 *
 * READERS (keep this list exact — CLAUDE.md's named-predicate rule):
 *   - compiler.c  WHILE/FOR arms (VM SCOPE_MARK/REWIND emission)
 *   - compiler.c  FOR arm, lazy pull (VM instance scope)
 *   - codegen_stmt_lower.c  WHILE/FOR arms + the BREAK/CONTINUE lowering
 *   - codegen_async_branch.c emit_async_loop + the BREAK/CONTINUE arm
 *   - codegen_async.c the async struct emitter (the persisted mark fields)
 *   - main.c -> escape_trace.c velo_lang_scope_trace  --why-not-rewind (DEC-SP-8)
 * @p why, when non-NULL, receives the first escape found as
 * "<node>@<line>: <rule>" for the trace. */
bool velo_lang_scope_value_escapes(const velo_lang_program_t *prog,
                                   const velo_ast_node_t *task,
                                   const velo_ast_node_t *scope,
                                   velo_lang_scope_kind_t kind,
                                   velo_lang_escape_why_t *why);
```

Generalisation for #339: the function is already keyed on an arbitrary
`scope` subtree and a kind; an `if` block, a `with` block, a whole task
body or a sync call's body is a new `kind` with its own exit-edge set and
nothing else. The walk never consults loop-specific state except through
`kind`.

### 3.2 The notions: FRESH values, FRESH bindings, RETAINING sinks, and
### the scope's storage being PRIVATE

The walk is over EXPRESSIONS, not bindings, because a value can be minted
and sunk with no binding at all (`outer.append(f"…")`). Definitions:

**A by-ref expression is FRESH in the scope** when its value is minted
inside the scope. The rule is CLOSED on the NOT-fresh side and defaults to
FRESH: a by-ref expression is NOT fresh only if it is (i) a read of a
binding that is not iteration-fresh (an outer binding, a parameter, a
loop-carried one, one read after the scope), (ii) the scope loop's OWN
loop variable for a non-generator `for` (its iterable was materialised
BEFORE the mark), or (iii) an element / field / slice read OUT OF a
non-fresh value. EVERYTHING ELSE by-ref is fresh — literals and
constructors, concatenation/format/slice/comprehension results, builtin
method results (`split`, `strip`, `keys`, …), `str()`/`repr`, conditional
and `or` expressions, `await`/`select`-capture/`recv` results (deep-copied
in on the VM; region-held natively, where the arena rewind does not touch
them — fresh for the VM's purposes and inert for native's, safe in both
directions), the result of a SYNC call (its mints land in the same
pools/arena, §1.4), a read of an iteration-fresh binding, an element read
OUT OF a fresh value. A nested `for`/comprehension variable, a `match`
capture or a `case` capture whose SOURCE (iterable, subject) is fresh is a
WRITE of a fresh value to that binding (every form of
`velo_ast_subtree_writes_name`, §1.5) — the review's B1: `for p in
s.split(","): last = p` with `s` fresh and `last` outer dangles after a
rewind on both backends.

**A binding is ITERATION-FRESH** (kind ITERATION) when (1) every read of it
anywhere in the task body (defer bodies included — a defer armed outside
the loop that reads it is a read outside the scope) lies inside the scope,
and (2) on every path it is written — by a LET/ASSIGN, or by any other
name-write form of §1.5 whose source is fresh — as a DIRECT statement of
the scope's statement list (the loop header's own writes count as the
first statement) BEFORE any read of it in the scope — the
`future_awaits_mint_paired` rule (`codegen_async.c:4241-4280`) generalised
to any by-ref binding; a write nested under an `if` or a nested loop does
not qualify (it may be a loop-carried value). This is what the flat symbol
table (§1.5) forces: textual position in the SAME statement list is the
proof, as the precedent found ("order matters — a rotated body is the
same hole"). For kind INSTANCE the scope is the whole `for` statement; its
loop variable is written by the FOR header on every pull, which is "the
first statement of the scope" by construction, so condition (2) holds for
it and condition (1) is checked as for any binding. A binding that fails
either condition makes every read of it NON-fresh AND every write of a
fresh value to it a RETAINING sink.

**A RETAINING sink** is a position that keeps a value past the scope. For a
FRESH value in any of these positions the predicate returns true:
- the operand of `return`, `yield`, `fail`, or a `!`-propagated call
  result;
- the RHS of an assignment (plain or compound) or of any name-write form
  to a binding that is not iteration-fresh — this covers an outer binding,
  a loop-carried one, and a binding read after the loop;
- ANY mutating operation on a NON-fresh container or struct — `append`,
  `insert`, `extend`, `add`, `update`, `setdefault`, `pop`, `remove`, `+=`
  on a container or str, `x[k] = v`, `x.f = v` — REGARDLESS of the value's
  type, except the word-store whitelist of DEC-SP-6 (a machine-word value
  stored into an EXISTING struct field or an existing LIST/Array index;
  never a dict or set, which insert and keep the key — `velo_cgdict_set`,
  `cgobj.h:1712`; VM `SET_INDEX` `vm.c:5529`);
- ANY call whose receiver is a NON-fresh value — a struct method, a
  generator method as a lazy iterable, a protocol/sum dispatch — except a
  closed whitelist of read-only builtin methods (`len`, str reads such as
  `startswith`/`find`/`split`/`strip`, list/dict reads such as `get`/
  `keys`/`values`/`items`/`index`/`count`, `in`, comparison, iteration):
  the review's B2 — `outer.bump()` whose body does `self.items.append(5)`
  grows the outer list in the caller's threaded arena, and `self.name =
  f"…"` stores a fresh value into a non-fresh struct on both backends;
  walking the callee body for mutation is the first widening (§7,
  DEC-SP-9);
- ANY call through a function VALUE (a lambda, a task-as-value, a closure
  field) — its callee cannot be walked;
- a `spawn` argument whose crossing class does NOT deep-copy on BOTH
  backends: `str` (shared natively, E1 `codegen_cross.c:67-82`; shared on
  the VM, `vm.c:6859-6861`), `range` (shared on the VM), a handle, any
  `ARG_COPY_NONE` class (an `@extern` handle struct), any arg of a
  coroutine `@extern` — the classification of `spawn_consumes_binding_
  safely` (`codegen_gate.c:8079-8100`) lifted to kind level by S1 and
  intersected with the VM's copy set; a struct/list/dict/set/sum/tuple arg
  that both backends copy is NOT a sink;
- a `send` argument whose crossing class does not copy on both backends
  (`binding_value_escapes` admits a send only when
  `cg_crossing(VELO_LANG_CROSS_CHAN_ELEM).copy != ARG_COPY_NONE`,
  `codegen_gate.c:8203-8216`; the VM's `chan_byref_copy`, `vm.c:1958`,
  copies the same set) — a copying send is NOT a sink;
- an argument to a user call whose callee may RETAIN it — the
  interprocedural rule of `call_consumes_binding_safely` (`:8037-8070`):
  the callee's return must be a word, every other by-ref param a word, and
  the callee body under its own parameter name must not sink it (visited
  stack, depth cap 32 — the SAME `callee_param_safe` discipline, `:7871`);
  a `print` argument per `print_arg_str_safe` (`:7925`; a struct's
  `__str__` is user code);
- a value captured by a closure/lambda minted in the scope, a value stored
  into an `Out[T]`, an `@extern` argument of pointer kind (the option-A
  extern-reach class, `docs/backlog.md:2958-3010`), unless the binding
  declares `borrows=True` (gitea #968: the C function keeps no pointer into
  its arguments, an unchecked promise; naming.md R112);
- any node kind the walk has no arm for (the default arm is ESCAPE, the
  `binding_value_escapes` posture: "everything unrecognised escapes").

**The scope's storage must be PRIVATE while it is open** — the
"suspension" clauses, true on both backends:
- the scope's subtree contains a `yield` or `yield from`: the generator
  suspends mid-scope and its CONSUMER mints into the same pools/arena
  (`vm.c:2295`; the step function's threaded `velo__arena`,
  `codegen_async.c:13140-13161`) — on resume the scope's rewind would free
  the consumer's values (the review's B3). ESCAPE, always;
- the scope's own iterable is a lazy generator pull (ITERATION kind only;
  §2.3) — ESCAPE as an iteration, eligible as an INSTANCE;
- **[DELETED in S2a — DEC-SP-10 (a) landed; see the replacement bullet
  below.]** the scope CAN PARK (contains `await`, `select`, `recv`, `sleep`, a bounded
  `send`, a `coop` tick, a Domain block, an extern wait) AND the task has
  a future binding that is NOT iteration-fresh to the scope (minted
  outside, or read after) — on the VM that child's compound result is
  deep-copied into the parent's pools the moment the child finishes
  (`vm.c:8654`), i.e. possibly ABOVE the scope's mark while the scope is
  parked, and freed by the next rewind before the later `await` reads it
  (the review's B4). This clause is the FIRST-STEP answer; DEC-SP-10
  decides whether the VM moves the copy to the await instead, which would
  delete the clause and admit the `h = spawn bg(); coop while …; await h`
  server shape.
- **(S2a, replacing the bullet above) `await-outer-future`:** an `await`
  or `select` case INSIDE the scope whose future operand is not provably
  iteration-fresh (an outer or loop-carried binding, an element read out of
  any container). The VM's first consumption copies the result out of the
  cell's holder into the task's pools and CACHES the copy as the cell's
  payload (so a second await aliases it); inside the scope that copy sits
  above the mark, and a cell minted outside the scope outlives the rewind
  that frees it. A cell minted in the pass is released by the same rewind.
  Rows `esc_await_outer_future`, `esc_select_outer_future`,
  `esc_await_listed_future`.

### 3.3 The clauses only one backend needs — taken by both

- **Outer-container growth (native).** (Growth may now extend the body in
  place, `velo_arena_grow_last`; the extended bytes sit after the mark just the
  same, so this clause is unchanged.) `outer.append(5)` mints nothing on
  the VM (a list's item array is `malloc`/`realloc`, not a pool object) but
  allocates a new item block in the task ARENA natively
  (`cgobj.h:259-268`), after the scope's mark; a rewind would free the
  outer list's live storage. So a MUTATING operation on a non-fresh
  container is an escape regardless of the element's type (the
  mutating-operation bullet above).
- **Dict / set stores (both).** A dict store inserts and retains the KEY
  pointer and grows in the arena natively (`velo_cgdict_set`, `cgobj.h:1712`
  on); the VM's `SET_INDEX` on a dict "inserts or updates" (`vm.c:5529`)
  and keeps the key object. `outer_d[fresh_str] = 1` dangles its key on
  both; even a word key grows the table. No whitelist for dicts or sets.
- **Shared `str`/`range` spawn argument (both).** §1.3/§1.4. Escape on
  both.
- **Outer-value mutation through a callee.** A sync callee that appends to
  a by-ref parameter allocates in the caller's arena too (the arena is
  threaded, `codegen_internal.h:595-600`). The interprocedural arm above
  covers a FRESH value handed to a callee; for a NON-fresh container or
  struct handed to a user callee the first step DECLINED unless the callee
  is one of the read-only builtins listed under the receiver bullet. Since
  DEC-SP-9 (b) (gitea #968) the callee body is walked with the parameter
  bound to the argument's class, and the mutation rules judge each store
  and growth there; an `@extern`, an unlisted builtin and a `*args` /
  `**kwargs` element keep the decline (`shared-arg`).
- **The VM's asynchronous result copy** (VM only; §3.2's third suspension
  clause; DEC-SP-10).

### 3.4 Method calls and protocols

`x.m(args)` on a FRESH receiver: the body is user code minting into the
same pools — its mints are fresh, its stores through `self` land in a fresh
value; the call's by-ref RESULT is fresh; safe unless `args` sink. On a
NON-fresh receiver (an outer struct, a parameter, a protocol or sum cell):
ESCAPE at first step whatever the arguments (§3.2's receiver bullet) —
the method may grow a field or store into `self`. The widening is the
`receiver_call_consumes_binding_safely` discipline (`codegen_gate.c:7986`)
extended with a MUTATION check (does the body write `self` or any by-ref
param, transitively, under the visited stack), over every impl of a
protocol dispatch.

### 3.5 Relation to `binding_value_escapes`

The region-slot gate answers a per-BINDING, per-REGION question with
codegen-only facts (the crossing table's copy classes) and must keep its
`region_slot_declines_*` floor. The new predicate answers a per-SCOPE
question with language-kind facts, for both backends. They share the
interprocedural helpers in spirit (`callee_param_safe`, the visited stack,
the spawn/send/print arms) and S1 will LIFT those helpers into `escape.c`
as kind-level functions that `codegen_gate_escape.c` then calls through thin
ctype-to-kind adapters — one copy of the interprocedural rule, two
questions asked of it. The copy-class facts the spawn/send sinks need are
lifted the same way: a kind-level table that says, per crossing edge and
kind, whether BOTH backends copy, derived from `byref_copy_kind`
(`codegen_cross.c:77-120`) and the VM's `OP_SPAWN`/`chan_byref_copy` sets,
with a unit test that pins the three agree. Folding the region-slot gate
itself onto the scope predicate is #339 work (the slot frees EARLIER than
a scope — at the next re-adopt — which `docs/backlog.md:3011-3019` already
observed when it compared "loop-boundary reclaim" against the slot for
REGIONS; that comparison was about regions only and does not bear on
pools/arena, where no slot exists and the loop boundary is the first
reclaim point of any kind).

### 3.6 Walk-through on the measured shapes

| shape | fresh values | sinks | verdict |
|---|---|---|---|
| `h = spawn w(i) inside d; v: int = await h; total = total + v` | `h` (future, iteration-fresh: LET earlier in the same list, read only in the loop) | `await h` consumes; `v` is a word; `total` is a word; the scope parks but every future binding is iteration-fresh | eligible — the VM reclaims one cell per pass (settled at the await) |
| same, `v: str = await h; total += len(v)` | `h`, `v` | `len(v)` reads a word | eligible (VM: the copied result string is rewound; native: the slot already bounds it, the arena rewind frees nothing extra) |
| `select: case v = await h:` per pass | `h` | the select consumes; `h` mentioned nowhere else | eligible — the cell is settled when the arm ran, released at the rewind; a loser (not in this shape) stays pending above the loop-entry mark and is released on the pass after it settles |
| `s = f"…"; t = s + "-x"; u = t + "-y"; total += len(u)` | `s`,`t`,`u` | none | eligible — 1.27 GB / 454 MB -> flat |
| `for w in words(i): total += len(w)` as an INSTANCE scope | `w`, the generator's `s`,`t`,`u` | none | eligible — 136 MB / 45 MB -> flat |
| `results.append(f"…")` in the loop | the f-string | append into a non-fresh list | ESCAPE (the value is live; the ruling's own example) |
| `if c: s = f"…"` then `print(s)` next pass | `s` is not iteration-fresh (write nested under `if`) | the write is a sink | ESCAPE (loop-carried) |
| `last = s` where `last` is bound before the loop | `s` fresh | store into a non-fresh binding | ESCAPE |
| `for p in s.split(","): last = p` (`s` fresh, `last` outer) | `s`, each `p` (a name-write from a fresh source) | `last = p` | ESCAPE (B1) |
| `outer.bump()` where `bump` appends to `self.items` | — | a call on a non-fresh receiver | ESCAPE (B2) |
| `counts[word] = counts.get(word, 0) + 1` with `counts` outer | `word` fresh | a dict store into a non-fresh dict | ESCAPE (B5) |
| `while …: s = f"…"; yield len(s)` inside a generator | `s` | the scope contains a `yield` | ESCAPE (B3) |
| `h = spawn bg() inside d` before the loop; the loop awaits its own children; `await h` after | — | the scope parks and `h` is not iteration-fresh | ESCAPE at first step (B4) — admitted under DEC-SP-10 (a) |
| `hs.append(h)` futures awaited after the loop | `h` fresh | append into a non-fresh list | ESCAPE (and the future would be pending anyway) |
| `spawn log(s) inside d` with `s: str` fresh, un-awaited | `s` | shared str spawn arg (both backends) | ESCAPE |
| `ch.send(s)` with a copying element class | `s` | send copies | not a sink; eligible if nothing else sinks |
| `outer.count += 1` | — | a word store into an existing struct field | not a sink (DEC-SP-6 (b)) |
| `defer: print(s)` armed INSIDE the loop body | `s` | a read inside the scope, runs before the rewind | eligible |
| `defer: print(s)` armed BEFORE the loop, `s` written in the loop | `s` read outside the scope | not iteration-fresh | ESCAPE |

---

## 4. Interactions

### 4.1 Cancellation, `terminate:` and #154's defer-on-cancel

- The rewind is emitted ONLY on an iteration's own exit edges (bottom,
  `continue`, `break`). The cancel edge (a Domain deadline, `cancel`, a
  `VELO_TASK_SIGNAL_TERMINATE`) re-enters at the top of `terminate:`
  (`docs/async-terminate.md:45-98`) and never passes through an
  iteration's exit edge, so a task cancelled while parked mid-iteration has
  its iteration values INTACT when terminate runs. Now that #154 has landed,
  the active defers run from terminate and may read iteration-scoped
  values; they are alive. The obligation this places on #154 is one it
  already has: run the defers BEFORE the task-end frees
  (`velo_lang_future_pool_free`, `velo_arena_fini`, `vm_state_fini`), which
  is today's order (cleanup join -> frees, `codegen_async.c:11394-11402`,
  `:11664-11678`).
- A defer armed inside an iteration that has ALREADY exited normally has
  already run (it ran at that iteration's exit, before the rewind) and its
  arming record was popped with the iteration's defer floor; #154's runtime
  "defers active at this wait point" record will never list it. A defer
  armed inside the CURRENT iteration, with the task parked in that same
  iteration, is active and reads live values. There is no third case.
- A mid-rewind cancel cannot happen: the rewind is a straight-line sequence
  of frees between two instructions on the task's own thread; a cancel is
  observed only at a park.
- The "give-up" edge of the unwind budget (THE DELIBERATE LEAK,
  `codegen_async.c:11338-11361`) is unchanged: it leaks the pools because
  live children may still reach them; a scope mark is just a number and
  needs no release.

### 4.2 Nested loops, labelled `break`/`continue`

Marks nest LIFO because loops nest lexically; each loop's eligibility is
independent. On the VM a labelled `break L` / `continue L` runs ALL the
defers down to L's floor first (`compiler.c:5511-5513`) and then the
per-level structural cleanup innermost-first (`:5532-5566`), where each
eligible level's rewind now sits — for `continue L` including L's own,
since the jump target `Ltop` has no rewind. Natively the BREAK/CONTINUE
arm runs the defers and Domain joins down to the target, then one rewind
per eligible level left, then the goto; a `continue L` lands on L's
`_cont` (async) or, in a sync function, has L's rewind emitted before its
raw `continue;` (§2.2). Batching the defers ahead of the rewinds is sound
(§2.2). DEC-63-2/63-3 (`docs/named-loops.md`) are unaffected: no new
crossing is admitted or refused, the rewind is inserted on edges that
already exist.

### 4.3 Generators consumed by `for`

An INSTANCE scope (§2.3). Inside its own statement the per-element
garbage is retained until the loop ends (the stateful-generator hazard);
an enclosing eligible ITERATION reclaims it per outer pass. A generator
that `send`s mid-stream is fine (copy); one that stores into a shared
parameter is an escape by the mutation clause (the instance's body is
walked as a call on a non-fresh receiver — a generator METHOD on an outer
struct is an escape at first step, B2); delegation (`yield from`) is fine
within an instance scope (the delegation structs are after the mark, freed
at the statement's end). A loop INSIDE the generator's own body that
contains the yield is never a scope (B3).

### 4.4 `select` / `recv` in a loop; futures awaited in a LATER iteration

A `recv` result is fresh (deep-copied in on both backends; natively region-
held and slot-bounded) and follows the binding rules. A `select` over
futures: the arm that ran consumed a settled cell; the losers are pending
and the settled-only rewind keeps them ABOVE the loop-entry mark, so the
pass after a loser settles releases it (§2.1) — a multi-case server loop
stays bounded at its in-flight count. A future minted in one iteration and
awaited in a later one is, by §3.2, a non-iteration-fresh binding (its
read precedes its write in the next iteration, or it is read after the
loop) — ESCAPE, no rewind for that loop; and at runtime it would be pending
anyway. Both halves refuse it independently. A future minted BEFORE the
loop and awaited AFTER it was §3.2's third suspension clause (B4); since
S2a (DEC-SP-10 (a)) it is ELIGIBLE — the child's result waits in a holder
its future owns — unless the loop itself awaits that future
(`await-outer-future`).

### 4.5 Channels

A channel VALUE minted inside a scope is a handle (the `chan_pool`; natively
`velo__chans`) — a scope minting one is declined (DEC-SP-5). A channel
minted OUTSIDE and used inside is non-fresh; `send` copies for the copying
element classes; `recv` yields a fresh value. `docs/channel-lifetime.md`'s
"a channel minted outside a loop of Domains may not be used inside it" rule
is a checker rule and is untouched.

### 4.6 The boxing ban

Nothing here touches the value model: no tag, no `any`, no boxed cell. The
VM's `velo_lang_value_t` is still the tagged union it was (the de-box
north star is unchanged); the rewind frees pool OBJECTS the existing tags
already point at. Natively the emitted C gains two struct fields and two
calls per eligible loop and no new type. The predicate reads static kinds
only.

### 4.7 Domain blocks inside an iteration

The block's drain-join runs before the iteration's rewind (§2.2 ordering);
its slot-0 `velo_lang_future_pool_free` resets the pool, which the rewind
then treats as a no-op (§2.1). A Domain OPENED in one iteration and closed
in another is impossible (blocks are lexical). A loop INSIDE a Domain body
is the canonical server shape (`coop while` under `with Domain()`): the
iteration rewinds the cells it spawned and awaited; cells of children the
loop did not await stay pending until the join.

### 4.8 Relation to #215 (ownership / borrow model — declined)

#215 declined a Rust-style ownership model as a SECOND value model: velo's
answer is regions and task boundaries, plus the narrow #110 MOVE rule. Its
planned revisit (milestone 0.3.0) is a census of where the region model
still leaks or copies, closed at most by a narrow MOVE/borrow annotation —
never a whole-language ownership system. This design stays inside that
answer:

- **No second value model.** A scoped rewind is the region model at a finer
  grain: a mark/rewind on the pools and arena that already exist, at an
  iteration or instance boundary. It adds no ownership type, borrow checker
  or lifetime.
- **No annotation.** `velo_lang_scope_value_escapes` (§3) is INFERRED from
  the checked AST. It is the compile-time memory management #215 asks about,
  without asking the programmer for anything.
- **A narrow annotation slots in later, if #215 rules for one.** DEC-SP-9's
  first step declined every non-fresh value handed to a user callee or
  receiver (the callee half is walked since DEC-SP-9 (b)); the `@extern`
  side has one, `borrows=True` (below). A future borrow/MOVE annotation on a parameter would turn
  exactly those declines into admits, as a new input to the same predicate.
  Nothing here would be undone.
- **The #110 MOVE rule is untouched.** Handles, channels and closures are
  declined in #228 (DEC-SP-5).
- **DEC-SP-10 converges, it does not add.** Moving the VM's child-result
  copy to the await matches native's region adoption; no new crossing rule
  is introduced.
- **§1.1's measurements are #215 census input.** Two of them are concrete
  "the region model still leaks here" rows: the plain string loop
  (1.27 GB VM / 454 MB native at 2M) and native's `select`-consumed future.

---

## 5. Pins and teeth

### 5.1 The absolute peak-RSS pin (`scoped_pools_rss`, `tools/rss_pin.sh`)

A new ctest case of the `perf_smoke_run` class, registered beside it in
`tests/system/system_perf.cmake`, UNIX-only, 600 s timeout, `PROCESSORS 2`.
Separate from `perf_smoke_run` on purpose (DEC-SP-7): that gate is the
native RUNAWAY detector with one 2 GiB cap for everything; this one is an
ABSOLUTE bound per program on BOTH backends, where a 50 MB result is a
failure. It declares `velo_memcap_guard_binary`, reads
`tools/codegen_parity.cflags` and the driver exactly as `perf_smoke_run.sh`
does (§1.1's recipe), and for each listed program runs the VM
(`velo --quiet prog`) and the compiled native binary under
`velo_memcap_run_capped` with the program's OWN cap, read from a header
line `# rss-cap-kb: <n>` in the fixture. Exit 137 (cage kill) = FAIL, named
"PEAK RSS OVER CAP"; 124 = clock, also FAIL; any other nonzero = fixture
rot. The fixtures live in `tests/rss/*.velo` (new; not `examples/`, which
the examples-native gate globs and would add to the parity list):

| fixture | N | today VM / native | cap (both) | teeth arm(s) |
|---|--:|--:|--:|---|
| `spawn_await_loop.velo` | 2M | 391 / 2.9 MB | 48 MB | VM (the native row guards the existing recycle) |
| `spawn_await_str_loop.velo` | 2M | 517 / 2.9 MB | 48 MB | VM (same) |
| `select_loop.velo` | 1M | 202 / 182 MB | 48 MB | both |
| `gen_instances.velo` | 200k | 136 / 45 MB | 32 MB | both |
| `str_loop.velo` (if DEC-SP-2 (b)) | 2M | 1275 / 454 MB | 48 MB | both |
| `control_declined.velo` (`results.append`) | 200k | grows on both | NO cap line — asserts the program still RUNS and prints; the predicate's decline is pinned by §5.3 | — |

Caps are ~4x the startup floor (9.8 MB VM) and ~10x under today's; a
post-fix run measures the real figure and the cap is set at roughly 2x it,
then recorded here. Under contention RSS does not move (it is not a
timing), which is what makes an absolute pin ladder-safe where a timing
threshold would not be.

**Teeth** (the mandatory replant, on a `tools/scratch_copy.sh` copy, never
the tree), PER ARM: neuter `VELO_OP_SCOPE_REWIND` to a no-op on the VM —
every VM arm above must die with 137 under its cap; drop the
`velo_arena_rewind` / `velo_lang_future_pool_rewind` emission natively —
the `select_loop`, `gen_instances` and `str_loop` NATIVE arms must die
with 137 (the two `spawn_await_*` native arms stay green by design: they
are flat today and guard the recycle, not the rewind). Also: force the
predicate to `false` (admit everything) and run `control_declined.velo`
and the §5.3 corpus under ASan — a heap-use-after-free must be REPORTED
on BOTH halves: the VM's pool rewind really `free`s, and the native arena
rewind POISONS (S0), so the stale-but-mapped read the review found
(`arena.c:145-164`) cannot pass silently. That is the proof the predicate,
not luck, is what makes the rewind safe, exactly as #85's teeth were
proven (`docs/backlog.md:2987-2990`).

### 5.2 Unit pins

- `tests/unit/test_lang_future_pool.c`: `velo_lang_future_pool_rewind`
  releases settled cells past the mark, keeps and compacts pending ones to
  `[mark, mark+kept)`, is a no-op for `mark >= count` and after a
  `_pool_free` reset; mixed settled/pending orders; a region attached to a
  released cell is destroyed if unadopted; a pending cell kept by one
  rewind is released by the next after it settles.
- A unit per VM value-pool rewind (`test_lang_string.c` pattern): items
  below the mark survive and are byte-identical; `cap` is kept; a second
  rewind to the same mark is a no-op.
- `tests/unit/test_arena.c` under `build-asan` (`asan_runtime_tier`): a
  read past a rewind is REPORTED; an alloc after a rewind is readable; the
  test is a visible skip without ASan.
- `tests/unit/test_lang_codegen_*.c` emission pins on the
  `test_codegen_future_recycle` pattern (`:20552-20638`): the mark/rewind
  text is PRESENT for each eligible shape of §3.6 and ABSENT for each
  declined one; the async struct declares the persisted mark fields only
  for eligible loops; a sync loop's `continue;` is preceded by the rewind.
- A checker-side table test over `escape.c` (`test_lang_typecheck.c`
  pattern): one row per clause of §3.2/§3.3 — including B1 (name-write
  from a fresh source), B2 (non-fresh receiver), B3 (yield in scope), B4
  (parking scope with an outside future), B5 (dict/set store), the `range`
  spawn argument — asserting the verdict and the `why` text; the
  `--why-not-rewind` trace reads the same struct.
- The kind-level copy-class table (§3.5): a unit that walks every
  (edge, kind) cell and asserts it equals `byref_copy_kind`'s answer AND
  the VM's spawn/send copy set, so the three cannot drift.

### 5.3 The must-not-rewind corpus and parity

- `tests/lang_cases/codegen/` gains `scope_rewind_*` parity cases for
  every ELIGIBLE shape (behaviour unchanged, both backends agree) and
  `scope_rewind_declines_*` for every ESCAPE clause — programs that would
  read freed memory if rewound (an appended value read after the loop; a
  loop-carried `s`; a `last = s` read after; a `for p in s.split()` element
  stored outside; a method on an outer struct that appends; a dict store
  with a fresh key read after; a generator loop with a yield whose consumer
  stores between pulls; a pre-loop spawn awaited after a parking loop; a
  shared-str and a shared-range spawn whose child prints after the owner's
  next pass; an outer `append` of a scalar then a read of the list; a defer
  armed before the loop; a select loser awaited two passes later). These
  run under `codegen_parity_asan` and the VM half under
  `asan_runtime_tier`, so the ASan proof in §5.1 is permanent, not
  one-off. `cases_registered` keeps every case named.
- `tests/system/run_tests.py` gains the `--why-not-rewind` trace rows (one
  eligible, one declined, asserting the rule name).

---

## 6. Slice plan (ordered; each independently landable with its pins)

Estimates in dispatch slices (implement -> ladder + review -> commit).
Naming rows (naming.md) land with the slice that introduces the name.

| # | Slice | Content | Pins (teeth) | Est. |
|---|---|---|---|---|
| **S0** | **Pool rewind primitives + arena hardening** | `velo_lang_future_pool_rewind` (settled-only, compacting to `[mark, mark+kept)`) in `future_pool.c`; `velo_lang_{string,list,struct,dict,set,range,array}_pool_rewind`; the per-frame, depth-indexed VM mark slot type; ASan poisoning in `velo_arena_rewind` / unpoison in `velo_arena_alloc`; `arena.h:195-206`'s contract amended for a task-owned arena; header docs state the single-core precondition once, by reference to `future_pool.h:44-72`. | §5.2's pool and arena units; the settled/pending mix and the re-examined loser; teeth: a rewind that releases a PENDING cell fails the unit; a rewind that does not poison fails the ASan unit. | 1 |
| **S1** | **The predicate + the trace** | `src/velo/lang/escape.c`/`.h`: `velo_lang_scope_value_escapes` with every clause of §3.2-3.4 at FIRST-STEP strictness (any call on a non-fresh receiver = escape bar the read-only builtin whitelist; function-value calls = escape; non-fresh container to a callee = escape; the three suspension clauses incl. B4's); the kind-level copy-class table lifted from `codegen_cross.c` with its three-way agreement unit; the interprocedural helpers lifted from `codegen_gate_escape.c` to kind level with thin ctype adapters so `binding_value_escapes` keeps ONE copy of the rule; `--why-not-rewind` (prints every loop/instance scope's verdict as `scope: <task>@<line>: eligible` / `escape: <node>@<line>: <rule>`), the `--why-not-native` pattern. No backend consumes it yet. | The §5.2 checker table (one row per clause, incl. B1-B5 and `range`); `region_slot_declines_*` byte-identical after the lift (the floor); `run_tests.py` trace rows; teeth: delete one clause in a scratch copy — its table row fails. | 2 |
| **S2** | **VM loop-iteration scope** | `VELO_OP_SCOPE_MARK d`/`_REWIND d`; `compiler.c` WHILE/FOR/coop arms (mark before `Ltop`); the rewind inside the per-level structural cleanup of break/continue incl. the target level for `continue`; marks in frame slots. Futures + value pools (per DEC-SP-2). If DEC-SP-10 (a): the child-result copy moves to the await via a future-owned holder, and B4's clause is deleted. | `rss_pin.sh` fixtures `spawn_await_loop`, `spawn_await_str_loop`, (`str_loop`) on the VM arm; `scope_rewind_*` parity rows; the `scope_rewind_declines_*` ASan corpus (VM half); `test_vm_*` pins that a SCOPE_REWIND follows the body's defers and that a `continue L` rewinds L; teeth §5.1. | 1–2 |
| **S3** | **Native loop-iteration scope** | `codegen_stmt.c` sync loops (C-local marks; rewind before every raw `break;`/`continue;` and at fall-through), `codegen_async_branch.c` `emit_async_loop` + BREAK/CONTINUE arm + struct fields (persisted marks); `velo_lang_future_pool_rewind` on the select shape; the ordering of §2.2; emit-deterministic by construction. | `rss_pin.sh` native arm incl. `select_loop`; `test_lang_codegen.c` emission pins (present/absent per §3.6; struct fields; rewind-before-`continue;`); `codegen_parity_asan` over the decline corpus (now with teeth, S0); `echo_module_generated_fresh` and `emit_deterministic` unaffected or regenerated with `--fix`; teeth §5.1. | 2 |
| **S4** | **Generator-instance scope** | The `for`-over-lazy-generator statement as an INSTANCE scope on both backends (mark before `GEN_MAKE`/the step block, rewind at loop end and `break`); `GEN_FREE` on the RETURN edge (retention (b)); the stateful-generator rule (no per-element scope under a lazy pull); the B3 exclusion inside generator bodies. | `rss_pin.sh` `gen_instances` both arms; parity rows for a stateful generator (prefix across yields), delegation, early `return`, `break`, a generator method on an outer struct (declined); `test_vm_gen_lazy_stream`-class VM pin that the husk is freed on `return`; ASan corpus rows; teeth: per-element rewind planted under a stateful generator -> ASan UAF. | 1 |
| **S5** | **Docs + residue** | `docs/lang/README.md` runtime section ("when memory is reclaimed", the escape rules in user terms, `--why-not-rewind`); `docs/arena.md` production-consumer paragraph + the task-owned mark rule; `cgobj.h:12`; `docs/release-0.1.0.md` the two residue rows -> this doc; NEWS prepend; naming rows; #339's comment pointing at §3.1's generalisation note; #154 comment recording §4.1. | docs-only, `--fast`; one review pass (durable policy). | 0.5–1 |

Total: 7.5–9 dispatch slices. S0 and S1 are independent of each other; S2
and S3 both need S0+S1 and are independent of each other (the VM first,
since residue 1 is VM-only); S4 needs S2+S3; S5 last.

**Review calibration.** S1 and S3 are the risk: S1 writes the predicate
every later slice trusts (a wrong admission is a use-after-free in both
backends at once), S3 inserts frees into a state machine that parks. Full
`velo-reviewer` passes on both, with the explicit brief "find an escape the
predicate misses" (the first review found six in the design text alone;
§9 lists them so the reviewer starts from there) and, for S3, "find an exit
edge without the rewind, and a rewind before a defer". S0/S2/S4 are logic
and get full passes; S5 the lighter call.

---

## 7. Risks and named residue

- **A missed escape is a UAF on both backends at once.** Mitigation: the
  default arm escapes and the default on the fresh side is FRESH (both
  conservative); the first-step strictness declines every interprocedural
  mutation and every non-fresh receiver; the ASan corpus is permanent AND
  now has teeth natively (S0's poisoning); S1's review brief is
  adversarial. The pool-level measurements in §1.1 say the three eligible
  shapes already cover the two filed residues and the #339 shape, so
  first-step strictness costs no measured case.
- **Native arena rewind under a container GROWN before the scope** and
  **dict key retention** are the non-obvious hazards (§3.3); each is a
  clause with an ASan row.
- **The stateful-generator hazard** (§2.3) and **the yield-suspension
  hazard** (B3) are why a lazy pull is never a per-element scope and a
  yielding scope is never a scope at all.
- **The VM's asynchronous result copy** (B4): RESOLVED in S2a (DEC-SP-10 (a), the future-owned holder); was: first step declines the
  shape; DEC-SP-10 (a) removes the hazard at its source.
- **Emission churn:** every eligible loop in `modules/*/*.velo` and the
  passes changes its checked-in `.gen.c`; `check_gen_fresh.sh --fix`
  regenerates, the gate proves it.
- **Residue after S4** (each a leak class, never a wrong free; gitea #910
  made a fallible pull an instance scope, and pins the `!` edge's `GEN_FREE`,
  which the exit plan had already added): a `!` in the body of a
  lazy `for` declines its instance; a lazy
  `for` whose body parks declines natively (so it is a VM-only instance
  scope); per-element garbage under a stateful generator (§2.3, unchanged).
- **Residue, named for #339** (not reclaimed by #228): a scope the
  predicate declines because a value is LIVE (correct); handle pools
  (DEC-SP-5); the eager-collect generator form; per-element garbage under
  a stateful generator; a sync callee's loop garbage after a frame-ending
  `return` (freed at an enclosing scope or task end); `velo__regions`
  entries of slot-declined bindings (the same escape facts, a later fold);
  the interprocedural mutation facts (`callee_mutates_param`, non-fresh
  receivers, protocol impls — DEC-SP-9); the parking-scope-with-outside-
  future shape until DEC-SP-10 (a); the allocation-reordering half of
  #339; survivors/compaction (rewind "to the last surviving allocation",
  #339's own words) which would let an `append`ing loop reclaim its
  temporaries — the mechanism for that is a tail-segment trace from the
  sink values as roots, and the data this round produced (632 B/iteration
  VM, 226 B native, of which the live value is ~20 B) says it is worth a
  design round of its own.

---

## 8. Decisions for the USER — `DEC-SP-n`

Each has options, a recommendation and the reason. STATUS: RULED
2026-10-09 (every recommendation accepted); everything the 2026-10-03 ruling fixed is not re-asked.

- **DEC-SP-1 — Where the predicate lives.**
  (a) a new lang-layer module `src/velo/lang/escape.c`, one function over
  the checked AST, called by both backends at lowering time and by the
  trace; (b) beside `binding_value_escapes` in `codegen_gate_escape.c` with a VM
  twin in `compiler.c`; (c) a stamp written by the recording checker
  (`typecheck.c`) on the loop node, read by both backends.
  **Recommend (a).** One copy, no cg_t/vm_state_t in its signature, so the
  VM compiler can call it without pulling codegen in; the checker stays
  the type checker (c would grow it a reclaim analysis and bind the
  verdict to the recording check's stamping order, the trap the macro and
  fixpoint epics each hit once); (b) is two copies of a soundness rule,
  the drift class this project names most often. The union-of-hazards
  posture (§2.4) is what makes one copy sufficient: both backends share
  the shared-`str`/`range` spawn hazard and the dict-key hazard outright,
  and the two one-sided ones (arena growth; the VM's result copy) are
  declined on both rather than modelled per backend.

- **DEC-SP-2 — What a loop iteration reclaims in #228.**
  (a) the FUTURE pool only (the ruling's words: "per-iteration future
  pool"); (b) the future pool AND the value pools / task arena under the
  same predicate and the same emission point; (c) (b) but the arena/value
  half as its own later slice.
  **Recommend (b).** The predicate is the same walk (a future is one more
  by-ref kind), the emission point is the same edge, and the plain
  string loop is the LARGEST measured residue (1.27 GB VM / 454 MB native
  at 2M) — #339's literal ask. (a) would leave the VM's residue-1 bounded
  but reclaim nothing natively (native futures are already flat except
  under `select`). (c) buys only a smaller S2/S3 at the price of emitting
  the mark twice.

- **DEC-SP-3 — The generator-instance mechanism.**
  (a) the `for` statement that drives the instance is an INSTANCE scope of
  the same mechanism (§2.3): no private pools, no copy at yield; (b) the
  pre-aliasing model behind the predicate — private instance pools/arena
  plus a deep copy at each yield, taken only when the body provably does
  not mutate or escape through its arguments (the B3 blocker becomes a
  decline), which also reclaims garbage when the YIELDED values escape and
  covers the eager-collect form; (c) (a) now, (b) as a #339 widening.
  **Recommend (c).** (a) is one mechanism and one predicate for both
  boundaries and already flattens the filed residue; (b) is a second
  ownership domain (the thing aliasing removed), a copy per yield, a
  two-arena step signature natively, and the eager form's only answer —
  worth doing when a measured program needs it, not before.

- **DEC-SP-4 — The future rewind's settledness: runtime or static.**
  (a) runtime settled-only rewind (release settled cells past the mark,
  keep pending ones above it), with the static predicate proving only
  that the OWNER holds no reference; (b) static only — decline any loop in
  which a future is minted under `select` or not awaited in the same
  statement list, and release unconditionally.
  **Recommend (a).** It is what makes the `select` shape (182 MB / 1M
  natively today) reclaimable, losers included once the mark is taken at
  loop entry (§2.1); the state load is one word per cell past the mark;
  and it is the SAME precondition the shipped recycle already rests on
  (§1.2), satisfied by both backends' one-core engines and by the tier's
  own reference.

- **DEC-SP-5 — Handle pools (file, socket, channel, closure) at a scope.**
  (a) excluded: a scope that mints any handle, channel or closure is
  DECLINED (zero semantic footprint — no `close` moves); (b) included:
  handles minted in the scope and not escaping are closed at the rewind.
  **Recommend (a)** for #228. A file opened inside a loop without `with`
  and dropped is today closed at task end; closing it at the iteration's
  end is a visible fd-lifetime change, and the `with` desugar already
  gives the program the scoped close. Revisit in #339 with the #154
  defer-on-cancel model in place.
  **RULING 2026-11-14 (user): option (c).** File/Socket mints are admitted
  and no rewind touches the handle pools (a record outside every mark, freed
  only with the task); channels/closures still decline (MM v3 §2.6).

- **DEC-SP-6 — Word-typed stores into outer values.**
  (a) every mutation of a non-fresh by-ref value is an escape, including
  `outer.n = 5` and `outer_list[i] = 5`; (b) admit stores whose VALUE is a
  machine word (`binding_ct_is_word`'s kinds: int/float/bool/enum) into an
  EXISTING struct field or an existing LIST/Array index — nothing
  allocates and nothing is retained on either backend; growth (`append`,
  `insert`, `+=` on a container) and EVERY dict or set store (they insert
  and keep the key, §3.3) stay escapes.
  **Recommend (b).** `acc.count += 1` inside a server loop is the ordinary
  shape; (a) declines it for no soundness gain. The whitelist is explicit
  and tested per row; dicts and sets are named OUT of it in the text.

- **DEC-SP-7 — The form of the absolute RSS pin.**
  (a) a new gate `tools/rss_pin.sh` / ctest `scoped_pools_rss`, per-program
  caps from a fixture header line, BOTH backends, fixtures under
  `tests/rss/`, teeth stated per arm; (b) extend `perf_smoke_run.sh` with
  per-program caps and a VM arm.
  **Recommend (a).** `perf_smoke_run` is documented as a runaway SMOKE with
  one cap and native only; mixing an absolute bound into it would make its
  "ceilings are orders of magnitude over baseline" contract false for some
  rows and true for others. Two gates, two contracts.

- **DEC-SP-8 — `--why-not-rewind`.**
  (a) ship the trace in S1 (every scope's verdict and the first escape,
  `--why-not-native`'s pattern); (b) no trace.
  **Recommend (a).** A gate that cannot say why it declined is the one
  interrogated most and answering least (CLAUDE.md); the `why` struct is
  also what the checker table test asserts on, so it is not extra work.

- **DEC-SP-9 — First-step strictness on interprocedural mutation and
  non-fresh receivers.**
  (a) decline in S1 every call on a non-fresh receiver (bar the read-only
  builtin whitelist), every function-value call, and every non-fresh
  container/struct handed to a user callee; widen later with a
  `callee_mutates_param` body walk under the visited stack; (b) implement
  the callee body walk for mutation in S1.
  **Recommend (a).** No measured residue needs (b); (a) keeps S1's proof
  surface to the clauses §3.6 exercises; the widening is a pure admission
  with the corpus as its floor.
  **(b) LANDED for user callees (gitea #968).** A non-fresh mutable
  argument binds the callee's parameter OUTER and the callee is walked;
  stores and growth through it are judged by the mutation rules (a word
  into an existing slot is admitted). Not admitted, deliberately: an outer
  `str` stored into an outer list slot, because the VM's `COW_VALUE`
  deep-copies a FOREIGN (spawn-shared) value into the pass's pools at the
  store. **Extended to receivers and protocol calls (gitea #1062):** an
  explicit method on an outer receiver is walked with `self` OUTER, and a
  protocol call walks every satisfier's method; only an implicit dunder on an
  outer receiver still declines (`outer-receiver`). `@extern` /
  unlisted-builtin arguments (`shared-arg`) keep the (a) decline.

- **DEC-SP-10 — The VM's child-result copy timing (the review's B4).**
  Today a child's compound result is deep-copied into the PARENT's pools
  when the CHILD finishes (`vm.c:8654`), which can be while the parent is
  parked inside a scope; natively the result waits in a region until the
  owner adopts it at the await. (a) move the VM's copy to the AWAIT: the
  child copies its result into a holder OWNED BY THE FUTURE (the
  `chan_holder_t` pattern, `vm.c:1873-1920`, which a channel already uses
  for exactly this "value in flight between two tasks" problem), and
  `OP_AWAIT`/the select arm copies it from the holder into the parent's
  pools at consumption; the holder dies with the future's last release.
  One extra copy per by-ref result, and the VM's crossing becomes the
  native one (settle into neutral storage, adopt at the await), which
  also deletes §3.2's third suspension clause and admits the
  `h = spawn bg(); coop while …; await h` server shape; (b) keep the copy
  at child finish and decline any parking scope in a task that has a
  future binding not iteration-fresh to it (the clause as written);
  (c) (b) in S2, (a) as a later VM slice.
  **RULED (a) 2026-10-09; LANDED in S2a** (the future-owned
  `result_holder_t`, `velo_promise_fulfill_owned`; the clause is deleted and
  `await-outer-future` replaces it — see the S2a paragraph at the top).
  **Recommend (a), inside S2.** (b) declines the canonical "one background
  worker beside a serving loop" shape on BOTH backends under the
  union-of-hazards rule, for a hazard only the VM has; (a) fixes the
  hazard where it lives, converges the two backends' crossing models, and
  the holder machinery already exists. The copy cost is paid only on
  by-ref results, which the region adopt already pays natively.

---

## 9. Findings worth recording whatever is ruled

- Residue 1 ("2M iterations = 361 MB") is VM-only at `80eeaba0`; native is
  2.9 MB flat thanks to the shipped per-binding recycle. The remaining
  native growth shape is a future under `select` (180 B/iteration).
- The plain string-minting loop costs 632 B/iteration on the VM and 226 B
  natively and dwarfs both filed residues; it is the same boundary.
- Residue 2's per-instance cost equals the per-iteration cost of minting
  the same strings in a loop, on both backends — the instance IS a scope
  of the consumer's storage.
- The VM's engine is one core and its extern tier's steal domain is 1
  (`vm.c:9562-9571`), so the recycle precondition holds for the VM too.
- A list of futures awaited after its loop hits the task registry at
  ~65k live children on the VM and is declined natively (bare-name await
  gate), so "a future awaited in a later iteration" is a bounded shape in
  practice and an ESCAPE by rule here.
- **The VM shares a top-level `str`/`range`/handle spawn argument**
  (`vm.c:6859-6861`) — the issue's memory notes and this draft's first
  version both had it as a native-only sharing; it is both.
- **The VM copies a child's result at child FINISH, not at the await**
  (`vm.c:8654`, `:8074-8078`) — an asynchronous writer into the parent's
  pools, the one hazard that is VM-only, and the origin of DEC-SP-10.
- **A native arena rewind is a cursor move over mapped memory**
  (`arena.c:145-164`), so an ASan gate over emitted C cannot see a missed
  escape until the arena poisons on rewind — S0.
- **The six holes the first draft had**, each now a clause and a corpus
  row: (B1) a `for`/comprehension/capture variable bound from a FRESH
  source is a fresh write; (B2) any call on a non-fresh receiver can grow
  or store into it; (B3) a scope containing a `yield` is suspended while
  its consumer mints into the same storage; (B4) the VM's result copy at
  child finish; (B5) a dict/set store retains the key and grows; (B6) the
  native ASan proof had no teeth. Plus: the VM's `continue` jumps to a
  re-marking top and a sync callee's `return` ends a frame, not the task —
  why the mark is per-frame, depth-indexed and taken once at loop entry.
- **The seven holes S1's implementation found** in §3's text, each now a
  decline in `escape.c` and a row in `test_lang_escape.c` (none changes the
  design; each makes the predicate stricter):
  - **(B7) B4's clause named only the scope task's OWN future bindings.** A
    declaration that runs as a FRAME of another task — a struct method, or a
    task some code calls synchronously — cannot see its caller's children: a
    caller that spawns `h`, calls a helper whose loop parks, then awaits `h`
    has `h`'s result copied into the shared pools above the helper loop's
    mark. The clause now also fires for a method, a sync-called task (or a
    monomorphized clone), a parameter that can carry a future, and a spawn
    anywhere outside the scope with a by-ref result. DEC-SP-10 (a) in S2
    deletes the whole clause.
  - **(B8) "fresh" was ONE notion for TWO questions.** A SINK must fire for a
    value that MAY be fresh, but a MUTATION is safe only on a value that MUST
    be private. Under "fresh by default" `x = outer if c else []` then
    `x.append(s)` was admitted, and §3.4's "a fresh receiver's stores through
    `self` land in a fresh value" is false when a field of the fresh struct
    holds an outer container (`Box(shared).bump()` grows `shared`). The
    predicate now tracks two bits per value — MAY-BE-FRESH and MAY-BE-OUTER —
    and a mutation needs FRESH-and-not-OUTER; an element or field read out of
    a fresh value is both.
  - **(B9) `velo_ast_subtree_writes_name` omits the refinement pattern**
    (`case Pos as p` binds `p` exactly like a capture). NOT a hole in the
    predicate: the recording check rewrites a refinement pattern to a plain
    capture (typecheck.c, "THE FORM IS EXPANDED AWAY HERE"), so the checked
    AST the predicate reads never holds one — its binder walk lists the
    REFINE form only as a belt, and the row `esc_b9_refine_capture` pins the
    capture it becomes. The shared helper's gap is real for its PRE-check
    reader (the checker's loop-variable immutability rule runs before the
    rewrite) — filed as a follow-up, not changed in a slice that must leave
    codegen byte-identical.
  - **(B10) Rule (ii) — "the scope loop's own variable is not fresh" — holds
    only for a MATERIALISED iterable.** Iterating a `str` mints one string per
    pass, a channel receives one per pass: the variable is fresh, and
    `for ch in word: last = ch` dangles `last`. Only a list/tuple/set/dict/
    Array/range iterable now yields a pre-existing variable.
  - **(B11) A method CALL reuses `aux` for its receiver's struct index**, so
    struct #0's methods read as `VELO_AST_CALL_USER_TASK` to a reader that
    does not test the callee shape first (codegen's `call_is_user_task` does;
    the first draft of the walk did not, and every `acc.bump()` on struct #0
    came back "unknown callee"). Not a soundness hole — it declined — but the
    lazy-pull classifier's twin of the same mistake would have MISSED a
    generator method on struct #0. One `call_is_kind` helper now.
  - **(B12) Read-only builtins are not read-only on structs with user
    dunders.** A set `add`, a dict key, `==`/`in` over containers, rendering
    and a crossing's deep copy all run `__hash__`/`__eq__`/`__str__`/… with no
    call node in the AST. Any such operation on a struct-bearing value whose
    receiver is not private escapes (as an explicit method would, DEC-SP-9
    (a)); on a private one every user dunder in the program is walked.
  - **(B13) The interprocedural rule walked a callee only for the FRESH
    argument it receives.** A callee handed only words still mints into the
    caller's storage and can hand what it minted to `@extern` C code, mint a
    handle, or spawn with a shared argument. Every user callee's body is now
    walked as a callee frame (its parameters carrying the call site's
    classes), under the same discipline and a walk budget.
  - **(B14, S1 review) DEFAULTS are user code the CALLER runs.** A
    parameter default (`f(n, k = atoi(f"4"))` called as `f(i)`) and a struct
    FIELD default run on every call / construction that omits them — the VM
    evaluates a parameter default in the caller (`compile_bound_args`, a
    `spawn` included). The walk read only the written arguments, so a default
    could hand a fresh str to C, cross a spawn SHARED (a parent-minted str the
    child reads after the rewind), park, or mint a handle — all admitted. The
    walk now binds every call and spawn and walks each default, and walks
    every field default of a constructed struct.
  - **(S1 review) The pending-child clause looked only OUTSIDE the scope.** A
    by-ref child spawned IN a pass whose future is not certainly consumed in
    that pass (fire-and-forget, a two-arm `select`'s loser) lands its result
    in a LATER pass's park on the VM. The clause now also fires for an
    in-region by-ref spawn unless it is `h = spawn …` followed, in the same
    statement list, by `await h` or a one-arm `select` on `h`. `print(…,
    file=f)` parks (it waits on IO) and now counts as a park; a set/dict
    comprehension hashes its elements and runs B12's dunder rule like the
    literal does. All of these join B4's clause, which DEC-SP-10 (a) deletes
    in S2.
  - Also measured: a spawned `Array` argument is COPIED on both backends
    (vm.c's ARRAY snapshot, native `ARG_COPY_ARRAY`), so the copy-class
    table admits it; a channel `Array` element is not a by-ref channel
    element on the VM and stays SHARED.
- `docs/arena.md:132-150` ("no production consumer") and
  `include/velo/lang/cgobj.h:12` ("per-slice arena") are stale; the
  export wrapper and every emitted task use the task-lifetime arena.
  `arena.h:195-206`'s "never across a yield" is the scratch arena's rule
  and needs the task-owned qualification.
- `docs/backlog.md:3011-3019`'s verdict that loop-boundary reclaim is
  dominated by the region slot was about REGIONS; for pools and the arena
  the loop boundary is the first reclaim point of any kind.
- Scoping is flat (`typecheck_derive.c:2613`): any "block-scoped" reasoning
  about bindings in this language must be proven textually, which
  `future_awaits_mint_paired` already does for futures and §3.2 generalises.
