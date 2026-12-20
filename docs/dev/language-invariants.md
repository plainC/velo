<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# domain.velo invariants and front-end seams

## What This Is

Velo is a C11 cooperative multitasking runtime. It provides a work-stealing multi-core scheduler, stackless coroutine tasks, lock-free inter-thread messaging, and a streaming JSON parser built on top of the task primitives. On top of the runtime it hosts **`domain.velo`**, a statically-typed, Python-like domain language with two backends — a bytecode VM and a C code generator that emits native, boxing-free C. See `docs/lang/README.md`, `src/velo/lang/`, and `examples/*.velo`.

## Domain Language: Statically Typed — No Boxing (load-bearing invariant)

`domain.velo` is **fully statically typed**. Every value has a concrete static type; there is **no gradually-typed `any` and no boxed runtime value that survives type-checking**. This was hard-won (a multi-slice effort that removed `any` from the language), and it is easy to erode one feature at a time — so treat it as an invariant, not a preference:

- **Never reintroduce boxing as a workaround.** When a new construct can't be typed statically, the fix is to *make it static* — add a type, a sum type, or an interface — **never** to fall back on a boxed `velo_lang_value_t` tag / an untyped `any` / a "stays boxed" path. If you find yourself reaching for boxing to make something compile, stop and add the static capability instead. (This mirrors the codegen directive: add the native capability; don't box. See the codegen memory.)
- **The two backends share one checker and must agree.** The bytecode VM runs the recording checker (`velo_lang_typecheck_types`), same as the C backend; a program is accepted/rejected identically by both, and the codegen-parity + `test_lang_parity` suites pin that. A change that makes one backend diverge (or that boxes on one path to avoid a type error) is a regression. One user-ruled exception (2026-11-27, gitea #22): a Domain memory budget (`memory=`) trips at a different point on each backend, because native counts every arena chunk and the VM only its arena-backed kinds (dicts, sets, list cells, structs). The exception is limited to WHERE the limit trips: the language, the checker and the fault's shape are identical, and `docs/domain-memory-budget-design.md` section 4.7 says what is measured.
- **The static replacements for the former `any` uses** (do not undo these): bare `list`/`dict`/`set`/`tuple` annotations are a type error (name the element type); a value that is one of several struct types is a **sum type** `type X = A | B` dispatched by `match`, not `any`; task parameters must be annotated; an unannotated return is inferred and propagated; rendering a struct goes through the **`__str__`** interface (or the opaque `#<Name>`), not a runtime-tag-dispatched generic renderer.
- **Future `any` (not implemented, and not a licence to box now):** an explicit `any` may return *only* as an opt-in escape hatch in the spirit of C's `void *` — the programmer keeps the real type info elsewhere and casts explicitly. It would never be implicit dynamic typing and would never reintroduce a boxed tagged value. Until that lands with an explicit design, `any` stays out.
- **Known non-static residue to shrink, never grow:** return-type inference is FIXPOINT-based for tasks AND (since the fixpoint epic) non-generic struct methods — forward references, chains and mutual recursion all resolve statically, and a genuinely-unjoinable mixed return is a compile error, never a box. Remaining: a GENERIC struct's unannotated method still requires its annotation (clones are checked after Pass 1.5), as do the dunders (their contract checks validate the annotation itself); an unannotated `*args`/`**kwargs` element is a compile error. The VM's `velo_lang_value_t` is still a tagged union (de-boxing the VM runtime is the remaining north-star work). New code must not *add* to the boxed surface; it should move toward removing the tag.

## `domain.velo` Front End — Where Things Live

`src/velo/lang/` (public headers `include/velo/lang/`). The pipeline is
**lexer → parser → type check (+ the `@` meta pass) → a backend**, where a backend
is the bytecode VM (`compiler.c` + `vm.c`) or the C generator (`codegen.c`). Full
language reference: `docs/lang/README.md`.

Seams worth knowing before you touch it:

| Concern | Where | The load-bearing bit |
|---|---|---|
| Diagnostics | `diag.{h,c}` | Three severities — **`error` / `warning` / `note`**. An error is sticky and stops the check; warnings and notes accumulate into a `velo_lang_diag_list_t`. **The front end puts its error in that list too**, so the list is the ONE channel to report from. Each diagnostic carries its own `path` (NULL = the file being compiled) — a merged program has one AST but several sources. `--warnings-as-errors` / `--notes-as-errors` promote a tier; **promotion is the driver's policy**, not the front end's. |
| `@` attributes | `meta.{h,c}` | `@` = **compile-time evaluation**: never executed, never reaches a backend as code. **Two forms, told apart by the bracket** — a **decorator** (`@name[args]`) parameterises the declaration below it (held in its `metas`); an **invocation** (`@name(args)`) is run by the compiler where it stands. What an invocation *produces* depends on position: an **action** in a statement position produces only an effect (`@compile_error`; held in the PROGRAM's `actions` list — *not* in `items`, so no top-level walk has to skip it), while a compile-time **expression** produces a value and is *replaced by it* (`@typeof`/`@field_type` → a type, `@typename` → a string literal, `@has_field`/`@has_method` → a bool literal). `@if`/`@elif`/`@else` does the same for a statement. One action is **CHECKED** (`@compile_assert` — the table's `checked` column): its condition needs the type environment, so the action pass only validates it, the CHECKER evaluates it after signatures exist, and the loader's merge *carries* checked actions into the merged program (fired-where-read diagnostics are never carried — they would fire twice). **`g_attrs` owns the surface** (name, form, position, args) — adding an attribute is a row, not a grammar change; but an attribute whose meaning needs the TYPE ENVIRONMENT (`@typeof`) has that half in `typecheck.c`, the same way the loader owns the module graph while `meta.c` owns what an attribute means about it. Passes run inside the shared type check: actions at the **front** (an action fires as the compiler *reads* it, so `@compile_error` reports itself rather than the type errors of the stub it guards), decorators at the **back**. |
| `@` **expansion** | `typecheck.c` | The forms that evaluate to a piece of the PROGRAM (`@typeof`, `@typename`, `@has_field`/`@has_method`, `@field_type`, `@if`) are **folded away in the front end** — the live `@if` arm is *spliced into the enclosing block*, a `@typename` node is *rewritten into the STRING literal* it evaluates to (its lexeme owned by the PROGRAM's `owned_texts` pool, since it exists in no source file). **The dead `@if` arm is never type-checked**, which is what lets each arm assume its own types. **No backend ever sees a meta node** — which is *deliberately* how the gate/emitter drift trap is avoided here (both backends still carry an explicit arm that fails loudly, for the checker-less compile path). `@typeof` **works inside generic bodies** — a generic task's, and a generic struct's methods: front-end monomorphization (backlog #24) checks each generic body once per instantiation against its own clone, so inside a clone `T` *is* an int and each clone folds its own `@if` arm. |
| The module graph | `loader.c` | `merge_program` keeps every module's **declarations, not the modules**. So any diagnostic *about* a module (a deprecated import, a bad module attribute) can only be raised **in the loader**. `meta.c` still owns what an attribute *means*; the loader supplies the site. The merged PROGRAM node **borrows** the main module's `metas`, and is freed shallowly — never hand it to `velo_ast_free`. **Two things do survive, and only to make the import list a SCOPE**: each decl's `mod_id` (which module declared it — stamped for every module, 0 = main), and the `VELO_AST_IMPORT` nodes themselves (`mod_id` = who wrote it, `import_from` = what it pulls from). They ride in `items` because the checker and BOTH backends must agree on scope — `velo_lang_run_vm`/`velo_lang_codegen_c` re-check with only the PROGRAM node, self-sufficient by contract, so a side table from the loader could never reach them. The rule itself has exactly one copy: `velo_ast_visible_from`. A program the loader never merged is all module 0 with no imports ⇒ everything visible. **A top-level walk that whitelists decl kinds must skip IMPORT explicitly** — `program_is_native` (codegen) ends in a catch-all `return false`, and refused every importing program until it did. |
| Docstrings | `parser.c` (`docstring_ok`) | Always `"""…"""` — a plain `"…"` or an f-string in a docstring position is a **parse error**. Enforcing it in the PARSER (not the checker) is what makes the invariant TOTAL: every AST anywhere, including on the checker-less compile path, has a doc opening with `"""`, and `codegen`'s comment reflow relies on it with no fallback. Module docstring = mandatory; task/method = a note; struct = fully optional and inert. |
| f-strings | `parser_fstring.c` (`parse_fstring`) | Desugared through a **sub-lex**, so the resulting tree's positions index a synthesized buffer the author never wrote. `stamp_position` rewrites the whole subtree with the f-string's real source position — without it, any diagnostic inside an f-string reports itself against **line 1 of the file**. A hole-less f-string desugars to a plain `STRING`; `flag` on the root marks f-string origin. |

## Recursive tree walkers and the C stack

The parser bounds every tree but one shape: nesting (parens, unary
operators, postfix trailers, blocks, types, patterns) stops at
`VELO_LANG_MAX_NESTING` (256) levels, while a flat operator chain is a left
spine up to `VELO_LANG_MAX_CHAIN` (100,000) nodes deep. So a walker that
recurses down a node's `a` slot can meet a 100,000-deep tree; one that never
does is bounded by the nesting budget. The rules:

- **A walker that may descend into an expression is iterative**:
  `velo_ast_visit` / `velo_ast_visit_ex` (a fixed pre-order, optionally with
  `result_type` and `metas`), `velo_ast_visit_slots` (a rewriting walk over
  child slots), or `velo_ast_walk` (the walker queues the children it enters,
  each with its own tag: depth, scope, mode). A worklist that cannot grow
  aborts; it never returns a partial answer. A walker that must keep its
  recursion loops a chain's spine (`velo_ast_spine_collect`,
  `velo_ast_chain_children`) or carries a named depth bound.
- **The native backend loops a chain's spine too.** A recursive gate
  predicate answers the spine bottom-up through a memo (`cg_spine_eval`,
  codegen_internal.h: each spine node's call into `a` returns the answer
  already computed), a scan is a `velo_ast_visit` / `velo_ast_walk`, and the
  emitter lowers a chain whose spine is longer than `CG_CHAIN_FLAT_MIN` (64)
  FLAT (`lower_native_chain_flat`): `(t = (<bottom>), t = (t + b1), ...,
  t)`, one temp per run of a C type, the comma operands grouped 64 to a
  parenthesis (a C compiler recurses on nested parentheses, calls and a
  comma chain), so neither the emitter nor the C compiler nests a level a
  term; an `in`'s container on the spine is assigned first (the VM's
  order). A whole int chain that folds prints as its value. What still
  recurses (into an operand, a block, a pattern) is bounded by nesting: a
  declaration whose depth with a long chain's spine links free
  (`velo_ast_nesting_exceeds`) passes `VELO_AST_RECURSIVE_DEPTH_MAX` (512) is
  declined (`program_has_unwalkable_depth`) before the first gate.
