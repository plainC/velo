<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Native declines that need a decision (design round, gitea #1800)

## Current state (2026-12-03): DEC-ND-1..9 RULED (a); ND-S1, ND-S3a, ND-S4 built

ND-S5 built (FX3, gitea #984): a `parks` function value lowers as a dispatch on the record's spawn entry (docs/function-effects-design.md section 8.2); a pure value fits a `parks` slot with spawn entry 0; a non-forwarding parking lambda and an H1 result still decline by name.

ND-S6 (spawn-argument edge) built: a File / Socket behind a protocol value at a spawn argument is refused per value at run time (section 9, ND-S6).

ND-S6 channel-element edge (send, ask request) built: the same refusal, plus a Chan / shared collection behind a protocol, at the send's position (section 9, ND-S6).
ND-S6 channel reply edge built: a refused reply carries its note to the asker, which faults at its `ask` (section 9, ND-S6).
ND-S6 await result + select capture edges built: a child's refused protocol result is fulfilled with its note and faults the `await` or `select` that reads it (section 9, ND-S6).
ND-S6 `.deepcopy()` edge built: the copy refuses a File / Socket behind a protocol per value and faults its statement, sharing a Chan as the VM does (section 9, ND-S6).

**ND-S8 (DEC-ND-8) built:** `nopark_plan.h` + `velo_cg_*_nopark` lower the pipe-latched print/write the VM runs with `no_park` (generator, `__str__`, dead-exit defer); a non-pipe File still waits in place, ordinary-exit defers stay declined.

ND-S9 built: a `__str__` whose only park is a one-word `reply` gets a plain render symbol whose reply is the no-call-owed fault (probe and design: section 5.3).

**ND-S4 (DEC-ND-4) built.** `coop for` over a channel lowers natively:
`emit_async_chan_for` takes a `coop` flag (resume state at the loop top,
numbered before the head's recv park as `cp_loop` numbers it, the per-pass
`emit_coop_yield` after the pass's rewind); `chan_for_ok` no longer refuses
`flag`, `native_coop_for_ok` asks it, the park census counts the head park of a
coop chan-for. Pins: `cp_coop_chan_for` crossed native in
`test_lang_cancel_plan`, `coop_chan_for_flow` (a 20000-element stream through
a 2-slot channel, break/continue/return, a by-reference element), parity and
parity-asan on it. The stale "plain chan-for is VM-only" message is gone.
**`coop for` over a File stays declined** (not clean: `node_is_file_for`
keys on `!flag` in the park hoist, the pipe-latch classifiers and the waits
census, and the sync file-loop has no coop emitter); its message now says so.

**What this is.** The NATIVE5 census (gitea #326's tool over every
`tests/lang_cases` program, base `0f1d23a9a`) found 252 programs the C backend
declines; most are deliberate fence pins (`*_declines` cases). This doc takes
the declines that need a DECISION rather than a plain fix: what the VM does,
why native declines (gate, file:line), options with cost and risk, a
recommendation and its slices. Plain gaps (a lambda in a struct method, a
comprehension inside a lambda, `await h ! TaskFault` in a ternary, an `or`
pattern at a tuple position) stay with the NATIVE5 lane (section 7).

**ND-S3b built:** inferred result and list/dict/set/tuple/pure-func captures desugar (`typecheck_derive_pfor.c`); `fx_pfor_pure_and_local_ok` runs on the VM only (its body-local `() mutates -> None` lambda declines natively).

**ND-S3a (built, lane ND3).** The checker refuses rank >= 3 results, a
`range(n)` that disagrees with a rank-2 result's row count
(`parallel_bind_result`) and more than 14 captures (`typecheck_stmt.c`, the
splice site). The 4 programs of section 2.1 are `_rejected` cases in the
`typecheck` group (the codegen `*_declines_both_backends` unit tests are
gone). NEXT: ND-S3b.

**Findings that change the brief's picture.**
- **A, recv mid-expression (8 programs): all 8 are a DEAD-TASK artifact.**
  The park hoist (`codegen_park_hoist.c`) already makes a nested recv a
  statement root (`print(f(recv(c)) + 1)` lowers, parity ok), but it skips a
  parking task nothing calls, and `program_is_native` still gates that task.
  The real residue is the hoist's own refusals (14 programs, section 1.2).
- **B, `parallel for` (11): neither backend runs these.** They are shapes the
  checker ACCEPTS and the front-end desugar refuses; native declines and the
  VM then fails AT RUN TIME ("'parallel for' is not yet supported by this
  backend"). The decision is checker-side.
- **C, a lambda that parks: already ruled** (DEC-567-9 (a), then DEC-FX-5:
  a state machine per lambda plus a spawn entry; FX3, its own issue). Since
  then FX1 and FX2 landed, so the call site knows `parks` from the type: the
  ruling's precondition is met and nothing contradicts it. Three more rules
  belong to it (section 3).
- **D, File / Chan behind a protocol crossing a task (10): protocol only.** A
  SUM with a File variant is a compile error on both backends; a PROTOCOL is
  an open set (DEC-741 (a)), so the VM refuses only the value that holds the
  handle, at run time, while native declines the whole program even when the
  crossing value never holds one (probe d1, section 4).
- **E, three more design-class families**: a sync-call result that may share
  an argument (30, the #967 H1 residue), pipe-latched I/O outside a park
  position (8: 5 where the VM does not park, 3 park positions), a
  `__str__` that lowers only as a state machine (7).

**Built.** ND-S1: the park hoist rewrites every task with a body, reached or
not (`ph_task`); the 8 A1 programs lower, no program newly declines (census
over `tests/lang_cases`: 8 retired, 0 new); pin
`park_hoist_dead_parking_task`. Next: ND-S2.
ND-S2a built: the hoist desugars seven of section 1.2's refused shapes (chain tail, store target, compound store, keywords, `with` header, TLS `return`, `await` in a conditional arm) and E2b's read in a condition, pins absolute; left: comprehension element and expected-type sibling (ND-S2b), E2b's write in a `return`, now built (gitea #1838): a bound write parks natively and the hoist binds a returned or nested one.
ND-S2b built: a parking comprehension element / key / value / filter becomes its loop over a temp annotated with the comprehension's type (`ph_lazy_comp`, loop variable renamed; a tuple target or a lambda in a part refuses), and an expected-type sibling spills into an annotated temp (`ph_type_node`: scalars, str, List / Set / Dict / Chan / Tuple, same-module non-generic nominals); left: a generic instance (`Box([])`, `Box(lambda ...)`), which `ph_type_node` cannot spell.

**Decisions (section 8), all ruled (a) by the user 2026-12-03:**
- ND-1 hoist every task; ND-2 desugar the hoist's eleven refused shapes;
  ND-3 widen the cheap `parallel for` shapes, refuse the rest in the checker;
  ND-4 lower `coop for` over a channel; ND-5 FX3 as ruled plus a NULL spawn
  entry; ND-6 native mirrors the VM's run-time protocol-crossing refusal;
  ND-7 the H1 result uncopied in the caller's borrow frame (probe first);
  ND-8 a no-park latched write in the VM's no-park contexts only; ND-9 probe,
  then lower a `__str__` with no plain symbol.

**Slices (section 9):** ND-S1..S9, one per ruled DEC, independent of each
other except ND-S2 after ND-S1 (same pass). Smallest first: S1, S4, S3a.

**Next slice reads:** the DEC's own section, then section 9's row.

---

## 0. Method

- Corpus: the 10,368 programs `python3 tools/decline_census.py
  extract-cases tests/lang_cases <out_dir> .` writes from `tests/lang_cases`,
  each run
  through `velo --emit-c --why-not-native` (base `0f1d23a9a`, caged). 252
  decline; the first decline line of each is grouped by gate file:line.
- Probes (section 10) were run on the VM and through `tools/parity.sh`.
- File:line references are against `0f1d23a9a`.

Counts per shape (first decline line per program):

| shape | gate | programs |
|---|---|---|
| A1 recv in a dead task | `codegen_gate.c:684` | 8 |
| A2 hoist refusals (a parking call it cannot make a root) | `codegen_gate.c:1370`, `:1333`, `codegen_gate_domain.c:419` | 14 |
| B `parallel for` the desugar refuses | `codegen_gate_stmt.c:155` | 11 |
| B `coop for` over a channel | `codegen_gate_park.c:1516` | 1 |
| C parking lambda / task value / wider slot | `codegen_gate.c:1364`, `:724`, `codegen_gate_stmt.c:174` | 5 + 9 + 5 |
| D protocol with a File / Chan member crossing | `codegen_gate_spawn.c:929`, `codegen_gate_park.c:104/155/230`, `codegen_native.c:270`, `codegen_gate_call.c:96` | 10 |
| E1 sync-call result may share an argument (H1) | `codegen_classify_call.c:268/350/380` | 30 |
| E2 pipe-latched I/O outside a park position (5 no-park, 3 park positions) | `codegen_native.c:371/378/389` | 8 |
| E3 `__str__` with no plain symbol | `codegen_gate_call.c:706`, `codegen_render.c:876/908` | 7 |

Rows C and D include checker cases (`typecheck__*_ok`) that are not pins of
a decline but programs the checker accepts; they count the same.

---

## 1. A: a park inside an expression

### 1.1 A1: the 8 census programs are a dead task

**VM.** Runs every one (`chan_bind_plan` cases: task `t` holds
`return recv(keep)` and `main` is `pass`).

**Native.** The hoist rewrites `return recv(c)` into `t0 = recv(c)` then
`return t0`, but `ph_task` (`codegen_park_hoist.c:1699`, the reachability test at `:1702`) rewrites a parking
task only when `task_reachable`; its comment says "an unreached parking task
is never emitted, so it keeps the gate's decline". `program_is_native` then
gates every task (`codegen_decline.c:669`), so the dead task's unhoisted recv
declines the program (`codegen_gate.c:684`). Probe a1 (the same task, called
from `main`) lowers and gives parity; probe a2 (uncalled) declines.

**Options.**
- (a) **Hoist every task with a body** (drop the reachability test in
  `ph_task`). One file, a few lines. Cost: the hoist's walk over dead tasks
  (a compile-time pass already linear in the program). Risk: a dead task's
  rewrite must still re-check (`codegen_program.c:2297` already declines one
  that does not). Runtime cost: none.
- (b) `program_is_native` skips an unreached task. Cheaper still, but it
  changes what "the program lowers" means for `--emit-lib` and module
  entry points, where reachability from `main` is not the question.
- (c) Keep it: 8 pins stay declined; no real program loses anything except
  one with a dead parking task, which then runs on the VM.

**Built (ND-S1):** `ph_task` no longer tests reachability; the text above
describes the code before it.

**Recommendation: (a).** Slice ND-S1; pins: the 8 `chan_bind_plan` programs
emit, and one new codegen-parity case with a dead parking task beside a live
`main`.

### 1.2 A2: the hoist's refusals

The hoist (`codegen_park_hoist.c`, file comment) refuses a statement it
cannot order exactly as the VM does, and the gate then declines the parking
call where it stands (`codegen_gate.c:1370` "the callee has no plain
symbol"; `:1333` for a TLS park; `codegen_gate_domain.c:419` for an `await`).
Every shape below runs on the VM; each is pinned by a `*_declines` case in
`tests/lang_cases/codegen/42_park_hoist.velo` unless named otherwise.

| shape | example | why the hoist refuses |
|---|---|---|
| conditional operand (BUILT S2a chain `ph_lazy_chain`, S2b comprehension `ph_lazy_comp`) | `a < 2 < f(3)`; `[f(i) for i in xs]` | refused before ND-S2; now desugared (see the Built notes in Current state) |
| assignment target (BUILT S2a, `ph_store_target`) | `d[nap(i)] = v` (`vm__call_scope_parks`) | refused before ND-S2a; now desugared (see the Built note in Current state) |
| compound field store (BUILT S2a, `ph_compound_target`) | `c.n += f()` | refused before ND-S2a; now desugared (see the Built note in Current state) |
| two keyword arguments (BUILT S2a: source order, probed) | `add(b=s(1), a=f(3))` | refused before ND-S2a; now desugared (see the Built note in Current state) |
| expected-type sibling (BUILT S2b but a generic instance, `ph_type_node`) | `use([A(1)], f(2))`, `use(Box([]), f(2))`, `use(Chan(), f(1))` | the left sibling takes its type from the parameter it fills, so an untyped temp would type it differently |
| a `with` header (BUILT S2a) | `with Domain(w(5000)) as d:` (`domain_deadline_parking_call`) | refused before ND-S2a; now desugared (see the Built note in Current state) |
| a fallible TLS park in a `return` (BUILT S2a) | `return handshake_tls(tc)` in a `-> bool ! TlsError` task (`tls_park_in_return`, two cases) | refused before ND-S2a; now desugared (see the Built note in Current state) |
| a scalar `await` in a conditional arm (BUILT S2a, `ph_is_await_cond`) | `x = (await h) if c else 0` in a Domain body (`cond_expr_await_arm`) | refused before ND-S2a; now desugared (see the Built note in Current state) |

Probe a3 confirms the rest lowers: a ternary arm, `and`, an index, an
augmented local, a `while` condition and a nested call around a recv all
give parity (a5).

**Options.**
- (a) **Desugar each shape into statements in the hoist**, keeping the VM's
  order: a chain into `t1 = a; t2 = b; r = False; if t1 < t2: r = t2 <
  f(c)`; a comprehension whose element or filter parks into its loop
  (`t = []` then a `for` appending, a park loop the async walker already
  lowers); a target index into a temp (after the VM's order between target
  and value is probed and pinned); `c.n += f()` into `t0 = c.n; t1 = f();
  c.n = t0 + t1`; keyword arguments spilled in SOURCE order; an
  expected-type sibling spilled into a temp ANNOTATED with the parameter's
  type (`t: List[S] = [A(1)]`). Files: `codegen_park_hoist.c` only (plus
  pins). Each shape is a few dozen lines and its own pin; no new statement
  kind, no gate change (the gate already admits the rewritten form). Risk:
  order. Every rewrite is a VM-order claim, so each needs a side-effecting
  pin (a `print` in every operand) diffed against the VM. Runtime cost: none
  beyond the temps.
- (b) **Keep the named declines.** The VM runs them; the bind-first spelling
  lowers. Cost zero; the loss is small (14 pins, no corpus program).
- (c) **A resumable expression lowering** (park anywhere inside an
  expression, its partial values saved in the frame). The general answer,
  and the one the hoist was written to avoid: every expression emitter would
  grow a resume state. Rejected.

The last three rows extend (a) the same way: a `with` header's operand is a
temp bound before the `with`; a fallible TLS park in a `return` becomes
`t = op()` then `return t` (the binding its decline text already asks
for); a scalar `await` in a conditional arm becomes a unit there (the
ternary is then the `if` the hoist already makes of one). Two pipe-latched
shapes of section 5.2 (E2b: a File read in an `if` condition, a write in a
`return`) are park positions of the same kind and join this list.

**Recommendation: (a)**, in the order chain, comprehension, target index,
compound store, keywords, expected type, then the last three rows (the first
two are the ones a user writes). Slice ND-S2 (one commit per two or three shapes if the diff grows);
pins: each `*_declines` case flips to an `assert_codegen` case with a
`print` in every operand, plus `tools/parity-asan.sh` on each.

---

## 2. B: `parallel for` and `coop for`

### 2.1 B1: shapes the checker accepts and no backend runs

**VM.** Refuses the program before any of it runs: the VM compiler fails
an undesugared loop (`co_fail`, `compiler_stmt.c:1573`), reported as
"runtime error: 'parallel for' is not yet supported by this backend" (a
`print` ahead of the loop prints nothing).

**Native.** `native_stmt_ok` declines any loop still marked `is_parallel`
(`codegen_gate_stmt.c:155`). The front-end desugar
(`typecheck_derive_pfor.c`) handles only `parallel_desugarable` (`:266`: an
annotated `Array[fmt]` or rank-2 `Tensor` result over `range(n)`, a tail
expression) with captures `pfor_capture_kind_ok` admits (`:145`: scalar,
str, rank-1 Array, a shared handle, Chan, struct) and at most
`PFOR_MAX_CAPTURES` (14) of them. Everything else stays `is_parallel`.

The 11 programs, and the slice each goes to under the recommendation:

| program | shape | slice |
|---|---|---|
| `codegen__parallel_for_inferred_result` | inferred result | ND-S3b (runs) |
| `typecheck__parallel_for_result_type_inferred_ok` | inferred result | ND-S3b (runs) |
| `codegen__parallel_for_capture_containers` | captured List | ND-S3b (runs) |
| `typecheck__parallel_for_outer_alias_read_only_ok` | captured List | ND-S3b (runs) |
| `typecheck__parallel_for_outer_alias_scalar_element_ok` | captured List | ND-S3b (runs) |
| `typecheck__parallel_for_inner_copy_ok` | captured List (`.copy()` of it) | ND-S3b (runs) |
| `typecheck__fx_pfor_pure_and_local_ok` | captured pure function value | ND-S3b (runs) |
| `codegen__parallel_for_capture_overflow_15_declines_both_backends` | 15 captures | ND-S3a (`_err`) |
| `codegen__parallel_for_nd_rank3_declines_both_backends` | rank-3 result | ND-S3a (`_err`) |
| `typecheck__parallel_for_nd_rank3_result_accepted_by_checker` | rank-3 result | ND-S3a (`_err`) |
| `codegen__parallel_for_nd_count_mismatch_declines_both_backends` | extent 3 vs `range(5)` | ND-S3a (`_err`) |

**The finding.** These are not native gaps: the VM refuses the same
program. The checker accepts what neither backend runs, which is the
problem to decide.

**Options.**
- (a) **Refuse in the checker** every shape the desugar refuses, with the
  reason (`parallel for` needs an annotated result, captures of kind K are
  not supported, ...). One file (`typecheck_derive_pfor.c`: the refusal
  already knows why). The 6 `typecheck__*_ok` cases become `_err` cases.
  Cost small; no runtime cost; risk none (a program the VM refused before
  running now fails to compile).
- (b) **Widen the desugar** shape by shape:
  - inferred result: the checker already infers `Array[T]` from the tail
    (`parallel_for_result_type_inferred_ok`); the desugar reads that type
    instead of the annotation. Cheap.
  - a List / Dict / Set / tuple capture: copy it in as a spawn argument, as
    a struct is (E1's COPY cell; the mutation rule already forbids writing
    it). A chunked loop copies once per chunk, not per iteration. Cost: the
    capture-kind switch plus the capture param's type node; the cell
    exists.
  - a function value capture: the E1 FUNC cell (a closure copies by capture
    layout, gitea #567 S4). Cheap if the value is pure; a `parks` value
    waits on DEC-ND-5.
  - more than 14 captures: pack them into one synthesized struct parameter.
    Medium.
  - rank >= 3: a row store at rank-1 tails. Medium; nothing asks for it.
  - extent mismatch: both sides fold to constants that differ, so a run
    writes rows that do not exist (a larger `range`) or leaves rows
    unwritten (a smaller one). Either way a program bug, not a shape to
    lower.
- (c) Keep: both backends refuse, the VM as a "runtime error".

**Recommendation: (b) for the inferred result and the container / pure
function-value captures, (a) for the rest** (extent mismatch, rank >= 3, more
than 14 captures until a program needs them), so that after the slice no
accepted `parallel for` reaches either backend undesugared. Slices ND-S3a
(checker refusals, cheap, first) and ND-S3b (the widenings), per the table
above. Pins: each
`*_declines_both_backends` case either becomes an `assert_codegen` case or a
checker `_err` case with its message; `test_lang_parity` for the accepted
ones; `parity-asan` on a captured List.

### 2.2 B2: `coop for` over a channel (1 program)

**VM.** Runs it (`cancel_plan/cp_coop_chan_for`).

**Native.** `native_coop_for_ok` declines a channel iterable
(`codegen_gate_park.c:1516`). Its message is stale: it says the plain
`for msg in ch:` is VM-only, but that lowers since gitea #732
(`emit_async_chan_for`, `codegen_async_loop.c:231`, docs/iterators.md
"ITER-CHAN native"). The original reason ("a channel has no index / length
to persist across a yield") does not apply to a channel: the loop's state is
the channel itself, which the plain chan-for already keeps across its park.

**Options.**
- (a) **Lower it**: the plain chan-for park loop plus the coop per-pass
  yield the other `coop for` walkers emit. Files: the gate arm and the loop
  emitter's coop flag. Small. Runtime cost: one yield check per pass, as
  every `coop for`.
- (b) Refuse `coop for` over a channel in the checker. A language narrowing
  with no reason: a channel that is never empty never parks, so the coop
  yield is what keeps such a loop fair.
- (c) Keep, and fix the stale message.

**Recommendation: (a)**, with the message fixed either way. The `coop for`
over a File (same gate, `:1507`) is the same shape and can ride the slice if
its probe is as clean. Slice ND-S4; pins: `cp_coop_chan_for` native, a
parity case with a bounded producer and a consumer-side count read after
the loop (an observable both schedulers agree on, unlike interleaved print
order), `parity-asan`.

---

## 3. C: a function value whose call can wait (DEC-567-9)

**The earlier ruling.** DEC-567-9 (a), 2026-10-16: VM-only for that round.
DEC-FX-5 (docs/function-effects-design.md section 6, ruled 2026-11-06): lower
a `parks` value natively as a state machine per lambda plus a SPAWN entry in
the closure record; a call through a `parks`-typed value is the E4
sync-call-to-async edge with a run-time target. That is FX3, "its own issue"
(DEC-FX-8). The issue number is not recorded in the tree.

**What changed since.** FX1 (effect inference, `tc_fx_settle`) and FX2 (the
`(int) parks -> int` spelling) landed, so the checker stamps `parks` on every
function type and the call site can read it: FX3's precondition is met.
Nothing in this round argues against the ruling.

**VM.** Runs all of them (a closure is a frame it suspends in place).

**Native, three rules, one cause.**
- a lambda body that calls a parking task: `codegen_gate.c:1364` (5);
- a parking task read as a function value: `codegen_gate.c:724`, text from
  `codegen_types_closure.c:177` (9);
- a function value bound to a slot of a WIDER function type,
  `codegen_gate_stmt.c:174` (5): a pure value in a `parks` slot (DEC-FX-3
  made pure <= parks) and a read-only task in a `(mut T)` slot. No adapter
  lowers either.

**Options.**
- (a) **FX3 as ruled, with one refinement: a pure value's record leaves the
  spawn entry NULL**, and a call through a `parks`-typed value tests it: NULL
  calls `fn` in place (no park), non-NULL takes the E4 edge. A pure value
  then fits a `parks` slot with no adapter, which retires the pure-into-parks
  half of the wider-slot rule for free. Files: `codegen_types_closure.c`
  (record, per-lambda state machine), the call-through-value emitter, the
  gate arms above, `capture_plan.c` unchanged (captures are the record's
  slots either way). Runtime cost: a `parks` call pays a hidden child and a
  park, as any sync call to a parking task; a pure value called through a
  `parks` slot pays one branch.
  **H1 at a run-time target.** The dynamic E4 edge copies the result, while
  the VM shares by frame, so a parking lambda that returns part of its
  argument or of a captured value meets the identity divergence of
  section 5.1. The target is unknown at the call site, so H1 is decided
  from the FUNCTION TYPE (DEC-967-3's type-level overlap: may the return
  type share a value with a parameter type or a capture?): a call whose
  type may alias declines natively until DEC-ND-7's uncopied result lands,
  then takes it.
- (b) FX3 as ruled, with a generated adapter per (pure value, parks slot)
  pair instead of the NULL test. More code, no gain.
- (c) Keep VM-only (DEC-FX-5's alternative).

**Recommendation: (a).** The `mut`-slot half of the wider-slot rule is a
different adapter (a read-only callee behind a `mut` signature needs no code
at all: the mut position is a permission, not a calling convention) and is a
plain gap: hand it to the NATIVE5 lane. Slices: ND-S5 = FX3's own slice plan
(docs/function-effects-design.md section 8: p30, a parking lambda in a
field, in a list, crossing; `parity-asan`), plus a pure lambda in a `parks`
slot, the 9 task-as-value programs, and a parking lambda returning part of
its argument (declines until DEC-ND-7, then an absolute pin of the VM's
identity result).

---

## 4. D: a File or Chan behind a protocol value crossing a task

**The asymmetry.** A SUM's variants are walked by the checker's reach walk
(docs/crossing-table-design.md "G4 as built"), so a sum that can hold a File
is refused at the crossing on both backends (probe d2: "a spawned task cannot
take Has as an argument: it holds a File"). A PROTOCOL's satisfiers are an
open set (DEC-741 (a), named at `crossing.c:140` and in
docs/lang/ref-13-the-standard-library-str-the-stringificatio.md "One rule
for every crossing edge"): the checker does not walk them, and the VM refuses
the crossing at run time, only when the value in hand holds the handle
(`vm_cow.inc:556`: "cannot cross the spawn argument: protocol Has holds a
File at Holder.f (open set)").

**Native.** Declines statically whenever any satisfier in the program
reaches a File or Chan: a spawn argument (`codegen_gate_spawn.c:929`), a
channel element (`codegen_gate_park.c:155`), a reply (`:104`), an ask
request (`:230`), an await / select result (`codegen_native.c:270`), a
`.deepcopy()` (`codegen_gate_call.c:96`). The census's 10 programs are 9
VM-fault pins (`vm__g741_*`, `vm__g4_*`, `vm__g767_*_long_name_*`,
`vm__g809_*`), where the crossing value DOES hold the handle, so both
backends refuse, and one checker case
(`g4_chan_elem_protocol_open_implementor_ok`). The same gate lines also
decline other shapes (polymorphic recursion through a Chan, a generic sum
variant result): those are not this question. The real loss is probe d1:
a protocol with one File-holding satisfier (used locally) and a crossing
value of another satisfier. The VM prints `1` then `41`; native declines
the whole program.

The VM refuses PER VALUE, not per variant: its deep copy meets the value's
leaves at run time (`cow_note_leaf`, `vm_cow.inc:1168`, `:1202`) and refuses
at the first handle it finds, so a satisfier whose `File | None` field holds
None, or whose container member is empty, crosses. The refused leaf set is
wider than File / Chan: a Socket, a `shared` collection and a future behind
a protocol are refused the same way.

(`g767_protocol_file_member_list_frame_*` decline earlier, at a
`List[File]` field, `codegen_native.c:1010`: a File inside a container has no
native form at all. That is a capability, not this question.)

**Options.**
- (a) **Native mirrors the VM's run-time refusal, per value.** The cgproto
  copy already dispatches on the variant tag (the map-threaded copier,
  gitea #832); for a satisfier whose shape can reach a refused leaf (a File,
  Socket, Chan, `shared` collection or future), the copy WALKS the value as
  the VM's does and raises the VM's fault, with the VM's path text and edge
  name, at the first refused leaf it actually meets (a None field or an
  empty container crosses). Copyable satisfiers copy as today. Files: the
  copy generator's per-value walk, the six gate arms above (each admits the
  type and names the variants that may refuse), the fault text from one shared helper so the two
  backends cannot drift. Runtime cost: none for copyable variants (the
  switch exists); a refusing variant faults. Risk: the fault position and
  text must match (the faultmsg census and parity both compare the fault
  line), and a Chan member's endpoint count must not be touched before the
  refusal.
- (b) **Close the set per program in the checker**: walk the satisfiers the
  program widens into P and refuse statically, as for a sum. Both backends
  agree at compile time, but d1 (which runs today) becomes a compile error,
  and so would any program with one handle-holding satisfier anywhere (the
  reason DEC-741 (a) chose a run-time refusal). Overturns a ruling.
- (c) Keep: native declines, the VM decides.

**Recommendation: (a).** It keeps DEC-741 (a) and makes the native backend
answer the same question at the same moment. Slice ND-S6 (one edge per
commit if large: E1 and E7 first, they are most of the pins); pins: each of
the 9 `vm__g*_faults` cases becomes a parity case (both backends fault with
the same line), probe d1 as an absolute `assert_codegen` case (`1`, `41`),
a satisfier with a `File | None` field holding None that crosses on both
backends, and `parity-asan` on a refusing Chan member (no endpoint leak).

---

## 5. E: three more families

### 5.1 E1: a sync-call result that may share an argument (H1, 30 programs)

**VM.** A sync call into a parking callee is a frame: its result is the very
object the callee built or received, so `return R(row)` where `row` is a
list taken from the argument shares it, and the caller sees a later append
(`native_sync_call_loop_var_outlives_bare_binding`: 2 on the VM).

**Native.** The callee runs as a hidden child; its result is COPIED back at
E4, which would print 1. `param_result_may_alias` (the #967 H1 rule,
docs/struct-borrow-crossing-design.md, DEC-967-3 and #991's flow-precise H1)
declines such a call: `codegen_classify_call.c:268` (receiver), `:350`
(struct argument), `:380` (container argument). The 30 programs are the H1
pins of #967 and #991; most diverge only by identity, as above.

**Options.**
- (a) **Hand the result back uncopied when H1 holds**: borrow the argument
  (struct or container) in the caller's frame, which #967's S4 (section 13 of
  docs/struct-borrow-crossing-design.md) does for every struct parameter, and skip the E4 copy, since the child already
  works in the caller's arena and pools (DEC-967-2, `task_borrows_caller_frame`):
  the result's memory is the caller's. That is the VM's semantics exactly.
  Files: the E4 fulfil (`lower_child_future_fulfill`), the H1 arms above,
  `codegen_cross.c`'s E4 cell gains a SHARE-under-borrow-frame mode. Runtime
  cost: a copy saved. Risk: the give-up edge (a caller that stops waiting
  leaks the frame, `velo__frame_leak`; a shared result must be leaked with
  it, never freed by the child), and a result minted in a child pool the
  frame does not hand down (H3's list must be complete for the result too).
- (b) Keep the declines. 30 pins, and a real program loses the native path
  whenever a parking helper returns part of its argument (a parser returning
  a slice of its input struct, a tree walker returning a node).
- (c) Run a parking callee inline as states of its caller (no hidden child,
  so no copy). The general answer, but it changes the sync-call-to-async
  lowering everywhere. Rejected for this round.

**Recommendation: (a), behind a lift-the-fence probe first** (#967's own
method: delete the H1 decline in a scratch copy, run the 30 pins through
`parity.sh` and `parity-asan.sh`, and read which diverge or leak). If the
probe finds a class the borrow frame does not cover, that class keeps its
decline with a narrower text. Slice ND-S7 (probe + implementation); pins:
the 30 cases flip to absolute `assert_codegen` cases with the VM's identity
result, `parity-asan` on each, plus a give-up case under a shutdown deadline.

The tuple-aliasing declines at a real spawn / await
(`codegen_gate_domain.c:197`, the tuple rows of `codegen_gate_spawn.c:994`)
look alike but are a different question: there the child is a real task, and
sharing would cross a task boundary. They stay with the crossing table.

### 5.2 E2: pipe-latched I/O outside a park position (8 programs, two kinds)

**VM.** In a program with a `pipe()` (the latch, docs/task-stdio-design.md),
a print is a park. The VM writes WITHOUT parking only where `vm->no_park` is
set: a generator run (`vm_gen.inc:482`), a dunder sub-VM (`vm_render.inc:85`,
`:482`) and a defer run at cancel time (`vm_task.inc:469`). There a full pipe
faults, and a write to a gone reader is dropped (`VM_TASK_ENDING`, `vm.c:1913`,
also gated on `no_park`). Everywhere else, an ordinary-exit `defer` body and a
lambda included, the VM PARKS at the write.

**Native.** Declines the task (`codegen_native.c:371` a print or File
operation outside a park position, `:378` a dunder, `:389` a generator;
`node_has_stray_pipe_io`, `codegen_classify.c:1008`), because the only
latched lowering is `emit_async_io_park`. docs/task-stdio-design.md "Limits"
records it. The 8 programs split:

| kind | programs | what the VM does |
|---|---|---|
| E2a a no-park context | `stdio_generator_prints_in_a_pipe_program`, `stdio_str_dunder_prints_in_a_pipe_program`, the three `stdio_cleanup_*_at_a_gone_reader` (5) | writes without parking: full pipe faults, gone reader drops |
| E2b a park position the native walkers do not reach | `stdio_print_in_defer_declines` (an ordinary-exit defer), `stdio_read_in_a_condition_declines` (a read in an `if` condition), `cp_file_io` (`return write(f, "note")`) (3) | parks |

**Options for E2a.**
- (a) **A no-park latched write natively, only in the VM's `no_park`
  contexts** (a generator body, a dunder, a cancel-time cleanup): try the
  write; a full pipe raises the VM's fault, a gone reader drops the write.
  One runtime helper beside `velo_lang_print_put_park`, read by the
  plain-function print emitter under the latch, and the context test the
  same one the VM sets `no_park` for. Runtime cost: none. Risk: the fault
  text and position must match, and "full" must be the same descriptor test
  on both backends (one helper, both backends call it).
- (b) Make those contexts parkable (a suspending generator is #568's).
  Both backends would change. Much larger.
- (c) Keep.

**E2b is not a no-park question**: the VM parks there, so a no-park write
would fault where the VM waits (a divergence). A read in a condition and a
write in a `return` are park-hoist shapes (DEC-ND-2: the hoist binds them
first, as it already does for a File read in THE NESTED READ SHAPE). A
print in an ordinary-exit `defer` body needs the defer emitter to host a
park (the cleanup-may-suspend machinery, docs/async-terminate.md); until
then it stays declined.

**Recommendation: (a) for E2a; E2b's read and write go to DEC-ND-2, the
defer print stays declined.** Slice ND-S8; pins: the 5 E2a cases as parity
cases, including one that fills a pipe from a generator so both backends
fault on the same line.

### 5.3 E3: a `__str__` that lowers only as a state machine (7 programs)

**VM.** Runs `str(b)` / `print(b)` / an f-string hole where `__str__` does a
`reply` (`reply_in_str_*`, gitea #1645): a dunder runs in a no-park sub-VM,
and the checker's no-suspend rule admits a `reply`.

**Native.** The `reply` makes the method a state machine with no plain
symbol (`struct_parking_str`, `codegen_feature_spawn.c:551`), and every
implicit `__str__` call site calls the plain symbol, so it declines:
`codegen_gate_call.c:706` (`str()`), `codegen_render.c:876` (print of the
struct), `:908` (a sum variant's `__str__`).

**Options.**
- (a) **Probe first**: if a `reply` never waits on the VM (it answers a
  pending ask's slot), give it a non-parking native lowering in a dunder, so
  `__str__` keeps a plain symbol. Small if the probe agrees.
- (b) Make the implicit call a park unit: the hoist binds `t = str(b)` and
  the root lowers as a sync call into `__str__`'s run_fn. A print's
  rendering walker calls `__str__` from deep inside a container walk, where
  no hoist reaches, so this covers `str()` only.
- (c) Keep.

**Recommendation: (a) after the probe; (c) if `reply` can wait.** Slice
ND-S9; pins: the 7 `reply_in_str_*` cases as parity cases.

**Probe (2026-12-03, built, DEC-ND-9 (a) taken).** `VELO_OP_CHAN_REPLY`
never parks (`vm_ops_chan.inc`); it takes the owed call from `vm->rq`, and a
dunder's sub-VM starts with an empty `rq`. Programs run on the VM:
- a server `recv`s a call, then `str(Box(inbox, req))` whose `__str__` replies:
  the reply faults inside the render, the asker sees `ask(): the receiver
  ended without replying`;
- the same with nothing owed: `reply() with no call owed on this channel` at
  the reply's line;
- `recv` in a `__str__` is a checker error (`'__str__' cannot suspend`);
- `Box(inbox, req).__str__()` called EXPLICITLY answers the call (an ordinary
  method frame of the caller's task).
So no shape waits; the one difference is explicit vs implicit, which the
lowering keeps by emitting both the run_fn and the render symbol.

---

## 6. What a ruling costs, side by side

| DEC | files (main) | slices | runtime cost | risk |
|---|---|---|---|---|
| ND-1 | `codegen_park_hoist.c` | 1, small | none | low |
| ND-2 | `codegen_park_hoist.c` | 1-3, medium | temps only | VM order per shape |
| ND-3 | `typecheck_derive_pfor.c` | 2 (refuse, widen) | a capture copy per chunk | low |
| ND-4 | `codegen_gate_park.c`, `codegen_async_loop.c` | 1, small | one yield check per pass | low |
| ND-5 | `codegen_types_closure.c`, call-through-value emitter, gate | FX3's plan | a hidden child per `parks` call | medium (new state machines) |
| ND-6 | copy generator, six gate arms, one shared fault helper | 1-2, medium | none for copyable variants | fault-line parity |
| ND-7 | E4 fulfil, `codegen_cross.c`, H1 arms | probe + 1, medium | a copy saved | give-up edge, H3 completeness |
| ND-8 | print runtime helper, plain print emitter | 1, small | none | fault-line parity |
| ND-9 | `reply` lowering in a dunder | probe + 1, small | none | depends on the probe |

---

## 7. Not design: left to the native-gaps lane or deliberate

| rule (first decline) | programs | owner / reason |
|---|---|---|
| comprehension in a non-root position (`codegen_gate.c:231`) | 17 | NATIVE5 (incl. comprehension inside a lambda) |
| lambda in a struct method (`codegen_gate.c:1139`) | 3 | NATIVE5 |
| `await h ! TaskFault` not a whole binding (`codegen_native.c:235`) | 4 | NATIVE5 |
| `or` pattern at a tuple position (`codegen_gate_pattern.c:285`) | 1 | NATIVE5 |
| read-only task into a `(mut T)` slot (half of `codegen_gate_stmt.c:174`) | part of 5 | NATIVE5 (section 3) |
| generic statement decline with no leaf rule (`codegen_gate_stmt.c:1241`, typecheck cases) | 4 | NATIVE5: name the leaf with `CG_DECLINE` first |
| `vm_only_*`, `bool_is_int`, `retype_sum_none_slot`, `del_fallible_key_vm` | 5 | deliberate VM-only pins |
| caps (`VELO_GEN_MAX_*`, `CG_CNAME_BUF_MAX`, the 512-byte mangle cap) | 6 | deliberate, pinned at the cap |
| copy-generator and crossing-table declines (`copygen_*`, `tuple_*_crossing_declines`, the E2/E4 `struct_handle_*` rows) | about 40 | the crossing table's own cell-by-cell widenings (docs/crossing-table-design.md S4+) |
| Domain-body allow-list (`codegen_gate_domain.c:842`, `:1484`, `:1407`) | 11 | plain gaps of `native_domain_ok` |

---

## 8. Decisions for the user — DEC-ND-\*

Each has a RECOMMENDATION; rule "as recommended" or pick an alternative.

- **DEC-ND-1 — a parking task nothing calls.** RECOMMENDATION: **(a) the
  park hoist rewrites every task with a body**, so a dead task's nested park
  no longer declines its program. *Alternatives:* (b) `program_is_native`
  skips unreached tasks (changes the meaning for libraries and module entry
  points); (c) keep.

- **DEC-ND-2 — the park hoist's refusals.** RECOMMENDATION: **(a) desugar
  each refused shape into statements in the hoist, VM order pinned per
  shape**, all eleven shapes in this order: chain tail, comprehension
  element / filter, target index, compound field store, keyword arguments,
  expected-type sibling (an annotated temp), a `with` header's operand, a
  fallible TLS park in a `return`, a scalar `await` in a conditional arm,
  and E2b's two (a File read in an `if` condition, a write in a `return`;
  section 5.2). *Alternatives:* (b) keep the named declines (the
  bind-first spelling lowers); (c) a resumable expression lowering
  (rejected: a resume state in every expression emitter).

- **DEC-ND-3 — `parallel for` shapes the desugar refuses.** RECOMMENDATION:
  **widen the desugar for an inferred result and for container and pure
  function-value captures (copied in, once per chunk); refuse in the checker,
  with the reason, a rank >= 3 result, more than 14 captures and an extent
  that disagrees with `range`.** After it no accepted `parallel for` reaches
  a backend undesugared. *Alternatives:* (a-only) refuse every refused shape
  in the checker; (b-only) widen everything, incl. rank >= 3 and a captures
  struct; (c) keep (the VM fails at run time).

- **DEC-ND-4 — `coop for` over a channel.** RECOMMENDATION: **(a) lower it
  (the chan-for park loop plus the coop yield); fix the stale decline text
  either way; the File twin rides along if its probe is clean.**
  *Alternatives:* (b) refuse it in the checker; (c) keep.

- **DEC-ND-5 — a function value whose call can wait (DEC-567-9 / DEC-FX-5).**
  RECOMMENDATION: **confirm FX3 as ruled (nothing has changed against it; its
  precondition, the `parks` effect on the type, has landed), with a NULL
  spawn entry marking a pure value so a pure value fits a `parks` slot with
  no adapter; schedule FX3 (main to supply or file its issue).**
  *Alternatives:* (b) a generated adapter per pure-into-parks pair; (c) keep
  VM-only.

- **DEC-ND-6 — a File / Socket / Chan behind a protocol value at a task
  crossing.** RECOMMENDATION: **(a) native admits the protocol type and
  refuses at run time, per VALUE (the copy walks the value and refuses at
  the first File, Socket, Chan, `shared` collection or future it meets, as
  the VM's copy does), with the VM's fault text from one shared helper**, keeping DEC-741 (a). *Alternatives:* (b) the checker closes the
  satisfier set per program and refuses statically (overturns DEC-741 (a);
  refuses programs that run today); (c) keep the static native decline.

- **DEC-ND-7 — a sync-call result that may share an argument (H1).**
  RECOMMENDATION: **(a) when H1 holds, borrow the argument and hand the
  result back uncopied in the caller's borrow frame, after a lift-the-fence
  probe of the 30 pins**; a class the probe shows unsafe keeps a narrower
  decline. *Alternatives:* (b) keep the declines; (c) inline a parking
  callee into its caller's state machine (rejected this round).

- **DEC-ND-8 — pipe-latched I/O in a context that cannot park.**
  RECOMMENDATION: **(a) a native no-park latched write that does what the VM
  does (a full pipe faults; a write to a gone reader drops), one helper both
  backends call, ONLY in the VM's `no_park` contexts (a generator body, a
  dunder, a cancel-time cleanup); E2b's read and write go to DEC-ND-2, and a
  print in an ordinary-exit `defer` stays declined (the VM parks there).**
  *Alternatives:* (b) make those contexts parkable on both backends (#568
  for generators; much larger); (c) keep.

- **DEC-ND-9 — a `__str__` with no plain symbol (a `reply` in it).**
  RECOMMENDATION: **(a) probe whether a `reply` can wait on the VM; if not,
  lower it without a park in a dunder so `__str__` keeps a plain symbol; if
  it can, (c) keep.** *Alternatives:* (b) hoist `str(b)` as a park unit
  (covers `str()` only, never a print's container walk).

---

## 9. Slice ladder (if every DEC rules as recommended)

| slice | content | pins |
|---|---|---|
| ND-S1 | the hoist rewrites every task with a body | the 8 `chan_bind_plan` programs emit; a parity case with a dead parking task |
| ND-S2 | the hoist desugars the refused shapes (chain, comprehension, target index, compound store, keywords, expected type, `with` header, fallible TLS `return`, scalar `await` in a conditional arm, E2b's read in a condition and write in a `return`) | `stdio_read_in_a_condition_declines` and `cp_file_io` native; each `park_hoist_*_declines` case flips to `assert_codegen` with a `print` in every operand; `vm__call_scope_parks` native; `parity-asan` per shape |
| ND-S3a | the checker refuses rank >= 3, > 14 captures, a disagreeing extent | the 4 programs section 2.1 sends to S3a become `_err` cases with the message |
| ND-S3b | the desugar takes an inferred result and container / pure function-value captures | the 7 programs section 2.1 sends to S3b run on both backends (`test_lang_parity`); `parity-asan` on a captured List |
| ND-S4 (built; File declined, see Current state) | `coop for` over a channel (and a File, if clean) | `cp_coop_chan_for` native; a fast-producer parity case; `parity-asan` |
| ND-S5 | FX3 (docs/function-effects-design.md section 8) + the NULL spawn entry | p30; a parking lambda in a field, a list, crossing; a pure lambda in a `parks` slot; the 9 task-as-value programs |
| ND-S6 | per-value run-time refusal at the six protocol crossings (DONE: spawn argument, channel element (send, ask request), channel reply, await result, select capture, `.deepcopy()`, File / Socket / Chan / shared leaves; open: the future leaf) | the 9 `vm__g*_faults` cases as parity cases (same fault line); probe d1 absolute (`1`, `41`); a None-valued `File \| None` field crossing on both; `parity-asan` on a Chan member |
| ND-S7 | probe, then the uncopied E4 result under a borrow frame | the 30 H1 pins as absolute cases with the VM's result; a shutdown-deadline give-up case; `parity-asan` |
| ND-S8 | a no-park latched write natively, in the VM's `no_park` contexts | the 5 E2a cases as parity cases; a generator filling a pipe faults on the same line |
| ND-S9 | probe `reply`'s VM behaviour, then a plain-symbol `__str__` | the 7 `reply_in_str_*` cases as parity cases |

**ND-S6 as built (gitea #1800, DEC-ND-6 (a) ruled 2026-12-03): the spawn
argument edge.** A File / Socket behind a protocol value at a spawn argument
is refused per VALUE at run time by the native copy, in the VM's words and at
the VM's position (one wording, `include/velo/lang/crossnote.h`, which the
VM's deep copy and the emitted C both build; `vm_cow.inc` keeps no second
copy). Gate: under the spawn-argument crossing only (`cg_refuse_edge_set`,
set by `cg_crossing`), a protocol satisfier that is not copyable but would be
if its File / Socket fields were carried bitwise counts as copyable
(`satisfier_refusal_copyable`: not generic, exactly one protocol, no cyclic
struct path; handles inside containers and tuples keep their decline). Emitter:
such a struct (`struct_decl_refusal_capable`) gets a copy function (handle
fields inert, never reached with a handle), a check `velo_cgrefuse_<S>` that
walks its fields in the VM's order and a case in `velo_cgrefuse_proto`, which
`velo_cgproto_copy__rec` asks first; the spawn emitter clears the note
(`velo_cgcross_open(false)`), copies, and latches the refusal as the spawn's fault
(`velo_cgcross_fault`, `cgrt.h`) so the statement's own fault guard stamps the
site. Pins: `131_protocol_refusal.velo` (`test_protocol_refusal_spawn_arg`).
**The channel element edge** (send, ask request) reads the same note:
`cg_crossing` sets the refusal for it unless the crossing's context says
`no_refusal` (the reply's gate still does), and `push_chan_env_build_open`
opens a window (`velo_cgcross_open(true)`) before the copy and closes it after
(`velo_cgcross_close`), raising `cannot cross the channel element: ...` as the
operation's fault; the send latches it (a program with a send and a
refusal-capable struct is `native_has_fallible`), the ask's held request is
dropped by its existing fault arm. An element refuses a Chan, shared
collection or served handle behind a protocol, which a spawn argument shares,
so the window carries a mode the per-value checks read
(`velo_cgcross_conduits`) and a struct holding such a field behind a protocol
is refusal-capable too (`struct_decl_refusal_capable`, level 2: not copyable
with conduits rejected, copyable once they are carried inert); a sum's
variants stay out of the dispatch (no protocol frame). Pins:
`131_protocol_refusal.velo` (`test_protocol_refusal_chan_elem`), the
`g4_protocol_chan_member_send_faults` shape as `prefuse_chan_elem_chan`.
**Remaining edges** (same machinery, each wired where `cg_crossing` sets the
edge and its emitter reads the note): channel reply (text edge "channel
reply"), await result, select capture, `.deepcopy()`; the future leaf; the
three
`g767_*_list_frame / outer_cut` cases decline earlier at a `List[File]` field
(no native form), which is a capability, not this slice.

**The channel reply edge (built).** The VM settles a refused reply in the
reply's result holder with its note and raises it at the asker's adopt
(`channel reply`); the replier goes on. Natively the reply gate no longer
opts out of the refusal (the `no_refusal` context flag is gone), the
envelope carries the note (`velo_cgchan_env.velo__note`, NULL on every other
envelope), the replier keeps it there (`velo_cgcross_keep`, copied into the
reply's region) instead of faulting, and the asker's reply take faults with
it (`velo_cgcross_fault_note`) at the ask, before the value is read. Pins:
`test_protocol_refusal_chan_reply` (File, Chan, a struct reply's protocol
field, a discarded ask in a loop; the other satisfier absolute).

**The await result and select capture edges (built).** The VM's child
copies its result into a holder with the note and finishes; the await's or
the winning select case's adopt raises it (`await result`, `select
capture`), a result nobody reads is no fault. Natively a child task whose
result is a protocol type crosses through the refusal
(`task_ret_refused_at_await`: `cg_crossing` refuses on the await and select
edges for a protocol value, conduits included); a sync call of it as an async
callee keeps its decline through the E4 cell, since the VM shares that
result. The child's fulfil opens a window
around `velo_cgproto_copy` and, on a refusal, publishes
`{VELO_CGPROTO_REFUSED_TAG, note}` (the note kept in the result's region);
`emit_await_region_read_ex` (the await, and the select capture through
`emit_await_region_read_refusable`) checks the tag, tracks the region, binds
nothing and bails at the statement's site. Still declined: a `! TaskFault` view of such a
result, at an await or a select case (named: its read has no refusal path),
and a struct result holding the protocol value. Pins: `test_protocol_refusal_await`.

Each slice updates this doc's Current state, keeps `examples_lower_natively`
from dropping, and re-runs the census (`tools/decline_census.sh`) to record
the rules it retired. ND-S2 follows ND-S1 (same pass); the others are
independent. ND-S5 touches the closure ABI and ND-S7 the E4 edge: neither
runs beside a lane in the same files.

---

## 10. Probes (base `0f1d23a9a`, `build/src/velo`, caged)

| probe | shape | result |
|---|---|---|
| a1 | `return recv(c)` and `f(recv(c)) + 1` in called tasks | native, `PARITY ok` |
| a2 | `return recv(c)` in a task nothing calls | declines at `codegen_gate.c:684` |
| a3 | recv in a ternary arm, `and`, a chain tail, a comprehension element, an index, an augmented local, a `while` condition | only the chain tail and the comprehension element decline |
| a5 | a3 without those two | native, `PARITY ok` |
| c1 | `f: (int) parks -> int = lambda v: slow(v) * 2` | declines at `codegen_gate.c:1364` |
| c2 | `f: (int) parks -> int = slow` | declines at `codegen_gate.c:724` |
| d1 | protocol `Has` with a File-holding `Holder` used locally; a `Plain` value spawned | VM prints 41; native declines at `codegen_gate_spawn.c:929` |
| d2 | the same with a sum `Holder \| Plain` | compile error on both backends ("it holds a File") |
| VM runs | `g741_..._spawn_arg_faults`, `g4_..._chan_member_send_faults`, `g4_..._await_faults` | run-time faults "cannot cross the <edge>: protocol P holds a File/Chan at S.f (open set)" |
| VM runs | the 6 `typecheck__*parallel*_ok` programs | run-time error "'parallel for' is not yet supported by this backend" |
