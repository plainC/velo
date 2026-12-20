<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Macro code generation — closing the fetch-and-map gap (design round)

## Current state (2026-10-10): SHIPPED (MC-S1 + MC-S2, 2026-09-11); gitea #39 dogfood COMPLETE

**Status:** complete. Closes the `@query_as` fetch-and-map gap left by
MHF-S5 (docs/macro-hardening-design.md). DEC-MC-1..6 and DEC-MC-8 adopted as
recommended; DEC-MC-7 RULED by the user as "retire the expression form
outright": `query_as` is now a STATEMENT macro, there is no `query_exec`.

**Landed slices (git log):**
- design round `09d56119`
- MC-S1 `253d1d13` curated `ast` rows `Stmt.Fail` + `Expr.Propagate`
- follow-up `bcda5f4c` a dead generic-with-methods (imported, never
  concretely instantiated) is dropped, not an error (unblocked splice refs)
- MC-S2 `80b1793a` @query_as generates the full fetch-and-map body

**Corrections made by the doc (section 1):** F1 accurate; F2 mechanism wrong
(a procedural Block splice was never a nested lexical scope); F3 accurate;
F4 (postfix `!`) and F5 (free-reference hygiene refuses a caller-module type
unless it is an invocation argument) are new findings.

**Open residue (section 8, as shipped; status since unverified):**
- 8.1 An ordinary helper task cannot RETURN a curated `ast` sum natively
  (gate `task_ret_cgproto_crosses_boundary_ok` declines when another
  generic is instantiated); helpers stay inside the @macro body.
- 8.2 Checker/codegen idempotency gap, harness-only: checking once vs twice
  gives different native-lowering verdicts for the `_NullableWitness` shape;
  unit tests prime the tree with `velo_lang_typecheck_types`. Root cause
  not chased; filed in docs/backlog.md.
- Section 6 open questions were for the fence-lift, not for a ruling.
- Live-schema DB validation remains out of scope (see macros-design.md).

**Next slice reads:** "8. MC-S2 - as shipped" (both findings), then
"3. The DEC list" headings DEC-MC-4 (hygiene of emitted bindings) and
DEC-MC-5 (Return/Fail from a macro block); "4. The generated body";
"7. Pin and teeth plan". Shipped module: src/velo/lang/stdlib/queryas.velo.


**STATUS: SHIPPED (MC-S1 + MC-S2, 2026-09-11). DEC-MC-1..6 and DEC-MC-8
adopted as recommended and built exactly as recommended; DEC-MC-7 was RULED
by the user as "retire the expression form outright" (the second
alternative offered below, not the `query_exec`-split recommendation) and
MC-S2 built that ruling: `query_as` is now the ONLY name, a STATEMENT
macro, and there is no `query_exec`.** Cross-references:
`docs/macro-hardening-design.md` § "MHF-S5 — as actually shipped" (the
reported gap, now closed), `docs/backlog.md`'s "Dogfood finding, `query_as`
step 5" row (CLOSED, same slice), `docs/macros-design.md` (DEC-MACRO-3/5/
7/8/9 — the tier and hygiene rulings this leans on, and its own driving-
example section, now built), `src/velo/lang/stdlib/queryas.velo` (the
shipped module; its header carries the as-shipped account). §4's generated
body and §7's pin table are AS SHIPPED, not merely proposed; see §8 below
for MC-S2's own findings (the native-lowering restriction on an ordinary
task returning a curated `ast` sum, and a checker/codegen idempotency gap)
neither of which this round anticipated.

---

## 0. Problem statement