- **The compiler has its own stack, so the budget holds on any host.** What
  still recurses costs 8 KB a level on Debug and 22 KB under ASan (more under
  MSVC `/Od`), and `ulimit -s` is the user's, so the budget is not sized to
  the host. Each public entry point that recurses over a tree hops through
  `velo_lang_front_stack_call` (`velo/lang/front_stack.h`): a short-lived
  thread with a 64 MiB reserved stack, the caller waiting, a plain call once
  already there. The CLI's compile-only modes hop as a whole, in `main.c`,
  because they call plan builders and dumps directly. A VM run stays on the
  host thread. If the thread cannot start, the call runs on the host stack.
  The caller's thread-locals do not cross (the print stream is forwarded);
  a front-end path must not read one. A new public entry that recurses over a
  tree hops too. On the host stack remain the VM run itself and
  `velo_lang_loaded_free` / `velo_ast_free`, whose small frames need about
  64 KB at the budget. A generated program's stack and the C compiler's are
  not covered: `cc1` segfaults on C nested this deep under a 1 MB limit, which
  `tools/parity.sh` reports as exit 4.
- **Pins**: `run_small_stack_walker_tests` (`tests/system/systest/nesting.py`)
  runs one program per walker family on a 1 MB stack, with a 100,000-operator
  chain and one nested at the 256-level limit, in the VM, `--emit-c`,
  `tools/parity.sh` (compiled and run natively) and
  `--ast-roundtrip`, and the costliest nests at the budget in every compiler
  mode (their parity row keeps the default stack, for `cc1`), also under ASan
  (`small_stack_asan`); `test_walk_helpers_order_skip_stop_and_slots` and
  `test_chain_deep_free_clone_and_scan` (`tests/unit/test_lang_parser.c`)
  pin the helpers' order and run them on a 256 KiB stack.

