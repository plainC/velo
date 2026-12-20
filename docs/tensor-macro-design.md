<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Tensor/AI macros as the next macro-system dogfood (DEC-50-META) — design round

## Current state (2026-10-10): COMPLETE -- TM-S1..S7 + sections 9..17 shipped

Status: DEC-50-META epic (gitea #50) complete; DEC-TM-1..12 ruled and built;
the C `@grad` builtin is retired and `stdlib/autograd.velo` owns the name
`grad`. Later sections 9-17 are post-epic classifier-driven widenings, each
marked SHIPPED in its heading. Sections 0-8 are the original round and are
partly superseded (e.g. the extent ceiling of section 4 is gone: section 9).

Landed (short hashes from git log):
- Design round RULED: 1d4b6aa8; DEC-TM-9 ruling 6d3d314b
- TM-S1 @elementwise 55276329; TM-S2 MultiIndex 6a837da8
- TM-S3 task item macros 0d86d909; TM-S4 Type.extents 7de70c2b
- TM-S5 autograd v1 6e281ff3; TM-S6 relu/sum/matmul 28f22e84
- TM-S7 step 1 (ast fields) 7b22387b; step 2 (delete C @grad) 622855eb;
  review follow-up c68891bf
- s9 VJPs as loops (#113, C7) 4f8862f3; s10 multi-param @grad (#114, C8)
  abfd6c44, respelled @grad[constants=] (#145) 17fad6ed (+063ed1d6)
- s11 / broadcast, transcendentals, transpose (#115, C9) 9dd811bb
- s12 @elementwise non-literal count (#120, C10) aa818a20
- s13 run-time extents (#173, DEC-TM-16) 9b1f7759
- s14 singleton-axis broadcast adjoint (#174, DEC-T-BCAST) 1b12299b
- s15 constant scalar call in @grad body (#185, DEC-TM-17) 1920cff8
- s16 literal with scalar body-local (#186, DEC-TM-18) 40261f39
- s17 @tensor_opt CSE (#204): d72b96ee, fixes abdee983, c847ac75, b6c34007;
  item-macro hygiene fix (#355) 3a43aa17; source positions (#358) 9d3e969e

Open / residue:
- Section 8 honest list (items 2, 4, 5: nested expansion order, @capture-style
  loop var, loops/cross-task gradients). Item 1 (GAP-2/DEC-TM-6) was closed by
  TM-S4. Items 2-5 status unverified against later work.
- #204 shipped scope is CSE only; DCE and constant folding named in the issue
  were not shipped (see section 17 opening). #358 follow-up cited by section
  17 (D1) is landed per the commit above; exact doc wording unverified.

**Next slice reads:** @grad op set / refusals: "11. @grad's op set", "13.
Run-time tensor extents", "14. A stretched operand's adjoint", "15", "16".
New macro on the ast surface: "3. The crux", "5. DEC-TM-*" (DEC-TM-5..9),
"7. Pin and teeth plan". @tensor_opt work: "17. @tensor_opt" in full.
Skip sections 0-2 and 6 unless reopening a ruling.


**Status: SHIPPED — EPIC COMPLETE (2026-09-11). DEC-TM-1..12 all ruled and
built. TM-S1 (`@elementwise`), TM-S2 (`MultiIndex`), TM-S3 (task item
macros), TM-S4 (`Type.extents`), TM-S5 (`autograd` v1, elementwise), TM-S6
(`autograd` kernels: relu/sum/matmul, each teeth-proven against a planted
wrong VJP), and **TM-S7 (the epic's LAST slice) are all SHIPPED** (naming.md
R27..R31). DEC-TM-9 (retire the C `@grad`) is **DONE**: TM-S7
step 1 added
the additive `ast` fields (`Param.keyword_only`/`has_default`/`is_vararg`,
`TaskDecl.doc`) that close the residual permissiveness/wording gaps §4.2's
TM-S6 census named, reaching exact parity with the C builtin's refusal
surface; TM-S7 step 2 then deleted `synthesize_grad_tasks` (~1200 lines of
`typecheck.c`) and its `g_attrs` row, and handed the `@grad` NAME to the
macro (`stdlib/autograd.velo`'s exported task is now literally named
`grad`) — a caller now writes `from autograd import grad` then `@grad`,
identical surface to the retired builtin otherwise. Every `grad_*_exact`/
`_fd` numeric pin and every `autograd_cross_*_exact` cross-oracle case
(simplified to single-sided against the goldens the cross-oracle itself had
already proven, since the second side is now gone) still passes; see the
DEC-TM-9 section below for the full retirement record. Read-only census at
HEAD `8cd34453`; one scratchpad probe was RUN against the already-built
`build/src/velo` of that commit (no build, no tree change) — its output is
quoted verbatim in §3 because it is the crux of the whole round.

Cross-references: `docs/ai-language-design.md` N3 (DEC-50-META, the deferral
this round picks up), `docs/tensor-design.md` T5 (fusion) and T7 (autograd,
DEC-T7-1..6), `docs/macros-design.md` (DEC-MACRO-1..10, the macro model),
`docs/macro-hardening-design.md` (DEC-MHF-1..7, `StructDecl` by name, fallible
macros, `Nullable[T]`, bracket args), `docs/macro-codegen-design.md`
(DEC-MC-1..9, `Fail`/`Propagate`, the statement-macro binding mechanism),
`docs/json-lowering-design.md` (JL-S4, the queued un-cons-listing of the `ast`
module), and `src/velo/lang/stdlib/ast.velo` (the curated surface as shipped).

---

## 0. The one-paragraph recommendation

**The dogfood is `@grad` re-expressed as a stdlib macro (`autograd`), reached
through a smaller first rung, `@elementwise` — a user-written fused
elementwise kernel — because the two share their gaps and the first is
buildable on the shipped surface today.** A literal `@fused` macro is
*refused* as the dogfood: T5 already fuses `(a * b + c).relu()` automatically
with zero surface, a macro cannot reach the emitter's pass, and a macro-emitted
velo loop cannot beat it natively while being a large regression on the VM —
it would be redundant where it works and negative where it does not (§2.3).
What a macro CAN add that the builtins do not have is (i) elementwise
operations outside the closed kernel set (`exp`, `tanh`, a scalar broadcast,
division — `examples/grad_descent.velo` spells `w = w - lr * g` as a
hand-written per-element `while` for exactly this reason) and (ii) a
user-extensible autograd, where a new VJP is a velo edit rather than a
`typecheck.c` edit — and, if the macro reaches parity with the builtin, the
option of RETIRING ~1 200 lines of C (`synthesize_grad_tasks` and its helpers)
in favour of a worked example of DEC-50-META's own sentence: "when
[user-space comptime] lands the compiler-owned transforms become its worked
examples." The crux question — can a procedural macro walk an `Expr`
argument's tree? — has a measured answer: **yes, fully, for every curated
shape** (`(a * b + c).relu()` reflects as a complete `Call/Attr/Binary` tree),
and **three precise gaps** sit beside it: a multi-axis subscript `t[i, j]`
reflects as `Opaque` and cannot be built; a value-bracket type or constructor
(`Tensor[F32, [2, 3]]()`, `Array[F32, 8]`) reflects as `Opaque` and `ast.Type`
cannot spell one; and a TASK cannot be reflected at all (no `TaskDecl` input,
no item macro above a `task`, no top-level declaration output beyond method
injection). `@elementwise` needs none of them (flat views — `t.reshape[n]()`
is a single-arg bracket and round-trips — are the right kernel shape anyway,
the same flat walk `velo_cgtensor_flat` does). `autograd` needs all three.
Per the fix-don't-go-around policy, all three are fixed in the macro system,
in the order the ladder in §6 gives.

---

## 1. What DEC-50-META deferred, exactly

`docs/ai-language-design.md` N3 (lines 385-446) is the record. The relevant
sentences, verbatim:

- "The payoff case — fusing `relu(a * b + c)` chains into ONE loop so
  intermediates never touch memory — is a TREE-level emitter transform over
  T4 tensor expressions and lives in T5 with the kernels. Surface: a
  compiler-owned attribute (`@fused`-class) per DEC-50-META".
- "**Full user-space comptime metaprogramming is NOT declined: it moved to
  the GENERAL language roadmap as its own future epic** — … and when it lands
  the compiler-owned transforms become its worked examples."
- "**`@fused` WAS NOT BUILT, and that is the result rather than a
  shortfall.** Automatic fusion covers the payoff case with zero new surface
  … The attribute is therefore recorded as the ESCAPE HATCH for when
  automatic fusion chooses wrong, to be added when a case shows that it does
  — not ahead of one."
- T7's DEC-T7-2 chose "`@grad` task decorator synthesizing a `_grad` sibling
  (the `@derive` precedent)" over an expression-position `@grad(expr, wrt)`.

So what was deferred to the macro system is not a feature the language lacks;
it is the *ownership* of two transforms the compiler now owns in C. The
memory index records the roadmap step as "tensor/AI macro dogfood
(DEC-50-META … `@fused` kernel-fusion / `@grad` autograd deferred to the
macro system)". This round decides which of the two is the honest dogfood
and what it costs.

---

## 2. Verification — what exists as BUILTINS today

Read from `docs/tensor-design.md` T5/T7 "AS LANDED", `docs/lang/README.md`
§"Tensor", `src/velo/lang/typecheck.c` (`synthesize_grad_tasks` and the
`grad_*` helpers, ~lines 30440-31650) and `src/velo/lang/meta.c:182-197`.

### 2.1 The kernel set and automatic fusion (T5)

| exists | where | note |
|---|---|---|
| elementwise `+ - *` on two tensors of the SAME type | `velo_tensor_binop`, `tensorkern.h` | no broadcasting, no dtype promotion, "a tensor and a scalar do not mix", `/` undefined |
| `t.relu()`, `t.sum()`, `a.matmul(b)`, `a.matmul_accel(b)` | methods on the view seam | closed set; `sum` is a full reduce with a pinned accumulation order |
| views `reshape[n]()`, `transpose()`, `slice[lo, hi[, step]]()` | T4 | zero-copy; a transposed view is not contiguous |
| **automatic fusion** of a binding whose value is a chain of `+ - *`/`relu()` over NAMED tensors, ≥ 2 operators deep | `lower_fused_bind`, native only | two runtime conditions: operands contiguous AND the numerical guard DISARMED (an armed guard runs the unfused arm — a semantics requirement, not tuning: the VM materialises every intermediate and traps on it) |
| `parallel for` — a builder that computes every slot concurrently from a scalar (or row) tail expression | `docs/parallel-for.md` | one spawned child per iteration; NOT a fused loop, and its body may not write captured state |

**Not present, each a hand-written loop today:** `exp`/`tanh`/`sigmoid`
elementwise, tensor-scalar broadcast (`w - lr * g`), division, a mask/compare
kernel, an axis argument to `sum`. The `@fused` attribute itself is absent by
decision.

### 2.2 Autograd (T7) — a compile-time front-end transform

`@grad` is a `g_attrs` decorator row (`META_POS_TASK`, argless) whose entire
meaning lives in `typecheck.c`'s `synthesize_grad_tasks`, which runs **in the
synthesis band, BEFORE Pass 1** (the same band as `@derive` and the refinement
constructors — `macros-design.md` §1.6's table) and is therefore
**syntactic**: it never consults a resolved type. What it does, as landed:

- Reads the decorated task's params and body as AST; admits a straight-line
  three-address body (`LET` or first-occurrence bare `ASSIGN`; RHS one of
  IDENT alias, `+ - *` of two IDENTs, INDEX read of a rank-1 tracked tensor,
  INT/FLOAT literal, or one of `x.relu()`/`x.sum()`/`a.matmul(b)`/
  `a.matmul_accel(b)` on IDENT receivers); last statement `return <scalar
  local>`. Everything else is refused by a distinct pinned message (28
  `grad_*` refusal cases in `tests/lang_cases/meta.velo`).
- Fences: the FIRST Tensor parameter is differentiated (rank 1 or 2, float
  dtype, every extent a BARE integer literal ≤ `GRAD_MAX_EXTENT` 32, total
  elements ≤ `GRAD_MAX_ELEMS` 256); later Tensor params ride as constants
  (≤ `GRAD_MAX_CONSTS`); ≤ `GRAD_MAX_INSTRS` (32) instructions.
- Synthesizes a sibling `task <name>_grad(<params…>, <tparam>_grad:
  Tensor[…]) -> float` — an OUT-PARAMETER, because a Tensor is refused in a
  tuple (T3); the reverse sweep accumulates into an internal local and copies
  out element-by-element at the end.
- VJP emission shapes (`grad_emit_*`): `+ - *`/alias as whole-value
  `d_a = d_a + d_c [* b]` assignments; INDEX read as a scatter-add
  `d_a[i] = d_a[i] + d_c`; **relu and sum UNROLLED over every flat index**
  with `grad_index_lit` building a multi-axis subscript `x[i, j]` (an INDEX
  node whose second axis rides `items`); **matmul as two ordinary
  expressions** `dA = dC.matmul(B.transpose())`, `dB = A.transpose().matmul(dC)`
  riding the view machinery, with `matmul_accel` inherited by name
  (DEC-T7-4). Zero accumulators are minted as `Tensor[<dtype>, [<dims>]]()`
  constructor calls and out-parameter annotations as `Tensor[…]` TYPE nodes
  (`grad_tensor_type`).
- Evidence rule (T5/T6's, inherited): parity CANNOT see a wrong VJP (one
  transform feeds both backends), so every VJP is pinned against a
  central-difference oracle (`grad_*_fd`) plus binary32-exact hand cases.

**Therefore a macro `@grad` would be a RE-IMPLEMENTATION, and the builtin is
its oracle** — two implementations, one answer, the `examples/tensor_kernels.
velo` pattern (matmul by kernel vs. by triple loop) applied to a compiler
pass. That is a stronger test than the builtin itself ever had, and it is
what makes the re-expression a dogfood rather than a duplicate.

### 2.3 What a literal `@fused` macro would and would not add — REDUNDANT

A macro named `@fused(expr)` that takes `(a * b + c).relu()` and returns a
fused loop would:

- **natively**, compete with `lower_fused_bind`, which already fuses that
  statement into one `velo_cgtensor_*` flat loop with no surface. A
  macro-emitted velo loop over `velo_cgarray` index reads (each a rank/bounds
  check plus a dtype conversion) is not obviously vectorisable and cannot be
  faster than the emitter's own flat loop over raw storage; at best it ties.
- **on the VM**, replace ONE kernel call (a C loop) with an interpreted
  per-element loop — orders of magnitude slower. The VM never fuses today and
  does not need to; a macro would make it *worse*.
- **not** be the N3 escape hatch: the hatch is "make the emitter's pass
  decide differently"; a macro cannot reach `lower_fused_bind` at all.

So `@fused`-as-re-expression is flagged as REDUNDANT (natively) and NEGATIVE
(VM), and this round does not propose it. The *class* it belongs to —
"the user names the fused loop body" — is the useful thing, and it is useful
precisely where the builtin kernel set stops: §4's `@elementwise`.

---

## 3. The crux — can a procedural macro see an `Expr` argument's TREE?

### 3.1 Measured (scratchpad probe against `build/src/velo` @ `8cd34453`)

A `@macro task show(e: Expr) -> Expr` returning a `Str` literal that renders
`e`'s reflected tree (a `match` over every curated variant), invoked in
`main` on six shapes a tensor macro would have to read or build:

```
chain:   Call(Attr(Binary(0, Binary(2, Ident(a), Ident(b)), Ident(c)), relu), [])
index2:  OPAQUE
index1:  Index(Ident(a), Ident(i))
ctor:    Call(OPAQUE, [])
reshape: Call(Index(Attr(Ident(a), reshape), Int(6)), [])
attrcall:Call(Attr(Call(Attr(Ident(a), matmul), [Ident(b)]), transpose), [])
lambda:  OPAQUE
listarg: ListLit([Ident(a), Ident(b)])
```

(`0` = `BinOp.ADD`, `2` = `BinOp.MUL`; the probe is
`scratchpad/probe_reflect.velo`, not checked in — it is a design-round
artefact, and the slice that needs it writes it as a real case.)

Read against the code:

- **The tree IS reflected, recursively and completely, for every curated
  kind.** `reflect_expr` (`astvalue.c:599-773`) recurses into `Binary.lhs/rhs`,
  `Unary.operand`, `Call.callee/args`, `Attr.base`, `Index.base/index`,
  `Propagate.value`, and every `ListLit`/`TupleLit` element; there is no depth
  cap on reflect (reify has `VELO_ASTVALUE_REIFY_MAX_DEPTH` 200, ample for a
  kernel body). A macro `match`es it exactly as `examples/macro_procedural.
  velo`'s `double_expr` does, and can REBUILD a modified tree with the same
  constructors — a tree rewrite (substitute `Ident("x")` → `Index(Ident("fa"),
  Ident("k"))`) is ordinary velo over the sum type. **Tree-walking is not the
  gap.**
- **GAP-1 — a multi-axis subscript.** `a[i, j]` parses as `VELO_AST_INDEX`
  with `b = i` and the second axis in `items` (`parser.c:1372-1397`);
  `reflect_expr`'s INDEX arm sends `items.count > 0` to `Opaque` (`:722-726`,
  written for the explicit-generic-instantiation case `f[8, 4]` before
  tensors existed); the reify arm (`:1618-1630`) writes only `a`/`b`, so a
  macro cannot BUILD one either. `Index` is documented as "a single-argument
  subscript" (`ast.velo:173-178`). Every rank-2 element access — the relu
  mask `x[i, j] > 0.0`, the sum broadcast, the out-parameter copy-out — is
  exactly this shape in the builtin (`grad_index_lit`, `typecheck.c:30149`).
- **GAP-2 — a value-bracket type or constructor.** `Tensor[F32, [2, 3]]()`
  is a CALL whose callee is an INDEX with `items` → `Call(Opaque, [])`: a
  macro can carry and splice it (if the CALLER wrote it and passed it as an
  argument) but never construct one. As a TYPE ANNOTATION, `parse_type`
  (`parser.c:558-592`) stores `items = [TYPE(F32), LIST-expr([2, 3])]`, and
  `reflect_type` (`astvalue.c:480-510`) reads only `text` + `items`
  recursively as `Type`s — so the shape list reflects as a `Type` with an
  EMPTY name whose "args" are `Type("2")`, `Type("3")` (the same lossy corner
  `macro-hardening-design.md` §1.3 already records for `FUNC_TYPE`). Reified
  back, a `Type` mints a TYPE node, not the INT-expression extent
  `ty_from_annotation`'s Tensor arm reads (this last half is read, not
  probed — the first `autograd` slice probes it before designing the fix).
  `ast.Type` is "name + generic args" by contract (`ast.velo:104-111`); it
  has no extent slot. `Param.type_ann`/`Let.type_ann` therefore cannot spell
  `w_grad: Tensor[F32, [1, 4]]`.
- **GAP-3 — a task declaration.** `TaskDecl` is OUTPUT-only ("the marshaller
  only ever REIFIES a TaskDecl … there is no reflect direction",
  `ast.velo:434-449`); an item macro's sole reflected input is `StructDecl`,
  and "a macro above a `task` or `enum`, a macro that *replaces* a top-level
  declaration outright" is in the README's "What v1 does not do"; `DeclList`
  output is injected as METHODS onto a struct via `derive_inject`, never
  appended as a top-level task. DEC-MACRO-6's original general form ("`@name
  [args]` above a `task`/`struct`/`enum` … result is `List[Decl]` that
  REPLACES it") was deliberately narrowed by S4 to method injection, for two
  reasons the S4 header gives: the Pass-0 table-sizing question for
  STRUCT/ENUM replacement, and enum methods not existing yet. **Neither
  reason applies to APPENDING a task**: tasks are collected in Pass 1, and
  appending a synthesized task before Pass 1 is literally what
  `synthesize_grad_tasks` does today in the same band.
- **Not a gap, but a boundary:** a procedural macro sees NO TYPES.
  `@typeof`/`@field_type` fold at the macro's DEFINITION (`macro-hardening-
  design.md` §1.2, DEC-MHF-1 rejected a resolved-`Type` parameter); a
  `StructDecl` arrives syntactic. This is the SAME posture the builtin
  `@grad` already lives in (synthesis band, literal extents only, "no folding
  before Pass 1"), so a macro `autograd` inherits the builtin's fences as
  design rather than as a loss. `@elementwise` needs no type either: the
  flat length is a caller-supplied literal the checker's own `reshape`
  count-check validates.
- **Lambda → `Opaque`.** Irrelevant to the recommended designs (the scalar
  body is an ordinary `Expr` over placeholder names, not a lambda), recorded
  so nobody reaches for one.
- **`t.reshape[n]()` ROUND-TRIPS** (`Call(Index(Attr(t, reshape), Int(n)),
  [])`) — a single-arg bracket is an ordinary `Index`. This is the flat-view
  route: every rank collapses to one `Array` view, single-index reads, one
  loop. It is not a workaround of GAP-1; it is the shape the native fusion
  pass itself uses (`velo_cgtensor_flat`, "a fused loop walks one flat
  index"), and it makes `@elementwise` rank-agnostic for free.

### 3.2 Where a macro can RUN, and what it can EMIT — verified against the shipped surface

| need | shipped? | mechanism |
|---|---|---|
| a statement macro emitting several statements with hygienic locals readable by its own later statements | yes | `-> Stmt` returning `Block(...)`, MC-S1's `macro_procedural_bind_once_read_twice` pin; DEC-MC-1(c) |
| `For` over `range(n)` with a nested body; `If`; `Assign` to an `Index` target | yes | curated `For`/`If`/`Assign`/`Index`; `range` is a builtin (free-ref hygiene admits builtins) |
| writing INTO a caller's tensor | yes | the caller's `out` is an `Ident` argument (a hole, resolves at the use site — `@swap(x, y)`'s posture); the macro takes a flat VIEW of it and writes through the alias |
| a list of inputs / placeholders as ONE argument | yes | a `ListLit` argument reflects element-by-element (`listarg` above); v1 has no variadic `List[Expr]` parameter (DEC-MC-6's deferred table), and this needs none |
| a usage error at the invocation | yes | `-> Stmt ! MacroError` (MHF-S1) |
| a top-level task as OUTPUT, a task as INPUT | **no — GAP-3** | item macros are struct-only; `TaskDecl` is output-only; output is method injection |
| a `Tensor[…]` annotation or constructor in emitted code | **no — GAP-2** | see §3.1 |
| `t[i, j]` in emitted code | **no — GAP-1** | see §3.1; the flat-view route avoids it where a flat walk is the right shape anyway |
| compile-time budget | yes | fuel 1 000 000 steps per invocation; a rewrite of a small scalar tree plus one loop is thousands of steps; `autograd`'s worst legal input (32 instrs, 256-element unrolls) is bounded by the same caps the builtin has, and must be measured in its slice |

### 3.3 The finding, in one sentence

**A procedural macro can walk and rewrite an `Expr` argument's tree today,
completely; what it cannot do is spell a TENSOR (a multi-axis subscript, a
shaped type or constructor) or see a TASK — three additive widenings of the
curated `ast` surface, none a change to the macro model.**

---

## 4. The two macros, concretely

### 4.1 `@elementwise` — a user-written fused elementwise kernel (the `@fused`-class escape hatch, generalised)

```velo
from elementwise import elementwise      # stdlib module, one macro
from math import exp

task sigmoid_into(mut out: Tensor[F32, [2, 3]], z: Tensor[F32, [2, 3]]):
    """out = 1 / (1 + exp(-z)), one pass."""
    @elementwise(6, out, [z], [x], 1.0 / (1.0 + exp(0.0 - x)))

task sgd_step(mut w: Tensor[F32, [1, 4]], g: Tensor[F32, [1, 4]], lr: float):
    """w = w - lr * g — what examples/grad_descent.velo writes by hand."""
    @elementwise(4, w, [w, g], [wi, gi], wi - lr * gi)
```

Signature: `@macro task elementwise(n: Expr, out: Expr, inputs: Expr,
names: Expr, body: Expr) -> Stmt ! MacroError`. Expansion (all names below
are macro binders, hygienically renamed `___X___<seq>`):

```velo
fo = out.reshape[6]()          # flat view of the caller's out — writes alias it
fi0 = z.reshape[6]()           # one flat view per input
for k in range(6):
    fo[k] = 1.0 / (1.0 + exp(0.0 - fi0[k]))   # body with x -> fi0[k] substituted
```

What the macro checks at expansion (each a `MacroError` naming the problem):
`n` is an `Int` literal; `out` and every input is an `Ident`; `inputs` and
`names` are `ListLit`s of equal length, names distinct `Ident`s; the body
contains no `Opaque` (a lambda, a multi-index, a kwarg call — refused by
name rather than spliced blind). **Correction (TM-S1, as shipped): the
macro does NOT itself check "every placeholder the body names is in
`names`"** — it cannot, without re-deriving free-reference hygiene, and it
must not: `exp`/`lr` are legitimate free references the body is entitled to
make (they resolve in the CALLER's scope, next paragraph). The substitution
walk replaces only an `Ident` that matches a declared placeholder and
leaves every other `Ident` untouched; a body naming a placeholder-shaped
identifier that was never declared in `names` is therefore left as a
literal, undeclared name once spliced, and the ORDINARY checker reports it
as an unbound name — a compile error, never silently accepted and never a
wrong number. That IS the DEC-TM-3 hygiene guarantee, not a separate check.
What the CHECKER then enforces for free: `reshape[6]` on a `[2, 3]`
is the count-preserving check ("names both counts") — a wrong `n` is a
compile error; the body's arithmetic is type-checked at the splice site like
hand-written code; `exp` resolves in the CALLER's scope (the body is the
caller's own expression — free-ref hygiene never sees a macro-authored free
name here). Aliasing `w` as both `out` and an input is legal and correct:
each `k` reads then writes one slot.

Semantics to state plainly: the loop stores only the FINAL value per
element, so an ARMED numerical guard cannot observe an intermediate — the
same property the native fusion pass has when it fuses, and here it holds
IDENTICALLY on both backends because both run the same source loop (no
divergence is possible, which is what the T5 armed-guard rule exists to
protect). That is the explicit-request semantics DEC-50-META's escape hatch
was for. A non-contiguous operand (a transposed view) FAULTS at the
`reshape` with its position on both backends, where the automatic pass would
silently fall back; the macro's docstring says so.

What it delivers: every elementwise operation the closed kernel set lacks
(`exp`/`tanh`/scalar broadcast/division — via the scalar `/`, whose zero-
divisor fault answers T5's deferred "which element divided by zero" question
with the loop's own position), rank-agnostic, both backends, no C. And it
is the first macro that REWRITES an argument tree rather than only matching
it — the capability §3 measured, exercised.

What it does NOT claim: speed parity with the automatic pass. TM-S1 measures
one chain both ways on an idle box (the N3 recipe: `-O2`, 1024x1024 F32, 30
runs) and RECORDS the ratio; no gate reads it. If the macro loop is markedly
slower, that is a finding about the `velo_cgarray` element path under a
tight loop, recorded for the emitter, not a reason to change the macro.

### 4.2 `autograd` — `@grad` re-expressed as a procedural item macro

```velo
from autograd import autograd

@autograd
task loss(w: Tensor[F32, [1, 4]], x: Tensor[F32, [4, 1]], y: float) -> float:
    pred_t = w.matmul(x)
    pred = pred_t.sum()
    diff = pred - y
    return diff * diff        # v1 keeps the builtin's `return <local>` rule; shown loosened only as an example of what a velo VJP table could admit later
```

synthesizes `task loss_grad(w, x, y, w_grad: Tensor[F32, [1, 4]]) -> float`
— the builtin's exact contract (out-parameter, internal accumulator, copy-out,
`_grad` suffix, same fences and caps, same VJP shapes including matmul-via-
views and the unrolled relu/sum), so that `loss_grad` (builtin) and the
macro's sibling on an identical body are comparable TO THE BIT: same
operations in the same order on the same storage, so no tolerance is needed
in the cross-oracle (§7). Written in velo it is: a body walker over
`StmtList` producing an instruction list (a velo struct per instruction —
`op`, `dest`, `a`, `b`, shape), the backward-reachability mark, the reverse
sweep emitting `Assign`/`If`/`Let` statements, the copy-out, and one
`TaskDecl` returned in a `DeclList` that is appended as a TOP-LEVEL task.
Every fence message becomes a `MacroError` whose text is pinned like the 28
`grad_*` cases today.

Needs GAP-3 (reflect the decorated task; append a top-level task), GAP-2
(the out-parameter's `Tensor[…]` annotation and the accumulators'
constructors), GAP-1 (rank-2 element reads in the relu/sum unrolls and the
copy-out — or, if DEC-TM-5 rules the flat-view route for these too, the
`reshape` idiom instead; the recommendation keeps the builtin's shape so the
bitwise oracle holds).

Name: `@grad` is a builtin `g_attrs` row and "a built-in `@` form always
wins", so the macro cannot be spelled `@grad` while the C transform exists —
`autograd` (R5 lowercase attribute, borrowed ML vocabulary like `grad`); the
sibling keeps the `_grad` suffix so a caller's code is identical under either
decorator, and a task carrying BOTH decorators is refused by the existing
out-name collision check (two siblings named `loss_grad`). If DEC-TM-9 later
retires the C transform, `@grad` becomes free and the macro can take the
name (a one-row rename in the naming inventory).

**TM-S5 — AS LANDED (SHIPPED, `stdlib/autograd.velo`).** Ships exactly the
v1-elementwise scope DEC-TM-8(a) recommends: `Ident` alias, `+ - *` of two
tracked `Ident`s, an `Index` read of one element of a rank-1 tracked tensor,
`Int`/`Float` literals; `relu()`/`sum()`/`matmul()` declined by name
("not yet supported in @autograd v1", TM-S6). The mechanism follows
`synthesize_grad_tasks` step for step, with two properties this round did
not anticipate and TM-S5's own scratch probes found before writing the VJP
code: (1) a `Stmt`/`Expr` VALUE has no single-owner constraint the way a
`velo_ast_node_t*` does, so the forward pass's own statements are embedded
VERBATIM into the sibling body with no `velo_ast_clone` equivalent needed;
(2) DEC-MACRO-5's binder-hygiene, which protects a STATEMENT macro's own
locals at a splice site, does NOT extend to an ITEM macro's locals inside a
whole fresh sibling task it constructs — measured directly (two `Let`s of
one literal name compiled with no diagnostic, the later one silently
winning), so every name this macro mints is collision-checked EXPLICITLY
against the decorated task's own names (`_ag_name_is_bound`) rather than
trusted to hygiene; see `autograd.velo`'s own module header for the full
argument, and naming.md's R30 for the naming consequences (module-private
`_Ag*` structs and `_ag_*` helpers, the `ag_d__` minted-adjoint prefix).

THE THREE ORACLES (DEC-TM-10), independently exercised, not merely
implemented: per-op cross-oracle cases (alias/`+`/`-`/`*`/index, a
multi-instruction chain, and the alias+tensor-add double-contribution
shape `grad_alias_tensoradd_exact` already needed) each decorate an
IDENTICAL body once `@grad` and once `@autograd`, calling both siblings on
the same inputs and comparing gradients binary32-EXACT; the FD oracle is
the existing central-difference case re-pointed at the `@autograd` sibling
(same body, values and tolerance as `grad_elementwise_fd`); VM==native
holds on every case via the ordinary codegen-parity harness. A full
independent review PLANTED three defects into a scratch copy and confirmed
each is caught by the case that claims to pin it: a MUL adjoint reading the
wrong operand (`autograd_cross_ops_exact`, isolated distinct-operand MUL
case — the flagship `autograd_cross_elementwise_exact` case's own two
products are both SELF-multiplies and cannot see this class, a limit now
documented in that case's own docstring); a SUB sign flip (three cases);
and `_ag_mark_needed` seeded from the instruction list's own length instead
of the STORED return index (`autograd_unreached_instr_no_adjoint` — a real
bug this slice found and fixed in itself, not a hypothetical: the returned
value is not always the last-bound local, e.g. when a later binding is
never read).

Two reflection gaps beyond the three DEC-TM-6/7 GAP-1..3 items were found
and documented rather than absorbed (`autograd.velo`'s header has the
argument in full): `ast.Param` (TM-S3) has no keyword-only/starred/
defaulted flag, so such a parameter silently becomes an ordinary positional
one in the sibling (review-verified narrow: never a WRONG gradient, since
neither a parameter's calling convention nor its default enters the VJP
math — checked for both scalar AND Tensor roles, including the
differentiated parameter itself); and `ast.TaskDecl` has no `doc` field, so
every synthesized sibling prints a "no docstring" NOTE (visible on every
`@autograd` program, `examples/autograd_basic.velo` included) with no
macro-side workaround. Both are TM-S3 residue, named as TM-S6-or-later
compiler-C candidates (`Param.keyword_only`/`Param.has_default`/
`TaskDecl.doc`), not new TM-S5 surface, and neither blocks v1's correctness
claim.

**The compile-time bound §3.2's table left unmeasured**: the worst LEGAL
v1-elementwise input under the shared caps (a rank-1 `Tensor[F32, [32]]`,
30 chained tensor `+`/index instructions, every one backward-reachable) —
`--emit-c`, memory-caged per CLAUDE.md — took 0.08 s, against 0.07 s for
the equivalent hand-written `@grad` input; a rank-2 `[16, 16]` differentiated
parameter (whole-tensor ops only, in v1 — the 256-element copy-out is the
expensive part) took 0.12 s. No fuel pressure at either shape; the macro's
own fuel cost is a small multiple of the C transform's C-level work, not a
new order of magnitude.

No `.c` change was needed, confirmed against the three prerequisite gaps
this section names as closed (TM-S2's `MultiIndex`, TM-S4's
`Type.extents`, TM-S3's `TaskDecl` reflect + top-level append) — the "STOP
and REPORT a genuinely missing capability" escalation clause did not fire.

**TM-S6 — AS LANDED (SHIPPED, the three named kernels).** Adds `relu()`,
`sum()` and `matmul()`/`matmul_accel()` to `stdlib/autograd.velo`, mirroring
`grad_parse_kernel_call`/`grad_emit_relu`/`grad_emit_sum`/`grad_emit_matmul`
op for op (verified line-by-line against `typecheck.c` before writing any
test): relu's VJP is a masked scatter unrolled over the operand's flat
indices with the same strict `> 0.0` boundary convention as the C original;
sum's is the scalar adjoint broadcast into every element via the same
unroll shape as relu's; matmul's rides the same zero-copy transpose view
(`dA += dC.matmul(B.transpose())`, `dB += A.transpose().matmul(dC)`), with
`is_accel` inherited by both adjoint products exactly as DEC-T7-4 requires.
`grad_mark_needed`'s reachability rule (mark `a_name` for every non-literal
op, `b_name` only for add/sub/mul/matmul) is mirrored unchanged — relu/sum
have no `b_name` to mark, so no separate case was needed. No `.c` change:
the three kernels are ordinary `ast.Call`/`ast.Attr` shapes the existing
TM-S2/TM-S3/TM-S4 reflection surface already carries.

THE ORACLE, PER KERNEL, NOT MERELY PER SLICE: `autograd_cross_relu_exact`,
`autograd_cross_sum_exact` and `autograd_cross_matmul_exact` (the last on
NON-square operands, `grad_matmul_nonsquare_exact`'s own shape, chosen for
the same review reason that case itself was added — a square case cannot
tell a swapped result-shape or a wrong-side transpose from a correct one)
each decorate an IDENTICAL body once `@grad` and once `@autograd`, call
both siblings on the same inputs, and compare gradients element-by-element
binary32-EXACT, on top of the existing hand-exact numbers and ordinary
VM==native parity. A full teeth-proof (this slice, in a scratch copy,
`/var/tmp/velo-scratch`, never the tree under review) planted one wrong VJP
per kernel and confirmed each is caught by the matching case, not by some
other one:

- **relu** — flipped the mask test from `BinOp.GT` to `BinOp.LT` in
  `_ag_emit_relu` (line 934). `autograd_cross_relu_exact` failed:
  `Expected 1 Was 204` (204 = 4 + 8 + 64 + 128 — wrong `grad[0]`, wrong
  `grad[1]`, and both mismatch the builtin's `grad[0]`/`grad[1]`; `grad[2]`
  stayed correct by coincidence, since `w[2] == 0.0` satisfies neither `> 0`
  nor `< 0`).
- **sum** — changed the broadcast unroll's bound from `while j < total:` to
  `while j < 1:` in `_ag_emit_sum` (line 962), so only element 0 of the
  reduced tensor's adjoint receives the scalar contribution.
  `autograd_cross_sum_exact` failed: `Expected 1 Was 72` (72 = 8 + 64 —
  `grad[1]` stayed at its zero-initialised value instead of `-4.0`, and
  mismatches the builtin).
- **matmul** — dropped the `.transpose()` off the `dA` contribution's right
  operand in `_ag_emit_matmul` (line 988: `bT: Expr =
  _ag_method_call(Ident(ins.b_name), "transpose", [])` to `bT: Expr =
  Ident(ins.b_name)`), i.e. `dA = dC.matmul(B)` instead of
  `dC.matmul(B.transpose())`. Because the case uses NON-square operands
  (`p: Tensor[F32, [2, 3]]`, `q: Tensor[F32, [3, 2]]`), this is not merely a
  wrong number — it is an ill-typed program, and `autograd_cross_matmul_exact`
  failed at COMPILE time: `matmul()'s inner dimensions must agree:
  Tensor[F32, [2, 2]] has 2 columns, Tensor[F32, [3, 2]] has 3 rows`. This is
  the stronger of the two possible failure modes (a square case would have
  let a wrong-side transpose compile and produce a silently wrong number
  instead) and is exactly why the case rides the non-square shape rather
  than `grad_matmul_exact`'s square one.

Each plant was reverted afterward and the scratch copy's `autograd.velo`
diffed byte-identical against the tree under review before the copy was
discarded — the tree itself was never touched (CLAUDE.md's reviewer-tree
rule, followed here even though this was the author, not a reviewer,
proving the case's teeth).

**DEC-TM-9 CENSUS — every op/shape the C `@grad` builtin handles, and
whether `@autograd` now covers it:**

| C `@grad` surface (`typecheck.c`) | `@autograd` coverage | oracle case(s) |
|---|---|---|
| `Ident` alias | YES, TM-S5 | `autograd_cross_ops_exact` (alias arm), `autograd_alias_tensoradd_exact` |
| `+`/`-`/`*` of two tracked `Ident`s | YES, TM-S5 | `autograd_cross_elementwise_exact`, `autograd_cross_ops_exact` (add/sub/mul arms) |
| `Index` read of one element of a rank-1 tracked tensor | YES, TM-S5 | `autograd_cross_ops_exact` (index arm) |
| `Int`/`Float` literal | YES, TM-S5 | `autograd_cross_elementwise_exact` (literal-free path; literals type-check but contribute no adjoint on either side) |
| `relu()` | YES, TM-S6 | `autograd_cross_relu_exact` (teeth-proven this slice) |
| `sum()` | YES, TM-S6 | `autograd_cross_sum_exact` (teeth-proven this slice) |
| `matmul()`/`matmul_accel()`, incl. `is_accel` spelling inheritance | YES, TM-S6 | `autograd_cross_matmul_exact` (non-square, teeth-proven this slice) |
| differentiated param: rank 1/2, float dtype, literal extents 1..32, <= 256 elements | YES, same caps, `_ag_parse_shape`/`_ag_classify_params` | `autograd_rank_too_high`/`autograd_int_dtype`/`autograd_shape_not_literal`/`autograd_shape_too_large` refusal cases |
| up to 3 non-differentiated Tensor CONSTANT params | YES | `autograd_const_tensor_exact`, `autograd_too_many_tensor_params` |
| scalar `float`/`int` params ride unchanged | YES | (exercised incidentally by every case above; no dedicated case, same as the builtin) |
| straight-line 3-address body, <= 32 instructions, scalar `return <name>` tail | YES, same fence | `autograd_body_*` refusal cases (`test_meta_autograd_refusals`) |
| backward-reachability (`grad_mark_needed`) — dead instructions get no adjoint | YES | `autograd_unreached_instr_no_adjoint` (a real bug this slice's predecessor, TM-S5, found and fixed in itself) |
| refuses a keyword-only/starred/defaulted parameter BY NAME (`grad_kwonly_param`) | **NO — RESIDUAL GAP.** `ast.Param` (TM-S3) carries no such flag, so such a parameter is silently reflected as an ordinary positional one. Review-verified narrow (TM-S5): never produces a WRONG gradient (neither a parameter's calling convention nor its default enters the VJP math, checked for both scalar and Tensor roles including the differentiated parameter itself) — the visible cost is that `@autograd` is MORE PERMISSIVE than `@grad` here (accepts a shape `@grad` refuses), never less correct. Needs `Param.keyword_only`/`Param.has_default`, compiler-C work. | (none — nothing to pin without the field) |
| refuses an async task (implicitly, via no park construct reaching the VJP walk) | YES in effect, by a DIFFERENT mechanism — `@grad` checks explicitly; `@autograd`'s body fence refuses any parking construct as an unrecognised `Opaque` statement regardless of the task's async flag, since `ast.TaskDecl` (TM-S3) has no async flag to check directly | (covered transitively by the loop/branch/opaque refusal cases; no dedicated async case on either side of this fence) |
| every refusal is a DISTINCT message (T6-1) | MOSTLY — every FACT the curated `ast` module can tell apart gets its own message mirroring the C one's wording as closely as a different macro name allows; the C builtin's ~7 distinct messages for statement kinds `ast` does not curate at all (a loop's own park/match/defer/break/continue/yield, a destructuring assignment, a `with` block, a comprehension) fold into ONE shared "not curated by the 'ast' module" catch-all — a DOCUMENTED, review-verified cost of a coarser reflection surface, not a bug | `autograd_body_opaque_generic` |
| sibling prints no extraneous diagnostic | **NO — RESIDUAL GAP.** `ast.TaskDecl` (TM-S3) has no `doc` field, so every synthesized `<name>_grad` sibling prints a "no docstring" NOTE to stderr — visible on every `@autograd` program including `examples/autograd_basic.velo`, where `@grad`'s C-native sibling prints nothing. Cosmetic (a NOTE, not an error); needs `TaskDecl.doc: str`, compiler-C work. | (none — cosmetic, nothing to pin) |

**What this means for retirement.** Every NUMERIC VJP shape the C builtin
computes now has a macro equivalent proven bit-exact against it, with teeth
on all three TM-S6 kernels (this slice) and on every TM-S5 elementwise op
(review-planted, prior slice) — DEC-TM-9(a)'s core bar ("the macro reaches
full parity... every `grad_*` case passes under `@autograd` with a
bitwise-identical sibling") is MET. Its second clause ("identical refusal
texts") is NOT literally met: the macro's messages mirror the builtin's
FACTS, not its exact wording (a different macro name appears in each, and
seven C messages collapse into one shared catch-all for statement kinds
`ast` does not curate) — a wording gap, not a soundness one, and nothing in
it lets an unsound program through either side. The two residual gaps above
(permissive on keyword-only/defaulted params, an extra cosmetic NOTE) are
both TM-S3 reflection-surface residue, both narrow, and NEITHER produces a
wrong gradient on any input either surface accepts.

**Recommendation: RETIRE per DEC-TM-9(a), with the two residual gaps and
the refusal-wording difference named as accepted, not hidden, cost** — the
numeric core (the whole reason two implementations of one transform is the
drift class this project pays most for) is proven equivalent to the bit,
and neither residual gap is a correctness hole. If the user weighs the
refusal-wording/permissiveness gap as disqualifying, "keep both, revisit
once `Param.keyword_only`/`Param.has_default`/`TaskDecl.doc` land" is the
documented fallback (DEC-TM-9(b)) — those three fields are the entire
remaining distance to a byte-for-byte-equivalent refusal surface. This is a
DEC the user rules, per DEC-TM-9's own text.

---

## 5. DEC-TM-\* — the decisions

### DEC-TM-1 — which dogfood

(a) **Phased: `@elementwise` first, then `autograd`; a literal `@fused`
re-expression refused as redundant (§2.3).** (b) `autograd` alone (skips the
cheap rung; every slice until TM-S5 is macro-system plumbing with no shipped
consumer). (c) `@elementwise` alone (buildable today, surfaces no macro-
system gap, exercises tree rewriting but not the declaration tier — the
narrower dogfood, and it leaves the DEC-50-META sentence unpaid). (d) Both
`@fused` and `@grad` as literal re-expressions (the memory index's wording;
`@fused` fails §2.3).
**Recommend (a).** `autograd` is the dogfood that proves the thesis (a whole
compiler pass in velo, oracle-checked against its C original, with a
retirement payoff and user-extensible VJPs); `@elementwise` ships value in
one slice, is the corpus's own missing op (`grad_descent.velo`'s SGD loop),
and de-risks nothing less than the tree-rewrite half of `autograd`.

### DEC-TM-2 — `@elementwise`'s signature and validation level

(a) **`@elementwise(n, out, [inputs…], [names…], body)` as a STATEMENT
macro (`-> Stmt ! MacroError`), flat-view expansion, the checks in §4.1.**
(b) An expression form returning the output tensor — impossible without
GAP-2 (the macro cannot spell the constructor) and against DEC-MC-1's ruling
that binding belongs to the statement tier. (c) Derive `n` instead of asking
for it — no axis accessor beyond `len()` (axis 0) exists and `reshape`'s
bracket is compile-time, so `n` must be a literal; the checker's own count
check makes a wrong one a compile error, which is strictly better than a
silent derivation. (d) Fixed-arity `@map1/@map2/@map3` — the `ListLit`
argument makes this unnecessary.
**Recommend (a).** Name `elementwise` (R5; "map" is Python's higher-order
verb and reads as a list builtin; `kernel` over-claims). One stdlib module

**(c)'s premise is GONE — see DEC-TM-15 (gitea #120, classifier C10).**
`reshape`'s bracket stopped being compile-time-only when gitea #112 gave it
a run-time extent arm; `elementwise`'s own "`n` must be a literal" check
outlived that change by one slice and is now lifted. `n` was never
"derived" in the sense (c) rejected (the macro reaching into `out` and
computing a count on the caller's behalf, which DEC-TM-15 explains is
impossible for a `@macro` task's own compile-time body to do safely); what
changed is only that the CALLER may now write `n` as an expression
(`len(t)`, `len(t) * len(t[0])`) instead of being forced to fold it by
hand into a literal first.
per macro, `elementwise.velo`, the `queryas.velo` precedent.

### DEC-TM-3 — placeholder substitution and hygiene

(a) **Placeholders are plain `Ident`s in the caller's body, substituted
structurally by the macro before splicing; a placeholder that shadows a
caller local is the caller's own choice (the body is theirs); the macro's
binders (`fo`, `fi<k>`, `k`) are hygienic by DEC-MACRO-5; an `Opaque`
anywhere in the body is a `MacroError`.** (b) A lambda body — reflects as
`Opaque` today (§3.1); would need a curated `Lambda`, and the closure
machinery at a call per element is the wrong cost model. (c) A `@capture`-
style unhygienic loop variable so the body can name `k` — deferred; the
first real need for an index-aware body decides it.
**Recommend (a).** Pins: a placeholder equal to an input name, two
invocations in one scope, a body naming an undeclared placeholder (refused),
a body with a multi-index (refused by name).

### DEC-TM-4 — guard semantics under `@elementwise`

(a) **Document it: the loop stores only final values; an armed guard traps
at the loop's own store, both backends identically; contiguity is checked by
`reshape` (a fault, positioned).** (b) Re-derive the unfused chain under an
armed guard — impossible for a user-written body (there is no "unfused
form" of `exp(-x)`), and the T5 rule exists to keep VM==native, which holds
here by construction.
**Recommend (a).** A `codegen.velo` case arms the guard, feeds a NaN through
a body whose final value is finite, and pins that BOTH backends return
success (the property the T5 armed-guard rule guarantees the other way for
automatic fusion — this pins that the macro is the *explicit* form).

### DEC-TM-5 — GAP-1, the multi-axis subscript

(a) **Add a curated `MultiIndex(base: Expr, indices: ExprList)` variant to
`Expr` (reflect: an INDEX with ≥ 1 `items` and no kwarg; reify: `b` = first,
`items` = rest), leaving `Index` as it is.** (b) Widen `Index` with a third
field — breaks every positional `Index(base, idx)` constructor in shipped
macros (`queryas.velo`, cases, README) against the "widening is additive"
contract. (c) Do not fix; route `autograd`'s unrolls through `reshape` flat
views — loses the bitwise oracle against the builtin (a different index
expression per element is a different C statement) and goes around a gap the
dogfood found.
**Recommend (a).** Six-edit shape (`ast.velo`, `astvalue.h/.c` ×3,
`naming.md` R20, README), the `Fail`/`Propagate` pattern; no checker or
backend arm (the reified node IS the ordinary rank-N subscript). Name per
R2 CapWords; `Subscript` was considered (Python's word) and set aside because
it does not say "several". Pins in the GENERIC cases file (DEC-MC-9's rule).
Note the existing `Index`-arm comment was written for explicit generic
instantiation `f[8, 4]`, which also has `items` — `MultiIndex` reflects that
too, and the checker refuses it at reify exactly as it refuses the source
form on a non-generic base, so no new ambiguity.

### DEC-TM-6 — GAP-2, a shaped type/constructor in `ast`

(a) **Probe first (the reify direction of `Type("", [Type("2"), …])` is
read, not measured), then widen `Type` additively with the extent
information — the exact shape ruled in-slice after JL-S4 lands, because a
`List[Expr]`-typed field on `Type` interacts with the `List[<sum>]`
reachability gap JL-S4 fixes (`Type` is reachable from `Let`, a `Stmt`
member).** Candidate shapes for the slice to choose between: `Type.extents:
List[Type]` reusing the lossy-but-present encoding with a documented "a
`Type` whose name is a decimal literal is an extent" rule on reify (cheapest,
ugly), or a distinct `TypeArg` sum. (b) Have the caller pass the constructor
and annotation as arguments and splice them as `Opaque` — works for
`@elementwise`-style macros (the caller owns `out`) but NOT for `autograd`,
whose out-parameter type is the DECORATED task's own parameter type,
reflected (lossily) from `Param.type_ann`. (c) Skip: restrict `autograd` v1
to rank-1 dynamic `Array[F32]`… no — `Array[F32]` still needs the constructor.
**Recommend (a), sequenced after JL-S4** (§6). This is the one gap whose fix
shape this round cannot settle by reading; it is named, bounded, and its
probe is the first thing TM-S4 does.

**RULED IN-SLICE (TM-S4).** The Step-0 probe (`scratchpad/probe_reflect.velo`,
not checked in) MEASURED the predicted encoding exactly: reflecting a
`Tensor[F32, [2, 3]]` parameter annotation gave `Type(name="Tensor",
args=[Type(name="F32", args=[]), Type(name="", args=[Type(name="2", args=[]),
Type(name="3", args=[])])])` — the shape list read as an empty-name `Type`
wrapper whose "args" were digit-name `Type`s. A follow-up probe
(`scratchpad/probe_reify.velo`) confirmed the reify direction was not merely
lossy but BROKEN: building that same shape by hand and reifying it into a
task parameter produced a compile error ("a Tensor's shape is a bracketed
list of constant extents") — `reify_type` always mints a `VELO_AST_TYPE` node
for every arg, so the shape sub-`Type` reified to a nested TYPE node rather
than the `VELO_AST_LIST` the checker's `array_from_bracket`/`tensor_from_
bracket` require by kind check.

**Shape chosen: neither of §DEC-TM-6's two named candidates, but a third,
better-fitting one — `Type.extents: List[Expr]`** (not `List[Type]`, and not
a distinct `TypeArg` sum). Why: `typecheck.c`'s own `shape_extent` already
names what a shape-bracket element actually IS — "a compile-time constant, or
a symbolic dimension variable" — i.e. an ordinary expression (`Int`, a
dimension-variable `Ident`, or a folded `Binary` like `2 + 2`), never a type.
Reusing `List[Type]` (candidate (a) as literally written) would need an
invented "a `Type` whose name is a decimal literal is an extent" rule on
reify and still could not represent a dimension variable or a folded
expression faithfully (there is no way to spell `Ident`/`Binary` as a
`Type`); a distinct `TypeArg` sum would duplicate `Expr`'s own constructors
for no gain. `List[Expr]` reuses the curated `Expr` sum's existing reflect/
reify wholesale (`reflect_expr`/`reify_expr`), costing zero new node kinds.
Classification is by the bracket ITEM's own node kind, never the enclosing
type's name (the parser admits a value bracket argument on any type name):
a `VELO_AST_TYPE` item still goes to `args` unchanged; a `VELO_AST_LIST` item
(a bracketed shape, `Tensor`'s own spelling) has its elements reflected via
`reflect_expr` into `extents`; anything else (a bare, unbracketed extent like
`Array[F32, 8]`'s `8`, or an uncurated bracket kwarg) is left going through
the OLD `args` path unchanged — `Array`'s bare extent was not part of this
gap and the checker refuses a bracketed shape list on `Array` outright, so
folding it into `extents` too would erase the very bracketed/bare distinction
`reify_type` needs to reproduce the right spelling on the way back out.
`extents` is additive (`= []` default), so every existing `Type(name, args)`
two-argument construction (every item-macro case already in the tree)
compiles unchanged — confirmed by re-running `examples/macro_item.velo` and
`examples/macro_procedural.velo` unmodified. `reify_type` (and its two
callers, `reify_param_list_into`/direct call sites) gained `ctx`/`decls`
parameters solely to reify `extents`' elements through `reify_expr` — `Type`
itself still has no `Opaque` member, so no Opaque-handle resolution is newly
possible through `Type` alone.

**No checker or backend change**, confirmed: a reified `Type` with a
non-empty `extents` produces the ordinary `VELO_AST_TYPE`/`VELO_AST_LIST`
shape `parse_type` itself already produces byte-for-byte, so
`array_from_bracket`/`tensor_from_bracket`/`shape_extent` need no changes —
`ast.Type` stays purely syntactic. Pins (`tests/lang_cases/codegen/`,
`@case macro_type_tensor_*`): reflect reads dtype + both extents as concrete
values; build+reify round-trips to an annotation the checker accepts as
IDENTICAL to a real `Tensor[F32, [2, 3]]` (proven by a real value of that
type type-checking against the reified parameter, and a deliberately wrong
shape failing with a type-mismatch diagnostic naming both shapes); the
plain `Type(name, args)` additivity case; and a rank-1 `Tensor[F32, [4]]`
vs. `Tensor[I32, [2, 2]]` distinctness case (digit-weighted, so extent ORDER
is part of the signature, not just its sum). No GI/checker/backend widening
was needed, so the "STOP and REPORT" escalation clause did not fire.

### DEC-TM-7 — GAP-3, a task as macro input and a top-level task as output

(a) **A procedural ITEM macro above a `task`: first parameter `TaskDecl`
(reflect direction added: `name`, `params: ParamList` of `Param(name,
type_ann)`, `has_ret`/`ret_type`, `body: StmtList`; `mut` on a param carried
as a new `Param.mutable: bool` — additive), returning `DeclList` whose
`TaskDecl`s are APPENDED as top-level tasks (never replacing the decorated
one), run in the synthesis band before Pass 1 — the band and the append
`synthesize_grad_tasks` already uses.** (b) A top-level statement-style
invocation `@autograd(loss)` with a `TaskDecl` parameter resolved by name
(the MHF-S2 mechanism generalised from `struct_lookup` to `find_task`) —
same output problem, less natural, and it adds a position (program-level
invocation) the `@` layer does not have; kept as the by-name reflection form
for a LATER macro that needs a task it does not decorate. (c) Reflect the
task but keep method-only output — nowhere to put the sibling.
**Recommend (a).** Idempotence on the check-twice path: injected tasks carry
`derived`, the whole item tier sits under `!program->flag` (DEC-MACRO-8) —
the same guard `@grad`'s synthesis already relies on. Pass-0 sizing is
untouched (tasks are Pass 1). Full independent review: this is the slice
that touches the band ordering in `typecheck.c` and the drop/idempotence
rules.

### DEC-TM-8 — `autograd` v1 scope

(a) **The builtin's exact v1: one differentiated float-dtype Tensor param
of rank 1-2 with literal extents under the same caps, constants after it,
straight-line 3-address body, the op set `alias + - * index relu sum
matmul(_accel)`, scalar tail, `return <local>`; the same 28 refusals as
`MacroError`s.** (b) A wider op set (`exp`, `tanh` via `@elementwise` in the
forward body) — the item macro runs pre-Pass-1 and would see an UNEXPANDED
`@elementwise(...)` invocation (a META node → `Opaque`), so a nested-macro
expansion-order question opens; recorded as the first post-v1 widening and
the moment the VJP table's extensibility pays. (c) Loosen `return <expr>` —
a small welcome generalisation, but it would break the bitwise oracle; after
parity.
**Recommend (a).** Parity with the builtin is the whole evidence plan; scope
creep before parity would make every disagreement ambiguous.

### DEC-TM-9 — retiring the C `@grad`

(a) **Decide AFTER TM-S6, on data: if the macro reaches full parity (every
`grad_*` case passes under `@autograd` with a bitwise-identical sibling and
identical refusal texts), retire `synthesize_grad_tasks` (~1 200 lines of
`typecheck.c`), keep every FD/exact pin, hand the `@grad` name to the
macro.** (b) Keep both forever — two implementations of one transform is the
drift class this project pays most for. (c) Retire the macro after it has
proved the point — throws away user-extensibility.
**Recommend (a) as the default lean, ruled at TM-S6's close.** A DEC the
user records, not the slice.

**RULED (user 2026-09-11): RETIRE (a), FIELDS-FIRST.** The TM-S6 census
(§4.2) shows numeric parity is COMPLETE and teeth-proven, with two residual
gaps that are both NON-correctness and both rooted in TM-S3 reflection holes:
(1) `ast.Param` carries no keyword-only/default flag, so `@autograd` is
strictly MORE PERMISSIVE than `@grad` (accepts a kwonly/starred/defaulted
param `@grad` refuses — never a wrong gradient); (2) `ast.TaskDecl` has no
`doc` field, so every synthesized `<name>_grad` sibling prints a cosmetic "no
docstring" NOTE. Rather than retire with two documented gaps, TM-S7 closes
them FIRST so the retirement leaves ZERO parity gap:

- **TM-S7 step 1 — 3 additive `ast` fields** (compiler-C, `typecheck.c` +
  the `ast` reflection surface): `Param.keyword_only`, `Param.has_default`,
  `TaskDecl.doc`. These let `@autograd` refuse the same parameter shapes
  `@grad` refuses (closes gap 1) and emit a docstring so no spurious NOTE
  prints (closes gap 2) — `@autograd` then reaches EXACT parity, refusal
  texts included.
- **TM-S7 step 2 — delete the C `@grad`**: remove `synthesize_grad_tasks`
  (~1 200 lines of `typecheck.c`) + `grad_parse_kernel_call`/`grad_emit_*`/
  `grad_build_sibling`; KEEP every FD/exact pin (re-pointed at the macro
  sibling by the DEC-TM-10 oracles); hand the `@grad` name to the macro;
  update README / naming.md / this doc's SHIPPED header / the memory index.
  One review pass for durable policy.

**DONE (2026-09-11).** Both steps shipped as commits (step 1 and step 2,
plus a review follow-up closing the `TaskDecl.is_async` gap — see below):
step 1
`7f82f4eb` (the four additive `ast` fields — `is_vararg` beyond
the two the ruling text names above, closing the third shape the C
builtin's own combined check also covers, not literally asked for but
argued for in that commit's own message), step 2 `6878c7e8` (the
deletion + rename + doc sweep), and a review follow-up (this commit;
its own hash is not spelled out here since editing this sentence to embed
it would itself change it — `git log --oneline -- docs/tensor-macro-
design.md` finds it directly) closing the `TaskDecl.is_async` gap a
review caught in step 2's own docs (see the residue note below). Every
`grad_*_exact`/`_fd` numeric
case kept its hand-computed or FD-oracle goldens UNCHANGED (the literals
were never derived from a live builtin run to begin with, so nothing
needed re-deriving); the six `autograd_cross_*_exact` cases that DID
compare live against the builtin (no literal of their own) had their
goldens captured by running the pre-deletion `@grad` builtin once, by
hand, before the deletion commit, then were rewritten single-sided against
those captured numbers. `error_macro_item_task_already_grad` (the
"cannot decorate a task that also carries the builtin `@grad`" refusal)
was deleted outright, not re-pointed — the restriction was about two
SEPARATE synthesis passes interacting, which no longer exists once `@grad`
is an ordinary item macro; 13 more `grad_body_*`/`grad_malformed_*`
refusal cases were deleted for the same reason DEC-TM-9(a) itself
anticipated ("identical refusal texts" was never literally achieved for
every C message — see the census row below) — each because the macro's
coarser reflection surface collapses that C-specific text into a shared
catch-all `autograd_body_opaque_generic` (or `autograd_body_bad_rhs`)
already pins, not because the shape became silently unrefused.
`grad_async_task` was initially deleted on the (WRONG) claim that its
class was a shared blind spot rather than a redundant pin — REVIEW-CAUGHT:
`ast.TaskDecl` had no async flag, so an async task whose body contained no
parking construct was silently ADMITTED where the C builtin refused it by
name unconditionally (reading `decl->flag` directly, before ever walking
the body) — a real permissiveness gap, not a shared one. Closed in a
follow-up commit the same way every other TM-S7 gap was: `TaskDecl.
is_async` (the same additive-field mechanism as `Param.keyword_only` et
al.), reflecting `node->flag` verbatim, and `grad`'s own body now refuses
`td.is_async` unconditionally, before the body walk, with the C builtin's
exact text — `grad_async_task` is back, pinning the identical refusal it
always did, plus a new reflection pin (`macro_item_taskdecl_is_async_
reflect`) proving the field itself reads correctly in both directions.

### DEC-TM-10 — the numerical and structural oracles

(a) **Three oracles, layered: (1) VM==native parity on every case (`assert_
codegen`), (2) the existing central-difference FD cases re-pointed at the
macro sibling (shares not one line with either transform), (3) NEW: the
builtin-vs-macro cross-check — two identical bodies, one under `@grad`, one
under `@autograd`, both siblings called on the same inputs, gradients
compared for EXACT equality element by element.** For `@elementwise`: (1)
parity, (2) exact equality against the builtin chain for a body the kernel
set can express (`x * y + z` vs `a * b + c`; relu via a caller-defined
scalar task), (3) the T5-style STRUCTURAL pin — an emitted-C assertion that
the expansion produced ONE loop and no `velo_cgtensor_binop` intermediate
(the "a value assertion cannot see fusion" lesson, N3).
**Recommend (a).** Oracle (3) for `autograd` is the one no builtin ever had
and is what makes the re-expression worth more than the original.

### DEC-TM-11 — naming (R-entries needed before shipping; reviewer item 17)

| surface | proposed | rule |
|---|---|---|
| stdlib modules | `elementwise`, `autograd` | R9 lowercase single word; both free at census |
| macros | `@elementwise`, `@autograd` | R5 lowercase attribute; `grad` stays the builtin's until DEC-TM-9 |
| `ast` rows | `MultiIndex(base, indices)`; `TaskDecl` gains a reflect direction (no rename); `Param.mutable`; the GAP-2 shape (TM-S4) | R2/R20, additive |
| sibling task | `<task>_grad` (unchanged) | naming.md's existing `@grad` entry |

### DEC-TM-12 — sequencing against the queue

Single lane (feedback_queue_cadence). Serialises on `typecheck.c`/`astvalue.c`
with JL-S4 (un-cons-listing; touches `astvalue.c`'s five list pairs and
every macro's list walk — TM-S1 written against the CURRENT cons surface
becomes a `for` over `List[Expr]` when JL-S4 lands; a mechanical follow-up,
not a design dependency) and with the GI residue tail (both touch
`typecheck.c`). **Recommend: TM-S1 may run before or after JL-S4 (no
dependency); TM-S2/S3 before JL-S4 only if JL-S4 is not next; TM-S4 strictly
after JL-S4 (DEC-TM-6).**

---

## 6. Slice ladder (conditional on the DECs ruling as recommended)

| slice | delivers | files | review calibration |
|---|---|---|---|
| **TM-S1 — `@elementwise`** | `stdlib/elementwise.velo` (tree rewrite + flat-view expansion + the §4.1 checks), `examples/elementwise_kernels.velo` (sigmoid, SGD step — and `grad_descent.velo`'s hand loop replaced), `codegen.velo` parity/exact/structural cases, `typecheck.velo` refusal cases, the guard case (DEC-TM-4), README section, the by-hand speed measurement recorded here | stdlib, examples, tests, docs — **no `.c` change expected**; if one is needed, that is a finding to report, not to absorb | self-review + spot-check; it is the first tree-REWRITING macro, so the hygiene pins in DEC-TM-3 are mandatory and teeth-checked (drop the substitution → the emitted body names an undeclared `x` → compile error, not a wrong number) |
| **TM-S2 — `MultiIndex`** | DEC-TM-5's six edits + generic-file pins (reflect a `t[i, j]` argument; build one; round-trip both backends; parity-asan) | `ast.velo`, `astvalue.{h,c}`, `naming.md`, README, cases | self-review: a mechanical mirror of `Propagate` |
| **TM-S3 — task item macros** | DEC-TM-7: `TaskDecl` reflect, `Param.mutable`, item macro above a `task`, top-level `DeclList` append in the synthesis band, idempotence under `!program->flag`, refusals (a macro above a task that is generic / already `@grad` / a method) | `astvalue.c`, `typecheck.c` (band), `ast.velo`, cases | **FULL INDEPENDENT REVIEW** — band ordering + drop rules |
| **TM-S4 — shaped types in `ast`** | DEC-TM-6: the probe, then the ruled shape; pins that `Tensor[F32, [2, 3]]` round-trips as annotation AND constructor | `astvalue.c`, `ast.velo`, cases | self-review + spot-check; after JL-S4 |
| **TM-S5 — `autograd` v1, elementwise** | `stdlib/autograd.velo` with the T7-1 op set (alias/+/-/*/index/literal), the sibling contract, refusal messages, oracles (1)(2)(3) on the T7-1 cases | stdlib, cases | **FULL INDEPENDENT REVIEW** — the riskiest slice (a compiler pass in velo; a wrong VJP is parity-invisible, so the review must exercise oracle (3)) |
| **TM-S6 — `autograd` kernels** | relu/sum unrolls (`MultiIndex`), matmul via views with `_accel` inheritance, caps; every `grad_*` case green under `@autograd`; the DEC-TM-9 data | stdlib, cases | self-review + spot-check if TM-S5's structure holds; full review if the unroll needed new machinery |
| **TM-S7 — DEC-TM-9 outcome + docs** | retire or keep per the ruling; README/naming/this doc's SHIPPED header; the memory index | docs, possibly `typecheck.c` (deletion) | one pass for durable policy |

Cost in macro-system slices: three (TM-S2/S3/S4) against query_as's three
(MHF-S1/S2, MC-S1). Each is an additive widening of the curated surface;
none touches the macro model, hygiene, fuel or purity.

---

## 7. Pin and teeth plan

- **VM == native** on every new case (`assert_codegen`); `tools/parity.sh` and
  `tools/parity-asan.sh` by hand over each new example (the expansion
  produces ordinary loops and calls — an emitted-C leak class is exactly what
  the uninstrumented parity suite cannot see, #60 slice 3's lesson), and
  `asan_runtime_tier` covers the cases file afterwards.
- **`@elementwise` numerics:** exact equality against the builtin chain for a
  kernel-expressible body; the guard case (DEC-TM-4); a division body whose
  zero divisor faults with the loop's position on both backends.
- **`@elementwise` structure:** the emitted-C pin for ONE loop and no
  intermediate kernel call, written BEFORE the macro is believed (N3).
- **`autograd`:** the existing `grad_*_exact`/`_fd` cases duplicated under
  `@autograd`; the cross-oracle (DEC-TM-10 (3)) exact; every refusal text
  pinned in `typecheck.velo`.
- **Teeth, each in a `tools/scratch_copy.sh` copy or via `tools/teeth_run.sh`
  where the fix is uncommitted:** neuter the placeholder substitution (a
  compile error in the emitted body — the "cannot even compile" class);
  flip relu's mask in the velo VJP table (`grad_relu_exact`'s twin flips
  1 → 12, the T7-2 plant reproduced in velo); drop `.transpose()` on
  matmul's `B` (the 60 plant); neuter `MultiIndex`'s reify (every rank-2
  case fails to expand); remove the top-level append (the sibling is
  "unknown task" at the call).
- **Runaway bound:** `autograd`'s worst legal input under the builtin's caps,
  timed by hand (`--emit-c`, memory-caged per CLAUDE.md) and recorded; the
  fuel budget is the compile-time bound the builtin never had.

---

## 7.1 TM-S1 — the by-hand speed measurement (recorded, never gated)

Per §4.1's own closing paragraph and DEC-TM-1(a)'s "no gate reads it" rule:
one chain, both ways, on an idle box, the N3 recipe (`-O2`, 1024x1024 F32).
`res = a * b + c` — chosen because it is the one shape BOTH sides can
express: `@elementwise(1048576, out, [a, b, c], [x, y, z], x * y + z)` on
one side, `res = a * b + c` (a `Let` BINDING, the automatic-fusion pass's
actual trigger shape — `docs/tensor-design.md`'s `lower_fused_bind`) on the
other. **A first attempt at this measurement used a bare `return a * b + c`
for the builtin side and measured @elementwise roughly 2.5x FASTER** — a
false result: `lower_fused_bind` fuses a `Let`/assignment binding, never a
bare `return` expression, so that shape emitted TWO unfused
`velo_cgtensor_binop` calls with an intermediate tensor allocation between
them (confirmed by grepping the emitted C), which is not the "automatic
fusion" this measurement is supposed to be comparing against. Corrected to
a `Let` binding, the emitted C's fused arm has no `velo_cgtensor_binop` call
at all (the same structural property DEC-TM-10(3) pins for `@elementwise`),
confirming both sides are genuinely being compared as ONE loop each.

Compiled at `-O2` against `codegen_parity.cflags`, linked against the
project's own static libs (`-lm -lpthread -lffi -lopenblas`, this box's
CBLAS build), 200 kernel invocations per process (more than the 30 the
recipe names, for tighter timing resolution against `/usr/bin/time`'s
hundredths-of-a-second granularity — the recipe's own point, a stable
ratio, is unaffected by the repeat count), 5 process runs each on an
otherwise idle 32-thread box:

| | wall time (5 runs) | median | per-invocation |
|---|---|---|---|
| builtin fused (`res = a * b + c`) | 0.32, 0.30, 0.30, 0.30, 0.30 s | 0.30 s | ~1.50 ms |
| `@elementwise(..., x * y + z)` | 0.31, 0.31, 0.31, 0.31, 0.31 s | 0.31 s | ~1.55 ms |

**Result: a TIE, within measurement noise (~3%)** — exactly §2.3's
prediction ("at best it ties"), not a regression to chase. Both lowerings
are, after `-O2`, one loop over raw `F32` storage with an index-bounded
element accessor per position (`velo_dtype_load_f32`/`_store_f32` for the
automatic pass, `velo_cgarray_get_f64`/`_set_f64` for `@elementwise`'s
hand-rolled loop) — close enough in shape that neither has a structural
advantage for a plain arithmetic chain. This is a single data point (one
chain, one shape, one box) and is recorded as exactly that: no gate reads
it, and a future macro or kernel shape may find a real gap the way N3 itself
predicted a `velo_cgarray` element path COULD be slower under a tight loop
("a finding about the element path... recorded for the emitter, not a
reason to change the macro").

---

## 8. What this round did NOT settle (honest list)

1. **The GAP-2 fix shape** (DEC-TM-6) — needs the reify probe and JL-S4's
   landed surface.
2. **Nested expansion order** (an item macro seeing a statement macro's
   unexpanded invocation, DEC-TM-8 (b)) — the first post-v1 `autograd`
   widening opens it; not needed for parity.
3. **Whether the macro loop's native speed is acceptable** — measured in
   TM-S1, recorded, never gated.
4. **A `@capture`-style loop variable for `@elementwise`** (DEC-TM-3 (c)) —
   waits for a real index-aware body.
5. **Higher-order / loop-unrolling / cross-task gradients** — unchanged from
   T7's post-epic list; a velo `autograd` makes loop-unrolling a velo edit
   when it comes, which is a point in DEC-TM-9(a)'s favour, not a promise.

---

## 9. The extent ceiling — VJPs as LOOPS *(SHIPPED — gitea #113, classifier slice C7)*

`@grad` carried two SIZE fences from the C builtin it re-expresses: every
extent a literal integer in `[1, 32]`, and at most 256 elements in a
differentiated tensor (`_ag_parse_shape`), with a third copy of the second on
a `matmul()` result. `docs/classifier-app-design.md`'s G3 named them as the
thing blocking `classifier_train.velo`, whose weight matrix is 1000x64 —
**250 times** the total that fence admitted. Both are gone. Neither was ever
a property of differentiation.

### The finding, in one sentence

The ceiling was a bound on the EMITTED PROGRAM, not on the math: three of the
reverse sweep's steps emitted **one statement per element**, so the
synthesized sibling grew with the tensor.

Those three, and only those three:

| Site | Through TM-S6 | Now |
|---|---|---|
| `relu()`'s masked scatter (`_ag_emit_relu`) | one `if x[j] > 0.0: dx[j] = dx[j] + dy[j]` per flat index | one loop nest |
| `sum()`'s broadcast (`_ag_emit_sum`) | one `dt[j] = dt[j] + ds` per flat index | one loop nest |
| the out-parameter copy-out (`grad`) | one `w_grad[j] = ag_d__w[j]` per flat index | one loop nest |

Every other VJP was ALREADY one whole-tensor expression and is untouched:
alias/`+`/`-`/`*` compose tensors (`_ag_emit_accum`), `matmul`'s two adjoint
products ride the zero-copy transpose view and the `matmul`/`matmul_accel`
kernels (`_ag_emit_matmul`, DEC-T7-4), and an `index` read's scatter was
always a single statement because it is a single element by construction.

`_ag_wrap_loops` is the whole mechanism: given a shape and a statement list,
it wraps one `for ag_i__<axis> in range(<extent>)` per axis, outermost axis
first, and `_ag_index_loop` builds the `t[ag_i__0]` / `t[ag_i__0, ag_i__1]`
subscript those bind. It replaces `_ag_index_lit`, which built the same
subscript by decomposing a compile-time flat index. The loop variables are
collision-checked against the decorated task's own names exactly like the
adjoint locals, and for the same measured reason (an item macro's introduced
binders get no hygiene guarantee — `autograd.velo`'s header).

### Measured, before and after

One program, `loss(w, x) = sum(relu(x.matmul(w)))`, `--emit-c` on this box
(32-thread desktop, accel ON), best of three:

| Shape | Emitted C | `--emit-c` | Verdict |
|---|---|---|---|
| 16x16 (at the OLD cap), before | 633,398 B / 17,585 lines | 0.40 s | the ceiling's own cost |
| 16x16, after | 136,249 B / 3,570 lines | 0.10 s | -78 % bytes, -75 % time |
| 1000x64, before | — | — | **refused**: *"extent to be between 1 and 32"* |
| 1000x64, after | 138,484 B / 3,634 lines | 0.10 s | +2 KB over 16x16, for 250x the elements |

The last row is the point: the emitted size is now **O(1) in the extents**
(the 2 KB is wider integer literals and the test program's own setup loops),
so there is nothing left for a macro-side cap to protect. `perf_smoke` — the
runaway detector this class of change is exactly the risk for — stays green.

### DEC-TM-13 — the accumulation order did not change, and that is checked, not argued

`docs/classifier-app-design.md`'s open-questions list flagged this as a
decision C7 had to *make explicitly, rather than discover*: "a loop
accumulates in a different order than an unrolled sum, so C7 may have to pin
the loop form's OWN accumulation order and accept that the old and new paths
differ in the low bits."

**It does not, and no pinned number moved.** Two independent reasons, the
second stronger than the first:

1. The loop nest visits the elements in row-major order (outermost axis
   first, last axis varying fastest), which is EXACTLY the flat order
   `_ag_index_lit` decomposed. Same operations, same sequence.
2. More fundamentally, every statement these three sites emit touches ONE
   element and reads only that same element's current value. No iteration's
   rounding is visible to any other, so the per-element result would be
   unchanged even under a different traversal. The accumulations that
   genuinely depend on order — a `matmul`'s inner product, a `sum`'s
   reduction — are whole-tensor KERNEL calls in both the forward pass and
   the VJP, which this slice does not touch.

DEC-T6-3 ("accumulation order is part of the contract") is therefore
honoured with no restatement. The EVIDENCE is that every `grad_*_exact` /
`grad_*_fd` / `autograd_*` case in `tests/lang_cases/codegen/` passes
**unchanged** across the slice — the bit-exact cross-oracles TM-S6 built
against the C builtin are now doing the same job against the unrolled form
they replaced.

### What flipped, what was added, what still refuses

FLIPPED (compile errors that are ordinary accepted velo now): `@case
grad_shape_too_large` and `@case autograd_shape_too_large` (both
`Tensor[F32, [64]]`), removed from `tests/lang_cases/meta.velo` and from
`test_lang_meta.c`'s two refusal tables. The extent's real legal range is
the LANGUAGE's fact now, with exactly one copy of it: the checker refuses an
extent outside `[1, 268435456]` at the annotation, `@grad` or no `@grad`.

ADDED (`tests/lang_cases/codegen/`, all five VM-and-native):
`grad_loop_extent_past_old_cap_exact` (33 elements rank 1, hand-exact),
`grad_loop_rank2_past_old_cap_exact` (400 elements in a `[20, 20]`,
hand-exact, and the case a collapsed two-axis index cannot survive),
`grad_loop_rank1_len1000_fd`, `grad_loop_logreg_64x32_fd`, and
`grad_loop_logreg_1000x64_fd` — the last being
`classifier_train.velo`'s own shape against a 32-document batch.

STILL REFUSED, and ONE refusal is NEW (review finding): a decorated task
that binds a parameter or local named **`range`**. The loop nests are the
first thing `@grad` emits that references a FREE identifier it did not mint,
and a procedural item macro's renamer is purely TEXTUAL — measured before the
refusal existed, such a body produced `error: 'range___X___0' is not a
function`, loud but naming a mangled identifier the author never wrote and
pointing at the `@grad` line rather than at the binding. `_ag_binds_range`
(over a recursive `_ag_stmt_binds`, deliberately more general than the body
fence around it so a future widening cannot silently reopen the hole) turns
it into one actionable sentence; `@case grad_body_binds_range` pins it.

STILL REFUSED, by name, unchanged: a rank-3+ tensor; a non-literal extent
(`Tensor[F32, [1 + 1]]`, `grad_shape_not_literal`); an integer dtype; a
run-time row view or row range (`grad_body_row_view`, `grad_body_row_range`
— gitea #119/classifier C6 residue, NOT touched by #115/C9); every other
body-shape fence; and the ceiling's own remaining half, below. Note that a
SECOND tensor parameter is not refused and never was — through C7 it rode
as an untracked constant, which was the #114/C8 gap (it got no gradient),
not a diagnostic; §10 below closes it.

**FLIPPED by gitea #115 (classifier C9), §11 below:** `/` and a
tensor<->scalar broadcast (`grad_body_division`, `grad_body_scalar_broadcast`
— both GONE from `tests/lang_cases/meta.velo`, not merely re-pointed, since
there is no refusal left to name) are ordinary accepted velo now, alongside
the four transcendental kernels (`grad_transcendental_refused`, likewise
gone).

### The residue: DYNAMIC extents *(CLOSED — gitea #173, DEC-TM-16; see section 13)*

> **This residue is SHIPPED.** The census below was written when a bare
> `Tensor[F32]` or a `_` axis was still refused; every bullet held, and the
> "promising shape" the third one records is what landed almost unchanged —
> the extent read as `len(<name>)` / `len(<name>[0])` off the forward local,
> the adjoint zero as `Tensor[<dtype>, [_, _]](len(t), len(t[0]))`, the rank
> from the annotation. Two details came out differently and are worth the
> comparison: the sentinel went into `dims` (a `List[int]` with `-1` at a
> dynamic axis) rather than turning `dims` into a `List[Expr]`, which left
> every RANK read in the module untouched; and no agreement check had to
> become a run-time fault as a DECISION, because the module never made one —
> shape agreement was always the language's own rule, so it inherited
> DEC-T-DYN's split for free. Kept as written for the record.

Shipping static-any-size first was deliberate, and the reason was structural
rather than a missing spelling:

- The reflection surface is THERE. Measured this slice with a throwaway item
  macro: `Tensor[F32, [_, 3]]` reflects as `Type("Tensor", [Type("F32", [])],
  [Ident("_"), Int("3")])` — a `_` axis is an ordinary `ast.Ident`, nothing
  needs adding to `ast.velo`.
- What is missing is a shape MODEL. `_AgShape.dims` is a `List[int]`, and
  every decision in the module keys on it: the loop bound
  (`Int(str(dims[ax]))`), the adjoint's zero constructor
  (`Tensor[<dtype>, <extents>]()`), the out-parameter's type annotation, and
  the `matmul` result shape the module MANUFACTURES from `dims[0]`/`dims[1]`.
  Dynamic extents make every one of those a run-time EXPRESSION.
- There is a promising shape for it, recorded so the next slice does not
  re-derive it: "the tape is the locals" already gives every tracked value a
  forward local of the same name, so an extent is readable at run time as
  `len(<name>)` / `len(<name>[0])` (the latter a C6 row view), the adjoint
  zero becomes `Tensor[<dtype>](len(t), len(t[0]))`, and the rank stays
  static because it always comes from the annotation. What that costs is a
  `dims: List[Expr]`-shaped `_AgShape` and the agreement checks the module
  makes at macro-expansion time (a mismatched `matmul`, say) becoming
  run-time faults instead of compile errors — which is a DECISION about
  `@grad`'s diagnostics, in the same class as C8's parameter
  classification, not a mechanical lift.

---

## 10. One gradient per parameter — `@grad[constants=[...]]` *(SHIPPED — gitea #114, classifier slice C8; RE-SPELLED by gitea #145)*

> **SPELLING UPDATE (gitea #145, 2026-09-12).** The opt-out below shipped as
> a SECOND macro, `@grad_const[[x, y]]`, for one reason only: a macro could
> not take an optional bracket argument. #145 fixed that limitation
> (`docs/macros-design.md` DEC-MACRO-11 — defaults, keywords and variadics
> bind through the ordinary call rule), so the two macros collapsed into one
> exactly as this section predicted they would: the spelling is now
> **`@grad[constants=[x, y]]`**, `grad_const` is DELETED, and a bare `@grad`
> is `@grad[constants=[]]` by construction (the default `[]` is surface
> syntax reflected through the same path a supplied argument takes). No
> program's MEANING changed and no gradient moved — the nine multi-Tensor
> cases, the five refusal rows and `examples/grad_descent.velo` were
> re-spelled and their numbers are unchanged. The keyword is `constants`,
> not the `const` this section's own "Why TWO macro names" paragraph
> imagined, because `const` is a velo KEYWORD and so cannot be a parameter
> name (naming.md R38). Everything below is the C8 record as written; read
> every `@grad_const[[...]]` in it as `@grad[constants=[...]]`.

Through C7, `@grad` differentiated the **FIRST** Tensor parameter and every
further one rode the forward pass as an untracked CONSTANT. That was not a
refusal and produced no diagnostic: the sibling compiled, ran, and returned
the right loss — with one gradient, silently, however many parameters the
model had. `docs/classifier-app-design.md`'s G4 named it, and C7's own
correction is the sharpest statement of why it mattered: **this is a
missing-gradient gap, not a refusal**, and a missing derivative is the one
kind of wrongness this macro cannot make visible downstream. An MLP has four
parameter tensors; a logistic regression has two, because a bias is a
tensor too.

### DEC-TM-14 — every Tensor parameter is differentiated; the constants are named

> **RULED 2026-09-13 (user): the all-tracked default stands** — every Tensor parameter is differentiated unless named in `@grad[constants=[...]]`.

> Two shapes the review measured as legal and harmless, recorded rather than refused: `@grad_const[[]]` (now `@grad[constants=[]]`) is an alias of bare `@grad` (nothing held constant) — since #145 that is not merely an alias but literally the same expansion, the default — and a name listed twice is held constant once. Neither is a refusal because neither can produce a wrong gradient.

**Ruled and implemented (C8).** Three parts:

1. **Default: every Tensor parameter is TRACKED.** One trailing `mut
   <param>_grad` out-parameter per tracked parameter, in PARAMETER order,
   after all the forward parameters — the existing out-parameter contract,
   repeated per parameter: `loss(x, w, b)` ⇒ `loss_grad(x, w, b, w_grad,
   b_grad)`. Shape and dtype of each out-parameter are its parameter's. The
   reverse sweep seeds one adjoint per tracked parameter and the C7 copy-out
   nest runs once per tracked parameter. This is what every framework does
   (`requires_grad` defaults to tracked); more importantly, of the three
   candidate defaults — tracked, constant, or today's positional rule — a
   SILENTLY ABSENT gradient is the worst, because nothing downstream can
   detect it.
2. **The opt-out is `@grad_const[[x, y]]`**, naming the Tensor parameters to
   hold constant. A batch and a target column are large and their gradients
   are never wanted; making the author SAY so is explicit and cheap, and
   the list is the short one (two names for an MLP with four parameter
   tensors).
3. **Refusals**, each by name: a listed name that is not a parameter of the
   decorated task; a listed name that is not a TENSOR parameter; every
   Tensor parameter marked constant (nothing left to differentiate); a
   bracket argument that is not a list, or a list element that is not a bare
   name. Plus the pre-existing out-parameter/adjoint collision checks, now
   run once per tracked parameter. NOT refused: a tracked parameter the body
   never reads — its gradient is a written ZERO (the copy-out runs for every
   tracked parameter), which is both the right answer and what a training
   loop needs, since an untouched out-parameter would feed the previous
   step's gradient into the update.

**Why TWO macro names rather than `@grad[const=[x]]` — HISTORY, CLOSED BY
GITEA #145.** Measured, not assumed, before the surface was designed: a
procedural item macro's bracket arity had to match its declared
`Expr`-parameter count EXACTLY (`macro_item_bracket_args_ok`, MHF-S4), and a
bracket KEYWORD argument was refused by name. So one macro could not have an
optional bracket — `@grad` and `@grad[…]` could not both be the same macro —
and `const=[x]` could not be spelled at all. Requiring the bracket everywhere
(`@grad[[]]`) would have rewritten every existing `@grad` call site for
nothing. Variadic/defaulted bracket arguments were a KNOWN, deliberately
deferred macro-system item, so working within it here was respecting a
ruling, not routing around a gap — and this paragraph said what would happen
when that item landed: *"`grad_const` collapses into `grad`'s optional
bracket with no change to the rule or to any program's meaning."*

**That is exactly what happened (gitea #145, DEC-MACRO-11).** The macro
system now binds bracket arguments through the ordinary call rule, so
`grad_const` is deleted and its behaviour is `grad`'s `constants: Expr = []`
parameter. Two details the prediction could not have: the keyword is
`constants`, because `const` is a velo KEYWORD and cannot be a parameter
name; and there is no longer even a shared-wrapper seam to drift, since
there is ONE entry point over `_ag_synthesize` instead of two.

Rejected alternative, recorded: **`@grad_wrt[[w, b]]`**, naming the TRACKED
set instead. It has one real advantage — adding a Tensor parameter to a loss
then cannot silently change the sibling's arity — but it makes the common
call site carry the LONGER list (four names for an MLP, against two), it
restates what the signature already says, and it reads as a second, parallel
parameter list to keep in sync. `wrt` is also an abbreviation, against
naming.md R3. Both spellings are exactly as expressive; this is a taste
call made once, recorded here rather than re-litigated.

### What the fence lift found

Done first, in a scratch copy, per the doctrine: make the classification
track every Tensor parameter and read the diagnostics rather than reasoning
about them.

- **The machinery was already axis-agnostic.** Exactly THREE functions read
  the single differentiated parameter (`_ag_lookup_shape`,
  `_ag_find_adjoint`, and the entry task); every VJP emitter reaches a
  parameter only through those, so admitting N tracked parameters needed **no
  change to any VJP at all**. The first build after the classification change
  produced correct gradients for both operands of a `matmul` (hand-checked
  against `dA = dC·Bᵀ`, `dB = Aᵀ·dC`) and for a `+`-composed bias.
- **The break is entirely at the CALL SITE**, and it is loud: an existing
  two-Tensor-parameter program fails with `missing argument for parameter
  'b_grad'`, naming the new out-parameter. Nine cases in the tree call such a
  sibling; all nine now say `@grad_const`, which is what they always
  silently got, and their numbers are unchanged.
- **The `GRAD_MAX_CONSTS` cap (3) had to go** — the same shape of finding as
  C7's extent ceiling. It was the retired C builtin's fixed-size table, never
  a property of differentiation, and the dream's own MLP loss declares SIX
  Tensor parameters. Nothing in the macro is fixed-size; the two
  `*_too_many_tensor_params` refusal cases and their needles are deleted
  rather than re-pointed (the refusal no longer exists).
- **One behaviour change beyond arity**: a second Tensor parameter with an
  INTEGER dtype used to ride as a constant silently; it is now tracked and
  refused by the existing float-storage message. Correct — an integer tensor
  cannot be differentiated — and the fix is to mark it constant.
- **A new self-collision check was NOT added, deliberately.** Two minted
  names cannot collide with each other: both spellings (`<p>_grad`,
  `ag_d__<p>`) are injective in the parameter name and a task's parameter
  names are unique. A `loss(w, w_grad)` is caught against the decorated task
  by the existing `_ag_name_is_bound`, which now runs once per tracked
  parameter — `grad_multi_out_param_collision` pins that it fires at the
  SECOND one, which a loop testing only its first iteration would miss.

### Pins (all VM == native, `assert_codegen` + an absolute `assert_case_vm_int`)

`grad_multi_matmul_both_fd` (both matmul operands at once — the second
operand's adjoint has always been computed and always discarded);
`grad_multi_logreg_64x32_fd` and `grad_multi_logreg_1000x64_fd` (the dream's
own `loss(x, w, b)` at the classifier's shape, the bias gradient being the
one that did not exist before this slice); `grad_multi_mlp_fd` (four tracked
parameters whose four gradients are four DIFFERENT numbers, plus absolute
checks on each, so an out-parameter ORDER swap fails rather than coincides);
`grad_multi_unread_param_zero` (a written zero, over a pre-filled
out-parameter); `grad_const_vs_default_exact` (the same body under both
spellings, with the const sibling's `w` gradient bit-identical to the
default sibling's — and the arity difference pinned by the program
compiling at all, which is the only way a NEGATIVE can be pinned once there
is no out-parameter to inspect). Six refusal rows in `meta.velo`. The op set
is still C7's, so these losses use `relu`/`sum`/`matmul`/`+` where the dream
writes `sigmoid`/`log`/`/` — gitea #115 (C9).

---

## 11. `@grad`'s op set gains `/`, broadcast, the transcendentals, and `transpose` *(SHIPPED — gitea #115, classifier slice C9)*

`docs/classifier-app-design.md`'s G5 named the gap: the dream's own loss
(§1.4, `logistic_loss`/`mlp_loss`) writes `sigmoid`, `.log()`, tensor `/`
and a tensor<->scalar broadcast (`z + b`, `1.0 - p`) — none of them in
`@grad`'s op set through C8. Every op the language already has (gitea #116's
`/`/broadcast, gitea #117's four transcendentals, T4's `transpose()`) now
has a VJP; nothing new was added to the LANGUAGE by this slice, only to the
macro that differentiates it.

### The fence-lift baseline (method step 1)

Per CLAUDE.md's "widen a gate, prove it with the fence still up" doctrine,
before any VJP was written: in a scratch copy, `sigmoid()` was folded into
`relu()`'s own classification arm (so a `sigmoid()` call is ACCEPTED but
gets `relu`'s WRONG masked-scatter VJP instead of a real one) and the
central-difference FD case below (`grad_sigmoid_fd`'s own body, `L(w) =
sigmoid(w)[0] + sigmoid(w)[1] + sigmoid(w)[2]` at `w = [0.3, -0.5, 1.2]`)
was run. It went RED: `g[0] = 1.0` (relu's mask, `w[0] > 0`) against a true
central-difference gradient `fd0 ≈ 0.2445`; `g[1] = 0.0` (relu's mask,
`w[1] < 0`) against `fd1 ≈ 0.2350` — both probes wrong, encoded `3`. This is
the baseline the slice brief asked for: **a missing VJP is a wrong
gradient, not a crash** — the sibling compiles and runs, and the numbers are
simply wrong, exactly the class parity itself cannot see (T7-1's evidence
rule, restated for this op set).

### The VJP table, as shipped (`y` = that instruction's own forward output,
reused from the tape; `dy` = the incoming adjoint)

| Op | Forward | VJP | Emitter |
|---|---|---|---|
| `exp` | `y = x.exp()` | `dx += dy * y` | `_ag_emit_exp` |
| `log` | `y = x.log()` | `dx += dy / x` | `_ag_emit_log` |
| `sigmoid` | `y = x.sigmoid()` | `dx += dy * y * (1 - y)` | `_ag_emit_sigmoid` |
| `tanh` | `y = x.tanh()` | `dx += dy * (1 - y * y)` | `_ag_emit_tanh` |
| `erf` | `y = x.erf()` | `dx += dy * (2/sqrt(pi) * exp(-(x*x)))` | `_ag_emit_libm_row` |
| `gelu` (exact) | `y = x.gelu()` | `dx += dy * (0.5 * (1 + erf(x/sqrt(2))) + x * exp(-(x*x)/2)/sqrt(2*pi))` | `_ag_emit_libm_row` |
| `sqrt` | `y = x.sqrt()` | `dx += dy / (y * 2)` | `_ag_emit_libm_row` |
| `log2` / `log10` | `y = x.log2()` | `dx += dy / (x * ln 2)` / `dx += dy / (x * ln 10)` | `_ag_emit_libm_row` |
| `log1p` | `y = x.log1p()` | `dx += dy / (x + 1)` | `_ag_emit_libm_row` |
| `expm1` | `y = x.expm1()` | `dx += dy * (y + 1)` | `_ag_emit_libm_row` |
| `exp2` | `y = x.exp2()` | `dx += dy * (y * ln 2)` | `_ag_emit_libm_row` |
| `sin` / `cos` | `y = x.sin()` | `dx += dy * cos(x)` / `dx -= dy * sin(x)` | `_ag_emit_libm_row` |
| `mean` | `m = x.mean()` | `dx[i] += dm / n` (`n` the element count) | `_ag_emit_mean` |
| `sum(axis=k)` / `mean(axis=k)` | `r = x.sum(axis=0)` | `dx[i, j] += dr[j]` (axis 0) or `dr[i]` (axis 1), divided by the reduced extent for `mean`; rank-2 receiver, literal axis | `_ag_emit_reduce_axis` |
| `transpose` | `y = x.transpose()` | `dx += transpose(dy)` | `_ag_emit_transpose` |
| `a / b` (two tensors) | `y = a / b` | `da += dy / b`; `db -= dy * y / b` | `_ag_emit_div` |
| `t + s` / `s + t` | `y = t + s` | `dt += dy` | `_ag_emit_broadcast_add` |
| `t - s` | `y = t - s` | `dt += dy` | `_ag_emit_broadcast_sub_ts` |
| `s - t` | `y = s - t` | `dt -= dy` | `_ag_emit_broadcast_sub_st` |
| `t * s` / `s * t` | `y = t * s` | `dt += dy * s` | `_ag_emit_broadcast_mul` |
| `t / s` | `y = t / s` | `dt += dy / s` | `_ag_emit_broadcast_div_ts` |
| `s / t` | `y = s / t` | `dt -= dy * y / t` | `_ag_emit_broadcast_div_st` |

`a / b`'s `db` term and `s / t`'s VJP both use the **`y`-based form**
(`-dy * y / <denominator>`) rather than recomputing `a / b^2` or `s / t^2`
directly — one fewer temporary, same value (`d(a/b)/db = -a/b^2 =
-(a/b)/b = -y/b`), reusing "the tape is the locals" exactly as `exp`/
`sigmoid`/`tanh` reuse their own forward output.

ADD and MUL are **commutative**, so `_ag_classify_rhs`'s broadcast arm
normalizes BOTH source orders (`t + s` and `s + t`; `t * s` and `s * t`)
onto the same `add_ts`/`mul_ts` op — there is no `add_st`/`mul_st` to emit.
SUB and DIV are not commutative, so each keeps a `_ts`/`_st` pair with
opposite-sign or differently-shaped VJPs (`_ag_broadcast_op` is the one
function that makes this call, so the normalization rule has one copy).

### The scalar-tracking rule (REFINED by review — the first cut over-refused)

A broadcast's scalar operand is **never itself differentiated** — this
macro has no adjoint slot for a scalar the way it does for a tracked
Tensor parameter (scalar parameters ride the forward pass unchanged, same
as before this slice). The risk is not a crash but a SILENT missing
gradient: if the scalar operand were itself a value **derived from tracked
data within the body** (e.g. `n = w.sum(); z = w / n`), admitting it as an
ordinary broadcast operand would drop that contribution without saying so
— exactly the "missing derivative is the one kind of wrongness this macro
cannot make visible downstream" argument DEC-TM-14 already made for an
untracked Tensor parameter. So `_ag_classify_rhs` **refuses by name**
whenever the scalar side of a broadcast is DERIVED — "refuse, the honest
option," per the slice brief; `grad_body_scalar_derived` (`tests/lang_cases/
meta.velo`) pins it.

**The first cut refused too much, review-caught.** It refused ANY
body-local instruction as the scalar side, on the reasoning "a body-local
might be derived." But a plain scalar PARAMETER (`lr`, `n`, a bias —
`grad_broadcast_param_exact`, and every logistic-regression FD case below)
was already fine, and two body-local SHAPES carry the identical zero-risk
property a parameter has, because neither can ever be "derived from
tracked data": a scalar bound from a bare LITERAL (`c = 2.0; z = w * c`
has no gradient at all to drop) and a scalar bound as a plain ALIAS of a
PARAMETER (`d = lr; z = w + d` is exactly that parameter, unchanged). The
first cut refused both, silently over-restrictive rather than unsound —
caught by review, not by any planted defect, since an over-refusal cannot
itself be a wrong gradient. `_ag_scalar_broadcast_source_ok` is the fix:
ONE lookup past a body-local name — if it is bound from a literal, or is
an ALIAS whose own target is (one hop, not a chased chain) a parameter,
it is accepted; anything else bound within the body (an arithmetic
result, an index read, a kernel call, or an alias of ANOTHER instruction)
is still refused. `grad_broadcast_literal_local_exact` pins both accepted
shapes with an exact gradient, side by side with the refusal pin above.

**Teeth for the refusal itself, review-planted**: `_ag_is_instr_name`
(the base "is this name body-local at all" membership test
`_ag_scalar_broadcast_source_ok` is built from) forced to always answer
`False`, via `tools/teeth_run.sh -d <scratch copy> -t test_lang_meta -r
'./build/tests/unit/test_lang_meta'` (no revert — the neuter IS the
uncommitted content of the prepared copy). `test_meta_grad_refusals`
failed exactly where it should: `Expected 1305 Was 0:grad_body_scalar_
derived` — the case that should refuse (`VELO_ERROR_LANG_TYPE`, 1305)
silently compiled instead (`VELO_SUCCESS`, 0), because the neutered
membership test makes the top-level gate ("not body-local -> safe") fire
unconditionally. This is the exact review finding restored: before this
case existed, the SAME neuter left every test green.

### Pins (`tests/lang_cases/codegen/`, all VM == native via `assert_codegen_loaded_pure`)

Hand-exact (power-of-two operands chosen so every intermediate is bit-exact
in F32, the `grad_relu_exact`/`grad_matmul_nonsquare_exact` discipline):
`grad_div_exact` (two DIFFERENT tensors, `da`/`db` both checked);
`grad_broadcast_add_sub_exact` (all four operand-order combinations of `+`/
`-`); `grad_broadcast_mul_div_exact` (ditto for `*`/`/`, chosen so the two
probed elements get DIFFERENT gradients); `grad_broadcast_param_exact` (the
scalar is a task PARAMETER, not a literal); `grad_div_scalar_chain_exact`
(the slice brief's own example, `(t * 2.0 + 1.0) / s`, mixing tensor/tensor
`/` with two scalar broadcasts in one chain); `grad_transpose_exact`
(non-square `[2, 3]`, chained through `relu()`/`sum()` so the transposed
MASK POSITION is pinned, not merely the shape — a wrong-axis adjoint would
also FAIL TO COMPILE, the same stronger-failure-mode argument
`grad_matmul_nonsquare_exact` and TM-S6's matmul plant both rest on);
`grad_broadcast_literal_local_exact` (review addition — the accepted twin
of `grad_body_scalar_derived`'s refusal, a literal-bound local AND an
alias-of-a-parameter local in one program).

Central-difference (irrational at any non-zero input, so parity's own
blind spot applies and a central difference is the independent oracle,
T7-1's rule): `grad_exp_fd`, `grad_log_fd`, `grad_sigmoid_fd` (literally the
fence-lift baseline case above, now green), `grad_tanh_fd` — each isolates
one kernel over `w = [0.3, -0.5, 1.2]`, a value on both sides of zero.

The op set composed into the actual losses it exists for:
`grad_logreg_sigmoid_logloss_64x32_fd` (the dream's own `logistic_loss`
shape, §1.4), `grad_logreg_sigmoid_logloss_1000x64_fd`
(`classifier_train.velo`'s own [1000, 64] weight column against a 32-document
batch), and `grad_mlp_tanh_hidden_fd` (the dream's MLP variant with a TANH
hidden layer — `grad_multi_mlp_fd` above already covers the RELU one).

### Teeth (planted in scratch copies, `tools/scratch_copy.sh`, per-op — matching TM-S6's own method for the ops it added)

- **Sigmoid missing the `(1 - y)` factor** (`_ag_emit_sigmoid` reduced to
  `dx += dy * y`, `exp`'s own formula): `grad_sigmoid_fd` failed 14 (all
  three probes outside tolerance; `w[0] > 0`'s wrong gradient happens to be
  the largest of the three, past the FD tolerance by more than an order of
  magnitude).
- **`s - t`'s sign dropped** (`_ag_emit_broadcast_sub_st` changed from
  `BinOp.SUB` to `BinOp.ADD`): `grad_broadcast_add_sub_exact` failed 12
  (both `grad[0]`/`grad[1]` wrong, loss unaffected since the forward pass
  never changed — the per-element gradient becomes `1+1+1+1 = 4` instead of
  `1+1+1-1 = 2`).
- **`transpose()` dropped from the adjoint** (`_ag_emit_transpose` reduced
  to `dx += dy`, no `.transpose()` call): `grad_transpose_exact` **failed to
  COMPILE** — `elementwise arithmetic needs the same shape on both sides;
  Tensor[F32, [2, 3]] and Tensor[F32, [3, 2]] disagree on axis 0` — the
  non-square shape turns a wrong adjoint into the stronger failure mode, the
  same property `grad_matmul_nonsquare_exact` and TM-S6's own matmul plant
  both rely on.
- **`log`'s VJP as `dy * x`** instead of `dy / x` (`_ag_emit_log`'s `DIV`
  changed to `MUL`): `grad_log_fd` failed 14 (all three probes outside
  tolerance).

Each plant was reverted and the scratch copy discarded afterward; the tree
under review was never touched.

### Parity and ASan

`tools/parity.sh` and `tools/parity-asan.sh` (`build-asan/` bootstrapped for
this slice) both ran clean over every new case above, on both an accel-ON
default configure and a `-DVELO_TENSOR_ACCEL=OFF` scratch build — bit-for-bit
identical results on all three configurations (native == VM == ASan-clean ==
accel-OFF), including the two shapes large enough to exercise the loop-form
copy-out (`grad_logreg_sigmoid_logloss_1000x64_fd`'s 64000-element weight
column).

### What flipped in `meta.velo`/`test_lang_meta.c`

`grad_body_division` (`y = w / w`) and `grad_body_scalar_broadcast` (`y = w
* 2.0`) are GONE from `tests/lang_cases/meta.velo` — ordinary accepted velo
now, with their positive pins in `codegen.velo` above. `grad_transcendental_
refused` (meta.velo's own end-of-file banner from gitea #117/C4) is also
GONE: that case called `.sigmoid()` on a SCALAR (an `Index` read's result),
which was never really "refused because #115 hadn't shipped" in the
interesting sense — `sigmoid()` is a tensor-only method, so that shape is
still refused today, just by the ordinary "receiver must be a tracked
Tensor" message rather than the generic call catch-all. The real
accepted-now shape is `grad_sigmoid_fd`, which calls `.sigmoid()` on the
tracked tensor parameter itself. All three needle rows are removed from
`test_lang_meta.c`'s tables (not re-pointed, since there is no refusal left
to name), with a comment at each site explaining the removal, the same
convention `grad_shape_too_large`'s own flip (gitea #113) established.

---

## 12. `@elementwise`'s element count is no longer required to be a literal *(SHIPPED — gitea #120, classifier epic slice C10)*

### The finding, in one sentence

TM-S1 shipped `@elementwise`'s `n` as a required `Int` AST literal because,
at the time, `reshape`'s bracket was compile-time only — DEC-TM-2(c) rejected
deriving `n` on exactly that premise. Gitea #112 (classifier C2) later gave
`reshape` a run-time extent arm; `elementwise`'s own stricter literal-only
gate simply outlived the reason it existed, and it is the ONLY thing that
stood between `@elementwise` and a runtime-sized tensor — the fence-lift
probe (method step 1) found no emitter bug at all once the gate was down,
on any of a runtime rank-1 array, a dynamic rank-2 tensor, a row view
operand, or a mismatched-length pair (which faults exactly where a
hand-written `reshape[n]()` already would). The whole fix is deleting the
macro's own check.

### DEC-TM-15 — `n` is any int-valued expression; the count comes from the caller, not from `elementwise` itself

(a) **Delete `elementwise`'s own "`n` must be an `Int` literal" check
(`_require_int_literal`) outright. `n` rides through verbatim into
`reshape[n]()`'s bracket and `range(n)`'s call, exactly as before; the
ORDINARY checker enforces everything that matters at the splice site,
precisely as it already does for `out`/an input not being tensor-typed.**
A literal `n` against a static tensor is still a COMPILE error on a
mismatch (`tensor_reshape_count_mismatch`'s own rule, unchanged since
before TM-S1 — `elementwise` never had a bespoke message for this, so
there is nothing to retire); a computed `n` (`len(t)` for a rank-1
operand, `len(t) * len(t[0])` for a rank-2 one, or a row view's own
`len()`, gitea #119) is the run-time agreement `reshape` already makes,
one `reshape[n]()` per operand — so two operands whose actual lengths
disagree fault at whichever one's `reshape` first disagrees with `n`, at
that call's OWN position (the macro-authored `Let`, stamped to the
`@elementwise(...)` invocation's line per macros-design.md §1.5). No new
cross-operand agreement check was added, because none was needed: this is
the identical mechanism that already made a wrong LITERAL `n` a compile
error, now simply reachable at run time too.

**Addendum — `n` is evaluated EXACTLY ONCE (independent review,
Should-fix, applied by amendment).** As first shipped, "`n` rides through
verbatim" meant literally: the SAME `n` expression was spliced into k+2
sites (`out`'s `reshape[n]()`, each input's `reshape[n]()`, and
`range(n)`), so a SIDE-EFFECTING `n` — a call, not merely a name or a
literal — ran k+2 times instead of once, unlike an ordinary call's
argument (always evaluated exactly once). MEASURED:
`@elementwise(count_calls(), out, [w], [x], x * 2.0)` called
`count_calls()` THREE times on both backends (1 input, k+2 = 3 sites).
Fixed by binding a NON-TRIVIAL `n` (anything but a bare `Int` literal or a
bare `Ident`) to a single hidden `ew_n` local up front (`Let("ew_n", ...,
n)`, exactly like the existing `ew_fo`/`ew_fi<i>` binders) and referencing
that binding at every site instead. A bare `Int`/`Ident` is deliberately
left UN-hoisted, spliced directly as before,
for two reasons that both matter: re-splicing either is unobservable (a
literal computes nothing; re-reading an unmutated local with no
intervening user code between the macro's own generated statements yields
the identical value), and — the reason this could not be a blanket
hoist — the checker's own constant evaluator (`try_fold_int`) has no case
for `Ident`, so hoisting a LITERAL `n` into `ew_n = n` and using
`Ident("ew_n")` at the bracket would have stopped it from folding, moving
`error_elementwise_literal_count_mismatch`'s literal-against-a-static-
tensor mismatch from a COMPILE error to a run-time fault — a real
regression this addendum's own first draft introduced and both
`test_lang_typecheck` (`ctest`) and independent review's own re-run of the
ladder caught immediately. Pin: `elementwise_count_evaluated_once`
(`codegen.velo`) — a counting task as `n`, an ABSOLUTE pin that
`counter[0] == 1` on both backends. Teeth (`tools/teeth_run.sh`, reverting
`elementwise.velo` to HEAD, i.e. the pre-addendum shipped state): the pin
reads `Expected 1 Was 3`, and nothing else regresses (1158 Tests, exactly
1 Failure).

(b) **Have `elementwise` itself derive `n` from `out` when the caller omits
it (a default bracket argument, gitea #145).** Rejected: DEC-MACRO-11's
defaults are surface SYNTAX reflected independently of any sibling
argument's bound value — a default written as `len(out)` reflects to
`Call(Ident("len"), [Ident("out")])`, a literal token "out" that means
nothing in the caller's scope (it is not wired to whatever expression the
caller actually passed for the `out` parameter). There is no mechanism by
which a parameter's default can see another parameter's bound value, so
`elementwise` cannot auto-supply a count from `out` this way. A deeper
route — having the macro's own compile-time body branch on `out`'s RANK
and build `len(out)` vs. `len(out) * len(out[0])` itself — is also
unavailable: a `@macro` task's procedural body runs BEFORE Pass 2 resolves
any type (DEC-MACRO-8), so `out`'s rank is not yet a fact anything running
inside `elementwise` could ever consult; only the ORDINARY checker, once
the expansion splices back in, knows it. (Rank IS static — it is only an
individual extent that C2 lets be dynamic — so a hypothetical future
mechanism letting a macro's output defer a decision to `@if @typeof(...)`
at the SPLICE site could revisit this; nothing like that exists today, and
building it is disproportionate to what this item asks for.)

(c) **Retire the literal form of `n` entirely, requiring a computed
expression.** Rejected: gratuitous churn on every existing caller
(`examples/elementwise_kernels.velo`, `examples/grad_descent.velo`, and
five of the eight pinned `elementwise_*` codegen cases) for no behavioural
gain — a literal `n` is simply the special case of "any Expr" where the
Expr happens to fold, and keeping it costs `elementwise` nothing (it is
not a separate code path; removing `_require_int_literal`'s call is the
one-and-only change to `elementwise.velo`'s control flow).

**Recommend (a).** "The count comes from the tensor itself" (this item's
own wording) is therefore something the CALLER writes as an ordinary
`len()` expression, never something `elementwise` derives on the caller's
behalf — the same division of labour DEC-TM-2 already drew for `out`/an
input's tensor-ness, extended to `n`.

### What the fence lift found (method step 1)

Nothing. Every one of the following compiled, ran, and agreed VM == native
== bit-exact with a hand-written reference on the FIRST try, once
`_require_int_literal`'s call site was deleted in a scratch copy:

- a runtime-length rank-1 `Array[F32]` (`Array[F32](n)`, `n = len(w)`);
- a dynamically shaped rank-2 `Tensor[F32]` (`Tensor[F32](rows, cols)`,
  `n = len(t) * len(t[0])`);
- a run-time row view (`t[k]`, gitea #119) as an operand, `len()`'d
  directly;
- two operands of DIFFERENT actual lengths — faulted on both backends at
  the same position, `reshape`'s own pre-existing run-time agreement
  (gitea #112), with no elementwise-specific code involved at all;
- a literal `n` against a mismatched STATIC tensor — still a compile
  error, unchanged.

The reason nothing broke: `elementwise`'s expansion shape (§4.1) never
inspected `n` itself past the deleted check — it was always spliced
verbatim into two positions (`reshape[n]()`, `range(n)`) that the ordinary
checker and both backends' emitters already handle for a hand-written
program. Removing the macro's own redundant, STRICTER gate could only ever
reveal pre-existing behaviour, never introduce new emitter surface — there
was no new emitter surface to add.

### Pins (`tests/lang_cases/codegen/`, all VM == native via `assert_codegen_loaded_pure`/`assert_codegen_loaded`, plus an absolute `assert_case_vm_int`)

`elementwise_dynamic_count_rank1_array` (runtime rank-1 `Array[F32]`,
`n = len(w)`); `elementwise_dynamic_count_rank2_tensor` (dynamic rank-2
`Tensor[F32]`, `n = len(t) * len(t[0])`); `elementwise_dynamic_count_row_view`
(a run-time row view operand, gitea #119); `elementwise_dynamic_count_
transcendental_broadcast` (a scalar broadcast, gitea #116, and a
transcendental, gitea #117's `exp`, over a runtime count, bit-for-bit
against `reference` — an unfused per-element loop through the identical
F32<->float64 storage round-trip, TM-S1's own cross-oracle term, DEC-TM-10).
`elementwise_dynamic_count_mismatch_faults` is a fault-position pin
(`assert_fault_position`, `tests/unit/test_lang_codegen_*.c`): two operands of
different actual lengths fault at the `@elementwise(...)` invocation's own
line, the position every macro-authored scaffold node carries. One
`typecheck.velo` case, `error_elementwise_literal_count_mismatch`, replaces
the retired `error_elementwise_n_not_literal` and pins the LITERAL form's
fate: unchanged, still a compile error against a disagreeing static tensor,
via the ordinary (non-macro-specific) `"reshape must preserve the element
count"` message.

### Teeth

`tools/teeth_run.sh` against `src/velo/lang/stdlib/elementwise.velo`
(reverting the whole slice's one-file diff to HEAD, which restores
`_require_int_literal`'s call): every one of the four new positive/fault
`elementwise_dynamic_count_*` cases goes RED with the pre-slice message
(`macro 'elementwise': elementwise: n must be an integer literal`), because
each one's `n` is a computed expression that the reverted gate refuses
outright. This is the only teeth-check this slice's diff supports: the
change is a two-line deletion (the call site and, separately, the now-dead
`_require_int_literal` task) with no new derivation logic of its own to
plant a second, independent bug into — the count-agreement enforcement the
mismatch case exercises is pre-existing `reshape` machinery (gitea #112),
untouched by this slice and already teeth-proven by that item's own work.

### Parity and ASan

`tools/parity.sh` and `tools/parity-asan.sh` ran clean over every new
program above, on both the accel-ON default configure (CBLAS present) and
a `-DVELO_TENSOR_ACCEL=OFF` build — identical results on all four
configurations (native == VM == ASan-clean == accel-OFF).

### What flipped

`error_elementwise_n_not_literal` is GONE from `tests/lang_cases/
typecheck.velo` (replaced by `error_elementwise_literal_count_mismatch`,
pinning a different, still-true property); `test_tc_elementwise_n_not_
literal_rejected` is GONE from `test_lang_typecheck.c` (replaced by
`test_tc_elementwise_literal_count_mismatch_rejected`). `elementwise.velo`
loses `_require_int_literal` and every doc reference to it; every other
existing `elementwise_*`/`error_elementwise_*` case is UNCHANGED and still
passes, because a literal `n` was always just one value the relaxed
parameter can take.

## 13. Run-time tensor extents under `@grad` *(SHIPPED — gitea #173, classifier epic slice C18 follow-up)*

### The finding, in one sentence

`@grad`'s last shape fence — *"every extent a literal integer"* — outlived
its reason exactly the way `@elementwise`'s `n` did one section above: it
was written when a `Tensor[…]` spelling folded every extent to a constant,
gitea #112 (classifier C2) made an extent run-time everywhere else in the
language, and the macro's own `_AgShape.dims: List[int]` was simply the
last place that fact had not reached. Lifting it needed **no new language
surface at all**: a value's extents are already readable as `len(v)` and
`len(v[0])`, which is what DEC-T-DYN-3 and DEC-T-VIEW-6 each predicted when
they declined to add a `.shape`/`.extent(k)` accessor.

### DEC-TM-16 — the rank stays static; an extent is a literal or a run-time read off the argument

> **A Tensor parameter's RANK is static (DEC-T-DYN-1, unchanged). Each of
> its EXTENTS is either a compile-time literal — the pre-#173 path,
> byte-for-byte unchanged — or `_`, in which case the synthesized sibling
> reads it at RUN time off the value whose shape it is: `len(v)` at axis 0,
> `len(v[0])` at axis 1. A bare `Tensor[F32]` is rank 2 with both extents
> run-time (DEC-T-DYN-2). Shape AGREEMENT between operands is not this
> macro's business and never was: it is the language's own rule, a compile
> error where both extents are constants and a positioned run-time fault
> where either is not (DEC-T-DYN's second sentence).**

Three consequences are worth stating because each was a decision:

(a) **The sentinel lives in `dims`, not in a parallel list.** `_AgShape.
dims[axis]` is `-1` at a dynamic axis — the language's own
`VELO_LT_ARRAY_DYNAMIC` read at the macro's altitude. That is the same
reservation T4 made and C2 collected on, and it buys the same thing here:
by far the commonest read of `dims` in this module is `len(dims)` for the
RANK, and every one of those sites is untouched. A reader that needs the
VALUE has to ask, and that set of sites is exactly what this slice changed.

(b) **A shape is OWNED by the value it describes, and an instruction
re-owns the shape it carries out.** `_AgShape` gained an `owner: str`, and
`_ag_extent_expr(shape, axis)` is the one function that turns an axis into
an expression — the literal, or `len(<owner>)` / `len(<owner>[0])`. Both
sites that need a real extent read it from there (the reverse sweep's loop
bounds in `_ag_wrap_loops`, and the adjoint zero-constructor's run-time
arguments in `_ag_tensor_zero`), so the loop that walks a tensor and the
constructor that allocates it cannot come to disagree about its extent —
the "a condition read at two emitter sites becomes a NAMED PREDICATE"
rule of CLAUDE.md, applied to a shape instead of a condition. `_ag_shape_
owned` re-stamps the owner at every tensor-producing arm of
`_ag_classify_rhs`, so `h = x.matmul(w)`'s result reads its extents off
`h` rather than chasing `x` and `w`; the same re-stamp is what makes
`transpose()`'s reversed shape correct without reversing any expression.

(c) **`len` joins `range` as a free name the sibling calls**, and is
refused as a binding by the same `_ag_binds_free_name` (generalized from
`_ag_binds_range`) — but only where a dynamic extent actually reaches the
expansion. A fully literal `@grad` emits no `len()` at all, so refusing its
author's `len` local would be a refusal about nothing. Both sides are
pinned: `autograd_dynamic_binds_len` (meta.velo) refuses,
`autograd_literal_binds_len_ok` (codegen.velo) computes a gradient.

### What the fence lift found — and what it did NOT find

The prescribed lift was done first, in a throwaway scratch copy, and then —
because a probe of the macro under a faked shape would only have tested the
fake — the **synthesized sibling was hand-written** for a dynamic
`matmul`/broadcast/`relu`/`sum` loss and run on both backends before a line
of the macro changed. The findings:

1. **Nothing was missing.** `len(v)`, `len(v[0])` (the gitea #119 row
   view), `Tensor[F32, [_, _]](a, b)`, `Tensor[F32, [_, 3]](a)`,
   `Tensor[F32, [_]](n)`, and a `mut g: Tensor[F32, [_, _]]`
   out-parameter written element-by-element and read back by the caller all
   worked at the first attempt, VM and native, byte-identical. No new
   surface was added, and none was needed.
2. **`len(v[0])` could not fault** when this shipped: an extent of 0 was
   refused at the constructor. Since gitea #1844 a run-time extent of 0 is an
   empty tensor: the zero-constructor and the broadcast dispatch read the
   axis-1 extent as `len(v.transpose())`, which an empty axis 0 cannot make
   fault, while a loop bound keeps `len(v[0])` inside the axis-0 loop (it
   runs only when a row exists, and a plain `len` keeps the loop rewinding
   its arena).
3. **A run-time disagreement faults at the DECORATED TASK's declaration
   line**, both for a minted statement (the copy-out into an undersized
   gradient out-parameter) and for a SPLICED one (the author's own
   `x.matmul(w)` in the forward pass). That is macro REIFICATION, not this
   slice: a synthesized sibling exists in no source file, so every statement
   it carries takes the position the expansion was stamped with. Recorded
   as residue rather than fixed here, and pinned in both shapes
   (`grad_dynamic_out_param_mismatch`, `grad_dynamic_forward_mismatch`) so
   that the day a spliced statement keeps its own position, the second case
   fails and gets read rather than silently improving.
4. **The dimension-variable arm is unreachable, so it does not get its own
   message.** An extent that is a bare name other than `_` is a
   const-generic dimension variable, which only a GENERIC task can bind —
   and `@grad` refuses a generic task outright, before any shape is parsed
   (`grad_generic_task`). It is refused with the same text the catch-all
   uses rather than a message no case could pin.

### Pins

**The oracle is the literal twin.** A synthesized gradient has no
independent reference to check against, so the cross-oracle pattern TM-S6
used against the retired C builtin is re-pointed: the same data through a
literal-shaped `@grad` and a run-time-shaped one, required **bit-for-bit
equal**. It is a real property rather than a coincidence of structure — the
two siblings emit the same ops in the same order and differ only in where
each extent comes from — and it covers the whole op set across five cases:

| case | what it reaches |
|---|---|
| `grad_dynamic_elementwise_cross_oracle` | tensor-tensor `+ - * /`, a tensor↔scalar broadcast in BOTH orders for all four operators, `sum()` |
| `grad_dynamic_kernels_cross_oracle` | `matmul` → `relu` → `exp` → `log` → `sigmoid` → `tanh` → `transpose` → `sum`, at a NON-square shape |
| `grad_dynamic_rank1_cross_oracle` | rank 1 — its own arm everywhere in the macro (one loop, `Index` not `MultiIndex`, the element read) |
| `grad_dynamic_mixed_extents_cross_oracle` | one parameter fully literal beside one MIXED `[_, 3]` — the rule is per AXIS |
| `grad_dynamic_constants_cross_oracle` | `@grad[constants=[x, y]]` where the CONSTANTS carry the dynamic shapes — the classifier's own arrangement |

A cross-oracle is blind to a wrong answer the two expansions SHARE, so
three cases are deliberately not one: `grad_dynamic_linear_bias_exact` is
hand-computed in F32-exact powers of two (`sum(x @ w + b)`, whose gradient
is `x`'s column sums), and `grad_dynamic_logreg_fd` / `grad_dynamic_mlp_fd`
are central-difference against the UNDECORATED forward task at the
classifier's own loss shapes, with `n`/`d` taken from `len()` and never
written as literals anywhere.

The two `_mismatch` cases above are the fault half, pinned by
`assert_fault_position` on both backends.

### Teeth

`tools/teeth_run.sh -t test_lang_codegen -a "_ag_extent_expr" -r
'./build/tests/unit/test_lang_codegen' src/velo/lang/stdlib/autograd.velo`
— the macro reverted to HEAD in a scratch copy, the new cases kept. Red, by
name:

```
test_codegen_grad_autograd:FAIL:item macro 'grad': '@grad' requires a
Tensor parameter whose extents are literal integers; 'w' has a run-time
shape (gitea #113 lifts this)
```

`examples/classifier_train.velo`'s exact-transcript row has its own replant
(the model's seeded init scale perturbed `0.2` → `0.25` in a scratch copy;
every loss line moves).

### The literal path is byte-identical, measured

The emitted C for a literal-shaped `@grad` program's synthesized
`loss_grad` diffs **clean** across this slice (651 lines, `--emit-c` before
and after, `matmul`/broadcast/`relu`/`sum` over `[2, 3] @ [3, 1]`). The
only emitted-C difference anywhere is the `autograd` module's own reified
`_AgShape` struct gaining its `owner` field. Every pre-existing `grad_*` /
`autograd_*` case passes unchanged, which is the same evidence gitea #113's
loop rewrite offered for the same property.

### What this unblocked

`examples/classifier_train.velo` is re-cut onto
`docs/classifier-app-design.md` section 1.4's own shapes: no `VOCAB_CAP`
zero-padding, no fixed `BATCH` mini-batch draw, no `HIDDEN_CAP`, and no
literal-shaped local copies of the model's weights. It trains by plain
FULL-BATCH gradient descent over the real `[n, d]` split — the loop shape
the dream itself writes — and `--hidden N` now means N. The one delta that
remained was the scalar bias (gitea #174, row/column broadcasting), a
different rule entirely; it is CLOSED by section 14 below.

## 14. A stretched operand's adjoint is the sum over the stretched axis *(SHIPPED — gitea #174, DEC-T-BCAST)*

### The finding, in one sentence

Singleton-axis broadcasting (`docs/tensor-design.md`'s DEC-T-BCAST section)
makes `z + b` legal for a `[1, 1]` bias against an `[n, 1]` layer output, and
a `@grad` body that writes it gets a SILENTLY WRONG gradient for `b` unless
the reverse sweep reduces: the forward value stretches, so every row's
adjoint contributes to the one bias element, and `db += dy` contributes only
the first row's. MEASURED before the fix, on `sum(w + b)` with `w` a `[2, 3]`
and `b` a `[1, 3]`: `gb` came back `[1, 1, 1]` where the answer is
`[2, 2, 2]` — no error, no fault, both backends agreeing.

### The rule

**The adjoint of an operand that stretched on an axis is the SUM over that
axis.** The bias gradient is `gb = sum(g, axis=0)`. An operand that did not
stretch keeps the whole-tensor accumulate it always had, byte for byte.

It applies to the four two-tensor elementwise ops and nothing else — `add`,
`sub`, `mul`, `div` — because those are the only classifications whose two
operands can have different shapes. Each one's contribution to an adjoint is
an elementwise expression over the OPERATION's result shape (`dy`, `dy * b`,
`dy / b`, `-dy * y / b`; a stretched *other* operand stretches inside those
too), so the only question left is how much of that result belongs to this
operand — which is answered per axis.

### The decision is the ADJOINT'S OWN EXTENT, not a comparison

`_ag_bcast_mode` (autograd.velo) asks one question per axis: is this
adjoint's extent 1?

- **exactly 1** → REDUCE that axis. Correct whether or not the operand
  actually stretched, because a reduction over an axis whose contribution is
  also one element long is the identity. That totality is what lets the macro
  decide without knowing the other operand's shape at all.
- **2 or more** → never reduce; only a 1 can stretch.
- **`_`** → only the run time knows, so the test is emitted: `len(<owner>)
  == 1` / `len(<owner>[0]) == 1`, read through the same `_ag_extent_expr`
  every loop bound and every zero-constructor already use.

**THE DYNAMIC CASE IS NOT AN EDGE CASE HERE — IT IS THE PRIMARY ONE.**
Section 1.4's own `logistic_loss(w, b, x, y)` annotates the bias `b:
Tensor[F32]`, which is `[_, _]`: the macro cannot see that it is `[1, 1]`,
and the operand it is added to is `[_, _]` as well. A design that decided
"stretched" by comparing two annotations would have emitted the un-reduced
adjoint for exactly the program this slice exists to enable. So a rank-2
adjoint with both axes dynamic gets all four arms, nested; one dynamic axis
gets two; none gets exactly the single statement the module emitted before
#174.

### Why the reduction is spelled `c.transpose()[j].sum()` and not `c.sum(axis=0)`

The ruling names C5's `sum(axis=)`, and that IS what runs — but a macro
cannot BUILD that call. `axis=` is a keyword argument (a positional
`t.sum(0)` is refused by name), and the curated `ast` module's `Call` node
carries `callee` and `args` and no keywords at all, so `sum(axis=0)` cannot
be reified. What can be built is a run-time ROW VIEW (gitea #119's C6) and a
bare `sum()`:

- axis 1 (an `[n, 1]` adjoint): `c[i].sum()` — row `i` IS the reduction.
- axis 0 (a `[1, k]` adjoint): `ct[j].sum()`, where `ct` is `c.transpose()`
  bound once beside the contribution — row `j` of the transpose is column `j`
  of `c`.
- both axes (a `[1, 1]` adjoint): `c.sum()`, the full reduce.
- rank 1 (a `[1]` adjoint): `c.sum()`.

**Same numbers, same kernel, same accumulation.** `velo_tensor_sum_f` walks a
ref through its strides with ONE binary64 accumulator and the adjoint element
narrows once at its store — the accumulate-then-narrow-once rule DEC-T-BCAST
names, which an element-by-element `adj[0, j] += c[i, j]` loop would NOT have
given (it narrows per step). And the COST is the adjoint's own size, not the
contribution's: one kernel reduce per output element, so a `[1, hidden]` bias
over an `[n, hidden]` batch is `hidden` velo-level iterations, not
`n * hidden`.

The contribution is bound to a local (`ag_bc__<instruction>_<role>`, with
`ag_bt__...` for its transpose) before the dispatch, and ONLY when some axis
reduces or might — so a fully static, non-stretching operand emits the
identical statement it did before this slice. Both names are
collision-checked in `_ag_synthesize` against the decorated task's own, like
every other name this module mints.

### Pins

`tests/lang_cases/codegen/`, all VM == native via
`assert_codegen_loaded_pure` plus an absolute `assert_case_vm_int`:

- `grad_bcast_exact` — hand-computed F32-exact gradients for all four
  operators, all three rank-2 stretch shapes, and the stretched operand in a
  DENOMINATOR (whose contribution is also the one that subtracts).
- `grad_bcast_cross_oracle` — the same loss with the bias MATERIALIZED so
  nothing stretches; the reducing VJP's `gb` must be bit-for-bit the column
  sum of the materialized run's per-element gradients.
- `grad_bcast_logreg_dream_fd` / `grad_bcast_mlp_dream_fd` — section 1.4's
  own `logistic_loss` and `mlp_loss` with the dream's `b: Tensor[F32]`, at a
  run-time batch shape, central-differenced against the undecorated forward
  task. The `[1, hidden]` row bias is the interesting one: its adjoint is a
  per-COLUMN sum rather than a single total.

### Teeth

Planted in a `tools/scratch_copy.sh` copy, the TM-S6 method: with
`velo_tensor_ref_stretch` neutered to keep the source's own stride,
`grad_bcast_cross_oracle` returns **50** instead of 1 and `tools/parity.sh`
reports *"PARITY ok"* on the same wrong answer — the shared-kernel blindness,
measured, and the reason every case here carries an absolute expectation.
Before the macro half existed at all, the probe above returned `gb = 1 1 1`
for an answer of `2 2 2`.

### What this unblocked

`examples/classifier_train.velo`'s D-CT8 and D-CT9 and
`examples/classifier_serve.velo`'s D-CS4, all three closed: the bias is
section 1.4's own `Tensor[F32]`, it is TRAINED (a Tensor parameter is
differentiated, DEC-TM-14), and `predict(m: Classifier, x)` is written once
and shared between the two programs. `model.Classifier.b1`/`b2` moved to
`[1, cols]` rows with it (that module's D-M2).

## 15. A non-differentiable scalar CALL as a constant `@grad` body statement *(SHIPPED — gitea #185)*

### The finding, in one sentence

Section 1.4's own `logistic_loss`/`mlp_loss` bodies end with `n =
float(len(x))` then `loss = m / n` — and `@grad`'s body classifier
(`_ag_classify_rhs`) admitted only its named three-address OPERATION forms
(alias, `+ - * /`, a rank-1 index, a literal, and the named kernels) as an
RHS; a plain `Call` whose callee was not one of the kernel method names fell
straight to the shared catch-all, "may not call another task or method" —
probed directly on section 1.4's own line. `examples/classifier_train.velo`
threaded `n` through as a caller-computed parameter instead (D-CT7's own
residue, D-CT10 below), which is a real, RECORDED listing delta, not a
silent workaround — but it is also strictly narrower than it needs to be:
`len(x)` reads a tracked tensor's own SHAPE, never its DATA, so there is no
gradient contribution admitting it could ever drop.

### DEC-TM-17 — the admitted set is `len`/`float`/`int`, nested, over a shape read only

> **A non-differentiable scalar CALL is admitted as a constant-producing
> `@grad` body statement when: its result is a scalar (`int`/`float`), the
> only tracked-tensor mention anywhere inside it is a SHAPE read — `len(x)`
> (axis 0) or `len(x[0])` (axis 1), exactly the two spellings
> `_ag_extent_expr` itself already emits (DEC-TM-16, section 13) — and its
> callee is one of the explicit set `len`/`float`/`int`, nested arbitrarily
> deep (`float(len(x))`, `float(int(len(x)))`). Anything else — a different
> free function, a method call, a call wrapping a plain local or parameter
> rather than a literal or a further admitted call — stays refused by name,
> the same shared catch-all a user task call already fell to. The
> resulting local is classified `op == "literal"` — the SAME bucket a bare
> `Int`/`Float` literal gets — because both share every property that
> matters to the reverse sweep: no adjoint to compute (a "literal"
> instruction is never propagated INTO by `_ag_mark_needed`), and
> `_ag_scalar_broadcast_source_ok` already treats a "literal"-classified
> local as a safe tensor<->scalar broadcast source, which is exactly right
> here too.**

Why a SHAPE read is not a differentiable use, stated once rather than left
implicit: `@grad` differentiates VALUES with respect to the loss — it
carries no notion of a gradient with respect to a tensor's EXTENT, because
an extent is not a point the reverse sweep's chain rule passes through at
all (`len(x)` is a property of `x`'s allocation, not a function of the
floats `x` holds). So there is no contribution to drop by treating `len(x)`
as a constant, unlike the already-refused `n = w.sum(); z = w / n`
(`grad_body_scalar_derived`, section 11) — `w.sum()` genuinely reads `w`'s
DATA and its own gradient would be silently lost if the division treated it
as a constant, which is exactly why that shape stays refused while this one
is admitted. The classification rule matches this precisely: `len(...)`'s
own argument must resolve to a KNOWN tensor-shaped value (`_ag_lookup_
shape`) at exactly axis 0 or axis 1 (index 0), never an arbitrary
sub-expression — `len(lr)` (a scalar parameter) and `len(x[1])` (not a
shape read at all, an ordinary row) both stay refused, and so does
`float(c)` wrapping a plain body-local `c` rather than a literal or a
further admitted call: DEC-TM-17 names an explicit recursive SHAPE, not a
general "this call happens to touch no tracked data" rule, because the
latter would need real data-flow analysis this macro does not have (and
does not need — the admitted set already covers every constant-scalar
shape section 1.4 or the classifier example need).

### What this closed, and what it did not

`examples/classifier_train.velo`'s D-CT10 (below) closes: `logistic_loss`/
`mlp_loss` are written exactly as section 1.4 has them, `n` is no longer a
threaded parameter, and both `_grad` call sites drop the trailing
argument. The exact transcript (`lang_example_classifier_train`,
`tests/system/run_tests.py`) is unchanged byte for byte — the arithmetic
`n` participates in is identical either way, only HOW its value reaches the
body moved (a caller-computed float in, vs. a `len()` call evaluated by the
synthesized sibling itself at run time).

**Left open, found while reproducing section 1.4 verbatim and NOT part of
this issue's scope** (D-CT11, `examples/classifier_train.velo`'s own
header): section 1.4 also writes `m = 0.0 - s` — a bare float literal
combined with a plain SCALAR body-local, neither operand a tracked Tensor.
`_ag_classify_rhs`'s Binary arm admits "literal `OP` tensor" (a broadcast)
and "Ident `OP` Ident" (ordinary scalar arithmetic, when neither is a
Tensor) but has no arm for "literal `OP` scalar Ident" at all, so that
exact line is refused independently of DEC-TM-17 — a probe with the `n`
gap already closed still needs the file's pre-existing `zero: float = 0.0`
workaround (`m = zero - s`) to reach it. This is a different classifier
mechanism (a binary-operand shape, not a call), and DEC-TM-17 does not
widen it; recorded here as a named residual rather than folded into this
slice's admitted set.

### Pins

`tests/lang_cases/meta.velo` + `test_meta_grad_refusals`
(`tests/unit/test_lang_meta.c`): `grad_const_call_unadmitted_name` (a
non-kernel free-function call, `sqrt`), `grad_const_call_len_not_tensor`
(`len()` of a scalar parameter), `grad_const_call_len_nonzero_index`
(`len(x[1])`, not a shape read), `grad_const_call_float_of_local`
(`float(c)` wrapping a plain local) — all four fall to the same shared
catch-all `grad_body_call` already pins.

`tests/lang_cases/codegen/`, each an absolute (`assert_case_vm_int`)
plus cross-backend (`assert_codegen_loaded_pure`) pin:
`classifier_logistic_section14_cross_oracle` and
`classifier_mlp_section14_cross_oracle` — section 1.4's own bodies,
verbatim, cross-checked bit-for-bit within the same case against the
parameter-passing spelling every earlier pin used; `grad_const_call_sweep_
exact` — `len(x)` unused past its own classification, `float(int(len(x)))`
nested, a call-derived constant used as a broadcast source and used twice,
every step hand-exact; `grad_const_call_float_literal_exact` — the bare
`float(3)` shape with no `len()` at all.

### Teeth

Reverting `_ag_classify_rhs`'s new `Ident` callee arm (the admission this
section documents) makes every case above that contains `len(`/`float(`/
`int(` as a body statement fail to classify, reproducing the pre-#185
message verbatim: `error: item macro 'grad': '@grad' body may not call
another task or method (v1: '+ - * / <scalar>', indexing, literals,
'relu()', 'sum()', 'matmul()', 'matmul_accel()', 'exp()', 'log()',
'sigmoid()', 'tanh()' and 'transpose()' only)` — measured via
`tools/teeth_run.sh` against section 1.4's own `logistic_loss` body (the
`zero`-workaround spelling D-CT11 describes, isolating this gap from that
one).

## 16. A literal combined with a scalar body-local — `@grad` admits `m = 0.0 - s` *(SHIPPED — gitea #186)*

### The finding, in one sentence

Section 1.4's own `logistic_loss`/`mlp_loss` bodies write `m = 0.0 - s`
(negating the summed loss) — a bare float LITERAL combined with the plain
SCALAR body-local `s` (`tot.sum()`'s own result), neither operand a
tracked Tensor — and that exact line was refused independently of #185's
own `n` gap (section 15): `_ag_classify_rhs`'s Binary arm admitted
"literal `OP` tensor" (a broadcast) and "Ident `OP` Ident" (ordinary
scalar arithmetic, when neither operand is a Tensor) but had no arm for
"literal `OP` scalar Ident" at all, so `examples/classifier_train.velo`
kept a `zero: float = 0.0` workaround local (`m = zero - s`, both operands
Idents) purely to dodge this one shape — D-CT11, found and named while
closing #185, out of that issue's own scope.

### DEC-TM-18 — a scalar body-local combines with a literal exactly like it combines with another scalar Ident, sharing the same adjoint code

> **A scalar body-local (a name classified as a tracked SCALAR — the
> result of `sum()`, a scalar arithmetic op — or as a literal/constant)
> combines with a bare LITERAL, in either order, for `+ - * /`, admitted
> as the SAME `_AgInstr` op ("add"/"sub"/"mul"/"div", `is_tensor` false)
> the pre-existing "two bare Idents" scalar arm already produces — not a
> new op, and not a second classification arm beyond the one literal-side
> check the tensor<->scalar broadcast forms already had to make. The
> literal operand's own NAME is the empty string, the convention every
> accumulator here already treats as "no adjoint, no-op"
> (`_ag_find_adjoint(cl, instrs, "")` matches no tracked parameter and no
> instruction, since neither is ever named `""`, and `_ag_classify_rhs`'s
> literal arm admits at most ONE literal operand per instruction, so
> `a_name`/`b_name` are never both `""` for one instruction). `add`/`sub`
> need no further change: their own contribution is `dy` alone, scaled by
> nothing, so accumulating into a `""` destination already no-ops
> correctly. `mul`/`div` DO need one: their contribution reads the OTHER
> operand's own VALUE (`dt += dy * s`, `da += dy / b`), which the
> pre-#186 code built as a bare `Ident(ins.b_name)`/`Ident(ins.a_name)` —
> invalid for a literal operand with no name. `_ag_operand_val(op_name,
> scalar_expr)` closes that: `Ident(op_name)` when the operand has a real
> name, else `scalar_expr` — the literal's own expression, stashed in the
> `_AgInstr.scalar_expr` field the tensor<->scalar broadcast ops already
> use for exactly this purpose, generalized to the scalar-scalar case.**

Why this shares code rather than adding a parallel mechanism: the
tensor<->scalar broadcast ops (`add_ts`/`sub_ts`/`sub_st`/`mul_ts`/
`div_ts`/`div_st`, section 11) already solved "the scalar side might be a
literal or a name" for a TENSOR operand paired with a scalar, by carrying
the scalar's own expression in `scalar_expr` rather than assuming it is
always a name. The scalar-scalar case is the identical problem one level
down — the whole difference is that the DESTINATION whose adjoint is being
looked up (`_ag_find_adjoint`) might also be the literal side now, which
`_ag_emit_bcast_accum`'s own empty-name handling already covers for free
(no change needed there at all). `_ag_operand_val` is the one new function
this section adds, and it is a two-line dispatch on the SAME emptiness
convention, not a new representation.

The divisor adjoint deserves its own note, since it is the one place the
two operand orders are not symmetric: `s / <literal>` uses the DIVIDEND's
formula (`da = dy / b`, no dependence on `a`'s own value), so the
LITERAL's value (via `_ag_operand_val`) is the only thing that changes;
`<literal> / s` uses the DIVISOR's formula (`db -= dy * y / b`, reusing
the division's own output `y` from the tape, exactly `_ag_emit_div`'s
pre-existing sign-flipped term) — the accumulation destination is `s`'s
own adjoint either way, and `_ag_emit_bcast_accum`'s `sub` flag already
carries the sign. Neither formula changes shape; only which operand
supplies a name versus an expression does.

### What this closed, and what it did not

`examples/classifier_train.velo`'s D-CT11 CLOSES: `logistic_loss`/
`mlp_loss` are re-cut onto section 1.4's own `m = 0.0 - s`, the `zero:
float = 0.0` local is gone, and the exact transcript
(`lang_example_classifier_train`) is unchanged byte for byte — the
arithmetic `m` participates in is identical either way, only whether the
literal `0.0` is spelled through a named local or written inline moved.
D-CT7/D-CT8/D-CT9/D-CT10/D-CT11 are now ALL closed (gitea #173, #174,
#185, #186), so what remains between the file and section 1.4's own
listing is ONLY the six ordinary naming/API-surface deltas (D-CT1..D-CT6)
— no other gap.

A companion review finding on #185, in the same file, closes alongside
this one though it is a different mechanism: `_ag_const_len_arg_ok`'s
`Index` arm admitted `len(<base>[0])` for ANY known tensor base, but for a
RANK-1 base `x[0]` is a single element (a scalar), not the row view
`_ag_extent_expr` itself only ever emits for axis 1 of a rank-2 tensor —
before this fix the mistake was still caught, but only downstream by the
generic checker's own `len() cannot take float` message, never by this
module's own catch-all. `_ag_const_len_arg_ok` now requires the base be
rank 2 before admitting the index-0 read, refusing it by name like every
other shape the function tells apart.

### Pins

`tests/lang_cases/meta.velo` + `test_meta_grad_refusals`
(`tests/unit/test_lang_meta.c`): `grad_const_call_len_rank1_row` — the
companion review finding's own refusal, `len(x[0])` over a rank-1 `x`,
falling to the same shared catch-all `grad_body_call` pins.

`tests/lang_cases/codegen/`, each an absolute (`assert_case_vm_int`)
plus cross-backend (`assert_codegen_loaded_pure`) pin:
`classifier_logistic_literal_scalar_cross_oracle` and
`classifier_mlp_literal_scalar_cross_oracle` — section 1.4's own bodies,
FULLY verbatim (`m = 0.0 - s`, no `zero` local), cross-checked bit-for-bit
within the same case against the `zero`-local spelling every earlier pin
used; `grad_literal_scalar_add_sub_exact` — all four literal/Ident orders
of `+`/`-` in one body, hand-exact; `grad_literal_scalar_mul_exact` — both
orders of `*`; `grad_literal_scalar_div_exact` — the two DIFFERENT-shaped
orders of `/` (dividend vs divisor adjoint), power-of-two fractions kept
exact; `grad_literal_scalar_const_call_exact` — a literal combined with a
#185 constant call (`2.0 * float(len(x))`) sharing a reverse sweep with a
genuinely tracked scalar, proving the constant side contributes no
gradient and the tracked side's is unaffected; `grad_literal_scalar_
int_widen_exact` — an `Int` literal against a `float` scalar, mirroring
(not re-deciding) the checker's own int-to-float widening rule.

### Teeth

Reverting `_ag_classify_rhs`'s two new literal-combined-with-scalar
branches (the admission this section documents) makes every case above
that writes a bare literal against a scalar body-local fail to classify,
reproducing the pre-#186 message verbatim: `error: item macro 'grad': a
'@grad' body's local '<name>' must be initialized from a single named
operation` — measured via `tools/teeth_run.sh` against section 1.4's own
`logistic_loss` body (`m = 0.0 - s`) and against
`grad_literal_scalar_add_sub_exact`'s own `m1 = 0.0 - s`.

Reverting `_ag_const_len_arg_ok`'s rank-2 requirement (restoring `return
lk2.is_tensor` alone) makes `grad_const_call_len_rank1_row` stop refusing
by the pin's own message — measured in an isolated scratch copy (the
classify-arm fix left in place, only the rank check neutered, since both
live in the same source file and `tools/teeth_run.sh` reverts a whole
file to HEAD): the case now falls through to a DIFFERENT, later refusal
(`a '@grad' body's local 'b' must be initialized from a single named
operation`) rather than the pin's own needle, which is exactly the
"downstream, generic message" failure mode this fix closes.

### Parity and ASan

`tools/parity.sh`/`tools/parity-asan.sh` clean over section 1.4's
`logistic_loss`/`mlp_loss` verbatim, the full `+ - * /` literal/scalar
sweep (`0.0 - s`, `s - 1.0`, `2.0 * s`, `s * 2.0`, `s / 4.0`, `1.0 / s`,
`s + 0.5`, a #185-constant-combined case, an `Int`-widening case), and
`examples/classifier_train.velo` itself on both the logistic and `--hidden`
MLP paths. The exact-transcript system row
(`lang_example_classifier_train`) is unchanged.

---

## 17. `@tensor_opt` — CSE over a task body *(gitea #204)*

Gitea #204 names the #50/#49 post-epic residue this document's own T7
section already recorded (above, "Graph CSE / DCE / rematerialization"):
a tensor subexpression computed twice in one task is computed twice. The
user ruling on the issue (2026-09-26) is the same move TM-S7's `@grad`
already made for autograd: implement it as a velo `@macro` over the
curated `ast` sum, a compile-time transform written in velo, not a C
emitter pass.

**The shipped scope is narrower than the issue first asked for.** The
issue's own text named three passes (CSE, DCE, constant folding) and a
syntactic type-inference environment to admit tensor method calls as CSE
candidates. All four were built; four independent `velo-reviewer` rounds
against the built design found 9, 9, 3 and 1 soundness findings
respectively (§17.3 records all 21, with the repro and the fix for each).
After the fourth round, the user ruled: **stop patching, scope down to a
version that is sound BY CONSTRUCTION.** `@tensor_opt` now performs ONLY
common-subexpression elimination, over a closed restriction chosen so the
soundness argument is a few sentences rather than a four-round chase.
Constant folding, dead-code elimination and the type-inference environment
were REMOVED (not disabled) from the shipped module; §17.6 names them as
follow-ups, to be attempted again — if at all — as their own, separately
reviewed slices.

### 17.0 The shape: ONE task-decorator item macro, ONE pass

`@tensor_opt` is a TM-S3 task-decorating item macro (`stdlib/
tensoropt.velo`), reflecting the decorated `TaskDecl` and returning a
`List[TaskDecl]` sibling, exactly the `@grad` shape.

- **DEC-TM-19 — a SIBLING (`<name>_opt`), never an in-place rewrite.**
  `ast.velo`'s own `TaskDecl` doc states the TM-S3 contract plainly: a
  task-decorating item macro's output is "APPENDED as a new top-level
  sibling task instead (never replacing the decorated task)". There is no
  escape hatch for this macro to ask for — the decorated task is always
  left completely untouched. This turns out to be exactly the right shape
  for the correctness requirement below ("macro vs no-macro" needs BOTH
  versions callable at once, which an in-place rewrite could never give),
  so the constraint and the need for it align rather than fight.
- **DEC-TM-20 — ONE macro, ONE pass, after the scope-down.** The original
  design ran three internal passes (fold, then CSE, then DCE) behind one
  decorator; the scope-down removed two of the three, so the "one surface,
  several internal passes" question the issue originally posed no longer
  has more than one live answer. The macro's own entry point
  (`tensor_opt` in `stdlib/tensoropt.velo`) is now a single straight-line
  gate-then-rewrite: check the body is entirely straight-line
  (§17.1, point 3), compute the safe-leaf set, compute the CSE plan,
  apply it.

### 17.1 Soundness — the final, scoped-down design, by construction

Every decision here is syntactic (pre-Pass-1, no resolved type, the same
posture `@grad`/`@elementwise` already run in). The argument is short on
purpose — this is the thing the scope-down bought, in exchange for giving
up DCE, folding, and any CSE candidacy that needs to know a value's type
beyond "is it a safe leaf":

1. **A safe leaf is a task parameter or a top-level `Let`, with an
   EXPLICIT `Tensor[...]`/`int`/`float`/`bool`/`str` type annotation,
   that is never the target of an `Assign` anywhere in the task and, for
   a `Let`, bound exactly once — AND whose name does not collide with a
   parameter of the task or with the task's own declaration name
   (`_topt_let_shadows_outer_name`, gitea #204 review finding D3, post-
   ship hardening; §17.2 below).** No type is ever INFERRED — an
   unannotated name is simply never a safe leaf, regardless of what it is
   initialised from. This is what makes "identical expression, identical
   value" a question the macro can answer without a type checker: a safe
   leaf's VALUE cannot change between the two occurrences of an
   expression that reads it (it is never reassigned, and it is read, not
   aliased-and-mutated, since it is never the subject of an `Assign`).
   Without the name-collision clause, a `Let` that SHADOWS a parameter
   (or the task's own name) looked identical to an ordinary fresh local
   — a read of the shadowed name before the `Let` (the OUTER binding)
   and a read after (the NEW local) were both folded into ONE safe leaf,
   so `task f(a: int) -> int: x: int = a + 1; a: int = 10; y: int = a +
   1; return x*100 + y` would merge `y` with `x`, giving 202 instead of
   211. The decline fires UNCONDITIONALLY on the name collision alone,
   never on whether a read actually precedes the shadowing `Let` — the
   macro has no local way to tell the safe sub-case (no such read) apart
   from the unsafe one, and this is a case where "the macro may only do
   LESS" (the user's ruling on this finding) is cheaper than teaching it
   to tell them apart. This check (`_topt_let_shadows_outer_name`) can
   only ENUMERATE two outer-name spellings — a PARAMETER and the task's
   OWN name — since a task-decorating item macro sees only `td:
   TaskDecl`, with zero visibility into the surrounding module. **A
   second check, `_topt_read_before_let`, closes the general case —
   including a `Let` shadowing an unrelated module-level `const` —
   WITHOUT needing that visibility at all (§17.7's round 2): it declines
   the whole task whenever a top-level `Let`'s name is READ by any
   EARLIER statement**, deep through the same `_topt_collect_idents`
   walker hygiene already uses (so a read nested inside a `Binary`,
   `Call` argument, etc. counts too). This needs no enumeration of what
   the pre-`Let` read denotes — a parameter, a module `const`, or
   anything else — because the hazard is already fully determined by
   the SPELLING alone: a read before a `Let` and a read after it can
   never be proven to read the same value, regardless of what sits
   outside the task. Both checks are kept: `_topt_let_shadows_outer_name`
   is UNCONDITIONAL for the two spellings it can name (catching the
   "shadowed, but never actually read before" sub-case too, which
   `_topt_read_before_let` cannot see, since there is no read for it to
   find); `_topt_read_before_let` is the GENERAL form, with no
   enumeration limit, but only fires when a read demonstrably precedes
   the shadow — including inside the shadowing Let's OWN initializer
   (`g: int = g + a`, a gap the focused review found and closed). The
   predicate's wiring is deliberately UNPINNED until gitea #355 lands
   (no compiling program can reach a TRUE answer before it); #355's
   acceptance criteria carry the end-to-end pins.
2. **The only operators CSE ever merges are `Binary` `+`/`-`/`*` and
   `Unary` `-`, over safe leaves and literals only — no method call, no
   free-function call, no `Index`/`MultiIndex`/`Attr` read, no container,
   no `!`.** This is the one class of operator no velo `struct` can ever
   override (there is no `__add__`/`__sub__`/`__mul__`/`__neg__` to
   reach) PROVIDED both operands are already known to be `Tensor` or a
   primitive scalar — which point 1 guarantees for every leaf, and
   structural induction extends to any `+`/`-`/`*`/unary-`-` expression
   built only from leaves and literals. Two occurrences of the identical
   such expression therefore compute the identical value (or fault
   identically — a shape mismatch is a deterministic function of the
   operands' own shapes, and the first occurrence already runs, in
   program order, strictly before the second ever would, so if it faults
   the unmerged program never reaches the second site either).
3. **The task's own top-level body must be ENTIRELY straight-line — no
   `If`/`While`/`For`/`Block`/`Opaque` ANYWHERE — or the macro leaves the
   whole body untouched.** `_topt_body_is_straight_line` checks this
   before anything else runs, over the WHOLE top-level list, not merely
   the statements between two candidate occurrences. This is deliberately
   coarser than the predecessor design's per-construct `Opaque` gate
   (§17.3's N6/N7/N9/DEC-TM-36/37 record why that finer gate kept finding
   new blind spots): a construct this module does not understand, however
   small, now costs the ENTIRE task's CSE eligibility, never a partial
   analysis of it. "ANYWHERE" means inside an admitted statement's own
   EXPRESSION too, not merely at the statement's top level (gitea #204
   review finding D2, post-ship hardening): `_topt_stmt_has_opaque`/
   `_topt_expr_has_opaque` now walk every expression of every admitted
   `Let`/`Assign`/`ExprStmt`/`Return`/`Fail` looking for a nested
   `Opaque` node (a ternary, a comprehension, a lambda — anything
   outside the curated `ast.Expr` surface). Before this, a ternary
   buried in a `Let`'s own initializer sailed straight through the
   per-STATEMENT check, which ALSO meant `_topt_collect_idents` (used
   only for hygiene's "every name taken" set) never saw a name read only
   from inside it — fixing the gate closes both: a task containing such
   a construct never reaches hygiene or CSE at all.
4. **The mutable-aliasing gate spans from a candidate's FIRST occurrence
   to the END of the block, not merely between two occurrences.** A
   tensor is a reference type; merging two occurrences of an allocating
   expression makes the two result names alias ONE object, which is wrong
   if anything from that point on could mutate the shared result in
   place. `_topt_stmt_is_risky` flags an in-place write to anything (not
   a bare-identifier `Assign` target) or a statement containing any call,
   and a merge is only performed when nothing risky exists from the
   FIRST occurrence's own statement to the end of the block (§17.3's B5
   finding is why "between the two occurrences" was wrong the first
   time; re-derived identically here, since the restriction is unrelated
   to which passes besides CSE exist). Because a call is unconditionally
   risky under point 2's whitelist, and because the risky-suffix scan
   reads every statement (not only the candidate pair), a downstream
   statement that merely READS a non-safe-leaf value (an unannotated
   local, say) also counts as risky — `_topt_stmt_is_risky`'s "not
   whitelist-pure" test is the same test point 2 uses for admission, so
   anything point 2 cannot prove safe to MERGE, this gate also cannot
   prove safe to have AROUND a merge. The cost is purely in missed
   optimizations (`tests/lang_cases/codegen/`'s own
   `tensor_opt_untyped_result_declines_whole_exact` pins exactly this:
   an otherwise-mergeable pair is declined because the final `return`
   reads two unannotated names), never in soundness.
5. **Hygiene is this module's OWN job, not the compiler's.** The
   compiler's `___X___<id>` renaming protects a TEMPLATE macro's binders
   spliced INLINE at an invocation site (`@elementwise`'s own precedent);
   a task-decorating item macro's sibling is a brand-new top-level
   declaration, so a hoisted temp's name is chosen to avoid every name
   the task's own source binds or reads (`_topt_taken_names`, deep),
   falling back to the next candidate name on a collision (§17.3's B7).

**DEC-TM-45 carries forward unchanged: CSE's equivalence contract is about
deterministic, value-level faults, never about environment-dependent
resource exhaustion.** Merging two identical allocating expressions
removes one of two allocation attempts, so a program that would have run
out of memory on the SECOND allocation, under a tight cap, now succeeds
with only one. Every optimizing compiler that has ever existed has this
property (CSE, dead-store elimination, register allocation, even C++'s
allocation elision) and none of them treat it as a soundness bug, because
"identical peak memory" was never part of what "optimization" promises.
`@tensor_opt` does not promise it either; see §17.3's own DEC-TM-45 entry
for the full argument, unchanged by the scope-down.

**"Identical faults" means identical fault TEXT, never identical fault
POSITION (gitea #358, filed from the post-ship soundness review).** Every
statement in the `_opt` sibling is MACRO-GENERATED, and `reify` drops
positions for macro-generated code — so a fault raised from inside the
sibling is reported against the `_opt` task's own declaration line,
never against the line the corresponding statement occupies in the
undecorated original (which does carry its own real source position).
This is unrelated to CSE's own soundness — `<name>` and `<name>_opt`
already compute the identical value or the identical fault message; only
WHERE the compiler points for the latter differs — and is general to
every task-decorating item macro's sibling, not specific to this one;
#358 tracks it as its own follow-up.

### 17.2 A pre-existing macro-system gap (gitea #355) — FIXED, general to ANY read before a shadowing `Let`

While building the negative CSE pins, reassigning a task PARAMETER by
name (`a = b`, where `a` is a plain, non-tensor-element parameter) inside
a task-decorator item macro's sibling broke reification with `error:
unbound name 'a'` — reproduced with a trivial, zero-transform echo macro
(`sib = TaskDecl(td.name + "_opt", td.params, td.has_ret, td.ret_type,
td.body, ...)`, nothing of `@tensor_opt`'s own logic involved), and NOT
reproduced when the identical reassignment targets an ordinary LOCAL
(`Let`-introduced) name instead of a parameter, and (per §17.3's third
review round) confirmed general over `int` parameters too, not only
Tensor ones.

**The post-ship soundness review (gitea #355) found the gap is wider
than "reassigning a parameter": it is ANY read of a name before a `Let`
that SHADOWS it, over PARAMETERS and module-level `const`s alike** — not
only the `a = b` reassignment shape above, but equally `x: int = a + 1`
followed later by a shadowing `a: int = 10` (a brand-new `Let` of the
SAME name, never a plain `Assign`), and the identical shape reproduces
for a module-level `const` read before a same-named `Let` shadows it,
too. **This is exactly what MASKED gitea #204 review finding D3** (§17.1
point 1's own name-collision clause): the probe that demonstrates D3's
wrong answer (`task f(a: int) -> int: x: int = a + 1; a: int = 10; y:
int = a + 1; return x*100 + y`, which would wrongly merge `y` with `x`)
reads `a` BEFORE the shadowing `Let`, so it hit this #355 reification
error and never reached codegen at all — D3's own fix therefore had to
be written and pinned WITHOUT ever observing the wrong answer compile,
using a sibling probe shape with no read before the shadow (which #355
did not block at the time) to prove the decline is real. This was a gap
in the general task-item-macro reification/free-reference path,
unrelated to CSE and out of #204's own scope to fix — but it is now
FIXED, as its own slice, in `typecheck_macro.c`.

**The mechanism (gitea #355, fixed):** not in the free-reference checker
itself (`macro_check_free_refs_decl`), which is scoped to visibility and
never consulted a name's BINDING at all — the actual defect was in the
HYGIENE-RENAME machinery an item macro's reified sibling shares with
S2/S3's template-splice tier (`macro_collect_binders`/`macro_rename_
occurrences`). That machinery treats an `Assign` target and a `Let`'s own
bound name as fresh "binders" to protect against capturing, or being
captured by, a splice site's existing locals — correct for S2/S3, where
every binder genuinely IS fresh, but wrong for an item macro's sibling,
which is not a template with holes: it is the decorated declaration's
OWN body, reflected then reified verbatim. A `Let`/`Assign` naming a
PARAMETER or a module-level `const` is a binder by SHAPE while also
being a read of something the clone did not introduce — renaming only
the binder occurrence (a `Param` node is already excluded from the
renamer, by design) left the two inconsistent: the param/const kept its
real spelling while every OTHER occurrence of it, including a read that
meant the OUTER binding, was renamed out from under it, so the clone no
longer referenced anything bound at all ("unbound name", scrubbed back
to the plain spelling by `scrub_macro_joint` before it ever reaches a
diagnostic). **The fix** (`macro_item_binder_is_outer_name`, called from
both `macro_item_expand_template` and `macro_item_expand_procedural`
before each rename): a binder that ALSO denotes a parameter of the
clone itself, or a top-level declaration VISIBLE from the module the
clone will run in (the same `mod_id` the free-reference check right
after uses — **review-caught: an earlier cut exempted a match
regardless of visibility**, reasoning the free-reference check would
"settle it either way"; it does not — an INVISIBLE match left
unrenamed is a bare local the free-reference check then resolves to
that unrelated declaration anyway, reporting a confusing "not visible"
error for a program that compiled fine before this slice. Requiring
visibility renames an invisible match like any other ordinary local,
since it never denoted anything reachable), is left completely
unrenamed, rather than renaming only the binder occurrence or renaming
every occurrence uniformly (which would instead silently fold the
pre-shadow read into the new local's value — the exact wrong-answer
shape D3 itself describes). `@tensor_opt`'s own pins
no longer need to sidestep the gap: `tests/lang_cases/codegen/`'s
`tensor_opt_const_shadow_read_before_let_declines_whole_task_exact` and
`tensor_opt_self_init_shadow_declines_whole_task_exact` are the end-to-
end pins the acceptance criteria asked for (equivalence plus an
absolute count proving the two reads survive unmerged), and `tests/
lang_cases/meta.velo`'s `macro_355_*` cases plus their native-backend
twins in `codegen.velo` (`macro_355_echo_*`) pin the bug itself with a
zero-transform echo macro, independent of any `@tensor_opt` logic.

### 17.3 Lessons from four review rounds — the pre-scope-down design (fold + CSE + DCE + type-env)

**This section is a historical record, kept so a future attempt at the
removed passes starts from what four independent reviews already found,
rather than re-discovering it.** Every finding below was found against
the ORIGINAL design (three passes, plus `_ToptTypeEnv`, a syntactic
kind-inference environment that let a CSE/DCE candidate's purity depend
on an inferred TENSOR/PRIMITIVE_SCALAR/UNKNOWN kind rather than only on
whether a name is a §17.1-style safe leaf). After the fourth round, the
user ruled to scope down rather than fix a fifth round's findings
(§17.6). Findings that are about CSE's own aliasing/hygiene/scope
restrictions (B1, B4, B5, B7, the `Opaque`-conservative-default
principle, R3) carried forward into the final design, in the simplified
form §17.1 states; findings that are specifically about the TYPE-
INFERENCE ENVIRONMENT (B6, N2, N3, R1, R2, R4-1) or about FOLD/DCE's own
validation (B2/B3's DCE half, B8, S1, N1, N4-N9, the DCE should-fixes) no
longer apply to anything in the shipped module, because the mechanism
they were findings AGAINST no longer exists — they are preserved here as
the argument for why a future rebuild of those passes should not
attempt the same type-environment shape without a fundamentally
different soundness strategy.

`tests/lang_cases/codegen/` — nineteen cases total (ALL REMOVED in
the scope-down; see §17.4 for the much smaller surviving pin set), each
`main() -> int` calling BOTH the decorated task and its `_opt` sibling
with the same concrete data and returning 2 on any disagreement, 1
otherwise; each registered on BOTH backends.

#### First round — nine findings, each fixed

Per CLAUDE.md's review policy, an independent `velo-reviewer` pass was run
against the first complete version of this module with an explicit
mandate to try to break soundness by running adversarial programs through
`@tensor_opt` and comparing `<name>` against `<name>_opt`. It found NINE
concrete ways the module changed a program's behaviour.

- **DEC-TM-25 — B1 (CSE): a statement that reassigns its own target
  through its own expression must never be cached.** `x = x * 2` followed
  by `z = x * 2` reproduced 12 vs 6: the FIRST statement's own candidate
  was registered before anything checked whether ITS OWN target name
  appeared among its own leaves, so the second statement matched against
  a cached value computed from a DIFFERENT `x` than the one the text
  "`x * 2`" denotes at the second site. Fix (carried forward): never
  register a candidate whose binding name is among its own expression's
  leaves — in the final design this is subsumed by §17.1 point 1 (a
  reassigned name is never a safe leaf at all, so an expression reading
  it is never pure, so it is never a candidate).
- **DEC-TM-26 — B2/B3: an uncurated (`Opaque`) shape must be the
  CONSERVATIVE default, not the permissive one, in every direction this
  module queries one.** Three functions had an `Opaque` catch-all that
  answered the UNSAFE way: `_topt_stmt_is_risky` said an opaque statement
  (a `match`, say) is never risky, so an in-place write buried inside one
  slipped past the CSE aliasing gate (reproduced: 10 vs 2); the DCE
  liveness scan said an opaque statement or expression reads nothing, so
  it dropped a binding genuinely read only from inside one (reproduced:
  5 vs 1, twice, for a `match` arm and a ternary). Carried forward as the
  STRONGER form §17.1 point 3 takes: rather than teach every function an
  `Opaque`-conservative default, the final design refuses the WHOLE body
  the moment any `Opaque` (or any control-flow node) appears anywhere,
  closing this entire class structurally.
- **DEC-TM-27 — B4: a struct FIELD write is exactly as risky as an element
  write.** `_topt_stmt_is_risky`'s `Assign` arm had an `Index`/`MultiIndex`
  arm but fell through to "check the VALUE only" for an `Attr` target —
  `s.f = 10.0` between two `s.f + 1.0` occurrences reproduced 211 vs 202.
  Fix (carried forward): an `Attr` assign target is risky by the identical
  reasoning an element write is — moot in the final design besides, since
  point 2's whitelist never admits an `Attr` READ as a candidate leaf
  either.
- **DEC-TM-28 — B5: the aliasing gate must span to the END of the block,
  not merely between the two occurrences being matched.** Two tensor
  temps merged into one shared object stay aliased for the REST of the
  block; a mutation AFTER the second occurrence corrupts both result
  names exactly as one between them would (reproduced: a write to `x`
  after both `x`/`y` occurrences of `a * b` changed `y.sum()` from 10 to
  100). Fix (carried forward verbatim as §17.1 point 4): a backward
  `risky_suffix` array, computed once over the whole block, and a
  non-literal-only candidate may merge only when nothing is risky from
  its first occurrence's index onward.
- **DEC-TM-29 — B6: purity needs a TYPE, not merely a method/function NAME
  or operator shape.** NOT CARRIED FORWARD — this is the finding the
  type-inference environment (`_ToptTypeEnv`) was built to fix, and it is
  exactly the mechanism §17.6's follow-up #3 would need to rebuild from
  scratch with a different strategy. Original finding, for the record: a
  user struct's own method named `sum` (one tick instead of two), a user
  top-level task named `matmul` (one side effect instead of two), and a
  user struct's own overloaded `__add__`/`__eq__`/`__getitem__` (merged or
  duplicated like a side-effect-free primitive) were all admitted by a
  purity check that only looked at NAMES and operator SHAPES, never at
  types. The final design's point 2 avoids the whole class a different
  way: it does not infer a type at all, it REQUIRES one explicitly
  (point 1), so "what if the inferred type is wrong" cannot arise because
  nothing is ever inferred.
- **DEC-TM-30 — B7: hygiene is this module's OWN job for a task-sibling
  macro, not the compiler's `___X___<id>` joint.** A bare
  `f"topt_cse_{counter}"` clobbered a real user local of the identical
  name (reproduced: 112 vs 18). Fix (carried forward verbatim as §17.1
  point 5): `_topt_taken_names` collects every name the task's own source
  binds or reads, and the minting loop skips any already-taken candidate
  name.
- **DEC-TM-31 — B8/S1: a fold's OUTPUT must be validated, not merely its
  shape pattern-matched, before it is spliced.** NOT CARRIED FORWARD —
  both findings are specific to constant folding, which no longer exists
  in the shipped module. Original findings, for the record: a naive
  two-step float parse disagreed with the lexer's own value by one ULP on
  an extreme literal (B8); folding exactly `2^63` wrapped to `INT64_MIN`
  under `-fwrapv`, and negating `INT64_MIN` wraps back to itself, so the
  "write the positive magnitude, negate it" strategy produced a
  malformed, unparseable literal (S1). Both are exactly the kind of
  output-validation hazard §17.6's follow-up #1 would need to re-solve.

#### Second round — nine MORE findings

A second `velo-reviewer` pass ran against the first round's fixes (a
fresh instance, no memory of the first pass) with the same mandate. It
found NINE MORE breaks — proof that "found nine, fixed nine" is not the
same claim as "found all of them." Named N1..N9.

- **DEC-TM-32 — N1: folding a negative-zero operand via `0.0 - magnitude`
  loses the sign bit.** NOT CARRIED FORWARD (constant folding only).
  `-0.0 * 1.0` printed `0` where the unfolded multiply prints `-0`; IEEE
  754 defines `0.0 - 0.0` as `+0.0` unconditionally, so subtracting a
  magnitude from `0.0` to "recognise" an already-negated operand silently
  flipped its sign back to positive.
- **DEC-TM-33 — N2: the type environment's `Binary` arm propagated TENSOR
  from ONE operand with no check on the other.** NOT CARRIED FORWARD
  (type-environment only). `s + t` (a struct `s` with an overloaded `+`
  taking a `Tensor`) reproduced one `.sum()` surviving instead of two,
  because `x`'s inferred kind came back TENSOR from `t` alone even though
  `s` — and so `x`, the `__add__` result — is not Tensor-typed.
- **DEC-TM-34 — N3: "first binding wins" kept a STALE kind across a
  conflicting REBINDING.** NOT CARRIED FORWARD (type-environment only).
  `u: Tensor[...] = t` followed later by the legal rebind `u: Box =
  Box(...)` reproduced one `.sum()` surviving instead of two, because
  `u`'s first-seen TENSOR kind outlived the rebind.
- **DEC-TM-35 — N4/N5: `defer` runs at TASK EXIT, which neither the DCE
  liveness scan nor the CSE aliasing gate accounted for.** PARTIALLY
  CARRIED FORWARD. `defer` reflects as `Opaque`; N4 (DCE dropped a
  binding a lexically-earlier defer still read at exit) is moot with DCE
  removed. N5 (a defer's in-place mutation, lexically before a CSE pair,
  still ran after the merge and corrupted it) is closed structurally in
  the final design: `defer` is `Opaque`, and point 3 refuses the WHOLE
  body the instant any `Opaque` node appears anywhere, so a task using
  `defer` never reaches the CSE rewrite at all.
- **DEC-TM-36 — N6/N7: a name visible only inside an `Opaque` construct is
  invisible to this module's OWN bookkeeping.** CARRIED FORWARD, closed
  the same structural way as N5: a hoisted CSE temp or a literal merge
  interfering with a value reachable only through a `match` arm or a
  ternary cannot happen when any `Opaque` node anywhere disables CSE for
  the whole task.
- **DEC-TM-37 — the original fix for DEC-TM-35/36: a GLOBAL
  `_topt_block_has_opaque` gate.** SUPERSEDED, not carried forward as a
  separate mechanism — the final design's point 3
  (`_topt_body_is_straight_line`) is this same idea taken further: instead
  of a special-cased "does the body contain `Opaque` anywhere" scan ADDED
  ON TOP of per-construct handling, the final design's gate is the FIRST
  thing it checks, and `Opaque` is simply one more non-whitelisted
  `Stmt` shape alongside `If`/`While`/`For`/`Block`, not a special case.
- **DEC-TM-38 — N6/N8: a LITERAL must never be a CSE candidate at all.**
  CARRIED FORWARD UNCHANGED. Merging two structurally-identical `None`
  literals bound to DIFFERENT struct types produced one untyped shared
  temp that failed native lowering outright. The final design's
  `_topt_has_any_ident` requirement (a candidate must contain at least one
  `Ident` somewhere) is the direct descendant: a literal-only expression
  is never registered as a candidate, for the identical reason (and
  because merging a literal was never a real optimization to begin with
  — a literal costs nothing to "recompute").
- **DEC-TM-39 — N9: `.reshape[n]()`'s bracket argument was never purity-
  checked, only its receiver.** NOT CARRIED FORWARD (method-call purity,
  part of the whitelist the final design removed entirely — point 2 never
  admits ANY method call, so there is no receiver/bracket-argument
  distinction left to get wrong).

#### Third round — three more findings, plus two should-fixes

A third `velo-reviewer` pass ran against the second round's fixes. It
found three MORE soundness breaks (R1..R3) and two should-fix items, and
confirmed the same pre-existing macro-system gap (§17.2) reproduces over
`int` parameters too.

- **DEC-TM-40 — R1: there is no BUILT-IN free `matmul` at all, so
  admitting one by argument type was always wrong.** NOT CARRIED FORWARD
  (method/function-call purity, removed with the whitelist). The original
  purity check admitted `matmul(a, b)` whenever both arguments were
  syntactically known-TENSOR, but this language has no free `matmul` of
  its own — every such call is a user task, whatever its parameters are
  typed as (reproduced: a user `matmul` task with a `print` merged from
  two calls to one).
- **DEC-TM-41 — R2: "first binding wins" cannot see a REDECLARATION
  inside a branch.** NOT CARRIED FORWARD (type-environment only). `u = t`
  (TENSOR) followed by `if c: u: Box = Box(..) else: u: Box = Box(..)`
  reproduced one `.sum()` surviving instead of two, because the
  type-environment's top-level-only walk could not see the branch's own
  rebinding.
- **DEC-TM-42 — R3: iterating a value calls `__iter__`, a different
  operation from reading the iterable expression itself.** CARRIED
  FORWARD STRUCTURALLY. A struct `Bag` holding a tensor, whose `__iter__`
  mutates it, disagreed (5 vs 0) around a `for x in bag:` loop because
  reading `bag`'s own name is pure even though iterating it is not. The
  final design does not need a special case for this: `For` is not in
  point 3's straight-line whitelist, so any task containing one never
  reaches the CSE rewrite at all — strictly stronger than the original
  per-statement `__iter__`-aware risk check.
- **DEC-TM-43 — two should-fixes.** (1) Two of the second round's own
  pins tried to observe a `defer`'s effect through the decorated task's
  own RETURN value, but `defer` runs strictly after the return value is
  already chosen, so the pins could not actually fail against the
  pre-fix module — moot with `defer` excluded structurally. (2) The
  sibling builder did not carry `td.is_generator` forward, so a
  generator's `_opt` sibling reified as an ordinary task and was refused
  by the checker outright — CARRIED FORWARD: the final design's own
  `tensor_opt` still passes `td.is_generator` through unconditionally,
  for every task, optimized or left untouched. (3) `_topt_dce_safe`
  accepted the zero-constructor as safe to drop despite it being able to
  fail the ALLOCATION itself for a large enough shape — moot with DCE
  removed.
- **DEC-TM-44 (fourth round) — the R2 fix's first attempt had the pass in
  the WRONG ORDER.** NOT CARRIED FORWARD (type-environment only, and the
  fourth round's own correction to a mechanism the scope-down then
  removed entirely). Recorded for the record: running a downgrade pass
  AFTER the type-environment's top-level walk left every name DERIVED
  from a nested-reassigned one wrong, propagating a stale kind one hop
  further than the original R2 repro reached; the fix was to pre-bind the
  affected names to UNKNOWN before the walk starts. The general lesson —
  a conservative downgrade must happen BEFORE the pass that would
  otherwise read the stale, pre-downgrade state, not after — has no
  surviving mechanism to apply it to in the final design, since nothing
  in §17.1 infers or caches a derived kind at all.
- **DEC-TM-45 (fourth round) — a RULING, not a fix.** CARRIED FORWARD
  VERBATIM; restated in full in §17.1, since it is the one fourth-round
  finding that is a property of CSE itself (merging allocating
  expressions removes one of two allocation attempts) rather than of a
  removed pass or mechanism.

### 17.4 Pins (final, scoped-down design)

`tests/lang_cases/codegen/` — seven cases, all CSE-only, replacing the
nineteen the pre-scope-down design had (§17.3's own case names no longer
exist in the tree): `tensor_opt_cse_fires_exact` (POSITIVE — the pass
fires and the answer is still right, over two Tensor-typed, never-
reassigned parameters), `tensor_opt_impure_dup_not_merged_exact` (a
duplicated call, never in the whitelist), `tensor_opt_self_reassign_not_
merged_exact` (B1's shape, now closed structurally by point 1 rather than
a special case), `tensor_opt_mutated_not_merged_exact` (B5's shape, the
aliasing gate), `tensor_opt_untyped_result_declines_whole_exact` (an
unannotated downstream read poisons the whole block's risky suffix, §17.1
point 4's own worked example), `tensor_opt_control_flow_declines_whole_
task_exact` (point 3's gate — an `if` anywhere disables the whole task,
even around an otherwise-mergeable pair), `tensor_opt_hygienic_temp_name_
exact` (B7's shape). Each `main() -> int` calls both the decorated task
and its `_opt` sibling with the same concrete data and returns 2 on any
disagreement, 1 otherwise; each registered on both backends
(`assert_codegen_loaded_pure` cross-checking native against the VM,
`assert_case_vm_int` pinning the VM side at `1`) by
`test_codegen_tensor_opt_macro_equivalence`
(`tests/unit/test_lang_codegen_*.c`).

ABSOLUTE EFFECT pins (same file) — each loads a case, emits its C through
`velo_lang_codegen_c` into a memory buffer, and counts a substring from
the `_opt` sibling's own function signature onward:
`test_codegen_tensor_opt_cse_absolute_one_kernel` (the sibling emits 2
total `velo_cgtensor_binop(` calls — the merged `a * b` plus the
unrelated `x + y` — where the undecorated original, untouched earlier in
the same buffer, emits 3), `test_codegen_tensor_opt_impure_not_merged_
absolute` (the impure call survives TWICE), `test_codegen_tensor_opt_
untyped_result_absolute_untouched` and `test_codegen_tensor_opt_control_
flow_absolute_untouched` (both confirm NO merge was attempted — the
sibling's own binop count matches the UNMERGED original exactly), and
`test_codegen_tensor_opt_hygienic_name_absolute` (the caller's own
`topt_cse_1` survives untouched at all three of its original sites while
the macro's own hoisted temp is minted as `topt_cse_2` — the next free
name — rather than clobbering it).

`tests/lang_cases/meta.velo`'s `tensor_opt_bodyless_refused` +
`tests/unit/test_lang_meta.c`'s `test_meta_tensor_opt_refusals` are
unchanged by the scope-down: the macro's one structural refusal (a
body-less `@extern`/`@native` task has no statements to optimize) is
identical code in both the pre- and post-scope-down `tensor_opt` entry
point. §17.7 below adds eight more cases (four codegen-velo equivalence/
absolute pairs) and two more
refusals, all post-ship.

### 17.5 Measurement — what the macro actually does to the emitted C

Measured by hand on the `cse_calc`/`cse_calc_opt` pin program (`z = (a *
b) + (a * b)` over `[2, 2]` `F32` tensors): the undecorated original
emits three `velo_cgtensor_binop` calls (two for the duplicated multiply,
one for the add); the `_opt` sibling emits two (one merged multiply, one
add), with both result bindings (`x`, `y`) reading the shared hygienic
temp `topt_cse_1`. This is a correctness/structure measurement, not a
timing one — the issue's own perf-smoke-class ask is covered by
`perf_smoke`'s existing runaway-detector posture (`--emit-c` timing, §6
above), unaffected by this macro since it runs entirely in the synthesis
band before either backend starts; no new timing gate is added.

### 17.6 Named follow-ups (filed separately, not part of #204's shipped scope)

Three passes were designed, built, reviewed through four rounds, and then
REMOVED rather than fixed a fifth time. Each is a legitimate follow-up,
but none should be re-attempted with the identical mechanism §17.3
records failing four times in a row:

1. **Constant folding of literal-only scalar chains.** §17.3's B8/S1/N1
   findings are all about validating a fold's OUTPUT (float precision
   bounds, integer overflow under `-fwrapv`, negative-zero sign) before
   splicing it — a future attempt should treat "is this fold result
   re-parseable to the identical value" as the load-bearing check from
   the start, not an afterthought added after a review found the gap.
2. **Dead-code elimination of tensor temporaries.** §17.3's B2/B3/N4/N5
   findings (Opaque liveness blind spots, `defer`'s task-exit timing) and
   DEC-TM-43's third should-fix (a dead zero-constructor can still fail
   its OWN allocation) are the shape of what a future attempt needs to
   solve; the same `Opaque`-anywhere-disables-the-whole-task posture
   §17.1 point 3 uses for CSE is the likely starting point, rather than a
   per-construct conservative default.
3. **A syntactic type-inference environment, to admit tensor method
   calls (`.relu()`, `.sum()`, `.matmul()`, views) as CSE candidates.**
   §17.3's B6/N2/N3/R1/R2/DEC-TM-44 findings are all instances of ONE
   problem — a flat, forward-walked NAME → kind map kept getting a
   name's kind wrong through branches, rebindings, and derived reads,
   five distinct ways across three review rounds. A future attempt
   should not be a sixth patch to the same flat map; it needs a
   fundamentally different strategy (a real dataflow join over branches,
   or — more in keeping with this project's "never box, make it static"
   posture — simply requiring the SAME explicit-annotation discipline
   §17.1 point 1 already uses for leaves, extended to intermediate
   results, rather than inferring anything).

DEC-TM-45's ruling (§17.1, §17.3) is NOT a follow-up — it is a closed
ruling that CSE's equivalence contract never promised identical peak
memory, and it applies unchanged to the shipped CSE-only design.

The pre-existing macro-system reification gap (§17.2: reassigning a task
parameter by name breaks any task-item macro's sibling) is also a named
follow-up, general to the macro system and not specific to this module.

### 17.7 Post-ship soundness review: tightening fixes (D2, D3), a documentation finding (D1), a #355 reword, and a nit

An independent soundness review of the shipped, scoped-down design found
no silent miscompile, plus findings the user ruled on: **tighten the
gates — the macro may only do LESS than before — then ship**, rather
than open a fifth review round on new capability.

- **D3 (latent silent break) — CLOSED IN FULL, two rounds.** See §17.1
  point 1's own rewrite above for the finding and round 1's fix
  (`_topt_let_shadows_outer_name`): a `Let` that shadows a parameter or
  the task's own name now disqualifies the WHOLE task, unconditionally.
  `tests/lang_cases/codegen/`'s `tensor_opt_param_shadow_declines_
  whole_task_exact` pins it (equivalence + absolute: `a + 1` survives
  TWICE, unmerged, in the `_opt` sibling), via
  `test_codegen_tensor_opt_param_shadow_macro_equivalence` and
  `test_codegen_tensor_opt_param_shadow_absolute_untouched`
  (`tests/unit/test_lang_codegen_*.c`). **Round 1 left the module-level-
  name half as a named residual** — reasoning (since corrected) that a
  task-decorating item macro's zero visibility into the surrounding
  module meant the general case needed new capability to close.
  **Round 2's own follow-up found that reasoning wrong: the hazard is
  decidable from `td` alone, because it does not depend on what the
  pre-`Let` read denotes, only on whether the SAME SPELLING is read
  before its own `Let` at all.** `_topt_read_before_let` (§17.1 point
  1's own rewrite) declines the whole task whenever a top-level `Let`'s
  name is read by any earlier statement, deep (through
  `_topt_collect_idents`, hygiene's own walker) — no enumeration of
  outer names required, so it closes a module-level `const` shadow (or
  any other outer name) the same way it closes a parameter shadow with
  an actual read before it. `_topt_read_before_let` could not itself be
  pinned through a compiling `@tensor_opt` program for its TRUE cases
  until gitea #355 was fixed (see the #355 bullet below — now FIXED,
  not merely reworded). A white-box pin through a public TEST-ONLY
  probe macro was built and then REMOVED on the focused review's
  advice: it would have been new stdlib surface under the naming
  freeze (the module's privacy rule forbids importing the private
  predicate from a test module), and it pinned the predicate but not
  `tensor_opt`'s decision to call it. The predicate's wiring is now
  PINNED end to end: `tests/lang_cases/codegen/`'s `tensor_opt_
  const_shadow_read_before_let_declines_whole_task_exact` and `tensor_
  opt_self_init_shadow_declines_whole_task_exact` (equivalence plus an
  absolute count of 2 — `+ a)`, not `g + a`, since the checker's own
  unconditional const-fold makes the pre-shadow read's emitted C `5 +
  a` rather than `g + a`; see those pins' own comments in `tests/unit/
  test_lang_codegen.c`) cover both the predicate and its use. The
  focused review also found that the scan skipped the Let's OWN
  initializer (`g: int = g + a` reads the outer `g`); the loop now runs
  `j <= i`.
- **D2 (decorated program stops compiling) — closed.** See §17.1 point
  3's own rewrite above for the finding and the fix
  (`_topt_stmt_has_opaque`/`_topt_expr_has_opaque`): an `Opaque` node
  (ternary, comprehension, lambda) anywhere inside an admitted
  statement's own expression — not only at the statement's top level —
  now disqualifies the whole task, closing the gate AND the hygiene
  blind spot (`_topt_collect_idents` never looked inside an `Opaque`
  node) in one move, since a disqualified task never reaches hygiene or
  CSE at all. Three variants pinned in `tests/lang_cases/codegen/`:
  `tensor_opt_opaque_ternary_declines_whole_task_exact`,
  `_opaque_comprehension_declines_whole_task_exact`,
  `_opaque_lambda_declines_whole_task_exact` — each equivalence- and
  absolute-pinned (`a * b` survives TWICE, unmerged) via
  `test_codegen_tensor_opt_opaque_expr_macro_equivalence`/
  `_opaque_expr_absolute_untouched` (`tests/unit/test_lang_codegen_*.c`).
- **D1 (documentation) — gitea #358.** "Identical faults" (this
  module's header, §17.1's DEC-TM-45 paragraph) means identical fault
  TEXT; a fault's reported POSITION is not promised to match, since
  every statement in the `_opt` sibling is macro-generated and `reify`
  drops positions for macro-generated code — a fault from inside the
  sibling points at the `_opt` task's own declaration line, not at the
  original statement's real source line. General to every task-
  decorating item macro's sibling, filed as its own follow-up (gitea
  #358), documented in this module's header and here, not fixed by this
  slice.
- **§17.2's gitea #355 gap — FIXED.** See §17.2 above for the mechanism
  (typecheck_macro.c's item-macro hygiene-rename renamed a binder
  occurrence while leaving a param/const's OTHER occurrences, including
  an outer read, pointing at nothing bound) and the fix
  (`macro_item_binder_is_outer_name`). The gap WAS any read of a name
  before a `Let` that shadows it, over parameters and module-level
  `const`s alike, and it is what masked D3's own wrong-answer probe from
  ever reaching codegen (hence "latent" above) — D3's own compiling pin
  had to use a shadow with no read before it for exactly that reason,
  and it still does (the pin is unaffected by the fix, since it already
  passed; nothing needed to change there). `_topt_read_before_let`'s own
  TRUE cases are now pinned end to end (§17.1 point 6, §17.7's D3 bullet
  above). CSE's OWN soundness never depended on #355 staying broken
  (round 2 closed D3 regardless of reification), and #355 itself — the
  reification bug, general to ANY task-decorating item macro, not
  specific to `@tensor_opt` — is fixed as its own slice: a zero-
  transform echo macro pins the bug directly in `tests/lang_cases/
  meta.velo`'s `macro_355_*` cases and their native-backend twins in
  `tests/lang_cases/codegen/` (`macro_355_echo_*`).
- **Nit — a defaulted or `*args`/`**kwargs` parameter, refused up
  front.** Reifying either onto the sibling was never supported
  (`ast.velo`'s own `Param` doc), so decorating one used to fail with a
  generic reify error far from this macro's own code; `tensor_opt` now
  refuses it by name before touching the body, pinned by
  `tests/lang_cases/meta.velo`'s `tensor_opt_defaulted_param_refused`/
  `tensor_opt_vararg_param_refused` via
  `tests/unit/test_lang_meta.c`'s `test_meta_tensor_opt_refusals`
  (extended, not a new test function).
