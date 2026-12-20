<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Generating codegen tables from velo (gitea #324)

`#312`'s statement shapes, `#313`'s operand-order table, and `#314`'s
crossing table are all, per the issue, "nearly data already". This is S1: a
pilot on ONE table, plus the machinery every later table reuses — written as
a small velo spec that prints the C, checked in, and kept fresh by a ctest
gate. It is the cheap self-hosting step: velo enters its own codegen without
porting the emitter that reads the table.

## Picking the pilot table

Three candidates were read before choosing:

- **`cg_expr_operands`** (`#313`, `src/velo/lang/codegen_seq.c`) — for an
  expression AST kind, which child subtrees are sequenceable operands and in
  what order. Exhaustive over all 70 `velo_ast_kind_t` values
  (`-Werror=switch`, no `default:` — `#312`'s own mechanism).
- **`classify_async_stmt`** (`#312`, `src/velo/lang/codegen_gate_domain.c`) — for a
  statement, which of ~20 `cg_stmt_shape_t` values it is. Written as an
  ordered sequence of `if (predicate) return SHAPE;` tests, where order is
  load-bearing for at least three shapes (the loop shapes are not mutually
  exclusive by their own tests alone) and several predicates
  (`async_stmt_binding` + a `switch` on the bound RHS's kind) decide between
  THREE different shapes from one call, not a 1:1 row.
- **`cg_crossing`** (`#314`, `src/velo/lang/codegen_cross.c`) — for a type
  class crossing a task/Domain boundary edge, how it crosses. Each cell is a
  `switch (cls)` whose body can itself branch on live properties of the type
  (`byref_copy_kind` reads `ctype_of`, `struct_is_extern_handle`,
  `container_elem_struct_of`, …), and S2's own doc says a cell's SHARE/COPY/
  BORROW answer may additionally depend on an AST-walk proof
  (`cg_cross_req_ok`) the table itself does not perform.

`cg_expr_operands` was chosen. Of its 70 kinds, **63 need no table entry at
all** (shape `NONE` — the function returns 0, whether because the kind never
reaches `lower_native_expr` or because it reaches it with at most one operand
/ an already-safe order / its own substitution seam) and **4 share one body**
(shape `ITEMS` — a list/tuple/set/dict literal passes `n->items` through in
source order). Both are **pure per-kind data**: a row says nothing but the
kind's name and which of the two shapes it is, and the C each shape emits is
fixed, identical text for every row of that shape. The other two candidates'
"rows" are not reducible to data this way without first smuggling real
control flow into what is supposed to be a readable list — exactly the shape
the issue says to avoid for a first slice. (They remain open for a later
slice, see "Next tables" below, once each is reduced the same way or the
cell/predicate signature is unified enough to make its *dispatch* the data,
not its body.)

Three kinds are **deliberately excluded** from the table: `BINARY`, `INDEX`,
`SLICE`. Each one's result depends on the live AST node (an operator token,
a static `ctype_of`, a tensor-slice predicate), not just on which AST kind it
is — real per-node logic, not data. They stay hand-written in
`codegen_seq.c`, immediately after the generated table's `#include`.

## Layout

```
tools/tables/expr_operands.velo              the spec (checked in, source of truth)
src/velo/lang/codegen_seq_operands.gen.inc   the generated output (checked in)
tools/tables/manifest.txt                    spec -> generated-file pairs
tools/check_table_gen_fresh.sh               the freshness gate
tools/check_table_gen_fresh_selftest.sh      the gate's own self-test
```

`codegen_seq.c`'s `cg_expr_operands` now reads:

```c
switch (n->kind) {
#include "velo/lang/codegen_seq_operands.gen.inc"

case VELO_AST_BINARY: { ... }   /* hand-written: real per-node logic */
case VELO_AST_INDEX: { ... }
case VELO_AST_SLICE: { ... }
}
```

The generated include contributes the `NONE` group's 63 fall-through case
labels sharing one `return 0;`, and the `ITEMS` group's 4 case labels sharing
one `for`-loop body — together with the three hand-written cases, every one
of the 70 kinds is covered exactly once, so `-Werror=switch`'s exhaustiveness
guarantee is unchanged: the switch still has no `default:`, and a new AST
kind added anywhere still fails the *build* (the include would need a new
row, or the switch stops being exhaustive and gcc/clang say so) rather than
silently returning 0.

## Why the generated file is checked in

`velo --emit-module`-style build-time generation (`cmake/VeloModule.cmake`)
is not available here for the reason the compiler passes are checked in
rather than emitted at build time (`docs/two-stage-build.md`, "Stays checked
in"): the spec is a velo *program*, which needs a *built*
`velo` to run — and `codegen_seq.c` compiles into `velo_lang`, which `velo`
itself links. Generating `codegen_seq_operands.gen.inc` at build time would
need the very binary the build is producing. A checked-in artefact breaks the
cycle: the default build just compiles a file that is already there.

The cost is drift, paid by `tools/check_table_gen_fresh.sh` (ctest case
`codegen_tables_generated_fresh`): it re-runs each spec in
`tools/tables/manifest.txt` with the just-built `velo` and diffs the result
against the checked-in file. `--fix` regenerates every stale table in place
with the exact command the gate itself runs.

This gate is a **sibling** to `tools/check_gen_fresh.sh`
(`passes_generated_fresh`), not an extra arm on it: that script
*discovers* its `<x>.velo -> <x>.gen.c` pairs by globbing a directory for
`*.gen.c` and swapping the suffix, because a module's spec and its generated
unit are always two files in the same directory. A codegen table's spec
lives under `tools/tables/`, but its generated output lives beside whichever
hand-written C `#include`s it (`src/velo/lang/` for this one) — there is no
path-suffix transform from one to the other, so the pairing is read from
`tools/tables/manifest.txt` instead. A manifest entry is also the ONE place a
new table gets registered (see below); a directory scan would discover a new
table's *generated file* automatically but still need a line telling the
gate which `.velo` regenerates it.

A manifest can go stale in the OTHER direction too — a `*.gen.inc` added to
the tree but never given a manifest line would look exactly like coverage
while being checked by nothing, the hole `tools/check_cases_registered.sh`
closes for an unregistered `@case`. `check_table_gen_fresh.sh` closes it the
same way: before checking anything, it finds every `*.gen.inc` under the
repo root and fails loudly (exit 2, naming the file) if one is not named by
any manifest line.

Emission is byte-deterministic for the same reason `check_gen_fresh.sh`'s
is: the spec is an ordinary velo program with no timestamp, no absolute
path, no build-id and no other source of nondeterminism, so two runs of the
same binary over the same spec produce identical output. If a future table's
spec ever needs something nondeterministic, this gate is the detector — it
will fail on an untouched tree, which is the correct way to learn that, not
a reason to loosen the comparison (the same rule `check_gen_fresh.sh`'s own
header states).

## Why the `.inc` is not an extra clang-format exemption

`codegen_seq_operands.gen.inc` is **emitted pre-formatted**: the spec prints
case labels at 4-space indent (the depth they land at once included into
`cg_expr_operands`' `switch`) and simple fixed bodies, verified by embedding
the generated text in a throwaway wrapper function/switch inside the real
tree (so `.clang-format`'s project config is found) and confirming
`clang-format -i` is a no-op on it. A second route — add the file to
`.clang-format-ignore`, the way the passes' `*.gen.c` are — was not needed: that
glob exists because a module's generated C is *not* byte-comparable with its
own clang-formatted self (gitea #233's emitter dropped its own
clang-format pass, so the two disagree on wrapping/spacing even at matching
indent), which is not true here — this generator's output is simple enough
to BE clang-format-clean as printed. Separately, `.inc` is not matched by
either the pre-commit hook's or `tools/verify.sh`'s clang-format rung in any
case (both glob `'*.c' '*.h'` only), so this file would not have been
mechanically gated either way; it is kept formatted as a courtesy to readers
of the generated output, not because a gate demands it.

## Adding the next table

1. Write `tools/tables/<name>.velo`: data (a `List` of rows, `struct`/`enum`
   as needed) plus a `main` that prints the generated C to stdout. Keep any
   row whose *value* needs real per-node logic (not just its kind/identity)
   OUT of the table — hand-write that case instead, the way `BINARY`/
   `INDEX`/`SLICE` stayed hand-written here.
2. Decide where the generated file lives (beside the C that `#include`s it)
   and name it `<something>.gen.inc` (or `.gen.c` if it is a whole
   translation unit rather than a switch fragment).
3. Add one line to `tools/tables/manifest.txt`: `<spec> <generated-file>`,
   both repo-root-relative.
4. `#include` the generated file at its use site; if replacing a hand-written
   `switch` body, keep the switch's own exhaustiveness property (no
   `default:` if the original had none).
5. Generate it the FIRST time with the plain redirect: `build/src/velo
   tools/tables/<name>.velo > <generated-file>` — the gate's own `--fix`
   cannot create a brand-new file (it refuses a manifest entry whose
   generated file does not exist yet with exit 2, "regenerate it first",
   the same way it refuses a missing spec), so this one run has to be by
   hand before the file exists. Every run AFTER that can use
   `tools/check_table_gen_fresh.sh --fix build/src/velo
   tools/tables/manifest.txt` instead, which also verifies the rest of the
   manifest stays fresh.
6. Prove behaviour-preservation the way S1 did: `--emit-c` byte-identical
   between a pre-change build and the post-change build, over `examples/`,
   `apps-velo/`, `modules/`, `bench/`.

`#312`'s shapes and `#314`'s crossing cells are the named next candidates.
Neither reduces to pure per-kind/per-cell data as cleanly as `cg_expr_operands`
did (see "Picking the pilot table" above) — the more likely path for each is
first to separate each row/cell into a data half (which shape / which
`arg_copy_kind_t`) and a residual hand-written predicate/branch, the same
split S1 made for `BINARY`/`INDEX`/`SLICE`, rather than to force the whole
function into one spec.

## Language-level notes

The spec program (`tools/tables/expr_operands.velo`) type-checks and runs
correctly on the VM. It also **lowers natively** (`--emit-c` succeeds, and
`tools/parity.sh` confirms the native and VM output agree byte-for-byte) —
not a requirement for this kind of program (a one-shot, build-time text
generator, never part of a runtime path), but worth recording since it was
not free: the first draft built its 67-row table as one `return [Row(...),
...]` list literal, which hit `cg_seq_group`'s existing per-statement
sequenced-call-argument budget (`codegen_seq.c`) and declined native
lowering with a clean, correct diagnostic — not a crash, not a language gap,
just a real resource cap. Restructuring to `mut rows: List[Row] = []` +
one `rows.append(Row(...))` call per row (one call per statement instead of
67 in one) avoided the cap and the program compiles natively. No language or
compiler gap was found; nothing needed fixing per CLAUDE.md's "FIX, don't go
around" rule, because there was nothing to go around — the cap is an
existing, intentional limit and the workaround is the same shape idiomatic
velo code already uses for a long list (build incrementally, not as one
giant literal). The budget was a fixed 64 temps then, later 4096; since
gitea #1522 it has no ceiling, so the one-literal form would lower too.

## Regenerate

```sh
build/src/velo tools/tables/expr_operands.velo \
    > src/velo/lang/codegen_seq_operands.gen.inc
# or, which also verifies freshness first:
tools/check_table_gen_fresh.sh --fix build/src/velo tools/tables/manifest.txt
```