**Census (2026-10-29).** In `src/velo/lang`, 186 recursive walkers became
iterative under gitea #830 S1 (the plan walks, `ast_verify`, the classifier,
the codegen pre-gate scans, `velo_ast_nodes_equal`, and the checker, macro
and VM-compiler walkers). The recursive ones that remain (a call graph's
strongly connected components over functions taking a `velo_ast_node_t`; a
`+N` is that many mutually recursive partners) are each bounded:

*Loops a chain's spine* (26): `fold_bool_form` ast.c +2; `velo_ast_fuse_node_ok` ast.c; `clone_list` ast.c +2; `clone_opaque_shell` astvalue.c +1; `cp_call` cancel_plan.c +2; `cp_default_lambdas` cancel_plan.c; `cp_walk` capture_plan.c; `cp_find_lambdas` capture_plan.c; `escape_da_reads` escape_flow.c; `invariant_check` escape.c +8; `trace_loops` escape_trace.c; `fix_pass` escape_flow.c; `gp_scan` gen_plan.c; `gp_reads` gen_plan.c +2; `warn_uses` meta.c; `trace_spawns` placement.c; `repoint_struct_rtypes` typecheck_decl.c; `reannotate_method_calls` typecheck_decl.c; `subst_tparams` typecheck_decl.c; `clear_widen_stamps` typecheck_decl.c; `dw_find_defers` typecheck_defer.c; `typecheck_run` typecheck.c +5; `fold_invariant_logic_step` typecheck_derive.c +1; `flow_moved_walk` typecheck_flow.c; `place_sites` typecheck_place.c; `find_moves` typecheck_tlsctx.c.