gitea #39's `@query_as` shipped in MHF-S5 with steps 1-4 of its driving
example (parse the SQL at compile time, extract columns and `$N`, reflect
the row struct, check them against each other) and WITHOUT step 5: it
returns the validated `pq.exec_params(conn, sql, [str(arg)])` call as an
`Expr`, and the caller writes the whole "check the status, read every
column, map a `Nullable[T]`, build the struct, `fail` on error" body by
hand (`examples/query_as_demo.velo:63-79`). The MHF-S5 writeup names three
compounding reasons a procedural macro cannot GENERATE that body and
sketches a fix shape ("a `Fail` `Stmt` variant, and/or flatten a
procedural `Block` into the caller's scope").

This round re-verifies each finding against the code (read-only), corrects
one of them, adds two the writeup did not see, and turns the result into a
numbered DEC list with a recommendation per DEC, a slice ladder, and a
pin/teeth plan. The headline: **the fix is TWO curated `ast` rows (a
`Stmt.Fail` and an `Expr.Propagate`), no flattening and no language change**
— the "shared binding" half of the gap turns out to exist already, for a
reason the writeup's mechanism got wrong (§1, F2).

---

## 1. Verification of the reported findings (and corrections)

Every claim below was read from the code at HEAD `dd7cfd48`; line numbers
are that revision's.

### F1 — `-> Expr` has no binding construct. ACCURATE, and not worth fixing.

`ast.velo:205`: `type Expr = Ident | Int | Float | Str | Bool | NoneLit |
Binary | Unary | Call | Attr | Index | ListLit | TupleLit | Opaque`. No
let, no block-expression, no lambda. velo's own expression grammar
(`parser.c`'s trailer loop at `:1243`; `docs/lang/README.md`) has no
walrus/let-in/conditional-expression form either. An `Expr` tree really
cannot reference `pq.exec_params(...)` twice without running it twice.

**Verdict**: accurate — and the right answer is not to add an expression
binding (DEC-MC-1) but to use the tier that already has statements.

### F2 — a procedural `Stmt`/`Block` splices as a NESTED scope, so a `Let` inside is "invisible after the invocation". INACCURATE in mechanism; the conclusion does not follow.

What is true: `try_expand_macro_stmt` (`typecheck.c:19317-19334`) does
splice a procedural macro's result as ONE node —

```c
} else if (shape.is_procedural) {
    /* A PROCEDURAL statement macro's `ast.Stmt` result reifies to ONE
     * node (never a BLOCK-with-items-to-move shell — that shape is the
     * TEMPLATE tier's `@quote:`, below). A macro that wants to splice
     * several statements returns `Block(stmts=...)` — S1's curated
     * `Stmt` already has that variant, so it reifies to one nested
     * VELO_AST_BLOCK statement, valid wherever a statement is (both
     * backends already accept a bare nested block), and needs no
     * flattening logic here. */
    velo_ast_node_t *s = macro_expand_dispatch(tc, call, macro_task, &shape);
    ...
    wrap = s; stmt_items = &wrap; n = 1; expanded_root = NULL;
} else {
    velo_ast_node_t *b = macro_expand(tc, call, macro_task, &shape);
    ...
    stmt_items = b->items.items; n = b->items.count;
    expanded_root = b; /* a throwaway shell once its items are moved */
}
```

— while the TEMPLATE tier moves the quotation's `items` into the caller's
block (the `memmove` at `:19357-19363`, then `expanded_root` is orphaned
onto the program). The restriction's own comment gives its reason: "needs
no flattening logic here" — **it was a simplicity choice, not a hygiene
or scoping one.**

What is FALSE is the premise that a nested `VELO_AST_BLOCK` statement is a
lexical scope. **None of the three consumers opens one:**

- checker: `check_stmt`'s `case VELO_AST_BLOCK:` (`typecheck.c:14538`) is
  `check_block(tc, node); return;` and `check_block` (`:20742`) has NO
  `tc->nsyms` save/restore (the only such sites in the file are lambda
  bodies, task entry and the meta driver). A `let` inside stays in
  `tc->syms`, and `sym_find` (`:5438`, a flat reverse scan) finds it
  afterwards.
- VM: `compiler.c:3946` `case VELO_AST_BLOCK:` — "locals are
  function-scoped, so this just runs the statements in order";
  `local_define` reuses "one slot for the whole function".
- C backend: `codegen.c:20004` `case VELO_AST_BLOCK:` — "A nested block …
  its locals are function-scoped; it IS a defer scope like every block" →
  `lower_block_stmts_scoped` (`:16356`), documented "brace-free"; `cg_alloc_bind`
  (`codegen_alloc.c:93`) allocates by name at function level.

So a `Let` inside a procedural macro's `Block` result **is readable by the
macro's own later statements in that same block** (which is all the
fetch-and-map body needs: run the query into a local, then test it and
read each column from it), and it is ALSO reachable by the caller's code
after the invocation — but only under its hygienically renamed spelling
`<name>___X___<n>`, which the lexer refuses to lex (`lexer.c:456-467`), so
the caller cannot name it. That last part is not a defect; it is DEC-MACRO-5
working exactly as ruled, and the existing negative pin
`error_macro_binder_collides_with_argument` (`typecheck.velo:11695`) exists
precisely because the block gives NO scoping of its own.

**Verdict**: the "one nested node" splice was never the wall. The writeup
reached the right slice-level conclusion (no fetch-and-map) for the wrong
reason: what actually stopped the body was F3 plus F4 below. Flattening is
therefore OPTIONAL (DEC-MC-1), not the fix.

### F3 — no curated `Fail`; `Return` checks against the OK type only. ACCURATE (one nuance).

`parser.c:3327-3341`: `fail <expr>` mints `VELO_AST_FAIL` with `a` = the
value; `ast.velo:296`'s `Stmt` sum has no such variant (`Let | Assign |
ExprStmt | Return | If | While | For | Block | Pass | Opaque`), and
`astvalue.c`'s `reflect_stmt` (`:753`) sends a `fail` to `default:` →
`Opaque`. The `VELO_AST_RETURN` arm (`typecheck.c:14623-14629`) checks
`assignable(v, tc->cur_ret)`. The nuance: `tc->cur_ret` IS the whole
`T ! E` union for a fallible task (the `VELO_AST_FAIL` arm at `:14557`
tests `tc->cur_ret.kind != TY_ERRUNION`), and it is `assignable`
(`:2582-2588`) that admits only the OK half — "An ERROR value does NOT
flow in implicitly: errors enter via `fail`". Same conclusion:
`Return(DbError(...))` in a `-> Kayttaja ! DbError` task is a type error.

**Verdict**: accurate. A curated `Fail` is required (DEC-MC-2).

### F4 — NEW: no curated postfix-`!`, so an `int`/`float` column cannot be mapped.

`pq.get_value` returns `str` (`pq.velo:295`). An `int` field needs
`int(s)`, which on a runtime string is **`int ! ValueError`**
(`docs/lang/ref-09-id-object-identity.md:223-226`); consuming it takes either the postfix
`!` (`VELO_AST_TRYPROP`, `ast.h:290`) or a `match`. Neither is curated:
`Expr` has no propagate variant and `Stmt` has no `Match`. The demo's own
hand-written line is exactly this shape: `id_val: int = int(pq.get_value(res,
0, 0))!` (`query_as_demo.velo:73`). A `str` column and a `Nullable[str]`
column need no conversion; every other column type does.

Two properties of `!` shape the generated code, both found in the native
gate: `native_expr_ok` (`codegen_gate.c:584`) declines a TRYPROP anywhere
but a ROOT position — "Only a ROOT position (LET/assign/return —
`native_tryprop_root_ok`) lowers: propagation needs statements before the
value. A nested `1 + f()!` declines" — so a generated conversion must be
its OWN `Let`, never nested inside the constructor call; and the checker
requires the enclosing task's error set to include the propagated error,
so a caller mapping an `int` column must declare `! ... | ValueError`
(again, exactly what the demo already declares, `:54`).

**Verdict**: a second curated row is needed (DEC-MC-3), or the
fetch-and-map body is limited to `str` columns — which would not cover the
driving example's own `id: int`.

### F5 — NEW: free-reference hygiene REFUSES a caller-module type the macro names unless it is an invocation argument.

`macro_check_free_refs_reified` (`typecheck.c:18686-18718`), run on every
procedural result: a bare IDENT that carries no `___` joint and is not in
`arg_idents` (`macro_collect_idents` over the call's own arguments) is
checked two ways — (1) shadowed by a local at the call site → refused;
(2) `find_top_decl` finds it AND `!velo_ast_visible_from(tc->program,
macro_task->mod_id, d)` → refused as "not visible from the macro's own
module — an import may be missing there". A caller-defined `error struct
DbError` is a top-level decl of the CALLER's module, invisible from
`queryas.velo`'s module, so a generated `Fail(Call(Ident("DbError"), …))`
is refused — unless `DbError` appears in the invocation's arguments, which
exempts it. The row struct already rides this exemption today
(`Kayttaja` is argument 1); the error type must too.

**Verdict**: `query_as` gains an `err: StructDecl` parameter (DEC-MC-5).
This is the design's own DEC-MACRO-5 posture ("never a silent
mis-resolution") doing its job, not a defect; the macro should not guess
the caller's error type anyway. `error struct` declarations are ordinary
`VELO_AST_STRUCT_DECL`s with `op = KW_ERROR` (`parser.c:5194-5207`) and land
in `tc->structs` (`typecheck.c:32019`), so `macro_resolve_structdecl_arg` →
`struct_lookup` resolves one with no change.

### Summary of the corrections

| # | writeup | verdict | consequence |
|---|---|---|---|
| F1 | `Expr` has no binding | accurate | use `-> Stmt`; no expression binding needed |
| F2 | nested `Block` hides a `Let` after the invocation | **inaccurate** (no consumer scopes a nested block) | flattening is optional, not the fix |
| F3 | no curated `Fail` | accurate | `Stmt.Fail` (DEC-MC-2) |
| F4 | — | new: no curated `!` | `Expr.Propagate` (DEC-MC-3) |
| F5 | — | new: free-ref hygiene refuses the caller's error type | `err: StructDecl` parameter (DEC-MC-5) |

---

## 2. Census — the mechanisms the DECs lean on

**Hygiene reaches a hand-built `Let` today.** `macro_expand_procedural`
(`typecheck.c:19049-19125`) runs the SAME `macro_collect_binders` (`:17530`
— LET/ASSIGN-to-IDENT/FOR/COMPREHENSION/CASE/PAT_CAPTURE) and
`macro_rename_occurrences` (`:17590`) over the REIFIED tree that the
template tier runs over a cloned quotation, minting `<name>___X___<seq>`
from the program-wide `macro_expand_seq` (`:541`, one value per
expansion). Pinned: `macro_procedural_hygiene_coexist`
(`codegen.velo:27529`, VM==native) plus the absolute half
`test_codegen_macro_procedural_hygiene_renames_only_the_macro_local`
(`test_lang_codegen.c:5695`, greps the emitted C for `___X___` and the
caller's untouched `tmp = 1`). One documented residue: a constructed binder
whose name also occurs in the invocation's arguments is REFUSED by name
(`:19091-19103`, "a macro-fabricated name and an echoed argument cannot be
told apart once built") — so a macro author picks binder names a caller is
unlikely to pass (`query_as` will prefix its own with `qa_`).

**Both backends already lower `fail` everywhere a statement is.** Parser:
`parse_stmt` (`parser.c:3327`), no positional fence. VM:
`compiler.c:4109-4121` (compile the value, `emit_exit_defers(error_exit)`,
`VELO_OP_RETURN`). Native gate: `native_stmt_ok` `case VELO_AST_FAIL:`
(`codegen_gate.c:5030`) → `native_expr_ok(n->a)`; emitter:
`lower_native_stmt` (`codegen.c:18980-19023`, `lower_fail_value_open` +
error-exit defers + return/terminate). Inside a nested bare block, an `if`,
a `while`: all three recurse (`compile_block`, `native_block_ok`,
`lower_block_stmts_scoped`). The definite-return rule counts `FAIL` and
descends into a nested `BLOCK` (`stmt_terminates`, `typecheck.c:23400-23405`),
so a macro-emitted body that ends in `Return` with `Fail`s in its `if`s
satisfies "every path" under either splice shape. The ONE decline about
`fail` position is Domain-body-specific (`codegen_gate.c:3652`, "an escape
buried inside this statement has no walker arm in a Domain body") and
`domain_branch_ok` has no `BLOCK` arm — relevant only to DEC-MC-1's
deferred flatten.

**`!` is lowered by both backends** (`compiler.c:1834`; the C side's
`lower_eu_tryprop_hoist` at `codegen.c:18455` behind
`native_tryprop_root_ok`), so neither new curated row needs a backend arm:
they reify to node kinds every backend already dispatches on, which is
DEC-MACRO-9's invariant ("no backend ever sees a macro/ast node") holding
by construction.

**A curated row is six edits.** `astvalue.c` binds by NAME through a
designated-initializer table indexed by `velo_astvalue_kind_t`
(`astvalue.h:64-115`; `astvalue.c:40-80` `g_astval_names[]`), fills it from
the loaded `ast` module's struct decls (`velo_astvalue_decls_collect`,
`:83-116`, which FAILS LOUDLY on a missing row — "astvalue.c and ast.velo
have drifted apart"), addresses fields POSITIONALLY (`field_of(value, N)`,
so `ast.velo` field order is load-bearing, `:1870`), and switches per
variant in `reflect_stmt` (`:753`) / `reify_stmt_impl` (`:1619`). No
count/limit constant, no test asserts a variant count, and
`macro_ast_result_type_ok` validates by SUM name only (`typecheck.c:17168`),
so a new variant needs no checker change. The shape to copy is `ExprStmt`
(one `Expr` field; reify at `:1677`, reflect at `:802`).

**Naming (naming.md R20, `:719-730`).** "Every curated node struct is
CapWords … `Let Assign ExprStmt Return If While For Block Pass`" — the
keyword's own spelling, verbatim, with the only documented deviation being
a reserved-name collision (`None` → `NoneLit`). `raise` is a TOMBSTONED
keyword (`naming.md:31-35`), `ErrReturn` abbreviates against R3. For the
operator: naming.md itself already calls `!` "velo's try-propagate
operator" (`:946`).

---

## 3. The DEC list

### DEC-MC-1 — the binding mechanism

Options: **(a)** flatten a procedural `Block` result into the caller's
block the way the template tier moves `@quote:`'s items; **(b)** add a
block-expression/let-expression to `ast.Expr` AND velo's grammar; **(c)**
change nothing — keep the one-nested-`Block` splice, which (F2) already
gives the macro's own statements a shared, hygienic binding.

**RECOMMEND (c), with (a) DEFERRED as a cheap follow-up and (b) REJECTED.**

- (c) is the minimal set (DEC-MC-6): zero expander change, the existing
  `macro_procedural_stmt_block` pin and its docstring stay exactly true,
  and the generated fetch-and-map body needs nothing a nested block does
  not provide. `query_as` becomes a STATEMENT macro (`-> Stmt !
  MacroError`) whose block ends in `Return` — the velo-idiomatic answer,
  since the language has no block-expression to keep it an expression.
- (a) buys two things, neither needed here: (i) a `Return`/`Fail` inside
  a procedural result would be admitted inside a `with Domain()` body
  (today the nested `BLOCK` falls to `node_has_escape`'s decline,
  `codegen_gate.c:3652`); (ii) symmetry with the template tier. It costs
  ~15 lines (reuse the template branch when `s->kind == VELO_AST_BLOCK`:
  `stmt_items = s->items.items; expanded_root = s`), one docstring
  rewrite on `macro_procedural_stmt_block`, and a decision on whether an
  INNER `Block` (a macro that wants a defer scope) stays nested — it
  should (one level only, like `@quote:`). Nothing in the fetch-and-map
  body runs in a Domain, so it is not on the critical path; the doc's and
  backlog's "flatten … the way `@quote:` already does" sketch should be
  corrected to say so.
- (b) is a language change (parser, checker, both backends, `velofmt`,
  README) to keep one macro's invocation an expression, against a grammar
  that deliberately has no such form, and it would create a boxing
  temptation in the C backend (a block-expression's value slot). Rejected
  under the no-boxing invariant and "OK to drop dynamic features".

### DEC-MC-2 — the curated `Fail` statement

**RECOMMEND: `struct Fail: value: Expr`, added to `type Stmt`, reifying
to `VELO_AST_FAIL` with `a = reify_expr(value)`; reflecting from
`VELO_AST_FAIL` (today it reflects as `Opaque`, which a macro cannot
inspect).** Name **`Fail`** per R20 (mirror the live keyword, CapWords);
`Raise` would resurrect a tombstoned keyword, `ErrReturn` abbreviates
(R3). The six edits: `ast.velo` (struct + sum row, placed in the `Stmt`
group after `Return` so the positional field/kind coupling stays
readable), `astvalue.h` (one enum row in the Stmt group), `astvalue.c`
(`g_astval_names` row, `reflect_stmt` arm, `reify_stmt_impl` arm),
`naming.md` R20 roster. **No backend arm and no checker arm**: the reified
node IS the ordinary `fail` statement, type-checked by the existing
`VELO_AST_FAIL` arm against the enclosing task's `! E` set at the splice
site, lowered by both backends' existing arms (§2). `reflect_stmt`'s arm is
included for symmetry with every other curated statement (a macro handed a
`fail` through an `Opaque` today cannot see its value) — one arm, not a
separate decision.

### DEC-MC-3 — the curated postfix-`!` expression (the fourth gap)

**RECOMMEND: `struct Propagate: value: Expr`, added to `type Expr`,
reifying to `VELO_AST_TRYPROP` with `a = reify_expr(value)`, reflecting
from `VELO_AST_TRYPROP`.** Without it the fetch-and-map body covers only
`str`/`Nullable[str]` columns and not the driving example's own `id: int`.
Name: **`Propagate`** — naming.md already calls `!` "velo's try-propagate
operator"; `TryPropagate` is the acceptable longer alternative (user's
call); `TryProp` abbreviates against R3. Same six-edit shape as DEC-MC-2,
in the `Expr` group (after `Index`, before the container literals, so the
operator variants stay together). No backend or checker arm, for the same
reason. The generated code MUST place every `Propagate` at a `Let` root
(F4's native-root rule) — a design constraint on `query_as`'s emitter, not
on the row.

### DEC-MC-4 — hygiene of procedurally-emitted bindings (the soundness crux)

**VERDICT: SOUND TODAY; no new mechanism. RECOMMEND adding the two
missing pins rather than any code.** The existing rename reaches a
hand-built `Let` (§2, pinned by `macro_procedural_hygiene_coexist`), the
`___X___<seq>` joint is lexer-unforgeable, and `seq` is program-wide, so
(i) a caller's same-named local and (ii) a second invocation's binders
are distinct names by construction, on all three consumers, whether the
result stays nested (DEC-MC-1 (c)) or is flattened ((a)) — F2 shows the
splice shape never mattered to scoping. Two genuine gaps are in the PINS,
not the mechanism (found by the sweep): there is NO case with two
invocations of a binder-introducing macro in one scope (the counter's
monotonicity is unpinned), and NO case where a macro's own later
statement READS a `Let` it built (the very property F2 corrects). Both
become MC-S1 pins (§7). The one residue stays as documented: a binder
named like an echoed argument is refused by name
(`error_macro_binder_collides_with_argument`); `query_as` prefixes its
binders (`qa_res`, `qa_c0`, …) so an ordinary caller never trips it.

### DEC-MC-5 — `Return`/`Fail` from a macro-emitted block, and the signature

**CONFIRMED for both, with two preconditions the caller carries:**

- `Return(Call(Ident(row.name), …))` — checked by the ordinary RETURN arm
  against the OK half (`assignable`'s ERRUNION rule); `row.name` is an
  argument identifier, so free-ref hygiene exempts it (it does today).
- `Fail(Call(Ident(err.name), …))` — checked by the ordinary FAIL arm
  against the `! E` set (`struct_in_sum` for a `DbError | ValueError`
  arm); **requires (F5) the error type to be an invocation argument**, so
  the signature becomes `task query_as(row: StructDecl, err: StructDecl,
  conn: Expr, sql: Expr, arg: Expr) -> Stmt ! MacroError` (DEC-MHF-1
  already blesses mixed `StructDecl`/`Expr` parameters in any order). The
  macro builds `Call(Ident(err.name), ExprCons(Str("\"…\""), ExprNil()))`
  and therefore ASSUMES `err`'s first field is a `str` message — checked
  at expansion by reflecting `err.fields` (a `MacroError` otherwise), not
  assumed.
- Precondition 1 (unchanged from today): the caller's module imports `pq`
  under that name, and `Nullable` where a `Nullable[T]` field exists;
  `queryas.velo` itself gains `from nullable import Nullable` so the
  free-ref visibility check (2) passes for `Ident("Nullable")`.
- Precondition 2 (new, F4): a row with an `int`/`float` column makes the
  caller's error set need `ValueError` (the propagated conversion error);
  the checker reports a missing one at the invocation. `query_as`'s
  docstring states it; the demo already declares `! DbError | ValueError`.

### DEC-MC-6 — scope: what this admits, what it defers

**RECOMMEND the minimal set: DEC-MC-2 + DEC-MC-3 (two curated rows) +
DEC-MC-4's pins. Everything else deferred, each with its trigger:**

| deferred | why not now | trigger |
|---|---|---|
| flatten (DEC-MC-1 (a)) | not on the path; ~15 lines when wanted | a procedural macro that must `return`/`fail` inside a `with Domain()` body |
| expression-level binding (DEC-MC-1 (b)) | language change; grammar has none | never, absent a ruling that velo gets a block-expression |
| a procedural-tier `@capture` analogue (an UNRENAMED binder a macro exposes to the caller, e.g. `Let(..., hygienic=False)`) | `query_as` returns/fails, exposes nothing | an anaphoric procedural macro |
| `Stmt.Match` | `Propagate` covers the fallible-consumption need; `Match` is a much larger row (patterns) | a macro that must HANDLE rather than propagate |
| variadic `List[Expr]` parameters (multi-`$N`) | separate, pre-existing v1 boundary (macros-design.md "v1 scope") | the second `$N` in a real query |
| `bool` columns (`"t"`/`"f"`) and every other type | a type table row each; v1 = `int`, `float`, `str`, `Nullable` of those; anything else is a named `MacroError` | the corpus asking |

### DEC-MC-7 — the invocation reshape

Today: `res: pq.Result = @query_as(Kayttaja, conn, "…", id)` (expression).
After: `@query_as(Kayttaja, DbError, conn, "…", id)` as the task body's
last statement (the macro's block `return`s and `fail`s for the task). A
macro has ONE return type, so the two forms cannot share a name.

**RECOMMEND: `query_as` takes the full fetch-and-map (it is the SQLx name
and the design's headline), and the shipped validated-call expression form
is KEPT under a second name, `query_exec` (`exec` borrows `pq.exec_params`'s
own libpq spelling, R3's borrowed-spelling clause — flagged for the naming
reviewer's item 17), sharing the module-private helpers.** Keeping it is
nearly free (the helpers are already module-level tasks) and preserves the
"validate, then map by hand" use for a row shape v1's type table does not
cover. Alternative for the user: retire the expression form outright
(simpler surface; the three `error_query_as_*` cases and `query_as_expands`
then re-point at the statement form, which needs the same validation).
Either way the existing negative pins keep their text.

**RULED (user, MC-S2): retire the expression form outright — the
alternative above, not the `query_exec`-split recommendation.** `query_as`
is the one name; there is no `query_exec` and no dangling reference to it
anywhere in the tree. `error_query_as_selecti`/`_field_mismatch`/
`_param_count`/`_column_count` and `query_as_expands` all RE-POINT to the
statement form with an added `err: StructDecl` argument, asserting the
SAME text as before — confirmed (this slice re-ran each by hand against
the built `velo` CLI, and via the unit-test harness).

### DEC-MC-8 — the slice ladder (single lane, per the queue cadence)

| slice | delivers | files | review calibration |
|---|---|---|---|
| **MC-S1 — curated rows + hygiene pins** | `Fail` + `Propagate` (six edits each); the MC-S1 pins in §7 (a procedural macro that binds once, reads twice, fails with the caller's error type; two invocations in one scope; VM==native + parity-asan); the `macro_procedural_stmt_block` docstring corrected ("no flattening" stays true, "invisible after" goes) | `ast.velo`, `astvalue.{h,c}`, `naming.md`, `tests/lang_cases/{codegen,typecheck}.velo`, `test_lang_{codegen,typecheck}.c` | self-review + spot-check: mechanical, mirrors `ExprStmt`, no backend/checker change |
| **MC-S2 — `query_as` fetch-and-map** | the generated body (§4), the column type table, the `err: StructDecl` parameter, the expression form RETIRED outright per DEC-MC-7's actual ruling (no `query_exec`), `examples/query_as_demo.velo` un-narrowed, `queryas.velo` header rewritten, this doc's + MHF-S5's + backlog's "as shipped" notes | `stdlib/queryas.velo`, `examples/`, docs | **FULL INDEPENDENT REVIEW** — the riskiest slice |
| MC-S3 (optional, only if ruled) — flatten | DEC-MC-1 (a) | `typecheck.c` (~15 lines) + pins | self-review; teeth: a Domain-body invocation that declines before and lowers after |

**MC-S2 is riskiest** because its correctness is the PRODUCT of three
rules none of which the compiler enforces on the macro's behalf: F4's
native root-position rule (a `Propagate` nested one level too deep is a
silent native DECLINE — the VM still runs it, `parity.sh` exit 3, easy to
misread as fine), F5's argument-exemption rule (a fabricated `Ident` the
author forgot to route through an argument is refused only at a caller
whose module differs from the demo's), and `pq.clear` on EVERY exit path
(a missed one is a leak only `parity-asan.sh` sees — the #60 slice-3
class). MC-S1 is a mechanical mirror of an existing row.

### DEC-MC-9 — pins and teeth

See §7. The one ruling in it: the capability pins live in the GENERIC
cases file (`codegen.velo`/`typecheck.velo`, a toy macro), never only in
`query_as`'s own — a `Fail` row must keep its teeth if `query_as` is ever
rewritten.

---

## 4. The generated body (MC-S2's target shape)

For `struct Kayttaja: id: int; nimi: str; email: Nullable[str]` and
`@query_as(Kayttaja, DbError, conn, "SELECT id, nimi, email FROM kayttajat
WHERE id = $1", id)`, the macro's `Stmt` result reifies to (spelled as
velo; every binder shown is then renamed `…___X___<n>`):

```velo
qa_res: pq.Result = pq.exec_params(conn, "SELECT …", [str(id)])
if qa_res == None:
    fail DbError("query_as: no connection")
if pq.result_status(qa_res) != int(pq.ExecStatus.TUPLES_OK):
    qa_msg: str = pq.result_errmsg(qa_res)
    pq.clear(qa_res)
    fail DbError(qa_msg)
if pq.ntuples(qa_res) != 1:
    pq.clear(qa_res)
    fail DbError("query_as: expected exactly one row")
qa_c0: int = int(pq.get_value(qa_res, 0, 0))!        # Propagate at a Let root
qa_c1: str = pq.get_value(qa_res, 0, 1)
qa_c2: Nullable[str] = Nullable(not pq.is_null(qa_res, 0, 2),
                                pq.get_value(qa_res, 0, 2))
qa_row: Kayttaja = Kayttaja(qa_c0, qa_c1, qa_c2)
pq.clear(qa_res)
return qa_row
```

Per-column rows of the v1 type table (`Field.type_ann` reflected as
written — `Type("int", [])`, `Type("Nullable", [Type("int", [])])`):

| field type | generated read |
|---|---|
| `str` | `Let(c, pq.get_value(...))` |
| `int` / `float` | `Let(c, Propagate(Call(Ident("int"/"float"), [get_value])))` |
| `Nullable[str]` | `Let(c, Nullable(Unary(NOT, is_null), get_value))` |
| `Nullable[int]` / `[float]` | `Let(c, mutable, Nullable(False, 0/0.0))`; `If(Unary(NOT, is_null), [Let(v, Propagate(int(get_value))), Assign(c, Nullable(True, v))], [])` — the conversion stays at a Let root, and `int("")` on a NULL is never attempted |
| anything else | `fail MacroError("query_as: unsupported field type … (v1 maps int, float, str and Nullable of those)")` |

Everything in the table is buildable from the curated surface after
DEC-MC-2/3: `Binary(EQ/NE)`, `Unary(NOT)`, `Call`, `Attr`, `ListLit`,
`Let` (with `mutable`/`has_type`/`type_ann`), `If`, `Assign(SET)`,
`Return`, `Block` all exist (`ast.velo:64-96, 223-291`); `Bool`, `Int`,
`Float`, `Str` literals exist. `pq.ExecStatus.TUPLES_OK` is
`Attr(Attr(Ident("pq"), "ExecStatus"), "TUPLES_OK")` wrapped in
`Call(Ident("int"), …)` — an infallible `int(enum)` overload, so no
`Propagate` there.

---

## 5. What stays true from MHF-S5, and what to correct in the record

- The dogfood policy held: nothing here proposes re-running the query per
  column, dropping the status check, or fabricating an `Opaque`.
- `queryas.velo`'s header and `macro-hardening-design.md`'s MHF-S5 section
  both state F2 in the "invisible after the invocation" form; MC-S2
  rewrites them to the F2 verdict above (the `Let` was always reachable
  inside the block; the missing pieces were `Fail` and `Propagate`). The
  backlog row's "the fix each needs" sentence likewise.
- `macros-design.md`'s driving example step 5 (the `.fetch_one()`
  expression form) is superseded by the statement form (DEC-MC-7); the
  "AS ACTUALLY BUILT" note there gets a one-line pointer to this doc.

