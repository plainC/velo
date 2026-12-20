<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# A macro system for velo — design of record (census + DEC-MACRO-*)

## Current state (2026-10-10): SHIPPED (S1-S5, 2026-09-07); follow-up work landed since

**Status:** complete as a v1 epic, both backends. The doc's own STATUS block at
the top is the as-shipped scope record (narrower than the section 4 sketch).

**Landed slices (git log):**
- S1 `ddb6a5e7` curated `ast` stdlib module + astvalue marshaller
- S2 `88ca8970` template/quotation tier (@macro/@quote/@splice/@capture)
- S3 `7ad493bd` procedural tier (sub-VM, fuel/depth/count bounds, purity walk)
  + `24bdc6a1` (clang-analyzer guards from S3 TU growth)
- S4 `f3ca587b` item (declaration) macros
- S5 `ba11c513` docs/examples/epic close
- Design of record commit: `0fef0a2a`; procedural tier pulled in: `db7d5bb9`

**Extensions that superseded parts of the v1 scope (see doc's STATUS notes):**
- gitea #145 DEC-MACRO-11: bracket/call args bind like a call (defaults,
  keywords, variadic `*xs: Expr`) - `063ed1d6`
- Fallible `! MacroError`, StructDecl param, Nullable[T], item-macro bracket
  args: macro-hardening MHF-S1..S4 (`5f8aac7b`, `70cec316`, `602650ab`,
  `af4acc9b`) - see docs/macro-hardening-design.md
- gitea #69 JL-S4: DeclList/DeclNil/DeclCons/ParamList/FieldList removed;
  item macros return `List[TaskDecl]`
- Task item macros / @grad as macro / @elementwise: tensor macro epic
  (gitea #50 TM-S1..S7, e.g. `55276329`, `0d86d909`, `622855eb`)
- Diagnostics/hygiene fixes: #273 (`6d8b9318`, `2a992631`), #355
  (`3a43aa17`), #358 (`9d3e969e`), #404 (`a3cf2ff2`), #365 (`70f73e9b`,
  parameter scope chain in the item free-ref walk), #438 (the renamer, hole
  fill and template free-ref check respect a lambda's own parameters; `@for`
  variables renamed - see DEC-MACRO-5's "Parameters" bullet)
