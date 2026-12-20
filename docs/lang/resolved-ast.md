<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# The Resolved-AST Contract (gitea #323)

**What this is.** The checker's recording check
(`velo_lang_typecheck_types` / `velo_lang_typecheck_diags` with a non-NULL
`out_types`) stamps a documented set of fields onto `struct velo_ast_node`
(`include/velo/lang/ast.h`) so a backend can **read** a fact the checker
already resolved instead of **re-deriving** it by a fresh name lookup. That
re-derivation is the root cause behind gitea #192/#279/#285/#262/#315/#316: a
local closure (or some other shadow) resolved one way by the checker and
another way by a backend's own by-name scan. This document is the ONE table
of that contract — field × node kind × meaning × writer × readers — and it
is normative: `src/velo/lang/ast_verify.c`'s walker enforces it mechanically
(the `ast_verify_resolved_corpus` ctest case, plus a Debug-only abort inside
`codegen_emit` — see that file's own header comment), and `ast.h`'s per-field
doc comments point back here. Keep the three in lockstep when any one of
them changes.

**Precondition, always.** Every row below holds only after a **successful,
recording** check (`velo_lang_typecheck_types`/`_diags` returned
`VELO_SUCCESS` with a non-NULL type arena). The VM's own plain,
non-recording check (`tc->types == NULL`) writes NONE of these fields — it
re-resolves names at `compile_expr` time instead, over the same source AST,
and is unaffected by any of this. A FAILED check makes no promise about
anything (the tree may be partially rewritten by passes that ran before the
failure).

**Scope, honestly.** `velo_ast_verify_resolved` walks the ORDINARY
statement/expression shape of a program — task bodies, struct/enum method
bodies, field/param defaults, struct invariants, refinement predicates — not
every byte of the 60-odd node kinds in `velo_ast_kind_t`. A handful of
slots are deliberately **not walked at all** because nothing in them is
ever checked as an expression (a `CONST_DECL`'s folded-away body, an
`IMPORT`'s name list, a `STRUCT_DECL`'s `a`-slot `INVARIANT` holder's base
`TYPE` node, every annotation-only `TYPE`/`FUNC_TYPE`/`ERRUNION_TYPE` node).
That is not an oversight: there is nothing for the contract to promise
there, so there is nothing to verify.

## Field × kind × meaning × writer × readers

| Field | Carried by | Meaning | Writer | Readers |
|---|---|---|---|---|
| `rtype` | Every node reached through `check_expr`/`check_expr_expected` (see "The rtype contract" below) | The node's resolved static type, in the caller-owned `velo_lang_typeinfo_t` arena | `record_node_type` (typecheck.c), called by `check_expr`'s wrapper on every expression it checks, plus a handful of explicit extra call sites (below) | The C backend (`ctype_of`/`native_local_type`/…) for every typed decision; the VM's own tree-walker interpreter (`node_type_kind`, `resolve_tvar`) dispatches by it to stay tag-free |
| `rtype` (extra sites) | A match `PATTERN` (`PAT_CAPTURE`/`PAT_REFINE`→`PAT_CAPTURE`, `PAT_LITERAL`, `PAT_STRUCT` (gitea #694; ast_verify requires it, #699), a tuple-subject `PAT_SEQUENCE`); an `ASSIGN`'s `INDEX`/reassigned-`IDENT` target | The captured/matched type; the stored element/local type a write target needs but was never read as a value | `record_node_type`, called directly (not through `check_expr`) at `check_pattern`'s CAPTURE/LITERAL/STRUCT/SEQUENCE arms and `check_assign_target`'s INDEX/IDENT-reassignment arms | `select_capture_ctype`/`find_pattern_capture` (codegen_types.c) for a match/select capture's C type; `codegen.c`'s INDEX-assign emitter for the stored element's type |
| `resolved_decl` | `CALL` (exactly when `aux == VELO_AST_CALL_USER_TASK` under a task-shaped callee — flat IDENT, or dotted MODULE_MEMBER ATTR); `IDENT`/MODULE_MEMBER-`ATTR` in a bare-task-VALUE position; the base `IDENT` of a reflection `ATTR`; a STRUCT match `PATTERN` | The resolved `TASK_DECL` (or, for a STRUCT pattern, `STRUCT_DECL`) a by-name re-derivation would otherwise have to guess at | `record_resolved_decl` (typecheck.c), at `check_task_sig_call`, the plain-IDENT/dotted-ATTR value arms, the reflection arm, and `check_pattern`'s `PAT_STRUCT` case (gitea #323, this slice) | `callee_task_decl`/`ident_value_task_decl`/`module_value_task_decl`/the reflection ATTR arm/`pattern_struct_decl` (codegen.c) — each a named chokepoint, each keeping a by-name fallback ONLY for a hypothetical checker-less caller (unreached in production); the VM (`compiler.c`, gitea #563 S1b): `TASK_FN` at every task-name site (call, spawn, lazy-pull callee, task value, module value, reflection base) and the PAT_STRUCT arm, by name only on a checker-less compile |
| `resolved_decl` (gitea #578) | A struct-constructor `CALL` (`aux == VELO_AST_CALL_STRUCT_CTOR`, flat or dotted); an enum-member `ATTR` (`aux == VELO_AST_ATTR_ENUM_MEMBER`, flat or dotted); each variant `IDENT` of the anonymous error `SUM_DECL` minted for `! A \| B` | The constructed `STRUCT_DECL` (the monomorphized clone after retargeting); the member's `ENUM_DECL`; the variant's error `STRUCT_DECL` (stamped at the mint, on every check — the node is the checker's own) | `check_call`'s two constructor arms and `retarget_struct_uses` (clone); `check_expr_attr`'s two enum arms; `errunion_sum_decl` (typecheck_annot.c) | The VM (`compiler.c`): `CTOR_DECL` at the flat and dotted constructor, `emit_enum_member` from the stamp, the TRYPROP variant tag tests; by name only on a checker-less compile. Not read by the C backend yet: its constructor reads the CALL's `rtype`, its enum fold (`enum_member_edecl`) scans by module + name; the `!` that #578 mis-resolved declines natively |
| `named_decl` | An annotation `TYPE` naming a struct, protocol, enum, sum or refinement; a named sum variant; a reference to a `const`, on the literal it folds to; the callee `IDENT` of a call written on a type (`P.make`, `Mode.of`, `Perm.all`, `Pos.of`, `J.from_json`), naming that type | The declaration the spelled name means | `record_named_decl`, at `ty_from_annotation_struct`, `ty_from_annotation_nominal`, the sum variant pass, `fold_const_ref`, and each rewrite that detaches a type-call base. `velo_ast_clone` clears it | The compiler queries only (`--uses`, `--slice`, `--match`); no backend reads it |
| `aux` (on `CALL`) | Every `CALL` node | `velo_ast_call_kind_t` — which builtin/ctor/user-task shape — **but only when the callee is a plain IDENT or a MODULE_MEMBER ATTR**; for a method call (ATTR callee, not MODULE_MEMBER) `aux` instead holds the receiver struct's field/method INDEX, a different number space that happens to share the same ints | `record_call_kind` (typecheck.c) | Every native gate/emitter arm that dispatches on a call's shape; `velo_ast_call_names_tensor_kernel`'s own doc has the full overload warning |
| `aux` (on `ATTR`) | Every `ATTR` node | `>= 0`: a resolved struct field index. `< -1`: one of `velo_ast_reflect_t` (`VELO_AST_REFLECT_NAME/_DESCRIPTION/_FLAGS`, `VELO_AST_ATTR_ENUM_MEMBER`, `VELO_AST_ATTR_MODULE_MEMBER`). `-1`: unused/not yet resolved | `check_expr_attr` (typecheck.c), at the specific arm each shape resolves in | The C backend's field-read/reflection-fold/module-member arms; the VM's own ATTR compile arm re-resolves by name for its own bytecode-index needs (not a re-derivation of a *decision*, a different *representation*) |
| `aux` (on `PATTERN`) | Every `PATTERN` node | `velo_ast_pat_kind_t` (WILDCARD/CAPTURE/LITERAL/STRUCT/OR/SEQUENCE/MAPPING/REFINE) | The parser (initial), rewritten by `check_pattern` (REFINE → CAPTURE, or, naming a struct variant of a sum subject, REFINE → STRUCT with one `_` per field and `b` = the CAPTURE of the matched object; in place, once checked) | Every pattern-walking site in both backends |
| `widen_float` | An int-typed expression flowing into a native `float` slot (local/param/field/return/container element) | Marks an implicit int→float widening so the VM converts eagerly, matching the C `int`→`double` conversion | `mark_widen` (typecheck.c) | The VM's interpreter, at the marked node, to keep its tag in step with the C backend's conversion |
| `derived` | A struct method the checker's `@derive` synthesis injected (`derive_inject`) | "This method was synthesized by a previous check of the same tree, not hand-written" — lets the duplicate-method guard treat a second check's re-synthesis as idempotent rather than a real conflict | `@derive`'s synthesis pass (typecheck_derive.c) | The duplicate-method guard in the struct method-registration pass |
| `mono_clone` / `src_name` / `prog_owned` | A monomorphized generic clone (`TASK_DECL`/`STRUCT_DECL`) | `mono_clone`: exempt from the import-visibility scope (minted, not written). `src_name`: the programmer-facing instantiated name (`max[int]`) for diagnostics/`ps`. `prog_owned`: freed once, by the PROGRAM's pool, not by its parent's ordinary free | Monomorphization (typecheck_decl.c) | `velo_ast_visible_from` (mono_clone); diagnostics/runtime reflection (src_name); `velo_ast_free`/the PROGRAM's `owned` pool (prog_owned) |
| `is_generator` | A `TASK_DECL` with a `-> yields T` return | Marks a generator task (its annotation is rewritten to `List[T]`, but the body keeps `YIELD` nodes) | The parser (initial) — not rewritten by the checker | Both backends' generator-body driver selection |
| `pfor_spawn` | A `SPAWN` synthesized by the `parallel for` desugar, and every `PARAM` of the child it spawns | One marker, both ends of ONE edge: this Array/Tensor argument crosses BY POINTER, uncopied (the no-copy tensor-builder exception to the ordinary spawn-argument copy) | The `parallel for` desugar (gitea #79) | The checker's own array-fence exception; the C backend's spawn-arg gate (`param_arg_copy_kind`); the VM (`VELO_SPAWN_IS_PFOR`) |
| `flag` (on `MATCH`) | A `MATCH` whose subject is a non-`@flags` enum | `enum_match_is_total`: true when the arms' plain member patterns cover every member | `typecheck.c`'s match-totality check | `match_terminates`'s totality test (an alternate route to the same answer an unguarded wildcard/capture arm gives) |

## The `rtype` contract, precisely

Every node `check_expr`/`check_expr_expected` is ever **called on** gets a
non-`NULL` `rtype` on success, by construction: `check_expr`'s wrapper calls
`record_node_type` unconditionally and *also* rejects (`tc_fail`) a residual
`TY_ANY`, so a node of a checked kind that survives a successful check
always has a projected, non-`ANY` type. The verifier's job is therefore not
"does `check_expr` do its job" (it provably does) but **"did every node
that is supposed to reach `check_expr` actually reach it"** — the drift
class this contract exists to catch.

That make the real content of this contract a **map of exemptions**: the
positions where the checker deliberately reads a node by hand (`->text`,
`->aux`, a direct helper call) instead of running it through `check_expr`,
so the node is fully, successfully checked yet legitimately carries no
`rtype`. Each one below was found empirically — by running the Debug-mode
verifier over the real corpus and reading the checker's own code at the
flagged line — not guessed from a static reading of the grammar:

| Position | Why it is exempt |
|---|---|
| A `CALL`'s callee naming a TASK/builtin (`IDENT`, or a `MODULE_MEMBER` `ATTR`) | A selector, resolved by reading `callee->text`/`aux` directly (`check_call`); never a value read through `check_expr` |
| A `CALL`'s callee naming a LOCAL FUNCTION VALUE (`h(1)` where `h: (int)->int` is a local, shadowing no task) | **Not** exempt the way the row above is, and the walker does not currently tell the two apart (a review finding, gitea #323): `check_call`'s dynamic-callee arm calls `record_node_type(tc, callee, csym->ty)` directly (typecheck.c, "persist the callee's function type on its IDENT node... without re-deriving it") precisely so `codegen_gate.c`'s `ctype_of(n->a) == CT_FUNC` arm can read it — this callee genuinely GETS `rtype`. Telling it apart from the row above from the AST alone would mean re-deriving the checker's own shadow/symbol-table resolution, which is exactly what this contract exists to stop a backend from doing — so the walker stays silent here rather than add a second copy of that resolution. Documented as a known gap, not silently assumed away: a regression that stopped stamping this specific shape would not be caught by `ast_verify_resolved_corpus` today |
| A `SPAWN`'s call target (the inner `CALL`, not its callee or its own arguments) | `typecheck.c`'s `VELO_AST_SPAWN` arm calls `check_call(tc, node->a)` **directly**, never `check_expr(tc, node->a)` — the callee/arguments inside that call are still ordinary `check_expr` calls and keep their `rtype` |
| An `ASSIGN`'s `IDENT` target | `check_assign_target` only calls `record_node_type` on it when REASSIGNING an existing binding (`cur != NULL`); a brand-new local (the ASSIGN-shaped twin of an inferred `LET`) is never stamped. Narrowed to "never required" for simplicity, covering both cases |
| An `ASSIGN`'s `ATTR` target itself (its *base*, `target->a`, is an ordinary checked value) | Resolved by reading `target->text` against the base's own (checked) struct type; the ATTR node itself is never passed to `check_expr` |
| The base of an enum-member `ATTR` (`Color.RED`) or a module-member `ATTR` (`m.f`), including a nested double-dot enum base (`mod.Enum.MEMBER`) | Resolved by reading the base's `->text` directly (`enum_lookup`/`module_lookup`); the base names a TYPE or a MODULE, not a value, and is never `check_expr`'d — confirmed empirically (`Color.RED if True else Color.BLUE`: both ATTR nodes are stamped, their shared base IDENT `Color` never is) |
| The bracket of an `Array[F32](n)`/`Tensor[F32,[2]]()` constructor call (aux `VELO_AST_CALL_BUILTIN_ARRAY_NEW`) — a `CALL` whose callee is an `INDEX` | "The bracket is an INDEX shell the CHECKER decides the meaning of" (ast.h's own doc) — the dtype name and shape dims are read directly, never through `check_expr`; confirmed empirically (`Tensor[F32,[2]]()`'s base IDENT, dtype IDENT, and shape LIST + its INT element all lack `rtype`). The CALL's own `rtype` carries everything a backend needs instead. **A tensor VIEW call's bracket (`t.reshape[...]()`/`t.slice[...]()`, any other `INDEX`-callee `aux`) is explicitly NOT this case** — a review finding (gitea #323) caught an earlier cut of this walker treating the two alike: `check_tensor_view` (typecheck.c) explicitly `check_expr`s the receiver AND every bracket argument ("Every node a backend may walk has to carry its type, whether or not the checker needed it" — its own comment recounts the gitea #112 regression this fixed, a declining `t.slice[1, 2]`), so those DO require `rtype` and the walker now requires it there (via `velo_ast_view_recv`/`_arg`), exempting only the `INDEX`/`ATTR` shell nodes themselves. **A call through a function value read by subscript (`fs[0](1)`, `d.values()[0](1)`) is neither**: its `INDEX` callee carries a FUNC `rtype` (it is `check_expr`'d) and is walked as an ordinary expression -- walking it as a view reached the inner call's callee SELECTOR and reported a missing `rtype` the checker never owed (gitea #660) |
| The callee of `Array[F32].from_le_bytes(b)` (aux `VELO_AST_CALL_BUILTIN_ARRAY_FROM_LE_BYTES`, the shape `velo_ast_call_is_from_le_bytes` tests) — an `ATTR` over the same `Array[...]` bracket | The format is the call's own recorded type, so the bracket is read directly, never through `check_expr`, exactly as `ARRAY_NEW`'s is; the walker leaves the whole callee opaque. The argument `b` is an ordinary expression and is walked (gitea #1709) |
| Every bare LITERAL kind (`INT`/`FLOAT`/`STRING`/`CHAR`/`FSTRING`/`DURATION`/`BOOL`/`NONE`) | Narrowed out of the enforced set entirely (not merely exempted at specific positions): a literal's own KIND already names its type, so unlike `IDENT`/`CALL`/`ATTR` there is nothing a missing `rtype` costs a reader that `->text` does not already give it. Confirmed via `Chan(1)`'s capacity argument (`check_call_special_forms`' "a positive int LITERAL" rule reads it by hand) and the `Tensor[...]` constructor's own shape-list INT elements (not a view's bracket args, which are real expressions per the row above) |

`LIST`/`TUPLE`/`DICT`/`SET`/`COMPREHENSION` are **not** exempted the way
bare literals are: their element type is not inferable from the node's kind
alone (an empty `[]`, or a list of structs), and `check_expr_expected`'s own
comment says exactly why — a container literal in an annotated context
that skipped its own `record_node_type` call "would carry no rtype and the
C backend would box it".

## Verification

- **`velo_ast_verify_resolved`** (`src/velo/lang/ast_verify.c`, declared in
  the private `ast_verify.h`) walks a successfully-checked `PROGRAM` and
  reports every node that violates a row above.
- **Debug-only, automatic, free**: `codegen_emit` (codegen_program.c) calls it
  right after the recording check (and any reachability-pruning re-check)
  settles, under `#ifndef NDEBUG`. Every ctest case that reaches native
  emission — `test_lang_codegen`'s ~1750 cases, `fuzz_smoke`'s generated
  programs, every `tools/parity.sh`/`parity-asan.sh` run, the whole
  `examples`/`apps-velo`/`modules`/bench corpus — re-verifies the contract
  for free, with a loud `abort()` naming the offending node(s) the moment
  one is missing a promised stamp, well before any gate/emitter could walk
  into the gap and segfault or silently mis-lower.
- **`ast_verify_resolved_corpus`** (ctest case, `tools/ast_verify_corpus.sh`)
  is the MANDATORY, dedicated sweep: it runs a Debug `velo --emit-c` over
  `examples/`, `apps-velo/`, `modules/*/*.velo`, and `bench/*.velo` (when
  built), so a violation gets a clearly-named failing ctest case rather than
  relying on whichever other gate happens to hit the path first.
  `tests/lang_cases/*.velo` is DELIBERATELY NOT swept here (the script's own
  header has the full argument): every `@case` already runs through the
  identical in-process Debug guard via `test_lang_codegen`, a mandatory,
  always-on ctest case, so sweeping it again through a `velo` subprocess
  per case would just be `tools/decline_census.sh`'s own ~7-8-minute cost
  for no new coverage.

## S2: the corpus-wide reflect/reify round-trip

S1 (above) is the checker's own contract: a resolved field a backend may
read off a node it never had to re-derive. S2 asks a different question of
the SAME curated surface — the `ast` stdlib module's reflect/reify
marshaller (`astvalue.{h,c}`, gitea #50 TM-S3/TM-S7) that lets a `@macro`'s
procedural body inspect and rebuild a `velo_ast_node_t` as ordinary typed
values: does **reflect-then-reify** agree with the **original** node, for
every declaration in the real corpus, not just the shapes
`tests/unit/test_lang_astvalue.c` happened to write by hand?
`src/velo/lang/ast_roundtrip.{h,c}` (reached via the internal
`velo --ast-roundtrip` mode) is that sweep, run over the corpus by
`tools/ast_census.sh`.

**The unit is a `TASK_DECL`**, not an arbitrary declaration — top-level, and
every struct/enum METHOD — because the marshaller's reflect/reify pair is
symmetric only for `Expr`, `Stmt` and `TaskDecl`; `StructDecl`/`Field` are
INPUT-only by design (an item macro injects methods onto the struct it
decorates, never reifies one back into a real declaration), so there is no
reify leg to round-trip a `STRUCT_DECL`/`ENUM_DECL` against.
`TaskDecl.body: List[Stmt]` already reaches every curated statement and
expression shape the corpus contains, so one entry point covers
`Expr`/`Stmt` coverage too. A monomorphized generic clone (`mono_clone`) or
an `@derive`-synthesized method (`derived`) is skipped: neither is
source-written.

**What "structurally equal" means** (`velo_ast_nodes_equal`,
ast_roundtrip.c): `kind`, text bytes, `op`, `flag`, `doc`, `is_generator`
(TASK_DECL) and `label`/`label_len` (FOR/WHILE), and every child
(`a`/`b`/`c`/`items`) recursively, NOT `aux` on a `CALL`/`ATTR`, and NOT
`flag` on a `CALL` (all three are CHECKER-WRITTEN stamps on an
already-checked tree — a CALL's call-kind `aux`, an ATTR's field-index
`aux`, and a CALL's method-rewrite `flag` (`splice_method_receiver`,
typecheck.c) — regenerated by a later check of the reified tree, not a
syntactic fact reify could reproduce from the curated value alone, which
curates none of the three). Every other kind's `aux`/`flag` IS compared,
including inside an `Opaque` clone (below).

**POSITION, gitea #358 (was "deliberately NOT position... by design"
before this slice).** Every curated `Expr`/`Stmt` member now carries its
own trailing `pos: List[SourcePos]` field (ast.velo), and reify restores a
reflected node's REAL `line`/`col`/`mod_id` from it rather than always
stamping the invocation's own anchor — so `velo_ast_nodes_equal` now
compares position too, controlled by a `compare_pos` parameter threaded
through the whole recursion: `true` for the PRIMARY leg (reflect-then-
reify vs. the original), where a mismatch is a real reify bug; `false`
for the PRINT leg (the reified tree vs. a freshly re-parsed PRINTED
snippet), whose own line numbering starts over at its own line 1 and was
never the same coordinate system as the original source's. Exempted by
kind (`node_kind_position_comparable`, ast_roundtrip.c) even on the
primary leg: `TYPE`/`FUNC_TYPE`/`ERRUNION_TYPE`, `PARAM`/`FIELD`/`KWARG`/
`META`, `STRUCT_DECL`/`TASK_DECL`, and `BLOCK` — each reached through a
reflect/reify path `ast.velo` never gave a `pos` field (a TYPE annotation,
an item-macro-only shape, or a TASK_DECL's own top-level body wrapper,
which `TaskDecl.body: List[Stmt]` has no slot to carry at all) and so, by
design, still mints at the invocation's anchor. A TYPE's own bracketed
SHAPE LIST (`Tensor[F32, [2, 3]]`'s `[2, 3]`, a bare `LIST` node reflected
only by its ELEMENTS via `Type.extents`, never the wrapping list itself)
gets the same per-NODE treatment one level down, via a dedicated
`type_bracket_list_equal`: it skips comparing that one LIST node's own
position (it also always mints at the anchor) while recursing into its
elements with the ambient `compare_pos` UNCHANGED — not hard-coded to
either `true` or `false`, so an extent expression's real position is
still verified on the primary leg and still correctly skipped on the
print leg, where it is as synthetic as everything else being compared
there.

**`mod_id` is compared via its EFFECTIVE value, not the raw field.** The
loader stamps `mod_id` on DECLARATIONS only (ast.h's own doc), so an
ordinary statement/expression node's raw `mod_id` is 0 regardless of
which module actually wrote it — but `reify_apply_pos`'s own `SourcePos.
path` round-trip resolves the REIFIED node's `mod_id` to the REAL module
index via `mod_id_from_path`, which is essentially never 0 for a
declaration reached from an imported module. Comparing the raw fields
would then report every such task as a MISMATCH — both sides correctly
naming the same module through two different conventions, not an actual
reify bug. `velo_ast_nodes_equal` threads a `fallback_mod` (the task
being round-tripped own, really-stamped `mod_id`) and computes
`x->mod_id != 0 ? x->mod_id : fallback_mod` for BOTH sides before
comparing — the exact same fallback `reflect_pos` (astvalue.c) applies on
the way in, via `ctx->cur_mod`, so reflect and this comparison read the
loader's own stamping convention identically. Found live: the corpus
sweep's own `autograd_basic.velo` merges in `ast.velo` (through
`autograd`, which imports it), so `ast.velo`'s own printer tasks
(`_join`, `type_to_source`, ...) are reached with a real, non-zero
`mod_id` — the first version of this fix compared raw fields and failed
every one of them.

**Tolerances vs. declines — two different "not a bug" shapes, counted
separately on purpose** (an earlier cut of this gate folded them together
and thereby hid real mismatches — see ast_roundtrip.c's own history
comment on `node_pair_is_fstring_provenance`):

- **DECLINED**: no tree is ever produced to compare. Two reasons today: (1)
  a `has_default`/`is_vararg` parameter (astvalue.h's own documented v1
  reify boundary — reify refuses outright); (2) a **decorated** task
  (`metas.count > 0`) — `TaskDecl` (ast.velo) curates no `@` decorator
  surface at all, so comparing a decorator-stripped reify against the
  original would either silently pass (hiding the drop) or require
  inventing a comparison this module cannot make; declined before reflect
  even runs.
- **TOLERATED**: a real comparison runs, and the trees match up to one
  documented, node-local exception, so the task still counts OK (never
  folded into DECLINED). Two exceptions, both checked INLINE at the
  relevant field/kind comparison so the walk keeps going past them rather
  than stopping at the first one and hiding a later real mismatch: an
  f-string's lint-only desugar-provenance marker (`node->flag`, set only on
  a fresh `STRING` or a `+`-`BINARY` root by `parse_fstring` — neither kind
  curates `flag`, so a `true`→`false` drop on exactly one of those two
  kinds can only be this marker, never a dropped semantic bit — see
  ast_roundtrip.c's `node_pair_is_fstring_provenance`); and the
  pre-existing bare `Array[F32, 8]`-extent gap (gitea #50 TM-S4:
  `reflect_type` misreads a bare INT extent as a nested `Type`, reifying
  back as a `TYPE` node carrying the same digits — a known, pre-existing
  gap, not fixed by S2).

**What `Opaque` means.** Any node kind `reflect_expr`/`reflect_stmt`/
`reflect_type` does not curate a dedicated case for falls back to an
`Opaque` value — a marshaller-private handle wrapping a verbatim
`velo_ast_clone` of the original subtree, meaningful only to the C call
that produced it (astvalue.c's own doc). Reify reads it back as that exact
clone, so an `Opaque` subtree always round-trips byte-for-byte by
construction — never a source of a round-trip MISMATCH, only ever a
"not yet curated" marker. `ast_roundtrip.c`'s `opaque_register` hook tallies
every `Opaque` reflection by its ORIGINAL `velo_ast_kind_t` into the
per-program census `tools/ast_census.sh` aggregates; the highest counts name
the next curation targets. (Since gitea #351 that hook is the C ORIGINAL,
selected by `--ast-census-impl=c`: by default the census is computed by a
compiler pass written in velo, `src/velo/lang/passes/opaque_census.velo`,
which walks the reflected `TaskDecl` and returns the Opaque handles for C to
classify — identical output, held by `test_lang_opaque_census_pass`; see
docs/lang/passes.md.) **S3 (gitea #184/#323, docs/lang/naming.md's R66)
curated `Call.kwargs` (keyword arguments, first per the issue's own text) plus
`Break`/`Continue`/`Char`/`Bytes`/`Duration`/`Cond`/`SetLit`/`DictLit`/`Slice`/
`Sleep`/`Defer` and a decorated `TaskDecl`'s own `metas`** — seeing R66's own
entry for the full field-by-field story and the additive-field hazard it found
(curating a kind that used to be swallowed into one `Opaque` unit can expose an
invariant some unrelated macro module was quietly relying on that unit-ness
for). `MATCH`/`WITH` were the two largest uncurated kinds; gitea #372 curated
both (`With`, `Match`/`MatchArm`/`Pattern`, naming.md R88) so the differential
fuzzer can generate them. A `match` with a sequence, mapping or refinement
pattern, or a module-qualified struct pattern, still reflects whole as
`Opaque`; uncovering the `with` bodies moved the `spawn`/`await`/`select`/
`cancel` nodes inside them into the census, where they are now the largest
uncurated kinds (docs/reports/ast-opaque-baseline.txt).

**The baseline.** `docs/reports/ast-opaque-baseline.txt` holds the
aggregated `KIND count` lines (sorted by kind) from the last accepted
sweep. `tools/ast_census.sh` fails on a REGRESSION (any kind's current
count exceeding its baseline — more nodes fell back to `Opaque` than
before, meaning a curated kind lost its reflect/reify arm or a new
uncurated shape reached the corpus) and reports, but does not fail on, an
IMPROVEMENT (a lower count — coverage grew). Regenerate it by hand only,
never from a ctest run:

```sh
VELO_AST_CENSUS_WRITE_BASELINE=1 tools/ast_census.sh build/src/velo .
```

**A front-end failure is a gate failure, with one named exception.** A
program that never reaches the sweep at all (an unrelated compile error, a
crash) contributes nothing to the round-trip or the census — `tools/
ast_census.sh` fails the gate on any such failure EXCEPT
`src/velo/lang/stdlib/sort.velo`, the one standing, named allow-list entry
(its `_merge` is a GENERIC task never instantiated outside its own callers,
so it fails the front end standalone BY DESIGN, not by regression). A
SIGNAL (segfault/abort) is never read as a skip either, for the same
reason: a crashed program's Opaque counts would otherwise simply vanish
from the aggregate, which can read as coverage IMPROVING.

**The print leg** (`--ast-print-roundtrip`): every task that round-tripped
is ALSO printed via `ast.velo`'s own printer (`task_to_source`) and
re-parsed, comparing the result against the REIFIED tree (not the
original — `task_to_source` has its own documented normalizations, e.g. an
`elif` always prints as an explicit `else:`, so the reified tree is the
apples-to-apples side). Skipped (never a finding) for a task whose
reflection carried any `Opaque` (prints a fixed, unfaithful placeholder), a
body-less task (prints `pass` for an absent body, which re-parses into a
REAL body the reified tree does not have), or a MANGLED, monomorphized
callee name (the lexer refuses to re-read `max___G___int`, so printing it
and re-parsing the result can never succeed by construction). **VM-only
today (gitea #349)**: the printer tasks themselves decline C codegen, so
this leg only ever runs through the VM.