*Never follows the `a` slot, so bounded by the nesting budget*
(56): `velo_ast_stmt_diverts` ast.c +2; `walk_pattern` ast_verify.c; `walk_block` ast_verify.c +1; `reflect_stmt` astvalue.c +4; `pattern_is_curated` astvalue.c; `reflect_pattern` astvalue.c; `reify_expr` astvalue.c +3; `reify_type` astvalue.c; `reify_stmt` astvalue.c +3; `reify_pattern` astvalue.c; `cp_block` cancel_plan.c +5; `cp_walk_decl` capture_plan.c; `collect_pattern_captures` codegen.c; `collect_locals` codegen.c; `emit_gen_if` codegen_async_gen.c +2; `emit_async_branch` codegen_async_branch.c +5; `export_types_mark` codegen_export.c +1; `decl_has_feature_ctx` codegen_feature.c; `native_seq_pattern_ok` codegen_gate.c; `native_pat_fields_ok` codegen_gate.c; `native_int_pattern_ok` codegen_gate.c; `native_str_pattern_ok` codegen_gate.c; `native_enum_pattern_ok` codegen_gate.c; `subtree_domain_depth` codegen_gate_spawn.c; `struct_fields_hold_handle` codegen_native.c +2; `tup_container_token_buf` codegen_eq.c +6; `render_type_ok` codegen_render.c; `lower_tuple_pat_conds` codegen_stmt.c; `lower_tuple_pat_binds` codegen_stmt.c; `lower_pat_conds` codegen_stmt.c; `lower_pat_binds` codegen_stmt.c; `emit_tuple_fault_init` codegen_types.c +1; `visit_stmt_bindings` codegen_types.c +1; `pattern_captures_name` codegen_types.c; `find_pattern_capture` codegen_types.c; `unify_var` compiler.c; `escape_da_block` escape_flow.c +1; `escape_chk_block` escape.c +1; `chk_pattern_binds` escape.c; `gp_pattern_captures` gen_plan.c; `gp_block` gen_plan.c +2; `parse_lambda` parser.c +3; `parse_let` parser.c +7; `field_rtype` struct.c; `repoint_rtype` typecheck_decl.c; `annotation_spell` typecheck_decl.c; `match_terminates` typecheck_decl.c +2; `pattern_names_member` typecheck_expr.c; `adopt_join_type` typecheck_expr.c; `owned_frozen` typecheck_frozen.c; `expr_to_annotation` typecheck_macro.c; `place_decl_fields` typecheck_place.c +1; `place_dunders_of` typecheck_place.c; `pattern_has_refine` typecheck_stmt.c; `unrefine_arm_bindings` typecheck_stmt.c; `pattern_irrefutable_for` typecheck_stmt.c.

