<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Macro-system hardening — design of record (census + DEC-MHF-*)

## Current state (2026-10-10): SHIPPED MHF-S1..S4; MHF-S5 shipped narrow, gap closed by macro-codegen

**Status:** complete. Design ruled (user 2026-09-07), all DEC-MHF-* accepted
as recommended. Fixes the three gitea #39 `query_as` dogfood gaps:
(1) struct reflection, (2) item-macro bracket args, (3) macro diagnostics.

**Landed slices (git log):**
- design of record `ada32e9b`; prerequisite sqlparse `92eb485e`
- MHF-S1 `5f8aac7b` fallible `-> Expr ! MacroError` (DEC-MHF-5)
- MHF-S2 `70cec316` `StructDecl` parameter for procedural macros (DEC-MHF-1/2)
- MHF-S3 `602650ab` `Nullable[T]` stdlib module, R25 (DEC-MHF-3)
- MHF-S4 `af4acc9b` item-macro bracket args (DEC-MHF-4)
- MHF-S5 `dd7cfd48` @query_as compile-time validation only + a compiler
  aux-field collision fix (not the full fetch-and-map body)
- The missing fetch-and-map half was closed by docs/macro-codegen-design.md
  (MC-S1 `253d1d13`, MC-S2 `80b1793a`).

**Open DEC items / residue:**
- All DEC-MHF-1..7 ruled; no open DEC. DEC-MHF-6 = naming-freeze entries
  (R-entries); DEC-MHF-7 = sequencing/risk.
- Residue filed to backlog (doc, MHF-S5 section): the `aux` field still shares
  struct index with `velo_ast_call_kind_t` at the write side
  (`annotate(node, si)`); only the four read-site defense closes it.
  Status since then: unverified.
- Section 4 open questions: generic-struct admission for reflection (Q2),
  `mod.Name` node shape (Q3), zero-arg generic `Nullable` constructor (Q4) -
  all marked "unverified" in the doc; Q1 settled (MacroError added).
- The precise-position follow-up shipped as `MacroError.pos:
  List[SourcePos]` (gitea #1133, the curated nodes' own optional-position
  idiom, not a separate `at`); `expanded_from` unbuilt per section 5; later
  position work: #273 `6d8b9318`, #358 `9d3e969e`.
- Note: the doc's file:line anchors are against HEAD `92eb485e` and are stale;
  macro expansion code has since moved to `typecheck_macro.c` (`0eec96f6`).

**Next slice reads:** "MHF-S5 - as actually shipped" (the top STATUS blocks are
partly superseded by it); then the specific "DEC-MHF-N" heading touched;
"1.1 The procedural sub-VM and the two-tc_t boundary" for any sub-VM change;
"4. Open questions". Also docs/macro-codegen-design.md for query_as body.


