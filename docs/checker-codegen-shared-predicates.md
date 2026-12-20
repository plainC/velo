<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Checker/codegen shared predicates (gitea #316)

`#287` and `#290` each found the same defect shape: a fact the checker had
already decided (a `match`'s totality, which arms a divert) was **re-derived**
independently in `codegen.c`, and the two copies disagreed on a reachable
program — one producing uncompilable C (`#287`), the other a silent
VM/native value divergence (`#290`). Both were fixed the same way: move the
predicate to `ast.c`/`ast.h` as the ONE definition (`velo_ast_match_is_total`,
`velo_ast_stmt_diverts`/`velo_ast_block_diverts`/`velo_ast_match_diverts`),
with `typecheck.c` reduced to a thin wrapper and `codegen.c` reading the same
function. `#316` is the audit this comment thread promised: walk the rest of
`codegen.c`/`codegen_gate.c`/`codegen_stmt*.c`/`codegen_seq.c`/
`codegen_async.c` and the VM compiler (`compiler.c`) for the same shape —
"the checker already knows X; a backend re-derives X by its own means, and
the two answers can drift."

For each candidate below: the checker's own copy (file:function), each
backend's copy, whether a reachable program can make them disagree (probed
with `--emit-c`/`--why-not-native`/`tools/parity.sh` where the shape looked
reachable), and the verdict — **UNIFIED** (moved to one copy in this slice),
**FILED** (a real duplicate, follow-up work, reproducer given), or **not a
duplicate** (same name/shape but a deliberately different question, or the
checker already forecloses the input by rejecting the program outright).

## Audit table

| Predicate | Checker copy | Backend copy | Can disagree? | Verdict |
|---|---|---|---|---|
| Match totality (`match_is_total`) | `typecheck.c` (now a wrapper) | `codegen.c` `lower_native_match` | Yes — fixed pre-#316 | **UNIFIED** (`#287`, done before this slice) |
| Statement/block/match divergence (`stmt_diverts`/`block_diverts`/`match_diverts`) | `typecheck.c` (now wrappers) | `codegen.c` `lower_native_match`'s per-arm fold | Yes — fixed pre-#316 | **UNIFIED** (`#290`, done before this slice) |
| Callee/value task resolution for CALL and IDENT/module-ATTR value position | `typecheck.c` `check_task_sig_call` / IDENT+ATTR value arms, via `resolved_decl` | `codegen.c` `callee_task_decl`/`ident_value_task_decl`/`module_value_task_decl`; VM's own `fn_lookup`/`local_get` | Yes — fixed pre-#316 (a local closure shadowing a same-named `@extern`) | **UNIFIED** (`#315`, done before this slice) |
| Reflection base-name resolution (`<task>.__flags__`/`.__doc__`/`.__name__`) | `typecheck.c`'s reflection arm (`sig_lookup`) | `codegen.c`'s reflection ATTR arm: `find_task_by_name(cg, mod, n->a->text, n->a->text_len)`, a fresh by-name scan | Not demonstrated — both sides already route through `velo_ast_reachable_as`, so no probed input disagreed; a second, independent name scan is exactly the shape `#315` closed for CALL/IDENT and this arm was the one place it wasn't extended to | **UNIFIED in this slice** — `resolved_decl` now stamped on the reflection ATTR's base IDENT (`typecheck.c`, mirroring `record_resolved_decl`'s existing IDENT-value site); `codegen.c` reads it first, falling back to `find_task_by_name` only when the recording check never ran. See `ast.h`'s `resolved_decl` doc, third bullet. |
| Definite assignment / maybe-unassigned (`sym_t.maybe_unassigned`, `#272`) | `typecheck.c` only | none | N/A — a program with an unassigned-on-some-path read is a **compile error**; no backend ever sees it | **not a duplicate** — the checker forecloses the input, so there is nothing for a backend to re-derive |
| Loop-variable immutability (`for x in ...: x = ...`) | `typecheck.c` (`check_stmt`'s FOR case, "cannot change the loop variable") | none | N/A — rejected at compile time | **not a duplicate**, same shape as maybe-unassigned |
| Definite return / "does every path return" (`#77f02bbe`, "a non-None task must definitely return") | `typecheck.c` `check_definite_return` (+ its own `stmt_terminates`/`block_terminates`/`match_terminates` — a **different, narrower** predicate than `stmt_diverts` on purpose: task-exit only, not `break`/`continue`) | none | N/A — a fall-off-the-end path on a non-`None` return type (other than `None ! E`, whose fall-off is the ok half) is a compile error; this is what closed the exact "native returns the match subject, VM returns 0" divergence that motivated it | **not a duplicate** — same "reject the input" pattern; codegen never needs to ask "does this always return" because the checker has already refused every program where it doesn't |
| `struct_satisfies_protocol` | `typecheck_types.c` — exact satisfaction: name, arity, receiver mutability and `annotation_eq` of every param/return type. | `codegen_native.c` READS it (the name-only codegen copy was removed in gitea #828); `codegen_struct.c` `struct_provides_slot` (name, C **ctype**, receiver mutability) decides which `case` arms the dispatch helper writes — a ctype-level question, so a documented, intentionally different one. | No — one rule. | **UNIFIED** (#828) for the boundary-copyability / graph-node / held-handle walks; `struct_provides_slot` is not a duplicate. |
| Lambda free-variable capture set (RESOLVED by #567 S0: `src/velo/lang/capture_plan.c` is the one copy, both backends read it; the text below is pre-fix) | none (the checker never needs an explicit capture list — it resolves free names through its ordinary scoped symbol table) | `compiler.c` `lambda_collect_captures` (proper lexical scoping: tracks a `bound` set through nested `VELO_AST_LAMBDA`/`VELO_AST_COMPREHENSION` scopes, so a name shadowed by a nested comprehension's own loop variable is correctly *not* captured) vs. `codegen_types.c` `collect_lambda_caps`/`is_bound_in_task` (a flat, non-scope-aware walk: "is this name bound *anywhere* in the enclosing task", with no comprehension/nested-lambda scoping at all) | **Probed, currently unreachable.** The native LAMBDA gate (`codegen_gate.c` `VELO_AST_LAMBDA` arm) only admits an `(int)->int` shape: exactly one param, and `ctype_of(n->a) == CT_INT` for the *whole body*. A comprehension can only appear in `for x in [comprehension]:` statement position in native codegen — probed directly: `sumlist([q for q in range(3)])` as a bare statement already declines (`codegen_gate.c:7019`, "this statement does not lower natively") *before* any lambda is involved, so a comprehension can never appear as a lambda body sub-expression today, and a nested lambda literal is likewise never `CT_INT`. So the two algorithms cannot currently be handed an input where they'd disagree. | **FILED as follow-up** (dormant divergence, not a live bug): if the lambda ABI ever widens past `(int)->int` — or comprehensions become admissible as inline expressions — `collect_lambda_caps` will silently over-capture a name that a nested comprehension/lambda actually shadows. See "Follow-ups" below for the reproducer shape and the fix direction. |
| `annotation_eq`/param-type comparisons used by `struct_satisfies_protocol` (checker) vs. ctype comparisons used by `struct_provides_slot` (codegen) | see protocol row above | see protocol row above | covered above | (rolled into the protocol row) |
| `velo_ast_bind_call` (argument binding: positional/keyword/default resolution against a signature) | `typecheck.c` (checker's own call-checking) | `compiler.c` (`compile_bound_args` via `velo_ast_bind_call`), `codegen.c`/`codegen_gate.c` (same) | No — already the ONE shared `ast.c` function every caller (checker, VM, native) calls; a comment at `compiler.c:2091` and `compiler.c:4885` explicitly documents that a by-name re-derivation *used to* be a second copy and was closed | **not a duplicate** — already unified (pre-existing, confirmed still the case) |
| Comprehension/for-loop element type | `typecheck.c` (does not stamp a type on the `COMP` node itself — "the checker stamps no type on the COMP node") | `compiler.c` `binding_ctype`-equivalent (VM) and `codegen_types.c` `binding_ctype` (native) BOTH independently derive the element type from the iterable, but a comment at `compiler.c:2740` explicitly says this is "a rule codegen already owns (`binding_ctype`)" — i.e. the VM's derivation is documented as matching codegen's by construction, not a second invention | Not probed further — pre-existing, heavily cross-referenced code; out of scope to re-derive from scratch in this slice | **not a duplicate** — two call sites computing the same structural rule from the same AST shape (iterable's element type), cross-documented as required to agree; no checker-side opinion exists to drift from |
| `@extern` `Out[T]` argument count (velo-facing argc vs. C arity) | descriptor built once (`velo_lang_extern_desc_t`) | `compiler.c` reads `ed->nparams - ed->nouts - ...` from the descriptor, explicitly NOT re-scanning the declaration — its own comment documents a **historical** version of this exact bug ("a bare `Out` with no `[T]` … only the checker's … kept them in step" until the descriptor became the one source) | Already fixed, pre-#316 | **not a duplicate** — already unified; found and confirmed while combing `compiler.c` for "second copy" language |
| `Array[T](n)` / `Array[T,n]()` construction recognition | Checker tags the CALL's recorded type (`call_is_array_new`) | Both `compiler.c` and `codegen.c` read the CALL's own recorded type rather than re-parsing the subscript bracket; `compiler.c`'s own comment: "Re-deriving them here would be a second copy of that decision on a second axis" | Already fixed, pre-#316 | **not a duplicate** — already unified |
| TRYPROP unwrap for a `for x in gen()!` generator pull | Checker resolves the shape once | `compiler.c` `for_iter_gen_fn` explicitly returns the unwrapped node as an out-parameter specifically "so there is exactly ONE copy of this test" — its own comment names the failure mode of a second copy as a SEGFAULT, not a diagnostic | Already fixed, pre-#316 | **not a duplicate** — already unified; representative of the general pattern this whole area follows |

## Divergences found and fixed in this slice

**Reflection base-name resolution** (`<task>.__flags__`/`.__doc__`/`.__name__`).
No *demonstrated* divergence — `sig_lookup` (checker) and `find_task_by_name`
(codegen) both ultimately gate on `velo_ast_reachable_as` with the same
`(program, mod, name)` triple, so a probed reachable program could not be
made to disagree. But this was a textbook instance of the exact residue
`#315`'s own doc comment on `resolved_decl` warns about: a fresh by-NAME
scan downstream of a checker resolution that has already happened, exactly
the "IDENT in a value position" shape `#315` stamped — just for the ATTR
reflection arm's *base*, which `#315` didn't reach because that code path
returns before `check_expr`'s general IDENT arm runs on the base node.

Fix: `typecheck.c`'s reflection arm now captures the `sig_t *` from
`sig_lookup` and calls `record_resolved_decl(tc, bnode, rsig->decl)` on the
base IDENT (mirroring the existing bare-task-value stamp at
`typecheck.c:13361`). `codegen.c`'s reflection ATTR arm reads
`n->a->resolved_decl` first, falling back to `find_task_by_name` only when
the recording check never ran (unreached in production — same posture as
`callee_task_decl`/`ident_value_task_decl`). `ast.h`'s `resolved_decl` doc
comment gained a third bullet documenting this node shape.

Verification:
- `tools/parity.sh examples/reflection.velo` — `PARITY ok`, unchanged (31).
- `tools/check_gen_fresh.sh ./build/src/velo modules` — 15/15 fresh (byte-identical emission for every checked-in generated unit).
- `--emit-c` over every file in `examples/` diffed byte-for-byte against the
  pre-change binary — **zero differences** (a pure refactor: no emitted C
  changed for any example).
- New regression pin `reflection_uses_resolved_decl_stamp`
  (`tests/lang_cases/codegen/`,
  `test_codegen_reflection_uses_resolved_decl_stamp` in
  `tests/unit/test_lang_codegen_*.c`), `assert_codegen_value` == 60 (VM and
  native agree, confirmed via `tools/parity.sh` before writing the unit
  pin too).
- **No teeth pin/`teeth_run.sh` for this one, deliberately**: there is no
  demonstrated divergence to plant-and-revert — the old and new code compute
  the *same* answer on every probed input, so reverting `codegen.c`/
  `typecheck.c` to the pre-fix state would not make the new test fail. Its
  value is closing the "re-resolve by string lookup instead of reading the
  stamp" pattern on sight (as gitea #316 asks), not fixing a live bug. This
  is called out explicitly so a future reader does not go looking for teeth
  that were never claimed.

## Follow-ups (not implemented this slice)

### Lambda capture-set duplication (`compiler.c` vs `codegen.c`)

**Filed as gitea #341.** Reproducer and fix direction are recorded here.

`compiler.c`'s `lambda_collect_captures` performs proper lexical-scope
tracking: it threads a `bound` name set through nested `VELO_AST_LAMBDA`/
`VELO_AST_COMPREHENSION` scopes, so an identifier that is actually bound by
a *nested* comprehension's own loop variable (or a nested lambda's own
parameter) is correctly excluded from the outer lambda's capture set.
`codegen_types.c`'s `collect_lambda_caps` (used by both the native gate and
emitter to decide the closure struct's env layout) does not: it walks the
whole body uniformly and asks only "is this name bound *anywhere* in the
enclosing task" (`is_bound_in_task`), with the lambda's own top-level
parameter as the only excluded scope. A name that is actually shadowed by
a nested comprehension/lambda would be misclassified as an outer capture.

**Confirmed currently unreachable**: the native `(int)->int` lambda ABI
(`codegen_gate.c`'s `VELO_AST_LAMBDA` arm) requires the *entire* lambda
body to be `ctype_of(...) == CT_INT`, and a comprehension cannot appear as
an inline sub-expression in native codegen at all — probed directly with
`sumlist([q for q in range(3)])` as a plain statement (not even inside a
lambda): it already declines at `codegen_gate.c:7019` ("this statement does
not lower natively"). A nested lambda literal is likewise never `CT_INT`
unless immediately invoked, and native call sites require an IDENT/ATTR
callee, not an inline lambda literal. So no reachable native program can
currently exercise the divergence.

**Reproducer, once reachable** (e.g. if the lambda ABI widens beyond
`(int)->int`, or comprehensions become an admitted inline expression): a
task-local `q: int` outside a lambda, whose body contains
`[q for q in range(N)]` referencing `q` *only* inside the comprehension.
The VM's `lambda_collect_captures` would correctly capture nothing for
`q` (it is bound by the comprehension's own scope); `codegen_types.c`'s
`collect_lambda_caps` would incorrectly add `q` as a captured outer local.
Whether this is merely a wasted/unused capture (harmless, possibly an
"unused variable" warning under `-Werror`) or an actual wrong-value bug
depends on the exact emitted C scoping at the point this becomes
reachable — worth re-probing with `tools/parity.sh`/`tools/parity-asan.sh`
at that time rather than guessing now.

**Suggested fix direction**: give `collect_lambda_caps` the same nested-
scope bound-tracking `lambda_collect_captures` already has (thread a
`bound` name array through `VELO_AST_LAMBDA`/`VELO_AST_COMPREHENSION`
sub-nodes exactly as `compiler.c` does) rather than inventing a shared
`ast.c` predicate from scratch — the two backends want different *output*
shapes (VM: local slot indices; native: name/len pairs matching a task's
own binding lookup), so the natural unification is "port the VM's
scope-tracking algorithm into codegen.c's version", not a single shared
function. This is real design/plumbing work (>~100 lines touching both the
gate and the emitter's env-struct layout, plus new codegen-parity pins for
whatever shape first makes it reachable) — deferred rather than attempted
speculatively against an unreachable input.