*Front-end walkers that follow `a`, each bounded by its own rule*:
- `free_node` ast.c +2: its own spine loop
- `fold_float_const` ast.c: unary minus only (nesting budget)
- `velo_ast_fuse_collect_leaves` ast.c: only a tree `velo_ast_fuse_node_ok` admitted (chain cap)
- `velo_ast_fuse_collect_scalars` ast.c: only a tree `velo_ast_fuse_node_ok` admitted (chain cap)
- `reflect_expr` astvalue.c +5: `VELO_ASTVALUE_REFLECT_MAX_DEPTH` (Opaque past it)
- `reflect_type` astvalue.c: type annotations (nesting budget)
- `build_fuse_steps` compiler.c: only a fused tree (chain cap)
- `fuse_max_depth` compiler.c: only a fused tree (chain cap)
- `compile_lambda` compiler.c +6: operator chains go through `compile_expr_chain`'s spine loop
- `cc_scan_insts` compiler.c: DEAD: no caller (delete)
- `escape_ecls` escape.c: loops an `and`/`or` spine
- other binaries do not recurse
- `spine_frozen` typecheck_frozen.c +2: its own spine loop, capped
- `members_fresh` typecheck_frozen.c: `?:`/`!` only (nesting budget)
- `decl_carries_handle` typecheck_place.c +1: type declarations, memoised
- `node_roots_at_self` typecheck_stmt_pattern.c: postfix trailers (nesting budget)
- `path_to` typecheck_tlsctx.c: `TLSCTX_MAX_PATH`
- `annotation_mentions` typecheck_types.c: type annotations (nesting budget)

*Native backend (gitea #827, S2).* Spine-looped: `native_expr_ok` (and
with it the `chain_native_ok` SCC), `node_uses_binding_beyond_reads`,
`binding_value_escapes` (+ `binding_escapes_children`),
`velo_lang_scope_mints_nothing` (escape_mints.c, a spine loop); the shared may-fault rule
`velo_lang_fault_expr_cannot_fault` (fault_plan.c, a conjunction: its
spine is a loop); `lower_native_expr` (flat lowering past 64). Iterative
(`velo_ast_visit` / `velo_ast_walk`): `node_uses_receiver_beyond_rw`, the
Domain escape and join counts, `native_count_withs`,
`native_count_user_calls`, `emit_async_scope_mark_fields`,
`subtree_targets_this_continue`, the three generator site collectors,
`count_name_idents`, `future_awaits_mint_paired`, `node_builtin_eu_type`,
`collect_nest_eq_shapes_node`, `nested_tryprop_walk` and
`chan_park_operand_ok` (loops), `future_take_paired_with_mint`,
`binding_reads_futures_once`, the five `codegen_gate_park.c` jump walkers,
`list_holding`, `chan_safe_mentions`, `stmt_of_call`, `chan_join_walk`
(spine loop), `chan_mentions`, `subtree_mints_chan`,
`subtree_domain_depth`, `cp_record_chans`, `find_struct_inst`,
`collect_struct_insts_rec`, `find_tryprop_root_union_type`,
`frame_reads_resolve`. `node_is_pure_dup` refuses a chain past 64 (it
lowers to temps, never one C expression twice). The rest of that list
never follows a chain's spine: statement and block walkers
(`native_block_park_count`, the `lower_walker_outer_jump` and
`hoist_comprehension_stmt` SCCs, `push_byref_copy_call`, which lowers its
value through `lower_native_expr`), patterns (`tuple_alt_binds_nothing`),
nested comprehensions, `attr_store_base_ok` (postfix trailers) and the
tensor fusion pair (`fuse_chain_divides`, `fuse_scalar_expr`: only a tree
`velo_ast_fuse_node_ok` admitted), all within the nesting budget.