**STATUS: MHF-S1–S4 SHIPPED, MHF-S5 CLOSED WITH A REPORTED GAP (not the
`query_as` implementation this doc's slice ladder originally sketched) —
see the "MHF-S5 — as actually shipped" section below, added after the
slice ran.** The ladder's own S5 row expected `query_as` to generate the
FULL fetch-and-map runtime body; that half hit a NEW, separate
macro-system capability gap (no shared binding available to an
expression- or statement-position procedural macro, and no curated `Fail`
statement) discovered while building it, reported per the standing
dogfood policy rather than worked around. What DID ship: the compile-time
SQL + struct-field validation (steps 1-4 of the driving example) as a
real, working, pinned `@query_as` macro (`src/velo/lang/stdlib/
queryas.velo`) — the actual #39 headline property — plus an UNRELATED,
more severe compiler defect this dogfood also surfaced and which S5 fixed
outright (a segfault / wrong native-lowering decline, not a capability
question): see that section for both findings in full.

**STATUS (MHF-S1–S4): RULED (user 2026-09-07) — ALL DEC-MHF-\* ACCEPTED AS RECOMMENDED.**
Reflection (①) = `ast.StructDecl` as a procedural-macro parameter, resolved +
reflected by the OUTER checker before the sub-VM runs (no cross-`tc` channel);
diagnostics (③) = a fallible `-> Expr ! MacroError` return; bracket args (②) =
trailing `Expr` params (completeness — query_as uses the expr form). The census
found velo has NO optional type, needed for query_as's NULL columns: RULED to
add a stdlib generic **`Nullable[T]` (has_value/value) in a new `nullable`
module** (R25), NOT a language-level optional — `Optional` is RESERVED for a
possible future language-level type, do not spend it here. Fix ladder (single
lane): MHF-S1 fallible macros → MHF-S2 `StructDecl` params (the query_as
blocker) → MHF-S3 `Nullable[T]` → MHF-S4 bracket args → MHF-S5 resume query_as +
docs. Below is the design of record as authored; the rulings above govern.
Report-only design round; nothing here is implemented yet. Every anchor is
`file:line` against HEAD `92eb485e` (the `sqlparse` commit); paths are
relative to the repo root. Where a claim could not be verified it says
"unverified".

**What this closes.** The three gaps the gitea #39 `query_as` dogfood surfaced
(`docs/backlog.md:5465-5538`, "Dogfood finding, `query_as`"), which the user
ruled fixed — all three — with this design round for ①:

- ① a procedural macro cannot reflect a struct's fields given only the struct's
  NAME as a call argument (`query_as(Kayttaja, sql, id)`);
- ② an item macro cannot carry per-invocation arguments (`@name[args]` above
  a `struct` is refused by name);
- ③ a macro cannot raise a custom compile-time diagnostic — a rejection
  surfaces as `macro 'm': index out of range`, naming the accidental mechanism.

The shipped macro system (`docs/macros-design.md`, RULED + SHIPPED S1–S5) is
the design of record this one extends; nothing below reopens a DEC-MACRO-\*.

---

## 0. The one-paragraph recommendation

**Reflection is a PARAMETER TYPE, not a lookup call.** Admit `ast.StructDecl`
(R23, already shipped as the item-macro input shape) as a procedural macro's
parameter type in expression/statement position. At the invocation the checker
— which is already in Pass 2 with the use-site scope in hand — requires the
argument in that slot to NAME a visible struct, resolves it with the existing
`struct_lookup`, and reflects it through the existing `velo_astvalue_reflect_
structdecl` into the run's argument pools BEFORE the sub-VM starts. The sub-VM
never gains a pointer to the outer program or the outer `tc_t`; the two-`tc`
isolation S3 built is untouched, no purity carve-out is needed, no fuel is
spent, and every failure is an ordinary checker error stamped at the ARGUMENT.
Custom diagnostics come from the fallible signature DEC-MACRO-3 originally
sketched — `-> Expr ! MacroError` — which is nearly free because `fail` already
compiles to a plain `RETURN` whose error struct the checker can read from C.
Item-macro bracket args become trailing `Expr` parameters. One genuine
prerequisite the census found: **velo has no optional type at all**, so "a
`str?` field is a nullable column" is not expressible today; the recommendation
is a stdlib generic `Nullable[T]`, which reflects distinguishably with zero
marshaller change. Zero new `@` forms, zero new tokens, one new stdlib name.

---

## 1. Census — what exists today

### 1.1 The procedural sub-VM and the two-`tc_t` boundary (S3)

The whole procedural tier lives in `src/velo/lang/typecheck.c` (band header
`typecheck.c:17774`); there is no `macro*.c`.

- **State**: five fields on the OUTER `tc_t` — `typecheck.c:568-573`:
  `macro_subprogram` (a private AST clone), `macro_sub_types` (the clone's own
  type arena), `macro_sub_compiled` (a `velo_lang_program_t`),
  `macro_sub_decls` (the `ast` module's declarations, resolved BY NAME inside
  the clone), and the `built`/`ok` latches. Built lazily once per outer check
  on the first procedural invocation (`:18392-18402`, failure cached too);
  freed at the end of `velo_lang_typecheck_types` (`:32446-32450`).
- **What the clone holds** — `macro_build_subprogram`: every non-task
  top-level declaration UNCONDITIONALLY (`TASK_DECL | STRUCT_DECL |
  PROTOCOL_DECL | ENUM_DECL | SUM_DECL | REFINE_DECL | CONST_DECL`), every
  `IMPORT` node, plus only the REACHABLE tasks
  (`macro_collect_reachable_tasks`, cap 256, its call edges resolved in each
  walked declaration's own module). Each is `velo_ast_clone`d and keeps its
  module id, and the PROGRAM borrows the module path table, so the clone
  resolves every name in its own module's scope (gitea #1510; when this
  section was written the ids were flattened to module 0 and the imports
  dropped). **So a user's `struct Kayttaja` IS inside the
  sub-program, as an independent clone, but only as a declaration for the
  macro body's own type-check** — nothing hands it to the body as a value.
- **Why two `tc_t`s** — the comment at `typecheck.c:556-562`: the clone is
  "NEVER `program`'s own nodes, which this tc is still checking: two `tc_t`s
  annotating (rtype, monomorphization, retargeted call sites) the SAME AST is
  the aliasing hazard the design's open question 2 names". The sub `tc_t`
  lives on `velo_lang_typecheck_types`'s own stack (`:18438`) and is gone
  before the first invocation runs; only `macro_sub_types` and
  `macro_sub_compiled` survive.
- **What the sub-VM can reach**: nothing of the outer checker. `velo_lang_
  macro_run`'s inputs are `&tc->macro_sub_compiled`, a name, and a value array
  (`:18649-18651`); the run handle is literally `struct velo_lang_macro_run {
  vm_state_t vm; }` (`vm.c:6135-6137`); `vm_state_t` has no checker field.
  The ONLY channel that crosses the boundary is the `Opaque` handle — an
  `int64` index into a per-invocation borrowed-pointer registry
  (`velo_astvalue_ctx_t`, `astvalue.h:145-163`; `opaque_register`/`opaque_
  resolve` `astvalue.c:157-182`) that the VM cannot dereference and that is
  destroyed with the invocation (`:18613-18614` init, `:18672` fini).
- **Argument marshalling** (`:18613-18624`): a fresh `velo_astvalue_ctx_t`
  and three fresh pools (`spool`/`lpool`/`strpool`) per invocation; each
  argument goes through `velo_astvalue_reflect_expr` into a stack array of
  `VELO_LANG_MACRO_MAX_BINDERS` (64) values. A type-naming argument
  (`@m(Kayttaja, ...)`) is just `parse_call_arg` (`parser.c:4065-4067`) and
  reflects as **`Ident(name="Kayttaja")`** (`astvalue.c:597-607`) —
  indistinguishable from a variable reference. `macro_call_args_ok`
  (`:17247-17268`) checks arity and refuses kwargs; nothing checks a kind.
- **Signature narrowing** — `macro_procedural_shape_ok` `:17178-17201`: the
  return must pass `macro_ast_result_type_ok` (`:17072-17082`, bare `Expr` or
  `Stmt`) and every parameter `macro_ast_expr_type_ok` (`:17066`, bare
  `Expr`). This ONE function is where ① and ③ both meet the checker.
- **Result** (`:18662-18671`): read with `velo_lang_macro_run_result`, reified
  by `velo_astvalue_reify_expr`/`_stmt` anchored at `call`, THEN
  `velo_lang_macro_run_free` (the read-before-free contract, `vm.h:193-196`).
  Reified nodes are `calloc`ed with `line/col/mod_id` copied from the
  invocation (`mint`, `astvalue.c:994-1006`); an echoed `Opaque` keeps its own
  position (`clone_opaque_node` `:1034-1090`, `:1045-1047`).
- **Fuel/purity**: a thread-local step counter decremented per instruction
  (`vm.c:738-743`, `:2311-2321`; `VELO_CONFIG_MACRO_FUEL` `config.h:199-201`).
  Purity is a static walk at build time (`macro_check_purity` `:18025-18039`
  → `macro_purity_violation` `:17891`): parking node kinds (`:17806-17810`),
  a hardcoded 9-name IO list (`:17823-17836`), and **any body-less callee
  (`decl->b == NULL`, i.e. `@extern`/`@native`) refused** (`:17960-17968`,
  and by value `:17916-17933`). Runtime backstop: `no_park`/`no_extern`
  (`vm.c:6213-6214`). A new `@native` builtin is therefore refused by
  construction unless carved out.
- **The quiet pass**: an invocation met under `tc->quiet` (Pass 1.5) declines
  to expand and marks the return unresolved (`expand_macro_expr`
  `:18793-18799`; statement twin `:18899`) — the `@if`/`@for` discipline.

### 1.2 The existing reflection forms resolve at the macro's DEFINITION

`@has_field`/`@has_method`/`@field_type`/`@typeof`/`@typename` are
`META_ACTION, META_POS_EXPR` rows (`meta.c:250-267`). Their first argument is
a SYNTACTIC type: `fold_type_expr` (`typecheck.c:19275-19309`) accepts a META
type, a TYPE/FUNC_TYPE annotation, or an expression `expr_to_annotation`
(`:19237-19269`) can re-spell — a bare IDENT or `IDENT[one-arg]` only — and
resolves it through `ty_from_annotation_impl` → `struct_lookup`
(`:4856-4858`, `:2671-2680`, scope-filtered by `velo_ast_reachable_as`).
The second argument must be a source-level string literal (`:19441-19446`).

A `@macro` body is never checked in the outer program (Pass 1 skip
`:31726-31734`, Pass 2 skip `:32156`); it is checked ONCE, as an ordinary
task inside the sub-program's own `velo_lang_typecheck_types` (`:18438`,
comment `:18358-18361`: "Ordinary g_attrs forms (`@typeof`, `@sizeof`, …) are
unaffected — handled the normal way inside the sub-program's own check").
So every `@` form in a macro body folds at definition time, before any
invocation exists, and a parameter `cls: Expr` written as `@has_field(cls,
"id")` is re-spelled as a TYPE named `cls` and fails `struct_lookup` —
exactly the probe in `docs/backlog.md:5484-5486`. **There is no way to make
these forms accept a runtime value without making them something else.**

### 1.3 The `ast` module: what `StructDecl`/`Field` carry, and nullability

`src/velo/lang/stdlib/ast.velo` exports zero tasks and no name→declaration
lookup (a `lookup`/`resolve`/`decl_of` — not found). The relevant shapes:

- `Type` `:104-111` — `name: str`, `args: List[Type]`; syntactic, an ordinary
  recursive struct (lowers natively). Reflected by `reflect_type`
  (`astvalue.c:467-499`), which reads only `node->text` + `node->items`.
- `Field` `:368-377` — `name: str`, `type_ann: Type`; INPUT only, "its
  declared type, exactly as written -- never a resolved type".
- `StructDecl` `:395-407` — `name: str`, `fields: FieldList`; INPUT only,
  deliberately no methods. Reflected by `velo_astvalue_reflect_structdecl`
  (`astvalue.c:557-584`), fields by `reflect_field_list_from` (`:516-555`).
  The AST source is `VELO_AST_STRUCT_DECL` (`ast.h:41-50`: `text`=name,
  `items`=fields, `b`=methods) whose fields are `VELO_AST_FIELD` (`ast.h:116`:
  `text`=name, `a`=type — no default, no flag).
- `MacroError` `:447-451` — `error struct` with `msg: str`; declared (R20),
  never raised or caught (`docs/macros-design.md:33-37`).

**Nullability — the census's first surprise: velo has NO optional type.**
`ty_kind_t` (`typecheck.c:54-91`) has no `TY_OPTIONAL`; `type_t`
(`:99-180`) has no `optional`/`nullable` member; `parse_type`
(`parser.c:479-594`) has no `?` arm and the lexer has no `?` token; the
README never spells `str?`. Nullability exists only as "`None` fits any
struct/sum/protocol SLOT" (`typecheck.c:2603-2609`; `docs/lang/ref-09-id-object-identity.md:517`)
and the README already names the gap: "a bare `d.get(k)` returning `None`
waits on an optional/nullable-scalar type" (`lang/ref-08-deriveiter-a-derived-traversal.md:548`). So the driving
example's `sähköposti: str?` (`docs/macros-design.md:1002`) is not valid velo.
Two lossy corners of `reflect_type` worth knowing: a dotted `mod.Name` type
keeps its qualifier in the TYPE node's `a` (`parser.c:534-557`), which
`reflect_type` never reads — so `m.Pos` and `Pos` reflect identically; and a
`FUNC_TYPE`/`ERRUNION_TYPE` annotation has no `text` and reflects as
`name=""`.

The runtime half of NULL handling already exists: `pq.is_null`
(`src/velo/lang/stdlib/pq.velo:307`, over `PQgetisnull` `:146-147`).

### 1.4 Item macros (S4): the bracket-args refusal and its four coupled sites

- Parse: `parse_meta_call` `parser.c:4039-4080`; `n->flag = check(LPAREN)`
  (`:4053`, `(`=action, `[`=decorator); the `[args]` land in `n->items`
  (`:4065-4067`) as ordinary expressions, `VELO_AST_KWARG`s, or a
  `FUNC_TYPE`. Decorators attach to the struct at `parser.c:5187-5193`
  (`decl->metas`).
- The refusal: `synthesize_item_macros_one_struct` `typecheck.c:29342-29356`
  — `if (meta->items.count > 0)` → `"item macro '%.*s' takes no arguments
  (docs/macros-design.md DEC-MACRO-6) …"`. Pinned by
  `error_macro_item_bracket_args` (`tests/lang_cases/typecheck.velo:12007`).
- The invocation: `macro_item_expand_procedural` `:29184-29306` reflects the
  decorated struct (`:29205-29206`) and runs with a HARD-CODED arg count of
  `1` (`:29226-29228`); the signature contract is `macro_item_param_ok`
  `:17116-17130` ("exactly one parameter, typed `StructDecl`", via the
  structural `macro_ast_structdecl_type_ok` `:17090-17100`); the procedural
  return must be `DeclList` (`:29380-29388`, `macro_ast_decllist_type_ok`
  `:17104-17108`). **(gitea #69 JL-S4: `DeclList` is REMOVED; the return
  type is now `List[TaskDecl]`, checked structurally by the same-named
  `macro_ast_decllist_type_ok`. `FieldList` in this section is likewise
  gone — `StructDecl.fields` is now `List[Field]`.)**
- A TEMPLATE item macro clones its quote and passes the struct NOTHING
  (`:29101-29168`; doc `:29094-29099`: the quoted method "cannot reference
  the decorated struct at all").

### 1.5 Diagnostics: `@compile_error`, the diag layer, and what a macro fault becomes

- `@compile_error`/`_warning`/`_note` rows: `{META_ACTION, META_POS_TOPLEVEL,
  1, 1, string_args=true, severity}` (`meta.c:236-246`); `@compile_assert`
  `:303-308` (`.checked`). Position enum `META_POS_MODULE|TASK|TOPLEVEL|EXPR|
  STRUCT|ENUM` (`:63-71`) — no statement/body position. The rejection inside
  a body is `check_attr`'s position arm (`:659-663`, `"'@%s' cannot be used
  here: it belongs %s"`, hint `:428-430`). An action fires when READ — the
  front pass `velo_lang_meta_actions` (`:1942-1972`, called first thing at
  `typecheck.c:31452`) — and its argument is a string LITERAL.
- Diag API (`include/velo/lang/diag.h`): `velo_lang_diag_add(list, sev, code,
  line, col, fmt, …)` `:106-112` and `_add_in(list, path, …)` `:123-129` take
  RAW line/col; `tc_fail`/`tc_note` (`typecheck.c:2131-2180`, `:2192-2213`)
  are the node-anchored wrappers. `msg` is capped at `VELO_LANG_EVAL_ERROR_MAX`
  = 160 bytes (`value.h:275`, `:311`; truncation warning `typecheck.c:
  17920-17926`).
- **`expanded_from` was never built** (the census's second surprise). It
  exists only in prose (`docs/macros-design.md:728-731`, `:925`;
  `sqlparse.velo:101`). What shipped is DEC-MACRO-6's option (a): the
  template tier stamps the invocation position on the whole clone
  (`velo_ast_stamp_position` `typecheck.c:17722`), the procedural tier mints
  every node at `call` (`astvalue.c:994-1006`). A diagnostic inside an
  expansion therefore has exactly ONE coordinate: the invocation.
- A macro FAULT today: the VM stamps the BODY position into `vm->diag`
  (`vm.c:5764-5772`) and `velo_lang_macro_run` hands the diag back
  (`:6258-6266`); the checker then DISCARDS the body position and re-anchors
  at the invocation — `typecheck.c:18652-18654`: `tc_fail(tc, …, call,
  "macro '%.*s': %s", …, rdiag.msg)` (item twin `:29230-29231`). Net:
  `<file>:<call line>: error: macro 'strict_lit': index out of range`.
- **Fallible returns are cheaper than they look.** `-> T ! E` parses to a
  `VELO_AST_ERRUNION_TYPE` node (`ast.h:284-287`; `parser.c:3864-3871`),
  and `fail e` compiles to `compile_expr(e)` + exit-defers + a plain
  `VELO_OP_RETURN` (`compiler.c:4084-4097`) — no fail opcode, no unwind; `!`
  propagation is a `MATCH_TYPE` tag test per variant (`:1834-1893`). So an
  uncaught `fail` reaches the C caller as `rc == VELO_SUCCESS` with the error
  struct AS the result value, and `velo_lang_macro_run` is precisely the
  entry that permits a compound result (`vm.c:6125-6132`). The checker can
  already read such a struct from C: `str_field_bytes` (`astvalue.c:
  1203-1213`) reads a `str` field, `decl_lookup` (`:1230`) matches
  `value.as.strct->decl` against a curated declaration. The single blocker is
  `macro_ast_result_type_ok` (`typecheck.c:17072-17082`) refusing the
  `ERRUNION_TYPE` node (`:17183-17187`).
- No VM builtin aborts with a message (`native.c` registry from `:3121`: no
  `panic`/`abort`/`raise`/`fail`; `debug.*` is introspection only).

### 1.6 Surprises, in one place

1. **No optional type exists** (§1.3). `str?` is not velo. DEC-MHF-3 is a
   prerequisite for `query_as`'s NULL-column mapping — but NOT for
   reflection: a generic-wrapper spelling reflects distinguishably today.
2. **`expanded_from` was never built** (§1.5); a macro diagnostic can be
   positioned at the invocation only.
3. **The user's struct is already cloned into the sub-program**
   (`:18304-18307`) — with no value
   channel to the body. The clone is NOT the right place to resolve a name.
4. **`fail` is a `RETURN`** — a fallible macro signature needs no VM change.
5. **`Opaque.handle` is the only boundary-crossing channel**, and it is an
   index into a per-invocation registry, not a pointer. The design below
   keeps it that way: reflection adds NO second channel.

---

## 2. DEC-MHF-* — the decisions

### DEC-MHF-1 — the reflection API surface (①)

**Recommend: `StructDecl` as a procedural-macro PARAMETER type, in
expression and statement position.** No new name, no new task, no new `@`
form. The macro author writes

```velo
from ast import *

@macro
task query_as(row: StructDecl, sql: Expr, arg: Expr) -> Expr ! MacroError:
    """..."""
    # walk row.fields exactly as an item macro does today
```

and the invocation `@query_as(Kayttaja, "SELECT …", id)` binds `row` to the
SAME `StructDecl` value an item macro decorating `Kayttaja` would receive
(`name` + `fields: FieldList` of `Field(name, type_ann: Type)`). The
argument in a `StructDecl` slot must NAME a struct: a bare identifier, or a
dotted `mod.Name` (resolved through `module_member_struct`, the
`:4857` twin). Anything else is a checker error at the argument
(DEC-MHF-2). Mixed signatures are ordinary — any parameter may be
`StructDecl` or `Expr`, in any order; `macro_procedural_shape_ok`
(`:17178-17201`) gains one disjunct per parameter.

Why a parameter type and not a call: (i) it is the shape the item tier
ALREADY uses (`macro_item_param_ok` `:17116-17130`,
`macro_ast_structdecl_type_ok` `:17090-17100`), so the reflection logic,
the curated type, its docs and its R23 entry are all reused, and the backlog
entry's own fix sketch ("returns the SAME `StructDecl` shape item macros
already get, reusable machinery", `backlog.md:5522-5528`) is met literally;
(ii) the argument is resolved by the CHECKER, at the use site, in Pass 2 —
the one place that has the right scope (`tc->cur_mod`, DEC-MACRO-8) and the
right diagnostic anchor (the argument node); (iii) it keeps the sub-VM's
input a pure value array, which is what makes DEC-MHF-2 trivial.

Rejected:
- **`ast.fields_of(e: Expr) -> FieldList` / `ast.struct_decl_of(e: Expr) ->
  StructDecl` as a VM-callable builtin.** It is the only shape that needs a
  pointer from the sub-VM back to the outer `tc`/program (a callback
  installed on the run), i.e. a SECOND boundary-crossing channel beside
  `Opaque.handle`; it must be a body-less `@native` row, which the purity
  walk refuses by construction (`:17960-17968`) and would need a carve-out;
  it spends fuel; its failure mode is a VM fault (or a fallible builtin, so
  it depends on ③); and it is a new name. It buys one thing the parameter
  form cannot — reflecting a struct named by a COMPUTED `Expr` — which no
  motivating example needs.
- **Making `@has_field`/`@field_type` accept a value.** Impossible as they
  stand: they fold at the macro's definition check (§1.2), and a runtime
  value has no type name to re-spell.
- **Re-spelling `query_as` as an item macro (`@query_as["SELECT …"] struct
  Kayttaja`).** That is ②'s route; the backlog's own analysis says item
  macros are not `query_as`'s shape (a struct may back several queries;
  the call site, not the declaration, owns the SQL). ② ships for
  completeness (DEC-MHF-4), not as ①'s fix.
- **A `Type`-typed parameter carrying a RESOLVED type** (the shipped
  design's open question 4, `macros-design.md:899-904`). `ast.Type` is
  syntactic by contract (`ast.velo:105-109`); a resolved `type_t` has no
  curated surface and monomorphized/refined/sum types would need one.
  Deferred; the `StructDecl` form is what `query_as` and every field-driven
  derive actually consume. A cheap later widening is admitting `@typeof(x)`
  as the argument in a `StructDecl` slot (Pass 2 has the type; if it is a
  struct, reflect its declaration) — noted, not v1.

### DEC-MHF-2 — the resolution mechanism across the two-`tc` boundary (①)

**Recommend: resolve and reflect in the OUTER checker, before the run, into
the invocation's own argument pools; the sub-VM sees a value and nothing
else.** Concretely, in `macro_expand_procedural`'s reflect loop
(`:18620-18624`), for each parameter `i` whose annotation passes
`macro_ast_structdecl_type_ok`:

1. Take `call->items.items[i]`. Admit `VELO_AST_IDENT` (bare name) and the
   dotted form (`mod.Name` — an ATTR over an IDENT base in expression
   position; unverified exact node shape, but `module_member_struct` `:4857`
   is the resolver either way). Refuse a kwarg (already refused by
   `macro_call_args_ok` `:17260`) and any other expression kind.
2. **Hygiene first**: if `sym_find(tc, name, len)` (`:5438`, the local-symbol
   lookup) finds a LOCAL of that name, refuse — `"argument %zu of macro
   '%.*s' must name a struct; '%.*s' is a local here"`. This is
   DEC-MACRO-5's would-be-capture posture applied to a type name: a struct
   shadowed by a local is never silently resolved past the shadow.
3. Resolve with `struct_lookup(tc, name, len)` (`:2671-2680`, scope-filtered
   by `velo_ast_reachable_as` under the invocation's `tc->cur_mod`) or
   `module_member_struct` for the dotted form. Not found → `"… names no
   struct visible here"`. Found but not `VELO_AST_STRUCT_DECL` (an enum, a
   sum, a protocol, a refinement) → `"… '%.*s' is a %s, not a struct"`.
   A GENERIC struct (`c` type params non-empty, `ast.h:41-50`) → refuse in
   v1 (`"… a generic struct cannot be reflected yet"`); unverified whether
   S4's item path admits one today, so this refusal should mirror whatever
   S4 does rather than add a second opinion.
4. `velo_astvalue_reflect_structdecl(&actx, &tc->macro_sub_decls, &spool,
   &lpool, &strpool, sd, &args[i])` (`astvalue.c:557-584`) — the S4 call
   (`:29205-29206`) verbatim. It COPIES: names into `strpool`, `Type`s into
   `spool`/`lpool`; the resulting value's struct-declaration pointers point
   at the SUB-program's `ast` clone (`macro_sub_decls`, `astvalue.h:110-116`),
   exactly as every `Expr` argument's do. It registers nothing in the
   `Opaque` registry, so **no pointer to the outer `sd` survives the call**.

Why this cannot dangle or corrupt: the outer node `sd` is read synchronously
by C code in the checker's own frame, before `velo_lang_macro_run`; the VM
receives `args[]` by value (`vm.c:6219-6221`, written into the entry frame's
locals) and can reach only the pools, which are locals of
`macro_expand_procedural` that already outlive the run and are freed after
reify (`:18672`) — the identical lifetime every `Expr` argument has today.
The outer `tc_t` is not touched from inside the VM, because nothing runs
inside the VM that knows the outer `tc_t` exists (`vm.c:6135-6137`). The
two-`tc` aliasing argument at `:556-562` is not weakened: the sub-program's
`Kayttaja` clone is never involved.

Purity and fuel: unchanged. The purity walk (`:17891`) sees no new callee;
no VM instruction is spent; `no_park`/`no_extern` are irrelevant. The quiet
pass is unchanged (`:18793-18799` declines before any of this runs).

Failure mode (the ask's "reflecting a non-struct"): every refusal above is a
`tc_fail` at the ARGUMENT node — a better anchor than the invocation, and
independent of ③, since it is the checker speaking, not the macro. What ③
adds is the macro's OWN rejections (a column that matches no field), which
are the macro author's to phrase.

Rejected:
- **A VM native with an outer-`tc` callback (`vm->macro_reflect_ctx`).**
  Re-enters `struct_lookup` from inside a VM run while `check_expr` is
  mid-flight on the outer tree; `struct_lookup` is read-only, but `tc_fail`'s
  latches (`tc->line/col/fail_mod`, `:2143-2174`) and `tc->cur_mod` would
  be written from a frame the checker did not call — the aliasing hazard in
  a new coat. Plus the purity carve-out and the second channel (DEC-MHF-1).
- **Resolving against the CLONE inside the sub-program.** The struct is
  there (`:18304-18307`), but it still needs a VM-callable lookup — the same
  objections minus the pointer.
- **Pre-reflecting every struct into a table handed to every invocation.**
  Wasteful (every struct, every invocation), and the body would still need
  a by-name lookup over it — a `Dict[str, StructDecl]` parameter the S3
  narrowing does not admit.
- **Passing the outer `sd` as an `Opaque` handle and adding a
  `reflect(handle)` builtin.** A handle is safe (§1.1) but the builtin has
  every objection above; and a `StructDecl` value is strictly more useful to
  the body than a handle it cannot inspect.

### DEC-MHF-3 — field NULLABILITY representation

**Recommend: a stdlib generic struct, `Nullable[T]`, in a new small stdlib
module `nullable`; no reflection change; correct the driving example.**

```velo
struct Nullable[T]:
    """A value that may be absent — a NULL-able database column read into a
    typed field. `has_value` is false for NULL; `value` then holds T's zero."""
    has_value: bool
    value: T
```

`query_as` then maps a `Nullable[str]` field as `pq.is_null(res, r, c) ?
Nullable(has_value=false, value="") : Nullable(true, pq.get_value(…))`
(`pq.velo:307`, `:295`), and a `Field` whose `type_ann` is
`Type(name="Nullable", args=[Type("str")])` is distinguishable from
`Type(name="str")` **with zero change to `reflect_type`** — the generic
spelling is what makes the marshaller already carry it (`astvalue.c:
464-499`, `ast.velo:105-109`'s own `List[int]` example). Generic structs
lower on both backends today (`examples/generics.velo:12`, `Box[T]`).
The driving example in `docs/macros-design.md:1002` (`sähköposti: str?`)
is corrected to `sähköposti: Nullable[str]` — done in MHF-S3 itself (this
slice), ahead of the slice ladder's original placement in the S5 closer,
since MHF-S3 is what makes the correct spelling exist.

Why this and not the language feature: the honest long-term answer IS an
optional scalar type — the README already names it as what `dict.get`
waits on (`lang/ref-08-deriveiter-a-derived-traversal.md:548`) — but it is a new `ty_kind_t`, a `None`-for-
scalars representation on BOTH backends (a boxing hazard for the
no-boxing invariant, since a scalar slot has no null pointer to borrow),
`match`/truthiness/`==` semantics, and velofmt/lexer work if it gets a
suffix. That is its own design round and its own DEC list; it must not ride
in on a macro-hardening epic. **One constraint this DEC places on that
future round**: spell it as a GENERIC-LOOKING type (`Optional[T]`), not a
`?` suffix, so `ast.Type` carries it for free and no `Type` field has to be
added (a breaking `ast` change, DEC-MACRO-4's stability contract). Until
then `Nullable[T]` is the stdlib's spelling, and a later `Optional[T]` can
coexist or subsume it.

Rejected:
- **A `@nullable` field decorator.** No field position exists in the meta
  layer (`META_POS_*` `meta.c:63-71`), `VELO_AST_FIELD` has no `metas`
  consumer, `Field` would need a new member — and the field's type would
  still be `str`, which cannot HOLD a NULL. It marks without representing.
- **A per-column sentinel (`""`/`0`).** Silent data loss; a NULL and an
  empty string become indistinguishable, the exact bug a typed row struct
  exists to prevent.
- **A struct-typed wrapper per scalar (`struct Text: value: str`), relying
  on "a struct slot is nullable" (`lang/ref-09-id-object-identity.md:517`).** Works today with no
  generics, but is one struct per scalar type, and reads `None` — the
  sum-dispatch-is-not-total trap (`lang/ref-09-id-object-identity.md:515-521`) at every use.
- **`Field.nullable: bool`.** Nothing in the AST to reflect it from
  (`ast.h:116`).

### DEC-MHF-4 — item-macro bracket args (②)

**Recommend: lift the refusal; `@name[a, b]` above a `struct` passes `a`, `b`
as trailing `Expr` parameters after the `StructDecl`.** Scope: completeness
(DEC-MACRO-6's own sketch said `@name[args]`), not a `query_as` blocker —
`query_as` is an expression macro and stays one.

- `macro_item_param_ok` (`:17116-17130`): "exactly one `StructDecl`" becomes
  "first parameter `StructDecl`, every further parameter `Expr`" (reusing
  `macro_ast_expr_type_ok` `:17066`).
- The guard at `:29342-29356` becomes an arity check against the macro's
  parameter count (`meta->items.count == params - 1`, refused by name
  otherwise — the `macro_call_args_ok` posture `:17247-17268`), plus a
  by-name refusal of a `VELO_AST_KWARG` or a `FUNC_TYPE` element (the parser
  admits both in a bracket, `parser.c:4065-4067`; neither has a curated
  `Expr` form).
- `macro_item_expand_procedural` (`:29199-29212`) builds an argument array:
  slot 0 the reflected struct, slots 1..n each `velo_astvalue_reflect_expr`
  over `meta->items.items[k]` into the same pools (S3's own loop
  `:18620-18624`); the literal `&arg, 1` at `:29226-29228` becomes `args,
  1 + n`.
- TEMPLATE item macros keep refusing bracket args: the quote cannot name the
  struct (`:29094-29099`), so it could not name an argument either; a
  hole-fill for item templates is a separate widening.
- `macro_strip_unresolvable_decl_metas` (`:18244-18254`) and
  `item_macro_meta_remove` (`:18215-18224`) are unchanged — they act on the
  META node, arguments and all.

Rejected: keeping the refusal (the backlog's option 2b; the user ruled all
three fixed); a `List[Expr]` variadic (no such parameter exists — S3's
narrowing, `macros-design.md:27-33`); a `Dict[str, Expr]` kwargs form (same,
and R14's bracket-kwarg shape is one keyword for tensors, not a general
mechanism, `parser.c:430-444`).

**SUPERSEDED IN PART by gitea #145 (docs/macros-design.md DEC-MACRO-11,
2026-09-12), which is where the current rule lives.** What MHF-S4 shipped —
"trailing `Expr` parameters, bound positionally, exact arity, kwarg refused
by name" — was correct and stays the SHAPE; #145 replaced its hand-written
arity/kwarg guard with the ORDINARY CALL-BINDING RULE (`velo_ast_bind_call`),
so a bracket argument list now also admits DEFAULTS, KEYWORD binding,
keyword-only parameters and a trailing `*rest: Expr` VARIADIC — the
`List[Expr]` this section rejected, which exists after all, spelled as
velo's ordinary variadic rather than as a `List[Expr]` parameter type. Three
specifics of this section to read with that correction:

- the arity check described here is gone; the diagnostic a mismatch now
  produces is `velo_ast_bind_call`'s own, prefixed with the macro's name
  (`error_macro_item_bracket_arity` asserts the new text).
- "a by-name refusal of a `VELO_AST_KWARG`" is now a by-name refusal only of
  a keyword that names NO parameter (`error_macro_item_bracket_unknown_
  kwarg`, which replaced the blanket case). The `VELO_AST_FUNC_TYPE` refusal
  is unchanged and now also looks THROUGH a keyword element's value, a shape
  the blanket kwarg refusal made unreachable.
- `**kwargs` stays rejected for exactly the reason given above — no curated
  keyword-dictionary reflection — but is now refused BY NAME at the
  invocation (`error_macro_item_bracket_kwargs_param`) rather than by the
  parameter-shape check happening not to admit it.

TEMPLATE item macros still refuse bracket arguments entirely, unchanged.

### DEC-MHF-5 — the macro compile-time diagnostic shape (③)

**Recommend (b): the fallible signature `-> Expr ! MacroError` (and `-> Stmt
! MacroError`, `-> DeclList ! MacroError` for procedural item macros). Reject
(a). Defer the warning/note tier.**
**(gitea #69 JL-S4: `DeclList` is REMOVED — read this and the `DeclList`
mention two lines below as `List[TaskDecl]`.)**

Mechanics, all checker-side plus one `astvalue` row:

1. `macro_ast_result_type_ok` (`:17072-17082`) additionally admits a
   `VELO_AST_ERRUNION_TYPE` whose `a` is the bare sum (`Expr`/`Stmt`; for
   items `DeclList` via `macro_ast_decllist_type_ok` `:17104-17108`) and
   whose `items` is exactly ONE type named `MacroError` resolving through
   `find_top_decl` (`:16967-16982`) to the `ast` module's error struct. Any
   other error set is refused by name ("a macro may fail only with
   'MacroError'"). The sub-program's ordinary check then validates the body
   as any fallible task — `fail MacroError(msg=…)` compiles to a `RETURN`
   (`compiler.c:4084-4097`), and `!` propagation from a pure helper
   `-> T ! MacroError` (e.g. `sqlparse.parse_select(sql)!` after mapping
   its `SqlParseError` — or the helper failing with `MacroError` directly)
   works with no new code (`:1834-1893`).
2. After `velo_lang_macro_run` returns `VELO_SUCCESS`, BEFORE reify
   (`:18662`): if the result is a struct whose `decl` is the sub-program's
   `MacroError` (a NEW `VELO_ASTVAL_MACRO_ERROR` row in `g_astval_names`/
   `velo_astvalue_decls_t` — "three places, one commit", `astvalue.h:58-62`;
   VERIFIED absent: no `MacroError` in `astvalue.{h,c}` today), copy `msg` out with
   `str_field_bytes` (`astvalue.c:1203-1213`) into a local buffer, THEN
   `velo_lang_macro_run_free`, THEN `tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
   "macro '%.*s': %.*s", …)`. The read-before-free order is the existing
   contract (`vm.h:193-196`). A non-fallible macro cannot return a
   `MacroError` (its return type is the sum), so the test is reached only for
   fallible signatures; keep it unconditional anyway — it is one pointer
   compare.
3. Position: the invocation (`call`) — the only origin coordinate the tree
   has (§1.5, `expanded_from` unbuilt). For `query_as` the SQL literal and
   the call are the same statement, so this is the #39 headline property as
   ruled ("stamped at the string literal's source line",
   `macros-design.md:1014-1015`) to within the line the literal sits on.
4. The message cap: `rdiag`-style truncation at 160 bytes
   (`VELO_LANG_EVAL_ERROR_MAX`, `value.h:275`) applies to the `tc_fail`
   format too. Recommend the checker copies at most ~150 bytes and appends
   `…` when it cut — a visible truncation beats a silent one; the cap itself
   stays (the diag struct is embedded by value in the list).

Rejected:
- **(a) `@compile_error` (or a diagnostic primitive) inside a macro body.**
  Three independent objections, any one sufficient: its argument is a string
  LITERAL (`string_args=true`, `meta.c:236-246`), so it cannot carry the
  computed text (`"column 'nmii' has no matching field"`) that is the entire
  point; it fires when READ, once, at the sub-program's own check
  (`meta.c:1942-1972`, `typecheck.c:31452`) — not per invocation, not after
  the body has computed anything; and turning it into a body-position,
  run-time-evaluated form is a THIRD diagnostic mechanism (beside the
  action pass and `tc_fail`) that also needs a purity carve-out for a
  body-less builtin (`:17960-17968`). It would end up being (b) with a
  worse spelling.
- **A VM builtin `ast.error(msg)` that faults with the text.** Works, but it
  is an ABORT the caller cannot catch or map (`SqlParseError` →
  `MacroError`), it needs the same purity carve-out, and the language
  already has the fallible-return vocabulary for exactly this. `MacroError`
  was reserved for this in DEC-MACRO-7 ("compile-time output goes through
  `MacroError`", `macros-design.md:756`).
- **Both (a) and (b).** No consumer for (a) once (b) exists.
- **A warning/note from a macro** (`@compile_warning`-like, DEC-MACRO-7's
  "if wanted later, an `ast.note(msg)` action"). Deferred: no motivating
  example, and the only clean shape is a NON-failing result channel (a
  `MacroNote` list beside the value), which is a curated-surface addition
  worth its own row when something needs it.

A cheap follow-up worth naming, not v1: `MacroError` gaining an optional
`at: Expr` (an echoed `Opaque` argument — which keeps its own line/col,
`astvalue.c:1045-1047`) would let a macro point its error at a specific
ARGUMENT's real position instead of the call. It is additive to `ast.velo`
(R20's "adding is free") and needs only the checker to read the `Opaque`
handle back through the invocation's registry.

### DEC-MHF-6 — naming-freeze surface (R-entries)

| Fix | New user-visible names | Ruling needed |
|---|---|---|
| ① `StructDecl` parameter | **none** — reuses R23's `StructDecl`/`Field`/`FieldList`. R23's prose ("INPUT only — an item macro's signature must take exactly one `StructDecl` parameter", `naming.md:821-823`) is updated in the same slice to say "an item macro's first parameter, or any procedural macro's parameter"; R22's precedent says reusing an existing name needs no second entry (`naming.md:803-804`) | none |
| ② bracket args | **none** — the `@name[args]` decorator spelling already exists (`parse_meta_call`) | none |
| ③ `! MacroError` | **none** — `MacroError(msg: str)` is R20 (`naming.md:733-735`); the fallible-signature spelling is the language's own | none |
| DEC-MHF-3 | **R25**: module `nullable` (R9 lowercase single word; free — grep over `src/velo/lang/stdlib`, `examples`, `apps-velo` finds no `Nullable`/`Opt`/`Option`/`Maybe`), struct `Nullable[T]` (R2 CapWords), fields `has_value`/`value` (R3 snake_case) | **yes** — name and home |

Alternatives for R25, considered: `Optional[T]` (Python's spelling — do NOT
spend it; DEC-MHF-3 reserves it for the possible language-level type);
`Option[T]`/`Some` (Rust — `Some` reads as a constructor velo does not have);
`Maybe[T]` (Haskell — no precedent in this stdlib); `Opt[T]` (abbreviation,
R3 spirit against). `Nullable` is read directly off the SQL concept it
serves (a NULL-able column), the way `sqlparse` (R24) names its domain.
Home alternatives: `pq.velo` (but `sqlite3.velo` needs it too — one copy);
`velo.velo` (wrong: that module is "the runtime's own vocabulary … not
anything a program could define for itself", `velo.velo:1-8`); `ast.velo`
(wrong: a runtime value type, not a syntax one). A new one-type module is
the honest home; its module comment should say why.

Enforcement: review (a stdlib type name is not machine-checked, same as
R23/R24); `api_documented` for the docstrings.

### DEC-MHF-7 — sequencing and risk

All of ①, ② and ③ touch `typecheck.c` (①: `macro_procedural_shape_ok` +
`macro_expand_procedural`; ②: the S4 band; ③: `macro_ast_result_type_ok` +
both expand sites), so they are SERIAL with each other and must not run
concurrently with the queued #66/#68 `typecheck.c` slices. DEC-MHF-3 is
stdlib-only (a new `.velo`, its CMake embed row, naming.md, README) and is
parallel-safe against any of them.

**Order: ③ → ① → ② , with DEC-MHF-3 in parallel, then the `query_as`
closer.** ③ first because it is the smallest diff, has no dependency, and
makes every later slice's negative pins readable (a `query_as` test asserts
the macro's OWN message). ① second — it is the `query_as` blocker. ② last —
completeness, and it shares `macro_ast_structdecl_type_ok` with ① so it
should land on ①'s final shape.

**Riskiest: ① (MHF-S2), but not for the reason the ask names.** DEC-MHF-2
removes the two-`tc` risk by construction (nothing crosses). The residual
risk is SCOPE: resolving the argument under the right `tc->cur_mod` for a
macro defined in module 2 and invoked in module 0 with a struct from module
3 (DEC-MACRO-8's merged-program rule), the local-shadow refusal, and generic
structs — each a pin, none a mechanism. Second: ③'s `MacroError` row
(unverified whether `astvalue` already collects it; if not, it is the
three-places-one-commit change and a corresponding `api_documented` no-op).

---

## 3. Slice ladder (conditional on the DECs ruling as recommended)

Each Sonnet-sized; each pinned on BOTH backends through the fold-away
invariant (DEC-MACRO-9: an expansion that lowers must run VM==native, so the
positive pin is a `codegen-parity` case; the negatives are `@case`s in
`tests/lang_cases/typecheck.velo` — 29 `macro_*`/`error_macro_*` cases exist
to pattern after). Teeth-checks via `tools/teeth_run.sh`.

| Slice | Delivers | Files | Pins / teeth |
|---|---|---|---|
| **MHF-S1 — fallible macros (③)** | `macro_ast_result_type_ok` admits `<sum> ! MacroError`; post-run `MacroError` test → `tc_fail` at `call` with the macro's text, visible `…` truncation; item-macro twin (`DeclList ! MacroError`); `docs/lang/README.md` macro section | `typecheck.c`, `astvalue.{h,c}` (one row if absent), README | `error_macro_fail_message`: a macro that `fail`s asserts the EXACT text at the call line; `error_macro_fail_wrong_error`: `! SqlParseError` refused by name; `error_macro_item_fail_message`; parity `macro_fallible_ok`: a fallible macro that succeeds lowers natively. Teeth: neuter the decl compare → the message reverts to "could not be reified into Expr" |
| **MHF-S2 — `StructDecl` parameters (①)** | `macro_procedural_shape_ok` admits `StructDecl` params; the reflect loop resolves + reflects per DEC-MHF-2; five refusals by name; R23 prose | `typecheck.c` (heavy), `naming.md` | parity `macro_struct_fields`: a macro emitting a list literal of `Kayttaja`'s field names + a `Nullable`-aware type string, VM==native; `macro_struct_fields_dotted`: a `mod.Name` argument across modules; negatives: `error_macro_structdecl_local_shadow`, `_unknown`, `_not_a_struct` (an enum), `_generic`, `_not_a_name` (a call expression). Teeth: drop the `sym_find` check → the shadow case must pass wrongly |
| **MHF-S3 — `Nullable[T]` (DEC-MHF-3)** — parallel-safe | `src/velo/lang/stdlib/nullable.velo`, CMake embed row, R25, README row; correct `macros-design.md:1002` | stdlib, `src/CMakeLists.txt`, docs | parity `nullable_roundtrip` (both backends over `Nullable[str]`/`Nullable[int]`); `api_documented` covers the docstring |
| **MHF-S4 — item-macro bracket args (②)** | guard → arity check; trailing `Expr` params; kwarg/func-type refused by name; hard-coded `1` gone | `typecheck.c` (S4 band) | parity `macro_item_bracket_arg`: `@describe["prefix"] struct P` injecting a method that uses the literal; negatives: arity mismatch, a kwarg, a template item macro with args (still refused). Teeth: revert the arity check → the mismatch case must pass wrongly |
| **MHF-S5 — `query_as` + closer** | the stdlib `@query_as` macro over `sqlparse` + `pq` (field-match, `$N` count, `Nullable` mapping); `examples/`; `backlog.md` entry closed; `macros-design.md` as-shipped record | stdlib, examples, docs | `tools/parity.sh` + `parity-asan.sh` on the example; a `SELECTi` case and a `nmii` field-mismatch case asserting the macro's own text |

Depends: S5 on S1+S2+S3 (S4 optional for S5). S1→S2→S4 serial on
`typecheck.c`; S3 anywhere.

---

## MHF-S5 — as actually shipped (narrower than the row above, plus one
unplanned fix)

**GAP CLOSED (macro codegen MC-S2, `docs/macro-codegen-design.md`,
2026-09-11): `@query_as` now GENERATES the full fetch-and-map body this
section describes as missing.** Findings 1-3 below (and Finding 2, the
separate compiler defect) are the HISTORICAL account of why the gap
existed when MHF-S5 shipped — accurate as a record of that slice, and
still the right read of `macro_ast_result_type_ok`'s two return-type
tiers on their own. What closed it: MC-S1 added the two curated `ast`
rows Finding 1's "fix would touch" paragraph named (`Stmt.Fail` +
`Expr.Propagate`) AND corrected the finding's own point 2 (a procedural
macro's nested `Block` splice was never a lexical scope on any of the
three consumers — see that design's own F2 correction); MC-S2 then
reshaped `query_as` into a statement macro using them. See
`docs/macro-codegen-design.md` for the full design and
`src/velo/lang/stdlib/queryas.velo` for the shipped module. The rest of
this section is kept as the as-shipped record of MHF-S5 itself.

The row above sketches `query_as` generating the FULL "run the query,
check its status, read every column, map a `Nullable[T]` column, build
and return the row struct, thread `! DbError`" body. That could not be
built, for a reason verified against the compiler rather than guessed —
reported per the dogfood policy, not worked around.

**Finding 1 — a new macro-system capability gap (the reason step 5's
full body could not ship).** Generating that body needs a value computed
ONCE (running the query) and read more than once (a status/row-count
check, then one read per column), and it needs to raise the CALLER's own
error type on failure. Neither exists in the shipped macro surface, in
EITHER return-type tier `macro_ast_result_type_ok` (typecheck.c) admits
for a procedural macro:

1. **`-> Expr`**: the curated `ast.Expr` sum (`Ident | Int | Float | Str |
   Bool | NoneLit | Binary | Unary | Call | Attr | Index | ListLit |
   TupleLit | Opaque`) has no let-binding, block-expression, or
   lambda/closure — matching velo's own expression grammar, which has
   none either (confirmed against the parser and `docs/lang/README.md`).
   A single `Expr` tree cannot reference a side-effecting subexpression
   more than once without re-evaluating it, and re-running a database
   query once per column read is a correctness bug, not a shortcut.
2. **`-> Stmt`**: `macro_ast_result_type_ok` DOES admit this, and `Stmt`'s
   `Block` variant can hold an arbitrary `StmtList` — but
   `try_expand_macro_stmt` (typecheck.c) reifies a PROCEDURAL macro's
   `Stmt` result to exactly ONE node and splices it as a single NESTED
   `Block` statement ("never a BLOCK-with-items-to-move shell — that
   shape is the TEMPLATE tier's `@quote:`", the function's own comment).
   A `Let` inside is therefore invisible to any code after the
   invocation. The template tier's `@capture(name)` escape hatch (which
   DOES expose a name use-site) is unavailable here: "a procedural
   macro's own code may not invoke any `@`-form at all" (this doc's own
   "v1 scope AS ACTUALLY SHIPPED" note, `error_macro_invokes_macro_
   rejected`) — `@capture`/`@quote` are template-tier only. The one
   escape from a nested block that is not scoped that way is `return`,
   which unwinds the whole enclosing task — usable for a SUCCESS value,
   but not for a custom FAILURE, because:
3. **There is no curated `Fail` statement.** `fail <expr>` parses to its
   own AST kind, `VELO_AST_FAIL` — confirmed NOT one of `ast.velo`'s
   curated `Stmt` variants. The one curated statement that looks similar,
   `Return`, type-checks its value against the enclosing task's OK type
   ONLY (`typecheck.c`'s `VELO_AST_RETURN` arm: `assignable(v,
   tc->cur_ret)`, excluding the error arm of a `T ! E` return type) — so
   `Return(DbError(...))` from a task declared `-> Kayttaja ! DbError` is
   an ordinary type error, not a `fail`. This is independent of point 2
   and independent of `query_as` specifically: no macro, in any tier, can
   synthesize code that raises the enclosing task's declared error type.

Findings 1-3 compound: the fetch-and-map half of step 5 needs BOTH a
shared binding across more than one read AND the ability to raise a
caller-chosen error, and today's macro system has neither. A fix would
touch `ast.velo` + `astvalue.c` (a `Fail`/`ErrValue` `Stmt` variant
reifying to `VELO_AST_FAIL`) and/or `typecheck.c`'s `try_expand_macro_
stmt` (flattening a procedural `Block` result into the caller's own
scope the way the template tier's `@quote:` already does) — named here
as the shape of the work, not designed or built by this slice.

**What shipped instead, soundly:** `@query_as` (`src/velo/lang/stdlib/
queryas.velo`) performs the FULL compile-time validation the driving
example's steps 1-4 describe — parse the SQL, extract its columns and
`$N` count, reflect the row struct's fields, and check both against each
other — which is #39's own headline property ("compile-time checking
with no database") and needs neither missing construct, since it is
ordinary compile-time velo running in the macro's own body, not code
being generated for someone else to run. On success it returns the one
`Expr` that CAN be built with no shared binding and no custom fail: the
already-validated, already-parameterized `pq.exec_params(conn, sql,
[str(arg)])` call. The caller still writes the row-mapping by hand,
exactly as without the macro — what `@query_as` buys is that a `SELECTi`
typo or a mismatched column name is a compile error before that
hand-written code is ever reached. See `queryas.velo`'s own header for
the full writeup and `examples/query_as_demo.velo` for the pattern.
Signature corrected from the row's sketch: a fourth parameter, `conn:
Expr`, was added ahead of `sql` — the original 3-parameter signature had
no way to name the database connection the generated call must run on.

**Finding 2 — a separate, more severe, ALREADY-FIXED compiler defect
(not a macro-system capability question).** Building finding 1's
minimal repro (a procedural macro whose compile-time body imports `ast`
and calls `sqlparse.parse_select`, which calls into `_Lexer`/`_Parser`
struct methods) SEGFAULTED `compiler.c`'s VM bytecode compiler while
compiling the macro's own sub-program (`macro_ensure_subprogram` →
`velo_lang_compile_program`, always the VM path regardless of the outer
program's chosen backend) and, separately, made `codegen_gate.c` wrongly
DECLINE native lowering for the same reason once the macro's dependency
graph was merged into an outer program. Root cause, verified against the
compiler: an ATTR-callee `CALL` node's `aux` field is OVERLOADED between
two meanings — `check_call`'s "concrete struct method call" arm writes an
ordinary struct's declaration-order INDEX there for the native backend's
benefit ("the interpreters ignore this", that write's own stated
contract), while `check_call`'s tensor-builtin arm writes one of SEVEN
small `VELO_AST_CALL_BUILTIN_TENSOR_*` enum values (41-47; 40 is the
unrelated `ARRAY_NEW`, reached through a different, INDEX-shaped dispatch)
there for BOTH backends' benefit. A struct count past 40 — routine once a
procedural macro imports `ast`, whose ~39 curated structs alone reach it
— can put the former numerically inside the latter's range: measured,
`sqlparse.velo`'s `_Lexer._at_end()` (an ordinary zero-argument method
call) landed at struct index 44, exactly `VELO_AST_CALL_BUILTIN_TENSOR_
MATMUL`, and `compiler.c`'s tensor dispatch dereferenced `node->items.
items[0]` on a node whose real args live in `node->a` (the `ExprList`
shape) — SIGSEGV. This is unavoidable for ANY procedural macro that (a)
imports `ast` (mandatory for one building `Expr`/`Stmt` output) and (b)
transitively calls a struct method whose declaration position lands past
~40 — not a coincidence `query_as` stumbled into, but a near-certain
consequence of composing "reflect via `ast`" with "delegate to any
struct-method-bearing helper module", which `query_as` is the first
macro to do. **Fixed in this slice** (`compiler.c`, `codegen.c`,
`codegen_gate.c`, plus a fourth, independently-discovered read in
`codegen.c`'s tensor-fusion pass, `fuse_node_ok` — same field, same
hazard): a defensive re-check of the callee's actual method NAME
(`"matmul"`/`"matmul_accel"`/`"relu"`/`"sum"`/`"reshape"`/`"transpose"`/
`"slice"`, two shared out-of-line predicates,
`velo_ast_call_names_tensor_kernel`/`_view` in `ast.c`/`ast.h`) **AND**
the receiver's own recorded type (`rtype->kind == VELO_LT_ARRAY` on the
VM side, `ctype_of(...) == CT_ARRAY` on the native side) before trusting
`aux` as a tensor call kind, at all four sites. The name check ALONE —
this slice's first pass, caught by independent review before landing —
narrows the class but does not close it: an ordinary struct method
GENUINELY named `sum`/`slice`/`matmul`/etc. whose OWN declaration index
also collides would still misdispatch on a name-only guard (reproduced
against the name-only build: a `def slice(self) -> int` at the colliding
index SIGSEGVed identically). Pairing the name with the receiver-type
test is what makes the combination total — only a genuine tensor
kernel/view call has an ATTR name from that set AND an array receiver —
and it was re-verified against that exact repro (VM==native, `s.slice()`
now answers `1` correctly on both backends) after the fix. A genuine
tensor call's ATTR name always literally IS one of these AND its
receiver is always an array, so the fix only narrows/corrects an
already-wrong admission, never declines a real one — the gitea #49
tensor/grad examples stay green under an ACCEL=ON build, confirmed by
the reviewer independently. Judged in-scope to fix (unlike finding 1):
it is a plain correctness bug in shared, pre-existing compiler code, not
a design question the dogfood policy's "report, don't work around" is
about, and leaving it broken would make `query_as` — and any future
macro of this shape — impossible to deliver in any form. Verified: the
crash and the false decline both reproduce with the fix reverted and
both disappear with it applied, on `-DVELO_TENSOR_ACCEL` ON and OFF
alike (the bug is present regardless of the tensor-accel BLAS delegate;
only the always-compiled-in tensor dispatch/enum values matter).
**Residual, filed as a backlog row rather than fixed further here**: the
WRITE side (`typecheck.c`'s `annotate(node, si)`) still shares `aux`
with `velo_ast_call_kind_t` by construction; the four-site defense
closes every reachable misread today, but the honest structural fix is
to stop the two meanings sharing one field at all (offset the struct
index, or give it its own field) — noted at the write site itself and
in `docs/backlog.md`, not designed further here.

---

## 4. Open questions the census could not settle

1. ~~Does `astvalue` already collect `MacroError`?~~ **Settled: it does
   not** (grep over `astvalue.{h,c}` finds no `MacroError`/`MACRO_ERROR`).
   MHF-S1 adds the row (three places, one commit, `astvalue.h:58-62`).
2. **Does S4's item path admit a GENERIC struct?** Unverified; DEC-MHF-2
   says mirror it. If S4 refuses, ① refuses identically; if S4 admits, the
   reflected `Field.type_ann` would carry `T` by name and ① should admit too.
3. **The exact node shape of `mod.Name` in expression-argument position**
   (ATTR over IDENT, presumably) — `module_member_struct` (`:4857`) is the
   resolver regardless.
4. **A zero-arg generic constructor for `Nullable`** (`null[T]()`-style
   helper): unverified whether a generic task with no argument to infer `T`
   from is admitted; hence the struct-only surface, constructed by literal.

---

## 5. Relation to other queued work

- **#66 named tuples / #68 enum methods / lowering gaps**: no mechanism
  overlap; all `typecheck.c`, so MHF-S1/S2/S4 serialize with them.
- **The future optional-scalar type** (`lang/ref-08-deriveiter-a-derived-traversal.md:548`): DEC-MHF-3 places
  one constraint on it (generic spelling), otherwise independent.
- **`expanded_from` (DEC-MACRO-6 b)**: still unbuilt; nothing here needs it,
  and the `MacroError.at` follow-up (DEC-MHF-5) is the cheaper route to a
  precise position for a macro's own errors.
- **De-box / no-boxing invariant**: the sub-VM keeps running on boxed values
  by design; no new boxed surface reaches a backend (every expansion is
  reified before either backend sees it).
