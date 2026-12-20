<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Compiler passes written in velo (gitea #351)

**Status:** the PILOT has shipped — one pass, the Opaque census, written in
velo, compiled to C with `--emit-lib`, checked in, linked into `velo`, called
synchronously by the C compiler through the #350 bridge, with the hand-written
C original kept behind a switch and proven equivalent over the whole corpus
(and, slot by slot, over a synthetic task that puts an `Opaque` everywhere
the corpus does not).
This note records what was chosen and why, what it costs, how the next pass
is added, and what stays in C.

## What shipped

| Piece | Where |
|---|---|
| The pass (velo source) | `src/velo/lang/passes/opaque_census.velo` — one `@export task collect(t: TaskDecl) -> List[int]` plus private walkers |
| The generated pair, CHECKED IN | `src/velo/lang/passes/opaque_census.gen.c` + `.gen.h` (R73 file names), compiled into `velo_lang` (`src/CMakeLists.txt`, `-fwrapv` like every emitted unit) |
| The C caller | `src/velo/lang/ast_roundtrip.c`, `census_by_pass` — run by `velo --ast-roundtrip --ast-census=<path>`, i.e. by `tools/ast_census.sh` (ctest `ast_roundtrip_census`) |
| The switch | `--ast-census-impl=<velo\|c>` (env `VELO_AST_CENSUS_IMPL`, the CLI spec's automatic twin); default `velo`. In C: `velo_ast_roundtrip_census_impl_t`, a parameter of `velo_ast_roundtrip_check_program` |
| Freshness | `passes_generated_fresh` (`tools/check_gen_fresh.sh`) is handed `src/velo/lang/passes`; the pair is recognised as a library unit by its `.gen.h` sibling and re-emitted with the cd-and-basenames spelling |
| Agreement | ctest `test_lang_opaque_census_pass` (`tests/integration/test_lang_opaque_census_pass.c`) |

Regenerate after editing the `.velo` (never hand-edit the `.gen` files):

```sh
cd src/velo/lang/passes && ../../../../build/src/velo --emit-lib \
    --emit-lib-header opaque_census.gen.h opaque_census.velo > opaque_census.gen.c
```

or `sh tools/check_gen_fresh.sh --fix build/src/velo modules src/velo/lang/passes`.

## Why the census, and not a checker/codegen shared predicate

The issue named two candidate families. The deciding question was which one
the curated `ast` surface can answer **in full** today, with **no new bridge
machinery**:

- **The #316 shared predicates** (`velo_ast_stmt_diverts` /
  `velo_ast_block_diverts` / `velo_ast_match_diverts` /
  `velo_ast_match_is_total`, ast.c) are the more "compiler-like" pass and
  would have been proven by byte-identical `--emit-c`. But every one of them
  reads shapes the curated surface does not carry: `MATCH` and `WITH` (the two
  largest `Opaque` kinds — 340 and 95 in the baseline), a `MATCH_CASE`'s
  pattern kind (`aux`) and guard, and the CHECKER-written enum-totality bit
  (`m->flag`), which no `ast` value curates at all. A velo version would see an
  `Opaque` where the answer lives, so it could only be written after #323
  curates `Match`/`With` and a `total` stamp — new curation, i.e. new
  machinery, and a design decision (whether checker stamps belong in the
  curated surface) this issue does not own.
- **The Opaque census** needs nothing the surface lacks: its input is a whole
  `TaskDecl` — which the bridge already marshals (`velo_exportvalue_to_mirror`
  over the pass's own shape table, the exact call the S5 corpus leg already
  makes) — its output is a `List[int]`, and the only fact it cannot compute in
  velo (an `Opaque`'s ORIGINAL node kind) is outside the curated surface by
  definition, so it belongs to the C caller anyway. The pass is a full
  visitor over every `Expr` / `Stmt` / `Type` slot of the curated surface —
  the shape every later pass will have — and its answer has an existing
  oracle (the hook) and an existing corpus gate with a checked-in baseline.

The split is therefore: **velo walks, C classifies.** `collect` returns the
handle of every `Opaque` it meets; `census_by_pass` resolves each handle
through the reflect ctx's own registry (`ctx->opaque_nodes`) and tallies the
node's kind. A handle registered for an EMPTY slot (`reflect_expr(NULL)`
registers a NULL node so the slot still holds a value) is no census entry —
the hook's own `node != NULL` rule. The walk deliberately ignores the `has_*`
flags: a slot the flag calls unused still holds a reflected value.

## The proof

The bar is #324 S1's — identical output, per program, not a matching total
that two compensating errors could satisfy. `test_lang_opaque_census_pass`
loads and checks every program under `examples/`, `apps-velo/`,
`modules/<name>/`, `bench/` and `src/velo/lang/stdlib/`, and every
`# @case` block of every `tests/lang_cases/<group>.velo` (written out as a
standalone program), runs `velo_ast_roundtrip_check_program` once per
implementation into two fresh reports, and requires the per-kind census AND
every outcome counter to be identical. Floors keep it from being vacuous
(≥ 200 files, ≥ 1000 case blocks, ≥ 400 Opaque nodes). A third, independent
reader — a hand-written C walk over the SAME mirror the pass receives — must
return the pass's handles in the same order.

**The corpus proves agreement only where Opaques actually occur.** A review's
drop-one-slot sweep (each of the pass's 51 walk calls replaced by `pass` in
turn, regenerated, rebuilt, re-run) found 23 slots the corpus never reaches
with an Opaque — every nested `Type`, `KwArg.value`, `Unary`, `Attr`,
`Index`, `Meta.args`, … — so skipping any one of them left the corpus case
green, and the hand walk could not help (it was written from the same field
list). The second case, `test_the_velo_pass_walks_every_slot`, closes that:
it builds a `TaskDecl` MIRROR directly in C with an `Opaque` in every slot
the pass walks — every `Expr`/`Stmt` variant field, all five nested-`Type`
lists, `Param.type_ann`, `ret_type`, `Let.type_ann`, `For.var_type`,
`Meta.args`/`kwargs`, `Call.kwargs`/`KwArg.value` — numbered in walk order,
63 handles, and requires `collect` to return exactly 0..62. So the corpus
case pins agreement with the C original where it matters in practice, and
the synthetic case pins the rest of the walk. **Re-run of the sweep after
it landed** (57 drop sites — every walker call, the per-element loop calls
and both `out.append`s — each in a scratch copy, regenerated, rebuilt, both
cases run): the synthetic case FAILS for **57 / 57**; the corpus case alone
fails for 28 and stays green for 29.

**Recorded run (2026-10-09, the commit that landed this):** 3272 programs
swept — 251 files + 3021 `lang_cases` blocks (1323 more failed the front end
on their own: rejection cases, cases that import a fixture beside them) —
23 836 tasks, 4810 Opaque nodes; **3272 / 3272 agree**, and the hand walk
agreed on all 2746 file-corpus tasks. The binary runs in ~10 s (Debug).

`tools/ast_census.sh` now runs the velo pass by default, so its baseline
comparison also covers it — but only in ONE direction: a pass that
UNDER-counts reads there as coverage IMPROVING, which that gate reports and
does not fail. That is why the agreement gate exists separately.

**Teeth** (each in a `tools/scratch_copy.sh` copy, never the lane tree):

1. *A wrong answer:* `_stmt`'s `If` arm stops walking `else_body`; the pair
   regenerated in the copy; the agreement binary FAILS — 93 programs named
   (`examples/http_routes.velo: C MATCH 19 / velo MATCH 17`, …), 3179 / 3272
   agree.
2. *A stale unit:* the same `.velo` edit WITHOUT regenerating;
   `check_gen_fresh.sh` exits 1, `STALE: src/velo/lang/passes/opaque_census.gen.c
   no longer matches …`, `fresh: 15 / 16`, with the cd-and-basenames fix line.
   (That run found the fix line's redirect re-resolving a RELATIVE unit path
   under the `cd`; it now names the unit by basename, and the selftest's
   assertion was tightened — red against the old script.)

## Cost

Measured on the 32-thread desktop, idle-ish (load average ≈ 0.5), Release
build (`-O2`), three runs of the agreement binary (they agreed to ±2 %;
middle values shown), timing with `velo_get_monotonic_time` around each stage
over the 2746 file-corpus tasks:

| Stage | Time | Per task |
|---|---|---|
| C original: what the hook adds to reflect (reflect with the tally hook − without) | 1.2–1.4 ms | ~0.5 µs |
| velo path: VM `TaskDecl` value → the pass's C mirror (`velo_exportvalue_to_mirror`) | 25.3 ms | ~9.2 µs |
| velo path: `opaque_census_collect` (in-copy into the library arena + walk + out-copy) | 4.6 ms | ~1.7 µs |
| a hand-written C walk over the same mirror (the code-quality baseline) | 0.4 ms | ~0.15 µs |

Whole round-trip sweep over all 3272 programs (reflect, census, reify,
compare): C 0.247 s, velo 0.523 s. At the CLI, where loading and checking
dominate: `velo --ast-roundtrip --ast-census` over every `examples/` +
`apps-velo/` program with a `main`, one process each, 3.06–3.17 s for `c`
vs 3.15–3.22 s for `velo` (+1.5–2.8 %).

Reading it: the census itself is **~23x** the C original's marginal cost,
and **~85 % of that is the bridge's VM-value → mirror conversion**, not the
pass. The pass call is ~11x a hand-written walk of the same mirror; that
call includes the `@export` wrapper's in-copy (rule 2: arguments are
deep-copied into the library's arena before the body runs) and the result's
out-copy as well as the generated walk, and the split between those was
NOT measured separately — the in-copy touches every node, so it is the
likely bulk, but that is an inference. (The per-stage rows also leave out
`census_by_pass`'s per-task arena and converter-ctx setup; the whole-sweep
row includes it.) Two consequences for the next pass:

- A pass is cheap only if the compiler can hand it a mirror without the VM
  value in the middle. Today `astvalue.c` is the one copy of node-shape
  knowledge (DEC-X-9), so the path is node → VM value → mirror; a direct
  node → mirror reflect would remove the dominant term, at the price of a
  second marshaller that DEC-X-9 deliberately refused. Revisit only when a
  pass sits on a hot path.
- A read-only pass pays the in-copy for nothing. An opt-in "borrowed, not
  copied" argument mode for `@export` (sound only for a pass that neither
  retains nor mutates its input) is the other lever.