- Code moved: macro expansion now lives in `typecheck_macro.c` split out of
  typecheck.c (`0eec96f6`, gitea #327) - doc's typecheck.c anchors are stale.
- Purity routes closed (gitea #2138, security): see DEC-MACRO-7 point 3's
  "Enforcement" paragraph. A task taken as a value is walked like a call;
  the compile-time VM refuses every operation that leaves the program.
- `id()` refused at compile time (gitea #2141): a row whose result is an
  address, like one that leaves the program.
- A memory budget (gitea #2142): see DEC-MACRO-7 point 1's "Memory"
  paragraph. 256 MiB by default, `--macro-memory-mb` and the profile move
  it, never the program. A TEMPLATE macro is held to the same figure
  (gitea #2166): `macro_charge_clone` charges each clone it makes (the
  quotation per invocation, an argument per use, about 600 bytes a node)
  to the check's running total before the clone is made, since a template
  clones an argument once per use and its output is not bounded by the
  source. The total is shared with the procedural tier's output, per
  compile and cumulative over every macro; `--profile=default` or
  `--macro-memory-mb` lifts hardened's 64 MiB. A reference to a const is
  folded to a clone of its value, so `macro_charge_const_clone` charges that
  clone to the same total (gitea #2208): a const holding a large expression
  costs its size per reference.
  The same total holds each re-check of an omitted argument's default
  (`macro_charge_default_check`: task and method calls, and the struct fields
  a constructor leaves at their defaults) and each per-use copy of a
  refinement predicate or a tail call's default (`macro_charge_copy`)
  (gitea #2217).

**Open residue (named in the doc, status of each since: unverified):**
- Full referential transparency for FREE references (DEC-MACRO-5 half
  deferred); `$`/`${}` antiquote sugar not built; `--dump-expanded` not built.
- `@splice` only as redundant spelling of a hole; `expanded_from` note
  (DEC-MACRO-6 b) unbuilt as of the MHF doc.
- Item macros above `task`/`enum`, macros defining macros, pattern/type-
  position macros: deferred.
- Live-schema DB validation: out of scope (purity boundary).
- Procedural TaskDecl has no `doc` field (docstring NOTE on injected methods).

**Next slice reads:** the top STATUS block (as-shipped scope); "5. DEC-MACRO-*"
heading for the DEC being touched (DEC-MACRO-5 hygiene, -6 positions, -7
limits); "1.6 Staging"; "6. Open questions" (how each was settled). Section 4
sketch is NOT as shipped - do not trust it without the STATUS block.


**STATUS: SHIPPED (2026-09-07)** — the full 5-slice ladder landed, both
backends, all DEC-MACRO-\* as ruled. Per-slice hashes: **S1** `ddb6a5e7` (the
curated `ast` stdlib module + `astvalue.c` marshaller — reflect/reify,
`Opaque` default), **S2** `88ca8970` (the template/quotation tier: `@macro`/
`@quote`/`@splice`/`@capture`, hygienic `___X___` renaming, fold-away; both
backends' refusal arms landed in the same commit), **S3** `7ad493bd` (the
procedural compile-time-function tier: the non-parking sub-VM, fuel/depth/
count bounds, the purity walk) + `24bdc6a1` (a same-day follow-up guarding 4
clang-analyzer findings the slice's TU growth surfaced — unrelated to macro
logic), **S4** `f3ca587b` (item/declaration macros — the `@derive`
generalization, struct-method injection), **S5** = this docs/examples/
epic-close pass. `docs/lang/naming.md` R20–R23 record every new name: R20 the
`ast` module and its curated types, R21 `@macro`/`@quote`/`@splice`/
`@capture`, R22 `VELO_CONFIG_MACRO_FUEL` — **the only new `config.h`
constant**; the depth/count bounds are the `typecheck.c`-local
`VELO_LANG_MACRO_MAX_DEPTH`/`VELO_LANG_MACRO_MAX_EXPANSIONS`, not `config.h`
entries, and R22 says so — and R23 the item-macro `TaskDecl`/`StructDecl`/
`Param`/`ParamList`/`Field`/`FieldList`/`DeclNil`/`DeclCons`/`DeclList` (a
general `Decl` sum stays a RESERVED name per R23, not a shipped type).
**`ParamList`/`FieldList`/`DeclNil`/`DeclCons`/`DeclList` are since REMOVED
(gitea #69 JL-S4, docs/lang/naming.md's own REMOVED annotation on R23) —
`Param`/`Field` are now curated as `List[Param]`/`List[Field]`, and an item
macro returns `List[TaskDecl]` directly; `Decl` stays reserved, unaffected.**

**v1 scope AS ACTUALLY SHIPPED (narrower than this doc's §4 sketch in
several places, each verified against the shipped code, not just the commit
message):**

- A **procedural** macro's parameter and return types must be exactly one of
  the two curated SUM types, `Expr` or `Stmt` — not a narrower member
  (`Ident`, `Call`, …) directly, and **not a `List[Expr]`/variadic
  parameter** (S3) — so §4's own flagship sketch,
  `task sum_all(xs: List[Expr]) -> Expr ! MacroError`, is doubly unshippable
  as written: neither the `List[Expr]` parameter nor the `! MacroError`
  signature exists. **BOTH halves have since landed: `! MacroError` in macro
  hardening MHF-S1 (DEC-MHF-5), and the variadic in gitea #145
  (DEC-MACRO-11 below) — spelled `*xs: Expr`, the ordinary velo variadic,
  whose value inside the body IS the `List[Expr]` this paragraph said did
  not exist. §4's sketch now compiles as written apart from that one
  spelling.** A fallible macro signature is **not implemented** at
  all: an internal fault inside a macro body surfaces as an ordinary (less
  specific) compile error via the sub-VM's own status, not as a caught
  `MacroError` the macro raised itself — `MacroError` exists in `ast.velo`
  (S1) but nothing in S2–S4 raises or catches one yet.
- **`@splice` ships only as an explicit, redundant spelling of a hole**
  inside a `@quote` (`@splice(x)` and bare `x` mean the same thing for a
  parameter `x`) — VERIFIED against `typecheck.c`'s `macro_hole_fill`: it
  accepts `@splice` only where its one argument is a bare identifier naming
  a macro parameter, and its own error text for anything else says the
  antiquote-of-a-computed-fragment shape "needs the procedural macro tier …
  not implemented yet." That shape was never built, in EITHER tier — a
  procedural macro's own code may not invoke any `@`-form at all
  (`error_macro_invokes_macro_rejected`), so `@quote(@splice(acc) + …)` for
  a macro-computed `acc` is unshippable in both directions this doc
  originally sketched it for on §4's `sum_all` line.
- An **item** macro must take `StructDecl` as its first parameter and return
  `DeclList` (never a general `List[Decl]` — no such generic exists).
  **CORRECTED (gitea #69 JL-S4, docs/json-lowering-design.md DEC-JL-5(c)):
  the return type is now `List[TaskDecl]` — `DeclList`/`DeclNil`/`DeclCons`
  are REMOVED, not aliased (the self-recursive `List[<sum>]` lowering gap
  the whole Nil/Cons family worked around is fixed; a general `Decl` sum
  remains unspent, per this bullet's own "no such generic exists" and this
  doc's R23 census).**
  **CORRECTED (macro hardening MHF-S4, docs/macro-hardening-design.md
  DEC-MHF-4)**: a PROCEDURAL item macro's further parameters are now `Expr`,
  bound from bracket arguments at the invocation (`@name[a, b] struct S`);
  an arity or kind mismatch (a keyword or function-type bracket element) is
  refused by name. A TEMPLATE item macro (`@quote: def ...:`) still refuses
  bracket arguments outright — its quote cannot name one — so
  `error_macro_item_bracket_args` (this doc's original S4 pin, the v1
  blanket refusal) now pins that narrower, template-only case rather than
  every item macro as originally shipped. It injects methods onto the
  decorated `struct` only. Item macros
  above a `task` or `enum`, a macro that replaces a top-level declaration
  outright, a macro that itself defines a `@macro`, and pattern-/
  type-position macros are all **deferred**, not designed further here (§5
  DEC-MACRO-6 already named this as the intended order).
- **A procedurally-constructed `TaskDecl` has no `doc` field** — `ast.velo`'s
  `TaskDecl` struct carries none, and `astvalue.c`'s `reify_taskdecl` mints
  the node via `calloc` and never sets `doc`, so a macro author has no way
  to give an injected method a docstring (it prints an ordinary "no
  docstring" NOTE every time). The template shape (`@quote: def …`) is
  unaffected — a docstring written as the quoted method's first statement
  round-trips through the ordinary parser path. See `docs/backlog.md`'s
  "Dogfood finding, S5" and `examples/macro_item.velo`, which shows both.
- **Full referential transparency for free references is deferred** — v1
  ships DEC-MACRO-5's cheaper "detect and refuse a would-be capture or a
  missing import" half only; resolving every free name in the macro's own
  defining module regardless of the use site needs the `ident_mod` +
  `mono_clone`-style scope exemption DEC-5 sketched and did not build.
- **The `$`/`${}` antiquote sugar was not added** — `@splice(...)` is the
  only spelling; DEC-MACRO-2 left the door open if verbosity proved real,
  and it did not come up while writing S5's examples.
- **The gitea #39 `query_as` driving example was NOT implemented by S1–S5**
  (it served its designed purpose — validating the model end-to-end on
  paper and pulling the procedural tier into v1 — but no `query_as` macro,
  Velo SQL parser, or `pq` integration was written here). **It WAS built
  afterward, in macro hardening's MHF-S5** (`docs/macro-hardening-
  design.md`), as `src/velo/lang/stdlib/queryas.velo` — narrower than the
  step-5 sketch below: MHF-S5 found a NEW macro-system capability gap (no
  shared binding available to a procedural macro's output, no curated
  `Fail` statement) blocking the full fetch-and-map body, reported per the
  dogfood policy rather than worked around, so the shipped `@query_as`
  performs the compile-time SQL+field validation (steps 1-4 below) and
  returns the validated `pq.exec_params(...)` call rather than a fully
  row-mapped struct. See `docs/macro-hardening-design.md`'s "MHF-S5 — as
  actually shipped" section for the full finding (plus a SEPARATE, more
  severe, already-fixed compiler defect it also surfaced).
- **Live-schema DB validation** (SQLx-style `DATABASE_URL` checking) remains
  explicitly out of scope, per the ruling above — it needs a trusted
  build-time-effect escape from the purity boundary that does not exist.

Every codegen-parity pin named in §7's table is a `# @case` in
`tests/lang_cases/codegen/` (12 cases, `macro_*`) and 17 negative
`error_macro_*` cases in `tests/lang_cases/typecheck.velo`, covering every
shipped shape (template fold-away, hygiene coexistence, procedural
branching, item-macro injection, item+`@derive` composition, item-macro
hygiene across a re-homed module) — but not every pin §7's table originally
sketched shipped in the shape it named: `sum_all`-over-`List[Expr]` and a
`--why-not-native`-named-declining-expansion case do not exist (the
parameter shape they needed was never built), and item-macro "check-twice
idempotence" is exercised structurally (`program->flag`) rather than by a
dedicated `@case`. S5 adds three more end-to-end example programs under
`examples/` (`macro_template.velo`, `macro_procedural.velo`,
`macro_item.velo`), each verified `tools/parity.sh`-clean (VM==native) and
required by the `examples_lower_natively` gate to emit native C — the same
guarantee every other example in the tree carries.

---

**STATUS (superseded above): RULED (user 2026-09-07)** — ALL DEC-MACRO-\*
ACCEPTED AS RECOMMENDED; this is the design of record. Model C (a hygienic,
front-end-expanded
generalization of the `@` meta layer, over a curated versioned `ast` sum type).
v1 SCOPE (updated by the user 2026-09-07 after testing the design against gitea
#39): the PROCEDURAL TIER IS PULLED INTO v1 and gitea #39 `query_as` is the
DRIVING EXAMPLE. Ladder: S1 (the `ast` module + marshalling) → S2
(template/quotation tier + hygiene) → **S3 (procedural compile-time-function
tier + fuel + purity — the VM-in-checker slice, now in v1)** → then the #39
`query_as` macro as the flagship end-to-end proof (see the "Driving example"
section at the end of this doc), plus item macros (S4) and docs (S5).
**#39's compile-time SQL checking is ruled SYNTACTIC + FIELD-MATCH (a Velo SQL
parser run in the macro): validate syntax (catch `SELECTi`), match SELECTed
column names against the struct's fields, check `$N` against the arg count — ALL
at compile time, NO database, so DEC-MACRO-7's no-compile-time-IO purity
boundary is UNCHANGED.** Live-schema validation (SQLx-style `DATABASE_URL`)
is explicitly OUT of v1 (it would need a trusted-build-effect escape to the
purity boundary — a separate future ruling). Implementation is a second lane
alongside the GI residue; S2–S4 touch `typecheck.c` heavily, so they serialize
with each other and MUST NOT overlap the queued #66/#68 typecheck.c slices. S1
is parallel-safe (a new stdlib module + one marshalling file).**

This document does three things, in order: (§1–§2) a census of the
compile-time metaprogramming velo ALREADY has, anchored to the tree at
`9edece91`, because the whole argument rests on it; (§3) an evaluation of
three macro-system models against velo's invariants; (§4–§6) the decisions,
each with a recommendation and the alternatives it rejects. Every anchor is
`file:line` against `9edece91`; where a claim could not be verified it says
so.

---

## 0. The one-paragraph recommendation

Velo already has a macro system's *bottom half*: a `@` meta layer whose forms
are folded away in the front end so that no backend ever sees them
(`@if`/`@for`/`@typeof`/`@typename`/`@sizeof`/`@field` — §1.2), an AST
synthesizer that injects generated methods and tasks
(`@derive`/`@grad`/refinement ctors — §1.3), a name-minting substrate whose
freshness is *unforgeable by the lexer* (§1.4), and a two-stage pass structure
that already separates "synthesize declarations before Pass 1" from
"consult types after the fixpoint" (§1.6). What it lacks is the *top half*:
a way for the PROGRAM, rather than `meta.c`'s table, to define a `@` form.
The recommendation (DEC-MACRO-1) is therefore **model C**: a hygienic,
front-end-expanded macro system that is the generalization of the `@`
layer — a macro is a task decorated `@macro` whose parameters and result are
values of a curated `ast` sum type; it is invoked exactly as every `@` form
already is (`@name(args)` in expression/statement position, `@name[args]`
above a declaration), its body is either a single quotation (the
declarative tier) or ordinary velo code run at compile time on the VM's
existing non-parking sub-VM (the procedural tier), and its result is
spliced into the tree with fresh, joint-spelled binder names — after which
it is gone, exactly as an `@if` is gone today. Neither a Rust token stream
nor a Lean-style elaborator: velo's parser is hand-written with a fixed
grammar (§3), and both of those models fork a compilation stage velo has
deliberately kept singular.

---

## 1. Census — what exists today

### 1.1 The `@` meta layer: one table, two forms, three positions

The whole `@` surface is ONE table, `g_attrs`, `src/velo/lang/meta.c:150-348`
(28 rows; count macro at `:349`). A row is a `meta_attr_t` (`meta.c:85-117`):
`name`, `form` (`META_DECORATOR` / `META_ACTION`, `:56-57`), a `positions`
bitmask (`META_POS_MODULE|TASK|TOPLEVEL|EXPR|STRUCT|ENUM`, `:64-70`), arity,
`string_args`, a `severity`, a `checked` bit (`:101`), and optional kwarg
key tables. Exactly one row is `checked`: `compile_assert` (`meta.c:288-289`).

**The parser tells the two forms apart on one line** — `parser.c:3889`:

    n->flag = check(p, VELO_TOK_LPAREN); /* '(' => an invocation */

and routes the node by that bit at `parser.c:4967`
(`meta->flag ? &n->actions : &metas`): a decorator lands in the following
declaration's `metas` (`parser.c:5020`), an action in the PROGRAM's `actions`
(`ast.h:830`). `VELO_AST_META` (`ast.h:100-109`) carries `text`=name and
`items`=args (positional then `VELO_AST_KWARG`). The documented rule
(`docs/lang/ref-05-arrayt-dense-numeric-storage-unboxed.md:196-211`): `[…]` is the compile-time bracket, `(…)` is
the call; an invocation in statement position is an *action* (effect only),
in expression/type position a *compile-time expression* that is **replaced
by its value**.

**Positions today.** `@if`/`@elif`/`@else` and `@for` are the ONLY `@` forms
that are statements (`parser.c:3154-3158`; nodes `VELO_AST_META_IF`
`ast.h:166`, `VELO_AST_META_FOR` `ast.h:177`). **There is no top-level
`@if`** — `parse_program` (`parser.c:4899`) admits a module attribute, an
action, or a decorator that must be followed by `task`/`async`/`struct`/
`enum` (`parser.c:4982-4998`). An unknown `@name` is an error on every
backend, since the pass runs inside the shared type check
(`lang/ref-05-arrayt-dense-numeric-storage-unboxed.md:451-456`; `check_attr` `meta.c:614-650`). **A user-defined `@`
form is therefore an ERROR today** — the gap this design fills.

Two passes bracket the check: actions fire FIRST
(`velo_lang_meta_actions`, called `typecheck.c:28618`, before any
declaration is checked; also per file in the loader, `loader.c:320`) and the
decorator pass runs LAST (`velo_lang_meta_check`, `typecheck.c:29533`).

### 1.2 The load-bearing invariant: "no backend ever sees a meta node" — and exactly how it is kept

Every meta form that evaluates to a piece of the program is **rewritten in
place** by the checker, and the subtree it replaced is **orphaned, never
freed**, onto `program->owned` (`ast.h:872-887`; `velo_ast_own` `ast.c:428`),
because a recorded `rtype` or a deferred check may still point into it
(`typecheck.c:15708-15712`). The sites, each the template for a macro
expander:

| Form | Fold site | What is overwritten | Old subtree |
|---|---|---|---|
| `@if` chain | `expand_meta_if` `typecheck.c:17712-17762`; arm chosen by `live_arm` `:17680-17697` | the ENCLOSING block's `items` — the live arm's statements are `memmove`d in (`:17738-17744`), the `@if` node is removed | `velo_ast_own(...node)` `:17757` |
| `@for f in @fields(T)` | `expand_meta_for` `:17869-18110`; per-field clone + `subst_loop_var` (`:17834-17855`, IDENT→STRING **textual** substitution) / `subst_loop_type` (`:17773-17825`) | block `items`, same splice | orphaned `:18100-18104` |
| `@typename(x)` | `check_meta_expr` `:16877-16911` | `kind=STRING`, `text` interned via **`velo_ast_own_text`** (`:16897-16898`) | args orphaned via `meta_orphan_args` `:15713-15726` |
| `@typeof`/`@field_type`/`@return_type` | `meta_spell_type` `:15949-15992` | `kind/items/a/text` adopted from `type_to_annotation` | args orphaned; the spelled *shell* freed `:15988-15990` |
| `@has_field`/`@has_method`/`@is_function`/`@has_signature` | `:16829-16875` | `kind=BOOL`, `flag=v` | orphaned |
| `@sizeof(T)` | `:16798-16827` | `kind=INT`, interned digits; a `size_pin` receipt the C backend turns into `_Static_assert` (`ast.h:889-910`) | orphaned |
| `@field(x, f)` | `meta_field_value` `:17291-17390` | `kind=ATTR`, `a=recv`, interned name, `aux` annotated | name arg orphaned |
| `const` reference | `fold_const_ref` `:6161`, whole-struct move `:6215` + `velo_ast_stamp_position` | the IDENT becomes the literal | — |

The backends keep only the *statement* forms' refusal arms — VM
`compiler.c:4829/4839` ("reached the VM unexpanded"), C gate
`codegen_gate.c:5351/5361` (`CG_DECLINE`, "a gate that let this through would
be a segfault, not an error"). **`VELO_AST_META` itself has no arm in any
backend** (grep over `src/` outside typecheck/parser/meta/ast finds none) —
the fold is the only guard. That is the discipline a macro expander inherits:
*it must leave no macro node anywhere, in any position, and the backends'
refusal arms for the new statement-form nodes are mandatory* (§6, DEC-9).

**Two subtleties that constrain a macro expander directly:**

1. **One AST is routinely checked TWICE.** Both backends re-run
   `velo_lang_typecheck_types` on the PROGRAM node (`vm.c:7526`,
   `codegen.c:24971`; contract `typecheck.h:18-24`), and the driver checks
   first (`main.c:894-897`). Every fold is therefore either *structurally
   absent* the second time (the `@if` node is gone) or *guarded by
   declaration* (`program->flag` gates monomorphization AND the synthesis
   band, `typecheck.c:28832/28840/28848/29403`; the `derived` bit
   `ast.h:617` makes `@derive` idempotent). A macro that injects a
   declaration needs the same bit; one that splices statements is gone after
   the first check.
2. **The provisional pass must neither mutate nor guess.** Pass 1.5's quiet
   return-type inference (`typecheck.c:29198-29240`) meets an `@if` and must
   NOT splice (`:18117-18138`); `@for` likewise declines and marks the return
   unresolved (`:18164-18168`). A macro invocation met under `tc->quiet` has
   to take the same posture (DEC-8).

### 1.3 AST synthesis already exists — `@derive` is a proto-macro

`derive_inject(sdecl, method)` — `typecheck.c:22033-22044` — sets
`method->derived = true`, mints a `VELO_AST_BLOCK` methods container into
**`STRUCT_DECL.b`** if absent, and appends. Four synthesizers feed it
(`synthesize_str_method` `:22481`, `_eq_` `:22646`, `_hash_` `:22847`,
`_iter_` `:23326` with eight traversal shapes), driven by
`synthesize_derived_methods` `:26424`, called ONCE at `:28833` inside the
`!program->flag` guard. The enum `@derive[name]` target instead appends a
hidden TASK to the PROGRAM (`synthesize_enum_name_task` `:23952`). A
sibling pass lives in the same pre-Pass-1 band: `mint_ctor_pass` `:28841`
(refinement `.of` + invariant ctors). (A THIRD sibling pass,
`synthesize_grad_tasks` `:28849` — the C `@grad` builtin, using the same
`derived` bit for idempotence, `:28520` — lived here too until gitea #50
TM-S7/DEC-TM-9 deleted it once `stdlib/autograd.velo`'s `@grad` MACRO
reached full parity with it; `@grad` is now an ordinary item macro,
processed by the item-macro synthesis band this doc's §1.3 also covers,
not a fourth hand-written pass of its own. Line numbers above are as of
this doc's own SHIPPED snapshot and have since drifted with unrelated
edits, same as elsewhere in this doc.)

How it builds: **by hand, never by parsing** — `typecheck.c:21693` "built
here (not parsed) so every synthesized lexeme is interned". `derive_node`
(`:21710`) is `calloc` + `kind` + `line/col` + **`aux = -1`** + `mod_id`
copied from the decl; `derive_named` (`:21732`), `derive_string` (`:~21874`,
interns via `velo_ast_own_text`), `derive_method_call` (`:22167`), and a
NULL-propagating, ownership-taking statement-combinator family
(`:22045-22056`). Positions: every synthesized node carries the
**decorator's** line/col (`:21694`: "an error in the generated body then
points at the `@derive`, not at line 1"). The `@derive[str]` vs hand-written
`__str__` seam is a hard error, not an override (`:22489-22494`); a derived
`__eq__` beside a hand-written `__hash__` is likewise refused (`:26473`).

The parser has its own desugars: f-strings (§1.5), destructuring
(`desugar_unpack` `parser.c:1908`, mints `unpack___I___<n>`), `yield from`
(`:2115`), `with <file>` (`:2824`). The checker rewrites `==` on `__eq__`
structs (`rewrite_eq_dispatch` `:21753`), `for x in <struct>` to `__iter__()`
(`:8231`), `+=` to `__add__` (`:13290`), multi-target `for` (`:~15060`, mints
`funpack___I___<n>`), and the parallel-for desugar (`desugar_parallel_for`
`:24669`, mints five names). **Fifteen AST→AST rewrites exist; every one is a
hand-built C function.** A macro system lets the next one be written in velo.

### 1.4 Name minting + the hygiene substrate: names ARE the identity

**Resolution is by name string in all three consumers, and no node carries a
binder identity.** The checker's `sym_find` (`typecheck.c:5384-5389`) is a
reverse-linear `memcmp` over one flat array with snapshot/restore scoping
(`sym_snap` `:5796`); the VM's `local_get` (`compiler.c:746-758`) is one slot
per name per function, typed by the FIRST binding (`:843-845`); the C
backend's `cg_alloc_bind` (`codegen_alloc.c:93`) keys on name bytes and
disambiguates same-named bindings only by *declared C identity*
(`local_decl_represents` `codegen.c:6739`; ordinal ≥2 spells `x___R___2`,
`codegen_alloc.c:160-168`). `VELO_AST_IDENT` is `text=identifier` and nothing
else (`ast.h:209`); the node struct (`ast.h:557-913`) has **no `decl`, `ref`
or `sym` field** — only `aux` (an int annotation) and `rtype`.

What makes freshness *safe* is that a minted name is **unforgeable**: every
front-end name joins two halves with a joint built from `___`, and the LEXER
refuses `___` in a user identifier (`lexer.c:463`; rationale
`mangle.h:11-37`). The joints in use (`mangle.h:130-165`): `___M___` module,
`___G___` generic (`max[int]` → `max___G___int`, `typecheck.c:18607-18608`),
`___I___` internal (every temp: `funpack___I___<n>`, `__pfor___I___<n>`,
`<Decl>___I___<role><mod>` via `derived_task_lex` `:2961`), `___R___`
rebind, `___S___` member. Monomorphization mints the clone name with
`velo_ast_own_text` (`:18640-18641`), keeps the WRITTEN spelling in
`src_name` (`ast.h:665`) — read by `decl_name` (`:6990`: "every diagnostic
goes through here, because an internal name in an error message is an error
message about the wrong program"), the VM (`compiler.c:5125`) and codegen's
decline messages (`codegen.c:11913`) — and **retargets a call site by
overwriting the callee IDENT's lexeme** (`retarget_calls` `:19073-19074`),
there being no pointer to repoint. The `mono_clone` bit exempts a clone from
the import scope (`velo_ast_visible_from` `ast.c:519-529`: "its name is the
front end's, in no module's source").

**Consequence for hygiene:** "fresh identity per expansion" in velo does not
mean a Scheme-style syntax object or a Lean-style macro scope — there is no
identity to attach one to. It means *alpha-renaming every binder a template
introduces to a joint-spelled name* (`tmp` → `tmp___X___<n>`), which
`sym_find`, `local_get` and `cg_alloc_bind` then keep apart from any user
`tmp` by construction, with the written name retained for diagnostics the
way `src_name` is. That is cheaper than the classical mechanisms and — for
BINDERS — exactly as strong. For FREE references it is weaker; §5 DEC-5 says
what v1 promises there.

### 1.5 Position stamping — one position per node, no origin

A node carries `line`/`col` only (`ast.h:559-560`); the file is derived from
`mod_id` → `program->mod_paths[]` (`ast.h:869`, filled `loader.c:997-1000`),
and `mod_id` is stamped on DECLARATIONS, fields and methods — **not on the
nodes inside a body** (`typecheck.c:2093-2120`: "THE NODE'S OWN `mod_id` IS
NOT ENOUGH … `cur_mod` is what covers those"; the fail-module rule `:2121`).
A diagnostic carries its own `path` (`diag.h:72`, `velo_lang_diag_add_in`
`:123`).

`velo_ast_stamp_position` (`ast.c:720-734`) overwrites `line`/`col` on a
whole subtree (recursing `a/b/c/items`, NOT `metas`/`actions`/`result_type`)
and is **destructive** — the sub-lex coordinates it replaces are not kept. It
has three callers, though its doc claims two (`ast.h:1033`): the f-string
desugar (`parser.c:929`, after `velo_lexer_run` + a stack-local `parse_expr`
over a synthesized buffer, `parser.c:888-901`; the "line 1" rationale
`parser.c:920-928`, pinned by `test_lang_typecheck.c:3166`), the const fold
(`typecheck.c:6215`, the ONLY caller that also stamps `mod_id`, `:6214`), and
the refinement-predicate splice (`:13916`). **There is no "expanded-from"
position, no macro context, no second coordinate anywhere** (confirmed by
grep). A macro expander must stamp the invocation's position onto every
template-authored node (spliced argument nodes keep their own real
positions), and a two-level "at use site L, in expansion of `m` defined at
M:L'" note needs a field that does not exist yet (DEC-6).

### 1.6 Staging — the pass structure, and where an expansion can run

The loader walks imports depth-first in *import order* (`loader.c:10-12`,
register-before-walk `:342`), so `mod_id` is registration order, not
topological; `merge_program` (`loader.c:483`) keeps declarations by whitelist
(`:495-502`, `:552`: "a new declaration kind is dropped SILENTLY until…"),
stamps `mod_id` for every module (`:568`), BORROWS the main module's `metas`
(`:524-530`), carries only *checked* actions (`:924-929`), and runs NO type
check per module — the merged program is checked once, in the driver
(`main.c:922`). Scope has one copy, `velo_ast_visible_from`
(`ast.c:515-581`). **There is no define-before-use for declarations**: Pass 0
collects types (`typecheck.c:28645`), Pass 1 signatures (`:28860`, forward
refs OK), Pass 1.5 infers returns to a fixpoint regardless of order
(`:29198-29201`).

The order that matters for a macro (all `typecheck.c`):

| Stage | Line | Runs |
|---|---|---|
| actions | 28618 | `@compile_error` & co. fire |
| Pass 0 | 28645-28723 | struct/protocol/enum/sum/refine/const tables (sized `ndecls = program->items.count` at `:28640` — the refine-ctor table already documents a 3× growth factor, `:28725`) |
| **synthesis band** (guarded `!program->flag`) | 28833 / 28841 (+ the item-macro band, gitea #50 TM-S3/S7 — `@grad` moved here, TM-S7/DEC-TM-9, when the C builtin at the former `:28849` was deleted) | `@derive` methods, refinement ctors, item macros (incl. `@grad`) — declarations APPENDED before Pass 1 so their signatures are collected with everyone's (`:25095`) |
| Pass 1 | 28860 | task signatures |
| Pass 1.5 | 29198-29240 | quiet fixpoint; must not mutate |
| `@compile_assert` | 29284 | after the fixpoint, before bodies (`:29279-29283`) |
| Pass 2 | 29287 | bodies — **`@if`/`@for` fold here**, in `check_block` (`:18154`, `:18176`) |
| Pass 2b | 29390-29509 | monomorphize, retarget, `drop_generics` `:19374`; then `program->flag = true` |
| decorators | 29533 | `velo_lang_meta_check` |

**The tension a macro tier must respect:** a macro that PRODUCES a
declaration must run in the synthesis band (pre-Pass-1) and therefore cannot
consult types — precisely `@derive`'s posture, which reads only the decl's
own fields; a macro that CONSULTS types (its argument's `@typeof`) can run
only after the fixpoint, in Pass 2, where `@if` folds. Today's answer to the
same tension is the two-tier split already in place, and DEC-6 keeps it.

### 1.7 The compile-time evaluator today — and the VM seam a procedural tier would use

**What folds at compile time is tiny and closed.** `fold_meta_cond`
(`typecheck.c:17428`; contract `:17393-17398`) accepts a bool literal, the
bool-valued `@` predicates, `not`/`and`/`or` (short-circuit, `:17479-17484`),
a constant-int comparison through `try_fold_int` (`:16516`: `@sizeof`, INT
literals, unary `-`, `+ - * // %`; **no IDENT arm** `:16556`), and a
`@typeof`-operand `==`/`!=` (`meta_cmp_operand` `:17419-17425` deliberately
excludes a bare ident — `:17408-17417` records why: `@if range == File` once
folded silently to false). A `const` name does NOT fold in a condition
(`lang/ref-05-arrayt-dense-numeric-storage-unboxed.md:321-323`). Strings do not fold. Refinement predicates are
RUNTIME guards (pattern→capture+guard, `:14128-14134`). Enum ordinals are
computed by the parser from literals only (`parser.c:4465-4509`). **There is
no `velo_lang_eval_expr`** and no expression evaluator beyond this.

So a procedural macro body — `match` over an AST value, loops, list-building,
string ops — cannot run on the checker's folder. Three ways to run it:

- **A new AST-walking interpreter in the checker.** Rejected outright: velo
  already retired its original evaluator precisely to have one VM and one C
  backend (`docs/lang/README.md`, CLAUDE.md "coherence, no cross-runtime forks"); a
  third evaluator that must agree with the VM on every builtin is the fork.
- **`velo_lang_run_vm`** (`vm.h:195`). Runs a named task without `main`
  (`vm.c:7197/7234`) but boots a scheduler AND an engine per call
  (`vm.c:7321`, `:7392`) and restricts the entry to module 0 (`:7231`) — too
  heavy per invocation, and the engine is exactly what a pure evaluator must
  not need.
- **The non-parking sub-VM** — the recommended seam. `velo_lang_compile_task`
  + `velo_lang_vm_exec` (`vm.h:44/60`; `vm.c:5979-5980`: "no program table …
  no engine — so a `sleep` cannot park and is a clean error") is the
  engine-less synchronous path but takes no arguments and resolves no user
  calls (`compiler.c:4956-4957`). The dunder sub-VM is the fuller precedent:
  `vm_render_struct`/`vm_str_struct` run a METHOD chunk of a full compiled
  program in a fresh `vm_state_t` with `sub.no_park = true` (`vm.c:5748`,
  `:5861`, `:5934`; the flag `:257`, enforced `:4182` and `:5586`; refusal
  text "`__str__` may not suspend (sleep/await/spawn)" `:5885`); generators
  use it too (`:1895`). **A compile-time evaluator is that sub-VM over a
  compiled macro sub-program, plus two things it lacks:** a per-instruction
  fuel counter (there is NONE — `coop_budget` `vm.c:211` is charged only at
  `VELO_OP_COOP_TICK`, `:4906-4919`; `VELO_VM_MAX_FRAMES` 1 000 000 `:134`
  bounds depth only; `VELO_CONFIG_SLICE_BUDGET_NS` `config.h:171` merely
  LOGS, `scheduler.c:1261-1285`), and a purity gate (DEC-7). Externness has
  no flag — it is `decl->b == NULL` plus a `metas` scan through
  `velo_lang_meta_extern`/`_is_native`/`_is_coroutine_extern`
  (`compiler.c:5713-5715`, `typecheck.c:20805-20819`).

### 1.8 The AST zoo — 68 kinds, unstable, and what a value type may expose

`velo_ast_kind_t` (`ast.h:34-295`) has **68 kinds**: 14 declaration-ish
(PROGRAM…BLOCK), 24 statements (LET…EXPR_STMT, incl. the three META kinds and
PATTERN/MATCH_CASE), 9 atoms (IDENT…NONE), 16 expressions (BINARY…
COMPREHENSION), 5 error-model/invariant kinds. Patterns are ONE kind with a
sub-kind in `aux` (`velo_ast_pat_kind_t`, 8 values); calls carry a
checker-written `velo_ast_call_kind_t` in `aux` (`ast.h:370-488`, ~50
values). The node is one struct with overloaded slots — `a/b/c/items/text/op/
flag/aux` mean different things per kind (`ast.h:32-33` legend; e.g.
`INDEX.items` is the checker-erased explicit-instantiation shell,
`STRUCT_DECL.a` is an INVARIANT node that never appears in `items`) — plus
~35 further fields, of which `rtype`, `widen_float`, `derived`, `mono_clone`,
`src_name`, `prog_owned` are checker-written and `mod_id`/`import_from`/
`mod_doc`/`mod_dep`/`mod_paths` loader-written.

**Stability: none.** `include/velo/lang/ast.h` has 109 commits in its
90-day life (its entire history), ~40 of them adding enumerators; five node
FIELDS (`is_parallel`, `pfor_spawn`, `result_name/_len`, `result_type`,
`label/_len`) landed in the four days before this census. **There is no
`velo_ast_new`** (the constructor is `static new_node` in `parser.c:250-263`,
the one place that sets `aux = -1`; the checker's own synthesis sites
`calloc` and, at `typecheck.c:15846/16979/21712`, do NOT set it — a latent
`VELO_AST_CALL_USER_TASK` (=0) default), **no walk/visitor helper** (every
consumer hand-rolls its recursion), **no unparser**, and `velo_ast_dump`
(`ast.h:1158`) is "not a stable interface" and names ~55 of 68 kinds
(`ast.c:736-843`). `velofmt` is token-driven (`apps-velo/velofmt.velo:3-8`)
and parses nothing. Exposing `velo_ast_node_t` to user code would freeze a
struct that changes weekly; DEC-4 exposes a *curated* surface instead, with
the raw node reachable only through ONE marshalling file.

### 1.9 Two facts from the wider tree that the design leans on

- **A recursive sum type with sum-typed and `List[sum]`-typed struct fields
  is representable AND lowers natively as of today** (LG-S5 `b201be9b`,
  LG-S6 `ac0fb99c`; `docs/lowering-gaps-design.md:3,76`; `lang/ref-09-id-object-identity.md:335`).
  `json.velo` went flat because that was false when it was written
  (`src/velo/lang/stdlib/json.velo:9-18`, citing `codegen.c:7171/11836`); an
  `ast` module need not. (The `ast` module runs only at compile time on the
  VM in any case — but a stdlib module that declined natively would trip the
  lowering gates the moment an example imported it.)
- **Naming freeze.** `docs/lang/naming.md` R5 (attributes: lowercase,
  predicates `is_`/`has_`; "g_attrs is the gate"), R2 (types CapWords), R4
  (enum members ALL_CAPS), R9 (modules lowercase single words), R10
  (keywords: lexer-enforced; new keywords are the costliest class). None of
  `macro`, `quote`, `splice`, `ast` collides with a token, an attribute or a
  stdlib module today (`emit` IS taken — `stdlib/emit.velo`). Reviewer item 17
  (`.claude/agents/velo-reviewer.md:147`) enforces an R-entry before a new
  name ships. A stdlib module is an X-macro row (`src/velo/lang/stdlib.c:44`).

---

## 2. What velo's `@` layer IS, in macro-system terms

Read against the literature, the existing layer is a **type-directed template
instantiation system with a closed set of templates**: its compile-time value
domain is {types, field names, bools, ints}; its templates (`@if`, `@for`,
`@derive`) are C code; its "expansion" is in-place rewriting with orphaning.
It has the folding discipline, the idempotence discipline, the interning
discipline, the position discipline and the unforgeable-name discipline that
a macro system needs — every one learned from a bug and recorded in the tree.
It lacks: (1) user-defined templates, (2) AST as a first-class compile-time
value, (3) a way to run user code at compile time. A macro system that adds
exactly those three, on top of the disciplines already there, extends the
paradigm; one that introduces a token stream, a syntax-object type, or a new
grammar stage forks it.

---

## 3. Three models against velo's invariants

| Invariant / cost | **A — Rust-style token stream + proc macros** | **B — Lean 4 (Syntax + elaborator + user-extensible grammar)** | **C — restricted-AST quasiquote, front-end-expanded (RECOMMENDED)** |
|---|---|---|---|
| **No boxing / fully static** (CLAUDE.md) | A `TokenStream` is an untyped sequence; a proc macro reparses by hand. Statically typed, but the AST is *reconstructed* per macro — the type system never sees it | `Syntax` is a dynamically-shaped tree (kind + children + atoms); `Expr` is typed but only after elaboration | The AST value is a velo **sum type over structs** — `match Call(callee, args)` is ordinary no-boxing velo. Strong fit; the compile-time program is checked by the same checker |
| **Two backends, one checker; expansion folded away** | Fits (expansion is before both backends) — but the reparse of a macro's OUTPUT tokens is a SECOND parser entry the front end does not have (§1.5: the only sub-parse is f-strings, and it is `static`) | Elaboration produces typed core terms *instead of* the checker — the checker would either be replaced or run twice on different representations | Expansion produces ordinary `velo_ast_node_t` subtrees BEFORE Pass 2 finishes; the backends' contract (§1.2) is unchanged; the same parity gates pin it |
| **Coherence, no forks** (CLAUDE.md, `feedback_coherent_no_forks`) | Introduces a token-level stage velo has no other consumer for; a second "what is a fragment" notion beside the AST | Introduces an elaborator (a third evaluator beside VM and codegen) and a user-extensible parser velo's hand-written `parser.c` (5 124 lines, fixed grammar) cannot host without a rewrite | Extends `g_attrs`'s two forms, the fold-in-place discipline, `derived`/`prog_owned`/`owned_texts`, the `___` joints, the non-parking sub-VM. Every mechanism has a precedent in the tree |
| **Hygiene** | Rust's `macro_rules!` has mixed-site hygiene; proc macros are unhygienic by default (`Span::mixed_site` opt-in) | Full: macro scopes on every identifier — but that needs an identity on every name node, which velo has none of (§1.4) | Binders: hygienic by construction (joint-spelled rename; unforgeable). Free references: detected-and-refused when captured (§5). Weaker than Lean, stronger than Rust proc macros, and it costs zero new node fields |
| **Diagnostics on expansion errors** | Spans survive on tokens; velo tokens carry line/col but the AST does not keep tokens after parse | Excellent — `Syntax` keeps source info and the elaborator threads it | Use-site stamp for template nodes (§1.5 precedent), real positions for spliced args; "in expansion of" needs ONE new field (DEC-6 option b) — the honest cost |
| **Implementation cost given the hand-written parser** | Needs: a token-list value type, a re-entrant public sub-parser, span plumbing. Medium-high; and velo has no other consumer for tokens-as-values (`velofmt` reads the scanner, not a token *value*) | Needs: a grammar-extension mechanism in a recursive-descent parser with context-sensitive keywords (`where`, `as`, `parallel`), an elaborator, a `Syntax` type. Out of reach without a parser overhaul — which itself argues against B | Needs: an `ast` stdlib module + ONE marshalling file (reflect/reify), two parser arms (`@quote` block/expr, `@splice`), the expander in `typecheck.c`, a fuel counter and purity gate on the sub-VM. Medium; every piece is Sonnet-sized (§7) |
| **Where it is weaker** | Anything-goes output: a macro can emit tokens no rule anticipated — maximal power | Grammar extension — DSLs with new syntax. Genuinely out of scope for C | **A macro cannot introduce new syntax**: it takes velo expressions/statements/declarations and returns velo AST. A `@sql("select …")` DSL is a *string* argument the macro parses in velo at compile time — possible (the procedural tier runs velo), but the parse is the macro's own |

The verdict is C, and the honest costs of C are three: (1) the AST-as-value
marshalling layer is new C that must track a header changing weekly (bounded
to one file, DEC-4); (2) referential transparency for FREE names in a
template is detection-based in v1, not construction-based (DEC-5); (3)
"in expansion of" diagnostics need a new node field (DEC-6).

---

## 4. The recommended surface, concretely

All spellings here are DEC-10's proposals, pending R-entries.

```python
"""A module that defines and uses macros."""
from ast import Expr, Stmt, Ident, Binary, BinOp, MacroError   # the curated AST

@macro
task swap(a: Ident, b: Ident) -> Stmt:
    """Swap two locals. A TEMPLATE macro: the body is one quotation."""
    return @quote:
        tmp = a          # `tmp` is template-bound: renamed tmp___X___<n> per expansion
        a = b            # `a`, `b` name parameters: HOLES, replaced by the arguments
        b = tmp

@macro
task sum_all(xs: List[Expr]) -> Expr ! MacroError:
    """Fold `sum_all(e0, e1, …)` into `e0 + e1 + …`. A PROCEDURAL macro."""
    if len(xs) == 0:
        fail MacroError(msg="sum_all needs at least one operand")
    mut acc: Expr = xs[0]
    for e in xs[1:]:
        acc = Binary(op=BinOp.ADD, lhs=acc, rhs=e)   # or: @quote(@splice(acc) + @splice(e))
    return acc

task main() -> int:
    """Entry."""
    mut x: int = 1
    mut y: int = 2
    @swap(x, y)                      # statement position: an ACTION producing a Stmt
    return @sum_all(x, y, 40)        # expression position: replaced by `x + y + 40`
```

What each line rests on:

- `@macro` is a `g_attrs` DECORATOR row on a task (`META_POS_TASK`), like
  `@export`/`@priority` (`meta.c:325/179`). No grammar change.
- `@swap(x, y)` / `@sum_all(…)` are ordinary `@name(args)` invocations
  (`parser.c:3889`) — the parser already accepts ANY name; today the checker
  rejects an unknown one (`check_attr`). The change is a fall-through: **a
  `@` name not in `g_attrs` resolves to a `@macro` task visible from the
  current module** (`velo_ast_visible_from`; builtins always win, so a user
  macro cannot shadow `@typeof`).
- Statement position = the existing "action" slot with a *result* (a `Stmt`
  or `List[Stmt]` spliced into the block exactly as `expand_meta_if` splices
  a live arm); expression position = the existing "compile-time expression:
  replaced by its value" (`lang/ref-05-arrayt-dense-numeric-storage-unboxed.md:207-209`), the value now being an
  `Expr`.
- `@quote:` (block statement) and `@quote(expr)` (expression) are the two
  forms of ONE new statement/expression kind, parsed where `@if` is parsed
  (`parser.c:3154-3158` is the arm; `VELO_AST_META_QUOTE` the kind); inside a
  quotation, a bare identifier naming a **parameter of an `ast` type** is a
  hole (the `@for` loop-variable precedent, `subst_loop_var` — textual
  substitution of a name that the checker knows is a hole), and
  `@splice(expr)` is the explicit antiquote for a computed fragment.
- `MacroError` is an `error struct` in `ast`; a fallible macro (`-> Expr !
  MacroError`) that `fail`s has its `msg` reported at the invocation (or at
  `at:` a node it names) — the error model reused, no diagnostic API.

---

## 5. DEC-MACRO-* — the decisions

### DEC-MACRO-1 — the model

**Recommend C** (restricted-AST quasiquote, front-end-expanded, the `@`
layer's generalization). Rejected: **A** (token stream) — a second fragment
notion with no other consumer, a public sub-parser the front end does not
have, unhygienic by default; **B** (Lean) — needs an elaborator (a third
evaluator, the fork CLAUDE.md forbids) and grammar extension a hand-written
recursive-descent parser with context-sensitive keywords cannot host.
Grounds: §1.2 (the fold discipline is the expander), §1.7 (the sub-VM is the
evaluator), §3.

### DEC-MACRO-2 — the invocation and definition surface

**Recommend: extend the `@` forms; add zero keywords and zero tokens.**
Definition = `@macro` decorator on a task; invocation = the existing
`@name(args)` (expression/statement) and `@name[args]` (above a declaration,
DEC-6); quotation = `@quote:` / `@quote(…)`; antiquote = `@splice(…)`, with
parameter-named identifiers inside a quotation as implicit holes.
Rejected: (i) new keywords `macro`/`quote` + a `$x`/`${e}` splice token —
R10 makes a keyword the costliest name class (lexer-enforced, tombstoned
spellings), `$` is a new token with no precedent, and the `@`-only form is
what makes the system *read* as the meta layer it extends; `$` may return
later as pure lexer sugar for `@splice` if verbosity proves real (the
implicit-hole rule removes most of it); (ii) Rust-style `name!(…)` — same
objection, and `!` is the postfix try-propagate (`VELO_AST_TRYPROP`).
Cost acknowledged: `@quote(@splice(a) + @splice(b))` is verbose where a hole
is computed rather than a parameter.

### DEC-MACRO-3 — the tiers

**Recommend ONE mechanism shipped in TWO stages, not two mechanisms.** A
macro whose body is exactly `return @quote…` is the *template tier*: it needs
no evaluator — the expander clones the quotation, renames binders, fills
holes — and ships first (S2). Any other body is the *procedural tier*: run on
the compile-time sub-VM (S3). The template tier is a syntactic subset of the
procedural one, so nothing is unlearned when S3 lands. Rejected: a separate
`macro_rules!`-style multi-arm pattern→template language — `match` over the
`ast` sum type in a procedural body subsumes it with no second grammar.

### DEC-MACRO-4 — the AST-as-value type

**Recommend a CURATED, VERSIONED `ast` stdlib module** — velo structs and sum
types, never the raw `velo_ast_node_t`:

- v1 expression kinds: `Ident Int Float Str Bool NoneLit Binary Unary Call
  Attr Index ListLit TupleLit` + `Opaque`; statement kinds: `Let Assign
  ExprStmt Return If While For Block Pass` + `Opaque`; `Type` (name + args)
  as a leaf; `BinOp`/`UnOp` enums (R4 ALL_CAPS members); `type Expr = …`,
  `type Stmt = …`. **`Opaque` is the stability valve**: any node of a kind
  outside the curated set (or any kind added to `ast.h` later) reflects as
  an `Opaque` a macro may carry and splice but not inspect — so an `ast.h`
  addition never breaks a macro, and widening the curated set is additive.
- Declaration kinds (`TaskDecl`, `StructDecl`, `Param`, `Field`) arrive with
  item macros (S4).
- Fields a macro never sees: `rtype`, `aux`, `widen_float`, all checker- and
  loader-written state (§1.8). A macro operates on the PRE-CHECK shape.
- **ONE C file** (`src/velo/lang/astvalue.c`) owns both directions: *reflect*
  (node → velo value) and *reify* (velo value → node, minting nodes with
  `aux = -1`, interning lexemes with `velo_ast_own_text`, stamping
  positions). It is the only place that knows both zoos, so the weekly
  `ast.h` churn has one maintenance point; a kind it does not name reflects
  as `Opaque` by default rather than failing.
- Stability contract: the `ast` module's public rows are naming-freeze
  surface (R2/R4/R5) and documented by the `api_documented` gate like every
  stdlib row; removing or retyping a field is a breaking change to every
  macro and needs the "absolutely necessary" bar; adding is free.

Rejected: exposing `velo_ast_node_t` through an `@extern` handle (freezes a
weekly-changing struct; `text` is a non-terminated borrowed slice; the
overloaded `a/b/c` slots are unreadable without the per-kind legend); a
JSON-style flat node table (the reason `json.velo` is flat no longer holds,
§1.9, and a flat table makes `match Call(Ident(n), args)` impossible).

Marshalling mechanics (for the implementer, not a decision): *reflect* can be
done with NO C-side VM constructor by synthesizing the argument as a velo
struct-literal AST (`Binary(op=BinOp.ADD, lhs=Ident("x"), …)`) with the
existing `derive_*` combinators and compiling it into the macro
sub-program's entry — the same trick `@derive` uses to build code. *Reify*
needs a C reader over a VM struct value; the internal `vm_render_struct`
walk (`vm.c:5748`) is the shape, and this is S1's real work. Unverified: no
PUBLIC C API reads a VM struct's fields today (`struct.h:54` constructs;
`debuglang.h` reads scalar locals only).

### DEC-MACRO-5 — hygiene

**Recommend hygienic by default, with binder hygiene by CONSTRUCTION and
free-reference hygiene by DETECTION, plus one explicit capture escape:**

- **Binders.** Every name a quotation BINDS — the set `velo_ast_subtree_
  writes_name` defines (`ast.h:1119-1128`: LET, for/comprehension var,
  `except … as`, `select` capture, match capture, assignment to a bare
  IDENT) — is renamed on the template's clone, *before* holes are filled, to
  `<name>___X___<n>` (a NEW joint `VELO_MANGLE_JOINT_EXPANSION`, letter X;
  M/G/I/R/S are taken, `mangle.h:130-165`), with the written name kept for
  diagnostics via the `src_name` slot the way monomorphization does. Renamed
  binders are unforgeable (`lexer.c:463`), so `sym_find`/`local_get`/
  `cg_alloc_bind` keep them apart from user names with no new identity
  mechanism. Hole names are never binders (they are parameters), so
  `@splice(a) = tmp` assigns the USER's `a`. Order is load-bearing: rename
  first (every IDENT is template-authored then), splice second.
- **Parameters** (gitea #438). A lambda's (or a method's) own parameters
  are never renamed; they SCOPE their subtree instead (one predicate,
  `macro_node_binds_param` in typecheck_macro.c): the renamer stops at a node
  whose parameter rebinds the name, a bare IDENT such a parameter binds is
  never a hole nor a free reference, and a hole whose argument reads a name
  such a parameter binds is REFUSED (it would be captured). The `@for`
  variable is a binder and is renamed with its body's reads.
- **Free references** (a template naming a task/struct/const/builtin). v1
  promises: the name must resolve *at the use site* to the same global it
  resolves to at the definition site; the expander checks both scopes and
  REFUSES with a named error when (i) the use site has a LOCAL of that name
  (would-be capture) or (ii) the definition-site global is not visible from
  the use module (an import is missing — an actionable message). Never a
  silent mis-resolution. Full referential transparency (resolve in the
  macro's module regardless of the use site) is a follow-up that needs a
  per-IDENT "resolve in module N" annotation (`ident_mod`) plus a
  `mono_clone`-style scope exemption — deferred, not designed here.
- **Escape hatch — deliberate capture.** `@capture(name)` inside a quotation
  (an `@` expression form; the `datum->syntax` analogue) marks an identifier
  as USE-SITE: it is neither renamed nor hole-filled and resolves where it is
  spliced. The one legitimate use is anaphoric macros (`@with_it(…)` binding
  `it`); it is explicit so a reviewer sees it.

Rejected: unhygienic-by-default with opt-in freshness (the `@for` precedent
is textual, `typecheck.c:17827-17833`, and its "a binding declared IN the
body redeclares across iterations (an ordinary error)" is exactly the class
that becomes a silent capture once a template is written by someone other
than the compiler); syntax-object identities on every IDENT (no field to
hang one on, and three consumers resolve by name — §1.4).

### DEC-MACRO-6 — macro positions

**Recommend, in this order:** expression and statement macros (v1, S2/S3);
**item macros** = the `@derive` generalization (S4): `@name[args]` above a
`task`/`struct`/`enum` calls a `@macro` task whose first parameter is the
decorated `Decl` and whose result is `List[Decl]` that REPLACES it (return
the input to keep it; return it plus a synthesized method to extend it; the
injected declarations carry `derived`, run in the pre-Pass-1 band
§1.6, and therefore may not consult types — `@derive`'s posture exactly).
**Deferred:** pattern macros (`case @m(…):` — `VELO_AST_PATTERN`'s
`aux`-sub-kind representation would need its own curated surface), type
macros (`x: @m(…)` — `@typeof` shows the fold path exists, but a `Type`
value builder is S4+), and macro-defining macros (a macro whose OUTPUT
contains a `@macro` task).

Diagnostics inside an expansion — two options, recommend (b): (a) v1-cheap:
stamp the invocation position on every template-authored node (the f-string
rule, §1.5), spliced argument nodes keep their real positions — errors point
at the call, and the message names the macro; (b) add ONE node field,
`expanded_from` (line/col + the macro decl), set by the expander on
template-authored nodes, read by `tc_fail` to append "note: in expansion of
`swap` (m.velo:12)". (b) is the first origin coordinate in the tree; it is
also what makes a nested expansion debuggable. Ship (a) in S2, (b) in S3.

**Landed 2026-09-25 (gitea #273, then reviewed and corrected the same day):**
(b) shipped as described, but its FIRST cut also stopped stamping the call
position onto template-authored nodes' own `line`/`col` (reading (a) and (b)
as mutually exclusive) — measured to break every OTHER consumer of a node's
position that is not the checker: the codegen fault-site table, the VM's
position table (`velo_chunk_position`, so also the DAP debugger),
`--why-not-native`'s decline trace, and meta.c's deprecation warnings all
reported a runtime/tooling position against the TEMPLATE's line, a line
number in a macro library the caller's own file may not even be as long as.
The two are not actually exclusive: (a) and (b) both ship. A node's own
`line`/`col` are stamped to the call site exactly as (a) says (restoring the
pre-#273, every-consumer-but-the-checker behaviour), and TWO NEW fields,
`tmpl_line`/`tmpl_col`, carry the template's own position alongside
`expanded_from` for the checker's diagnostics ALONE to prefer. Frame
ownership also moved from a per-typecheck-call pool to the PROGRAM node's own
pool (alongside `owned_texts`/`size_pins`), freed only via
`velo_ast_free_expansions`/`velo_ast_free`: a `tc_t`-scoped pool is freed at
the end of ONE `typecheck_impl` call, but a tagged node's `expanded_from`
must stay valid across a LATER, separate check of the same tree
(`velo_lang_run_vm` then `velo_lang_codegen_c`, the pattern every
codegen-parity case runs) — confirmed as a real heap-use-after-free under
ASan on a macro whose expansion triggers a lint on a second check.

### DEC-MACRO-7 — compile-time evaluation limits

**Recommend three bounds, all new, all on the existing sub-VM:**

1. **Fuel.** An unconditional per-instruction decrement in the dispatch loop
   of a sub-VM running a macro (copy `VELO_OP_COOP_TICK`'s shape, `vm.c:4906-
   4919`, into the top of the loop under `vm->macro_fuel > 0`), default
   `VELO_CONFIG_MACRO_FUEL` = 1 000 000 steps per INVOCATION, exhaustion a
   compile error at the invocation ("macro `m` exceeded its step budget").
   The budget also grows by `VELO_CONFIG_MACRO_FUEL_PER_BYTE` (256) steps
   per byte of the string and bytes literals in the invocation's input (an
   item macro's: the declaration and its bracket arguments), so
   a macro that parses its literal scales with it (DEC-HTML-30).
   The existing `VELO_VM_MAX_FRAMES` bounds depth. The `timeout`-bounds-
   time-not-memory lesson (CLAUDE.md) says a wall clock is the wrong tool; a
   step count is deterministic and the same on every box.

   **Memory (gitea #2142).** Steps do NOT bound bytes: `s = s + s` doubles
   per step, so 40 steps ask for a terabyte. Each run therefore also has a
   byte budget, `VELO_CONFIG_MACRO_MEMORY_MB` (256 MiB) under the default
   profile, 64 under `hardened`, none under `trusted` (which drops
   defence-only bounds), and
   `--macro-memory-mb=N` (or `VELO_MACRO_MEMORY_MB`) over both; the program
   cannot move it. `velo_lang_macro_run` installs it as the THREAD BUDGET
   (`velo/memory_budget.h`, `velo_memory_budget_thread_swap`) from before
   its first allocation to its last instruction, chained to the running
   task's Domain budget if any. Two paths charge it: the counted arenas'
   chunk events (dict and set tables, list cells, the struct pool, and the
   frames' locals arena, counted under `compile_time`), through
   `velo_task_memory_budget_running`, which answers the thread budget
   first; and the `velo_memory_budget_malloc` family for the VM's malloc'd
   values a Domain budget does not count (strings, list objects and bodies,
   dict/set/range objects, Arrays, generator records, the operand stack and
   call frames, `join`'s scratch). A wrapper charges the request BEFORE it
   allocates, so one huge repetition is refused without being made, and
   settles to the allocator's block size (`malloc_usable_size`,
   `malloc_size`, `_msize`), the same figure its free credits back: what is
   counted is what is HELD, so a loop that allocates and rewinds runs as
   long as its fuel allows. A refused allocation fails the run like an
   out-of-memory, and the run's error names the budget: "macro 'm':
   compile-time evaluation exceeded its 256 MB memory budget". A parallel
   comprehension runs its chunks on the macro's own thread at compile time,
   so fuel and budget (both thread-local) cover them. The OUTPUT is
   bounded by the same figure: reify (`astvalue_reify.c`) builds one node
   per use of a value, so a value sharing a node (`x = Binary(ADD, x, x)`
   forty times is a few hundred bytes in the run) reifies to 2^40 nodes;
   each node, copied text and cloned `Opaque` subtree is counted
   (`reify_bytes`) against what is left of the budget across the whole
   check (`macro_reify_limit`), and a refusal ends the walk at once. The
   run's own values are still held while it reifies, so a compile's peak
   is up to twice the budget.
   Outside a macro run
   no thread budget is installed and each wrapper is malloc or free behind
   one branch. Pins: `test_tc_macro_memory_budget` (macro_memory.velo, a
   2 MiB budget) and the `macro_memory_*` rows of `system_misc`.
2. **Expansion bounds.** A macro's output may contain macro invocations
   (re-expanded); bound the DEPTH (default 64, the `TC_MAX_GROWTH_STEPS`
   precedent `typecheck.c:7154`) and the total expansion COUNT per program
   (default 100 000, the `TC_MAX_TASK_INSTS` precedent `:18956`).
3. **Purity.** A `@macro` task and every task it can reach may not: park
   (`sleep`/`await`/`spawn`/`with Domain`/`select` — already refused by
   `no_park`, `vm.c:257`), call an `@extern`/`@native`/coroutine-extern
   (`decl->b == NULL` + the three `meta.c` accessors; the checker walks the
   macro's call graph once and names the offending callee), or perform IO
   (`print`, `open`/`read`/`write`, sockets — refused by the same walk over
   builtin call kinds; compile-time output goes through `MacroError` and, if
   wanted later, an `ast.note(msg)` action). What IS allowed: every pure
   builtin (str/list/dict/set/int/float/format), calls to other `@macro` and
   ordinary pure tasks, `match`, loops, struct construction — ordinary velo.

   **Enforcement (gitea #2138).** Two layers. The static walk
   (`macro_purity_violation`, `typecheck_macro_procedural.c`) follows every
   task the macro's code names, called or taken as a value (`f = helper`,
   `f = lib.helper` through a module qualifier, a callback argument), and
   refuses a body-less one or a parking kind. The RUNTIME layer is the
   macro program's `compile_time` flag (`vm.h`): `vm_state_init` copies it
   into every VM over the program, so the macro run and each sub-VM it
   starts (a dunder `str()`, `==`, a set's hash reach; a parallel
   comprehension chunk) carry it, and each operation that leaves the
   program refuses before it acts, naming itself ("'fs.make_dir' cannot run
   at compile time"): `EXTERN_CALL`, `print`, file/socket/TLS IO,
   `sleep`, `spawn`, and `CALL_NATIVE` of a registry row that
   `velo_lang_native_compile_time_ok` refuses: one whose `uses` is not
   `none` or whose `touches` is not `none` (the gated classification,
   `native_uses_classified` / `native_touches_filled`), or whose result is
   an `address` (`id`, gitea #2141: a heap address spliced into the program
   would differ from build to build and leak the compiler's layout; a
   `@derive[iter]` traversal's visited set calls a hidden identity row
   instead, whose result is only compared, so a macro may still iterate a
   derived graph or an `html.Element`), so
   `exit`, `stdin`, `id`, the clock, entropy, the environment, logging and
   debugger state are refused, and `len`, the str methods and `math` are
   not. The static walk
   still refuses every body-less `@native` by name, pure rows included.
   Every other compile-time evaluator folds without running code:
   `@compile_assert` and `@if` conditions, `const` values and refinement
   predicates refuse a call.

Rejected: reusing `coop_budget` (charged on `coop` back-edges only — a
`while True: pass` never ticks it); a wall-clock deadline (nondeterministic
across the 4-core and 32-thread boxes, and the OOM lesson); no limit (a
runaway expansion inside the compiler is the 2026-08-14 emitter class with
`perf_smoke` as its only net).

### DEC-MACRO-8 — staging and cross-module behaviour

**Recommend:**

- A `@macro` task is a top-level declaration of any module, collected by
  Pass 1 like any task (no define-before-use at top level, §1.6); its
  VISIBILITY at an invocation is the ordinary import scope
  (`velo_ast_visible_from`), so `from m import swap` / `import m` +
  `@m.swap(…)` behave as for a task. Builtin `@` names always win.
- **Phase separation by construction:** before Pass 2, the expander builds
  the *macro sub-program* — the `@macro` tasks, their pure callees, and the
  `ast` module — checks it with a FRESH `tc` (no re-entrancy into the
  running check), compiles it ONCE (`velo_lang_compile_program`), and runs
  each invocation on a `no_park` sub-VM over that compiled program. Item
  macros (S4) run their invocations in the synthesis band; expression/
  statement macros run in Pass 2's `check_block`/`check_expr` where `@if`
  folds, so a macro argument's `@typeof` is answerable (deferred under
  `tc->quiet` exactly as `@if` is, §1.2 subtlety 2).
- After expansion, `@macro` tasks are DROPPED from `items` and orphaned onto
  `program->owned` (the `drop_generics` pattern, `typecheck.c:19374`), so no
  backend compiles a task over `ast` values it has no use for, and the
  `examples_lower_natively` gate is not asked to lower them. Idempotence on
  the check-twice path: dropped macros and gone invocations are structurally
  absent; injected declarations carry `derived`; the whole expander sits
  under the `!program->flag` guard for the item tier and is a no-op for the
  expression tier once no `@` invocation resolves to a macro.
- Cross-module: expansion runs on the MERGED program, so a macro defined in
  module 2 and invoked in module 0 sees one AST; its template's free names
  follow DEC-5. The loader's merge whitelist (`loader.c:552`) is unchanged —
  a `@macro` task IS a `TASK_DECL`.

Rejected: expanding in the loader per module (no type environment there,
§1.6; and it would need every module's macros to be self-contained);
expanding in the parser (no scope, no types — a token-stream model's home).

### DEC-MACRO-9 — the both-backends invariant

**Confirmed: expansion folds away entirely, and the existing net catches the
one leak.** After the check, no `VELO_AST_META_QUOTE`, no macro invocation,
no `@macro` task exists in the tree; the backends see ordinary nodes and
need only the two loud refusal arms per new statement kind
(`compiler.c:4829` / `codegen_gate.c:5351` patterns), which S2 adds in the
same commit as the kind. **The one place it can leak:** a macro whose OUTPUT
is a construct the native gate declines (a boxed shape, a `with <file>` in a
Domain, …). That is not a divergence — a decline is safe (`tools/parity.sh`
exit 3) — and it is visible: `--why-not-native` names the decline at the
stamped use-site line, and `examples_lower_natively` fails for any
`examples/*.velo` that hits it. A real divergence (VM and native disagree on
an expansion) is impossible unless the expansion itself differs between the
driver's check and the backend's re-check — which the idempotence rules in
DEC-8 forbid and a `codegen-parity` case per slice pins (§7). A second,
cheaper guard: the expander's output must pass the SAME checker as
hand-written code — there is no "trusted" fragment.

### DEC-MACRO-10 — naming freeze: every new name is an R-entry

Each of the following needs its ruling BEFORE it ships (naming.md:225;
reviewer item 17). Proposed, with the rule each follows:

| Surface | Proposed | Rule | Alternatives considered |
|---|---|---|---|
| definition decorator | `@macro` | R5 attribute, lowercase | `@comptime` (Zig — but velo's word for compile time is `@`), `@meta` |
| quotation | `@quote:` (block) / `@quote(e)` (expr) | R5; borrowed Lisp word stays solid (R3 spirit) | `@ast(...)`, `@syntax` |
| antiquote | `@splice(e)` | R5; "splice" is what `expand_meta_if` already calls the operation | `@unquote`, `@insert`, `$`/`${}` (new token, rejected for v1) |
| deliberate capture | `@capture(name)` | R5 | `@unhygienic`, `@bind` |
| the module | `ast` | R9 lowercase single word; free today | `syntax` (Lean's word; implies a token layer), `meta` (taken by the C file's name) |
| node structs | `Ident Int Float Str Bool NoneLit Binary Unary Call Attr Index ListLit TupleLit Let Assign ExprStmt Return If While For Block Pass Type Opaque` | R2 CapWords types | `None`/`List` are keywords/types — hence `NoneLit`/`ListLit` |
| sums | `Expr`, `Stmt`, (S4) `Decl` | R2 | — |
| enums | `BinOp`/`UnOp`, members `ADD SUB MUL DIV FLOORDIV MOD EQ NE LT LE GT GE AND OR NOT NEG …` | R4 ALL_CAPS | — |
| error | `MacroError(msg: str)` | error-model convention (`RefineError`, `JsonError`) | — |
| joint | `___X___` (`VELO_MANGLE_JOINT_EXPANSION`) | mangle.h joint convention; letter free | `___H___` (hygiene) |
| config | `VELO_CONFIG_MACRO_FUEL`, `VELO_CONFIG_MACRO_DEPTH`, `VELO_CONFIG_MACRO_EXPANSIONS` | config.h constant convention | — |
| CLI | `--dump-expanded` (print the post-expansion program, optional S5) | CLI x-macro convention | — |

`emit` is NOT available (taken). No keyword is proposed; if the user rules
for `$` sugar, it is a lexer token (R10 class) and a separate R-entry.

---

### DEC-MACRO-11 — bracket/call ARGUMENTS: defaults, keywords, variadics *(gitea #145, SHIPPED)*

**Ruled (user 2026-09-12): "fix the macro argument limitation. even C has
variadic arg macros."** A macro's parameter list is an ORDINARY TASK
PARAMETER LIST, and an invocation binds against it through the ORDINARY
CALL-BINDING RULE — `velo_ast_bind_call` (`src/velo/lang/ast_bind.c`), the same
function `check_task_sig_call`, the VM compiler and the codegen gate already
use. Not a second, macro-only binder: one rule, three readers.

**The grammar does not change.** `@name(a, b, k=v)` (expression/statement)
and `@name[a, b, k=v]` (item) already parse — the parser has always admitted
a keyword element in a bracket (the `@extern[header="…"]` shape); what
changed is that the checker now BINDS one instead of refusing it. A bare
`@name` above a declaration is exactly `@name[]`.

What a macro's parameters may now declare, past the decorated-declaration
parameter (item tier) or from the first parameter (expression/statement
tier):

| Shape | Spelling | Bound from |
|---|---|---|
| positional | `p: Expr` | the k-th positional argument |
| **defaulted** | `p: Expr = <syntax>` | the argument, else the default's own SYNTAX |
| **keyword** | any ordinary parameter | `@name[p=<expr>]`, by NAME |
| **keyword-only** | `*, p: Expr` | by name only |
| **variadic** | `*rest: Expr` (last) | every surplus positional, as `List[Expr]` |
| `**kwargs` | — | **REFUSED by name** |

**A DEFAULT IS SURFACE SYNTAX, NOT A VALUE — the one genuinely new
semantics here, and the only place this deviates from an ordinary call.** A
bracket argument is unevaluated syntax reflected into an `ast.Expr` and is
never resolved (`@grad[constants=[w, b]]` names nothing). A default is the
tokens an omitting invocation behaves *as if* it had written, so it goes
through the SAME `velo_astvalue_reflect_expr` call as a supplied argument —
which makes `@grad` and `@grad[constants=[]]` the same expansion **by
construction**, not by two code paths that agree today. Consequences, each
deliberate:

- such a default is **not type-checked against `Expr`** (`prefix: Expr = "<"`
  is legal, and `"<"` is not an `Expr` *value*) — exactly as a supplied
  bracket argument is not type-checked either;
- the rule is keyed on the PARAMETER'S TYPE (the curated `ast.Expr` sum),
  **never on the task's `@macro` decorator**, because
  `macro_strip_macro_meta` removes that decorator from the sub-program
  clone — which is the ONE program where a macro task's own signature is
  ever type-checked (found by probe, not by reading);
- an ORDINARY call (a macro task called from another macro's body, the
  `_ag_synthesize` shape) that would FALL BACK to such a default is
  **refused by name**. A default like `Ident("x")` is both a legal `Expr`
  value and legal syntax, so binding it as a value there would silently give
  that call a different argument from the one an omitting macro invocation
  gets. One predicate, `macro_syntax_default_param`, read at all three sites.

**The TEMPLATE tier gained defaults and keyword binding for free** — not
predicted by MHF-S4 — because `macro_hole_fill` now fills each hole from the
bound result rather than from the call's own argument list. It may NOT be
variadic: a quotation fills each hole with ONE expression and has no
splice-a-list form, so a `*rest` parameter is refused by name at the
invocation (the same signature stays legal for the procedural tier). Item
TEMPLATE macros still take no bracket arguments at all, unchanged from
DEC-MHF-4.

**`**kwargs` is refused, not deferred-by-accident**: a macro argument is a
piece of syntax, and there is no curated `Dict[str, Expr]` reflection for
unmatched keywords to land in. `*rest: Expr` is the supported collecting
shape.

**Rejected**: a macro-only binding order (positionals and keywords freely
mixed) — the conservative choice is to mirror ordinary calls exactly, so
there is one order to learn and one implementation to be wrong; a `$`-style
rest token (DEC-MACRO-2's own objection to new tokens); evaluating a default
as an `ast` VALUE in the macro's module (it needs a compile-time expression
evaluator that does not exist, and it would make the omitted and the
supplied case two different paths — the exact divergence this design avoids
by construction).

**Pins**: `macro_item_bracket_default`, `macro_item_bracket_keyword_vararg`
(variadic at 0/1/3), `macro_item_bracket_mixed_kw` (positional+keyword, two
keywords out of order, a keyword-only parameter) and
`macro_arg_default_keyword_vararg` (the expression and template tiers) in
`tests/lang_cases/codegen/`; eight refusals by name in
`tests/lang_cases/typecheck.velo` (`error_macro_item_bracket_*`,
`error_macro_template_vararg`,
`error_macro_syntax_default_ordinary_call`). Teeth: ignoring the keyword
NAME prints `}b{` for `{b}`; dropping the syntax-default rule makes the
defaulted case a type error; truncating the variadic to its first element
prints `c+a` for `c+a+b+c`.

## 6. Open questions the census could not settle (honest list)

**How each was actually settled, S1–S4 (added S5, 2026-09-07):**

1. **Reify's C reader — settled as neither sketched option.** `astvalue.c`
   lives inside `src/velo/lang/` itself, so it reads a struct value's fields
   directly off the internal representation (`value.as.strct->fields[i]`,
   `field_of()`) rather than adding a new PUBLIC VM API or routing through a
   velo-side flat-list encoder — the "no public API reads a VM struct value"
   fact held, but the constraint it was worried about (a stable public
   surface) never applied, since the reader is internal to the same module.
2. **Running a VM inside the checker — worked as designed.** S3 shipped a
   fresh `tc_t` checking the macro sub-program before Pass 2 with no
   reported re-entrancy corruption; the risk named here did not materialize
   into a defect during the slice or its review.
3. **Pass 0 table sizing — resolved by S4 shipping.** Item macros append
   declarations in the synthesis band; S4's commit landed without needing a
   redesign of the growth factor, following the refine-ctor 3× precedent
   this section named as the likely fix.
4. **`@typeof` of a macro argument — MOOTED by S3's own scope narrowing.**
   S3 restricted a procedural macro's parameter/return types to exactly
   `Expr` or `Stmt` (see the SHIPPED banner above), so the finer "reflect a
   resolved `Type` for an arbitrary curated member" question this item
   raised was never reached in v1 — it is now folded into the same deferred
   bucket as narrower curated-member parameters generally.
5. **Macros in the quiet pass — resolved, converges like `@for`.** The
   checker has an explicit quiet-pass SKIP posture for a macro invocation
   ("nothing was spliced" — `typecheck.c`'s `quiet` handling near the
   expander), matching the `@for` precedent this item predicted; no
   additional inference round was needed beyond what Pass 1.5's existing
   fixpoint already provides.

The original open-question text follows, unedited, as the record of what was
unknown before implementation:

1. **Reify's C reader.** No public API reads a VM struct value's fields from
   C; `vm_render_struct` is internal. S1 either exposes a minimal reader
   (`velo_lang_value_struct_field(value, i)`) or routes the macro's result
   through a velo-side encoder into a flat `List[int]`/`List[str]` pair the
   C side decodes (the `json.velo` shape, applied to the OUTPUT only). The
   first is cleaner; the second needs no new VM surface. Unverified which is
   cheaper until S1 probes it.
2. **Running a VM inside the checker.** The sub-VM needs `velo_lang_compile_
   program` on the macro sub-program, which itself calls the checker
   (`velo_lang_typecheck_types` inside `velo_lang_run_vm`, `vm.c:7526`). The
   design avoids re-entrancy by checking and compiling the sub-program with
   a fresh `tc` BEFORE the main Pass 2 — but `tc_t` is a large struct with
   global-ish counters (`funpack_seq`, `pfor_seq`); whether two `tc_t`s can
   coexist in one process without shared static state is unverified.
3. **Pass 0 table sizing.** Item macros append declarations after `ndecls`
   is fixed (`typecheck.c:28640`); the refine-ctor precedent grew the factor
   to 3× (`:28725`). An item macro can add N declarations — the tables must
   become growable or the band must run before sizing.
4. **`@typeof` of a macro ARGUMENT.** A procedural macro that wants its
   argument's type (`sum_all` choosing `+` vs `.__add__()`) needs the
   expander to hand it a `Type` value — which means checking the argument
   expression BEFORE expansion (fine in Pass 2) and reflecting a
   `velo_lang_type` into an `ast.Type`. Representable; scoped for S3, not
   designed here.
5. **Macros in the quiet pass.** An invocation inside an unannotated task
   body is met under `tc->quiet` (Pass 1.5) and must defer; if the macro's
   RESULT decides the task's return type, inference may need an extra round.
   The `@for` precedent (`:18164-18168`) says this converges; unverified for
   a macro whose expansion contains another invocation.

---

## 7. Slice ladder (conditional on the DECs ruling as recommended)

Five slices, each Sonnet-sized, each pinned on BOTH backends by a
`codegen-parity` case (the expansion is folded away, so a macro that expands
to a lowering construct must run VM==native). **S2, S3, S4 each touch
`typecheck.c` heavily and are SERIAL; S1 is parallel-safe against another
`typecheck.c` slice.**

| Slice | Delivers | Files | Pin |
|---|---|---|---|
| **S1 — `ast` value type + marshalling** | `src/velo/lang/stdlib/ast.velo` (structs, sums, enums, `MacroError`, docstrings for the `api_documented` gate); `src/velo/lang/astvalue.c` reflect/reify with `Opaque` default, `aux=-1`, `velo_ast_own_text`, position stamping; NO user surface yet | new `.c` + `.h`, stdlib, `src/CMakeLists.txt`; `vm.c`/`value.h` only if a struct-field reader is exposed (open q. 1) | unit test: reflect→reify round-trip is structurally identical over a corpus of `tests/lang_cases` expressions; a VM lang case that constructs `Binary(...)` values and matches them |
| **S2 — template tier** | `@macro` row; `@quote`/`@splice`/`@capture` parse (`VELO_AST_META_QUOTE`) + both backends' refusal arms in the SAME commit; `@`-name fall-through to visible `@macro` tasks; the expander for `return @quote…` bodies: clone, binder rename (`___X___`, `velo_ast_subtree_writes_name` set), hole fill, free-name detection, stamp, splice/replace, orphan; quiet-pass deferral; macro-task drop. Expression + statement positions | `parser.c`, `meta.c`, `typecheck.c` (heavy), `compiler.c` + `codegen_gate.c` (refusal arms), `mangle.h`, `ast.h` (one kind) | parity: `swap` (statement) + an expression template; a hygiene case where the template's `tmp` coexists with a user `tmp`; a would-be-capture case that must be REFUSED (a `@case` in `typecheck.velo`); `--why-not-native` names the stamped use-site line for a declining expansion; teeth: revert the rename and the hygiene case must fail |
| **S3 — procedural tier** | the macro sub-program (fresh-`tc` check + `velo_lang_compile_program`), the `no_park` sub-VM driver, per-invocation fuel + depth + count bounds, the purity walk, `MacroError` → diagnostic, argument `Type` reflection, `expanded_from` note (DEC-6 b) | `typecheck.c`, `vm.c`, `compiler.c`, `config.h`, `ast.h` (one field) | parity: `sum_all` unrolling a `List[Expr]`; a `while True` macro that must hit the fuel bound (a `@case` asserting the message); a macro calling `sleep`/an `@extern` must be refused BY NAME; teeth: neuter the fuel decrement and the bound case must hang-or-fail-differently (caged via `tools/teeth_run.sh`) |
| **S4 — item macros** | `@name[args]` above `task`/`struct`/`enum` → `Decl` in / `List[Decl]` out, in the synthesis band with `derived`; `Decl`/`TaskDecl`/`StructDecl`/`Param`/`Field` in `ast`; growable Pass 0 tables (open q. 3) | `typecheck.c` (band + tables), `meta.c` (position `META_POS_STRUCT|TASK|ENUM` for user macros), `stdlib/ast.velo` | parity: a user-written `@describe` deriving a `def describe(self) -> str` from the field list; check-twice idempotence (the VM-oracle-then-codegen path) pinned as a `@case`; a user `@derive`-alike beside a hand-written method must error like `@derive[str]` does |
| **S5 — docs + examples + closer** ✅ SHIPPED | `docs/lang/README.md` "Macros: user-defined `@` forms" section under the meta layer; `naming.md` R-entries (R20–R23, landed by S1–S4, not new here); three examples (`macro_template.velo`, `macro_procedural.velo`, `macro_item.velo` — MUST lower natively, the `examples_lower_natively` gate); `docs/macros-design.md` status flipped to SHIPPED with per-slice hashes and the as-shipped scope record; `docs/backlog.md` epic close + deferred follow-ups filed. `--dump-expanded` NOT built (no user asked for it; filed as a light follow-up, not a gap) | `docs/lang/README.md`, `docs/macros-design.md`, `docs/backlog.md`, `examples/` | all three examples pass `tools/parity.sh` (VM==native); `examples_lower_natively`'s native count grows by 3 (177→180 on this tree) |

Biggest/riskiest: **S3** (a VM inside the checker, three new bounds, and the
purity walk — the slice where open questions 2, 4 and 5 are settled by
measurement). **S1** carries the marshalling risk (open q. 1) but is
isolated. S2 is the largest `typecheck.c` diff and the one whose hygiene
claims need teeth-checks per DEC-5 rule.

---

## 8. Surprises from the census (for the orchestrator)

1. **The `@` layer already has THREE proto-macros beyond `@derive`:**
   `@for f in @fields(T)` is compile-time UNROLLING by clone+substitute
   (`expand_meta_for`), `@sizeof` folds with a receipt the C backend
   `_Static_assert`s (`size_pins`), and `@field(x, f)` folds to an ATTR. And
   `@for` is **deliberately textual/unhygienic** (`typecheck.c:17827-17833`,
   "Textual, like a macro: `@for` introduces no scope"). A hygienic macro
   tier will sit beside an unhygienic one; DEC-5 notes it, and `@for` should
   not be "fixed" — it is documented behaviour.
2. **"No backend ever sees a meta node" is kept by rewriting, not by
   filtering — and `VELO_AST_META` itself has no backend arm at all.** Only
   `META_IF`/`META_FOR` are refused loudly. A new statement-form node without
   its two refusal arms is the segfault class CLAUDE.md warns about; S2 must
   add them in the same commit as the kind.
3. **Hygiene in velo is a LEXER property.** The `___` reservation
   (`lexer.c:463`) is what makes every minted name unforgeable; no node has
   an identity. This makes binder hygiene nearly free and free-reference
   hygiene a detection problem — a different shape from every textbook
   design, and worth stating to the user as such.
4. **`ast.h` changes ~weekly** (109 commits in 90 days, five fields in four
   days). Any design that freezes it is dead on arrival; `Opaque` + one
   marshalling file is the only stable exposure.
5. **There is no top-level `@if`** — item macros would be the first
   declaration-level conditional synthesis a user can write.
6. **The checker's own synthesis has a latent `aux` bug**: three `calloc`
   sites (`typecheck.c:15846/16979/21712`) do not set `aux = -1`, leaving
   `VELO_AST_CALL_USER_TASK` (=0). Harmless where they are used; the reify
   path must not copy the pattern. Worth a separate one-line fix, unrelated
   to this epic.
7. **`velo_ast_stamp_position`'s doc is stale** ("Two callers" — there are
   three, `ast.h:1033`), and the const fold is the only caller that also
   stamps `mod_id` — a detail the expander must replicate for a template
   spliced into another module.
8. **The VM already has the compile-time evaluator's fence (`no_park`) but
   no fuel counter** — `coop_budget` is a fairness counter charged only on
   `coop` back-edges. Fuel is new code in the dispatch loop, not a knob.

---

## 9. Relation to other queued work

- **#66 named tuples / #68 enum methods / lowering gaps:** no overlap in
  mechanism; all touch `typecheck.c`, so the S2–S4 chain must not run
  concurrently with them (CLAUDE.md queue notes).
- **De-box (VM tagged union):** the procedural tier runs on the VM's boxed
  values by design — that is the VM's business, not the language's; the
  macro's OUTPUT is statically typed velo. No new boxed surface reaches a
  backend.
- **velofmt:** token-driven, so it reprints `@macro`/`@quote` for free once
  the tokens exist; `tools/velofmt_preserve.sh` pins it.
- **DAP/D3, GI, libpq:** untouched.

## Driving example — gitea #39 `query_as` (RULED into v1, 2026-09-07; VALIDATED ON PAPER by S1–S5, BUILT NARROW by macro hardening MHF-S5, step 5 CLOSED by macro codegen MC-S1+MC-S2, 2026-09-11 — see the note after steps 1-5 below)

The flagship that proves the whole system end-to-end: an SQLx-`query_as!`-style
DB macro, built as a STDLIB `@macro` on top of S1–S3 + the (complete) `pq`
module — NOT hardcoded into the language, which is the whole point of #39.

**Usage (what the user writes):**

```velo
struct Kayttaja:
    id: int
    nimi: str
    sähköposti: Nullable[str]  # a NULL-able column → nullable.Nullable[T]

task hae_kayttaja(pool: Conn, id: int) -> Kayttaja ! DbError:
    return @query_as(Kayttaja,
        "SELECT id, nimi, sähköposti FROM kayttajat WHERE id = $1",
        id).fetch_one()
```

**What `@query_as` does at expansion (procedural tier, S3):**
1. **Parse the SQL string at COMPILE TIME** with a Velo SQL parser (a
   sub-component — a small recursive-descent parser over the SELECT/params
   surface, written in velo, run in the macro body under the fuel budget). A
   mistyped `SELECTi` is a diagnostic **stamped at the string literal's source
   line** (the `expanded_from` / use-site stamp machinery), not a runtime
   surprise — this is the #39 headline property, achieved with NO database.
2. **Extract** the SELECTed column names (`id`, `nimi`, `sähköposti`) and the
   `$N` placeholder count (`1`).
3. **Reflect the struct** (`Kayttaja`'s fields + their types + nullability) via
   the `ast` module / the existing `@has_field`/`@field_type` machinery.
4. **Check at compile time (field-match, no DB — the ruled validation level):**
   the SELECTed column names match the struct's fields (by name); `$1` matches
   the one trailing argument. A `SELECT id, nmii` (typo) or a missing field is a
   compile error. NOT checked: column *type* vs field type (that needs a live
   schema — out of v1).
5. **Generate** (splice, hygienic): a `pq.exec_params(pool, <sql>, [str(id)])`
   call wrapped in a `.fetch_one()` that reads the single row, maps each column
   to its field (a `Nullable[T]` field reads `pq.is_null` → `Nullable(False,
   <T's zero>)`, else `Nullable(True, <the parsed value>)`; a plain field
   reads the value directly), builds and returns the `Kayttaja`, and threads
   `! DbError` on failure. (`Nullable[T]`, stdlib module `nullable` — velo has
   no language-level optional type; see docs/macro-hardening-design.md
   DEC-MHF-3.)

**AS ACTUALLY BUILT (macro hardening MHF-S5, then closed by macro codegen
MC-S1+MC-S2): steps 1-4 shipped exactly as above in MHF-S5; step 5 did
not at the time, and could not — MHF-S5 found this needed an `ast`
capability (a shared binding usable from a procedural macro's output, and
a curated `Fail` statement) the shipped macro system did not yet have,
reported per the dogfood policy rather than worked around. MC-S1 added
the two curated rows (`Stmt.Fail` + `Expr.Propagate`) and corrected the
"shared binding" half of the original finding (a procedural macro's
nested `Block` splice was never a lexical scope to begin with); MC-S2
then reshaped `query_as` into a STATEMENT macro (an added `err:
StructDecl` parameter, the shipped `-> Expr` form RETIRED outright per
the user's ruling) and used them to GENERATE step 5's full body.**
`@query_as(Row, Err, conn, sql, arg)` now runs the query, checks its
status and row count, reads and converts every column (`str`/`int`/
`float` and `Nullable` of those three — v1's own type-table boundary,
anything else a named `MacroError`), builds and returns the row struct,
and `fail`s `Err(...)` on any failure — see `src/velo/lang/stdlib/
queryas.velo`'s own docstring for the exact generated shape and
`docs/macro-codegen-design.md` for the full design (including two MC-S2
findings that design's own §8 records: an ordinary helper task cannot
RETURN a curated `ast` sum, so the per-column dispatch is built inline in
the macro's body; and a narrow checker/codegen idempotency gap, harness-
only, invisible to the real CLI). The signature also carries the fourth
parameter, `conn: Expr`, ahead of `sql` — the 3-parameter sketch above
has no way to name the connection the generated call must run on. What
the macro buys, in full: a `SELECTi` typo or a mismatched column name is
a compile error before the generated body ever runs — #39's own headline
property. See `docs/macro-hardening-design.md`'s "MHF-S5 — as actually
shipped" section for MHF-S5's own historical finding (plus a separate,
more severe, already-fixed compiler defect — an `aux`-field collision
between an ordinary struct method's dispatch index and a tensor builtin's
call kind — that the same
dogfood surfaced and MHF-S5 fixed outright) and
`src/velo/lang/stdlib/queryas.velo` / `examples/query_as_demo.velo` for the
shipped code.

**What this exercise validated about the design:** the model handles the
flagship use case cleanly as an ordinary stdlib macro (no language change), and
it surfaced the two rulings above (procedural tier into v1; syntactic+field-match
validation, purity boundary unchanged). **Prerequisite made explicit:** the Velo
SQL parser is its own sub-slice (or the first half of the `query_as` slice) —
a syntactic SELECT/params parser, not a full SQL engine; it only needs to reach
"is this well-formed, and what columns/params does it name".

## Addendum: an argument with an effect runs at most once (gitea #918)

Template holes are by-name, which ran an effectful argument once per read.
`typecheck_macro.c` `macro_bind_repeated_args` now binds such an argument to
a hygienic `mut` local ahead of a statement template when the hole is read
twice or in a repeating position; a hole read once stays substituted, keeping
its laziness. Refused where no local can stand in: an expression template (the
language has no let-expression), an assigned hole, an argument reading a
`@capture`d name. A procedural macro holds syntax, so this does not reach it.
A call to a builtin whose `velo_lang_native_t` row says `.pure` has no effect
(`velo_lang_native_is_pure`, read by `macro_call_is_pure`). A row is pure only
when it never parks, reads nothing but its arguments' current values and
returns an immutable value; a row with `.pure_unless_dunder` also needs no
struct or enum in the program to declare that dunder, because arguments are
unchecked at expansion. Such a call is re-read like `xs[0]`, so a template may
see a later value, as `len` of a channel shows.
The user-facing rule and the admitted set are in docs/lang/README.md.