*Added on master alongside S1*: `share_walk` typecheck_frozen.c and
`tc_note_captures` typecheck_frozen.c are iterative; `visit`
typecheck_handlemove.c loops a chain's spine; `frozen_any`
typecheck_frozen.c +3 loops a chain's spine (`binary_interior`) and
otherwise follows literal members (nesting budget);
`arg_holds_lambda` typecheck_sig.c and `arg_awaits_binding`
typecheck_sig.c cap at 32; `stamp_audit_walk` typecheck_audit.c (Debug
only) caps at 4096; `subtree_mints_chan` and `cp_record_chans` are iterative (S2).
*Added with #802 M6*: `expr_frozen` typecheck_frozen.c loops a BINARY
chain's spine at depth >= 1 (`binary_frozen`); `call_share_walk` queues
the arguments a callee may return on `share_walk`'s worklist.

## Further details

The front-end seams table:

| Concern | Where | Load-bearing bit |
|---|---|---|
| Diagnostics | `diag.{h,c}` | Severities `error`/`warning`/`note`; an error is sticky and stops the check; fired-where-read diagnostics are never carried by the loader merge (they would fire twice); the front end's error goes in the same `velo_lang_diag_list_t`. Each diagnostic carries its own `path`. Promotion (`--warnings-as-errors`/`--notes-as-errors`) is the driver's policy. |
| `@` attributes | `meta.{h,c}` | `@` = compile-time evaluation, never reaches a backend as code. Decorator `@name[args]` vs invocation `@name(args)` (action in statement position → PROGRAM's `actions`, not `items`; expression → replaced by its value). One action is CHECKED (`@compile_assert`; carried by the loader merge). **`g_attrs` owns the surface** — adding an attribute is a row; meaning needing the type environment (`@typeof`) lives in `typecheck.c`. Actions run at the front of the check, decorators at the back. |
| `@` expansion | `typecheck.c` | `@typeof`/`@typename`/`@has_field`/`@has_method`/`@field_type`/`@if` are folded away in the front end; the dead `@if` arm is never type-checked; **no backend ever sees a meta node** (both still carry a loud-failing arm for the checker-less path). Works inside generic bodies (monomorphization checks each clone). |
| Module graph | `loader.c` | `merge_program` keeps declarations, not modules, so diagnostics about a module are raised in the loader. The merged PROGRAM node **borrows** the main module's `metas` and is freed shallowly — never hand it to `velo_ast_free`. `velo_lang_run_vm`/`velo_lang_codegen_c` re-check from the PROGRAM node alone (self-sufficient by contract), so a loader side table can never reach them. Each decl's `mod_id` and the `VELO_AST_IMPORT` nodes therefore ride in `items` as the import SCOPE (rule: `velo_ast_visible_from`, one copy). **A top-level walk that whitelists decl kinds must skip IMPORT explicitly** (`program_is_native` ends in a catch-all `return false`). |
| Docstrings | `parser.c` (`docstring_ok`) | Always `"""…"""`; plain/f-string in a docstring position is a parse error (enforced in the PARSER so it is total; codegen's comment reflow relies on it). Module docstring mandatory; task/method a note; struct optional. |
| f-strings | `parser_fstring.c` (`parse_fstring`) | Desugared through a sub-lex; `stamp_position` rewrites the subtree with the f-string's real position (else diagnostics report line 1). Hole-less f-string → plain `STRING`; `flag` marks origin. |