---

## 6. Open questions the census could not settle (for the fence-lift, not for a ruling)

1. **Does `velo_astvalue_reflect_structdecl` reflect an `error struct`'s
   fields identically to a plain one?** The reflection carries no error
   marker (`ast.velo`'s `StructDecl` has no `is_error` field); `query_as`
   needs only `err.name` and `err.fields[0].type_ann == str`, and the
   checker's FAIL arm rejects a non-error struct at the use site anyway.
   Verify by a throwaway build before designing anything around it
   (CLAUDE.md's "lift the fence first").
2. **`int(pq.ExecStatus.TUPLES_OK)` through a reified `Attr` chain** — the
   demo writes it by hand and it lowers; whether the reified spelling
   resolves the enum through the module qualifier identically is a
   fence-lift check, not a design question.
3. **`pq.get_value` on a NULL cell** returns `""` (libpq); the
   `Nullable[str]` row above therefore yields `Nullable(False, "")`, which
   is the design's "`Nullable(False, <T's zero>)`" exactly. For `int` the
   conditional form is required (table above) — confirmed by reading, not
   by running.

---

## 7. Pin and teeth plan

**MC-S1 — the capability (generic toy macros, never `query_as`-specific):**

| pin | file | asserts | teeth |
|---|---|---|---|
| `macro_procedural_bind_once_read_twice` | `codegen.velo` | a `-> Stmt` macro builds `Let(qa, <side-effecting call that prints "ran">)` then two `ExprStmt`s reading it; output shows ONE "ran" and two reads; VM==native | none needed beyond parity — it pins F2's verdict (a nested `Let` IS readable), and would fail on any future scoping change to `check_block`/`lower_block_stmts_scoped` |
| `macro_procedural_fail_caller_error` | `codegen.velo` | a `-> Stmt` macro taking `(err: StructDecl, cond: Expr)` emits `If(cond, [Fail(err("boom"))], [])` + `Return(1)`; called from `-> int ! MyErr`; `main` matches and prints; VM==native, `parity-asan.sh` clean | `tools/teeth_run.sh` reverting `astvalue.c`: the case must fail ("could not be reified into a statement") |
| `error_macro_fail_not_in_error_set` | `typecheck.velo` | the same macro called from a task whose `! E` lacks `MyErr` → the existing "failing with … not in this task's error set" text, positioned at the invocation | revert the FAIL arm's set check in a scratch copy → must pass wrongly |
| `error_macro_fail_from_infallible` | `typecheck.velo` | called from a `-> int` task → the existing "'fail' requires the enclosing task to be declared fallible" text | as above |
| `macro_procedural_propagate_at_let_root` | `codegen.velo` | `Let(v, Propagate(Call(int, [Str])))` from a `-> int ! ValueError` task; a bad literal path and a good one; VM==native; ALSO an absolute check that the program lowers natively (`--why-not-native` empty / `examples_lower_natively`-style count) so the root-position rule is pinned, not assumed | revert the row → reify failure |
| `error_macro_propagate_set_missing` | `typecheck.velo` | same macro from a task whose error set lacks `ValueError` → the existing propagate diagnostic | — |
| `macro_procedural_two_invocations_one_scope` | `codegen.velo` | one binder-introducing macro invoked twice in `main`, each binding read after; both values distinct and correct; VM==native; absolute half greps the emitted C for two different `___X___<n>` suffixes | neuter `macro_expand_seq++` in a scratch copy → the second invocation's `Let` REDECLARES the first's name (a compile error, or a clobber the parity diff sees) — the hygiene teeth the sweep found missing |
| `macro_procedural_binder_vs_caller_local` | already `macro_procedural_hygiene_coexist` | (existing) | (existing manual teeth in its docstring) |

**MC-S2 — `query_as` complete:**

| pin | asserts |
|---|---|
| `examples/query_as_demo.velo` un-narrowed | `tools/parity.sh` + `parity-asan.sh` green; `examples_lower_natively` count grows by 0 (it already lowers) — the ASan run is the one that sees a missed `pq.clear` |
| `query_as_full_body` (`codegen.velo`) | a fixture-only run against `pq.connect_raw("… port=1")` exactly as the demo: every generated path up to the `None` check is exercised with no live DB; VM==native (via `tools/parity.sh`/`tools/parity-asan.sh` run against the extracted case — this harness cannot link `-lpq`, see `test_codegen_query_as_full_body`'s own comment) |
| `error_query_as_selecti` / `_field_mismatch` / `_param_count` / `_column_count` | KEPT verbatim, RE-POINTED to the statement form (DEC-MC-7 ruled: retire outright) with an added `err: StructDecl` argument |
| `error_query_as_unsupported_field_type` (new) | a `bool` field → the table's `MacroError` text |
| `error_query_as_err_not_struct` (new) | `@query_as(Kayttaja, SomeEnum, …)` → `macro_resolve_structdecl_arg`'s existing "is an enum, not a struct" |
| `error_query_as_err_first_field_not_str` (new) | an error struct whose first field is `int` → the macro's own text |
| `query_as_int_column_needs_valueerror` (`typecheck.velo`, negative) | a caller declaring only `! DbError` with an `int` column → the propagate diagnostic at the invocation |
| teeth for the whole slice | `tools/teeth_run.sh` reverting `queryas.velo` alone: `test_codegen_query_as_expands` and `test_codegen_query_as_full_body` both fail (AS MEASURED: `macro 'query_as' takes 4 arguments, but 5 were given` — the reverted module's OLD 4-argument expression-form signature, not merely a statement-position refusal, since the signature itself also changed) |

**What a live DB would add and this plan does not need**: a `TUPLES_OK`
path with a real row. Every branch AFTER the `None` check is reached only
with a server; its shape is pinned by construction (the same curated nodes
`macro_procedural_fail_caller_error` and `_propagate_at_let_root` run
end-to-end) rather than by execution. Named as a residue, the same way
`pq_connect_fail.velo` is the only `pq` system fixture today.

---

## 8. MC-S2 — as shipped: two findings this round did not anticipate

Both discovered by fence-lifting the generated body against the real
compiler (CLAUDE.md's own rule for a gate-adjacent change), neither
designed around in advance, and both reported rather than worked around
per the standing dogfood policy.

### 8.1 — an ordinary helper task cannot RETURN a curated `ast` sum

The design's own §4 sketch implicitly assumed the per-column type-table
dispatch could be factored into reusable, ordinary (non-`@macro`) helper
tasks the way `_check_columns`/`_field_names` already are — the natural
refactor once the generated body grew past a few dozen lines. It cannot,
for a reason none of MC-S1's census turned up: `drop_macro_decls` removes
only the `@macro`-tagged declaration itself once expansion is done; every
task IT calls remains an ORDINARY top-level declaration in the merged
program, and so is native-lowering gate-checked exactly like any other —
even though such a helper is only ever invoked from the macro's own
(now-dropped) body, at COMPILE time, and never survives into a runtime
call. Confirmed live at HEAD by fence-lifting a throwaway helper task
returning `ast.Expr`:

- A PLAIN (infallible) `-> Expr` return declines
  `task_ret_cgproto_crosses_boundary_ok` ("a sum/protocol return is not
  boundary-copyable") once the program ALSO instantiates an unrelated
  generic elsewhere (`Nullable[T]`, in this case) — a minimal probe with
  no other generic in scope actually lowers fine, which is what let this
  hide from a first read of the boundary-copyable walk.
- A FALLIBLE `-> StmtList ! MacroError` return is refused even earlier,
  at `the return type is not a native ctype` — a fallible sum-typed OK
  half is not classified as a native ctype at all today, independent of
  the boundary-copyable question.

Neither is `query_as`'s call to fix (a codegen-internals question, and
the boundary-copyable walk is already dense machinery from the JL-S1/
JL-S3 recursive-sum work). The shipped fix: the ENTIRE per-column
dispatch (the type-table `if`/`elif` chain, the `Nullable[int]`/`[float]`
mutate-then-assign shape) is built INLINE inside `query_as`'s own body —
which is fine, since `query_as` itself is `@macro`-tagged and dropped
before native lowering ever sees it — rather than factored into
`_column_read`/`_zero_value`/`_stmtlist_append` helpers as an earlier
draft of this slice had it. `queryas.velo`'s own comment on `query_as`
carries the full argument; `_NullableWitness` (a struct whose only field
is `Nullable[str]`, described in §8.2) is the one small helper-shaped
addition that remains, and it is a struct declaration, not a task.

**Consequence for future macro-codegen work**: a macro that needs to
factor its generated-body construction into reusable, testable pieces
cannot do so through ordinary tasks returning `ast.Expr`/`ast.Stmt` (or
any curated sum) once the calling program's OTHER code also touches an
unrelated generic — the failure is silent until exactly that combination
arises, which is why MC-S1's own probes (each testing ONE macro in
isolation) never saw it. Fixing `task_ret_cgproto_crosses_boundary_ok`
and the fallible-sum-return ctype gap to admit this shape (they are
compile-time-only values in this use, never actually crossing a runtime
task boundary) is named here as the shape of a future slice, not
designed or built by this one.

### 8.2 — a checker/codegen idempotency gap, harness-only

`velo_lang_codegen_c` is documented as "self-sufficient by contract" (its
own internal check re-verifies whatever the caller hands it), which is
why `main.c`'s `run_emit_c` and every hand tool call it directly with no
separate check step of their own — except `main.c`'s `lang_front_end`
DOES run one first regardless (`velo_lang_typecheck_types`/`_diags`,
"the RECORDING check … every backend runs" — its own comment), before
EVER calling a backend, VM or C. So in practice the CLI (and the four
`tools/` scripts and every ctest gate that shells out to the real binary)
always checks a program TWICE: once via `lang_front_end`, once again
inside the backend's own internal check.

For one narrow shape, checking ONCE and checking TWICE give DIFFERENT
verdicts. `_NullableWitness` (§8.1's companion: a struct whose sole field
is `Nullable[str]`, added so a caller whose row struct has no
`Nullable[T]` field still gives that generic-with-methods type a concrete
instantiation somewhere in the program — without it, `Nullable`'s methods
are "never used at a concrete instantiation", a hard compile error,
purely because `queryas.velo` itself `from nullable import Nullable`)
is native-lowering-CLEAN when the program is checked via
`velo_lang_typecheck_types` and THEN `velo_lang_codegen_c` (the CLI's own
sequence — verified with a standalone repro outside any test harness),
but native-lowering-DECLINED ("the C backend cannot natively compile this
program", no further detail in the plain `diag.msg`) when `velo_lang_
codegen_c` is the ONLY check the tree ever receives. `tests/unit/
test_lang_codegen.c`'s `emit_c_text`-based tests call `velo_lang_codegen_c`
directly on a freshly loaded, never-checked tree — exactly the shape that
exposes it — so `test_codegen_query_as_expands` and `test_codegen_query_
as_full_body` each PRIME the tree with the same `velo_lang_typecheck_
types` call `lang_front_end` makes (discarding the recorded types the
same way) before calling `emit_c_text`, with a comment at each call site
naming the finding.

**This is real but narrow, and does not threaten anything already
shipped**: the CLI, `tools/parity.sh`/`tools/parity-asan.sh`, and every
ctest gate that runs the built `velo` binary all check-then-codegen
already, so no user-facing path is affected — only a harness (this one)
that calls `velo_lang_codegen_c` in isolation can see it, and apparently
no case before this slice's `_NullableWitness` shape ever exercised the
"a generic-with-methods type's ONLY instantiation is an unconstructed
struct field, checked exactly once" combination. Root-causing the actual
non-idempotency (why a second, redundant check changes the native-
lowering verdict for this one shape) is a checker/codegen-internals
question this slice did not chase further; named here, and in `docs/
backlog.md`'s closing note on this entry, as a residue for whoever next
touches generic-instantiation collection or the boundary-copyable walk.