Neither matters for this pass, which runs only under `--ast-roundtrip`.

## How the next pass is added

1. **Check the surface first.** Write down every node shape the pass reads.
   If any is `Opaque` today (`docs/reports/ast-opaque-baseline.txt`; `MATCH`,
   `WITH`, `COMPREHENSION`, `LAMBDA`, `YIELD` at the time of writing) or is a
   CHECKER stamp (`rtype`, `resolved_decl`, `aux`, a `MATCH`'s totality
   `flag`), the pass cannot be written yet — curate first (#323), which is
   its own slice with its own round-trip proof.
2. Put `src/velo/lang/passes/<pass>.velo` beside this one: `@abi[prefix=...]`
   at the top (it merges all of `ast`, and `velo_lang` links into every
   emitted program, so the default `velo_user_` would collide with a user's
   own task names), `from ast import *`, `@export` on the entry point(s).
   Match the native gate's limits as `opaque_census.velo` does: one capture
   NAME per type across a `match`, at most 16 names, `_` for the rest.
3. Emit with the cd-and-basenames spelling (above); add
   `velo/lang/passes/<pass>.gen.c` to `velo_lang` with the `-fwrapv` property.
   The freshness gate, `.clang-format-ignore`, the tidy target's `*.gen.c`
   exclusion and the two diff-tidy pathspecs (`tools/verify.sh`,
   `.githooks/pre-commit`) all key on the directory or the `.gen` infix, so a
   second pass here needs NO edit to any of them.
4. Call it from C: `velo_export_arena_create`, `<pass>_init` (idempotent;
   pair it with `<pass>_fini`), convert the input with
   `velo_exportvalue_to_mirror` / `velo_astexport_reflect_*` and the pass's
   own `<pass>_shape_ast_<Type>` / `<pass>_sum_ast_<X>`, check the
   `velo_export_err_t`, and turn a fault or refusal into a named diagnostic —
   never a silent "no answer".
5. Keep the C original behind a switch until an agreement gate over the whole
   corpus holds, on the `test_lang_opaque_census_pass` pattern: both
   implementations, per program, identical output, with floors. Then plant a
   wrong answer and a stale unit in a scratch copy and record both failures.
6. Measure: the bridge term above will be there; record it with the method.

**Editing the curated surface regenerates every pass.** A pass's unit
carries its own copy of every `ast` struct it reaches and a shape table for
each, so any change to `src/velo/lang/stdlib/ast.velo`'s curated structs
makes every checked-in pass stale. That fails LOUDLY on both sides: the
freshness gate names the pair, and at run time `exportvalue.c` validates a
shape against its declaration (field count and every field name) and refuses
a mismatch, which `census_by_pass` turns into the task's ERROR — never a
silently wrong census. Run `check_gen_fresh.sh --fix` after editing `ast.velo`.

## What stays in C, and why

- **The classification of an `Opaque`.** Its original kind is outside the
  curated surface by definition; only the C side's registry can name it.
- **The marshallers** (`astvalue.c`, `exportvalue.c`) and the shape tables'
  reader — the bridge is what a velo pass stands on, and it must exist before
  velo is built.
- **Anything a checker stamp decides** (`rtype`, `resolved_decl`, call/attr
  `aux`, match totality): those are written by `typecheck.c` onto the node and
  are not curated `ast` values. A pass that needs them is a checker or
  backend pass, and moving one into velo first needs a ruling on whether
  resolved facts belong in the curated surface (#323's resolved-AST contract
  is the C-side answer today).
- **The bootstrap itself.** `velo` cannot build without the checked-in pair;
  a pass that the compiler NEEDS to compile any program would make a stale or
  broken pair a broken compiler, recoverable only from git. This pilot sits
  on a diagnostic-tool path (`--ast-roundtrip`) on purpose; a pass on the
  main compile path should keep its C original alive behind the switch for at
  least a release, so a bad regenerate can be bypassed without a revert.

## Follow-ups (not done here)

- The `velo` binary now links an `--emit-lib` library that imports `ast`, so
  `--ast-roundtrip` could run the S5 BRIDGE leg itself
  (`velo_ast_roundtrip_bridge_t { &opaque_census_shape_ast_TaskDecl }`) —
  today only `test_lang_astexport` runs it. Left out to keep this slice's
  behaviour change to the census.
- The two cost levers above (a direct node → mirror reflect; a borrowed
  `@export` argument mode) if a pass ever lands on a hot path.
