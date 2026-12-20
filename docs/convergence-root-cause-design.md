<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Root cause of VM/native divergence -- design round (gitea #563)

## Current state (2026-10-16): DEC-563-1..8 RULED (all recommendations); S0-S9 LANDED (S9's one named D2 residue CLOSED by #616, 2026-10-23)

**What this is.** The #412/#533/#544/#545-#548 families each converge ONE
domain. This round asks what produces them and which fix removes it: (a)
#323's resolved AST, (b) #325's gate-as-dry-run, (c) one shared mid-level IR
(#400). Every `file:line` and count is from master `bcfd7a11` (§2).

**The finding (§1-§2).** A backend re-derives FOUR kinds of thing with
different cures. K1 FACTS the checker resolved (types, names, indices):
#323 S1-S3 already exposes them (`rtype`, `aux`, `resolved_decl`); residue
is the VM's by-name lookups (`compiler.c` reads `resolved_decl` 0 times and
resolves 15 task/struct names by `fn_lookup`/`struct_lookup`). K2
PREDICATES over the checked tree (diverts, totality, placement, escape,
waits, the cancel plan): the shared-TU pattern of #316/#228/#154/#447
works and BOTH backends read it.
K3 LOWERINGS -- an ORDERED list of obligations (exit edges: defers, joins,
rewinds, generator frees; fault sites; crossing copies; statement shapes):
NO shared copy. The exit edge is written in 3 emitters (VM `compiler.c:5126`,
native sync `codegen_stmt_lower.c:1185`, native async
`codegen_async_branch.c:775`) plus 5 gate arms, each from its OWN floors
(`n_defers`/`entry_n_defers`/`co->domains[]` 31 lines; `n_eu_defers`/
`domain_marks` 88). K4 RUNTIME behaviour (render, numerics, fault text):
shared headers (`int_ops.h`, `cgkeyed.h`, `cgstr.h`, `slot.h`, `faultmsg.h`)
are the cure, already being applied. **The families are K3 and K4; (a)
retires K1, (b) retires only the gate/emitter class, only (c) retires K3.**
**Cost (§2.6):** 242 of 1,664 commits since 2026-07-01 (14.5%) name a divergence.

**Recommendation (§3.4, §4): (c) in #323's clothing -- no new tree.** The IR
is a LOWERING PLAN: per-task side tables computed ONCE over the checked AST
by a shared TU (the `cancel_plan.c` shape: obligations + positions, a
`--dump-*` trace, a unit test cross-checking BOTH backends), consumed by the
VM compiler, both native emitters AND the gate. First table: exit edges
(#400's first step; the cancel plan is its seed, `cancel_plan.h`). Then
fault sites, crossings (#344's semantic half), statement shapes. (b) is a
PRINCIPLE, not a dry run: the planner is total (`-Werror=switch`), so an
unplanned construct declines before any emitter runs; (a) is its data model.

**Slices (§5), corpus-identical (VM output AND `--emit-c`; at S6 only
newly-native programs differ) until S9:** S0 plan TU (Fable) -> S1 VM, S1b
`resolved_decl` (Opus) -> S2 native sync (Opus) -> S3 native async (Fable)
-> S4 loop levels, rewinds, GEN_FREE (Opus) -> S5 fault sites = #544 S2
(Fable) -> S6 the gate reads the plan, #319 widens (Opus) -> S7 #344
crossing half (Opus) -> S8 #320 (Opus) -> S9 #423 order (Fable); Sx LANDED.
**Sequencing (§6):** #560/#547/#548/#544 independent lanes (#429 in #548's);
#546 = Sx+S6+S7; census: `docs/gate-predicate-census.md` (S6 = 15 B rows); round 2: `docs/gate-convergence-design.md`.
**DECs (§7) RULED 2026-10-15.** **Measure + gaps (§9):** #372; #567-#570.

**LANDED:** S0 `exit_plan.c` + `--dump-exit-plan` + recorder cross-check;
S1 (+S1b) the VM, S2/S3 native sync/async escapes, S4 target levels + loop
table (5,483 identical); S5 fault SITES as a plan table (`fault_plan.c`,
`--dump-fault-plan`; 5,502 identical, 1,421 probes 0 DIVERGE); S6 the GATE
reads the plan (`cg_gate_plan_exit`): 11 class-B rows widened (§5 S6 row,
#319 included), 4 kept as plan-keyed declines; 6 programs flip native,
5,502 identical. S7 the crossing table's semantic half (`crossing.c`:
mode + req per edge x type row), read by the checker, the VM's spawn
snapshot / channel envelope, escape.c's copy classes and `cg_crossing`;
5,524 identical (emit-c AND bytecode). S8 (#320): the task-top walk and
its gate switch over `classify_async_stmt` (5,538 identical). **S9 (#423,
BEHAVIOUR):** a sync-called callee runs natively as the VM's inline frames
— the runtime hands off at its three edges (`velo_scheduler_queue_task_
front`; the spawn, the cancel signal, the terminal credit: `types.h`
`velo_credit_record_t::sync_call`) and the cancel chain's CALL_JOIN waits
for the CALL's future, not the slot; 366 of 5,543 programs' `--emit-c`
change by exactly that one landing line; p09's VM listing is now native's
at `--cores 1`, cancelled and uncancelled (§5 S9 row). The one D2
residue S9 did not close — NESTED sync calls under a cancel — is CLOSED
by #616 (`velo_nursery_cancel` descends the sync-call chain;
`docs/lang/execution-order.md` D2). **What remains,** not a slice
of this round: #545 closes (its hunt list lives in
`test_lang_exit_plan.c`'s corpus, §6); #400 is closed into this round or
re-milestoned for the later tables (§5's tail); the K1 residue (the VM's
15 by-name lookups, #323 S4) and #372's concurrency knob (reads
`docs/lang/execution-order.md` §3.2) are their own issues.

---

## 1. What "re-deriving a decision" means, precisely

The issue text says every divergence family "is a second copy of one
decision". Reading the two backends shows the copies are not all the same
kind of thing, and that matters because each kind has a different cure
and a different candidate retires it.

| kind | what a backend re-derives | example | where the ONE copy could live |
|---|---|---|---|
| **K1 FACT** | a thing the checker already RESOLVED: a type, a declaration, a field index, a call kind | `p.f` -> field index; `f(x)` -> which `TASK_DECL` | the AST node (`rtype`, `aux`, `resolved_decl`) -- #323, SHIPPED S1-S3 |
| **K2 PREDICATE** | a yes/no (or small enum) over the checked tree | does this statement divert; is this spawn pinned; does this call wait; what escapes this scope | a shared TU both backends call -- #316/#228/#154/#447, SHIPPED for 9 predicates |
| **K3 LOWERING** | an ORDERED list of obligations a construct owes at a point, computed from lexical state the backend keeps while walking | `return` inside two Domains: value, this scope's defers, its join, the outer scope's defers, its join, task defers, rewinds, jump | NOWHERE today -- each walker keeps its own floors and re-runs the order |
| **K4 RUNTIME** | what a value DOES at run time: render, hash, wrap, fault text, fault position | `print([1.5, None])`; `-INT64_MIN`; "range step cannot be zero" | a shared static-inline header both runtimes compile -- `int_ops.h`/`cgkeyed.h`/`cgstr.h`/`slot.h`/`faultmsg.h`, the #412/#533/#544 playbook |

The census (§2) sorts every sampled decision into one of the four. The
candidates (§3) are then judged by which kinds they retire, and the issue
map (§4) by which kind each open issue is.

## 2. Census

### 2.1 Where the code is (LOC, master `bcfd7a11`)

| layer | LOC | files | note |
|---|---|---|---|
| checker `typecheck*.c` + `typecheck_internal.h` | 41,989 | 15 | one copy, both backends run it (`vm.c:6437`, `codegen_program.c:1757`) |
| VM compiler `compiler.c` | 8,053 | 1 | ONE statement walker `compile_stmt_core` (1,060 lines, `:5315`), one expression walker `compile_expr_core` (2,076 lines, `:2517`); 61 `case VELO_AST_*` arms |
| VM interpreter `vm.c` + `vm_ops_*.inc` | 11,770 | 13 | 150 opcodes (`include/velo/lang/vm_ops_*.spec` rows) |
| VM builtins `native.c` | 3,912 | 1 | holds the VM's render walk (`render_rec`, `:401`) |
| native gate `codegen_gate*.c` | 9,201 | 5 | 53 `*_ok` predicates defined here (79 across all `codegen*.c`); 191 `CG_DECLINE(` call sites across all `codegen*.c`, 165 of them here and in `codegen_classify.c`; `native_stmt_ok` alone is 822 lines (`codegen_gate_stmt.c:67`) |
| native classify + feature latches | 5,893 | 2 | `classify_async_stmt` -> 29 `cg_stmt_shape_t` values (`codegen_internal.h:3283-3343`) |
| native sync emitters (`codegen.c`, `codegen_stmt*.c`, `codegen_expr.c`, `codegen_task.c`, `codegen_program.c`, `codegen_native.c`, `codegen_struct.c`, `codegen_types.c`, `codegen_ctype.c`, `codegen_eq.c`, `codegen_render.c`, `codegen_cross.c`) | 29,371 | 13 | `lower_native_stmt_body` 1,502 lines (`codegen_stmt_lower.c:428`); `lower_native_expr` 3,880 lines (`codegen_expr.c:93`) |
| native async emitters `codegen_async*.c` | 15,852 | 6 | `emit_async_branch` 787 lines (`codegen_async_branch.c:321`); `emit_native_async_run` 2,032 lines (`codegen_async.c:2485`, the #320 top-level chain) |
| native extern/export | 5,972 | 2 | |
| `codegen_internal.h` | 4,420 | 1 | |
| **all `codegen*.c`** | **67,389** | **31** | |
| shared passes `escape.c`, `cancel_plan.c`, `prune.c`, `placement.c` (+ their 4 headers) | 5,141 | 8 | the K2 precedent; `escape.c` alone has 98 `case VELO_AST_*` arms |
| shared runtime headers `int_ops.h`, `cgkeyed.h`, `cgstr.h`, `slot.h`, `faultmsg.h` | 1,876 | 5 | the K4 precedent |
| native-only runtime headers `cgrt.h`, `cgobj.h`, `cgarray.h`, `cgsock.h`, `cgfile.h`, `cgexport.h`, `tensorkern.h` | 6,593 | 7 | |

`velo_ast_kind_t` has 72 node kinds (`include/velo/lang/ast.h`; the
header's 150-odd `VELO_AST_*` identifiers also name pattern, call and
reflect kinds). Statement-kind
switches exist in 2 functions of `compiler.c` and in 14 `codegen*.c`
functions; the five native shape switches over `cg_stmt_shape_t` are
`native_block_park_count` (`codegen_async.c:350`), `emit_async_branch`
(`codegen_async_branch.c:349`), `domain_branch_ok`
(`codegen_gate_spawn.c:1751`), `while_is_recv_loop` (`codegen_gate_park.c:512`)
and `async_branch_ok` (`codegen_gate_park.c:1561`) -- the #312 result, with
`emit_native_async_run` still outside it (#320).

### 2.2 Per-kind arm counts

How many places each control-flow node kind is handled, by walker family
(`case VELO_AST_<kind>:` counts; the native async family dispatches on
`CG_STMT_*` shapes instead, so its column is the shape-arm count where one
exists):

| kind | VM `compiler.c` | native sync emitters | native async (shape arms) | native gate + classify | checker | `escape.c` | `cancel_plan.c` |
|---|---|---|---|---|---|---|---|
| RETURN | 1 | 3 | 2 (`CG_STMT_RETURN`; +3 shape arms in gate files) | 3 | 2 | 1 | 1 |
| BREAK / CONTINUE | 1 | 2 | 2 (`CG_STMT_BREAK_CONTINUE`; +3 in gate files) | 3 | 2 | 1 | 1 |
| FAIL | 1 | 1 | 2 (`CG_STMT_FAIL`; +3 in gate files) | 2 | 2 | 1 | 1 |
| TRYPROP (`!`) | 1 | 0 (+13 `*tryprop*` helpers, §2.3 b) | (`CG_STMT_TRYPROP_ROOT`) | 1 | 1 | 2 | 1 |
| DEFER | 1 | 4 | -- | 2 | 1 | 2 | 1 |
| WITH (Domain / file) | 1 | 2 | (`CG_STMT_WITH_DOMAIN`) | 3 | 6 | 2 | 1 |
| SPAWN | 2 | 0 | (`CG_STMT_SPAWN_BIND`) | 1 | 6 | 2 | 1 |
| AWAIT / SELECT | 1 / 1 | 1 / 2 | (`CG_STMT_AWAIT_*`, `CG_STMT_SELECT`) | 0 / 3 | 5 / 5 | 1 / 2 | 1 / 1 |
| MATCH | 1 | 3 | (`CG_STMT_MATCH`) | 3 | 2 | 3 | 1 |
| FOR / WHILE | 1 / 1 | 4 / 4 | (`CG_STMT_LOOP_COOP/_RECV/_PARK`) | 3 / 3 | 7 / 5 | 4 / 2 | 1 / 1 |
| YIELD | 1 | 1 | -- | 1 | 1 | 1 | 0 |

The `return` edge, concretely, has an arm in: `compiler.c:5530`
(`compile_stmt_core`), `codegen_stmt_lower.c:1185` (`lower_native_stmt_body`),
`codegen_async_branch.c:775` (`emit_async_branch`), `codegen_async.c:351`
(`native_block_park_count`), `codegen_stmt.c:380` (`scope_node_mints_nothing`),
`codegen.c:2812` (`collect_locals`), `codegen_gate_stmt.c:328`
(`native_stmt_ok`), `codegen_gate.c:645` (`stmt_tryprop_park_prop`),
`codegen_gate_spawn.c:1456` and `:1782` (`stmt_kind_is_known_statement`,
`domain_branch_ok`), `codegen_gate_park.c:609` and `:1842`
(`while_is_recv_loop`, `async_branch_ok`), `cancel_plan.c:561`,
`escape.c:2163` -- 14 arms, of which 3 EMIT the edge, 2 are shared passes,
and the rest classify or count.

### 2.3 Representative decisions, each traced to both sides

**(a) The exit edge -- K3.** The order "value first, then this scope's
defers, then its join, then the outer scopes' defers and joins, then the
task-level defers, then rewinds, then the jump" is restated per emitter:

| side | where | from what lexical state |
|---|---|---|
| VM | `emit_exit_defers` `compiler.c:5126` (one join per scope being left, `emit_defer_bodies_range` + `emit_join_park`), called from the RETURN arm `:5530`, FAIL `:5495`, BREAK `:5989`, TRYPROP `:2520`; rewinds `loop_rewinds` `:5182`, `emit_scope_rewind` `:5216`, `instance_rewinds` `:5239`; `emit_return_gen_frees` `:5262` | `co->n_defers` (18 lines), `co->domains[i].entry_n_defers` (10), `co->domains[` (10); 31 distinct lines |
| native sync | RETURN arm `codegen_stmt_lower.c:1185` (three generator sub-shapes before the plain one), `lower_eu_defer_bodies_down_to` `codegen_stmt.c:2652`, `lower_eu_defer_bodies` `:2707`; rewinds `cg_instance_rewinds` `:406`, `cg_loop_rewinds` `:421`, `lower_scope_rewind` `:487`, `lower_sync_edge_rewinds` `:542`; `defer_body_break_escapes` `:610` | `cg->n_eu_defers` (55 reads across `codegen*.c`), `sync_loop_ctx` chains |
| native async | RETURN arm `codegen_async_branch.c:775` whose comment numbers "the four pieces" and says the order "is the whole correctness argument"; `emit_domain_exit_joins` `codegen_async_domain.c:1110`; `lower_async_edge_rewinds` `codegen_async_branch.c:29` | `cg->domain_marks[]` / `n_domain_marks` (34 reads: 19 in `codegen_async_branch.c`, 7 `codegen_async_domain.c`, 3 `codegen_async_gen.c`, 2 `codegen_task.c`, 2 `codegen_async.c`, 1 `codegen_stmt.c`); with `n_eu_defers` 88 distinct lines |
| shared | `cancel_plan.c` computes the SAME obligation chain for the CANCEL edge only, from the checked AST, once, for both backends (`cancel_plan.h`: "the escape.c pattern, and the seed of #400's exit-edge layer"); `escape.c` answers what a scope's exit may rewind | -- |

Each backend's `return` therefore agrees with the others by DISCIPLINE (the
async arm's comment cites `compiler.c`'s `emit_exit_defers` as the seam it
mirrors), not by construction. The #400 evidence list (#183, #383, #387,
#391, #393, #394 -- all closed in 0.1.1) and #423 (open) are this row.

**(b) Error-union edges (`!`, `fail`, ok/err halves) -- K3.** The VM has
one TRYPROP arm (`compiler.c:2520`) that reuses `emit_exit_defers`. Native
has 13 `*tryprop*` functions across 6 files: `emit_async_tryprop_hoist_open`
/ `emit_async_tryprop_edge` / `tryprop_ok_name` (`codegen_async_branch.c:174`,
`:272`, `:302`), `lower_eu_tryprop_hoist` / `_ok_bind` / `_preamble`
(`codegen_stmt.c:2988`, `:3105`, `:3130`), `native_tryprop_root_ok` /
`tryprop_park_operand` / `stmt_tryprop_park_prop` (`codegen_gate.c:562`,
`:606`, `:637`), `find_tryprop_root_union_type` / `tryprop_root_union_type`
(`codegen_types.c:1798`, `:1866`), `inline_tryprop_union_name`
(`codegen_classify.c:2908`), `collect_tryprop_root_eu_temps`
(`codegen_async.c:1105`). The shape of the edge (where the err half goes,
which defers run with `error_exit=true`) is re-stated in the sync and async
emitters separately.

**(c) Fault SITE and TEXT -- K3 (site) + K4 (text).** Position: the VM's
per-chunk statement table (`record_position`, `compiler.c:519`) vs native's
emitted `velo__sites[]` + a first-wins thread-local slot
(`codegen_task.c:989`; `cgrt.h`). #544 §3 measured 33
divergences in 660 probes, six root causes: F1-F3 POSITION (which statement
a fault is blamed on: head conditions, lambda bodies, the fused recv loop),
F4 behaviour + message + position, F5 behaviour, F6 message; the dunder
sub-VM position class (#366/#463) was already fixed by #416 and is not
among the 33. Text: both backends read `faultmsg.h` since #544 S1
(#367; the VM's 84 sites go through `vm_fault_text`/`nat_fault_text`).

**(d) Crossing and placement -- K2 (placement) + K3 (crossing).**
Placement IS shared: `velo_lang_spawn_placement` (`placement.c`) reads
markers the checker stamps (`typecheck_place.c`); read 2x in `compiler.c`,
4x in `codegen*.c`. Crossing is not: `cg_crossing` (`codegen_cross.c`, 869
LOC, one table of edge x type class -> SHARE/COPY/BORROW/MOVE/DECLINE) is
native-only by ruling DEC-314-1; the checker keeps two rules of its own,
`mark_moved_spawn_args` (`typecheck_expr.c:1200`) and `chan_elem_boundary_ok`
(`typecheck_types.c:2680`), each cross-referencing the table in a comment;
the VM copies by a different mechanism (the copy-on-cross rule keyed on the
object header's `owner` word, `vm.c` around `:2295`, COW_VALUE), so a cell
the table says COPY and the VM shares is a behavioural asymmetry parity
only sees when the copy is mutated. #344 is the slice that lifts the SEMANTIC half below codegen.

**(e) The Domain allow-list -- K2 (checker) restated in the gate.**
`native_domain_ok` (`codegen_gate_spawn.c:2261-2303`) declines for five
reasons: no body block; nesting past `VELO_CG_MAX_DOMAIN_DEPTH` (a NATIVE
capacity -- the emitter's scope stack); `domain_names_bind_innermost`
(`:1347`) -- a RESTATEMENT of the checker's "`d.cancel()` must name the
innermost open Domain" (`typecheck_stmt.c:2297-2310`, #58/#96); a non-int
deadline (a native capability); a rebound spawn-future name (a native
lifetime rule); then the body cascade. One of five is the #546 class. On
the VM there is no allow-list any more: CLAUDE.md's `is_domain_stmt` does
not exist in `compiler.c` (grep: 0 hits; CLAUDE.md fixed 2026-10-16); the VM compiles any statement in a
Domain body and keeps two defence-in-depth rejections (`spawn` / `cancel`
outside a Domain, `compiler.c:4325`, `:5971`) plus its own cap of 64
(`:6162`) against native's `VELO_CG_MAX_DOMAIN_DEPTH`.

**(f) Rendering -- K4.** Two walks over the same grammar: the VM's
`render_rec` (`native.c:401-557`, a RUNTIME walk over `velo_lang_value_t` by
the recorded `velo_lang_type_t`) and native's `lower_render`
(`codegen_render.c:710`, a COMPILE-TIME walk by `cg_ctype_t` that emits one
C statement per element kind; its own doc says "mirrors `render_rec` in
`native.c` byte-for-byte"). Shared pieces: `velo_lang_float_shortest_repr`
(`formatlang.c:235`), `velo_cgstr_repr` (`cgobj.h:587`). Everything else
(quoting of a nested str, `None` inside a container, depth cut-off, enum
by name, struct `#<Name>` / `__str__`) is two copies kept in step by
discipline. #547.

**(g) Numeric edges -- K4.** `int_ops.h` holds ONE copy of 11 operations
(`ifloordiv`, `imod`, `iadd`, `isub`, `imul`, `ineg`, `ipow`, `slice_bounds`,
`slice_count`, `hash_i64`, `hash_bytes`), included by both `value.h` and
`cgrt.h`. The VM wraps `+ - *` and unary `-` through `velo_lang_iadd` / `isub`
/ `imul` / `ineg` (`vm_ops_scalar.inc:64`, `:70`, `:76`, `:207`). Native
routes only `/ // % ** << >>` through helpers (`codegen_expr.c:776-786`:
`velo_cgdiv_f`, `velo_cgfloordiv_{i,f}`, `velo_cgmod_i`, `velo_cgpow_i`,
`velo_cgshl_i`, `velo_cgshr_i`) and emits `+ - *` as the raw C operator,
relying on `-fwrapv` in `tools/codegen_parity.cflags` (and
`src/CMakeLists.txt:313`, `:725` for the checked-in units) -- a COMPILE-FLAG
contract rather than an emitted call, which a user's own compile does not
inherit, and which does nothing for a constant-folded overflow (#429,
`-Werror=overflow`, parity exit 4). Float->int conversion is per site: 35
`(int64_t)` casts in `native.c`, 17 in `codegen_expr.c`, 27 in `cgobj.h`, 3
in `cgrt.h`, 1 in `vm_ops_scalar.inc` (#548; #537 was one such site).

**(h) Method and field resolution -- K1, with a VM residue.** The checker
resolves `p.f` once and stamps the index (`annotate(node, idx)`,
`typecheck_expr.c:1550`: "the backends read fields by this index"); the VM
emits `GET_FIELD node->aux` (`compiler.c:4570`), native reads `call->aux`
in `callee_method_owner_decl` (`codegen.c:1215`). `resolved_decl` (#315/#323)
is read natively through named chokepoints (`callee_task_decl` etc.) and
NEVER by the VM: `compiler.c` has 0 reads of `resolved_decl` against 105 of
`rtype` and 34 of `aux`, and resolves task and struct names itself:
`fn_lookup` at 6 call sites (`:2669`, `:3685`, `:4310`, `:4390`, `:4524`,
`:5005`) plus `module_fn_lookup` at 4, `struct_lookup` at 3 (`:2548`,
`:3644`, `:4745`) plus `module_struct_lookup` at 2, `enum_decl_lookup` at
1 -- 15 sites a `resolved_decl` read could replace. NOT in that set:
`local_get` (13 sites, the VM's own slot representation, not a checker
decision) and the 7 fixed-name `struct_lookup(co, "ValueError"/"IoError",
...)` builtin-error lookups. `method_of` (`codegen.c:1180`) is a by-name
scan over `decl->b` on the native side. The shadowing class #315 closed
natively is therefore still open on the VM in principle (dormant: the
checker rejects the ambiguous programs it found). `docs/lang/resolved-ast.md`
is stale on two points here: the VM's check IS recording (`vm.c:6437`),
and the VM's ATTR arm reads `node->aux`, not the name.

**(i) Statement shapes -- K3 (native-internal).** `classify_async_stmt`
(29 shapes) is the one classification the five native shape walkers read;
the VM has no sync/async split and no shape notion -- its one walker emits
parks inline (`emit_park`). The sync emitter `lower_native_stmt_body` does
not read the classifier either (it switches on node kind). So the native
backend itself has THREE statement dispatch vocabularies (node kind in the
sync walker and the gate, shapes in the async walkers, and
`emit_native_async_run`'s own top-level chain, #320).

**(j) Generators -- K3.** VM: `for_iter_gen_fn` (`compiler.c:4974`),
`emit_return_gen_frees` (`:5262`) and the `GEN_*` opcodes; native:
`codegen_async_gen.c`, 1,481 LOC, 19 functions. The instance-scope rules
(#228 S4) were written on both sides against one predicate
(`velo_lang_scope_value_escapes`, read 3x each).

### 2.4 What is already ONE copy (the precedent the plan builds on)

| shared thing | since | VM reads | native reads | checker reads |
|---|---|---|---|---|
| `velo_ast_bind_call` (argument binding) | pre-#316 | 7 | 16 | yes |
| `velo_ast_reachable_as` / `velo_ast_visible_from` (name scope) | #26/#315 | 4 / 2 | 6 / 3 | yes |
| `velo_ast_stmt_diverts` / `_block_diverts` / `_match_is_total` | #287/#290 | 0 / 0 / 0 | 0 / 2 / 2 | wrappers |
| `velo_lang_spawn_placement` (`placement.c`) | #447 S1/S2 | 2 | 4 | stamps |
| `velo_lang_scope_value_escapes` (`escape.c`) | #228 S1 | 3 | 3 | -- |
| `velo_lang_cancel_plan_*` (`cancel_plan.c`) | #154 S1 | 10 | 14 | -- |
| `waits.h` (can this call suspend) | #154 S0 | via plan | via plan | `typecheck_defer.c` |
| `cg_crossing` (`codegen_cross.c`), `cg_expr_operands` (`codegen_seq_operands.gen.inc`, 69 rows) | #314 / #313 / #324 | 0 | all | 0 |
| `int_ops.h`, `cgkeyed.h`, `cgstr.h`, `slot.h`, `faultmsg.h` | #412 / #533 / #544 | runtime | runtime | `cgstr.h` numeric parse |

Two things stand out. The K2 shared-TU pattern has a complete template:
one `.c` under `src/velo/lang/`, a contract header with an exact READER
list (`cancel_plan.h`, `placement.h`), a `--dump-*` / `--why-not-*` trace in
`include/velo/cli_options.spec`, and a unit test that cross-checks the
shared answer against BOTH backends (`tests/unit/test_lang_cancel_plan.c`).
And the VM reads `diverts`/`totality` 0 times -- not because it re-derives
them but because a stack VM emits the jump regardless; a shared table is
only read where a backend has a decision to make.

### 2.5 The decline surface (what the gate is for)

`examples/*.velo`: 206 of 206 lower natively with zero `--why-not-native`
lines (measured at `bcfd7a11`; the ctest gate `examples_lower_natively`
enforces it). A full `tools/decline_census.sh` run at `bcfd7a11` with
`VELO_DECLINE_CENSUS_LANG_CASES=1` (report under the probe directory):
5,434 programs, 3,736 native, 153 declined (67 in `lang_cases/codegen`, 35
`typecheck`, 24 `vm`, 12 `parity`, 7 `escape`, 3 `placement`, 2
`cancel_plan`, 1 `meta`, 2 `parser`), 1,545 other (no `main`,
checker-rejected). Of the decline RECORDS, the three cascade rows
(`native_block_ok`, `program_is_native`, `task_inst_is_native_impl`) are
148 + 144 + 130; the first LEAF rule is `async_call_inputs_alias_free`'s
struct-argument proof (30), then `native_domain_ok`'s body cascade (22),
non-native param types (10), the labelled-break-through-a-park-free-`for`
rule (9), `parallel for` (7), a `match` pattern (6). The gate's job today
is the 153, and the leaf rules are capability gaps (#397's class A) or
lifetime proofs, not restated checker rules -- the restatement in §2.3 e
(`domain_names_bind_innermost`) declines NOTHING in the corpus (0 records
across the 52 rules) and is kept in step only by discipline; the crossing
cells of §2.3 d do decline (`native_spawn_ok` 4 + 3, the sync-call-to-async
cells 2 + 2), but as native capability, which is the half that stays.

### 2.6 What the duplication costs (measured)

- `git log --since=2026-07-01`: 1,664 commits; 242 (14.5%) have "diverg" in
  the subject or body; 102 of the 764 since 2026-09-01 (13.4%); 277 name a
  gate AND an emitter; 809 mention parity.
- #400's six-issue evidence list closed in 0.1.1; the same class filed
  #549-#554 (six root causes from one 660-probe hunt) on 2026-10-14, with
  #558 (gate/emitter) and #559 (a shared wrong answer) beside them, and
  #423 is open. The rate is flat, not falling.
- `docs/dev/adding-constructs.md`'s rule ("check EVERY block context, in
  BOTH backends") exists because a new statement kind is five arms (VM,
  native sync, native async, gate, classifier) and a missing one is a
  segfault (the `pass`-in-Domain story).
- The three exit-edge emitters total roughly 1,060 + 1,502 + 787 lines of
  walker, and the floors they keep in step are read on 31 + 88 lines.

## 3. The candidates

### 3.1 (a) #323 resolved AST -- "the checker's results as data"

**What it is.** Already shipped for K1 (S1 the contract + verifier, S2
reflect/reify round-trip, S3 curated `ast` surface). The extension this
round would mean: stamp LOWERING facts too -- per-node side fields such as
"this `return` leaves N Domain scopes, these defers are armed", "this
statement is a park on both/native/VM", "this spawn argument crosses by
COPY".

**What it retires.** K1 entirely (done) and, if the VM is taught to read
`resolved_decl` (DEC-563-5), the VM's by-name residue (§2.3 h). Stamped
lowering facts would retire SOME K3 -- but a stamp per node is the wrong
shape for an ORDERED obligation list: the exit edge is a path (scope by
scope), not a fact on the `return` node, and writing it as node fields
makes every reader re-assemble the order. That re-assembly is the thing
that drifts.

**Cost.** Low for what is done; small for the VM read (S1b below, 15
sites). For K3 it is (c) wearing node fields -- same cost, worse shape.

**Risk.** Low. The verifier (`ast_verify.c`, 663 LOC) already enforces the
contract over the corpus.

**Does not retire.** K3's order, K4, the gate/emitter class.

### 3.2 (b) #325 gate as a dry run of the emitter

**What it is.** Run the emitter against a throwaway `cg_t`, decline on the
first unsupported arm, delete the gate.

**What it retires.** The gate/emitter DISAGREEMENT class structurally
(#558's "the gate accepts, the emitter emits uncompilable C"; the
`pass`-in-Domain segfault). That class is real and is CLAUDE.md's own
headline trap -- but it is NOT VM/native divergence: a program the gate
wrongly admits either fails to compile (exit 4, visible) or segfaults the
emitter (exit 6, visible). A silent VM/native disagreement needs both
backends to ACCEPT and to LOWER differently; (b) touches neither backend's
lowering.

**Cost.** The emitter is 67k LOC with side effects the gate does not have:
name allocation (`codegen_alloc.c`), the C-expression arena, per-task
state-number allocation (`codegen_async_domain.c`), temp counters, the
feature latches. Dry-running it means every one of those is either
re-entrant or snapshotted; emit time doubles for a lowering program; and
every `return false` in 79 predicates must become an emitter-side decline
with a reason (`CG_DECLINE(` has 191 call sites today: 165 in the gate and
classify files, 16 in `codegen_native.c`'s `task_inst_is_native_impl`, 9 in
`codegen.c`'s `program_is_native` -- 190 in gate functions -- and exactly 1
in an emitter, `codegen_async_domain.c:577`; the emitters otherwise
`assert`). #325's own text calls it large; this census agrees: it is a
rewrite of the gate's 9.2k LOC into the emitters' 45k, not a deletion.

**Risk.** High: an emitter that must be total over the AST is an emitter
with a decline arm in every walker -- the five-arms problem again, in the
other direction.

**Does not retire.** K1-K4. Its PRINCIPLE (one pass that is total, so
"unsupported" is a decline not a crash) is right and is adopted by the plan
(§3.4); its MECHANISM is not needed once the gate reads the plan (S6).

### 3.3 (c) One shared mid-level IR (#400)

**What it is.** #400 proposes "a typed, mid-level lowered form produced
once after the checker, consumed by both the VM bytecode compiler and the
C emitter" -- control flow and exit edges, parks and awaits, scope marks
and rewinds, defers (incl. on cancel), Domain joins, fault sites.

**Two readings, very different costs.**

*(c-tree)*: a NEW node tree (a CFG or a three-address form) lowered from
the AST, with both backends rewritten as consumers. Cost: the 171k LOC of
front end + backends is keyed on `velo_ast_node_t`; `escape.c`,
`cancel_plan.c`, `placement.c`, the curated `ast` sum, the reflect/reify
round-trip (#323 S2), the verifier, velofmt and the velo-written passes
(#351/#377) all walk the AST. A second tree needs its own verifier,
printer, position stamping and round-trip, and either both backends
rewrite their walkers (the 1,060 / 1,502 / 787 / 2,032-line functions)
or the tree is consumed by a SIXTH walker that re-derives what it needs
from the AST anyway. Risk: a year-scale rewrite that cannot keep the
corpus identical slice by slice, because a walker is either on the old
input or the new one.

*(c-plan)*: the IR is the checked AST PLUS per-task side tables -- a
LOWERING PLAN -- computed once by shared TUs in the `cancel_plan.c` shape:
obligation lists keyed by AST node, positions keyed by AST node, each with
a trace and a cross-check test. Both backends keep their walkers and their
output format; what changes is WHERE a walker gets an order from. The
cancel plan already IS this for the cancel edge ("the obligation tree over
the checked AST, consumed by both backends", `defer-on-cancel-design.md`
§8). That §8 proposes, as #400's first step, retargeting the inlined
`return`/`fail`/`!` copies onto the cancel LANDINGS and deleting
`emit_defer_bodies_range`'s copies -- which changes emitted code. The plan
here reads OBLIGATIONS and keeps each backend's inline body emission, so
S1-S4 stay byte-identical; moving the bodies out of line onto landings is
a later, behaviour-preserving-but-text-changing slice the plan makes
possible, not a prerequisite.

**What (c-plan) retires.** K3: the exit edge (§2.3 a, b, j), fault sites
(c), the crossing's semantic half (d, with #344), the Domain allow-list's
restated rule (e), and -- once the gate reads the plan -- every gate arm
that restates an emitter decision (#546). It retires #545 by construction
and gives #320 its target.

**Cost.** S0-S4 (exit edges, both backends, the gate) is sized in §5 at
six lanes; each lane deletes floor-reading code (45 VM sites, 89 native)
and replaces it with plan reads. Measured analogue: #154's cancel plan was
one Fable lane for the TU + test (S1, est. 1 in its §9 table) and two more
for both backends' consumers.

**Risk.** Medium, contained by the slice rule: no slice changes VM output
or `--emit-c` text until S9. The riskiest slice is S3 (the async emitter's
floors are the most-read, 34 `domain_marks` sites). The plan's own bug
class is "the plan and a backend's live stack disagree" -- which is exactly
what `test_lang_cancel_plan.c`'s cross-check catches, and what S0's test
must do for exit edges before any consumer exists.

**Does not retire.** K4 (rendering, numerics, fault TEXT): those are
runtime behaviours and the shared-header playbook (#547, #548, #544 S1/S3/
S4) continues unchanged. K1's VM residue (DEC-563-5, a small slice).

### 3.4 Staged combination: (a) as the data model, (c-plan) as the layer, (b) as a principle

- (a) is the substrate: the plan keys on AST nodes and reads `rtype`,
  `aux`, `resolved_decl` and the placement markers; it adds no new node
  fields except an optional cache pointer (DEC-563-2).
- (c-plan) is the layer: one shared TU per table, each total over the
  constructs it covers (`-Werror=switch`, no `default`).
- (b)'s principle: a construct the planner has no arm for is a PLAN-TIME
  decline with a named reason, raised before any emitter runs, so for every
  planned construct the gate and the emitter cannot disagree -- they read
  the same table. The dry run itself is not built.

## 4. Issue map

| issue | kind | what it is | retired by |
|---|---|---|---|
| #323 resolved AST | K1 | S1-S3 shipped; residue = VM by-name reads | (a); S1b (DEC-563-5) |
| #325 gate dry-run | gate/emitter | the class, not the mechanism | principle adopted in S0/S6; mechanism NOT built (DEC-563-4) |
| #400 shared lowered layer, exit edges first | K3 | the (c-plan) proposal, milestone 0.2.0 | THIS round's S0-S4 are #400's first step; re-milestone or close into #563 |
| #545 control-flow lowering twice | K3 | defer/errdefer/finally order, Domain joins, cancellation, spawn order, generators, error-union edges, match/select arms; ALSO a targeted divergence hunt per edge class, every difference filed | S0-S4 (edges, rewinds, GEN_FREE), S5 (fault sites), S9 (#423); the HUNT is NOT done by this round -- S0 carries it as the probe corpus of `test_lang_exit_plan.c` (§6); match/select ARM lowering stays per backend (it is K3 only where an arm diverts -- covered by the exit plan) |
| #546 checker rules restated in the gate | K2-in-gate | crossing, placement (shared already), Domain allow-list, what a park may name | S6 (gate reads the plan; `domain_names_bind_innermost` deleted), S7 (#344); census: `docs/gate-predicate-census.md` |
| #547 rendering | K4 | two render walks | NOT this round: one render core over `slot.h` + `cgstr.h` (its own design round, as filed); independent lane |
| #548 numeric edges | K4 | `+ - *` wrap by flag natively; per-site casts | NOT this round: `int_ops.h` twins (`velo_lang_f2i`, emitted `velo_lang_iadd` calls or a documented `-fwrapv` requirement for user builds); S9 takes #429's constant shapes |
| #544 one fault message and position | K3 (site) + K4 (text) | F1-F6 filed; S1-S5 planned | S5 here = #544 S2 (ONE position rule as a plan table); #544 S1/S3/S4 (text, renderer) independent |
| #320 top-level dispatch onto `classify_async_stmt` | K3 native-internal | `emit_native_async_run`'s own chain | S8 (after S3, so the migrated chain reads the plan once) |
| #344 crossing semantic half shared | K3 | checker's MOVE + channel-element rules vs `cg_crossing` | S7 (LANDED: `crossing.c`) |
| #366 dunder sub-VM fault position | K3 site | VM-side position loss | #544 says FIXED by #416 for the 22 dunder shapes; close with a parity row; S5 guards it |
| #367 VM reads `faultmsg.h` | K4 text | DONE by #544 S1 (84 sites) | closed |
| #423 sibling-child interleave order | K3 behaviour | native drains the slot, VM runs frames inline | S9 after DEC-563-6; the plan makes the order ONE rule both read |
| #429 wrapping arithmetic | K4 + const fold | the five failing shapes are emitted C CONSTANT expressions that hit `-Werror=overflow`; runtime wrap is a flag; two compiler-internal negations (`const_int_index` `typecheck_types.c:545`, `tuple_const_pos` `codegen_render.c:62`) | NOT this plan (needs nothing from S0-S8): a codegen constant fold through `velo_lang_ineg`/`iadd` or emitting the `int_ops.h` helpers for `+ - *`, in #548's lane, after DEC-563-7 |
| #463 `__hash__` fault line in a set literal | K3 site | VM blames the literal, native the dunder | #544 §3.2 says fixed by #416 (`2431ed59`); close with the parity row; S5 guards |
| #509 items 1 (nested field read in the read-only proof), 3 (nested async call) | gate capability | declines, safe | not divergence; #310's shape; unaffected |
| #509 item 2 recv-loop fault line | K3 site | = #544 F3 #551 | #551 now; S5 guards |
| #558 nested lambda make-function | gate/emitter | emitter emits uncompilable C | #558's own fix (unique naming or a decline); the (b) principle in S6 would have declined it only if lambdas were planned -- they are not in S0-S8 |
| #559 generator method on a None receiver | shared wrong answer | both backends skip the check | not divergence; a #552-style None guard at generator entry on both sides (own slice) |
| #561 VM str-key ops record | K4 | two thin adapters | #533 residue; independent |
| #412 S1 residue (`__hash__` fault line in a struct-set literal) | K3 site | = #463 | as #463 |
| #341 lambda capture set | K2 | VM scope-aware, native flat | RESOLVED by #567 S0 (`capture_plan.c`, one set both backends read); the row below is the pre-fix text. Was: dormant until #101; the fix the issue and `checker-codegen-shared-predicates.md` prescribe stands -- port the VM's scope tracking into `collect_lambda_caps`, sharing the ALGORITHM, not one function (the outputs differ: slot indices vs name/len pairs) |
| #368 struct self-comparison `a == a` uncompilable natively | gate/emitter | the same class as #558 (`-Werror=tautological-compare`) | #368's own fix (`velo_cgptrcmp_opaque`); unaffected by the plan |
| #319 buried park-free escape in a Domain declines | gate | gate cannot see through a nested `if`/`match` | S6 widens it: the plan knows every escape's scopes, so the gate's decline goes |
| #99 defer on panic | DEC | both backends agree today | unchanged; when ruled, the plan carries the panic edge as one more obligation kind |

Every open divergence in the list is K3 (retired by the plan), K4 (retired
by the shared-runtime playbook already running), or a bug with its own
small fix. None is retired by (b)'s mechanism alone.

## 5. Staged migration

Rules every slice obeys: the corpus (~5,200 `@case` blocks across
`tests/lang_cases/`, 206 examples, 16 modules, the apps) produces IDENTICAL
VM output and IDENTICAL `--emit-c` text before and after (the #412 slice
standard), `tools/count_native.sh` is identical or grows, and a slice that
deletes a backend copy proves the plan carried it by a PLANT (revert the
plan read, the pin fails). One lane each. "Fable" marks the slices where
the representation or the riskiest emitter changes; "Opus" the mechanical
consumer and deletion slices (the queue-cadence note of 2026-10-13 limits
new Fable lanes: with this design in hand S0 and S5 can go to Opus; S3 is
the one to keep on Fable).

| slice | what | proof | lane |
|---|---|---|---|
| **S0** | **LANDED 2026-10-15** (the plan reads cancel_plan.c's walk through `plan_walk.h`; the cross-check runs over the shape table, every codegen case, examples and apps-velo, and found no disagreement; native GEN_FREE / REWIND are cross-checked on the VM only, the native side is S4's). `src/velo/lang/exit_plan.c` + `include/velo/lang/exit_plan.h`: per task, for every ESCAPE (`return`, `fail`, `!` propagate, `break`/`continue` with level, a Domain's fall-through) the ordered obligations -- defer ranges per scope (LIFO, with the `error_exit` flag per range), the join per scope left, loop/instance rewinds, generator frees, the fault-site stamp -- computed from the checked AST and the SAME lexical walk `cancel_plan.c` performs (share its block/loop/scope bookkeeping, one walker); `--dump-exit-plan`; `--dump-bytecode` (NEW: a per-chunk listing over the existing `velo_op_name`/`velo_op_info` table, `src/velo/lang/bytecode_ops.c:36`/`:46`, generated from `vm_ops.spec` by #410 and consumer-less today, so S1 can prove VM byte identity, DEC-563-8); `tests/unit/test_lang_exit_plan.c` with the shape table AND the cross-check: for every escape in the corpus the plan's obligation list equals what `compiler.c`'s live `n_defers`/`domains[]` and the native emitters' `n_eu_defers`/`domain_marks[]` would run (a Debug-only hook in each backend records the list it emitted; the test compares). No consumer. | corpus identical by construction; the cross-check is the teeth | Fable |
| **S1** | **LANDED 2026-10-15** (S1b too, see the end of this cell). `compiler.c` builds the plan for EVERY body (`program` may be NULL / unchecked: lexical defers + joins, no lazy pull or rewind -- the window the VM now lowers those in, `lazy_window`); `plan_exit` + `emit_exit_obs` emit RETURN/FAIL/TRYPROP/fallible-pull/BREAK/CONTINUE defers+joins in plan order, `compile_domain_body` the Domain fall-through, `emit_return_gen_frees` / `emit_break_structure` the GEN_FREE/REWIND (checked per level against the loop's own lowering: a disagreement is a loud internal error, never a stack imbalance). The plan's lazy rule is now `velo_lang_for_lazy_pull_lowered` (escape.c): the wide `velo_lang_for_lazy_pull_decl` narrowed by the eager conditions -- a generic template, or a call binding through `*args`/`**kwargs` (review Blocker: the wide rule planned a GEN_FREE there; pinned by `ep_eager_varargs` + codegen `gen_eager_varargs_escapes`, both fail with the wide rule planted back). Deleted: `emit_exit_defers`, `domains[].entry_n_defers`, `loops[].entry_n_defers`, `loops[].domain_depth`. The walk runs with no park census (`plan_walk.h`: escapes do not depend on it). Proof: `--dump-bytecode` identical over 3,938 compiling programs (examples, apps-velo, modules, every lang_cases group; 1,486 rejected/uncompilable on both sides); plant (exit order reversed in the plan) changes 171 programs' bytecode and fails `test_vm_domain_escape_defer_order`, `test_vm_domain_nested_escape_defer_order`, `test_vm_scope_rewind_instance_bytecode`. Was: VM consumes it: `emit_exit_defers` and the RETURN/FAIL/TRYPROP/BREAK arms read the plan's obligation list for the node; `co->domains[i].entry_n_defers` and the escape-site `n_defers` arithmetic become plan reads (the live stacks stay for `emit_defer_bodies_range`'s body emission). **S1b**: the VM reads `resolved_decl` at its CALL/IDENT/ATTR arms, by-name lookups kept only as the checker-less fallback (DEC-563-5). **S1b LANDED 2026-10-15:** `compiler.c` reads `resolved_decl` on a checked body (`checked`: the RECORDING check ran) at 10 sites -- `TASK_FN` (`fn_of_decl` of the stamp) for the flat/dotted CALL, the ushadow test, the SPAWN target, the lazy-pull callee (flat + dotted), the task-as-value IDENT, the module-function value ATTR, the reflection base; `pat->resolved_decl` for PAT_STRUCT; by name only on a checker-less compile. Left by name, because the checker stamps no declaration there: the struct constructor CALL (flat + dotted), a `!`'s error-sum variants, the enum member base (4 sites) and the fixed ValueError/IoError lookups (DEC-563-5). KNOWN WRONG ANSWER in one of those (pre-existing, review of S1b): `! mx.A | mx.B` from an imported module, with same-named `A`/`B` declared in main, resolves the variants by name in MAIN -- the VM prints garbage instead of propagating `mx.A` (native declines); fix = the checker stamps/records each variant's decl, the VM reads it (gitea #578). **Residue CLOSED 2026-10-15 (#578):** the checker stamps all four -- the constructor CALL (flat + dotted; the clone after `retarget_struct_uses`), the enum-member ATTR, each minted error-sum variant -- and the VM reads them on a checked body (`CTOR_DECL`, `emit_enum_member`, the TRYPROP variants), by name only checker-less; only ValueError/IoError (one decl program-wide) stay by name. Pins: `test_imported_error_union_variants_ignore_local_shadows` (VM, 746), `test_codegen_same_named_ctor_and_enum_across_modules` (both backends). Proof: `--dump-bytecode` identical vs 54f9abc1 over 5,470 corpus programs (3,983 compiling; no corpus program carried the wrong answer); teeth: the four typecheck files reverted, the VM pin fails (got 1304 for 746) and the codegen binary aborts in the Debug resolved-AST verifier. Proof: `--dump-bytecode` identical over the same 3,938 programs; plant (the checker drops every TASK stamp) fails 160 of 302 `test_lang_vm` tests, where the by-name VM ignored it. | `--dump-bytecode` identical over the corpus; VM output identical; plant: feed the plan a wrong scope count, the `domain_nested_escape_joins_every_scope` / `defer_on_cancel_gen_pull_escape_join` (`vm.velo`) and `cp_escape_join` (`cancel_plan.velo`) pins fail | Opus |
| **S2** | **LANDED 2026-10-15.** `codegen_stmt.c` builds one plan per emitted body (`cg_plan_exit`, cached in `cg_t`; a missing entry is a loud internal error) and every SYNC escape reads it: the RETURN arm (all five shapes, the gitea #406 stack copies keyed on their original), FAIL, `lower_eu_tryprop_preamble`, the fallible lazy pull and BREAK/CONTINUE emit their defers through `lower_exit_defers` (plan order; a JOIN there is an internal error); `lower_sync_edge_rewinds` emits a level's rewind only when the plan owes one on that loop (a rewind the loop has and the plan lacks is a loud internal error, the VM's `plan_loop_agrees` twin). Deleted: the sync `eu_defer_loop_entry` reads and writes and `sync_loop_ctx.defer_floor` (`cg->eu_defer_loop_entry` itself stays for the async generator walker, S3). Statements the async walkers hand to the sync lowerer (return / fail / `!` outside a Domain, park-free if / match) already read the plan; S3 covers the walkers' own arms. The S0 cross-check is now partly circular for native sync edges (the emission notes the plan's nodes): their teeth are the shape table, parity and the plants below. Kept: `lower_eu_defer_bodies_down_to` for block / task fall-through and the async walkers, and the RETURN value hoist's `n_eu_defers > 0` SHAPE test (narrowing it to the plan drops a no-op temp when only an errdefer is armed: 5 corpus programs' C would change). Proof: `--emit-c` byte-identical vs `c89dfb9c` over 5,438 files (examples, apps-velo, modules, every lang_cases group split per case; 3,770 emit C); `emit_deterministic` and the S0 cross-check green. Plants: the plan's defer order reversed changes 46 programs' C (and fails `test_lang_exit_plan`, `test_lang_vm` and four `test_lang_codegen_*` binaries); the plan's left-level REWINDs dropped makes 11 programs decline loudly (`scope_rewind_native_sync_edges`, `named_loop_sync*`, ...). **gitea #579 (with S2):** `native_gen_lazy_callee` reads escape.c's rule through `velo_lang_iter_lazy_pull_lowered` (the iterable half of `velo_lang_for_lazy_pull_lowered`) instead of a third copy; `--emit-c` identical over the same corpus, decline census identical. S3 to-do: drop its now-unused `cg` / `mod` parameters (kept so the async readers stayed untouched). Was: native SYNC consumes it: `lower_native_stmt_body`'s RETURN/FAIL/BREAK arms, `lower_eu_defer_bodies_down_to`, `lower_sync_edge_rewinds` read the plan; `n_eu_defers` arithmetic at escape sites becomes plan reads. | `--emit-c` byte-identical over the corpus (`emit_deterministic` + a corpus diff); plant | Opus |
| **S3** | **LANDED 2026-10-15.** `emit_async_exit_edge` (`codegen_async_domain.c`, replacing `emit_domain_exit_joins`) emits an async escape's obligations in the plan's order: the defer / errdefer runs between its JOINs through `lower_exit_defers_range` (one relower pair per run, the old per-level shape) and each JOIN as the drain-join of the scope the entry names (a JOIN on a scope not open is a loud internal error). `emit_async_branch`'s RETURN / FAIL / TRYPROP_ROOT arms, `emit_async_tryprop_edge`, the BREAK/CONTINUE arm, the generator step walker's BREAK/CONTINUE arm and delegation-failed edge, and the top-level `v = slow()!` / `slow()!` sync-call-to-async propagate edges (gitea #107, `codegen_async.c`) all read `cg_plan_exit`; whether an escape leaves a Domain at all (the walker's own edge vs the sync lowerer's) is the plan's verdict, `async_exit_leaves_domain`, which requires the plan's JOINs to be exactly the scopes the walker has open above the target depth (`n_domain_marks-1` down to the target loop's `domain_depth`, each once, in order) -- a loud internal error otherwise (the VM's `plan_loop_agrees` twin; the VM emits from the same plan with no depth of its own, so this live depth is §8's one independent witness; a plan dropping an OUTER scope's join is the slice-4b Blocker class and is what a boolean check would miss). The "four pieces" comment is now a reference to exit_plan.h's table. Deleted: `cg->eu_defer_loop_entry` (every write), `loop_ctx_t.defer_floor`, every `domain_marks[]` escape-site read (the marks are now written at a Domain's open and read by nothing: S4 deletes them; `n_domain_marks` stays as the nursery-slot allocator and the agreement check's live side), native_gen_lazy_callee's unused `cg` / `mod` (the S2 to-do). Kept: `lower_eu_defer_bodies_down_to` for block / task fall-through and the cancel landing; `lower_async_edge_rewinds` (S4). The S0 cross-check is now circular for the CONTENT of every native defer and join (both sides note the plan's nodes) but still pins emission ORDER and the defer/join interleaving (review: an emitter-side join-before-defers plant fails 7 of its 21 tests); the content teeth are the shape table, the absolute-expectation pins and the plant below. One shape outside the corpus changed (review): a `with fh as f:` (an already-open File) inside a defer body arms a DEFER during the re-lowering, and later defer runs no longer see the count wound back per scope, so 15 Domain-body defers plus that one now decline ("too many defer blocks in one task", the sync edge's existing boundary) where the base emitted C -- a safe decline, accepted. Proof: `--emit-c` byte-identical vs `0b2f6464` over 5,469 files (examples, apps-velo, modules, every lang_cases group split per case; 3,800 emit C; the one "difference" is a log timestamp in a rejected program's stderr); `emit_deterministic` + the S0 cross-check green; `parity-asan.sh` over the codegen group's 815 Domain cases: 792 clean, 19 declines by design (`*_declines` rows, exit 3), 4 `region_slot_*extern*` rows need the unit harness's `probe.h` extern stub and cannot build standalone. Plant: a JOIN swapped ahead of its scope's own defers in `ep_add_chain` changes 29 programs' C (18 codegen cases, `examples/named_loop_async.velo`, the cancel_plan / exit_plan / vm escape cases) and fails 8 shape-table tests plus 12 pins (`test_vm_domain_escape_defer_order`, `test_vm_domain_defer_before_join`, `test_codegen_fail_escape_runs_errdefers_per_scope`, `test_codegen_bare_tryprop_stmt_domain_joins_child`, the `defer_on_cancel_*` family). Was: native ASYNC consumes it: `emit_async_branch`'s RETURN/FAIL/BREAK_CONTINUE arms and `emit_domain_exit_joins` read the plan; the "four pieces" comment becomes a reference to the table; `domain_marks[]` escape-site reads go. | `--emit-c` byte-identical; plant; `parity-asan.sh` over the Domain cases | Fable |
| **S4** | **LANDED 2026-10-16.** The plan gains a LOOP TABLE (`velo_lang_exit_loop_t`, `velo_lang_exit_plan_loop`: per FOR / WHILE its lazy / ITERATION-scope / INSTANCE-scope verdicts, computed once at the loop's entry through a new `on_loop` hook on `velo_lang_plan_walk`; the GEN_FREE / REWIND obligations are now read from it) and a per-exit `target` (the loop a break/continue jumps to, its label resolved once). Readers: the VM's BREAK / CONTINUE arm (`loop_level_of(target)`), `plan_loop` at every loop head (`begin_loop_scope`, the lazy FOR's instance verdict, and the lazy verdict checked against the VM's own `for_iter_gen_fn` -- loud on disagreement); native `cg_plan_loop`, `cg_loop_rewinds` / `cg_instance_rewinds` (loud when asked of the other loop shape), the sync FOR arm's lazy agreement check, `sync_loop_ctx_resolve` / `loop_ctx_resolve` (by node), `lower_async_edge_rewinds` (a level's rewind only where the plan owes one, the sync `plan_level_rewind` twin), the generator step walker's exhaustion `return` (`lower_exit_defers` of the plan, was `lower_eu_defer_bodies_down_to(0)`) and its BREAK / CONTINUE target check. Deleted: the VM's `loops[].label` and label search, `loop_rewinds`, `instance_rewinds`; the label fields and label searches of `sync_loop_ctx` / `loop_ctx_t`; `cg->domain_marks[]` (write-only since S3; `n_domain_marks` stays as the slot allocator and the async join check's live witness, as does `loop_ctx_t.domain_depth`); the `escape.h` includes of `compiler.c` / `codegen_stmt.c` (the predicate is the plan's alone). `entry_n_defers` was already gone (S1/S3). The S0 cross-check now compares GEN_FREE and REWIND natively too: a GEN_FREE is noted from the lowering's OWN lazy frames (`sync_loop_ctx.lazy`, the step walker's delegation `loop_ctx_t` via `cg->rec_lctx`; natively the instance is a C block local or an arena cell, so nothing is emitted), a REWIND per level the edge ends a pass of. Review: a step walker's match arm hid the enclosing delegation loop from the recorder (fixed; pinned by `ep_gen_match_return`). Proof: `--emit-c` AND `--dump-bytecode` byte-identical vs `340260d4` over 5,483 files (examples, apps-velo, modules, every lang_cases group split per case; 3,814 emit C, 3,997 compile to bytecode). Plants: the target forced to the innermost loop changes 32 programs' C and 37 programs' bytecode, aborts the cross-check (`async_exit_leaves_domain`) and fails 12 `test_lang_vm` pins (`named_loop_break_depth2/3`, `named_loop_continue_*`, ...); the loop table's `rewinds` forced false changes 653 / 1,069 and fails 5 exit-plan rows and `test_vm_scope_rewind_bytecode` / `_instance_bytecode`; `lazy` forced false makes 127 / 133 programs fail loudly ("the exit plan disagrees with the loop lowering") and fails 6 exit-plan rows and 23 VM tests; the `instance` verdict forced false changes 65 / 69 and fails 2 rows and a VM pin; the generator RETURN chain dropped from the plan changes 3 / 3 (the step walker's exhaustion and the VM generator chunk follow it) and fails `test_exit_plan_generator_exits`; the native GEN_FREE notes dropped fail 4 cross-check tests, the native REWIND notes 5 (emission unchanged in both). **gitea #571 (after S4):** a `!` now owes the same GEN_FREEs as `return` / `fail` (a fallible pull's own `!` the OUTER levels'); the VM, leaving mid-expression, frees through a hidden-local copy of the handle a lazy loop keeps when some `!` frees it (`plan_propagate_frees` / `emit_propagate_gen_frees`); native was already right (a C block local) and only notes them. Pinned by the VM pool high-water mark (`velo_lang_vm_gen_pool_peak`, `test_vm_gen_escape_kinds_free`: 2, was 601), `ep_propagate_lazy` and the codegen parity + ASan case `gen_escape_kinds_free`; no corpus program changes (none has a `!` in a lazy loop). | both identities; plant per edge kind | Opus |
| **S5** | **LANDED 2026-10-16.** `src/velo/lang/fault_plan.c` + `include/velo/lang/fault_plan.h`, built over the one walk (plan_walk.h gained `on_site`: cancel_plan.c reports every statement BEFORE its children, every head — `if`/`elif`/`while` condition, `for` iterable, `match` scrutinee and arm guard, `with` deadline/isolate, `select` arm operand — and every lambda, with the statement in force as owner). Rows: STMT blames its own start (a position-less statement its owner's — corollary 3), HEAD blames its statement (corollary 1; an `elif` is a statement of its own), LAMBDA blames nothing (corollary 2: the calling statement at run time — F2's VM fallback stays the runtime half). Readers: the VM (`fplan` per body; `compile_stmt` sets `cur_line`/`cur_col` from the row, `compile_head` around every head's instructions, `compile_lambda` the lambda chunk's cursor; a missing row is a loud internal error) and native (`cg_fault_site_index` interns the row's blame for every cursor write on both walkers — the `elif` and fused-recv-loop (F3) writes and the derived dunder's synthesized return included; `lower_native_head_cond`/`_site` (F1) intern the HEAD row; `emit_closure_helpers` lowers a lambda body under its row with no site of its own; a missing row is an assert + decline, a RETURN stack copy keyed on its original as `cg_plan_exit` does). `--dump-fault-plan` (`fault-plan: <decl>@<line>: <n> sites` / `site: <decl>@<l>:<c> stmt|head of <l>:<c>|lambda: <l>:<c>|none`), `tests/unit/test_lang_fault_plan.c` (the shape table: corollary 1 for every head kind incl. a `select` arm, 2 the lambda, 3 a position-less nested statement (its line zeroed by hand) blaming its owner, 6 a macro expansion, a generator body, nested statements; plus an independent walk asserting every statement of every fixture has a row; rows are found through an O(1) pointer index, so a body's compile stays linear — review), a `diag` system row (negative: a head row blaming anything but its own statement). ONE NATIVE CHANGE outside identity, unexercised by the corpus (no tracked program has a position-less statement): a nested line-0 statement now interns its OWNER's site where `cg_fault_site_index` returned 0 — the VM already blamed the owner, so native moves to the VM; pinned by the line-zeroed unit row. Proof: `--emit-c` AND `--dump-bytecode` byte-identical vs `cb37e099` over 5,502 files (examples, apps-velo, modules, every lang_cases group split per case; 3,828 emit C, 4,010 compile); the #544 fault-probe corpus (1,421 programs: hand 45, gen 688, gen2 688) 0 DIVERGE on the lane build, every fault line identical to the base build's on both backends; every `assert_fault_position` pin green. Plant (the HEAD row blames the head itself): the VM's `if_cond_eq_ret` line moves 11:5 -> 11:10 and native follows it exactly (parity still agrees; `velo__sites[]` gains the head's row), so the absolute pins `fault_position_match_head_assign` / `fault_position_gen_if_head_faults` fail "Expected 5 Was 11/10" and `test_lang_fault_plan` fails — both backends read the plan. Not a row (left where it was): the VM's done: caller-frame fallback (runtime, F2) and the lazy `for`'s bound-argument compile (under the statement's cursor, which the head row equals). Was: fault SITES as a plan table (= #544 S2 relocated): the ONE position rule ("the innermost statement being executed in the innermost running velo frame; a head condition after it evaluates; a macro expansion names the invocation; an awaited child's fault names the await") computed once per statement/head node; the VM's `record_position` and native's `velo__sites[]` emission read it. The F1-F3 fixes (#549-#551) become plan rows. | `assert_fault_position` corpus identical; `--emit-c` identical (`velo__sites` order unchanged) | Fable |
| **S6** | **LANDED 2026-10-16.** The gate reads the plan through `cg_gate_plan_exit` (the plan of the body being gated -- the decline scope's declaration, else the emitted task -- built once in the emitter's cache; a node with no entry is "not vouched for", never a `cg_fail`). Of the census's 15 class-B rows, 11 WIDEN: a `return` in a `coop` loop (the rule restated a gap the walker's RETURN arm, #108's edge, never had); a named jump crossing a `coop` loop (the jump charges each crossed loop's reduction, `lower_coop_crossing_charge` -- the jump CHARGES but does not yield, the yield comes at the next coop back-edge; the VM charges nothing there: cadence only); a park-free loop whose head is not resumable (a lazy pull, `for k, v in d`) lowers SYNC even when a labelled jump leaves it and the jump is the sync lowerer's goto into the walker's loop (`cg->sync_outer_lctx`, `lower_walker_outer_jump`: the plan's defers, every sync level's rewinds, the walker levels', the charge, the goto; `loop_lowers_resumable` asks the head) -- the `:1509` rule and its #603 phantom are gone; the generator step walker threads `match` arms and resolves a named jump to the plan's target, and a yield-free statement's jump is the same outer goto; a park-free `if` / `match` in a Domain body holding a `return` / `fail` / `!` whose plan entry owes a JOIN is walked (`stmt_has_joining_escape`, one routing predicate for gate and walker; #319). 4 stay as plan-keyed declines: a jump leaving a defer body (`plan_jump_leaves_defer`, which replaced `block_has_unthreadable_loop_ctrl` -- since the step walker threads `match` arms the defer body was its only remaining arm; checker-unreachable) at the coop / park / generator loop gates, and the nested `!` in a Domain (its JOIN; the hoist is the sync preamble). New residue declines, also plan-keyed: a sync-lowered loop's labelled jump that leaves a Domain (`sync_region_jump_owes_join`: the join is a park) and a park-free LOOP holding a joining escape in a Domain. The 16th row (`codegen_async_domain.c:580`) stays. Proof: `--emit-c` byte-identical vs `459dfeba` over 5,502 files (examples, apps-velo, modules, every lang_cases group split per case); 6 programs flip native (`label_escape_async_gen_for`, `label_escape_generator_body`, `label_escape_branch_match_gen_for`, `native_coop_while_return`, `named_loop_coop_crossing` -- renamed from `*_declines` -- and `ep_match_arm_fail`, now cross-checked natively); 12 new `s6_*` codegen cases pinned on absolute stdout; parity + `parity-asan.sh` clean on every newly admitted shape. Plants: the charge dropped, the outer jump's defers / sync rewinds dropped, `emit_gen_match` back to a NULL context, the named generator goto to the innermost loop, the Domain `if` routing dropped -- each fails a pin (`test_codegen_coop_crossing_charges_budget`, `test_codegen_s6_plan_edges`, the S0 cross-check `test_exit_plan_corpus_lang_cases`). Decline census (`tools/decline_census.sh`, `VELO_DECLINE_CENSUS_LANG_CASES=1`, base `459dfeba` vs S6): only the class-B rules and their relays move -- `native_park_loop_ok` :1509 9 -> 0 (6 of the 9 were #603 phantoms), the coop `return` / crossing and generator named rules 1 -> 0 each, the #319 buried-escape rule 2 -> 0 (replaced by the plan-keyed escape and Domain-join rules, 1 each), the relays `native_block_ok` 151 -> 145, `program_is_native` 146 -> 140, `async_branch_ok` / `domain_branch_ok` park-loop 2 -> 0 / 3 -> 1; no other rule changes. Review: a recv-loop TAIL holding a `fail` / root `!` in a Domain lowered sync and skipped the join (a silent DIVERGE predating S6); the recv-loop shape now refuses a tail with a joining escape (the loop lowers as a park loop) -- `s6_recv_tail_*`; the sync RETURN / FAIL / `!` arms gained a loud belt for a JOIN-owing plan entry (`cg_sync_edge_join_belt`). Follow-up (§8 last bullet): the `adding-constructs.md` / CLAUDE.md edit "a new statement kind is an arm in the PLAN" is not made here. Was: the GATE reads the plan: `domain_branch_ok`'s and `async_branch_ok`'s edge arms and #319's buried-escape decline are replaced by "does the plan have this escape" (a plan-time decline carries its own `CG_DECLINE` reason, same `--why-not-native` format); `tools/decline_census.sh` re-run and compared. Prerequisite DONE: #546's per-site census (`docs/gate-predicate-census.md`, 191 `CG_DECLINE` sites classified, checker twin file:line per class-A row); S6's scope is its 15 class-B rows (§4 there). | `count_native` identical or larger (#319 cases flip native: a parity pin each -- the one slice where the corpus is identical EXCEPT newly-native programs); decline census diff reviewed | Opus |
| **Sx** (standalone, any time, small) -- **LANDED** | delete `domain_names_bind_innermost` (`codegen_gate_spawn.c:1347`): it restates the checker's innermost-Domain rule (`typecheck_stmt.c:2297`, `:2836`) and declines nothing (§2.5); not an exit-plan matter. | plant: a program naming an outer Domain is rejected by the CHECKER first (typecheck pin); corpus identical | Opus |
| **S7** | **LANDED 2026-10-16.** `src/velo/lang/crossing.c` + `include/velo/lang/crossing.h` (naming R89): `velo_lang_crossing(edge, row)` -> {mode SHARE/COPY/BORROW/MOVE/REFUSE, req}, over all eight edges (R76's two-edge enum extended) and 15 type rows (`velo_lang_cross_row_of`). Readers: `mark_moved_spawn_args` (E1's CHECKER_MOVE req), `chan_elem_boundary_ok` (E7's REFUSE rows), the VM's `VELO_OP_SPAWN` snapshot (E1/E8 decide share/copy/move; the value kind picks the mechanism), `velo_lang_chan_elem_is_byref` (moved from chan.h: "E7 copies"; compiler + VM channel ops), escape.c's `velo_lang_cross_class_of` (COPIED = a COPY cell), and `cg_crossing_edge` (a REFUSE cell declines with the edge's old funnel text; `cross_admit` realizes an admitted cell). `codegen_cross.c` keeps the ctype class + its projection (`cg_cross_row`), the mechanism and the native capability declines; `CG_EDGE_*`/`CG_CROSS_REQ_*` are gone. Proof: typecheck pins green; `--emit-c` and `--dump-bytecode` identical over 5,524 programs vs 71da158b (stdout + stderr + exit status; 3,856 emit C); decline census unchanged; plants in crossing.c flip checker + gate + VM together (docs/crossing-table-design.md "S3 as built"). Census rows: `docs/gate-predicate-census.md` §9 ("S7 cell (E<n>)" x15, "S7: native shape (C)" x4). (Was: #344, EXTENDED: the crossing table's SEMANTIC half (`mode` + `requires`, no C mechanism) moves below codegen into `src/velo/lang/crossing.c`; `mark_moved_spawn_args`, `chan_elem_boundary_ok` AND the VM's boundary copy decision read it (#344 as filed covers the checker only); `cg_crossing` keeps the `copy` mechanism column.) | checker rejects identical (typecheck pins); both identities | Opus |
| **S8** | **LANDED 2026-10-16.** `emit_native_async_run`'s top-level walk switches over `classify_async_stmt` (no `default:`), one `emit_top_*` helper per old chain arm (each keeps its own guard, e.g. the implicit-owner `!task_has_domain` fence); `task_inst_is_native_impl`'s top-level admission reads the SAME shape through `task_top_stmt_is_container` (pure, asked before the declines) and `task_top_stmt_admits` (asked after the call roots, preserving decline order). An await-bearing ASSIGN (`CG_STMT_AWAIT_EXPR`) and a PLAIN compound/non-name ASSIGN replay the binding arms the old chain reached. The Domain-body sub-walk inside the gate keeps its kind tests (domain_branch_ok judges that context). Proof: `--emit-c` identical over 5,538 programs vs 3b061e0c (3,860 emit C); count_native 206/206, gen-fresh 16/16, decline census (lang cases on) identical; plants: SLEEP->PLAIN in the classifier declines a top-level `sleep` (gate), CHAN_SEND->PLAIN drops a top-level bounded send's park from the emitted C (emitter). (Was: #320: `emit_native_async_run`'s top-level chain and `task_inst_is_native_impl` onto `classify_async_stmt`, now that every edge arm is a plan read.) | `--emit-c` identical; `count_native`, gen-fresh identical | Opus |
| **S9** | **LANDED 2026-10-16.** BEHAVIOUR, both #423 changes (DEC-563-6 (a), DEC-570-3 (a)): (1) the cancel chain's CALL_JOIN landing (`codegen_async_domain.c` `emit_cchain_join_landing`) parks on `!velo_future_is_ready(<the call's future>)` instead of draining the slot, so the caller's own block defers follow the callee's chain while the siblings still unwind (`parkee defer, block defer, sib defer`, the VM's order; the siblings are joined by the scope's SCOPE_JOIN landing as before); (2) callee-first START and RETURN: the runtime treats the hidden spawn as the caller's inline frames at its three hand-off edges, each queueing the other half at the HEAD of its band through the new `velo_scheduler_queue_task_front` (`task_list.h` `velo_task_list_add_head`) — `velo__nursery_spawn_sync_call` queues the child first, `velo_task_apply_signal` re-queues a parked sync-call child first on TERMINATE and MOVES a READY one (coop-yielding, or woken but not yet run) to its band's head (`velo_scheduler_move_task_front`, review-found: the coop shape diverged deterministically without it), so its chain precedes a sibling's signalled by the same sweep, and `velo_credit_settle_terminal` wakes the owner first (the callee's end IS the caller's next statement). The one predicate is the child's completion record (`types.h` `velo_credit_record_t::sync_call`, written before publication, read on the home thread; the hidden spawn is never placed). Was: native printed `sib start, parkee start, sib mid, parkee end, after call, sib end` (p09), `sib defer, parkee defer` (deadline twin) and `parkee defer, sib defer, block defer` (the owner cancelled). Proof: `--emit-c` over 5,543 programs changes in 366 (every diff line is the one landing line, `tools`-free sweep of examples/apps-velo/modules + every `@case`); `tools/parity-asan.sh` clean on the three shapes; teeth: each hand-off neutered alone fails its own pin (`test_nursery_sync_call_order`'s order log and the probes). Pins: `sync_call_sibling_order_{uncancelled,deadline,owner_cancelled,coop_deadline,nested}` (`assert_codegen_out` / `assert_fault_position_after`, ABSOLUTE stdout, `--cores 1`), `test_nursery_sync_call_order` (runtime), `test_add_head_*`. RESIDUE (review-found, deterministic, not closed here): NESTED sync calls under a CANCEL — `main` spawns `sib1`, sync-calls `middle`, which spawns `sib2` in its own Domain and sync-calls `inner`; a deadline cuts all: VM `inner defer, sib2 defer, sib1 defer, middle defer`, native `inner defer, sib1 defer, sib2 defer, middle defer` (`main`'s sweep tail-queues `sib1` before `middle` runs and tail-queues `sib2`); diverged on master too; CLOSED by #616 (2026-10-23): `velo_nursery_cancel` descends the chain of in-flight sync calls and signals the deepest scopes first (`docs/lang/execution-order.md` D2/§4). Not covered: a callee in another priority band than its owner (the hand-off is at the head of ITS band; the VM has one band for both). (#429 is NOT here: it went to #548's lane after DEC-563-7.) | `tests/lang_cases/codegen/15_sync_calls.velo` + `tests/integration/test_nursery_sync_call_order.c` | Fable |

After S9, #545 closes; #546 keeps G1-G7 (`docs/gate-convergence-design.md`); #400 is either closed into
this round or re-milestoned to carry the later tables (parks as plan rows,
so `cancel_plan.c` and `exit_plan.c` merge into one lowering plan; the
statement-shape vocabulary as a plan table the VM could also read for its
park census).

What the plan deliberately leaves per backend: the OUTPUT of each
obligation (a defer body is still compiled by `compile_block` on the VM and
by `lower_native_block` natively), the park MECHANISM (`emit_park` vs
`user_state` labels), expression lowering, and every K4 runtime behaviour.

## 6. Sequencing with #560, #545-#548 and #72

- **#560 S2-S6 (struct layouts)** touch `struct.c`, `vm_ops_struct.inc`,
  `codegen_struct.c`, `slot.h`, `astvalue.c`/`exportvalue.c` -- none of the
  files S0-S4 edit (`compiler.c`'s escape arms, `codegen_stmt*.c`,
  `codegen_async_branch.c`, `codegen_async_domain.c`, the gate). The two
  tracks run in parallel lanes; the only shared file is `compiler.c`, where
  #560 touches `GET_FIELD`/`SET_FIELD` emission and S1 touches the escape
  arms -- a cherry-pick conflict at worst, never a semantic one.
- **#547 / #548 / #544 S1, S3, S4** are K4: shared runtime headers and
  `native.c`/`codegen_render.c`. Independent of the plan; one lane each,
  any order. #544 S2 is S5 here (the plan owns positions); run it AFTER S0
  so the rule is written once as a table.
- **#545**'s DESIGN half is this plan; do not open a separate design round
  for it. Its HUNT half ("a targeted hunt for each edge class", every real
  difference filed) is NOT done by this round: S0 carries it -- the probes
  (fault inside defer inside loop inside Domain, cancel during errdefer,
  nested generators, break/continue through finally) are written as the
  shape table of `test_lang_exit_plan.c` and run through `tools/parity.sh`
  first, each divergence filed before the plan consumes the edge.
- **#546** is Sx + S6 + S7; its census is DONE at `69517900`
  (`docs/gate-predicate-census.md`): all 191 `CG_DECLINE` sites (54 gate
  `*_ok` predicates now, 53 at `bcfd7a11`) classified -- 31 restate a
  checker rule (0 corpus hits; delete / read the stamp / assert, one needs
  the checker rule first), 16 exit-edge rules (15 are S6's scope; the
  cancel-plan guard stays), 19 crossing (S7), 92 native capability, 13
  dead belts, 20 cascade relays.
- **#72 (VM de-box)** waits for #560 S3 (the struct flip) and is untouched
  by the plan: the plan reads types, never representations.
- **#377 (velo-written passes)**: the plan TUs are the natural second and
  third velo-written passes (#380 asks for exactly "a shared predicate on
  the real compile path"); write them in C first (DEC-563-3), port when the
  bridge cost levers land.

## 7. Decisions for the user (DEC-563-*)

| DEC | question | options | recommendation |
|---|---|---|---|
| **DEC-563-1** | which candidate | (a) stamp lowering facts on nodes; (b) dry-run the emitter; (c-tree) a new IR tree; (c-plan) per-task plan tables over the checked AST | **(c-plan)**: it is the only option that retires K3, it is the shape `cancel_plan.c` already proved, and it keeps every slice corpus-identical |
| **DEC-563-2** | a second tree? | (a) no: the AST + side tables is the IR; (b) a lowered tree later, once the tables exist | **(a)**; revisit only if a table's keys stop fitting AST nodes (none in S0-S8 does) |
| **DEC-563-3** | where the plan TUs live | (a) C under `src/velo/lang/` now, velo later (#377/#380); (b) velo now | **(a)**: the bridge cost levers (#377 item 4) are unlanded; a plan on the real compile path must not pay a reflect per task yet |
| **DEC-563-4** | the gate | (a) consumes the plan (S6), the dry run is never built; (b) build #325's dry run too | **(a)**; close #325 as superseded by S6 + the totality principle, or keep it open for the lambda/expression gaps the plan does not cover (#558's class) -- recommend close with a note |
| **DEC-563-5** | the VM reads `resolved_decl` | (a) yes, S1b, at the 15 task/struct-name sites (§2.3 h), by-name only as the checker-less fallback; `local_get` and the builtin-error lookups stay; (b) leave the VM by-name | **(a)**: dormant divergence, mechanical |
| **DEC-563-6** | #423 sibling order rule | (a) the VM's (callee frames then caller defers inline; the native call-join waits for the CALL's own future); (b) native's (drain the slot); (c) leave as a documented asymmetry | **(a)**: it is the order the language rule states (a call joins ITS child) and the cheaper emitter change (#423's own proposal) |
| **DEC-563-7** | #429 constant overflow (in #548's lane, not this plan) | (a) wrap at fold time, matching the VM's runtime wrap -- a codegen constant fold through `velo_lang_ineg`/`iadd`, or emitting the `int_ops.h` helpers for `+ - *`; (b) a compile error; (c) leave exit 4 | **(a)**: velo `int` is defined as wrapping (`codegen_parity.cflags`' own comment); a constant that wraps at run time must wrap at fold time |
| **DEC-563-8** | proof standard for the VM side | (a) `--dump-bytecode` added in S0, corpus-wide byte identity like `--emit-c`; (b) VM output identity only | **(a)**: output identity cannot see a reordered-but-equivalent emission; #412 had the same gap and lived with it |

## 8. Risks and what this round does not claim

- The plan's own disagreement class. A plan that is wrong AND both backends
  read it is a SHARED wrong answer parity cannot see. Mitigation is S0's
  cross-check (the plan vs both live stacks, over the corpus, before any
  consumer) and the absolute-expectation pins the #545 hunt list demands.
  This is the same bet #154 made and won.
- Expression-level divergence is out of scope. Eval order is already one
  table natively (`cg_expr_operands`, #313) and the VM's stack order is
  fixed; the lambda class (#558, #341, #101) is a gate/capability matter.
- The K4 families keep their own rounds. Nothing here makes a render walk
  or a cast agree; the shared-header playbook does, and it is already in
  flight.
- The number of walkers does not fall. Three emitters remain three; what
  falls is the number of places an ORDER is written (3 -> 1) and the
  number of floors kept in step (45 + 89 reads -> body emission only).
- `docs/dev/adding-constructs.md` and CLAUDE.md need one edit after S6:
  "a new statement kind is an arm in the PLAN, then one arm per emitter
  that reads it" -- and CLAUDE.md's `is_domain_stmt` reference is already
  stale (§2.3 e), as are `docs/lang/resolved-ast.md`'s two VM remarks
  (§2.3 h); both are docs fixes independent of this round. **DONE
  2026-10-16 (user ruling):** the plan rule is in CLAUDE.md and
  `docs/dev/adding-constructs.md` ("The shared lowering plan"), and the
  stale `is_domain_stmt` reference is gone (resolved-ast.md not touched).

## 9. Measurement and the gaps outside the plan (user, 2026-10-15)

**The fuzzer is the measure.** Every divergence so far was found by a
hand-written probe or by accident; #545's hunt, as written in §5 S0, is one
more hand-written probe table. #372 (differential fuzzer v2) is therefore
part of this plan, not beside it. Running v1 longer does not help (it is
saturated: 500 seeds, 0 findings, 2026-10-08); the generator is EXTENDED:

- an AST-kind coverage number (which curated `ast` `Expr`/`Stmt` variants
  and type constructors a seed range produced, vs all), which no #372 slice
  may lower and `fuzz_smoke` gates;
- exit-edge shapes first (return / `fail` / `!` / `break`/`continue` with
  levels out of nested `defer`/`errdefer`/`try`/`finally`/`with Domain()`/
  loops/match arms, each obligation observable by a tag print) -- the S0-S4
  edges, so the automated hunt exists before S1 consumes the plan;
- then the shapes of the gap families below, structs for #560 S3, and a
  concurrency knob that compares per #570's order classes.

A fuzz run's findings and coverage are recorded in this doc's Current state
before S0 lands and after each slice; the rate should fall.

**Gaps this plan does not reach, filed as their own families:**

| issue | area | why the plan does not cover it |
|---|---|---|
| #567 | function values, closures, lambdas | CT_FUNC still boxes on the VM; natively only `(int) -> int` lowers (#101); capture set twice (#341); #558. No K3 table touches make-function or call-through-value |
| #568 | generators, coroutines, iterators | S4 plans only GEN_FREE; the two suspend/resume machines (`for_iter_gen_fn` + `GEN_*` vs `codegen_async_gen.c`) stay; laziness/order needs an oracle that is not output parity |
| #569 | `@extern` marshalling | libffi pack/unpack (VM) vs emitted direct calls (native): the per-type conversion rules are two copies; §2.1 counts the LOC only; design: `docs/extern-marshalling-design.md` |
| #570 | the order the language promises | DEC-563-6 rules #423 alone; a normative order classification (guaranteed / deterministic at `--cores 1` / unspecified) decides the next case and how parity and the fuzzer compare |

The VM operand stack (#72) is sequenced, not designed, here (§6).
